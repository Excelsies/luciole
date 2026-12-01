#include "thumbnails/pdf_pages.h"

#include "fs/gio_interop.h"
#include "fs/gio_ptr.h"
#include "fs/posix_fd.h"
#include "thumbnails/provider_process.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_store.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fcntl.h>
#include <filesystem>
#include <ranges>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace luciole {
  namespace {
    // pdfinfo writes about 70 bytes a page.
    constexpr std::uint64_t kInfoBytes = 1024ULL * 1024;
    constexpr std::uint64_t kPageBytes = 16ULL * 1024 * 1024;
    // Pixels a page's picture may be larger than the side asked, for the renderer's rounding.
    constexpr int kRenderSlack = 2;
    constexpr auto kInfoTime = std::chrono::seconds(15);
    constexpr auto kPageTime = std::chrono::seconds(10);
    // Where an encryption dictionary is named: the trailer at the end, or the first one of a linearized file.
    constexpr std::size_t kTailBytes = 64 * 1024;
    constexpr std::size_t kHeadBytes = 4 * 1024;

    template <typename T> std::optional<T> number(std::string_view text) {
      while (text.starts_with(' ')) {
        text.remove_prefix(1);
      }
      T value{};
      const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
      if (parsed.ec != std::errc{}) {
        return std::nullopt;
      }
      return value;
    }

    std::string_view valueOf(std::string_view line, std::string_view key) {
      if (!line.starts_with(key)) {
        return {};
      }
      auto value = line.substr(key.size());
      while (value.starts_with(' ')) {
        value.remove_prefix(1);
      }
      return value;
    }

    struct Parsed {
      std::vector<std::optional<PdfShape>> shapes;
      std::vector<int> rotations;
      std::string firstSize;
    };

    bool shapeOf(std::string_view words, PdfShape& out) {
      const auto times = words.find(" x ");
      if (times == std::string_view::npos) {
        return false;
      }
      const auto width = number<float>(words.substr(0, times));
      auto rest = words.substr(times + 3);
      const auto height = number<float>(rest);
      if (!width || !height || !std::isfinite(*width) || !std::isfinite(*height) || *width <= 0 || *height <= 0) {
        return false;
      }
      out = {*width, *height};
      return true;
    }

    // Loops over the lines of `text`, which is bounded by the helper's output limit.
    template <typename Visit> void eachLine(std::string_view text, Visit&& visit) {
      for (const auto part : std::views::split(text, '\n')) {
        visit(std::string_view(part.begin(), part.end()));
      }
    }

    std::expected<luciole::Fd, PdfFailure> openSource(const PdfSource& source, const CancelToken& token, off_t& size) {
      if (token.cancelled()) {
        return std::unexpected(PdfFailure::Cancelled);
      }
      Fd input(::open(source.path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
      struct stat info{};
      if (!input.valid() || ::fstat(input.get(), &info) < 0 || !S_ISREG(info.st_mode) || info.st_size <= 0) {
        return std::unexpected(PdfFailure::Unreadable);
      }
      if (static_cast<std::uint64_t>(info.st_size) > source.maxBytes) {
        return std::unexpected(PdfFailure::TooLarge);
      }
      if ((source.size && *source.size != static_cast<std::uint64_t>(info.st_size))
          || (source.modified && *source.modified != static_cast<std::uint64_t>(info.st_mtim.tv_sec))) {
        return std::unexpected(PdfFailure::Changed);
      }
      size = info.st_size;
      return input;
    }

    // Whether the first 4 KiB or the last 64 KiB of the file name an encryption dictionary: the reason pdfinfo refuses
    // a file that is not damaged, which it says only on its error stream. Two limits: a damaged file that mentions
    // /Encrypt in those ranges reads as locked, and an encrypted one whose trailer lies more than 64 KiB from the end
    // reads as damaged.
    bool namesEncryption(int input, off_t size) {
      const auto has = [&](off_t at, std::size_t count) {
        std::string bytes(count, '\0');
        const auto got = ::pread(input, bytes.data(), count, at);
        return got > 0 && bytes.substr(0, static_cast<std::size_t>(got)).contains("/Encrypt");
      };
      const auto tail = std::min<off_t>(size, static_cast<off_t>(kTailBytes));
      return has(0, std::min<std::size_t>(kHeadBytes, static_cast<std::size_t>(size))) || has(size - tail, tail);
    }

    struct Scratch {
      std::filesystem::path path;
      explicit Scratch(const char* pattern) {
        const GString made(g_dir_make_tmp(pattern, nullptr));
        if (made) {
          path = made.get();
        }
      }
      ~Scratch() {
        if (!path.empty()) {
          std::error_code error;
          std::filesystem::remove_all(path, error);
        }
      }
      Scratch(const Scratch&) = delete;
      Scratch& operator=(const Scratch&) = delete;
      Scratch(Scratch&&) = delete;
      Scratch& operator=(Scratch&&) = delete;
    };

    bool unchanged(int input, const PdfSource& source) {
      struct stat after{};
      return ::fstat(input, &after) == 0
          && (!source.size || *source.size == static_cast<std::uint64_t>(after.st_size))
          && (!source.modified || *source.modified == static_cast<std::uint64_t>(after.st_mtim.tv_sec));
    }
  } // namespace

  std::optional<PdfInfo> parsePdfInfo(std::string_view text) {
    std::optional<std::size_t> pages;
    std::vector<std::optional<PdfShape>> shapes;
    std::vector<int> rotations;
    std::string firstSize;
    bool refused = false;
    // Bounded by the lines of the text; a page past kMaxPdfPages keeps no shape.
    eachLine(text, [&](std::string_view line) {
      if (const auto count = valueOf(line, "Pages:"); !count.empty()) { // check-i18n:ignore-line
        pages = number<std::size_t>(count);
        return;
      }
      if (!line.starts_with("Page ")) { // check-i18n:ignore-line
        return;
      }
      const auto size = line.find(" size:");
      const auto rot = line.find(" rot:");
      const auto at = number<std::size_t>(line.substr(5, std::min(size, rot) - 5));
      if (!at || *at == 0 || *at > kMaxPdfPages) {
        return;
      }
      if (shapes.size() < *at) {
        shapes.resize(*at);
        rotations.resize(*at, 0);
      }
      if (size != std::string_view::npos) {
        const auto words = valueOf(line.substr(size + 1), "size:");
        PdfShape shape;
        if (!shapeOf(words, shape)) {
          refused = true;
          return;
        }
        shapes[*at - 1] = shape;
        if (*at == 1) {
          firstSize = std::string(words);
        }
      } else if (const auto turn = number<int>(valueOf(line.substr(rot + 1), "rot:"))) {
        rotations[*at - 1] = *turn;
      }
    });
    if (refused || !pages || *pages == 0) {
      return std::nullopt;
    }
    PdfInfo info{.pages = *pages, .shapes = {}, .pageSize = firstSize};
    const std::size_t count = std::min(*pages, kMaxPdfPages);
    info.shapes.reserve(count);
    PdfShape previous;
    // Bounded by kMaxPdfPages.
    for (std::size_t i = 0; i < count; ++i) {
      if (i < shapes.size() && shapes[i]) {
        previous = *shapes[i];
        if (const int turn = ((rotations[i] % 360) + 360) % 360; turn == 90 || turn == 270) {
          std::swap(previous.width, previous.height);
        }
      }
      if (previous.width <= 0) {
        return std::nullopt;
      }
      info.shapes.push_back(previous);
    }
    return info;
  }

  std::expected<PdfInfo, PdfFailure> readPdfInfo(const PdfSource& source, const CancelToken& token) {
    off_t size = 0;
    auto input = openSource(source, token, size);
    if (!input) {
      return std::unexpected(input.error());
    }
    const Scratch scratch("luciole-pdf-XXXXXX");
    if (scratch.path.empty()) {
      return std::unexpected(PdfFailure::Unreadable);
    }
    const auto output = scratch.path / "info";
    const Fd capture(::open(output.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (!capture.valid()) {
      return std::unexpected(PdfFailure::Unreadable);
    }
    const auto run = runProviderProcess(
        {"pdfinfo", "-f", "1", "-l", std::to_string(kMaxPdfPages), "-enc", "UTF-8", "/proc/self/fd/3"}, input->get(),
        gioCancellable(token), kInfoBytes, 1, capture.get(), kInfoTime
    );
    if (token.cancelled()) {
      return std::unexpected(PdfFailure::Cancelled);
    }
    if (!unchanged(input->get(), source)) {
      return std::unexpected(PdfFailure::Changed);
    }
    if (!run) {
      if (run.error() == kProviderTimedOut) {
        return std::unexpected(PdfFailure::TimedOut);
      }
      return std::unexpected(namesEncryption(input->get(), size) ? PdfFailure::Encrypted : PdfFailure::Unreadable);
    }
    const auto bytes = readThumbnailFile(output, kInfoBytes);
    if (!bytes) {
      return std::unexpected(PdfFailure::Unreadable);
    }
    auto info = parsePdfInfo(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    if (!info) {
      return std::unexpected(PdfFailure::Unreadable);
    }
    return std::move(*info);
  }

  namespace {
    // One pdftoppm run for `page` at `side` with `extra` arguments, the PNG it wrote no wider than `maxWidth` and no
    // higher than `maxHeight`.
    std::expected<LoadedImageFile, PdfFailure> runPage(
        const PdfSource& source, std::size_t page, int side, std::vector<std::string> extra, int maxWidth,
        int maxHeight, const CancelToken& token
    ) {
      off_t size = 0;
      auto input = openSource(source, token, size);
      if (!input) {
        return std::unexpected(input.error());
      }
      const Scratch scratch("luciole-pdf-XXXXXX");
      if (scratch.path.empty()) {
        return std::unexpected(PdfFailure::Unreadable);
      }
      std::vector<std::string> command{"pdftoppm",           "-f",          std::to_string(page), "-l",
                                       std::to_string(page), "-singlefile", "-scale-to",          std::to_string(side)};
      command.insert(command.end(), extra.begin(), extra.end());
      command.insert(command.end(), {"-png", "-q", "/proc/self/fd/3", (scratch.path / "page").native()});
      const auto run = runProviderProcess(command, input->get(), gioCancellable(token), kPageBytes, 1, -1, kPageTime);
      if (token.cancelled()) {
        return std::unexpected(PdfFailure::Cancelled);
      }
      if (!unchanged(input->get(), source)) {
        return std::unexpected(PdfFailure::Changed);
      }
      if (!run) {
        return std::unexpected(run.error() == kProviderTimedOut ? PdfFailure::TimedOut : PdfFailure::Unreadable);
      }
      const auto bytes = readThumbnailFile(scratch.path / "page.png", kPageBytes);
      auto decoded = bytes ? readThumbnailPng(
                                 *bytes, std::max(maxWidth, maxHeight),
                                 {.maxSide = std::max(maxWidth, maxHeight), .maxBytes = kPageBytes}
                             )
                           : std::expected<ThumbnailPng, std::string>(std::unexpected("no page output"));
      // The picture is as large as asked and no larger: what a texture is made of.
      if (!decoded
          || decoded->image.width < 1
          || decoded->image.height < 1
          || decoded->image.width > maxWidth
          || decoded->image.height > maxHeight) {
        return std::unexpected(PdfFailure::Unreadable);
      }
      return std::move(decoded->image);
    }
  } // namespace

  std::expected<LoadedImageFile, PdfFailure>
  renderPdfPage(const PdfSource& source, std::size_t page, int side, const CancelToken& token) {
    if (page == 0 || side < 1 || side > kMaxPdfPageSide) {
      return std::unexpected(PdfFailure::Unreadable);
    }
    // The renderer rounds the shorter side up, and a square page can come one pixel over the side asked.
    return runPage(source, page, side, {}, side + kRenderSlack, side + kRenderSlack, token);
  }

  std::expected<LoadedImageFile, PdfFailure> renderPdfTile(
      const PdfSource& source, std::size_t page, int side, const PdfTileRect& rect, const CancelToken& token
  ) {
    const auto inside = [](int value, int limit) { return value >= 0 && value < limit; };
    if (page == 0
        || side < 1
        || side > kMaxPdfTileScale
        || !inside(rect.x, side)
        || !inside(rect.y, side)
        || rect.width < 1
        || rect.width > kPdfTileSide + kPdfTileOverlap
        || rect.height < 1
        || rect.height > kPdfTileSide + kPdfTileOverlap) {
      return std::unexpected(PdfFailure::Unreadable);
    }
    return runPage(
        source, page, side,
        {"-x", std::to_string(rect.x), "-y", std::to_string(rect.y), "-W", std::to_string(rect.width), "-H",
         std::to_string(rect.height)},
        rect.width, rect.height, token
    );
  }
} // namespace luciole
