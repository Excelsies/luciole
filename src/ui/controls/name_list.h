#pragma once

#include "render/core/color.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class Box;
class Label;

namespace luciole {
  // The names a part of one may become, for an editor to show at its caret. It never has the keyboard: the editor
  // hands it the keys first, and those it does not take go on into the text. None may be marked, and then Enter and Tab
  // are not its keys. However many names there are, only the rows in view are nodes.
  class NameList final : public Node {
  public:
    struct Item {
      std::string text;
      Color color; // to be read on SurfaceContainer
    };
    static constexpr std::size_t kMostRows = 8;
    static constexpr float kLeastWidth = 140;
    static constexpr float kMostWidth = 420;

    NameList();

    // Puts these in the place of those there, which are at least one.
    void show(std::vector<Item> items, std::optional<std::size_t> marked);
    // Whether the key was one for the list: an arrow or a page key marks, Enter and Tab take what is marked, and Escape
    // closes.
    bool key(const InputArea::KeyData& key);

    std::size_t count() const noexcept { return m_items.size(); }
    const Item& item(std::size_t index) const { return m_items.at(index); }
    std::optional<std::size_t> marked() const noexcept { return m_marked; }
    // The first one in view.
    std::size_t first() const noexcept { return m_first; }

    // The size it wants, within the room there is.
    LayoutSize sizeWithin(Renderer& renderer, float width, float height);

    // Each is the last thing the list does in a call, so the owner may drop it from inside it.
    std::function<void(std::size_t index)> onChosen;
    std::function<void()> onDismissed;

  protected:
    void doLayout(Renderer& renderer) override;

  private:
    struct Row {
      Box* back = nullptr;
      Label* text = nullptr;
    };

    std::size_t rowsShown() const noexcept;
    // By so many rows, where the first step marks the first name, or the last one upward.
    void step(bool down, std::size_t rows);
    void showMarked();
    void fill();

    std::vector<Item> m_items;
    std::optional<std::size_t> m_marked;
    std::size_t m_first = 0;
    std::size_t m_fits = kMostRows;
    Box* m_background = nullptr;
    std::vector<Row> m_rows;
    InputArea* m_area = nullptr;
  };
} // namespace luciole
