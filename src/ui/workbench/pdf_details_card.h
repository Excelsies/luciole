#pragma once

#include "ui/controls/flex.h"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class Label;
class Renderer;

namespace luciole {
  // The "Details" card of a PDF preview, styled like the page's own preview's: a heading and up to kMostFacts rows of
  // a name and a value, all in one text size. It builds the card's node, which its owner places in a scene; the card
  // fits its rows to the width the owner gives.
  class PdfDetailsCard {
  public:
    static constexpr std::size_t kMostFacts = 8;

    PdfDetailsCard();
    PdfDetailsCard(const PdfDetailsCard&) = delete;
    PdfDetailsCard& operator=(const PdfDetailsCard&) = delete;
    PdfDetailsCard(PdfDetailsCard&&) = delete;
    PdfDetailsCard& operator=(PdfDetailsCard&&) = delete;

    // The card's node, handed over once; it stays valid as long as its new owner keeps it.
    std::unique_ptr<Flex> release() { return std::move(m_owned); }
    Flex& node() const noexcept { return *m_card; }

    // The rows, name and value; those past kMostFacts are left out. No rows hides the card.
    void setFacts(const std::vector<std::pair<std::string, std::string>>& facts);
    // Ignores sizes that are not positive and finite.
    void setTextSize(float size);
    // The card's height at `width`, in logical pixels, with its rows fitted to that width; 0 while it is hidden.
    float fit(Renderer& renderer, float width);

  private:
    struct Fact {
      Flex* row = nullptr;
      Label* key = nullptr;
      Label* value = nullptr;
    };

    std::unique_ptr<Flex> m_owned;
    Flex* m_card = nullptr;
    Label* m_heading = nullptr;
    std::vector<Fact> m_facts;
    float m_textSize = 12;
  };
} // namespace luciole
