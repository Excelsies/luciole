#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  // A program of the user's that lays out the text of some files: it reads the text on its standard input and writes
  // it to its standard output.
  struct TextFormatter {
    std::vector<std::string> files; // names of files, in which * stands for any text and ? for one character
    // The program and its arguments, in which {file} stands for the path of the file. The program is a name to look for
    // in PATH, or an absolute path: no relative one, which could lead into the project of a file.
    std::vector<std::string> command;
    bool onSave = false;
    bool operator==(const TextFormatter&) const = default;
  };
  using TextFormatters = std::vector<TextFormatter>;

  // Whether it can be used at all.
  bool validTextFormatter(const TextFormatter& formatter);
  // What in the names of files may mean something else than it does here, a sentence for each. A / fits nothing, and
  // braces and brackets only themselves.
  std::vector<std::string> doubtsAbout(const TextFormatters& formatters);
  // The first one for a file of this name, which can be any bytes; null when there is none.
  const TextFormatter* textFormatterFor(const TextFormatters& formatters, std::string_view fileName);
} // namespace luciole
