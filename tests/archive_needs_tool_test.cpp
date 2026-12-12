#include "archive_rar_fixtures.h"
#include "archive_sevenzip_fixtures.h"
#include "event_loop/glib_poll_source.h"
#include "fs/file_error.h"
#include "operations/archive_service.h"
#include "temp_folder.h"
#include "test_check.h"
#include "ui/workbench/column_preview_content.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <iterator>
#include <memory>
#include <poll.h>
#include <print>
#include <string>
#include <string_view>
#include <vector>

// Encrypted 7z and encrypted RAR archives are read through the system 7-Zip command. With none installed, both are
// refused in the one sentence the reader owns: the Workbench listing, which recognizes the reader's sentence, says
// "Needs a tool" for either, and a batch extraction fails each of them with it while the plain archive after them
// still extracts.
namespace {
  constexpr std::string_view kSevenZipNeeded =
      "Encrypted 7z and RAR archives need the 7-Zip command (7zz or 7z) installed.";
  namespace fs = std::filesystem;

  luciole::Location location(const fs::path& path) { return luciole::Location::fromPath(path.native()); }

  void write(const fs::path& path, const std::string& bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    TEST_CHECK(stream.good());
  }

  std::string decoded(std::string_view encoded) {
    gsize size = 0;
    const std::unique_ptr<guchar, decltype(&g_free)> bytes(g_base64_decode(encoded.data(), &size), &g_free);
    TEST_CHECK(bytes && size > 32);
    return {reinterpret_cast<const char*>(bytes.get()), size};
  }

  void wait(GlibPollSource& source, const luciole::ArchiveService& service) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (service.busy()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::vector<pollfd> fds;
      const auto first = source.addPollFds(fds);
      TEST_CHECK(::poll(fds.data(), fds.size(), 20) >= 0);
      source.dispatch(fds, first);
    }
  }

  void inspectSaysNeedsATool(GlibPollSource& source, const fs::path& archive) {
    luciole::ArchiveService service;
    TEST_CHECK(service.inspect(location(archive)));
    wait(source, service);
    TEST_CHECK(service.error() && !service.catalog() && !service.passwordRequest());
    TEST_CHECK(service.error()->kind == luciole::FileErrorKind::Unavailable);
    TEST_CHECK(service.error()->message == kSevenZipNeeded);
    TEST_CHECK(luciole::archiveRefusal(*service.error()) == kSevenZipNeeded);
    TEST_CHECK(luciole::archiveBadge(*service.error()) == "Needs a tool");
  }
} // namespace

int main() {
  luciole::test::TempFolder temp{"luciole-archive-needs-tool", "/tmp"};
  const auto& root = temp.path();
  fs::create_directory(root / "tmp");
  TEST_CHECK(::setenv("TMPDIR", (root / "tmp").c_str(), 1) == 0);
  TEST_CHECK(::setenv("PATH", "/luciole-no-helper-tools", 1) == 0);
  ::unsetenv("LUCIOLE_7Z");

  const auto* sevenZip =
      std::ranges::find(sevenzip_fixtures::archives, "encrypted-data", &sevenzip_fixtures::Fixture::name);
  TEST_CHECK(sevenZip != sevenzip_fixtures::archives.end());
  const auto plainRar = decoded(rar_fixtures::archives[0].base64);
  auto encryptedRar = plainRar;
  encryptedRar[10] = static_cast<char>(encryptedRar[10] | static_cast<char>(0x80)); // the headers are encrypted
  fs::create_directories(root / "input");
  fs::create_directories(root / "output");
  const auto encrypted7z = root / "input/a-secret.7z", encryptedRarFile = root / "input/b-secret.rar",
             plain = root / "input/c-plain.rar";
  write(encrypted7z, decoded(sevenZip->base64));
  write(encryptedRarFile, encryptedRar);
  write(plain, plainRar);

  GlibPollSource source;
  inspectSaysNeedsATool(source, encrypted7z);
  inspectSaysNeedsATool(source, encryptedRarFile);

  luciole::ArchiveService batch;
  TEST_CHECK(
      batch.extractMany({location(encrypted7z), location(encryptedRarFile), location(plain)}, location(root / "output"))
  );
  wait(source, batch);
  TEST_CHECK(batch.results().size() == 3);
  for (const std::size_t index : {std::size_t{0}, std::size_t{1}}) {
    const auto& result = batch.results()[index];
    TEST_CHECK(result.outcome == luciole::TransferOutcome::Failed);
    TEST_CHECK(result.error && result.error->message == kSevenZipNeeded);
  }
  TEST_CHECK(batch.results()[2].outcome == luciole::TransferOutcome::Moved);
  TEST_CHECK(fs::exists(root / "output/c-plain/test.txt"));
  TEST_CHECK(!fs::exists(root / "output/a-secret") && !fs::exists(root / "output/b-secret"));
  std::println("archive-needs-tool: all checks passed");
  return 0;
}
