#pragma once

#include "fs/gio_ptr.h"
#include "test_check.h"
#include "thumbnails/thumbnail_codec.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <gio/gio.h>
#include <glib.h>
#include <string>
#include <sys/stat.h>
#include <vector>

// Real installed thumbnailers for the tests: a `.thumbnailer` entry and a small helper program registered under a
// private data folder, run by the service under Bubblewrap.
namespace luciole::test::helpers {
  namespace fs = std::filesystem;

  inline std::string pngBase64(int width, int height) {
    LoadedImageFile image{
        .rgba = std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4, 180),
        .width = width,
        .height = height
    };
    const auto bytes = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(bytes.has_value());
    const luciole::GString encoded(g_base64_encode(bytes->data(), bytes->size()));
    return encoded.get();
  }

  inline void writeFile(const fs::path& path, const std::string& text, mode_t mode = 0644) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    TEST_CHECK(::chmod(path.c_str(), mode) == 0);
  }

  // A helper program with the shell `body`, registered under `data` for `mime`. It is called with the output path
  // first and the source second.
  inline void install(const fs::path& data, const std::string& name, const std::string& mime, const std::string& body) {
    const auto programs = data / "helper-programs";
    fs::create_directories(programs);
    fs::create_directories(data / "thumbnailers");
    const auto program = programs / name;
    writeFile(program, "#!/bin/sh\n" + body, 0755);
    writeFile(
        data / "thumbnailers" / (name + ".thumbnailer"),
        std::format("[Thumbnailer Entry]\nTryExec={0}\nExec={0} %o %i\nMimeType={1};\n", program.native(), mime)
    );
  }

  // The body of a helper that writes a picture of this size.
  inline std::string picture(int width, int height) {
    return "base64 -d > \"$1\" <<'EOF'\n" + pngBase64(width, height) + "\nEOF\n";
  }

  // Whether Bubblewrap runs here: without it no installed thumbnailer does.
  inline bool sandboxWorks() {
    const luciole::GString sandbox(g_find_program_in_path("bwrap"));
    const luciole::GString shell(g_find_program_in_path("sh"));
    const luciole::GioPtr<GSubprocess> probe(
        sandbox && shell ? g_subprocess_new(
                               G_SUBPROCESS_FLAGS_STDERR_SILENCE, nullptr, sandbox.get(), "--unshare-all", "--ro-bind",
                               "/", "/", "--", shell.get(), "-c", "exit 0", nullptr
                           )
                         : nullptr
    );
    return probe && g_subprocess_wait_check(probe.get(), nullptr, nullptr);
  }

  // The system's type of a file with this name and these first bytes.
  inline std::string mimeOf(const std::string& name, const std::string& bytes) {
    const luciole::GString guessed(
        g_content_type_guess(name.c_str(), reinterpret_cast<const guchar*>(bytes.data()), bytes.size(), nullptr)
    );
    const luciole::GString mime(guessed ? g_content_type_get_mime_type(guessed.get()) : nullptr);
    return mime ? mime.get() : "";
  }
} // namespace luciole::test::helpers
