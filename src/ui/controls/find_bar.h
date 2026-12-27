#pragma once

#include "incant/protocol.h"
#include "render/scene/input_area.h"
#include "ui/controls/flex.h"

#include <functional>
#include <string>
#include <string_view>

class Button;
class Input;
class Label;

namespace luciole {
  // What to look for in a text, and what to put in its place: a field for each, how to match, and what came of it. It
  // knows nothing of the text. Its owner gives a field the keyboard when asked, and the bar the keys while a field has
  // it.
  class FindBar final : public Flex {
  public:
    FindBar();

    void setQuery(std::string_view text);
    const std::string& query() const;
    const std::string& replacement() const;
    const incant::FindOptions& options() const noexcept { return m_options; }
    void showReplacement();
    bool replaces() const;
    // The outcome, or why there is none.
    void say(const std::string& text, bool problem);
    const std::string& outcome() const;

    InputArea& queryArea() const;
    InputArea& replacementArea() const;
    // The field that has the keyboard, or null.
    InputArea* focused() const;
    // Every key is the bar's while a field has the keyboard.
    void key(const InputArea::KeyData& key);

    std::function<void()> onQuery; // the text or how to match it changed
    std::function<void(bool forward)> onStep;
    std::function<void(bool everywhere)> onReplace;
    std::function<void()> onClose;
    std::function<void(InputArea& field)> onFocus; // the field wants the keyboard

  private:
    std::unique_ptr<Button>
    button(std::string_view glyph, const std::string& tooltip, std::function<void()> run, Button** out = nullptr);
    std::unique_ptr<Button>
    toggle(std::string_view glyph, const std::string& tooltip, bool incant::FindOptions::* option);
    std::unique_ptr<Input> field(const std::string& placeholder, Input*& out);

    incant::FindOptions m_options;
    Input* m_query = nullptr;
    Input* m_replacement = nullptr;
    Flex* m_replacementRow = nullptr;
    Label* m_outcome = nullptr;
  };
} // namespace luciole
