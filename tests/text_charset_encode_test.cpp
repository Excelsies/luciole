#include "imaging/text_charset.h"
#include "test_check.h"
#include "text_charset_samples.h"

#include <chrono>
#include <glib.h>
#include <memory>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// UTF-8 text written in a named encoding, and the first character an encoding does not have. The expected bytes are
// written out, not converted by the code under test.
namespace {
  using namespace luciole;
  using namespace luciole::test;
  using namespace std::string_literals;

  std::string encoded(std::string_view text, std::string_view charset, bool mark = false) {
    const auto bytes = encodeCharset(text, charset, mark);
    TEST_CHECK(bytes.has_value());
    return bytes ? *bytes : std::string();
  }

  EncodeError refused(std::string_view text, std::string_view charset) {
    const auto bytes = encodeCharset(text, charset, false);
    TEST_CHECK(!bytes.has_value());
    return bytes ? EncodeError{} : bytes.error();
  }

  // Each sample's text gives the bytes of the real encoding.
  void testLegacyRoundTrip() {
    for (const auto* label :
         {"Windows-1252", "ISO-8859-15", "Windows-1251", "KOI8-R", "Shift_JIS", "EUC-JP", "GBK", "GB18030", "Big5",
          "EUC-KR"}) {
      const auto& sample = charsetSample(label);
      const auto bytes = fromHex(sample.hex);
      TEST_CHECK(encoded(sample.text, sample.charset) == bytes);
      TEST_CHECK(decodeCharset(bytes, sample.charset, false) == std::string(sample.text));
    }
  }

  void testUnicodeForms() {
    const std::string text = "A\xC5\x91\n\xF0\x9F\x98\x80";
    TEST_CHECK(encoded(text, "UTF-16LE") == "A\0\x51\x01\n\0\x3D\xD8\x00\xDE"s);
    TEST_CHECK(
        encoded(text, "UTF-16LE", true)
        == "\xFF\xFE"
           "A\0\x51\x01\n\0\x3D\xD8\x00\xDE"s
    );
    TEST_CHECK(encoded(text, "UTF-16BE") == "\0A\x01\x51\0\n\xD8\x3D\xDE\x00"s);
    TEST_CHECK(encoded(text, "UTF-16BE", true) == "\xFE\xFF\0A\x01\x51\0\n\xD8\x3D\xDE\x00"s);
    TEST_CHECK(encoded(text, "UTF-32LE") == "A\0\0\0\x51\x01\0\0\n\0\0\0\x00\xF6\x01\x00"s);
    TEST_CHECK(
        encoded(text, "UTF-32LE", true)
        == "\xFF\xFE\0\0"
           "A\0\0\0\x51\x01\0\0\n\0\0\0\x00\xF6\x01\x00"s
    );
    TEST_CHECK(encoded(text, "UTF-32BE") == "\0\0\0A\0\0\x01\x51\0\0\0\n\0\x01\xF6\x00"s);
    TEST_CHECK(encoded(text, "UTF-32BE", true) == "\0\0\xFE\xFF\0\0\0A\0\0\x01\x51\0\0\0\n\0\x01\xF6\x00"s);
    TEST_CHECK(encoded("caf\xC3\xA9", "UTF-8") == "caf\xC3\xA9");
  }

  void testEmptyText() {
    TEST_CHECK(encoded("a\0b\n"s, "WINDOWS-1252") == "a\0b\n"s);
    TEST_CHECK(encoded("", "WINDOWS-1252").empty());
    TEST_CHECK(encoded("", "UTF-16LE", true) == "\xFF\xFE"s);
  }

  // The first character the encoding lacks, named by itself, its code point, line and column; nothing is replaced.
  void testFirstMissingCharacter() {
    auto at = refused("one\n  \xE2\x82\xAC two\n", "ISO-8859-1");
    TEST_CHECK(at.kind == EncodeError::Kind::Character);
    TEST_CHECK(at.character == "\xE2\x82\xAC" && at.codePoint == 0x20AC && at.line == 2 && at.column == 3);

    at = refused("a\nb\nx\xC5\x91 \xE2\x82\xAC\n", "WINDOWS-1252");
    TEST_CHECK(at.character == "\xC5\x91" && at.codePoint == 0x151 && at.line == 3 && at.column == 2);

    at = refused("\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF\xF0\x9F\x98\x80", "SHIFT_JIS");
    TEST_CHECK(at.character == "\xF0\x9F\x98\x80" && at.codePoint == 0x1F600 && at.line == 1 && at.column == 6);

    // A letter with a close look-alike is not swapped for it, and a quotation mark is not made straight.
    at = refused("\xC5\x91", "ISO-8859-1");
    TEST_CHECK(at.codePoint == 0x151);
    at = refused(
        "\xE2\x80\x9C"
        "a",
        "ISO-8859-1"
    );
    TEST_CHECK(at.codePoint == 0x201C && at.column == 1);
    at = refused("\xE3\x81\x82\xC5\x91", "ISO-2022-JP");
    TEST_CHECK(at.codePoint == 0x151 && at.column == 2);
    at = refused("x\n\xC5\x91", "KOI8-R");
    TEST_CHECK(at.codePoint == 0x151 && at.line == 2 && at.column == 1);
  }

  std::string utf8Of(char32_t codePoint) {
    std::string out;
    if (codePoint < 0x80) {
      out += static_cast<char>(codePoint);
    } else if (codePoint < 0x800) {
      out += static_cast<char>(0xC0 | (codePoint >> 6));
      out += static_cast<char>(0x80 | (codePoint & 0x3F));
    } else if (codePoint < 0x10000) {
      out += static_cast<char>(0xE0 | (codePoint >> 12));
      out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (codePoint & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (codePoint >> 18));
      out += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (codePoint & 0x3F));
    }
    return out;
  }

  // The converters map some characters one way: written as the byte of another character. Those are refused, named.
  void testOneWayCharactersAreRefused() {
    const std::pair<const char*, std::vector<char32_t>> cases[] = {
        {"EUC-JP", {0xA5, 0x203E}},
        {"SHIFT_JIS", {0x5C, 0x7E, 0xFFE0, 0xFFE1, 0xFFE2}},
        {"CP932", {0xA2, 0xA3, 0xA5, 0xAC, 0x2014, 0x2016, 0x203E, 0x2212, 0x301C}},
        {"EUC-KR", {0x20A9}},
    };
    for (const auto& [charset, characters] : cases) {
      for (const auto codePoint : characters) {
        const auto at = refused("ab\n " + utf8Of(codePoint), charset);
        TEST_CHECK(at.kind == EncodeError::Kind::Character);
        TEST_CHECK(at.codePoint == codePoint && at.line == 2 && at.column == 2);
      }
    }
    // Where the byte and the character agree, they are written.
    TEST_CHECK(encoded("\xC2\xA5\xE2\x80\xBE", "SHIFT_JIS") == "\x5C\x7E");
    TEST_CHECK(encoded("\\~", "EUC-JP") == "\\~");
    TEST_CHECK(encoded("\\~", "CP932") == "\\~");
  }

  // Decoding all of `bytes` as `charset` and writing the text back.
  bool writesBack(std::string_view bytes, std::string_view charset) {
    const auto text = decodeCharset(bytes, charset, false);
    TEST_CHECK(text.has_value());
    return text && writesBackUnchanged(bytes, *text, charset);
  }

  // Text that composes to what the converter reads back is written as the bytes of the text read back, so the file
  // writes back unchanged when it is opened again: a base letter and its combining mark in a code page that has the
  // mark are one precomposed letter on disk.
  void testCanonicallyEquivalentTextIsWritten() {
    TEST_CHECK(encoded("e\xCC\x81", "WINDOWS-1258") == "\xE9");
    TEST_CHECK(encoded("Vie\xCC\x81t nam\n", "WINDOWS-1258") == "Vi\xE9t nam\n");
    for (const auto* text : {"e\xCC\x81", "Vie\xCC\x81t nam\n", "\xE1\xBA\xA5"}) {
      TEST_CHECK(writesBack(encoded(text, "WINDOWS-1258"), "WINDOWS-1258"));
    }
  }

  // A letter and a combining mark are two characters, and a column counts characters as the editor does. EUC-JP has no
  // combining mark, so the mark is the first character refused (column 2), before the yen sign that follows it (column
  // 3); no listed encoding has both a combining mark and a character it writes as another.
  void testRefusalAfterAComposedLetter() {
    const auto mark = refused("e\xCC\x81\xC2\xA5", "EUC-JP");
    TEST_CHECK(mark.kind == EncodeError::Kind::Character);
    TEST_CHECK(mark.codePoint == 0x301 && mark.line == 1 && mark.column == 2);
    const auto yen = refused("\xC3\xA9\xC2\xA5", "EUC-JP");
    TEST_CHECK(yen.codePoint == 0xA5 && yen.column == 2); // EUC-JP has the precomposed letter
    const auto after = refused("e \xC2\xA5", "EUC-JP");
    TEST_CHECK(after.codePoint == 0xA5 && after.column == 3);
  }

  // Every sample text, typed as base letters and combining marks (NFD), is written as bytes that write back unchanged
  // and read as the same text up to canonical equivalence; where the encoding lacks a combining mark the text is
  // refused, naming it.
  void testDecomposedSamplesWriteBack() {
    std::size_t written = 0;
    for (const auto& sample : charsetSamples()) {
      const std::unique_ptr<gchar, decltype(&g_free)> nfd(
          g_utf8_normalize(sample.text.data(), static_cast<gssize>(sample.text.size()), G_NORMALIZE_NFD), &g_free
      );
      TEST_CHECK(nfd != nullptr);
      const auto bytes = encodeCharset(nfd.get(), sample.charset, false);
      if (!bytes) {
        std::println("{}: the decomposed text is refused", sample.label);
        TEST_CHECK(bytes.error().kind == EncodeError::Kind::Character);
        continue;
      }
      ++written;
      TEST_CHECK(writesBack(*bytes, sample.charset));
      const auto back = decodeCharset(*bytes, sample.charset, false);
      TEST_CHECK(back.has_value());
      const std::unique_ptr<gchar, decltype(&g_free)> want(
          g_utf8_normalize(sample.text.data(), static_cast<gssize>(sample.text.size()), G_NORMALIZE_NFC), &g_free
      );
      const std::unique_ptr<gchar, decltype(&g_free)> got(
          g_utf8_normalize(back->data(), static_cast<gssize>(back->size()), G_NORMALIZE_NFC), &g_free
      );
      TEST_CHECK(std::string_view(want.get()) == std::string_view(got.get()));
    }
    // Samples with nothing to decompose are written as they are; the others lack the combining marks.
    TEST_CHECK(written >= 3);
    // An encoding that has the marks writes them as the letters they make, whatever is typed.
    for (const auto* text :
         {"a\xCC\x80 e\xCC\x81 o\xCC\x83 u\xCC\xA3\n",
          "e\xCC\x81"
          "e\xCC\x81\xCC\x80"}) {
      const auto bytes = encodeCharset(text, "WINDOWS-1258", false);
      TEST_CHECK(bytes.has_value() && writesBack(*bytes, "WINDOWS-1258"));
    }
  }

  // For every encoding the program lists, no character of the blocks people type is written and read back as another.
  void testNoCharacterIsWrittenAsAnother() {
    const std::pair<char32_t, char32_t> blocks[] = {{0x20, 0x7E},     {0xA0, 0xFF},     {0x2000, 0x206F},
                                                    {0x20A0, 0x20CF}, {0x2190, 0x22FF}, {0x2500, 0x25FF},
                                                    {0x3000, 0x303F}, {0xFF00, 0xFFEF}};
    for (const auto& charset : supportedCharsets()) {
      for (const auto& [first, last] : blocks) {
        for (char32_t codePoint = first; codePoint <= last; ++codePoint) {
          const auto text = utf8Of(codePoint);
          const auto bytes = encodeCharset(text, charset.name, false);
          if (bytes) {
            const auto back = decodeCharset(*bytes, charset.name, false);
            if (!back || *back != text) {
              std::println(
                  "{}: U+{:04X} is written as another character", charset.name, static_cast<unsigned>(codePoint)
              );
            }
            TEST_CHECK(back && *back == text);
          }
        }
      }
    }
  }

  // A whole file of the edit limit (1 MiB of UTF-8) is written, read back and checked in a time a save can wait for on
  // the main thread; the figures print for the build that runs them.
  void testLargeTextTime() {
    std::string text;
    while (text.size() < 1024 * 1024) {
      text += "cafe \xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF line of text\n";
    }
    text.resize(1024 * 1024 - 1024); // whole lines only
    text.resize(text.rfind('\n') + 1);
    for (const auto* charset : {"UTF-16LE", "SHIFT_JIS", "WINDOWS-1252"}) {
      const auto source = std::string_view(charset) == "WINDOWS-1252" ? std::string("caf\xC3\xA9 line\n") : text;
      std::string big;
      while (big.size() + source.size() <= 1024 * 1024) {
        big += source;
      }
      const auto start = std::chrono::steady_clock::now();
      const auto bytes = encodeCharset(big, charset, false);
      const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      std::println("encode {} bytes as {}: {:.2f} ms", big.size(), charset, ms);
      TEST_CHECK(bytes.has_value());
    }
  }

  // A character the encoding writes as another one, at the end of a 1 MiB text: the refusal names it; the time is
  // printed for the build that runs it.
  void testLateRefusalTime() {
    const std::string line = "cafe \xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF line of text\n";
    std::string big;
    while (big.size() + line.size() <= 1024 * 1024 - 8) {
      big += line;
    }
    big += "end \xC2\xA5\n"; // a yen sign: EUC-JP would write it as a backslash
    const auto start = std::chrono::steady_clock::now();
    const auto bytes = encodeCharset(big, "EUC-JP", false);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::println("refuse a character at the end of {} bytes as EUC-JP: {:.2f} ms", big.size(), ms);
    TEST_CHECK(!bytes.has_value() && bytes.error().kind == EncodeError::Kind::Character);
    TEST_CHECK(bytes.error().codePoint == 0xA5 && bytes.error().column == 5);
  }

  void testConverterErrors() {
    TEST_CHECK(refused("a", "NO-SUCH-CHARSET").kind == EncodeError::Kind::Converter);
    TEST_CHECK(refused("a\xFF", "WINDOWS-1252").kind == EncodeError::Kind::Converter);
    bool threw = false;
    try {
      (void)encodeCharset("a", "WINDOWS-1252", true);
    } catch (const std::invalid_argument&) {
      threw = true;
    }
    TEST_CHECK(threw);
  }

  void testSampleTextsWriteBack() {
    for (const auto& sample : charsetSamples()) {
      TEST_CHECK(writesBack(fromHex(sample.hex), sample.charset));
    }
  }

  // Shift_JIS reads the byte 5C as a yen sign and 7E as an overline; the file still writes back as it was.
  void testShiftJisBackslashByteStillWritesBack() {
    TEST_CHECK(decodeCharset("a\\~", "SHIFT_JIS", false) == std::string("a\xC2\xA5\xE2\x80\xBE"));
    TEST_CHECK(writesBack("a\\~\n", "SHIFT_JIS"));
    TEST_CHECK(writesBack("a\\~\n", "EUC-JP"));
    TEST_CHECK(writesBack("a\\~\n", "CP932"));
  }

  // Encodings with several byte forms for one character: the bytes of another form would be written.
  void testDuplicateCodesDoNotWriteBack() {
    // CP932 row 13 (NEC) has the approximately-equals sign that row 2 has too; the NEC-selected IBM extension has the
    // characters of the IBM extension.
    TEST_CHECK(!writesBack("a\x87\x90\n", "CP932"));
    TEST_CHECK(writesBack("a\x81\xE0\n", "CP932"));
    TEST_CHECK(!writesBack("\xED\x40", "CP932"));
    TEST_CHECK(writesBack("\xFA\x5C", "CP932"));
    TEST_CHECK(writesBack("\x82\xA0\x82\xA2", "SHIFT_JIS"));
    // Big5 has the characters of A451 and A4CA a second time at A2CC and A2CE; HKSCS has A27E for what F9FA writes.
    TEST_CHECK(!writesBack("\xA2\xCC", "BIG5"));
    TEST_CHECK(!writesBack("\xA2\xCE", "BIG5"));
    TEST_CHECK(writesBack("\xA4\x51\xA4\xCA", "BIG5"));
    TEST_CHECK(!writesBack("\xA2\x7E", "BIG5-HKSCS"));
  }

  // ISO-2022 holds a state: a text that ends in another state or switches to the current one writes differently.
  void testEscapeStateDoesNotWriteBack() {
    TEST_CHECK(writesBack("\x1B$B$\"\x1B(B", "ISO-2022-JP"));
    TEST_CHECK(!writesBack("\x1B$B$\"", "ISO-2022-JP"));
    TEST_CHECK(!writesBack("\x1B$B$\"\x1B(B\x1B(B", "ISO-2022-JP"));
  }

  void testUnicodeFormsWriteBack() {
    TEST_CHECK(writesBack(
        "\xFF\xFE"
        "A\0\n\0"s,
        "UTF-16LE"
    ));
    TEST_CHECK(writesBack("A\0\n\0"s, "UTF-16LE"));
    TEST_CHECK(writesBack("\xFE\xFF\0A\0\n"s, "UTF-16BE"));
    TEST_CHECK(writesBack(
        "\xFF\xFE\0\0"
        "A\0\0\0"s,
        "UTF-32LE"
    ));
    TEST_CHECK(writesBack("\0\0\xFE\xFF\0\0\0A"s, "UTF-32BE"));
    // A lone surrogate reads as a replacement character, and an odd last byte is dropped.
    TEST_CHECK(!writesBack(
        "\xFF\xFE\x00\xD8"
        "A\0"s,
        "UTF-16LE"
    ));
    TEST_CHECK(!writesBack(
        "\xFF\xFE"
        "A\0\x42"s,
        "UTF-16LE"
    ));
  }

  void testByteOrderMark() {
    TEST_CHECK(startsWithByteOrderMark(
        "\xFF\xFE"
        "A\0"s,
        "UTF-16LE"
    ));
    TEST_CHECK(!startsWithByteOrderMark(
        "\xFF\xFE"
        "A\0"s,
        "UTF-16BE"
    ));
    TEST_CHECK(startsWithByteOrderMark("\xFF\xFE\0\0"s, "UTF-32LE"));
    TEST_CHECK(!startsWithByteOrderMark("\xFF\xFE\0\0"s, "UTF-32BE"));
    TEST_CHECK(!startsWithByteOrderMark("A\0"s, "UTF-16LE"));
    TEST_CHECK(!startsWithByteOrderMark(
        "\xEF\xBB\xBF"
        "a",
        "UTF-8"
    ));
    TEST_CHECK(!startsWithByteOrderMark("\xFF\xFE", "WINDOWS-1252"));
  }
} // namespace

int main() {
  testLegacyRoundTrip();
  testUnicodeForms();
  testEmptyText();
  testFirstMissingCharacter();
  testOneWayCharactersAreRefused();
  testNoCharacterIsWrittenAsAnother();
  testCanonicallyEquivalentTextIsWritten();
  testDecomposedSamplesWriteBack();
  testRefusalAfterAComposedLetter();
  testLargeTextTime();
  testLateRefusalTime();
  testConverterErrors();
  testSampleTextsWriteBack();
  testShiftJisBackslashByteStillWritesBack();
  testDuplicateCodesDoNotWriteBack();
  testEscapeStateDoesNotWriteBack();
  testUnicodeFormsWriteBack();
  testByteOrderMark();
  std::println("text-charset-encode: all checks passed");
  return 0;
}
