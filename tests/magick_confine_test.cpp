#include "magick_support.h"
#include "thumbnails/magick_picture.h"
#include "thumbnails/thumbnail_worker.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <span>
#include <sstream>
#include <sys/wait.h>
#include <thread>

// What confines ImageMagick: the private policy, the refusals, and the end of the process tree with the helper.
namespace {
  using namespace luciole::test::magick;
  using luciole::ImageFailure;
  using luciole::test::table::TemporaryFolder;
  namespace fs = std::filesystem;

  luciole::MagickRun run(const fs::path& input, std::vector<std::string> arguments) {
    const luciole::Fd file(::open(input.c_str(), O_RDONLY | O_CLOEXEC));
    TEST_CHECK(file.valid());
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    return luciole::runMagick(arguments, file.get(), cancel.get(), 1U << 20);
  }

  std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
  }

  void onlyThePrivatePolicyIsInForce(const TemporaryFolder& folder) {
    const auto input = folder.path() / "any";
    writeBytes(input, flatPsd());
    const auto listing = run(input, {"-list", "policy"});
    TEST_CHECK(listing.status.has_value());
    // One policy file, the private one, and ImageMagick's own empty built-in entry: the system's configuration is not
    // in the sandbox.
    std::size_t files = 0;
    for (auto at = listing.output.find("Path: "); at != std::string::npos; at = listing.output.find("Path: ", at + 1)) {
      ++files;
      const auto line = listing.output.substr(at, listing.output.find('\n', at) - at);
      TEST_CHECK(line == "Path: /policy/policy.xml" || line == "Path: [built-in]");
    }
    TEST_CHECK(files == 2);
    TEST_CHECK(listing.output.contains("Path: /policy/policy.xml"));
    for (const char* limit : {"list-length", "disk", "thread", "time", "width", "height", "area", "memory", "map"}) {
      TEST_CHECK(listing.output.contains(std::string("name: ") + limit));
    }
    // Everything is denied, then the readers in use and the one writer allowed.
    TEST_CHECK(listing.output.contains("rights: None"));
    TEST_CHECK(listing.output.contains("pattern: {PSD,JNG,MIFF,PCD,PICT,TIFF,PNG,JPEG}"));
    TEST_CHECK(listing.output.contains("pattern: {PAM,PNM}"));
    TEST_CHECK(!listing.output.contains("PostScript") && !listing.output.contains("{EPS"));
  }

  void everythingElseIsDenied(const TemporaryFolder& folder) {
    const auto input = folder.path() / "any";
    writeBytes(input, flatPsd());
    // Coders that interpret a program, fetch, draw, or read what the policy does not list: each is refused by name, or
    // has no delegate to read it. (A coder that can only write is no prefix to read by: the file's own bytes decide.)
    for (const char* coder :
         {"ps",   "eps",   "pdf",  "epdf",   "msl",   "mvg",      "svg",       "text",      "label", "caption", "url",
          "http", "https", "xc",   "inline", "pango", "gradient", "pattern",   "clipboard", "scan",  "x",       "exr",
          "gif",  "webp",  "heic", "jp2",    "bmp",   "png8",     "ephemeral", "fd",        "vid"}) {
      const auto result = run(input, {std::string(coder) + ":/input", "pam:-"});
      const bool refused = result.errors.contains("not authorized by the security policy")
          || result.errors.contains("no decode delegate");
      if (result.status.has_value() || !refused) {
        std::println(stderr, "{}: {} / {}", coder, result.status ? "ran" : result.status.error(), result.errors);
      }
      TEST_CHECK(!result.status.has_value());
      TEST_CHECK(refused);
    }
    // The path forms that read a list of names or run a command.
    for (const char* form : {"@/input", "|id"}) {
      const auto result = run(input, {form, "pam:-"});
      TEST_CHECK(!result.status.has_value());
      TEST_CHECK(result.output.empty());
    }
    // Writing anything but PAM to the output the application reads.
    for (const char* target : {"png:-", "psd:-", "miff:-", "tiff:-", "jpeg:-", "jng:-"}) {
      const auto result = run(input, {"psd:/input", target});
      TEST_CHECK(!result.status.has_value());
      TEST_CHECK(result.output.empty());
      TEST_CHECK(result.errors.contains("not authorized by the security policy"));
    }
    // A coder the policy reads reads the file the application names, which is the only one in the sandbox.
    const auto outside = run(input, {"psd:/etc/passwd", "pam:-"});
    TEST_CHECK(!outside.status.has_value());
    TEST_CHECK(!outside.errors.contains("not authorized"));
    TEST_CHECK(outside.output.empty());
  }

  void aFileOfAnotherKindIsRefused(const TemporaryFolder& folder) {
    const auto marker = folder.path() / "ran";
    const std::string postscript = "%!PS-Adobe-3.0\n(" + marker.native() + ") (w) file closefile\nshowpage\n";
    const std::string msl = "<?xml version=\"1.0\"?><image><read filename=\"/input\"/><write filename=\""
        + marker.native()
        + "\"/></image>";
    for (const auto& [name, mime] :
         {std::pair{"ps.psd", "image/vnd.adobe.photoshop"}, std::pair{"ps.tif", "image/tiff"},
          std::pair{"ps.miff", "image/x-miff"}, std::pair{"ps.pict", "image/x-pict"}}) {
      for (const auto& text : {postscript, msl}) {
        const auto path = folder.path() / name;
        luciole::test::table::writeFile(path, text);
        const auto image = render(path, mime);
        TEST_CHECK(!image.has_value());
        TEST_CHECK(luciole::imageFailureOf(image.error()) == ImageFailure::Unreadable);
        TEST_CHECK(!fs::exists(marker));
      }
    }
  }

  own::Bytes psdOfSize(std::uint32_t width, std::uint32_t height) {
    own::Bytes out;
    own::put(out, "8BPS");
    own::be16(out, 1);
    out.insert(out.end(), 6, 0);
    own::be16(out, 3);
    own::be32(out, height);
    own::be32(out, width);
    own::be16(out, 8);
    own::be16(out, 3);
    for (int section = 0; section < 3; ++section) {
      own::be32(out, 0);
    }
    own::be16(out, 0);
    return out;
  }

  void bombsAndLimits(const TemporaryFolder& folder) {
    // A header that states more than the policy allows, with no pixels behind it.
    for (const auto& [width, height] :
         {std::pair{20000U, 20000U}, std::pair{16000U, 16000U}, std::pair{10000U, 10000U}}) {
      const auto path = folder.path() / "bomb.psd";
      writeBytes(path, psdOfSize(width, height));
      const auto image = render(path, "image/vnd.adobe.photoshop");
      if (image) {
        std::println(stderr, "{}x{} decoded", width, height);
      }
      TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::TooLarge);
    }
    // A file over the cap is not given to ImageMagick at all.
    const auto large = folder.path() / "large.psd";
    auto bytes = flatPsd();
    bytes.resize(2U * 1024U * 1024U);
    writeBytes(large, bytes);
    luciole::ThumbnailOptions options;
    options.maxFileMiB = 1;
    TEST_CHECK(!render(large, "image/vnd.adobe.photoshop", 64, options).has_value());
    // Damage is damage.
    const auto cut = folder.path() / "cut.psd";
    const auto whole = flatPsd();
    writeBytes(cut, own::Bytes(whole.begin(), whole.begin() + 30));
    const auto image = render(cut, "image/vnd.adobe.photoshop");
    TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::Unreadable);
  }

  // The processes that run `sleep` for `seconds`: the command line is exactly that.
  int processesWith(std::string_view seconds) {
    const std::string wanted = std::string("sleep\0", 6) + std::string(seconds) + '\0';
    int count = 0;
    for (const auto& entry : fs::directory_iterator("/proc")) {
      const auto name = entry.path().filename().string();
      if (name.find_first_not_of("0123456789") != std::string::npos) {
        continue;
      }
      const auto line = slurp(entry.path() / "cmdline");
      if (line == wanted) {
        ++count;
      }
    }
    return count;
  }

  bool gone(std::string_view seconds) {
    for (int i = 0; i < 40; ++i) {
      if (processesWith(seconds) == 0) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
  }

  // The scan finds a process that runs and loses it when it ends, so that "gone" below means something.
  void theScanSeesProcesses() {
    const char* argv[]{"sleep", "64.9", nullptr};
    GPid pid = 0;
    TEST_CHECK(g_spawn_async(
        nullptr, const_cast<char**>(argv), nullptr,
        static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD), nullptr, nullptr, &pid, nullptr
    ));
    TEST_CHECK(processesWith("64.9") == 1);
    TEST_CHECK(::kill(pid, SIGKILL) == 0);
    gint status = 0;
    TEST_CHECK(::waitpid(pid, &status, 0) == pid);
    g_spawn_close_pid(pid);
    TEST_CHECK(gone("64.9"));
  }

  // A `magick` that never ends, in a folder put first on the path.
  fs::path sleepingMagick(const TemporaryFolder& folder, std::string_view seconds) {
    const auto bin = folder.path() / ("bin-" + std::string(seconds));
    fs::create_directories(bin);
    luciole::test::table::writeFile(bin / "magick", "#!/usr/bin/sh\nexec sleep " + std::string(seconds) + "\n");
    TEST_CHECK(::chmod((bin / "magick").c_str(), 0755) == 0);
    return bin;
  }

  void theTreeEndsAtTheWallClockLimit(const TemporaryFolder& folder) {
    TEST_CHECK(setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "1500", 1) == 0);
    const auto original = std::string(std::getenv("PATH"));
    const auto bin = sleepingMagick(folder, "61.7");
    TEST_CHECK(setenv("PATH", (bin.native() + ":" + original).c_str(), 1) == 0);
    const auto input = folder.path() / "any.psd";
    writeBytes(input, flatPsd());
    const luciole::Fd file(::open(input.c_str(), O_RDONLY | O_CLOEXEC));
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    const auto started = std::chrono::steady_clock::now();
    const auto image = luciole::decodeMagickPicture(file.get(), "image/vnd.adobe.photoshop", 64, cancel.get());
    TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::TimedOut);
    TEST_CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
    TEST_CHECK(gone("61.7"));
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
    unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
  }

  void theTreeEndsWithTheHelper(const TemporaryFolder& folder) {
    const auto original = std::string(std::getenv("PATH"));
    const auto bin = sleepingMagick(folder, "62.7");
    TEST_CHECK(setenv("PATH", (bin.native() + ":" + original).c_str(), 1) == 0);
    // The service stops the helper at its limit, which is the shorter of the two.
    TEST_CHECK(setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "1500", 1) == 0);
    const auto input = folder.path() / "any2.psd";
    writeBytes(input, flatPsd());
    const auto image = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::TimedOut);
    TEST_CHECK(gone("62.7"));
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
    unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
  }

  // A folder first on the path whose `magick` runs the installed one, except that `-list policy` ends as `listing` says
  // (a shell command for the sandbox); the installed `bwrap` is linked beside it.
  fs::path magickWithListing(
      const TemporaryFolder& folder, std::string_view name, std::string_view listing,
      std::string_view decode = "exec /usr/bin/magick \"$@\""
  ) {
    const auto bin = folder.path() / name;
    fs::create_directories(bin);
    luciole::test::table::writeFile(
        bin / "magick",
        "#!/usr/bin/sh\nif [ \"$1\" = -list ] && [ \"$2\" = policy ]; then\n"
            + std::string(listing)
            + "\n  exit 0\nfi\n"
            + std::string(decode)
            + "\n"
    );
    TEST_CHECK(::chmod((bin / "magick").c_str(), 0755) == 0);
    const luciole::GString bwrap(g_find_program_in_path("bwrap"));
    TEST_CHECK(bwrap != nullptr);
    fs::create_symlink(bwrap.get(), bin / "bwrap");
    return bin;
  }

  // The picture is not decoded unless the private policy is the only one in force: a second policy file in the
  // sandbox, no private one, a listing that does not end or that cannot be read are each the sandbox sentence.
  void aPolicyThatIsNotThePrivateOneFailsClosed(const TemporaryFolder& folder) {
    const auto original = std::string(std::getenv("PATH"));
    const auto input = folder.path() / "policy.psd";
    writeBytes(input, flatPsd());
    struct Case {
      const char* name;
      std::string listing;
    };
    const std::string real = "  /usr/bin/magick \"$@\"";
    for (const auto& item :
         {Case{"second", real + "\n  printf 'Path: /usr/share/ImageMagick-7/policy.xml\\n  Policy: Coder\\n'"},
          Case{"third", real + "\n  printf 'Path: [built-in]\\n'\n  printf 'Path: /etc/ImageMagick-7/policy.xml\\n'"},
          Case{"none", "  printf '\\nPath: [built-in]\\n  Policy: Undefined\\n'"}, Case{"empty", "  :"},
          Case{"endless", real + "\n  printf '%0300000d' 0"},
          Case{"broken", "  echo 'magick: listing failed' >&2\n  exit 3"}}) {
      const auto bin = magickWithListing(folder, std::string("policy-") + item.name, item.listing);
      TEST_CHECK(setenv("PATH", bin.c_str(), 1) == 0);
      const auto image = render(input, "image/vnd.adobe.photoshop");
      if (image || luciole::imageFailureOf(image.error()) != ImageFailure::Unsupported) {
        std::println(stderr, "{}: {}", item.name, image ? "decoded" : image.error());
      }
      TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::Unsupported);
      TEST_CHECK(image.error().contains("sandbox"));
    }
    // The same stub with the installed program's own listing reads the picture.
    const auto bin = magickWithListing(folder, "policy-same", real);
    TEST_CHECK(setenv("PATH", bin.c_str(), 1) == 0);
    const auto image = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(image.has_value());
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
  }

  // A step the policy refuses is said as a refusal, not as a damaged file: the stub asks the installed program, in the
  // real sandbox, to write PPM, which the private policy does not allow.
  void aRefusedStepIsNotADamagedFile(const TemporaryFolder& folder) {
    const auto original = std::string(std::getenv("PATH"));
    const auto input = folder.path() / "refused.psd";
    writeBytes(input, flatPsd());
    const auto bin = magickWithListing(
        folder, "policy-refuses", "  exec /usr/bin/magick \"$@\"",
        "for a in \"$@\"; do shift; case \"$a\" in pam:-) set -- \"$@\" ppm:- ;; *) set -- \"$@\" \"$a\" ;; esac; "
        "done\n"
        "exec /usr/bin/magick \"$@\""
    );
    TEST_CHECK(setenv("PATH", bin.c_str(), 1) == 0);
    const auto image = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::Refused);
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
  }

  // Output past the cap ends the process with a signal and an empty error stream: the picture is too large, not
  // damaged.
  void outputPastTheCapIsTooLarge(const TemporaryFolder& folder) {
    const auto original = std::string(std::getenv("PATH"));
    const auto input = folder.path() / "cap.psd";
    writeBytes(input, flatPsd());
    const auto bin = magickWithListing(folder, "cap", "  /usr/bin/magick \"$@\"", "printf '%0300000d' 0");
    TEST_CHECK(setenv("PATH", bin.c_str(), 1) == 0);
    const auto image = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::TooLarge);
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
  }

  void missingProgramsAndASandboxThatCannotRun(const TemporaryFolder& folder) {
    const auto original = std::string(std::getenv("PATH"));
    const auto input = folder.path() / "any3.psd";
    writeBytes(input, flatPsd());
    const luciole::GString magickPath(g_find_program_in_path("magick")), bwrapPath(g_find_program_in_path("bwrap"));
    const auto only = [&](const char* name) {
      const auto bin = folder.path() / (std::string("only-") + name);
      fs::create_directories(bin);
      const auto& found = std::string_view(name) == "magick" ? magickPath : bwrapPath;
      TEST_CHECK(found != nullptr);
      std::error_code error;
      fs::create_symlink(found.get(), bin / name, error);
      TEST_CHECK(!error);
      TEST_CHECK(setenv("PATH", bin.c_str(), 1) == 0);
    };
    only("magick");
    const auto noBwrap = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(!noBwrap && luciole::imageFailureOf(noBwrap.error()) == ImageFailure::Unsupported);
    TEST_CHECK(noBwrap.error().contains("bwrap"));
    only("bwrap");
    const auto noMagick = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(!noMagick && luciole::imageFailureOf(noMagick.error()) == ImageFailure::Unsupported);
    TEST_CHECK(noMagick.error().contains("magick"));
    // A program the sandbox cannot start: Bubblewrap reports it, and the sentence says the sandbox did not run it.
    const auto broken = folder.path() / "broken";
    fs::create_directories(broken);
    luciole::test::table::writeFile(broken / "magick", "#!/nonexistent/interpreter\n");
    TEST_CHECK(::chmod((broken / "magick").c_str(), 0755) == 0);
    fs::create_symlink(bwrapPath.get(), broken / "bwrap");
    TEST_CHECK(setenv("PATH", broken.c_str(), 1) == 0);
    const auto cannot = render(input, "image/vnd.adobe.photoshop");
    TEST_CHECK(!cannot && luciole::imageFailureOf(cannot.error()) == ImageFailure::Unsupported);
    TEST_CHECK(cannot.error().contains("sandbox"));
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
  }
} // namespace

int main(int argc, char** argv) {
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!toolsWork()) {
    std::println("magick-confine: skipped, ImageMagick and a working Bubblewrap are needed");
    return kSkipped;
  }
  const TemporaryFolder folder;
  onlyThePrivatePolicyIsInForce(folder);
  everythingElseIsDenied(folder);
  aFileOfAnotherKindIsRefused(folder);
  bombsAndLimits(folder);
  theScanSeesProcesses();
  theTreeEndsAtTheWallClockLimit(folder);
  theTreeEndsWithTheHelper(folder);
  aPolicyThatIsNotThePrivateOneFailsClosed(folder);
  aRefusedStepIsNotADamagedFile(folder);
  outputPastTheCapIsTooLarge(folder);
  missingProgramsAndASandboxThatCannotRun(folder);
  std::println("magick-confine: all checks passed");
  return 0;
}
