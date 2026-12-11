#include "i18n/i18n.h"
#include "imaging/content_signature.h"
#include "test_check.h"

#include <algorithm>
#include <print>
#include <string>
#include <string_view>

// The first bytes of a file name the format it holds, for the formats the previews can show.
namespace {
  using luciole::ContentClass;
  using luciole::detectContent;
  using namespace std::string_literals;

  struct Row {
    const char* what;
    std::string bytes;
    std::string_view mime;
    ContentClass kind;
  };

  std::string pad(std::string head, std::size_t size = 64) {
    head.resize(std::max(size, head.size()), '\0');
    return head;
  }

  // An MP4-style box header: a size, "ftyp" and a brand.
  std::string ftyp(const std::string& brand) {
    return pad(
        "\0\0\0\x18"
        "ftyp"s
        + brand
        + "\0\0\0\0"s
    );
  }

  std::string riff(const std::string& form) { return pad("RIFF\x24\0\0\0"s + form); }

  // The first bytes of a ZIP file: the local header of an entry called `first` that holds `body`, then `more`.
  std::string zip(const std::string& first, const std::string& body, const std::string& more = {}) {
    std::string header = "PK\x03\x04"s + std::string(22, '\0');
    header += std::string{static_cast<char>(first.size()), '\0', '\0', '\0'};
    return header + first + body + more;
  }

  // `count` MPEG audio frames that start with `header` and are `length` bytes long: 417 is MPEG 1 layer III at
  // 128 kbit/s and 44.1 kHz, 261 is MPEG 2 layer III at 80 kbit/s and 22.05 kHz.
  std::string mp3Frames(int count, const std::string& header = "\xFF\xFB\x90\x64"s, std::size_t length = 417) {
    std::string bytes;
    for (int i = 0; i < count; ++i) {
      bytes += header + std::string(length - header.size(), '\0');
    }
    return bytes;
  }

  void table() {
    const Row rows[] = {
        {"PNG", pad("\x89PNG\r\n\x1a\n"s), "image/png", ContentClass::AnimatedPicture},
        {"JPEG", pad("\xFF\xD8\xFF\xE0"s), "image/jpeg", ContentClass::Picture},
        {"GIF 89a", pad("GIF89a"), "image/gif", ContentClass::AnimatedPicture},
        {"GIF 87a", pad("GIF87a"), "image/gif", ContentClass::AnimatedPicture},
        {"WebP", riff("WEBPVP8 "), "image/webp", ContentClass::AnimatedPicture},
        {"BMP", pad("BM\0\0\0\0\0\0\0\0\0\0\0\0\x28\0\0\0"s), "image/bmp", ContentClass::Picture},
        {"TIFF little endian", pad("II*\0"s), "image/tiff", ContentClass::Picture},
        {"TIFF big endian", pad("MM\0*"s), "image/tiff", ContentClass::Picture},
        {"BigTIFF little endian", pad("II+\0\x08\0\0\0"s), "image/tiff", ContentClass::Picture},
        {"BigTIFF big endian", pad("MM\0+\0\x08\0\0"s), "image/tiff", ContentClass::Picture},
        {"PAM", "P7\nWIDTH 1\nHEIGHT 1\nENDHDR\n"s, "image/x-portable-arbitrarymap", ContentClass::Picture},
        {"PAM with a CR before the line end", "P7\r\nWIDTH 1\nENDHDR\n"s, "image/x-portable-arbitrarymap",
         ContentClass::Picture},
        {"PAM with blanks after P7", "P7 \nWIDTH 1\nHEIGHT 1\nENDHDR\n"s, "image/x-portable-arbitrarymap",
         ContentClass::Picture},
        {"PAM with a tab and a CR after P7", "P7\t \r\nWIDTH 1\nENDHDR\n"s, "image/x-portable-arbitrarymap",
         ContentClass::Picture},
        {"ICO", pad("\0\0\x01\0\x01\0\x10\x10\0\0\x01\0\x20\0"s), "image/vnd.microsoft.icon", ContentClass::Picture},
        {"AVIF", ftyp("avif"), "image/avif", ContentClass::AnimatedPicture},
        {"HEIC", ftyp("heic"), "image/heif", ContentClass::Picture},
        {"HEIF sequence", ftyp("msf1"), "image/heif", ContentClass::Picture},
        {"SVG", "<?xml version=\"1.0\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\"/>", "image/svg+xml",
         ContentClass::Picture},
        {"SVG without a declaration", "<svg width=\"1\" height=\"1\"></svg>", "image/svg+xml", ContentClass::Picture},
        {"PDF", pad("%PDF-1.7\n"), "application/pdf", ContentClass::Pdf},
        {"MP4", ftyp("isom"), "video/mp4", ContentClass::Video},
        {"MP4 of the second ISO base", ftyp("iso5"), "video/mp4", ContentClass::Video},
        {"MP4 version 2", ftyp("mp42"), "video/mp4", ContentClass::Video},
        {"MP4 of AVC", ftyp("avc1"), "video/mp4", ContentClass::Video},
        {"iTunes video", ftyp("M4V "), "video/mp4", ContentClass::Video},
        {"3GPP", ftyp("3gp5"), "video/mp4", ContentClass::Video},
        {"3GPP2", ftyp("3g2a"), "video/mp4", ContentClass::Video},
        {"MPEG-DASH segment", ftyp("dash"), "video/mp4", ContentClass::Video},
        {"QuickTime", ftyp("qt  "), "video/quicktime", ContentClass::Video},
        {"M4A", ftyp("M4A "), "audio/mp4", ContentClass::Audio},
        {"Matroska", pad("\x1A\x45\xDF\xA3\x01\0\0\0\0\0\0\x1F\x42\x86\x81\x01matroska"s), "video/x-matroska",
         ContentClass::Video},
        {"WebM", pad("\x1A\x45\xDF\xA3\x01\0\0\0\0\0\0\x1F\x42\x82\x84webm"s), "video/webm", ContentClass::Video},
        {"AVI", riff("AVI LIST"), "video/x-msvideo", ContentClass::Video},
        {"FLV", pad("FLV\x01\x05"s), "video/x-flv", ContentClass::Video},
        {"ASF", pad("\x30\x26\xB2\x75\x8E\x66\xCF\x11\xA6\xD9\x00\xAA\x00\x62\xCE\x6C"s), "video/x-ms-asf",
         ContentClass::Video},
        {"MPEG program stream", pad("\0\0\x01\xBA\x44"s), "video/mpeg", ContentClass::Video},
        {"Ogg", pad("OggS\0\x02"s), "audio/ogg", ContentClass::Audio},
        {"FLAC", pad("fLaC\0\0\0\x22"s), "audio/flac", ContentClass::Audio},
        {"MP3 with a tag", pad("ID3\x03\0\0\0\0\0\0"s), "audio/mpeg", ContentClass::Audio},
        {"MP3 frames", mp3Frames(2), "audio/mpeg", ContentClass::Audio},
        {"MP3 frames of MPEG 2", mp3Frames(2, "\xFF\xF3\x90\x64"s, 261), "audio/mpeg", ContentClass::Audio},
        {"AAC ADTS", pad("\xFF\xF1\x50\x80\x08\x1F\xFC"s), "audio/aac", ContentClass::Audio},
        {"WAV", riff("WAVEfmt "), "audio/x-wav", ContentClass::Audio},
        {"AIFF",
         pad("FORM\0\0\0\x24"
             "AIFFCOMM"s),
         "audio/x-aiff", ContentClass::Audio},
        {"ODT", zip("mimetype", "application/vnd.oasis.opendocument.text"), "application/vnd.oasis.opendocument.text",
         ContentClass::Document},
        {"ODS", zip("mimetype", "application/vnd.oasis.opendocument.spreadsheet"),
         "application/vnd.oasis.opendocument.spreadsheet", ContentClass::Spreadsheet},
        {"DOCX", zip("[Content_Types].xml", "<Types/>", zip("word/document.xml", "")),
         "application/vnd.openxmlformats-officedocument.wordprocessingml.document", ContentClass::Document},
        {"XLSX", zip("[Content_Types].xml", "<Types/>", zip("xl/workbook.xml", "")),
         "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", ContentClass::Spreadsheet},
        {"XLSX with the types part after its worksheets",
         zip("xl/worksheets/sheet1.xml", "<worksheet/>",
             zip("[Content_Types].xml", "<Types/>", zip("xl/workbook.xml", ""))),
         "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", ContentClass::Spreadsheet},
        {"a ZIP with parts named like a workbook but no types part", zip("xl/workbook.xml", "<workbook/>"),
         "application/zip", ContentClass::Archive},
        {"OOXML types part and the markers in the words of a text entry",
         zip("[Content_Types].xml", "<Types/>", zip("readme.txt", "see word/ and xl/ in these words")),
         "application/zip", ContentClass::Archive},
        {"plain ZIP", zip("a.txt", "hello"), "application/zip", ContentClass::Archive},
        {"OOXML without its parts", zip("[Content_Types].xml", "<Types/>"), "application/zip", ContentClass::Archive},
        {"gzip", pad("\x1F\x8B\x08\0"s), "application/gzip", ContentClass::Archive},
        {"bzip2", pad("BZh9\x31\x41\x59\x26\x53\x59"s), "application/x-bzip2", ContentClass::Archive},
        {"xz",
         pad("\xFD"
             "7zXZ\0"s),
         "application/x-xz", ContentClass::Archive},
        {"7z", pad("7z\xBC\xAF\x27\x1C\0\x04"s), "application/x-7z-compressed", ContentClass::Archive},
        {"RAR", pad("Rar!\x1A\x07\0"s), "application/vnd.rar", ContentClass::Archive},
        {"GLB", pad("glTF\x02\0\0\0\x20\0\0\0"s), "model/gltf-binary", ContentClass::Model},
        {"PLY", "ply\nformat ascii 1.0\nelement vertex 3\n", "application/x-ply", ContentClass::Model},
        {"PLY with CRLF", "ply\r\nformat binary_little_endian 1.0\r\n", "application/x-ply", ContentClass::Model},
        {"TrueType", pad("\0\x01\0\0\0\x0A\0\x80\0\x03\0\x20"s), "font/ttf", ContentClass::Font},
        {"TrueType by name", pad("true\0\x0A\0\x80"s), "font/ttf", ContentClass::Font},
        {"OpenType", pad("OTTO\0\x0A\0\x80"s), "font/otf", ContentClass::Font},
        {"font collection", pad("ttcf\0\x01\0\0\0\0\0\x02"s), "font/collection", ContentClass::Font},
        {"WOFF", pad("wOFF\0\x01\0\0"s), "font/woff", ContentClass::Font},
        {"WOFF2", pad("wOF2\0\x01\0\0"s), "font/woff2", ContentClass::Font},
        {"UTF-8 text", "just some words\nand a second line\n", "text/plain", ContentClass::Text},
        {"UTF-8 text with a mark", "\xEF\xBB\xBFwords\n", "text/plain", ContentClass::Text},
        {"UTF-16 text", "\xFF\xFEw\0o\0r\0d\0s\0"s, "text/plain", ContentClass::Text},
        {"UTF-8 text cut inside a character", "caf\xC3\xA9 and caf\xC3", "text/plain", ContentClass::Text},
    };
    for (const auto& row : rows) {
      const auto found = detectContent(row.bytes);
      if (!found || found->mime != row.mime || found->kind != row.kind) {
        std::println(stderr, "wrong detection for {}", row.what);
      }
      TEST_CHECK(found.has_value());
      TEST_CHECK(found->mime == row.mime);
      TEST_CHECK(found->kind == row.kind);
      TEST_CHECK(i18n::tr(found->phraseKey) != found->phraseKey);
    }
  }

  // The tar magic sits at offset 257, and a transport stream is told by three sync bytes.
  void farMarkers() {
    std::string tar(512, '\0');
    tar.replace(257, 5, "ustar");
    auto found = detectContent(tar);
    TEST_CHECK(found && found->mime == "application/x-tar" && found->kind == ContentClass::Archive);
    std::string transport(4096, '\0');
    for (const auto at : {0, 188, 376}) {
      transport[static_cast<std::size_t>(at)] = 'G';
    }
    found = detectContent(transport);
    TEST_CHECK(found && found->mime == "video/mp2t" && found->kind == ContentClass::Video);
    transport[376] = '\0';
    TEST_CHECK(!detectContent(transport));
  }

  // Bytes that look like a signature in part, or like nothing, name no format; plain words that start like one are
  // text.
  void lookalikes() {
    for (const std::string& bytes : {
             ""s,
             "\x89PNG"s,                                   // cut short of the signature
             pad("BM\0\0\0\0\0\0\0\0\0\0\0\0\x07\0\0\0"s), // no DIB header size
             "\xFF\xFB\xFF\xFF"s,                          // a frame header whose bitrate index is 15
             pad("\xFF\xFB\x90\x64"s),                     // one frame and no second one where its length says
             mp3Frames(1) + "\xFF\xFB\x90"s,               // the second frame cut short by the head
             mp3Frames(1) + "\xFF\xFB\xF0\x64"s,           // the second frame has a bitrate index of 15
             pad("\xFF\xFB\x00\x64"s),                     // free format: no length to find the next frame by
             pad("\xFF\xF1\x3C\x80"s),                     // AAC whose sampling frequency index is 15
             pad("\xFF\xF1\x34\x80"s),                     // and 13
             pad("\xFF\xF1\x50\x80"s),                     // an ADTS header whose frame length is zero
             "\xFF\xF1\x50\x80\x08"s,                      // one cut before its seventh byte
             pad("\xFF"s, 1),                              // a head of one byte
             "\xFF\xFE\x01\0\x02\0\x03\0\x04\0\x05\0"s,    // a UTF-16 mark in front of control characters
             "\xFE\xFF\xD8\x00\xD8\x00\xD8\x00"s,          // and of lone surrogates
             "\xEF\xBB\xBF\x01\x02\x03\0\0"s,              // a UTF-8 mark in front of control characters
             pad("\0\0\0\x18"
                 "ftypcrx "s), // a Canon CR3 photo, whose brand is no video's
             ftyp("XYZW"),
             ftyp("\x01\x02\x03\x04"),
             pad("RIFF\0\0\0\0WAVX"s),
             pad("\0\0\x01\0\0\0"s),     // an icon directory of no images
             pad("glTF\x01\0\0\0"s),     // a glTF version no reader knows
             pad("\0\x01\0\0\0\0\0\0"s), // a TrueType tag with no tables
             "ply\0 and other words\n"s, // not a header line
             std::string(300, '\0'),
             "binary \x01\x02\x03 controls"s,
             "\xC3\x28 not utf-8"s,
         }) {
      if (const auto found = detectContent(bytes)) {
        std::println(stderr, "a lookalike of {} bytes is told as {}", bytes.size(), found->mime);
      }
      TEST_CHECK(!detectContent(bytes));
    }
    for (const std::string& bytes : {
             "BM and some words more"s,
             "<html><svg></svg></html>"s,       // a page that embeds a picture is not one
             "<?xml version=\"1.0\"?><note/>"s, // other XML is text
             "P7 words\nWIDTH 1\nENDHDR\n"s,    // a first line that is more than P7 and blanks
             "P7\nWIDTH 1\nHEIGHT 1\n"s,        // no ENDHDR line
         }) {
      const auto found = detectContent(bytes);
      TEST_CHECK(found && found->kind == ContentClass::Text);
    }
  }

  // A head of one byte and a head cut at the last byte the look reads: the markers of a document sit in entry names
  // only, and nothing reads past the head.
  void headSizes() {
    for (const char byte : {'\xFF', '\xFE', '\xEF', 'P', 'R', 'O', 'G'}) {
      const auto found = detectContent(std::string(1, byte));
      TEST_CHECK(!found || found->kind == ContentClass::Text);
    }
    const auto words = zip("readme.txt", "see [Content_Types].xml and word/ and xl/");
    auto head = words + std::string(luciole::kContentHeadBytes - 1 - words.size(), ' ');
    TEST_CHECK(head.size() == luciole::kContentHeadBytes - 1);
    TEST_CHECK(detectContent(head)->mime == "application/zip");
    // The name of the second entry is cut by the head: no document is told from half a name.
    const auto cut = zip("[Content_Types].xml", "<Types/>", zip("word/document.xml", ""));
    for (const auto size : {cut.size() - 1, cut.size() - 12}) {
      TEST_CHECK(detectContent(cut.substr(0, size))->mime == "application/zip");
    }
    TEST_CHECK(detectContent(cut)->kind == ContentClass::Document);
    // A second MPEG audio frame that starts at the last byte of the head is not there.
    const auto frames = mp3Frames(2);
    TEST_CHECK(detectContent(frames.substr(0, 417 + 3)) == std::nullopt);
    TEST_CHECK(detectContent(frames.substr(0, 417 + 4))->mime == "audio/mpeg");
  }

  // A signature wins over the text rule, and only the first kHeadBytes are read.
  void headBound() {
    std::string pdf = "%PDF-1.4\nplain words\n";
    TEST_CHECK(detectContent(pdf)->kind == ContentClass::Pdf);
    std::string late(luciole::kContentHeadBytes, ' ');
    late += "%PDF-";
    TEST_CHECK(detectContent(late)->kind == ContentClass::Text);
  }
} // namespace

int main() {
  table();
  farMarkers();
  lookalikes();
  headBound();
  headSizes();
  return 0;
}
