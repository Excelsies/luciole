#include "fs/cancel_token.h"
#include "fs/location.h"
#include "i18n/i18n.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/mesh_preview.h"

#include <filesystem>
#include <fstream>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A glTF model whose geometry is all compressed says so, instead of saying it has no triangles.
namespace {
  luciole::MeshPreview load(const luciole::test::TempFolder& folder, std::string_view name, std::string_view json) {
    const auto file = folder.path() / name;
    std::ofstream(file, std::ios::binary) << json;
    return luciole::loadMeshPreview(luciole::Location::fromPath(file.native()), {});
  }

  void dracoGeometryIsNamed() {
    const luciole::test::TempFolder folder("luciole-mesh-compressed");
    const auto draco = load(
        folder, "draco.gltf",
        R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_draco_mesh_compression"],)"
        R"("extensionsRequired":["KHR_draco_mesh_compression"],"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"extensions":)"
        R"({"KHR_draco_mesh_compression":{"bufferView":0,"attributes":{"POSITION":0}}}}]}]})"
    );
    TEST_CHECK(!draco && draco.error() == i18n::tr(luciole::kMeshCompressedKey));
    TEST_CHECK(i18n::tr(luciole::kMeshCompressedKey).contains("Draco"));
    // A model with no geometry at all keeps its own sentence.
    const auto empty =
        load(folder, "empty.gltf", R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{}]})");
    TEST_CHECK(!empty && empty.error() == "This model has no triangles to show.");
  }

  // Every 3D format is known by name; those without a reader say so and a reader is added by giving its row one.
  void knownFormatsWithoutReaders() {
    for (const std::string_view name : {"a.stl", "a.OBJ", "a.ply", "a.gltf", "a.glb"}) {
      const auto format = luciole::modelFormat(name);
      TEST_CHECK(format && format->reader);
    }
    for (const std::string_view name :
         {"a.fbx", "a.dae", "a.3mf",  "a.usd", "a.usda", "a.usdc", "a.usdz",  "a.x3d", "a.wrl", "a.off",
          "a.amf", "a.dxf", "a.step", "a.stp", "a.iges", "a.igs",  "a.blend", "a.abc", "a.3ds", "a.lwo"}) {
      const auto format = luciole::modelFormat(name);
      TEST_CHECK(format && !format->reader && !luciole::meshFormat(name));
    }
    TEST_CHECK(
        i18n::tr(luciole::modelFormat("a.FBX")->noticeKey) == "This is an FBX model, which this build cannot show."
    );
    TEST_CHECK(!luciole::modelFormat("notes.txt") && !luciole::modelFormat("fbx") && !luciole::modelFormat(".fbx"));
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--mesh-preview-worker") {
    return luciole::runMeshPreviewWorker(std::span(args).subspan(1));
  }
  dracoGeometryIsNamed();
  knownFormatsWithoutReaders();
  std::println("mesh-preview-compressed: all checks passed");
  return 0;
}
