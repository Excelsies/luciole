#pragma once

#include "core/timer_manager.h"
#include "fs/cancel_token.h"
#include "incant/edited_text.h"
#include "incant/protocol.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// What the .editorconfig files of a project say of the file being edited.
namespace luciole {
  inline constexpr std::size_t kMostEditorConfigs = 1000;
  inline constexpr std::size_t kEditorConfigBytes = std::size_t{256} * 1024; // of all of them together

  // Blocking; run on a worker. The .editorconfig in the file's folder and in each one above it up to the root of its
  // repository, the nearest first; without a repository only the one in its own folder. When one of them cannot be
  // read, or they are too many or too large, that is the error, as a part of them may say the opposite of all.
  std::expected<std::vector<incant::ConfigFile>, std::string>
  readEditorConfigs(const std::filesystem::path& file, const CancelToken& token);

  // Gives them to the engine, which then indents and breaks lines by them, and keeps what is to be done before a save.
  // The text is the engine's and outlives this. Main thread only.
  class EditorStyle {
  public:
    static constexpr std::chrono::milliseconds kPatience{1000};

    EditorStyle(incant::EditedText& text, std::filesystem::path file);
    ~EditorStyle();
    EditorStyle(const EditorStyle&) = delete;
    EditorStyle& operator=(const EditorStyle&) = delete;
    EditorStyle(EditorStyle&&) = delete;
    EditorStyle& operator=(EditorStyle&&) = delete;

    // Reads the files again. What they said before holds until it is known what they say now.
    void read();
    // Calls back once it is first known what they say, at once when that was before, and after kPatience at the latest;
    // not at all once this is gone.
    void whenKnown(std::move_only_function<void()> then);
    // They are being read, or the engine has not said yet what they mean.
    bool reading() const noexcept { return m_reading; }
    // Cells from one tab stop to the next, 0 when they do not say.
    std::uint32_t tabWidth() const noexcept { return m_tabWidth; }
    // Cleans the text as far as they say so, as one undo step, when it has changes and the engine can.
    void tidy();

    std::function<void()> onTabWidth; // tabWidth() is another one

  private:
    void take(const std::vector<incant::ConfigFile>& files);
    void known();
    void follow(const incant::Style& style);

    incant::EditedText& m_text;
    std::filesystem::path m_file;
    CancelToken m_token;
    incant::TidyOptions m_tidies;
    std::uint32_t m_tabWidth = 0;
    bool m_reading = false;
    bool m_known = false; // or waited for long enough
    std::vector<std::move_only_function<void()>> m_waiting;
    Timer m_patience;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0); // callbacks check it is still there
  };
} // namespace luciole
