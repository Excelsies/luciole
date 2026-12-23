#include "thumbnails/magick_picture.h"

#include "fs/posix_fd.h"
#include "imaging/image_failure.h"
#include "imaging/picture_readers.h"
#include "model/thumbnail_options.h"
#include "thumbnails/provider_process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace luciole {
  namespace {
    struct CoderType {
      std::string_view type;
      std::string_view coder;
    };

    constexpr std::array kCoders{
        CoderType{"image/vnd.adobe.photoshop", "psd"},
        CoderType{"image/x-psd", "psd"},
        CoderType{"image/x-jng", "jng"},
        CoderType{"image/x-miff", "miff"},
        CoderType{"image/x-photo-cd", "pcd"},
        CoderType{"image/x-pict", "pict"},
        CoderType{"image/tiff", "tiff"},
    };

    // The wall clock of one run, inside the helper's own; ImageMagick's policy ends a decode at 5 s of its own.
    constexpr std::chrono::seconds kRunLimit{6};
    constexpr std::size_t kErrorBytes = 2048;
    constexpr std::size_t kHeaderBytes = 64;
    constexpr std::uint64_t kMaxSourceSide = 1U << 20;
    // Where the private policy is in the sandbox, and the most of ImageMagick's list of the policies in force.
    constexpr std::string_view kPolicyFile = "/policy/policy.xml";
    constexpr std::uint64_t kListingBytes = 64U * 1024U;
    constexpr std::string_view kSandboxFailure = "the sandbox for ImageMagick could not run it";

    // The program in the first absolute folder of PATH that holds an executable file of that name. An empty or relative
    // entry, and an unset PATH, name no folder: nothing is taken from the working directory.
    std::optional<std::string> findProgram(std::string_view folders, std::string_view name) {
      for (std::size_t start = 0; start <= folders.size();) {
        const auto end = std::min(folders.find(':', start), folders.size());
        const auto folder = folders.substr(start, end - start);
        if (folder.starts_with('/')) {
          const auto candidate = std::string(folder) + '/' + std::string(name);
          struct stat info{};
          if (::stat(candidate.c_str(), &info) == 0
              && S_ISREG(info.st_mode)
              && ::access(candidate.c_str(), X_OK) == 0) {
            return candidate;
          }
        }
        start = end + 1;
      }
      return std::nullopt;
    }

    // The coders whose scene 0 is the first picture of the file; asking for it leaves the layers of a Photoshop file
    // unread. (A Photo CD's scene 0 is its smallest size, so it is read whole.)
    bool readsScenes(std::string_view coder) { return coder == "psd" || coder == "miff" || coder == "tiff"; }

    // "II*\0" and "MM\0*" are TIFF, "II+\0" and "MM\0+" the big variant.
    bool isTiffHeader(std::string_view head) {
      return head.size() == 4
          && ((head.starts_with("II") && (head[2] == '*' || head[2] == '+') && head[3] == '\0')
              || (head.starts_with("MM") && head[2] == '\0' && (head[3] == '*' || head[3] == '+')));
    }

    std::string missing(std::string_view what) {
      return imageFailureMessage(
          ImageFailure::Unsupported,
          "this picture needs ImageMagick (magick) and Bubblewrap (bwrap) installed; not found: " + std::string(what)
      );
    }

    // The first `limit` bytes of the memory file.
    std::string readStart(int fd, std::size_t limit) {
      struct stat info{};
      if (::fstat(fd, &info) < 0) {
        return {};
      }
      limit = std::min<std::size_t>(limit, static_cast<std::size_t>(info.st_size));
      std::string text(limit, '\0');
      std::size_t have = 0;
      while (have < limit) {
        const auto count = ::pread(fd, text.data() + have, limit - have, static_cast<off_t>(have));
        if (count <= 0) {
          break;
        }
        have += static_cast<std::size_t>(count);
      }
      text.resize(have);
      return text;
    }

    // The message for a run that ended badly, from what the sandbox or ImageMagick said.
    std::string failureOf(std::string_view errors) {
      const auto has = [&](std::string_view part) { return errors.contains(part); };
      if (errors.starts_with("bwrap:")) {
        return imageFailureMessage(ImageFailure::Unsupported, kSandboxFailure);
      }
      if (has("exceeds limit") || has("cache resources exhausted") || has("memory allocation failed")) {
        return imageFailureMessage(ImageFailure::TooLarge, "the picture is larger than ImageMagick may decode here");
      }
      if (has("time limit")) {
        return imageFailureMessage(ImageFailure::TimedOut, "ImageMagick took too long");
      }
      if (has("not authorized by the security policy")) {
        return imageFailureMessage(ImageFailure::Refused, "the safety rules of the reader do not allow this format");
      }
      return "ImageMagick did not read the picture";
    }
  } // namespace

  std::expected<MagickTools, std::string> findMagickTools() {
    // A program that was found is kept while PATH is the same string, so the interface thread, which asks on every
    // selection, does not stat the folders of PATH again, and a stalled mount on it is not touched again. A program
    // not found is looked up again on the next call, which an installation while the application runs needs: with
    // none installed, each call stats every folder of PATH once.
    static std::mutex mutex;
    static std::optional<std::string> keptPath, keptMagick, keptBwrap;
    const std::scoped_lock lock(mutex);
    const char* path = std::getenv("PATH");
    const std::optional<std::string> now = path ? std::optional<std::string>(path) : std::nullopt;
    if (keptPath != now) {
      keptPath = now;
      keptMagick.reset();
      keptBwrap.reset();
    }
    if (now) {
      keptMagick = keptMagick ? keptMagick : findProgram(*now, "magick");
      keptBwrap = keptBwrap ? keptBwrap : findProgram(*now, "bwrap");
    }
    const auto& magick = keptMagick;
    const auto& bwrap = keptBwrap;
    if (!magick || !bwrap) {
      return std::unexpected(missing(magick ? "bwrap" : (bwrap ? "magick" : "magick, bwrap")));
    }
    return MagickTools{.bwrap = *bwrap, .magick = *magick};
  }

  std::optional<std::string_view> magickCoder(std::string_view mime) {
    const auto* found = std::ranges::find(kCoders, mime, &CoderType::type);
    return found != kCoders.end() ? std::optional(found->coder) : std::nullopt;
  }

  bool isMagickPictureType(std::string_view mime) { return magickCoder(mime).has_value() && mime != "image/tiff"; }

  std::vector<std::string> magickCommand(const MagickTools& tools, const std::vector<std::string>& arguments) {
    std::vector<std::string> command{
        tools.bwrap,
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
        std::string(kPolicyFile),
        "--ro-bind",
        "/proc/self/fd/3",
        "/input",
        "--setenv",
        "MAGICK_CONFIGURE_PATH",
        "/policy",
        "--setenv",
        "OMP_NUM_THREADS",
        "1"
    };
    // The libraries ImageMagick needs are those of the system folders; a program elsewhere is bound as it is.
    if (!tools.magick.starts_with("/usr/")) {
      command.insert(command.end(), {"--ro-bind", tools.magick, tools.magick});
    }
    command.emplace_back("--");
    command.push_back(tools.magick);
    command.insert(command.end(), arguments.begin(), arguments.end());
    return command;
  }

  std::vector<std::string> magickPictureArguments(std::string_view coder, int side) {
    const auto box = std::to_string(side) + "x" + std::to_string(side) + ">";
    return {
        std::string(coder) + (readsScenes(coder) ? ":/input[0]" : ":/input"),
        "-delete",
        "1--1",
        "-auto-orient",
        "-print",
        "%w %h\\n",
        "-resize",
        box,
        "-colorspace",
        "sRGB",
        "-depth",
        "8",
        "-strip",
        "pam:-"
    };
  }

  MagickRun runMagick(
      const std::vector<std::string>& arguments, int input, GCancellable* cancellable, std::uint64_t outputLimit
  ) {
    MagickRun run;
    const auto tools = findMagickTools();
    if (!tools) {
      run.status = std::unexpected(tools.error());
      return run;
    }
    const Fd policy(::memfd_create("magick-policy", MFD_CLOEXEC)), output(::memfd_create("magick-output", MFD_CLOEXEC)),
        errors(::memfd_create("magick-errors", MFD_CLOEXEC));
    const auto text = magickPolicy();
    if (!policy.valid()
        || !output.valid()
        || !errors.valid()
        || ::write(policy.get(), text.data(), text.size()) != static_cast<ssize_t>(text.size())
        || ::lseek(policy.get(), 0, SEEK_SET) != 0) {
      run.status = std::unexpected("cannot prepare the ImageMagick sandbox");
      return run;
    }
    const auto ended = runProviderProcess(
        magickCommand(*tools, arguments), input, cancellable, outputLimit + kErrorBytes, 1, output.get(), kRunLimit,
        policy.get(), errors.get()
    );
    run.errors = readStart(errors.get(), kErrorBytes);
    run.output = readStart(output.get(), outputLimit + 1);
    // Output past the cap stops the process with SIGXFSZ and nothing on standard error: too much, not damage.
    if (!ended && ended.error() == kProviderTimedOut) {
      run.status = std::unexpected(imageFailureMessage(ImageFailure::TimedOut, ended.error()));
    } else if (run.output.size() > outputLimit) {
      run.status = std::unexpected(imageFailureMessage(ImageFailure::TooLarge, "ImageMagick wrote too much"));
    } else if (!ended) {
      run.status = std::unexpected(failureOf(run.errors));
    }
    return run;
  }

  bool magickAvailable() { return findMagickTools().has_value(); }

  // `magick -list policy` in the sandbox names the private policy and nothing but ImageMagick's built-in entry; a
  // second file (a distribution's under /usr, say) could loosen what the private one denies, so the picture is not
  // decoded. The check runs for every picture, in its own sandbox, so no earlier answer can go stale.
  std::expected<void, std::string> provePrivatePolicy(int input, GCancellable* cancellable) {
    const auto listing = runMagick({"-list", "policy"}, input, cancellable, kListingBytes);
    if (!listing.status) {
      // A time-out or a sandbox that did not start says so; anything else means the policy cannot be proven.
      const auto kind = imageFailureOf(listing.status.error());
      return std::unexpected(
          kind == ImageFailure::TimedOut || kind == ImageFailure::Unsupported
              ? listing.status.error()
              : imageFailureMessage(ImageFailure::Unsupported, kSandboxFailure)
      );
    }
    const std::string privateLine = "Path: " + std::string(kPolicyFile);
    bool sawPrivate = false;
    std::string_view rest = listing.output;
    while (!rest.empty()) {
      const auto end = std::min(rest.find('\n'), rest.size());
      const auto line = rest.substr(0, end);
      rest.remove_prefix(std::min(end + 1, rest.size()));
      if (!line.starts_with("Path: ")) {
        continue;
      }
      if (line != "Path: [built-in]" && line != privateLine) {
        return std::unexpected(
            imageFailureMessage(ImageFailure::Unsupported, "the sandbox for ImageMagick holds another policy")
        );
      }
      sawPrivate = sawPrivate || line == privateLine;
    }
    if (!sawPrivate) {
      return std::unexpected(
          imageFailureMessage(ImageFailure::Unsupported, "the sandbox for ImageMagick lost its policy")
      );
    }
    return {};
  }

  std::expected<LoadedImageFile, std::string>
  decodeMagickPicture(int input, std::string_view mime, int side, GCancellable* cancellable) {
    const auto coder = magickCoder(mime);
    if (!coder || side < 1 || side > kMaxPreviewImageSide) {
      return std::unexpected("no ImageMagick reader for this picture");
    }
    if (const auto proof = provePrivatePolicy(input, cancellable); !proof) {
      return std::unexpected(proof.error());
    }
    // At most the picture at `side`, as four samples a pixel, and the header of the PAM and the size line.
    const auto budget = static_cast<std::uint64_t>(side) * static_cast<std::uint64_t>(side);
    const auto run = runMagick(magickPictureArguments(*coder, side), input, cancellable, budget * 4 + 4096);
    if (!run.status) {
      return std::unexpected(run.status.error());
    }
    // One line, "<width> <height>", for the size of the picture before it was scaled; then the PAM.
    const auto lineEnd = run.output.find('\n');
    const auto space = run.output.find(' ');
    if (lineEnd == std::string::npos || lineEnd > kHeaderBytes || space == std::string::npos || space > lineEnd) {
      return std::unexpected("ImageMagick did not read the picture");
    }
    const auto sourceWidth = pictureNumber(std::string_view(run.output).substr(0, space));
    const auto sourceHeight = pictureNumber(std::string_view(run.output).substr(space + 1, lineEnd - space - 1));
    if (!sourceWidth
        || !sourceHeight
        || *sourceWidth < 1
        || *sourceHeight < 1
        || *sourceWidth > kMaxSourceSide
        || *sourceHeight > kMaxSourceSide) {
      return std::unexpected("ImageMagick did not read the picture");
    }
    auto picture = readPam(
        {reinterpret_cast<const std::uint8_t*>(run.output.data()) + lineEnd + 1, run.output.size() - lineEnd - 1},
        budget
    );
    if (!picture) {
      return std::unexpected(picture.error());
    }
    if (picture->width > side || picture->height > side) {
      return std::unexpected("ImageMagick did not read the picture");
    }
    return LoadedImageFile{
        .rgba = std::move(picture->pixels),
        .width = picture->width,
        .height = picture->height,
        .sourceWidth = static_cast<int>(*sourceWidth),
        .sourceHeight = static_cast<int>(*sourceHeight)
    };
  }

  // The loader says "does not support" for a form it cannot read (CMYK, Lab, float, fax) and something else for a file
  // that is cut or damaged; and only a file that starts as a TIFF can be one.
  bool refusedTiffIsTried(std::string_view refusal, std::string_view head) {
    return refusal.contains("does not support") && isTiffHeader(head);
  }

  std::expected<LoadedImageFile, std::string> retryWithMagick(
      std::expected<LoadedImageFile, std::string> refused, int input, std::string_view mime, int side,
      GCancellable* cancellable
  ) {
    if (refused || mime != "image/tiff" || imageFailureOf(refused.error()) != ImageFailure::Unreadable) {
      return refused;
    }
    std::array<char, 4> head{};
    if (::pread(input, head.data(), head.size(), 0) != static_cast<ssize_t>(head.size())
        || !refusedTiffIsTried(refused.error(), {head.data(), head.size()})) {
      return refused;
    }
    auto again = decodeMagickPicture(input, mime, side, cancellable);
    // A run that could not happen (no ImageMagick or Bubblewrap, or a sandbox that does not run) says so; a run that
    // read nothing leaves the loader's own refusal.
    return again || imageFailureOf(again.error()) == ImageFailure::Unsupported ? std::move(again) : std::move(refused);
  }
} // namespace luciole
