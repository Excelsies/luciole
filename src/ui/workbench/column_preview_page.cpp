#include "ui/workbench/column_preview_page.h"

#include "browser/location_presentation.h"
#include "fs/file_icon_source.h"
#include "i18n/i18n.h"
#include "ui/browser/file_icon.h"
#include "ui/builders.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/card_style.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_card.h"
#include "ui/workbench/column_preview_layout.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kFallbackIconSize = 96; // the type icon in place of a picture that is loading or cannot render
    constexpr float kKeyShare = 0.36F;      // of the width, for a fact's name
    constexpr float kLongestKey = 88;
    constexpr int kTextLines = 400;
    constexpr int kKeyLines = 2;
    constexpr int kValueLines = 3;

    void show(Node& node, bool shown) {
      node.setVisible(shown);
      node.setParticipatesInLayout(shown);
    }
  } // namespace

  ColumnPreviewPage::ColumnPreviewPage(FileIconCache& icons) : m_textSize(Style::fontSizeCaption) {
    setDirection(FlexDirection::Vertical);
    setAlign(FlexAlign::Stretch);
    setFill(colorSpecFromRole(kColumnPreviewSurface));
    setClipChildren(true);
    const auto literal = [](Label& label) { label.setUseMarkup(false); };
    const auto quiet = colorSpecFromRole(ColorRole::OnSurfaceVariant);
    auto body = ui::scrollView(
        {.viewportPaddingH = Style::spaceSm, .viewportPaddingV = Style::spaceSm, .fillWidth = true, .flexGrow = 1}
    );
    m_scroll = body.get();
    auto* content = body->content();
    content->setAlign(FlexAlign::Stretch);
    content->setGap(Style::spaceSm);
    auto image = std::make_unique<FileIcon>(icons, kFallbackIconSize);
    m_image = image.get();
    auto picture = std::make_unique<AnimatedImageView>(kColumnPreviewSurface);
    m_picture = picture.get();
    content->addChild(
        ui::row({.justify = FlexJustify::Center, .paddingV = kColumnImageInset}, std::move(image), std::move(picture))
    );
    // The text reads as a page, styled like the side preview's text page and Details card.
    auto pageCard = makePageCard(Style::spaceSm);
    m_pageCard = pageCard.get();
    pageCard->addChild(ui::label({.out = &m_text, .maxLines = kTextLines, .configure = [](Label& label) {
                                    label.setUseMarkup(false);
                                    label.setFontFamily("monospace");
                                  }}));
    content->addChild(std::move(pageCard));
    Flex* facts = nullptr;
    auto detailsCard = luciole::card({}, &facts);
    m_detailsCard = detailsCard.get();
    // The heading keeps the page's one text size, so the side preview's larger title is not used; its badge is the
    // side preview's own.
    detailsCard->insertChildAt(
        0,
        ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceSm},
            ui::label(
                {.out = &m_details,
                 .text = i18n::tr("common.details"),
                 .fontWeight = FontWeight::SemiBold,
                 .color = colorSpecFromRole(ColorRole::OnSurface),
                 .maxLines = 1,
                 .flexGrow = 1}
            ),
            makeStatusBadge(m_badge)
        )
    );
    facts->setGap(Style::spaceXs);
    content->addChild(std::move(detailsCard));
    m_facts.resize(kMaxFacts + 1);
    // Bounded by kMaxFacts.
    for (auto& fact : m_facts) {
      facts->addChild(
          ui::row(
              {.out = &fact.row, .align = FlexAlign::Start, .gap = Style::spaceSm},
              ui::label({.out = &fact.key, .color = quiet, .maxLines = kKeyLines, .configure = literal}),
              ui::label({.out = &fact.value, .maxLines = kValueLines, .flexGrow = 1, .configure = literal})
          )
      );
      show(*fact.row, false);
    }
    show(*m_pageCard, false);
    show(*m_detailsCard, false);
    addChild(std::move(body));
    applyTextSize();
  }

  ColumnPreviewPage::~ColumnPreviewPage() = default;

  void ColumnPreviewPage::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0 || size == m_textSize) {
      return;
    }
    m_textSize = size;
    applyTextSize();
  }

  void ColumnPreviewPage::setScale(float scale) {
    if (!std::isfinite(scale) || scale <= 0 || scale == m_scale) {
      return;
    }
    m_scale = scale;
    applyTextSize();
  }

  void ColumnPreviewPage::applyTextSize() {
    const float size = m_textSize * m_scale;
    for (auto* label : {m_text, m_details}) {
      label->setFontSize(size);
    }
    showStatusBadge(m_badge, m_badgeText, m_badgeProblem, size);
    for (const auto& fact : m_facts) {
      fact.key->setFontSize(size);
      fact.value->setFontSize(size);
    }
  }

  void ColumnPreviewPage::sync(const PreviewSnapshot& snapshot, float width) {
    const auto& entry = snapshot.entry;
    const std::string location = entry ? entry->location().uri() : std::string{};
    if (location != m_location) {
      m_location = location;
      m_scroll->requestScrollToOffset(0);
    }
    const float budget = std::max(1.0F, width - (Style::spaceSm * 2) - Style::scrollbarWidth - Style::scrollbarGap);
    // The cards' own padding and outline come off the width of what they hold.
    const float pageWidth = std::max(1.0F, budget - (2 * Style::spaceSm) - (2 * Style::borderWidth));
    const float cardWidth = std::max(1.0F, budget - (2 * Style::spaceMd) - (2 * Style::borderWidth));
    m_text->setMaxWidth(pageWidth);
    const auto* pixels = snapshot.image && snapshot.image->pixels ? &*snapshot.image->pixels : nullptr;
    if (pixels != nullptr) {
      // The box is the picture's at 100%, as wide as the slot allows and as tall as its shape; a smaller size shrinks
      // it, a larger one zooms the picture inside it.
      const auto image = columnImageLayout(pixels->width, pixels->height, width, 1);
      m_picture->setFrameSize(
          image.width + (2 * kColumnImageInset), (image.height * std::min(1.0F, m_scale)) + (2 * kColumnImageInset)
      );
      m_picture->setPreviewScale(m_scale);
      if (snapshot.image->pixels != m_shownPixels) {
        m_shownPixels = snapshot.image->pixels;
        m_picture->setStill(m_shownPixels);
      }
    } else if (m_shownPixels != nullptr) {
      m_shownPixels.reset();
      m_picture->setStill(nullptr);
    }
    m_picture->setVisible(pixels != nullptr);
    m_picture->setParticipatesInLayout(pixels != nullptr);
    show(*m_image, pixels == nullptr);
    m_image->setIconSize(kFallbackIconSize * m_scale);
    if (entry) {
      m_image->bind(iconSource(entry->icon), colorSpecFromRole(ColorRole::OnSurface));
    }
    // A text speaks for itself; the icon would only push it down.
    show(*m_image->parent(), entry && (pixels != nullptr || snapshot.text.empty()));
    m_text->setText(snapshot.text);
    show(*m_pageCard, !snapshot.text.empty());
    m_badgeText = snapshot.message;
    m_badgeProblem = snapshot.status == PreviewStatus::Error;
    showStatusBadge(m_badge, m_badgeText, m_badgeProblem, m_textSize);
    const float size = m_textSize * m_scale;
    const bool stacked = detailsRowStacks(cardWidth, size);
    const float keyWidth = stacked ? cardWidth : std::min(kLongestKey, cardWidth * kKeyShare);
    std::size_t count = 0;
    // Bounded by the snapshot's facts and kMaxFacts.
    const auto put = [&](const MetadataField& field) {
      const auto& fact = m_facts[count++];
      fact.key->setText(field.label);
      // A row too narrow for a name and a value side by side puts the value under the name, wrapping as it must.
      fact.row->setDirection(stacked ? FlexDirection::Vertical : FlexDirection::Horizontal);
      fact.key->setMinWidth(stacked ? 0.0F : keyWidth);
      fact.key->setMaxWidth(keyWidth);
      fact.value->setText(field.value);
      const bool oneLine = field.singleLine && !stacked;
      fact.value->setMaxLines(oneLine ? 1 : kValueLines);
      fact.value->setEllipsize(oneLine ? TextEllipsize::Middle : TextEllipsize::End);
      fact.value->setMaxWidth(std::max(1.0F, stacked ? cardWidth : cardWidth - keyWidth - Style::spaceSm));
      show(*fact.row, true);
    };
    for (const auto& field : snapshot.metadata) {
      if (count == kMaxFacts) {
        break;
      }
      if (field.preview) {
        put(field);
      }
    }
    if (entry) {
      put({.label = i18n::tr("common.location"), .value = locationEditText(entry->location()), .singleLine = true});
    }
    for (std::size_t i = count; i < m_facts.size(); ++i) {
      show(*m_facts[i].row, false);
    }
    show(*m_detailsCard, count > 0 || !snapshot.message.empty());
  }

  void ColumnPreviewPage::clear(Renderer& renderer) {
    m_image->releaseFile(renderer);
    if (m_shownPixels != nullptr) {
      m_shownPixels.reset();
      m_picture->setStill(nullptr);
    }
  }
} // namespace luciole
