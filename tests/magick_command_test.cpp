#include "test_check.h"
#include "thumbnails/magick_picture.h"

#include <print>
#include <string>
#include <vector>

// The command that runs ImageMagick for a picture, as data: what the sandbox is given and what the program is told.
namespace {
  using luciole::MagickTools;

  void sandboxArguments() {
    const MagickTools tools{.bwrap = "/usr/bin/bwrap", .magick = "/usr/bin/magick"};
    const std::vector<std::string> expected{
        "/usr/bin/bwrap",
        "--unshare-all",
        "--die-with-parent",
        "--new-session",
        "--clearenv",
        "--ro-bind",
        "/usr",
        "/usr",
        "--ro-bind-try",
        "/lib",
        "/lib",
        "--ro-bind-try",
        "/lib64",
        "/lib64",
        "--ro-bind-data",
        "4",
        "/policy/policy.xml",
        "--ro-bind",
        "/proc/self/fd/3",
        "/input",
        "--setenv",
        "MAGICK_CONFIGURE_PATH",
        "/policy",
        "--setenv",
        "OMP_NUM_THREADS",
        "1",
        "--",
        "/usr/bin/magick",
        "-version",
    };
    TEST_CHECK(luciole::magickCommand(tools, {"-version"}) == expected);
  }

  // A program outside the system folders is bound read-only, as the installed thumbnailers' programs are.
  void programOutsideTheSystem() {
    const MagickTools tools{.bwrap = "/usr/bin/bwrap", .magick = "/opt/tools/magick"};
    const auto command = luciole::magickCommand(tools, {"-version"});
    const std::vector<std::string> tail{"--ro-bind", "/opt/tools/magick", "/opt/tools/magick",
                                        "--",        "/opt/tools/magick", "-version"};
    TEST_CHECK(command.size() > tail.size());
    TEST_CHECK(std::equal(tail.begin(), tail.end(), command.end() - static_cast<std::ptrdiff_t>(tail.size())));
    // Everything else is the same as for a program under /usr.
    const MagickTools system{.bwrap = "/usr/bin/bwrap", .magick = "/usr/bin/magick"};
    TEST_CHECK(luciole::magickCommand(system, {"-version"}).size() + 3 == command.size());
  }

  void pictureArguments() {
    const std::vector<std::string> expected{
        "psd:/input[0]", "-delete",     "1--1", "-auto-orient", "-print", "%w %h\\n", "-resize",
        "128x128>",      "-colorspace", "sRGB", "-depth",       "8",      "pam:-",
    };
    TEST_CHECK(luciole::magickPictureArguments("psd", 128) == expected);
    TEST_CHECK(luciole::magickPictureArguments("pict", 2048).at(7) == "2048x2048>");
    // The first scene is asked for where it is the first picture; a Photo CD's scene 0 is its smallest size.
    for (const char* coder : {"psd", "miff", "tiff"}) {
      TEST_CHECK(luciole::magickPictureArguments(coder, 64).front() == std::string(coder) + ":/input[0]");
    }
    for (const char* coder : {"jng", "pcd", "pict"}) {
      TEST_CHECK(luciole::magickPictureArguments(coder, 64).front() == std::string(coder) + ":/input");
    }
  }

  void coderOfTypes() {
    TEST_CHECK(luciole::magickCoder("image/vnd.adobe.photoshop") == "psd");
    TEST_CHECK(luciole::magickCoder("image/x-psd") == "psd");
    TEST_CHECK(luciole::magickCoder("image/x-jng") == "jng");
    TEST_CHECK(luciole::magickCoder("image/x-miff") == "miff");
    TEST_CHECK(luciole::magickCoder("image/x-photo-cd") == "pcd");
    TEST_CHECK(luciole::magickCoder("image/x-pict") == "pict");
    TEST_CHECK(luciole::magickCoder("image/tiff") == "tiff");
    // Never a coder the policy does not read, and never a name from the caller.
    for (const char* type :
         {"image/png", "image/svg+xml", "application/postscript", "image/x-eps", "text/plain", "image/x-exr",
          "psd:/etc/passwd", ""}) {
      TEST_CHECK(!luciole::magickCoder(type).has_value());
    }
  }
} // namespace

int main() {
  sandboxArguments();
  programOutsideTheSystem();
  pictureArguments();
  coderOfTypes();
  std::println("magick-command: all checks passed");
  return 0;
}
