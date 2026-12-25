#include "config/text_place_store.h"

#include "config/settings.h"
#include "config/state_store.h"
#include "config/toml_decoder.h"
#include "fs/xdg_dirs.h"

#include <algorithm>
#include <format>
#include <limits>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>

namespace {
  constexpr std::string_view kFileName = "text_places.toml";

  class Decoder : public luciole::TomlDecoder {
  public:
    using TomlDecoder::TomlDecoder;

    std::optional<std::uint32_t> number(const toml::table& table, std::string_view field, const std::string& key) {
      const auto* node = table.get(field);
      const auto value = node != nullptr ? node->value_exact<std::int64_t>() : std::nullopt;
      if (!value || *value < 1 || *value > std::numeric_limits<std::uint32_t>::max()) {
        issue(node != nullptr ? *node : table, key, "expected a number from 1");
        return std::nullopt;
      }
      return static_cast<std::uint32_t>(*value - 1);
    }

    std::optional<luciole::TextPlaceEntry> entry(const toml::node& node, const std::string& key) {
      const auto* table = node.as_table();
      if (table == nullptr) {
        issue(node, key, "expected a file table");
        return std::nullopt;
      }
      unknownKeys(*table, key + ".", {"uri", "line", "column"}, "unknown text place field");
      const auto before = issues.size();
      auto uri = text(*table, "uri", key + ".uri");
      if (uri) {
        if (const auto error = luciole::storedUriProblem(*uri)) {
          issue(*table->get("uri"), key + ".uri", *error);
        }
      }
      const auto line = number(*table, "line", key + ".line");
      const auto column = number(*table, "column", key + ".column");
      if (issues.size() != before || !uri || !line || !column) {
        return std::nullopt;
      }
      return luciole::TextPlaceEntry{.uri = std::move(*uri), .place = {.line = *line, .column = *column}};
    }
  };

  std::string format(const std::vector<luciole::TextPlaceEntry>& entries) {
    toml::array files;
    for (const auto& [uri, place] : entries) {
      files.push_back(
          toml::table{{"uri", uri}, {"line", std::int64_t{place.line} + 1}, {"column", std::int64_t{place.column} + 1}}
      );
    }
    const toml::table document{{"schema_version", luciole::kSchemaVersion}, {"files", std::move(files)}};
    std::ostringstream output;
    output << toml::toml_formatter{
        document, toml::toml_formatter::default_flags & ~toml::format_flags::allow_literal_strings
    };
    auto text = output.str();
    if (!text.ends_with('\n')) {
      text.push_back('\n');
    }
    return text;
  }
} // namespace

luciole::TextPlaceStore::TextPlaceStore(std::filesystem::path path) : m_path(std::move(path)) {}

std::filesystem::path luciole::TextPlaceStore::pathFromEnvironment() { return stateHome() / "luciole" / kFileName; }

void luciole::TextPlaceStore::load() {
  m_issues.clear();
  m_entries.clear();
  const auto text = readPrivateTextFile(m_path);
  if (!text) {
    m_issues.push_back({.file = m_path, .line = 0, .column = 0, .key = {}, .message = text.error()});
    return;
  }
  if (!*text) {
    return;
  }
  auto table = parseToml(**text, m_path);
  if (!table) {
    m_issues = std::move(table.error());
    return;
  }
  Decoder decoder(m_path);
  decoder.unknownKeys(*table, "", {"schema_version", "files"}, "unknown text place field");
  const auto* version = table->get("schema_version");
  if (version == nullptr || !isSchemaVersion(*version)) {
    decoder.issue(
        version != nullptr ? *version : *table, "schema_version",
        std::format("expected integer schema version {}", kSchemaVersion)
    );
    m_issues = std::move(decoder.issues);
    return;
  }
  if (const auto* files = decoder.array(*table, "files", "files", limit, false)) {
    for (std::size_t index = 0; index < files->size(); ++index) {
      if (auto entry = decoder.entry(*files->get(index), std::format("files[{}]", index))) {
        std::erase_if(m_entries, [&](const auto& previous) { return previous.uri == entry->uri; });
        m_entries.push_back(std::move(*entry));
      }
    }
  }
  m_issues = std::move(decoder.issues);
}

void luciole::TextPlaceStore::clear() {
  m_issues.clear();
  m_entries.clear();
  std::error_code error;
  std::filesystem::remove(m_path, error);
  if (error) {
    m_issues.push_back({.file = m_path, .line = 0, .column = 0, .key = {}, .message = error.message()});
  }
}

luciole::AtomicWriteState luciole::TextPlaceStore::save(std::vector<TextPlaceEntry> entries) {
  m_issues.clear();
  std::erase_if(entries, [](const auto& entry) { return storedUriProblem(entry.uri).has_value(); });
  if (entries.size() > limit) {
    entries.erase(entries.begin(), entries.end() - static_cast<std::ptrdiff_t>(limit));
  }
  auto text = format(entries);
  while (text.size() > maxBytes && !entries.empty()) {
    entries.erase(entries.begin()); // long paths outgrow the file before the count does
    text = format(entries);
  }
  const auto result = updateTextFileAtomic(
      m_path, [&](const std::optional<std::string>& current) -> std::expected<std::optional<std::string>, std::string> {
        if (current == text) {
          return std::nullopt;
        }
        return std::move(text);
      }
  );
  if (result.state != AtomicWriteState::NotCommitted) {
    m_entries = std::move(entries);
  }
  if (!result.error.empty()) {
    m_issues.push_back({.file = m_path, .line = 0, .column = 0, .key = {}, .message = result.error});
  }
  return result.state;
}
