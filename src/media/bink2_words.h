#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace luciole::media::bink2 {
  // A refusal of the decoder as it travels: the catalog key of its sentence and the named values that fill it, joined
  // by '|'. The helper processes that read Bink 2 files have no catalog, so the sentence is made where it is shown.
  std::string
  refusal(std::string_view key, std::initializer_list<std::pair<std::string_view, std::string>> values = {});

  // The sentence of a refusal in the language in use; any other text comes back as it is.
  std::string words(std::string_view refusal);
} // namespace luciole::media::bink2
