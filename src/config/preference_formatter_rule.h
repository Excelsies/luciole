#pragma once

#include "config/text_formatters.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include <utility>
#include <vector>

// The browser.workbench_formatters list: tables with `files`, `command` and `on_save`. Reached through
// preference_rules.h.
namespace luciole::preference_schema {
  template <class T> struct Rule;
  template <> struct Rule<luciole::TextFormatters> {
    static constexpr std::size_t kMost = 100;
  };

  inline bool accepts(const Rule<luciole::TextFormatters>& rule, const luciole::TextFormatters& formatters) {
    return formatters.size() <= rule.kMost && std::ranges::all_of(formatters, luciole::validTextFormatter);
  }

  inline std::optional<std::vector<std::string>> decodeWords(const toml::node* node) {
    const auto* words = node != nullptr ? node->as_array() : nullptr;
    if (words == nullptr) {
      return std::nullopt;
    }
    std::vector<std::string> out;
    for (const auto& item : *words) {
      const auto* word = item.as_string();
      if (word == nullptr) {
        return std::nullopt;
      }
      out.push_back(word->get());
    }
    return out;
  }

  // Anything in a table that is not known is refused, as a misspelled `on_save` must not go unnoticed.
  inline std::optional<luciole::TextFormatters>
  decode(const Rule<luciole::TextFormatters>& rule, const toml::node& node) {
    const auto* list = node.as_array();
    if (list == nullptr) {
      return std::nullopt;
    }
    luciole::TextFormatters out;
    for (const auto& item : *list) {
      const auto* table = item.as_table();
      auto files = decodeWords(table != nullptr ? table->get("files") : nullptr);
      auto command = decodeWords(table != nullptr ? table->get("command") : nullptr);
      if (!files || !command) {
        return std::nullopt;
      }
      const auto* save = table->get("on_save");
      const auto onSave = save != nullptr ? save->value_exact<bool>() : std::optional(false);
      if (!onSave || table->size() != (save != nullptr ? 3U : 2U)) {
        return std::nullopt;
      }
      out.push_back({.files = std::move(*files), .command = std::move(*command), .onSave = *onSave});
    }
    return accepts(rule, out) ? std::optional(std::move(out)) : std::nullopt;
  }

  // What is taken and still may not be meant, for warnings.
  inline std::vector<std::string>
  doubts(const Rule<luciole::TextFormatters>& /*rule*/, const luciole::TextFormatters& formatters) {
    return luciole::doubtsAbout(formatters);
  }

  inline std::string expected(const Rule<luciole::TextFormatters>& /*rule*/) {
    return "expected an array of tables with 'files', 'command' and optionally 'on_save', such as "
           "{ files = [\"*.py\"], command = [\"black\", \"-q\", \"-\"], on_save = true }, the program by name or "
           "absolute path";
  }

  inline void encode(
      toml::table& table, std::string_view key, const Rule<luciole::TextFormatters>& /*rule*/,
      const luciole::TextFormatters& value
  ) {
    const auto words = [](const std::vector<std::string>& from) {
      toml::array out;
      for (const auto& word : from) {
        out.push_back(word);
      }
      return out;
    };
    toml::array list;
    for (const auto& formatter : value) {
      toml::table entry{{"files", words(formatter.files)}, {"command", words(formatter.command)}};
      entry.insert("on_save", formatter.onSave);
      entry.is_inline(true); // so that the settings after it stay in the table they are in
      list.push_back(std::move(entry));
    }
    table.insert(key, std::move(list));
  }
} // namespace luciole::preference_schema
