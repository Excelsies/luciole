#include "formats/extension.h"
#include "thumbnails/mesh_preview.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>

// The 3D formats the previews know by name, with a reader for some of them and the first bytes that say a file is
// one for the others.
namespace {
  using luciole::MeshFormat;
  using luciole::ModelFormat;
  using Head = std::string_view;

  bool has(Head head, Head part) { return head.contains(part); }
  bool starts(Head head, Head part) { return head.starts_with(part); }
  Head trimmed(Head head) {
    const auto first = head.find_first_not_of(" \t\r\n");
    return first == Head::npos ? Head{} : head.substr(first);
  }

  bool fbx(Head head) { return starts(head, "Kaydara FBX Binary") || starts(head, "; FBX"); }
  bool collada(Head head) { return has(head, "<COLLADA"); }
  bool zip(Head head) { return starts(head, "PK\x03\x04"); }
  bool usd(Head head) { return starts(head, "#usda") || starts(head, "PXR-USDC") || zip(head); }
  bool x3d(Head head) { return has(head, "<X3D") || starts(head, "#X3D"); }
  bool vrml(Head head) { return starts(head, "#VRML"); }
  // Whether `text` starts with `wanted` non-negative integers, blanks and comment lines (#) between them.
  bool startsWithCounts(Head text, int wanted) {
    for (int found = 0; found < wanted; ++found) {
      // Each pass moves past at least one byte or ends.
      while (!text.empty() && (std::string_view(" \t\r\n").contains(text.front()) || text.front() == '#')) {
        const auto skip = text.front() == '#' ? text.find('\n') : 1;
        text.remove_prefix(skip == Head::npos ? text.size() : skip);
      }
      const auto digits = text.find_first_not_of("0123456789");
      if (digits == 0 || text.empty()) {
        return false;
      }
      text.remove_prefix(digits == Head::npos ? text.size() : digits);
    }
    return true;
  }
  // The keyword, with its optional prefix letters, ends the token and is followed by the counts line, which a real
  // OFF file has next: vertices, faces and edges (and the dimension first for nOFF). "OFFICE" and "OFF the record" are
  // not one.
  bool off(Head head) {
    const auto name = head.find_first_not_of("SCN4n");
    if (name == Head::npos || !starts(head.substr(name), "OFF")) {
      return false;
    }
    const auto after = head.substr(name + 3);
    if (!after.empty() && !std::string_view(" \t\r\n").contains(after.front())) {
      return false;
    }
    return startsWithCounts(after, head.substr(0, name).contains('n') ? 4 : 3);
  }
  bool amf(Head head) { return has(head, "<amf"); }
  bool dxf(Head head) {
    const auto text = trimmed(head);
    return starts(text, "AutoCAD Binary DXF") || (starts(text, "0") && starts(trimmed(text.substr(1)), "SECTION"));
  }
  bool step(Head head) { return has(head.substr(0, 256), "ISO-10303-21"); }
  // The first line of an IGES file ends in the start-section letter S in column 73 and the sequence number 1, right
  // justified and padded with blanks or zeros, in columns 74 to 80.
  bool iges(Head head) {
    if (head.size() < 80 || head[72] != 'S') {
      return false;
    }
    auto number = head.substr(73, 7);
    number.remove_prefix(std::min(number.find_first_not_of(" 0"), number.size()));
    return number == "1";
  }
  // Blender saves compressed by default: a Zstandard frame, or a gzip stream in older files, holds the signature.
  bool blender(Head head) {
    return starts(head, "BLENDER") || starts(head, "\x28\xB5\x2F\xFD") || starts(head, "\x1F\x8B");
  }
  bool alembic(Head head) { return starts(head, "Ogawa") || starts(head, "\x89HDF\r\n\x1a\n"); }
  // The chunk id of a 3D Studio file is "MM"; its length field then has a zero byte.
  bool studio(Head head) { return head.size() >= 6 && starts(head, "MM") && head.substr(2, 4).contains('\0'); }
  bool lightwave(Head head) { return head.size() >= 11 && starts(head, "FORM") && head.substr(8, 3) == "LWO"; }

  using ModelRead = std::optional<MeshFormat>;
  struct ModelRow {
    Head extensions; // space separated, lowercase
    ModelFormat format;
  };
  // Every 3D format the previews know by name. The readers are the first four rows.
  constexpr std::array kModelFormats{
      ModelRow{"stl", {"an STL model", MeshFormat::Stl, nullptr}},
      ModelRow{"obj", {"an OBJ model", MeshFormat::Obj, nullptr}},
      ModelRow{"ply", {"a PLY model", MeshFormat::Ply, nullptr}},
      ModelRow{"gltf glb", {"a glTF model", MeshFormat::Gltf, nullptr}},
      ModelRow{"fbx", {"an FBX model", ModelRead{}, fbx}},
      ModelRow{"dae", {"a COLLADA model", ModelRead{}, collada}},
      ModelRow{"3mf", {"a 3MF model", ModelRead{}, zip}},
      ModelRow{"usd usda usdc usdz", {"a USD scene", ModelRead{}, usd}},
      ModelRow{"x3d x3db x3dv", {"an X3D model", ModelRead{}, x3d}},
      ModelRow{"wrl vrml", {"a VRML model", ModelRead{}, vrml}},
      ModelRow{"off", {"an OFF model", ModelRead{}, off}},
      ModelRow{"amf", {"an AMF model", ModelRead{}, amf}},
      ModelRow{"dxf", {"a DXF drawing", ModelRead{}, dxf}},
      ModelRow{"step stp", {"a STEP model", ModelRead{}, step}},
      ModelRow{"iges igs", {"an IGES model", ModelRead{}, iges}},
      ModelRow{"blend", {"a Blender scene", ModelRead{}, blender}},
      ModelRow{"abc", {"an Alembic scene", ModelRead{}, alembic}},
      ModelRow{"3ds", {"a 3DS model", ModelRead{}, studio}},
      ModelRow{"lwo", {"a LightWave model", ModelRead{}, lightwave}},
  };
} // namespace

std::optional<luciole::ModelFormat> luciole::modelFormat(std::string_view fileName) {
  const auto extension = formats::lowerExtension(fileName);
  const auto* const row = std::ranges::find_if(kModelFormats, [&](const ModelRow& candidate) {
    return formats::wordListed(candidate.extensions, extension);
  });
  return row != kModelFormats.end() ? std::optional(row->format) : std::nullopt;
}

std::optional<luciole::MeshFormat> luciole::meshFormat(std::string_view fileName) {
  const auto format = modelFormat(fileName);
  return format ? format->reader : std::nullopt;
}
