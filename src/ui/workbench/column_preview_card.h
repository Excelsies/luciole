#pragma once

#include "ui/controls/flex.h"
#include "ui/palette.h"

#include <functional>
#include <memory>
#include <optional>

namespace luciole {
  // The surface the Workbench preview sits on: its header, its page cards and the frames of its pictures round into
  // this role.
  inline constexpr ColorRole kColumnPreviewSurface = ColorRole::SurfaceContainerLow;

  // The side preview's text page: a card of Style::radiusXl corners and an OutlineVariant outline on
  // kColumnPreviewSurface, clipping what it holds. It is inset by Style::spaceSm above and below, and by `paddingH`
  // and the outline's width at the sides, so what it holds never covers the outline. Every card of the Workbench
  // preview is made here, so it follows the side preview's in one place. The card fills the room it is given until
  // setContentHeight() makes it hug its content.
  class PageCard final : public Flex {
  public:
    explicit PageCard(float paddingH);

    // `height(renderer, width)` is the height of the content at `width`, in logical pixels, or none for content that
    // takes all the room. The card is as tall as that and its insets, and no taller than the room it is given; the
    // content scrolls in it when it is longer.
    void setContentHeight(std::function<std::optional<float>(Renderer&, float)> height);

  protected:
    LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override;

  private:
    float m_paddingH;
    std::function<std::optional<float>(Renderer&, float)> m_contentHeight;
  };

  std::unique_ptr<PageCard> makePageCard(float paddingH);

  // Whether a Details row of text `textSize` in a card `width` wide stacks its value under its name: a name and a
  // value do not fit one row once the text is larger than about a fourteenth of the card.
  inline bool detailsRowStacks(float width, float textSize) { return width < 14.0F * textSize; }
} // namespace luciole
