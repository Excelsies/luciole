#pragma once

#include "core/timer_manager.h"
#include "render/scene/input_area.h"
#include "ui/text_input_client.h"

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <variant>

namespace luciole {
  // The one line in which an editor's keys and commands stand. Each begins when the one before it is done, and one
  // that has to wait for an answer, a dialog or another file is done only when that has come: what is typed meanwhile
  // is kept, in its order, and then goes to what has the keyboard by then. Nothing leaves the line unheard: what waits
  // for too long is given up, and onGivenUp says so.
  //
  // Whatever moves a caret, edits or opens something that takes keys asks for a Turn, which only the line gives. While
  // nothing waits a key is done at once, and there is no timer. Main thread only.
  class EditorLine {
    struct Held;

  public:
    // How long keys wait for the one thing before them.
    static constexpr std::chrono::seconds kPatience{10};

    // What is being done. It lasts until the last copy is gone, wherever that was kept, so a question that is dropped
    // without an answer ends it as well.
    class Turn {
    public:
      // False once it was given up; then nothing is done in its name any more.
      bool valid() const noexcept;
      // For one whose outcome will not come: what waits for it is given up.
      void giveUp() const;

    private:
      friend class EditorLine;
      explicit Turn(std::shared_ptr<Held> held) : m_held(std::move(held)) {}
      std::shared_ptr<Held> m_held;
    };
    using Key = InputArea::KeyData;
    using Text = TextInputEdit; // what an input method made of keys
    using Step = std::move_only_function<void(Turn turn)>;

    explicit EditorLine(std::chrono::milliseconds patience = kPatience) : m_wait(patience) {}
    ~EditorLine();
    EditorLine(const EditorLine&) = delete;
    EditorLine& operator=(const EditorLine&) = delete;
    EditorLine(EditorLine&&) = delete;
    EditorLine& operator=(EditorLine&&) = delete;

    // Gives a key that waited to what has the keyboard now; false when nothing of the editor's has.
    std::function<bool(const Key& key)> onKey;
    std::function<bool(const Text& text)> onText;
    // So many keys and commands were not done.
    std::function<void(std::size_t count)> onGivenUp;
    // Nothing is owed any more: what waited has been done or given up.
    std::function<void()> onEmptied;

    // Nothing is being done and nothing waits.
    bool idle() const noexcept { return m_held == nullptr && m_waiting.empty(); }
    // Whether this call comes from onKey, for the key whose turn it is.
    bool gives() const noexcept { return m_gives; }
    // Keys or commands wait for what is being done.
    bool waits() const noexcept { return !m_waiting.empty(); }
    // Something that was typed is not done yet: keys wait, or a text is on its way, see waitsForText().
    bool owes() const noexcept { return !m_waiting.empty() || m_forText; }
    // Whether this call is made to do what stood in the line.
    bool delivers() const noexcept { return m_delivers || m_gives; }
    // The turn there is, or a new one before all that waits: for what goes on with, or is itself, the next thing done.
    Turn turn();
    // Does the step now when the line is idle or the key whose turn it is asks for it, as Enter in a menu does, and
    // else after all that is in it.
    void run(Step step);
    // Keeps a key when it has to wait. False when the line is idle or this is the key whose turn it is: then it is the
    // caller's to do at once.
    bool keeps(const Key& key);
    bool keeps(const Text& text);
    // Gives a key whose turn it is to onKey, and a text to onText.
    void give(const Key& key);
    void give(const Text& text);
    // The key or text whose turn it is waits for an answer itself: for as long as what is behind it would.
    void waitsItself();
    // The same for what brings a text, as a paste does: it is owed to the text that is edited until it is there.
    void waitsForText();
    // Drops all that waits, and what is being done counts no more.
    void giveUp();

  private:
    void ended(const Held* held);
    using Item = std::variant<Key, Text, Step>;
    void add(Item next);
    bool keepsItem(const auto& item);
    void giveItem(const auto& to, const auto& item);
    void goOn();
    void next();
    void wait();

    std::weak_ptr<Held> m_current;
    const Held* m_held = nullptr;
    std::deque<Item> m_waiting;
    bool m_itself = false; // the one whose turn it is waits as well, see waitsItself()
    bool m_forText = false;
    std::chrono::milliseconds m_wait;
    Timer m_patience; // runs while something waits
    bool m_gives = false;
    bool m_delivers = false;
    bool m_goesOn = false;
    std::shared_ptr<EditorLine*> m_self = std::make_shared<EditorLine*>(this); // for turns that end after the line
  };
} // namespace luciole
