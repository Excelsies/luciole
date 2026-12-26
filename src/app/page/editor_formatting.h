#pragma once

#include "config/text_formatters.h"
#include "fs/cancel_token.h"
#include "incant/edited_text.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace luciole {
  // Lays out the text being edited: with the program of the user's that is set for its file, and else by the engine's
  // own rules for the languages that has some for. A program's answer counts only while the text is still the one it
  // was given; then what differs is put in as one undo step. The text is the engine's and outlives this. Main thread
  // only.
  class EditorFormatting {
  public:
    static constexpr auto kPatience = std::chrono::seconds(10);

    EditorFormatting(incant::EditedText& text, std::filesystem::path file);
    // The program is killed, and nobody hears of it.
    ~EditorFormatting();
    EditorFormatting(const EditorFormatting&) = delete;
    EditorFormatting& operator=(const EditorFormatting&) = delete;
    EditorFormatting(EditorFormatting&&) = delete;
    EditorFormatting& operator=(EditorFormatting&&) = delete;

    void setFormatters(const TextFormatters& formatters);
    // Whether there is anything to format this text with.
    bool available() const;
    // A program works, or is about to.
    bool running() const noexcept { return m_running; }
    bool onSave() const noexcept { return m_formatter && m_formatter->onSave; }

    // Formats the text on the user's command, unless a program is at work. `failed` hears that, or why nothing came of
    // the program, in one sentence, but not when a save's took its place; what the engine refuses the text tells
    // itself.
    void format(std::function<void(const std::string& reason)> failed);
    struct Failure {
      std::string reason;     // one sentence
      bool overtaken = false; // as another run took the place of this one
    };
    using Done = std::move_only_function<void(std::optional<Failure> failure)>;
    // Formats these bytes, the text of `revision`, with the program, which goes before a command's. A text that has
    // next to nothing of these bytes counts as none. `done` always hears, unless this is gone: nothing once the text
    // is laid out, or else why it is as it was.
    void formatForSave(std::string bytes, std::uint64_t revision, Done done);

  private:
    void run(std::string bytes, std::uint64_t revision, bool saves, Done done);

    incant::EditedText& m_text;
    std::filesystem::path m_file;
    std::optional<TextFormatter> m_formatter;
    CancelToken m_token;
    bool m_running = false;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole
