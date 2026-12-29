#pragma once

#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "ui/signal.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class Box;
class Glyph;
class Input;
class Label;

namespace luciole {
  // A small list of places in texts to choose one from, for its owner to put over the content the question is about.
  // It knows nothing of where the places lead. Its owner hands it the keys while it is open and closes it when told.
  // However many places there are, only the rows in view are nodes.
  class PlaceList final : public Node {
  public:
    // Whether an item is wanted; Some is for a heading that has both kinds. An item with a check can be selected, a
    // heading as well, and Space or a click on it asks for the other one.
    enum class Check : std::uint8_t { None, Off, On, Some };
    struct Item {
      std::string where;    // such as a line number
      std::string text;     // what is there
      bool heading = false; // names the items after it and cannot be chosen itself; never the last one
      Check check = Check::None;
      bool informs = false; // only tells something: it can be selected, to be read, but not chosen
      bool path = false;    // a heading that is a file's path, shown with the file's name first
    };
    static constexpr std::size_t kMostRows = 10;
    static constexpr float kWidth = 420;

    PlaceList(const std::string& title, std::vector<Item> items);
    // A list of `rows` rows that append() fills.
    PlaceList(const std::string& title, std::size_t rows);

    // Puts a field over the items, which then shows only those with its text in theirs, however it is written. The
    // keyboard belongs to the field, and key() still wants the keys. A field that loses it dismisses the list.
    InputArea& filterBy(const std::string& placeholder);
    // The field, or null.
    InputArea* filterArea() const;

    // Shows that what is in the field leads nowhere, until it is changed.
    void refuse();

    void setTitle(const std::string& title);
    const std::string& title() const;
    void append(std::vector<Item> items);
    void rename(std::size_t index, std::string text);
    // Sets the check of `count` items from `index` on.
    void check(std::size_t index, std::size_t count, Check check);
    // Takes all items away.
    void clear();
    // Puts these in the place of all items. What the field has stays, and so does the selection on an item with the
    // same text, the nearest one to where it was.
    void replace(std::vector<Item> items);
    void select(std::size_t index);
    // What is selected when the field becomes empty; at once with `now`, if it is.
    void startAt(std::size_t index, bool now);

    // The size it wants, within the room there is.
    LayoutSize sizeWithin(float width, float height) const;
    // Shows the rows its height has room for, before the layout does: a key may come first.
    void fit();
    // Every key is the list's while it is open; those it does not know are the field's, or do nothing.
    void key(const InputArea::KeyData& key);
    // For an owner that gives the list the keyboard itself: the area takes the keys then.
    InputArea& takeKeys();

    // Counted among the items that are shown, as first() is.
    std::size_t selected() const noexcept { return m_selected; }
    std::size_t count() const noexcept { return m_items.size(); }
    std::size_t shownCount() const noexcept { return m_filter != nullptr ? m_shown.size() : m_items.size(); }
    const Item& item(std::size_t index) const { return m_items.at(index); }
    // The first one in view.
    std::size_t first() const noexcept { return m_first; }

    // Each is the last thing the list does in a call, so the owner may drop it from inside it.
    std::function<void(std::size_t index)> onChosen;
    std::function<void(const std::string& text)> onEntered; // Enter with nothing to choose, and what is in the field
    std::function<void()> onDismissed;
    std::function<void()> onAbove;                    // Up on the first item
    std::function<void(std::size_t index)> onToggled; // the check of an item is to change, which its owner does

  protected:
    void doLayout(Renderer& renderer) override;

  private:
    struct Row {
      Box* back = nullptr;
      Glyph* check = nullptr; // once an item has one
      Label* where = nullptr;
      Label* text = nullptr;
      Label* folder = nullptr; // of a heading's file, once an item is a path
    };

    std::size_t rowsShown() const noexcept;
    // Headings name what follows them, and the lines there are set in under them.
    bool headed() const noexcept { return !m_items.empty() && m_items.front().heading; }
    // Of the items shown: this one, or the next one in the direction when it is a heading.
    void selectShown(std::size_t shown, bool down = true);
    // The one at a height in the list, or shownCount().
    std::size_t shownAt(float y) const;
    bool selectable(std::size_t shown) const;
    bool choosable(std::size_t shown) const;
    // A click or a key on it; true when that was for its check.
    bool toggle(std::size_t shown);
    std::size_t itemOf(std::size_t shown) const { return m_filter != nullptr ? m_shown[shown] : shown; }
    void applyFilter();
    // The height of the rows' top.
    float rowsTop() const;
    void fill();

    std::vector<Item> m_items;
    std::vector<std::size_t> m_shown; // indexes of the items the field leaves, while there is one
    std::size_t m_selected = 0;
    std::size_t m_first = 0;
    std::size_t m_start = 0;
    std::size_t m_fits = kMostRows;
    Box* m_background = nullptr;
    Label* m_title = nullptr;
    Input* m_filter = nullptr;
    std::vector<Row> m_rows;
    InputArea* m_area = nullptr;
    Signal<>::ScopedConnection m_paletteConn;
  };
} // namespace luciole
