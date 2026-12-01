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

  bool fbx(Head head) { return starts(head, "Kaydara FBX Binary") || starts(head, "; FBX"); } // check-i18n:ignore-line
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
    const auto name = head.find_first_not_of("SCN4n"); // check-i18n:ignore-line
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
    return starts(text, "AutoCAD Binary DXF")                                 // check-i18n:ignore-line
        || (starts(text, "0") && starts(trimmed(text.substr(1)), "SECTION")); // check-i18n:ignore-line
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
  bool alembic(Head head) {
    return starts(head, "Ogawa") || starts(head, "\x89HDF\r\n\x1a\n"); // check-i18n:ignore-line
  }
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
      ModelRow{"stl", {"", MeshFormat::Stl, nullptr}},
      ModelRow{"obj", {"", MeshFormat::Obj, nullptr}},
      ModelRow{"ply", {"", MeshFormat::Ply, nullptr}},
      ModelRow{"gltf glb", {"", MeshFormat::Gltf, nullptr}},
      ModelRow{"fbx", {"thumbnails.model-formats.fbx-model", ModelRead{}, fbx}},
      ModelRow{"dae", {"thumbnails.model-formats.collada-model", ModelRead{}, collada}},
      ModelRow{"3mf", {"thumbnails.model-formats.3mf-model", ModelRead{}, zip}},
      ModelRow{"usd usda usdc usdz", {"thumbnails.model-formats.usd-scene", ModelRead{}, usd}},
      ModelRow{"x3d x3db x3dv", {"thumbnails.model-formats.x3d-model", ModelRead{}, x3d}},
      ModelRow{"wrl vrml", {"thumbnails.model-formats.vrml-model", ModelRead{}, vrml}},
      ModelRow{"off", {"thumbnails.model-formats.off-model", ModelRead{}, off}},
      ModelRow{"amf", {"thumbnails.model-formats.amf-model", ModelRead{}, amf}},
      ModelRow{"dxf", {"thumbnails.model-formats.dxf-drawing", ModelRead{}, dxf}},
      ModelRow{"step stp", {"thumbnails.model-formats.step-model", ModelRead{}, step}},
      ModelRow{"iges igs", {"thumbnails.model-formats.iges-model", ModelRead{}, iges}},
      ModelRow{"blend", {"thumbnails.model-formats.blender-scene", ModelRead{}, blender}},
      ModelRow{"abc", {"thumbnails.model-formats.alembic-scene", ModelRead{}, alembic}},
      ModelRow{"3ds", {"thumbnails.model-formats.3ds-model", ModelRead{}, studio}},
      ModelRow{"lwo", {"thumbnails.model-formats.lightwave-model", ModelRead{}, lightwave}},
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
