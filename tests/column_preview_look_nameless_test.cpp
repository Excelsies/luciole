#include "column_preview_fixture.h"
#include "column_preview_look_support.h"
#include "column_preview_rig.h"
#include "fs/archive_container_types.h"
#include "media/media_player.h"
#include "table_fixture.h"
#include "test_check.h"
#include "ui/controls/media_view.h"
#include "ui/controls/mesh_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/workbench/pdf_pages_view.h"

#include <archive.h>
#include <archive_entry.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <print>
#include <string>
#include <vector>

// A file whose name says nothing: the listing types it by its contents, the way the real listing does, so the
// preview is given the type a window gives it. The header already names a picture, a PDF or a plain ZIP, so those are
// shown as they are and no note says anything; a Word or Excel file hides in a ZIP type, and a model or a sound in a
// type the page has no preview for, so those are looked at, and the note says the name did not.
namespace {
  using namespace luciole::test::look;
  using namespace std::string_literals;
  namespace table = luciole::test::table;
  namespace fs = std::filesystem;

  constexpr auto kWordNote = "This file holds a Word document, which its name does not say.";
  constexpr auto kExcelNote = "This file holds an Excel workbook, which its name does not say.";

  std::string readAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  // The bytes of the ZIP of `members`; the file is made in the fixture folder and removed.
  std::string zipBytes(Rig& rig, const std::vector<table::ZipMember>& members, bool deflate = true) {
    const auto path = rig.files.folder() / "made.zip.tmp";
    table::writeZip(path, members, true, deflate);
    auto bytes = readAll(path);
    fs::remove(path);
    return bytes;
  }

  // A gzip-compressed tar with two files.
  std::string tarGzBytes(Rig& rig) {
    const auto path = rig.files.folder() / "made.tgz.tmp";
    archive* out = archive_write_new();
    TEST_CHECK(archive_write_add_filter_gzip(out) == ARCHIVE_OK);
    TEST_CHECK(archive_write_set_format_ustar(out) == ARCHIVE_OK);
    TEST_CHECK(archive_write_open_filename(out, path.c_str()) == ARCHIVE_OK);
    for (const std::string name : {"a.txt", "b.txt"}) {
      archive_entry* entry = archive_entry_new();
      archive_entry_set_pathname(entry, name.c_str());
      archive_entry_set_filetype(entry, AE_IFREG);
      archive_entry_set_perm(entry, 0644);
      archive_entry_set_size(entry, 3);
      TEST_CHECK(archive_write_header(out, entry) == ARCHIVE_OK);
      TEST_CHECK(archive_write_data(out, "hi\n", 3) == 3);
      archive_entry_free(entry);
    }
    TEST_CHECK(archive_write_close(out) == ARCHIVE_OK);
    archive_write_free(out);
    auto bytes = readAll(path);
    fs::remove(path);
    return bytes;
  }

  void putU32(std::string& out, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
  }

  // A glTF binary of one triangle.
  std::string glbBytes() {
    std::string binary;
    for (const float value : {0.F, 0.F, 0.F, 1.F, 0.F, 0.F, 0.F, 1.F, 0.F}) {
      std::uint32_t bits = 0;
      static_assert(sizeof bits == sizeof value);
      __builtin_memcpy(&bits, &value, sizeof bits);
      putU32(binary, bits);
    }
    std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
                       R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
                       R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36}],)"
                       R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",)"
                       R"("min":[0,0,0],"max":[1,1,0]}],"buffers":[{"byteLength":36}]})";
    json.resize((json.size() + 3) / 4 * 4, ' ');
    std::string out = "glTF";
    putU32(out, 2);
    putU32(out, static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + binary.size()));
    putU32(out, static_cast<std::uint32_t>(json.size()));
    out += "JSON" + json;
    putU32(out, static_cast<std::uint32_t>(binary.size()));
    out += "BIN"s + '\0' + binary;
    return out;
  }

  // What the preview of the file shows.
  std::string shows(const Rig& rig) {
    if (rig.preview->load() == nullptr) {
      return rig.preview->overlaid() ? "card" : "nothing";
    }
    if (failed(rig)) {
      return "failed";
    }
    const auto* content = rig.view->content();
    if (dynamic_cast<const luciole::TableView*>(content) != nullptr) {
      return "table";
    }
    if (dynamic_cast<const TextTileView*>(content) != nullptr) {
      return "text";
    }
    if (picture(rig) != nullptr) {
      return "picture";
    }
    if (dynamic_cast<const luciole::PdfPagesView*>(content) != nullptr) {
      return "pages";
    }
    if (dynamic_cast<const MediaView*>(content) != nullptr) {
      return "player";
    }
    if (dynamic_cast<const MeshView*>(content) != nullptr) {
      return "model";
    }
    return rig.preview->load()->status() == luciole::ColumnPreviewStatus::Still ? "card" : "other";
  }

  bool settled(const Rig& rig) {
    return rig.preview->load() == nullptr
        ? rig.preview->overlaid()
        : (rig.preview->load()->status() != luciole::ColumnPreviewStatus::Loading
           && (rig.shown() || failed(rig) || rig.preview->load()->status() == luciole::ColumnPreviewStatus::Still));
  }

  struct Case {
    std::string name;
    std::string bytes;
    std::string type; // the type the listing gives the file
    std::string shows;
    std::string note;
  };

  void check(Rig& rig, const Case& row) {
    addFile(rig, row.name, row.bytes);
    TEST_CHECK(typeOf(rig, row.name) == row.type);
    rig.show(row.name);
    until(rig, [&] { return settled(rig); });
    // The note appears with the switch, so the settled state is the final one.
    if (shows(rig) != row.shows || note(rig) != row.note) {
      std::println(
          stderr, "{} (type {}) shows {} with note '{}', not {} with note '{}'", row.name, typeOf(rig, row.name),
          shows(rig), note(rig), row.shows, row.note
      );
    }
    TEST_CHECK(shows(rig) == row.shows);
    TEST_CHECK(note(rig) == row.note);
    TEST_CHECK(rig.view->noteLabel().visible() == !row.note.empty());
  }

  // The window's gap: a Word or Excel file with no telling name is a ZIP to the listing, and is shown as the
  // document it is.
  void officeFilesWithoutTheirExtension(Rig& rig) {
    const auto word = zipBytes(rig, luciole::test::preview::letterMembers());
    for (const auto* name : {"report.bin", "d-report", "e-report.dat", "f-report.xyz"}) {
      check(rig, {name, word, "application/zip", "text", kWordNote});
      TEST_CHECK(!rig.preview->load()->showsText() && !rig.preview->load()->showsTable());
    }
    const auto sheet =
        zipBytes(rig, table::xlsxMembers({{"Budget", "<row r=\"1\">" + table::textCell("A1", "x") + "</row>"}}));
    for (const auto* name : {"book.bin", "e-book"}) {
      check(rig, {name, sheet, "application/zip", "table", kExcelNote});
      TEST_CHECK(!rig.preview->load()->showsTable() && !rig.preview->load()->showsText());
    }
  }

  // A name that says nothing and a header that names the type: the view is what the type gives, and nothing needs
  // saying.
  void filesTheirHeaderNames(Rig& rig) {
    check(
        rig,
        {"pack.bin", zipBytes(rig, {{"docs/readme.txt", "hello\n"}, {"src/main.cpp", "int main() {}\n"}}),
         "application/zip", "table", ""}
    );
    TEST_CHECK(rig.view->factsLabel().text().contains("2 entries"));
    check(rig, {"photo.bin", jpeg(), "image/jpeg", "picture", ""});
    check(rig, {"doc.bin", luciole::test::pdf::plain(2), "application/pdf", "pages", ""});
    check(rig, {"src.bin", tarGzBytes(rig), "application/gzip", "table", ""});
    check(rig, {"words.bin", "just some words\nin a file\n", "text/plain", "text", ""});
    check(
        rig,
        {"notes.bin", zipBytes(rig, luciole::test::preview::notesMembers(), false),
         "application/vnd.oasis.opendocument.text", "text", ""}
    );
    check(
        rig,
        {"tone.bin", luciole::test::preview::wavBytes(1600), "audio/vnd.wave",
         luciole::MediaPlayer::available() ? "player" : "card", ""}
    );
  }

  // A model, a font and a sound whose type the listing reads from the contents but the page's card cannot show: the
  // loaders of the previews are looked for by the first bytes. A font stays with the card of the page.
  void typesThePageHasNoPreviewFor(Rig& rig) {
    check(
        rig,
        {"scene.bin", glbBytes(), "model/gltf-binary", "model",
         "This file holds a glTF model, which its name does not say."}
    );
    check(rig, {"face.bin", "\0\x01\0\0\0\x0A\0\x80\0\x03\0\x20 and nothing of a font after"s, "font/ttf", "card", ""});
    const bool playback = luciole::MediaPlayer::available();
    const auto ogg = "OggS\0\x02"s + std::string(64, '\0');
    check(
        rig,
        {"sound.bin", ogg, "application/ogg", playback ? "player" : "card",
         playback ? "This file holds an Ogg sound file, which its name does not say." : ""}
    );
    const auto matroska = "\x1A\x45\xDF\xA3\x93\x42\x82\x88matroska"s + std::string(64, '\0');
    check(
        rig,
        {"video.bin", matroska, "application/x-matroska", playback ? "player" : "card",
         playback ? "This file holds a Matroska video, which its name does not say." : ""}
    );
  }
} // namespace

int main(int argc, char** argv) {
  return luciole::test::look::run(argc, argv, "column-preview-look-nameless", [](Rig& rig) {
    filesTheirHeaderNames(rig);
    officeFilesWithoutTheirExtension(rig);
    typesThePageHasNoPreviewFor(rig);
  });
}
