#include "imaging/text_charset.h"
#include "test_check.h"
#include "text_charset_samples.h"

#include <print>
#include <stdexcept>
#include <string>
#include <string_view>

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

  // Decoding all of `bytes` as `charset` and writing the text back.
  bool writesBack(std::string_view bytes, std::string_view charset) {
    const auto text = decodeCharset(bytes, charset, false);
    TEST_CHECK(text.has_value());
    return text && writesBackUnchanged(bytes, *text, charset);
  }

  void testSampleTextsWriteBack() {
    for (const auto& sample : charsetSamples()) {
      TEST_CHECK(writesBack(fromHex(sample.hex), sample.charset));
    }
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
  testConverterErrors();
  testSampleTextsWriteBack();
  testDuplicateCodesDoNotWriteBack();
  testEscapeStateDoesNotWriteBack();
  testUnicodeFormsWriteBack();
  testByteOrderMark();
  std::println("text-charset-encode: all checks passed");
  return 0;
}
