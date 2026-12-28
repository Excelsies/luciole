#include "ui/workbench/column_preview_view.h"

#include "i18n/i18n.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/code_editor_view.h"
#include "ui/controls/diff_view.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/label.h"
#include "ui/controls/markdown_view.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_card.h"
#include "ui/workbench/column_preview_header.h"
#include "ui/workbench/column_preview_keeper.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/workbench_preferences.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <tuple>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kButtonHeightPerText = 2; // the Open button's height in text sizes
    constexpr float kSizeWidthPerText = 3.2F; // the step's width in text sizes: "300%" fits
    constexpr int kNoticeLines = 3;
    constexpr int kLinkLines = 3; // of a link's path or sentence
    constexpr auto kLinkBadgeKey = "properties.kind.link";
    constexpr auto kEnableTooltipKey = "editing.bar.enable-tooltip";
    constexpr auto kShowChangesTooltipKey = "diff-view.bar.show-tooltip";
    constexpr auto kSmallerKey = "preview.zoom.smaller";
    constexpr auto kLargerKey = "preview.zoom.larger";
    constexpr auto kResetKey = "preview.zoom.reset";

    void show(Node& node, bool shown) {
      node.setVisible(shown);
      node.setParticipatesInLayout(shown);
    }

    bool readsAsPage(const Node& content) {
      if (dynamic_cast<const TextTileView*>(&content) != nullptr
          || dynamic_cast<const CodeEditorView*>(&content) != nullptr
          || dynamic_cast<const TableView*>(&content) != nullptr
          || dynamic_cast<const EngineEditorView*>(&content) != nullptr
          || dynamic_cast<const DiffView*>(&content) != nullptr
          || dynamic_cast<const MarkdownView*>(&content) != nullptr) {
        return true;
      }
      // Views of one text that take turns, the first of which is there from the start.
      return dynamic_cast<const Flex*>(&content) != nullptr
          && !content.children().empty()
          && readsAsPage(*content.children().front());
    }

    // The side preview's text page: its card, inset from the pane. The card holds the vertical inset; the content
    // draws its own margin at the sides.
    std::unique_ptr<Flex> pageAround(std::unique_ptr<Node> content) {
      content->setFlexGrow(1);
      auto card = makePageCard(0.0F);
      card->setFlexGrow(1);
      // Read text, tables and listings hug their content; an editor takes the whole pane.
      if (auto* tiles = dynamic_cast<TextTileView*>(content.get())) {
        card->setContentHeight([tiles](Renderer& renderer, float width) -> std::optional<float> {
          return tiles->naturalHeight(renderer, width);
        });
      } else if (auto* table = dynamic_cast<TableView*>(content.get())) {
        card->setContentHeight([table](Renderer& renderer, float width) {
          return table->naturalHeight(renderer, width);
        });
      }
      card->addChild(std::move(content));
      return ui::column({.align = FlexAlign::Stretch, .padding = Style::spaceSm, .flexGrow = 1}, std::move(card));
    }
  } // namespace

  ColumnPreviewView::ColumnPreviewView()
      : m_textSize(quietTextSize(Style::fontSizeBody, 0)), m_previewSize(kDefaultPreviewSize) {
    setDirection(FlexDirection::Vertical);
    setAlign(FlexAlign::Stretch);
    setFill(colorSpecFromRole(kColumnPreviewSurface));
    setClipChildren(true);
    const auto literal = [](Label& label) { label.setUseMarkup(false); };
    const auto quiet = colorSpecFromRole(ColorRole::OnSurfaceVariant);
    auto encoding = std::make_unique<ColumnPreviewEncodingRow>();
    m_encodingRow = encoding.get();
    auto changesRow = std::make_unique<ColumnPreviewChangesRow>();
    m_changesRow = changesRow.get();
    auto keeper = std::make_unique<ColumnPreviewKeeper>();
    keeper->setEnabled(false);
    keeper->setFlexGrow(1);
    auto frame = std::make_unique<Flex>();
    frame->setDirection(FlexDirection::Vertical);
    frame->setAlign(FlexAlign::Stretch);
    auto& parts = *frame;
    keeper->addChild(std::move(frame));
    m_keeper = static_cast<InputArea*>(addChild(std::move(keeper)));
    parts.addChild(
        ui::column(
            {.align = FlexAlign::Stretch,
             .gap = ColumnPreviewHeaderRow::kLineGap,
             .paddingV = Style::spaceXs,
             .paddingH = Style::spaceSm},
            makeNameRow(),
            ui::row(
                {.align = FlexAlign::Center, .gap = Style::spaceSm},
                ui::label(
                    {.out = &m_kind,
                     .color = quiet,
                     .maxLines = 1,
                     .ellipsize = TextEllipsize::End,
                     .flexGrow = 1,
                     .configure = literal}
                ),
                makeStatusBadge(m_badge)
            ),
            ui::label(
                {.out = &m_facts, .color = quiet, .maxLines = 1, .ellipsize = TextEllipsize::End, .configure = literal}
            ),
            ui::label({.out = &m_link, .color = quiet, .maxLines = kLinkLines, .configure = literal}),
            ui::label({.out = &m_note, .color = quiet, .maxLines = kLinkLines, .configure = literal}),
            std::move(encoding),
            ui::row(
                {.out = &m_editRow, .align = FlexAlign::Center, .gap = Style::spaceSm},
                ui::button(
                    {.out = &m_enable,
                     .text = i18n::tr("editing.bar.enable"),
                     .variant = ButtonVariant::Default,
                     .paddingH = Style::spaceSm,
                     .onClick =
                         [this] {
                           if (m_bar.enableAvailable && onEnableEditing) {
                             onEnableEditing();
                           }
                         }}
                ),
                ui::button(
                    {.out = &m_showChanges,
                     .text = i18n::tr("diff-view.bar.show"),
                     .variant = ButtonVariant::Default,
                     .paddingH = Style::spaceSm,
                     .onClick =
                         [this] {
                           if (m_changes.available && onShowChanges) {
                             onShowChanges();
                           }
                         }}
                ),
                ui::button(
                    {.out = &m_save,
                     .text = i18n::tr("create.dialog.save"),
                     .variant = ButtonVariant::Primary,
                     .paddingH = Style::spaceSm,
                     .onClick =
                         [this] {
                           if (m_bar.saveAvailable && onSave) {
                             onSave();
                           }
                         }}
                ),
                ui::button(
                    {.out = &m_stop,
                     .text = i18n::tr("editing.bar.stop"),
                     .variant = ButtonVariant::Default,
                     .paddingH = Style::spaceSm,
                     .onClick =
                         [this] {
                           if (m_bar.editing && onStopEditing) {
                             onStopEditing();
                           }
                         }}
                ),
                ui::button(
                    {.out = &m_formatted,
                     .variant = ButtonVariant::Default,
                     .paddingH = Style::spaceSm,
                     .onClick =
                         [this] {
                           if (m_bar.formatted && onShowFormatted) {
                             onShowFormatted(!*m_bar.formatted);
                           }
                         }}
                ),
                ui::label(
                    {.out = &m_unsaved,
                     .text = i18n::tr("editing.bar.unsaved"),
                     .color = quiet,
                     .maxLines = 1,
                     .ellipsize = TextEllipsize::End,
                     .flexGrow = 1,
                     .configure = literal}
                )
            ),
            // All of it: it may name a file and say what was lost.
            ui::label({.out = &m_notice, .color = quiet, .maxLines = 0, .configure = literal}),
            std::move(changesRow),
            ui::label({.out = &m_changesNote, .color = quiet, .maxLines = kNoticeLines, .configure = literal})
        )
    );
    parts.addChild(ui::box({.fill = colorSpecFromRole(ColorRole::OutlineVariant), .height = Style::borderWidth}));
    // A sentence wraps onto as many lines as it needs, and the box scrolls when the pane is too short for them.
    auto messages = ui::scrollView(
        {.out = &m_messageBox,
         .viewportPaddingH = Style::spaceMd,
         .viewportPaddingV = Style::spaceMd,
         .fillWidth = true,
         .flexGrow = 1}
    );
    messages->content()->setAlign(FlexAlign::Center);
    messages->content()->addChild(
        ui::label(
            {.out = &m_messageLabel,
             .color = quiet,
             .maxLines = 0,
             .textAlign = TextAlign::Center,
             .configure = literal}
        )
    );
    parts.addChild(
        ui::column(
            {.out = &m_body, .align = FlexAlign::Stretch, .clipChildren = true, .flexGrow = 1}, std::move(messages)
        )
    );
    m_editRow->setWrap(true); // the unsaved mark goes under the buttons rather than being cut
    show(*m_facts, false);
    show(*m_link, false);
    show(*m_note, false);
    show(*m_messageBox, false);
    applyTextSize();
    applySizeControls();
    applyEditBar();
    applyChanges();
  }

  ColumnPreviewView::~ColumnPreviewView() = default;

  std::unique_ptr<Node> ColumnPreviewView::makeNameRow() {
    const auto literal = [](Label& label) { label.setUseMarkup(false); };
    auto name = ui::label(
        {.out = &m_name,
         .fontWeight = FontWeight::SemiBold,
         .maxLines = 1,
         .ellipsize = TextEllipsize::Middle,
         .configure = literal}
    );
    auto controls = ui::row(
        {.align = FlexAlign::Center},
        ui::button(
            {.out = &m_smaller,
             .glyph = "minus",
             .variant = ButtonVariant::Ghost,
             .padding = 0,
             .onClick = [this] { choose(steppedPreviewSize(m_previewSize, -1)); }}
        ),
        ui::button(
            {.out = &m_size,
             .variant = ButtonVariant::Ghost,
             .paddingH = 0,
             .onClick = [this] { choose(kDefaultPreviewSize); }}
        ),
        ui::button(
            {.out = &m_larger, .glyph = "plus", .variant = ButtonVariant::Ghost, .padding = 0, .onClick = [this] {
               choose(steppedPreviewSize(m_previewSize, 1));
             }}
        )
    );
    auto open = ui::button(
        {.out = &m_open,
         .text = i18n::tr("common.open"),
         .variant = ButtonVariant::Default,
         .paddingH = Style::spaceSm,
         .onClick = [this] {
           if (onOpen && !m_name->text().empty()) {
             onOpen();
           }
         }}
    );
    return std::make_unique<ColumnPreviewHeaderRow>(std::move(name), std::move(controls), *m_size, std::move(open));
  }

  void ColumnPreviewView::setFile(std::string_view name, std::string_view kind) {
    m_open->setEnabled(!name.empty());
    if (name.empty()) {
      setSizeAvailable(false);
    }
    m_name->setText(name);
    m_kind->setText(kind);
    m_encodingRow->setEncoding({}); // the next file's text brings its own
    setLink({});
    setNote({});
    setStatus({}, false);
  }

  void ColumnPreviewView::setNote(std::string_view sentence) {
    show(*m_note, !sentence.empty());
    m_note->setText(sentence);
  }

  void ColumnPreviewView::setLink(std::string_view line) {
    m_linked = !line.empty();
    show(*m_link, m_linked);
    m_link->setText(line);
    showBadge();
  }

  void ColumnPreviewView::setKind(std::string_view kind) { m_kind->setText(kind); }

  void ColumnPreviewView::setStatus(std::string_view label, bool problem) {
    m_badgeText = label;
    m_badgeProblem = problem;
    showBadge();
  }

  void ColumnPreviewView::showBadge() {
    const auto shown = !m_linked ? m_badgeText
        : m_badgeText.empty()    ? i18n::tr(kLinkBadgeKey)
                                 : std::format("{} · {}", i18n::tr(kLinkBadgeKey), m_badgeText);
    showStatusBadge(m_badge, shown, m_badgeProblem, m_textSize);
  }

  void ColumnPreviewView::setFacts(std::string_view facts) {
    m_facts->setText(facts);
    show(*m_facts, !facts.empty() && !m_changes.open);
  }

  void ColumnPreviewView::setTextSize(float size) {
    if (!std::isfinite(size) || size <= 0 || size == m_textSize) {
      return;
    }
    m_textSize = size;
    applyTextSize();
  }

  void ColumnPreviewView::applyTextSize() {
    for (auto* label : {m_name, m_kind, m_facts, m_link, m_note, m_unsaved, m_notice, m_changesNote}) {
      label->setFontSize(m_textSize);
    }
    m_messageLabel->setFontSize(messageSize());
    m_encodingRow->setTextSize(m_textSize);
    m_changesRow->setTextSize(m_textSize);
    showBadge();
    const float height = std::round(m_textSize * kButtonHeightPerText);
    for (auto* button : {m_open, m_smaller, m_size, m_larger, m_enable, m_showChanges, m_save, m_stop, m_formatted}) {
      button->setFontSize(m_textSize);
      button->setControlHeight(height);
    }
    // The step buttons are square and the step keeps one width, so the name keeps the most room and nothing shifts.
    for (auto* button : {m_smaller, m_larger}) {
      button->setGlyphSize(m_textSize);
      button->setMinWidth(height);
      button->setMaxWidth(height);
    }
    m_size->setMinWidth(std::round(m_textSize * kSizeWidthPerText));
  }

  void ColumnPreviewView::setPreviewSize(int percent) {
    m_previewSize = steppedPreviewSize(percent, 0);
    applySizeControls();
  }

  void ColumnPreviewView::setSizeAvailable(bool available, std::string_view reason) {
    if (available == m_sizeAvailable && reason == m_sizeReason) {
      return;
    }
    m_sizeAvailable = available;
    m_sizeReason = available ? std::string() : std::string(reason);
    m_wheelRest = 0;
    applySizeControls();
  }

  bool ColumnPreviewView::wheelSize(float x, float y, double notches) {
    float localX = 0;
    float localY = 0;
    if (!m_sizeAvailable
        || m_content == nullptr
        || !Node::mapFromScene(m_body, x, y, localX, localY)
        || localX < 0
        || localY < 0
        || localX >= m_body->width()
        || localY >= m_body->height()) {
      m_wheelRest = 0;
      return false;
    }
    if (!std::isfinite(notches)) {
      return true;
    }
    const auto limit = static_cast<double>(kPreviewSizes.size());
    m_wheelRest = std::clamp(m_wheelRest - notches, -limit, limit);
    const auto steps = static_cast<int>(m_wheelRest);
    m_wheelRest -= steps;
    if (steps != 0) {
      choose(steppedPreviewSize(m_previewSize, steps));
    }
    return true;
  }

  float ColumnPreviewView::headerHeight() const {
    float x = 0;
    float y = 0;
    Node::absolutePosition(m_body, x, y);
    float top = 0;
    Node::absolutePosition(this, x, top);
    return std::max(0.0F, y - top);
  }

  void ColumnPreviewView::choose(int percent) {
    if (percent == m_previewSize) {
      return;
    }
    setPreviewSize(percent);
    if (onPreviewSizeChosen) {
      onPreviewSizeChosen(m_previewSize);
    }
  }

  float ColumnPreviewView::messageSize() const {
    return m_textSize * static_cast<float>(m_previewSize) / static_cast<float>(kDefaultPreviewSize);
  }

  void ColumnPreviewView::applySizeControls() {
    m_messageLabel->setFontSize(messageSize()); // a sentence follows the size control as the content does
    m_size->setText(std::format("{}%", m_previewSize));
    const std::array controls{
        std::tuple(m_smaller, m_previewSize != kPreviewSizes.front(), i18n::tr(kSmallerKey)),
        std::tuple(m_size, true, i18n::tr(kResetKey)),
        std::tuple(m_larger, m_previewSize != kPreviewSizes.back(), i18n::tr(kLargerKey)),
    };
    for (const auto& [button, usable, tooltip] : controls) {
      button->setEnabled(m_sizeAvailable && usable);
      button->setTooltip(m_sizeAvailable ? std::string_view(tooltip) : std::string_view(m_sizeReason));
      // A control disabled for a reason keeps its pointer area, so its tooltip can say why; a click does nothing.
      button->inputArea()->setEnabled(button->enabled() || (!m_sizeAvailable && !m_sizeReason.empty()));
    }
  }

  void ColumnPreviewView::setContent(std::unique_ptr<Node> content) {
    dropContent();
    m_message.clear();
    m_messageLabel->setText("");
    show(*m_messageBox, false);
    if (content) {
      content->setFlexGrow(1);
      m_content = content.get();
      if (auto* tiles = dynamic_cast<TextTileView*>(m_content)) {
        tiles->onFocusChanged = [this](bool focused) {
          m_textFocused = focused;
          applyKeeping();
        };
        tiles->onInputKindChanged = [this] { applyKeeping(); };
      }
      m_held = m_body->addChild(
          readsAsPage(*content) ? std::unique_ptr<Node>(pageAround(std::move(content))) : std::move(content)
      );
    }
  }

  bool ColumnPreviewView::messageShown() const noexcept { return m_messageBox->visible(); }

  void ColumnPreviewView::showMessage(std::string message) {
    dropContent();
    m_message = std::move(message);
    m_messageLabel->setText(m_message);
    show(*m_messageBox, !m_message.empty());
  }

  void ColumnPreviewView::clear() {
    showMessage({});
    setFile({}, {});
    setFacts({});
  }

  void ColumnPreviewView::setEditBar(const ColumnPreviewEditBar& bar) {
    if (bar == m_bar) {
      return;
    }
    m_bar = bar;
    applyEditBar();
  }

  void ColumnPreviewView::applyEditBar() {
    m_encodingRow->setHidden(m_bar.editing);
    showEditRow();
    show(*m_enable, m_bar.shown && !m_bar.editing);
    show(*m_save, m_bar.shown && m_bar.editing);
    show(*m_stop, m_bar.shown && m_bar.editing);
    show(*m_formatted, m_bar.shown && m_bar.editing && m_bar.formatted);
    if (m_bar.formatted) {
      m_formatted->setText(i18n::tr(*m_bar.formatted ? "editing.formatted.show-text" : "editing.formatted.show"));
      m_formatted->setTooltip(
          i18n::tr(*m_bar.formatted ? "editing.formatted.show-text-tooltip" : "editing.formatted.show-tooltip")
      );
    }
    // The mark keeps its place for as long as a file is edited, so the content below does not move when it comes or
    // goes.
    show(*m_unsaved, m_bar.shown && m_bar.editing);
    m_unsaved->setOpacity(m_bar.unsaved ? 1.0F : 0.0F);
    show(*m_notice, m_bar.shown && !m_bar.notice.empty());
    m_notice->setText(m_bar.notice);
    m_enable->setEnabled(m_bar.enableAvailable);
    m_enable->setTooltip(m_bar.enableAvailable ? i18n::tr(kEnableTooltipKey) : std::string(m_bar.reason));
    // Disabled for a reason, the button keeps its pointer area so its tooltip can say why; a click does nothing.
    if (!m_bar.enableAvailable && !m_bar.reason.empty()) {
      m_enable->inputArea()->setEnabled(true);
    }
    m_save->setEnabled(m_bar.saveAvailable);
  }

  void ColumnPreviewView::showEditRow() {
    const bool offers = m_changes.offered && !m_changes.open;
    show(*m_showChanges, offers);
    show(*m_editRow, m_bar.shown || offers);
  }

  void ColumnPreviewView::setChanges(const ColumnPreviewChanges& changes) {
    if (changes != m_changes) {
      m_changes = changes;
      applyChanges();
    }
  }

  void ColumnPreviewView::applyChanges() {
    showEditRow();
    m_showChanges->setText(i18n::tr(m_changes.unchanged ? "diff-view.bar.none" : "diff-view.bar.show"));
    m_showChanges->setEnabled(m_changes.available);
    m_showChanges->setTooltip(m_changes.available ? i18n::tr(kShowChangesTooltipKey) : m_changes.reason);
    // As for editing: disabled for a reason, the button can still say why.
    if (!m_changes.available && !m_changes.reason.empty()) {
      m_showChanges->inputArea()->setEnabled(true);
    }
    // The room goes to the changes, whose bar has the counts that matter now.
    show(*m_kind, !m_changes.open);
    show(*m_facts, !m_facts->text().empty() && !m_changes.open);
    m_changesRow->setChanges(m_changes);
    show(*m_changesNote, !m_changes.note.empty());
    m_changesNote->setText(m_changes.note);
  }

  void ColumnPreviewView::setKeepsKeyboard(bool keeps) {
    m_keepsKeyboard = keeps;
    applyKeeping();
  }

  void ColumnPreviewView::applyKeeping() {
    // The text keeps the keyboard from a click; a key (Tab) reaches the controls from it.
    const bool keeps = m_keepsKeyboard || (m_textFocused && !InputDispatcher::keyboardModality());
    if (keeps == m_keeping) {
      return;
    }
    m_keeping = keeps;
    m_keeper->setEnabled(keeps);
    // A focusable control takes the focus on a press, and a press on nothing drops it.
    m_changesRow->setKeepsKeyboard(keeps);
    for (auto* button : {m_open, m_smaller, m_size, m_larger, m_enable, m_showChanges, m_save, m_stop, m_formatted}) {
      button->inputArea()->setFocusable(!keeps);
    }
    m_encodingRow->setFocusable(!keeps);
  }

  void ColumnPreviewView::dropContent() {
    m_textFocused = false;
    applyKeeping();
    if (m_held != nullptr) {
      if (onContentLeaves) {
        onContentLeaves();
      }
      m_content = nullptr;
      m_body->removeChild(std::exchange(m_held, nullptr)).reset();
    }
  }
} // namespace luciole
