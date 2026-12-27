#include "fs/gio_ptr.h"
#include "fs/location.h"
#include "imaging/text_document_loader.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace {
  using namespace luciole;
  using namespace std::string_literals;
  using namespace std::string_view_literals;
  using formats::Language;
  using formats::LineEnding;
  using State = TextDocumentState;
  namespace fs = std::filesystem;

  const UserFileIdentity kIdentity{.device = 7, .inode = 42, .size = 1234};

  UserFileContent content(std::string bytes, bool truncated = false) {
    return {.bytes = std::move(bytes), .truncated = truncated, .identity = kIdentity, .place = {}};
  }

  TextDocument made(std::string bytes, std::string_view name, std::string_view type = {}, bool truncated = false) {
    return textDocument(content(std::move(bytes), truncated), {.name = name, .contentType = type});
  }

  TextDocument failed(FileErrorKind kind, std::string message = "Permission denied") {
    return textDocument(std::unexpected(FileError{.kind = kind, .message = std::move(message)}), {.name = "a.txt"});
  }

  std::size_t swatchCount(const formats::StyledDocument& document) {
    std::size_t count = 0;
    for (const auto& block : document.blocks) {
      for (const auto& line : block.lines) {
        count += line.swatches.size();
      }
    }
    return count;
  }

  void testCodeIsShown() {
    const auto css = made(".a {\n  color: #ff0000;\n}\n", "style.css");
    TEST_CHECK(css.state == State::Shown);
    TEST_CHECK(css.document != nullptr && swatchCount(*css.document) == 1);
    TEST_CHECK(css.kind.language == Language::Css);
    TEST_CHECK(css.facts.lines == 3 && css.facts.bytes == 25 && !css.facts.cut);
    TEST_CHECK(css.facts.text.lineEnding == LineEnding::Lf && css.facts.text.validUtf8 && css.facts.text.finalNewline);
    TEST_CHECK(css.identity == kIdentity && css.message.empty());
  }

  void testEncodingAndEndings() {
    const auto marked = made("\xEF\xBB\xBFone\r\ntwo\r\nthree", "notes.txt");
    TEST_CHECK(marked.state == State::Shown);
    TEST_CHECK(marked.facts.text.byteOrderMark && marked.facts.text.lineEnding == LineEnding::CrLf);
    TEST_CHECK(!marked.facts.text.finalNewline && marked.facts.lines == 3);
    const auto latin = made("caf\xE9\n", "notes.txt");
    // Bytes that are not UTF-8 are read in a legacy encoding, so the text shown is valid UTF-8.
    TEST_CHECK(latin.state == State::Shown && latin.facts.text.validUtf8);
    TEST_CHECK(!latin.facts.charset.empty() && latin.facts.charset != "UTF-8");
    TEST_CHECK(formats::joinedText(latin.document->blocks[0].lines[0]) == "caf\xC3\xA9");
    const auto empty = made("", "empty.txt");
    TEST_CHECK(empty.state == State::Shown && empty.facts.bytes == 0 && empty.facts.lines == 0);
    TEST_CHECK(empty.document != nullptr);
  }

  void testCut() {
    // A read cut inside a character keeps the facts of the whole characters before it.
    const auto partial = made("abc\ndef \xE2\x82", "notes.txt", {}, true);
    TEST_CHECK(partial.state == State::Cut && partial.facts.cut);
    TEST_CHECK(partial.facts.text.validUtf8 && partial.facts.lines == 2);
    TEST_CHECK(formats::joinedText(partial.document->blocks[0].lines.back()) == "def ");
    std::string many;
    for (int i = 0; i < 2500; ++i) {
      many += "line\n";
    }
    const auto tall = made(many, "many.log");
    TEST_CHECK(tall.state == State::Cut && tall.facts.cut && tall.facts.lines == 2500);
    TEST_CHECK(tall.document->linesCapped && tall.identity == kIdentity);
  }

  void testKindHints() {
    const auto markdown = made("# Title\n", "README", "text/markdown");
    TEST_CHECK(markdown.kind.language == Language::Plain); // the name decides first
    const auto hinted = made("# Title\n", "notes", "text/markdown");
    TEST_CHECK(hinted.state == State::Shown && hinted.kind.language == Language::Markdown);
    const auto json = made("{\"a\":1}", "data", "application/ld+json");
    TEST_CHECK(json.kind.language == Language::Json);
    const auto shell = made("echo hi\n", "run", "application/x-shellscript");
    TEST_CHECK(shell.kind.language == Language::Shell);
    const auto plain = made("just words\n", "words", "text/x-unknown-thing");
    TEST_CHECK(plain.state == State::Shown && plain.kind.language == Language::Plain);
    // Neither the name nor the type says text: the bytes do.
    const auto sniffed = made("hello\n", "blob", "application/octet-stream");
    TEST_CHECK(sniffed.state == State::Shown && sniffed.kind.language == Language::Plain);
  }

  void testNotText() {
    const auto binary = made("ELF\x00\x01\x02"s, "blob", "application/octet-stream");
    TEST_CHECK(binary.state == State::NotText && binary.document != nullptr);
    TEST_CHECK(binary.document->blocks.size() == 1 && binary.document->blocks[0].lines.size() == 1);
    TEST_CHECK(formats::joinedText(binary.document->blocks[0].lines[0]).starts_with("00000000  45 4c 46 00"));
    TEST_CHECK(binary.identity == kIdentity && !binary.facts.cut);
    const auto named = made("a\x00z"s, "notes.txt");
    TEST_CHECK(named.state == State::NotText);
    const auto picture = made("plain", "photo.png", "image/png");
    TEST_CHECK(picture.state == State::NotText);
    const auto large = made(std::string(70 * 1024, '\x01'), "blob", {}, true);
    TEST_CHECK(large.state == State::NotText && large.facts.cut && large.document->bytesCapped);
  }

  void testRefusals() {
    const auto key =
        made("-----BEGIN OPENSSH PRIVATE KEY-----\nabc\n-----END OPENSSH PRIVATE KEY-----\n", "id_ed25519");
    TEST_CHECK(key.state == State::PrivateKey && key.document == nullptr && !key.identity);
    // A certificate followed by a private key, however the MIME database types a .pem: refused.
    const std::string certificate = "-----BEGIN CERTIFICATE-----\nMIIBfake\n-----END CERTIFICATE-----\n";
    const auto bundle = made(
        certificate + "-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----\n", "bundle.pem",
        "application/pkcs7-mime"
    );
    TEST_CHECK(bundle.state == State::PrivateKey && bundle.document == nullptr);
    // A certificate alone is text; a binary container (DER, PKCS#12) is never shown, not even as a hex dump.
    const auto cert = made(certificate, "cert.pem", "application/pkix-cert");
    TEST_CHECK(cert.state == State::Shown && cert.document != nullptr);
    // PEM text with a BOM and CRLF, a UTF-8 comment, or an `openssl x509 -text` header is text, not a container.
    for (const auto& pem : {
             "\xEF\xBB\xBF" + certificate,
             std::string("-----BEGIN CERTIFICATE-----\r\nMIIBfake\r\n-----END CERTIFICATE-----\r\n"),
             "# émetteur : Société Générale – 日本\n" + certificate,
             "Certificate:\n    Data:\n        Version: 3 (0x2)\n        Subject: CN=example\n\f\n" + certificate,
         }) {
      const auto shown = made(pem, "cert.pem", "application/pkix-cert");
      TEST_CHECK(shown.state == State::Shown && shown.document != nullptr);
    }
    // A multi-byte character cut at the end of the bytes read is text when the file goes on, binary when it does not.
    const std::string cutAt = certificate + "caf\xC3";
    TEST_CHECK(made(cutAt, "cert.pem", "application/pkix-cert", true).state == State::Cut);
    TEST_CHECK(made(cutAt, "cert.pem", "application/pkix-cert").state == State::Container);
    // Binary has a control byte or bytes that are not UTF-8.
    TEST_CHECK(made(certificate + "\x01", "cert.pem", "application/pkix-cert").state == State::Container);
    TEST_CHECK(made(certificate + "\xC3\x28", "cert.pem", "application/pkix-cert").state == State::Container);
    const auto der = made("\x30\x82\x01\x0a\x02\x82\x01\x01\x00"s, "cert.der", "application/pkix-cert");
    TEST_CHECK(der.state == State::Container && der.document == nullptr);
    const auto bundleP12 = made("\x30\x82\x0a\x3b\x02\x01\x03"s, "store.p12", "application/x-pkcs12");
    TEST_CHECK(bundleP12.state == State::Container && bundleP12.document == nullptr);
    const auto changed = failed(FileErrorKind::Changed);
    TEST_CHECK(changed.state == State::Changed && changed.document == nullptr);
    const auto denied = failed(FileErrorKind::Denied);
    TEST_CHECK(denied.state == State::Unreadable && denied.message == "Permission denied" && !denied.identity);
    const auto missing = failed(FileErrorKind::Missing, "No such file or directory");
    TEST_CHECK(missing.state == State::Unreadable && missing.message == "No such file or directory");
    TEST_CHECK(failed(FileErrorKind::Cancelled).state == State::Cancelled);
  }

  // A private folder.
  struct Folder {
    luciole::test::TempFolder tempFolder{"luciole-text-document"};
    fs::path path = tempFolder.path();

    fs::path write(std::string_view name, std::string_view bytes) const {
      const auto file = path / name;
      std::ofstream(file, std::ios::binary) << bytes;
      return file;
    }
  };

  TextDocument loaded(const fs::path& file, std::string_view type, const CancelToken& token = {}) {
    std::optional<TextDocument> result;
    startTextDocumentLoad(
        Location::fromPath(file.native()), {.name = file.filename().string(), .contentType = type}, token,
        [&](TextDocument document) { result = std::move(document); }
    );
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!result) {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return std::move(*result);
  }

  void testLoadsFromDisk() {
    const Folder folder;
    const auto json = folder.write("data.json", "{\"name\":\"x\",\"list\":[1,2]}\n");
    const auto shown = loaded(json, "application/json");
    TEST_CHECK(shown.state == State::Shown && shown.kind.language == Language::Json);
    TEST_CHECK(shown.identity && shown.identity->size == 26);
    TEST_CHECK(shown.document->blocks.size() == 1 && shown.document->blocks[0].lines.size() > 3);
    const auto big = folder.write("big.txt", std::string(300 * 1024, 'a'));
    const auto cut = loaded(big, "text/plain");
    TEST_CHECK(cut.state == State::Cut && cut.facts.bytes == kTextDocumentReadBytes);
    TEST_CHECK(cut.identity && cut.identity->size == 300 * 1024);
    TEST_CHECK(loaded(folder.path / "missing.txt", "text/plain").state == State::Unreadable);
    const CancelToken cancelled;
    cancelled.cancel();
    TEST_CHECK(loaded(json, "application/json", cancelled).state == State::Cancelled);
  }

  // Every byte that can be shown has been checked: the check covers all bytes read, and nothing past them is ever
  // shown, so a key block beyond the first window is either refused (inside it) or cannot be reached (outside it).
  void testNothingUncheckedIsShown() {
    const Folder folder;
    const std::string key = "-----BEGIN PRIVATE KEY-----\nabc\n-----END PRIVATE KEY-----\n";
    std::string filler;
    while (filler.size() < kTextDocumentReadBytes + 4096) {
      filler += "-----BEGIN CERTIFICATE-----\nMIIBfake\n-----END CERTIFICATE-----\n";
    }
    const auto inside = loaded(folder.write("inside.pem", key + filler), "application/x-pem-file");
    TEST_CHECK(inside.state == State::PrivateKey && inside.document == nullptr);
    const auto beyond = loaded(folder.write("beyond.pem", filler + key), "application/x-pem-file");
    TEST_CHECK(beyond.state == State::Cut && beyond.facts.bytes == kTextDocumentReadBytes);
    for (const auto& block : beyond.document->blocks) {
      for (const auto& line : block.lines) {
        TEST_CHECK(!formats::joinedText(line).contains("PRIVATE KEY"));
      }
    }
  }

  // Where the language came from: the name or a listed type is known; the bytes or a generic text type are not.
  void testLanguageOrigin() {
    TEST_CHECK(!made("fn main() {}\n", "a.rs", "text/plain").unknownLanguage);
    TEST_CHECK(!made("hello\n", "README", "text/plain").unknownLanguage);
    TEST_CHECK(!made("hello\n", "notes.txt", "text/plain").unknownLanguage);
    TEST_CHECK(!made("{}\n", "data", "application/json").unknownLanguage);
    TEST_CHECK(!made("x = 1\n", "x", "text/x-python").unknownLanguage);
    TEST_CHECK(!made("{}\n", "data", "application/vnd.api+json").unknownLanguage);
    TEST_CHECK(made("defmodule A do\nend\n", "a.ex", "text/plain").unknownLanguage);
    TEST_CHECK(made("defmodule A do\nend\n", "a.ex", "").unknownLanguage);
    TEST_CHECK(made("#!/bin/foo\necho\n", "run", "text/plain").unknownLanguage);
    TEST_CHECK(made("plain words\n", "notes", "application/octet-stream").unknownLanguage);
    TEST_CHECK(made("x\n", "x.zzz", "application/x-perl").unknownLanguage);
    // Nothing shown, nothing to color.
    TEST_CHECK(!made(std::string("a\0b", 3), "a.ex", "text/plain").unknownLanguage);
  }

  // The text the document was styled from: cleaned, and kept only for text the external highlighter may color.
  void testShownText() {
    const auto unknown = made(
        "\xEF\xBB\xBF"
        "a\x01"
        "b\r\nnext\n",
        "a.ex", "text/plain"
    );
    TEST_CHECK(unknown.shownText != nullptr);
    TEST_CHECK(
        *unknown.shownText
        == "a\xE2\x90\x81"
           "b\r\nnext\n"
    );
    TEST_CHECK(made("fn a() {}\n", "a.rs", "text/plain").shownText == nullptr);
    const auto limited = textDocument(
        content("one\ntwo\nthree\n"), {.name = "a.ex", .contentType = "text/plain", .limits = {.lines = 2}}
    );
    TEST_CHECK(limited.shownText != nullptr && *limited.shownText == "one\ntwo\n");
  }

  std::string joined(const TextDocument& document) {
    std::string out;
    for (const auto& block : document.document->blocks) {
      for (const auto& line : block.lines) {
        out += formats::joinedText(line) + "\n";
      }
    }
    return out;
  }

  // The pane's presentation shows a file as written; the page's prints JSON and renders Markdown.
  void testPresentations() {
    const std::string json = "{\"a\":1,\"b\":[2]}\n";
    const auto rendered = textDocument(content(json), {.name = "a.json"});
    TEST_CHECK(rendered.state == State::Shown && joined(rendered).size() > json.size());
    const auto source = textDocument(content(json), {.name = "a.json", .presentation = TextPresentation::Source});
    TEST_CHECK(source.state == State::Shown && joined(source) == json);
    TEST_CHECK(source.document->blocks.size() == 1 && source.document->blocks[0].lines.size() == 1);
    const auto markdown =
        textDocument(content("# Title\n"), {.name = "a.md", .presentation = TextPresentation::Source});
    TEST_CHECK(joined(markdown) == "# Title\n");
    // The limits are the caller's: a line past the column limit is cut and marked.
    const auto narrow = textDocument(
        content(std::string(300, 'x') + "\n"),
        {.name = "a.txt", .presentation = TextPresentation::Source, .limits = {.columns = 240}}
    );
    TEST_CHECK(narrow.document->blocks[0].lines[0].continues);
    TEST_CHECK(formats::joinedText(narrow.document->blocks[0].lines[0]).size() == 240);
  }
} // namespace

int main() {
  testCodeIsShown();
  testEncodingAndEndings();
  testCut();
  testKindHints();
  testNotText();
  testRefusals();
  testLoadsFromDisk();
  testNothingUncheckedIsShown();
  testLanguageOrigin();
  testShownText();
  testPresentations();
  std::println("text-document-loader: all checks passed");
  return 0;
}
