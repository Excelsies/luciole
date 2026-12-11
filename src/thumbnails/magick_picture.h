#pragma once

#include "render/core/image_decoder.h"

#include <cstdint>
#include <expected>
#include <gio/gio.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Pictures that only ImageMagick reads (PSD, JNG, MIFF, PCD, PICT, and TIFF in a variant the loaders refuse). The
// installed `magick` runs inside Bubblewrap with no network, no home folder and a private policy that allows one
// reader and PAM output; the application reads the PAM itself. With either program missing, or the sandbox unable to
// run, the picture gets a sentence: there is no run outside the sandbox.
namespace luciole {
  struct MagickTools {
    std::string bwrap;
    std::string magick;
  };

  // The two programs on the path, or the failure message that names what is missing.
  std::expected<MagickTools, std::string> findMagickTools();

  // Whether both programs are on the path: a lookup, safe on the interface thread. Whether the sandbox can run them is
  // learned by the load, which says so when it cannot.
  bool magickAvailable();

  // The ImageMagick reader for a type, chosen by the application and never by a name from the file.
  std::optional<std::string_view> magickCoder(std::string_view mime);

  // The types ImageMagick reads from the start: every type with a reader but TIFF, which the loaders read first.
  bool isMagickPictureType(std::string_view mime);

  // The Bubblewrap command line for `magick` with `arguments`: what runs, as data.
  std::vector<std::string> magickCommand(const MagickTools& tools, const std::vector<std::string>& arguments);

  // The arguments that turn the picture at /input into a PAM no larger than `side`, after one line with its size.
  std::vector<std::string> magickPictureArguments(std::string_view coder, int side);

  // The private policy ImageMagick runs under.
  std::string_view magickPolicy();

  struct MagickRun {
    std::expected<void, std::string> status; // the failure message when the run did not end well
    std::string output;                      // what it wrote to standard output
    std::string errors;                      // the start of what it wrote to standard error
  };

  // Runs `magick` with `arguments` in the sandbox, the file open at `input` visible as /input, under the helper limits.
  MagickRun
  runMagick(const std::vector<std::string>& arguments, int input, GCancellable* cancellable, std::uint64_t outputLimit);

  // The picture of the type's ImageMagick reader, scaled to fit `side`, from the regular file open at `input`.
  std::expected<LoadedImageFile, std::string>
  decodeMagickPicture(int input, std::string_view mime, int side, GCancellable* cancellable);

  // Whether a TIFF the loaders refused with `refusal` is tried with ImageMagick: its first four bytes `head` are a TIFF
  // header and the loader said it does not support the form (a damaged file gets another message).
  bool refusedTiffIsTried(std::string_view refusal, std::string_view head);

  // `refused` is the loaders' answer. A file that starts as a TIFF and that they refused for a form they do not read
  // is tried with ImageMagick; anything else (a damaged TIFF, another kind of file), and a TIFF ImageMagick cannot read
  // either keeps the loaders' answer; one that could not be tried (no ImageMagick or Bubblewrap, a sandbox that does
  // not run) answers "unsupported".
  std::expected<LoadedImageFile, std::string> retryWithMagick(
      std::expected<LoadedImageFile, std::string> refused, int input, std::string_view mime, int side,
      GCancellable* cancellable
  );
} // namespace luciole
