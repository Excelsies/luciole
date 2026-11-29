#include "thumbnails/mesh_preview.h"

#include <algorithm>
#include <array>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>

// The 3D formats the previews know by name, with a reader for some of them.
namespace {
  using ModelRead = std::optional<luciole::MeshFormat>;
  struct ModelRow {
    std::string_view extensions; // space separated, lowercase
    luciole::ModelFormat format;
  };
  // Every 3D format the previews know by name. The readers are the first five rows.
  const std::array kModelFormats{
      ModelRow{"stl", {"an STL model", luciole::MeshFormat::Stl}},
      ModelRow{"obj", {"an OBJ model", luciole::MeshFormat::Obj}},
      ModelRow{"ply", {"a PLY model", luciole::MeshFormat::Ply}},
      ModelRow{"gltf glb", {"a glTF model", luciole::MeshFormat::Gltf}},
      ModelRow{"fbx", {"an FBX model", ModelRead{}}},
      ModelRow{"dae", {"a COLLADA model", ModelRead{}}},
      ModelRow{"3mf", {"a 3MF model", ModelRead{}}},
      ModelRow{"usd usda usdc usdz", {"a USD scene", ModelRead{}}},
      ModelRow{"x3d x3db x3dv", {"an X3D model", ModelRead{}}},
      ModelRow{"wrl vrml", {"a VRML model", ModelRead{}}},
      ModelRow{"off", {"an OFF model", ModelRead{}}},
      ModelRow{"amf", {"an AMF model", ModelRead{}}},
      ModelRow{"dxf", {"a DXF drawing", ModelRead{}}},
      ModelRow{"step stp", {"a STEP model", ModelRead{}}},
      ModelRow{"iges igs", {"an IGES model", ModelRead{}}},
      ModelRow{"blend", {"a Blender scene", ModelRead{}}},
      ModelRow{"abc", {"an Alembic scene", ModelRead{}}},
      ModelRow{"3ds", {"a 3DS model", ModelRead{}}},
      ModelRow{"lwo", {"a LightWave model", ModelRead{}}},
  };
} // namespace

std::optional<luciole::ModelFormat> luciole::modelFormat(std::string_view fileName) {
  const std::size_t dot = fileName.rfind('.');
  if (dot == std::string_view::npos || dot == 0) {
    return std::nullopt;
  }
  std::string extension(fileName.substr(dot + 1));
  std::ranges::transform(extension, extension.begin(), [](unsigned char c) {
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  });
  const auto* const row = std::ranges::find_if(kModelFormats, [&](const ModelRow& candidate) {
    return std::ranges::any_of(std::views::split(candidate.extensions, ' '), [&](auto word) {
      return std::string_view(word.begin(), word.end()) == extension;
    });
  });
  return row != kModelFormats.end() ? std::optional(row->format) : std::nullopt;
}

std::optional<luciole::MeshFormat> luciole::meshFormat(std::string_view fileName) {
  const auto format = modelFormat(fileName);
  return format ? format->reader : std::nullopt;
}
