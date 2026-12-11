#include "imaging/content_signature.h"

#include "formats/text_facts.h"
#include "imaging/text_charset.h"

#include <algorithm>
#include <array>
#include <cstdint>

// The formats the preview loaders read, told by their first bytes. A format is listed only when a loader of the
// previews shows it, with the type name that loader is picked by.
namespace luciole {
  namespace {
    using Head = std::string_view;

    constexpr DetectedContent kPng{"image/png", ContentClass::AnimatedPicture, "imaging.content-signature.png-picture"};
    constexpr DetectedContent kJpeg{"image/jpeg", ContentClass::Picture, "imaging.content-signature.jpeg-picture"};
    constexpr DetectedContent kGif{"image/gif", ContentClass::AnimatedPicture, "imaging.content-signature.gif-picture"};
    constexpr DetectedContent kWebp{
        "image/webp", ContentClass::AnimatedPicture, "imaging.content-signature.webp-picture"
    };
    constexpr DetectedContent kBmp{"image/bmp", ContentClass::Picture, "imaging.content-signature.bmp-picture"};
    constexpr DetectedContent kTiff{"image/tiff", ContentClass::Picture, "imaging.content-signature.tiff-picture"};
    constexpr DetectedContent kIcon{
        "image/vnd.microsoft.icon", ContentClass::Picture, "imaging.content-signature.icon"
    };
    constexpr DetectedContent kAvif{
        "image/avif", ContentClass::AnimatedPicture, "imaging.content-signature.avif-picture"
    };
    constexpr DetectedContent kHeic{"image/heif", ContentClass::Picture, "imaging.content-signature.heic-picture"};
    constexpr DetectedContent kSvg{"image/svg+xml", ContentClass::Picture, "imaging.content-signature.svg-picture"};
    constexpr DetectedContent kPdf{"application/pdf", ContentClass::Pdf, "imaging.content-signature.pdf-document"};
    constexpr DetectedContent kMp4{"video/mp4", ContentClass::Video, "imaging.content-signature.mp4-video"};
    constexpr DetectedContent kQuickTime{
        "video/quicktime", ContentClass::Video, "imaging.content-signature.quicktime-video"
    };
    constexpr DetectedContent kM4a{"audio/mp4", ContentClass::Audio, "imaging.content-signature.mpeg-4-sound-file"};
    constexpr DetectedContent kMatroska{
        "video/x-matroska", ContentClass::Video, "imaging.content-signature.matroska-video"
    };
    constexpr DetectedContent kWebm{"video/webm", ContentClass::Video, "imaging.content-signature.webm-video"};
    constexpr DetectedContent kAvi{"video/x-msvideo", ContentClass::Video, "imaging.content-signature.avi-video"};
    constexpr DetectedContent kFlv{"video/x-flv", ContentClass::Video, "imaging.content-signature.flash-video"};
    constexpr DetectedContent kAsf{
        "video/x-ms-asf", ContentClass::Video, "imaging.content-signature.windows-media-file"
    };
    constexpr DetectedContent kMpegProgram{"video/mpeg", ContentClass::Video, "imaging.content-signature.mpeg-video"};
    constexpr DetectedContent kMpegTransport{
        "video/mp2t", ContentClass::Video, "imaging.content-signature.mpeg-transport-stream"
    };
    constexpr DetectedContent kOgg{"audio/ogg", ContentClass::Audio, "imaging.content-signature.ogg-sound-file"};
    constexpr DetectedContent kFlac{"audio/flac", ContentClass::Audio, "imaging.content-signature.flac-sound-file"};
    constexpr DetectedContent kMp3{"audio/mpeg", ContentClass::Audio, "imaging.content-signature.mp3-sound-file"};
    constexpr DetectedContent kAac{"audio/aac", ContentClass::Audio, "imaging.content-signature.aac-sound-file"};
    constexpr DetectedContent kWav{"audio/x-wav", ContentClass::Audio, "imaging.content-signature.wav-sound-file"};
    constexpr DetectedContent kAiff{"audio/x-aiff", ContentClass::Audio, "imaging.content-signature.aiff-sound-file"};
    constexpr DetectedContent kOdt{
        "application/vnd.oasis.opendocument.text", ContentClass::Document, "imaging.content-signature.opendocument-text"
    };
    constexpr DetectedContent kOds{
        "application/vnd.oasis.opendocument.spreadsheet", ContentClass::Spreadsheet,
        "imaging.content-signature.opendocument-spreadsheet"
    };
    constexpr DetectedContent kDocx{
        "application/vnd.openxmlformats-officedocument.wordprocessingml.document", ContentClass::Document,
        "imaging.content-signature.word-document"
    };
    constexpr DetectedContent kXlsx{
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", ContentClass::Spreadsheet,
        "imaging.content-signature.excel-workbook"
    };
    constexpr DetectedContent kZip{"application/zip", ContentClass::Archive, "imaging.content-signature.zip-archive"};
    constexpr DetectedContent kGzip{
        "application/gzip", ContentClass::Archive, "imaging.content-signature.gzip-archive"
    };
    constexpr DetectedContent kBzip2{
        "application/x-bzip2", ContentClass::Archive, "imaging.content-signature.bzip2-archive"
    };
    constexpr DetectedContent kXz{"application/x-xz", ContentClass::Archive, "imaging.content-signature.xz-archive"};
    constexpr DetectedContent k7z{
        "application/x-7z-compressed", ContentClass::Archive, "imaging.content-signature.7-zip-archive"
    };
    constexpr DetectedContent kRar{
        "application/vnd.rar", ContentClass::Archive, "imaging.content-signature.rar-archive"
    };
    constexpr DetectedContent kTar{"application/x-tar", ContentClass::Archive, "imaging.content-signature.tar-archive"};
    constexpr DetectedContent kGlb{"model/gltf-binary", ContentClass::Model, "imaging.content-signature.gltf-model"};
    constexpr DetectedContent kPly{"application/x-ply", ContentClass::Model, "imaging.content-signature.ply-model"};
    constexpr DetectedContent kTrueType{"font/ttf", ContentClass::Font, "imaging.content-signature.truetype-font"};
    constexpr DetectedContent kOpenType{"font/otf", ContentClass::Font, "imaging.content-signature.opentype-font"};
    constexpr DetectedContent kCollection{
        "font/collection", ContentClass::Font, "imaging.content-signature.font-collection"
    };
    constexpr DetectedContent kWoff{"font/woff", ContentClass::Font, "imaging.content-signature.woff-font"};
    constexpr DetectedContent kWoff2{"font/woff2", ContentClass::Font, "imaging.content-signature.woff2-font"};
    constexpr DetectedContent kText{"text/plain", ContentClass::Text, "imaging.content-signature.text"};

    bool at(Head head, std::size_t offset, Head bytes) {
      return head.size() >= offset + bytes.size() && head.substr(offset, bytes.size()) == bytes;
    }

    std::uint32_t le32(Head head, std::size_t offset) {
      std::uint32_t value = 0;
      for (std::size_t i = 4; i-- > 0;) {
        value = (value << 8) | static_cast<unsigned char>(head[offset + i]);
      }
      return value;
    }

    std::uint16_t le16(Head head, std::size_t offset) {
      return static_cast<std::uint16_t>(
          static_cast<unsigned char>(head[offset]) | (static_cast<unsigned char>(head[offset + 1]) << 8U)
      );
    }

    bool byteIs(Head head, std::size_t offset, unsigned char value) {
      return head.size() > offset && static_cast<unsigned char>(head[offset]) == value;
    }

    bool looksLikeText(Head head) {
      const auto whole = wholeUtf8Characters(head);
      return !whole.empty() && !hasBinaryControls(whole) && formats::textFacts(whole).validUtf8;
    }

    // BM, 12 bytes of file header fields, then the size of the DIB header that follows, one of the known sizes.
    bool bitmap(Head head) {
      constexpr std::array<std::uint32_t, 7> kDibSizes{12, 40, 52, 56, 64, 108, 124};
      return at(head, 0, "BM") && head.size() >= 18 && std::ranges::contains(kDibSizes, le32(head, 14));
    }

    // An icon directory: type 1, between 1 and 256 images, and the reserved byte of the first entry zero.
    bool icon(Head head) {
      return at(head, 0, Head("\0\0\x01\0", 4))
          && head.size() >= 22
          && le16(head, 4) >= 1
          && le16(head, 4) <= 256
          && head[9] == '\0';
    }

    bool svg(Head head) {
      if (at(head, 0, "\xEF\xBB\xBF")) {
        head.remove_prefix(3);
      }
      const auto first = head.find_first_not_of(" \t\r\n");
      head = first == Head::npos ? Head{} : head.substr(first);
      if (!(head.starts_with("<svg")
            || head.starts_with("<?xml")
            || head.starts_with("<!--")
            || head.starts_with("<!DOCTYPE svg"))) {
        return false;
      }
      const auto tag = head.find("<svg");
      if (tag == Head::npos || tag + 4 >= head.size() || !Head(" \t\r\n>/").contains(head[tag + 4])) {
        return false;
      }
      return !head.substr(0, tag).contains("<html");
    }

    // The brands of an ISO base media file that carries video: the generic and versioned ones, AVC, the iTunes, Flash
    // and DASH ones, and the 3GPP families.
    bool videoBrand(Head brand) {
      constexpr std::array<Head, 11> kNamed{"isom", "mp41", "mp42", "mp71", "avc1", "M4V ",
                                            "M4VH", "M4VP", "f4v ", "dash", "mmp4"};
      return std::ranges::contains(kNamed, brand)
          || (brand.starts_with("iso") && brand[3] >= '2' && brand[3] <= '9')
          || brand.starts_with("3gp")
          || brand.starts_with("3g2");
    }

    // A box header with a known brand. A brand no loader here knows, such as a raw photo's (crx), names no format.
    std::optional<DetectedContent> boxed(Head head) {
      if (head.size() < 12 || !at(head, 4, "ftyp")) {
        return std::nullopt;
      }
      const auto brand = head.substr(8, 4);
      if (brand == "avif" || brand == "avis") {
        return kAvif;
      }
      if (brand == "heic"
          || brand == "heix"
          || brand == "heim"
          || brand == "heis"
          || brand == "hevc"
          || brand == "hevx"
          || brand == "hevm"
          || brand == "hevs"
          || brand == "mif1"
          || brand == "msf1") {
        return kHeic;
      }
      if (brand == "qt  ") {
        return kQuickTime;
      }
      if (brand == "M4A " || brand == "M4B " || brand == "M4P ") {
        return kM4a;
      }
      return videoBrand(brand) ? std::optional(kMp4) : std::nullopt;
    }

    std::optional<DetectedContent> riff(Head head) {
      if (!at(head, 0, "RIFF") || head.size() < 12) {
        return std::nullopt;
      }
      const auto form = head.substr(8, 4);
      if (form == "WEBP") {
        return kWebp;
      }
      if (form == "WAVE") {
        return kWav;
      }
      return form == "AVI " ? std::optional(kAvi) : std::nullopt;
    }

    // The length of the MPEG audio frame of layer II or III that starts at `offset`, or none where no such header is:
    // the sync bits, a version and layer that exist, a bitrate index of a fixed rate and a sampling rate index in use.
    std::optional<std::size_t> audioFrameLength(Head head, std::size_t offset) {
      constexpr std::array<unsigned, 15> kMpeg1Layer2{0,   32,  48,  56,  64,  80,  96, 112,
                                                      128, 160, 192, 224, 256, 320, 384};
      constexpr std::array<unsigned, 15> kMpeg1Layer3{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
      constexpr std::array<unsigned, 15> kMpeg2{0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
      constexpr std::array<unsigned, 3> kRates{44100, 48000, 32000}; // MPEG 1; MPEG 2 halves them, 2.5 quarters
      if (head.size() < offset + 4 || !byteIs(head, offset, 0xFF)) {
        return std::nullopt;
      }
      const auto second = static_cast<unsigned char>(head[offset + 1]);
      const auto third = static_cast<unsigned char>(head[offset + 2]);
      const unsigned version = (second >> 3U) & 3U; // 3 is MPEG 1, 2 is MPEG 2, 0 is MPEG 2.5, 1 is not used
      const unsigned layer = (second >> 1U) & 3U;   // 2 is layer II, 1 is layer III
      const unsigned bitrate = third >> 4U;
      const unsigned rate = (third >> 2U) & 3U;
      if ((second & 0xE0U) != 0xE0U
          || version == 1
          || (layer != 1 && layer != 2)
          || bitrate == 0
          || bitrate == 15
          || rate == 3) {
        return std::nullopt;
      }
      const bool mpeg1 = version == 3;
      const unsigned kbps = mpeg1 ? (layer == 2 ? kMpeg1Layer2 : kMpeg1Layer3)[bitrate] : kMpeg2[bitrate];
      const unsigned hertz = kRates[rate] >> (mpeg1 ? 0U : (version == 2 ? 1U : 2U));
      const unsigned slots = mpeg1 || layer == 2 ? 144 : 72;
      return (slots * kbps * 1000U) / hertz + ((third >> 1U) & 1U);
    }

    // A bare MP3 file: a frame, and a second one where the first says it ends. One header alone is four bytes that
    // many files start with.
    bool audioFrames(Head head) {
      const auto length = audioFrameLength(head, 0);
      return length && audioFrameLength(head, *length).has_value();
    }

    // An ADTS header of AAC: the sync bits, a layer of zero, a sampling frequency index in use and a frame length
    // that holds at least the header.
    bool adts(Head head) {
      constexpr unsigned kLastFrequencyIndex = 12;
      constexpr unsigned kHeaderBytes = 7;
      if (head.size() < kHeaderBytes
          || !byteIs(head, 0, 0xFF)
          || (static_cast<unsigned char>(head[1]) & 0xF6U) != 0xF0U) {
        return false;
      }
      const auto frequency = (static_cast<unsigned char>(head[2]) >> 2U) & 0x0FU;
      const auto frame = ((static_cast<unsigned char>(head[3]) & 3U) << 11U)
          | (static_cast<unsigned>(static_cast<unsigned char>(head[4])) << 3U)
          | (static_cast<unsigned char>(head[5]) >> 5U);
      return frequency <= kLastFrequencyIndex && frame >= kHeaderBytes;
    }

    // Three transport packets, each starting with the sync byte, in bytes that are not text.
    bool transportStream(Head head) {
      return head.size() >= 377 && head[0] == 'G' && head[188] == 'G' && head[376] == 'G' && !looksLikeText(head);
    }

    // Whether the head holds the local header of an entry whose name `matches`. The signature of a local header is
    // searched for, not walked from entry to entry; the name must lie whole in the head.
    template <class Match> bool hasEntry(Head head, Match matches) {
      constexpr Head kLocalHeader("PK\x03\x04", 4);
      constexpr std::size_t kFixedBytes = 30;
      for (auto at = head.find(kLocalHeader); at != Head::npos; at = head.find(kLocalHeader, at + 1)) {
        if (head.size() < at + kFixedBytes) {
          return false;
        }
        const std::size_t length = le16(head, at + 26);
        if (head.size() >= at + kFixedBytes + length && matches(head.substr(at + kFixedBytes, length))) {
          return true;
        }
      }
      return false;
    }

    std::optional<DetectedContent> zip(Head head) {
      if (!at(head, 0, "PK\x03\x04")) {
        return std::nullopt;
      }
      if (head.size() < 30) {
        return kZip;
      }
      const auto name = head.substr(30, std::min<std::size_t>(le16(head, 26), head.size() - 30));
      const auto body = head.substr(30 + name.size());
      if (name == "mimetype") {
        if (body.starts_with("application/vnd.oasis.opendocument.text")) {
          return kOdt;
        }
        return body.starts_with("application/vnd.oasis.opendocument.spreadsheet") ? kOds : kZip;
      }
      // Office Open XML: the types part, wherever it sits, and a part under word/ or xl/, each as an entry name.
      if (hasEntry(head, [](Head entry) { return entry == "[Content_Types].xml"; })) {
        if (hasEntry(head, [](Head entry) { return entry.starts_with("word/"); })) {
          return kDocx;
        }
        return hasEntry(head, [](Head entry) { return entry.starts_with("xl/"); }) ? kXlsx : kZip;
      }
      return kZip;
    }

    std::optional<DetectedContent> picture(Head head) {
      if (at(head, 0, "\x89PNG\r\n\x1a\n")) {
        return kPng;
      }
      if (at(head, 0, "\xFF\xD8\xFF")) {
        return kJpeg;
      }
      if (at(head, 0, "GIF87a") || at(head, 0, "GIF89a")) {
        return kGif;
      }
      // "II*\0" and "MM\0*" are TIFF, "II+\0" and "MM\0+" the big variant.
      if (at(head, 0, Head("II*\0", 4))
          || at(head, 0, Head("MM\0*", 4))
          || at(head, 0, Head("II+\0", 4))
          || at(head, 0, Head("MM\0+", 4))) {
        return kTiff;
      }
      if (bitmap(head)) {
        return kBmp;
      }
      if (icon(head)) {
        return kIcon;
      }
      if (const auto found = detectOwnPicture(head)) {
        return found;
      }
      return svg(head) ? std::optional(kSvg) : std::nullopt;
    }

    std::optional<DetectedContent> media(Head head) {
      if (const auto found = boxed(head)) {
        return found;
      }
      if (const auto found = riff(head)) {
        return found;
      }
      if (at(head, 0, "\x1A\x45\xDF\xA3")) {
        return head.substr(0, 64).contains("webm") ? kWebm : kMatroska;
      }
      if (at(head, 0, "FLV\x01")) {
        return kFlv;
      }
      if (at(head, 0, "\x30\x26\xB2\x75\x8E\x66\xCF\x11")) {
        return kAsf;
      }
      if (at(head, 0, Head("\0\0\x01\xBA", 4))) {
        return kMpegProgram;
      }
      if (at(head, 0, "OggS") && byteIs(head, 4, 0)) {
        return kOgg;
      }
      if (at(head, 0, "fLaC") && head.size() > 4 && (static_cast<unsigned char>(head[4]) & 0x7FU) == 0) {
        return kFlac;
      }
      // An ID3 tag: version 2 to 4 and the unused flag bits clear.
      if (at(head, 0, "ID3") && head.size() > 5 && head[3] >= 2 && head[3] <= 4 && (head[5] & 0x0F) == 0) {
        return kMp3;
      }
      if (at(head, 0, "FORM") && (at(head, 8, "AIFF") || at(head, 8, "AIFC"))) {
        return kAiff;
      }
      if (adts(head)) {
        return kAac;
      }
      if (audioFrames(head)) {
        return kMp3;
      }
      return transportStream(head) ? std::optional(kMpegTransport) : std::nullopt;
    }

    std::uint16_t be16(Head head, std::size_t offset) {
      return static_cast<std::uint16_t>(
          (static_cast<unsigned char>(head[offset]) << 8U) | static_cast<unsigned char>(head[offset + 1])
      );
    }

    // The first four bytes of a font's table directory or flavor: TrueType, OpenType or the legacy Apple tag.
    bool sfntFlavor(Head head) {
      return at(head, 0, Head("\0\x01\0\0", 4)) || at(head, 0, "OTTO") || at(head, 0, "true");
    }

    // A glTF binary container of version 2, or a PLY header: the magic, a line break, then the format line.
    std::optional<DetectedContent> model(Head head) {
      if (at(head, 0, "glTF") && head.size() >= 12 && le32(head, 4) == 2) {
        return kGlb;
      }
      if (at(head, 0, "ply\n") && at(head, 4, "format ")) {
        return kPly;
      }
      return at(head, 0, "ply\r\n") && at(head, 5, "format ") ? std::optional(kPly) : std::nullopt;
    }

    // A font file: an sfnt with a table directory of up to 64 tables, a collection of up to 64 fonts, or a web font
    // that wraps an sfnt.
    std::optional<DetectedContent> font(Head head) {
      if (head.size() >= 12 && sfntFlavor(head) && be16(head, 4) >= 1 && be16(head, 4) <= 64) {
        return at(head, 0, "OTTO") ? kOpenType : kTrueType;
      }
      if (head.size() >= 12
          && at(head, 0, "ttcf")
          && be16(head, 8) == 0
          && be16(head, 10) >= 1
          && be16(head, 10) <= 64) {
        return kCollection;
      }
      if (head.size() >= 8 && (at(head, 0, "wOFF") || at(head, 0, "wOF2")) && sfntFlavor(head.substr(4))) {
        return at(head, 0, "wOFF") ? kWoff : kWoff2;
      }
      return std::nullopt;
    }

    std::optional<DetectedContent> archive(Head head) {
      if (const auto found = zip(head)) {
        return found;
      }
      if (at(head, 0, "\x1F\x8B\x08")) {
        return kGzip;
      }
      if (at(head, 0, "BZh") && head.size() > 3 && head[3] >= '1' && head[3] <= '9') {
        return kBzip2;
      }
      if (at(head, 0,
             Head(
                 "\xFD"
                 "7zXZ\0",
                 6
             ))) {
        return kXz;
      }
      if (at(head, 0, "7z\xBC\xAF\x27\x1C")) {
        return k7z;
      }
      if (at(head, 0, "Rar!\x1A\x07")) {
        return kRar;
      }
      return at(head, 257, "ustar") ? std::optional(kTar) : std::nullopt;
    }

    // UTF-16 text starts with its byte order mark and reads as text, an incomplete unit at the end aside.
    bool wideText(Head head) {
      if (!at(head, 0, "\xFF\xFE") && !at(head, 0, "\xFE\xFF")) {
        return false;
      }
      const auto charsets = charsetCandidates(head, true);
      if (!charsets || charsets->empty()) {
        return false;
      }
      const auto decoded = decodeCharset(head, charsets->front(), true);
      return decoded && !hasBinaryControls(*decoded);
    }

    bool text(Head head) { return looksLikeText(head) || wideText(head); }
  } // namespace

  std::optional<DetectedContent> detectContent(std::string_view head) {
    head = head.substr(0, kContentHeadBytes);
    if (at(head, 0, "%PDF-")) {
      return kPdf;
    }
    if (const auto found = picture(head)) {
      return found;
    }
    if (const auto found = media(head)) {
      return found;
    }
    if (const auto found = model(head)) {
      return found;
    }
    if (const auto found = font(head)) {
      return found;
    }
    if (const auto found = archive(head)) {
      return found;
    }
    return text(head) ? std::optional(kText) : std::nullopt;
  }
} // namespace luciole
