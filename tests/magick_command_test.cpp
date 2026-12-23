#include "test_check.h"
#include "thumbnails/magick_picture.h"

#include <algorithm>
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
        "128x128>",      "-colorspace", "sRGB", "-depth",       "8",      "-strip",   "pam:-",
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

  // The private policy denies everything first and ends with the allow list, in that order: a later rule wins.
  void policyDeniesThenAllows() {
    const std::string policy(luciole::magickPolicy());
    std::vector<std::string> rules;
    for (std::size_t at = policy.find("<policy "); at != std::string::npos; at = policy.find("<policy ", at + 1)) {
      rules.push_back(policy.substr(at, policy.find("/>", at) - at));
    }
    TEST_CHECK(rules.size() > 3);
    const auto position = [&](const std::string& rule) {
      const auto found = std::ranges::find_if(rules, [&](const std::string& item) { return item.contains(rule); });
      TEST_CHECK(found != rules.end());
      return found - rules.begin();
    };
    const auto denyAll = position("domain=\"coder\" rights=\"none\" pattern=\"*\"");
    const auto readers = position("rights=\"read\" pattern=\"{PSD,JNG,MIFF,PCD,PICT,TIFF,PNG,JPEG}\"");
    const auto writer = position("rights=\"write\" pattern=\"{PAM,PNM}\"");
    TEST_CHECK(denyAll < readers && readers < writer);
    // The allow list is the end of the policy, and nothing else gives a right.
    TEST_CHECK(static_cast<std::size_t>(writer) == rules.size() - 1);
    for (const auto& rule : rules) {
      TEST_CHECK(!rule.contains("rights=\"read\"") || rule.contains("{PSD,JNG,MIFF,PCD,PICT,TIFF,PNG,JPEG}"));
      TEST_CHECK(!rule.contains("rights=\"write\"") || rule.contains("{PAM,PNM}"));
      TEST_CHECK(!rule.contains("rights=\"read|write\"") && !rule.contains("rights=\"all\""));
    }
    for (const char* denied :
         {"domain=\"delegate\" rights=\"none\" pattern=\"*\"", "domain=\"filter\" rights=\"none\" pattern=\"*\"",
          "domain=\"path\" rights=\"none\" pattern=\"@*\"", "domain=\"path\" rights=\"none\" pattern=\"|*\""}) {
      (void)position(denied);
    }
    // No reader of a language that runs, of a vector page or of a float format with layers is in the list.
    for (const char* name : {"PS", "EPS", "PDF", "EXR", "MSL", "MVG", "SVG", "URL", "HTTP", "TEXT", "LABEL"}) {
      TEST_CHECK(
          !rules[static_cast<std::size_t>(readers)].contains(std::string(",") + name + ",")
          && !rules[static_cast<std::size_t>(readers)].contains(std::string("{") + name + ",")
          && !rules[static_cast<std::size_t>(readers)].contains(std::string(",") + name + "}")
      );
    }
  }

  // Whether a refused TIFF goes to ImageMagick: it starts as a TIFF and the loader said it does not support the form.
  void tiffRetryDecision() {
    const std::string form = "GdkPixbuf: Remote error: The encoder or decoder for Tiff does not support the color type";
    const std::string damage = "GdkPixbuf: Remote error: failed to fill whole buffer";
    for (const auto head :
         {std::string_view("II*\0", 4), std::string_view("MM\0*", 4), std::string_view("II+\0", 4),
          std::string_view("MM\0+", 4)}) {
      TEST_CHECK(luciole::refusedTiffIsTried(form, head));
      TEST_CHECK(!luciole::refusedTiffIsTried(damage, head));
      TEST_CHECK(!luciole::refusedTiffIsTried("", head));
    }
    for (const auto head :
         {std::string_view("\x89PNG", 4), std::string_view("8BPS", 4), std::string_view("II*", 3),
          std::string_view("II\0*", 4), std::string_view("IM*\0", 4), std::string_view()}) {
      TEST_CHECK(!luciole::refusedTiffIsTried(form, head));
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
          "application/pdf", "application/eps", "application/x-eps", "image/aces", "image/x-exr-multipart",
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
  tiffRetryDecision();
  policyDeniesThenAllows();
  std::println("magick-command: all checks passed");
  return 0;
}
