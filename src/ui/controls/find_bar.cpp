#include "ui/controls/find_bar.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <memory>
#include <utility>

namespace luciole {
  namespace {
    constexpr float kControl = 24;
    constexpr float kFontSize = 12;
    constexpr float kFieldWidth = 60; // at least; the fields take the room there is
  } // namespace

  FindBar::FindBar() {
    setDirection(FlexDirection::Vertical);
    setAlign(FlexAlign::Stretch);
    setGap(Style::spaceXs);
    setPadding(Style::spaceXs, Style::spaceSm);
    setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh));
    const auto step = [this](bool forward) {
      return [this, forward] {
        onFocus(queryArea());
        onStep(forward);
      };
    };
    addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceXs}, field(i18n::tr("editing.find.query"), m_query),
            button("chevron-up", i18n::tr("editing.find.previous"), step(false)),
            button("chevron-down", i18n::tr("editing.find.next"), step(true)),
            button("x", i18n::tr("common.close"), [this] { onClose(); })
        )
    );
    addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceXs},
            toggle("letter-case", i18n::tr("editing.find.match-case"), &incant::FindOptions::matchCase),
            toggle("letter-w", i18n::tr("editing.find.whole-words"), &incant::FindOptions::wholeWords),
            toggle("regex", i18n::tr("editing.find.pattern"), &incant::FindOptions::pattern),
            ui::label(
                {.out = &m_outcome,
                 .fontSize = kFontSize,
                 .maxLines = 1,
                 .flexGrow = 1.0F,
                 .configure = [](Label& label) { label.setUseMarkup(false); }}
            ),
            button("replace", i18n::tr("editing.find.replace"), [this] {
              showReplacement();
              onFocus(replacementArea());
            })
        )
    );
    const auto textButton = [this](const char* key, bool everywhere) {
      return ui::button(
          {.text = i18n::tr(key),
           .fontSize = kFontSize,
           .controlHeight = kControl,
           .variant = ButtonVariant::Outline,
           .paddingH = Style::spaceSm,
           .onClick = [this, everywhere] {
             onFocus(replacementArea());
             onReplace(everywhere);
           }}
      );
    };
    addChild(
        ui::row(
            {.out = &m_replacementRow,
             .align = FlexAlign::Center,
             .gap = Style::spaceXs,
             .visible = false,
             .participatesInLayout = false},
            field(i18n::tr("editing.find.replacement"), m_replacement), textButton("editing.find.replace-one", false),
            textButton("editing.find.replace-all", true)
        )
    );
    m_query->setOnChange([this](const std::string&) { onQuery(); });
  }

  std::unique_ptr<Button>
  FindBar::button(std::string_view glyph, const std::string& tooltip, std::function<void()> run, Button** out) {
    return ui::button(
        {.out = out,
         .glyph = std::string(glyph),
         .glyphSize = kFontSize + 2,
         .controlHeight = kControl,
         .variant = ButtonVariant::Ghost,
         .tooltip = tooltip,
         .minWidth = kControl,
         .padding = (kControl - kFontSize - 2) / 2,
         .onClick = std::move(run)}
    );
  }

  std::unique_ptr<Button>
  FindBar::toggle(std::string_view glyph, const std::string& tooltip, bool incant::FindOptions::* option) {
    auto made = button(glyph, tooltip, {});
    auto* const shown = made.get();
    made->setOnClick([this, shown, option] {
      m_options.*option = !(m_options.*option);
      shown->setSelected(m_options.*option);
      onFocus(queryArea());
      onQuery();
    });
    return made;
  }

  std::unique_ptr<Input> FindBar::field(const std::string& placeholder, Input*& out) {
    return ui::input(
        {.out = &out,
         .placeholder = placeholder,
         .fontSize = kFontSize,
         .controlHeight = kControl,
         .minLayoutWidth = kFieldWidth,
         .flexGrow = 1.0F}
    );
  }

  void FindBar::setQuery(std::string_view text) {
    m_query->setValue(text);
    m_query->selectAll();
  }

  const std::string& FindBar::query() const { return m_query->value(); }
  const std::string& FindBar::replacement() const { return m_replacement->value(); }

  void FindBar::showReplacement() {
    m_replacementRow->setVisible(true);
    m_replacementRow->setParticipatesInLayout(true);
    markLayoutDirty();
  }

  bool FindBar::replaces() const { return m_replacementRow->visible(); }

  void FindBar::say(const std::string& text, bool problem) {
    m_outcome->setText(text);
    m_outcome->setColor(colorSpecFromRole(problem ? ColorRole::Error : ColorRole::OnSurfaceVariant));
    m_query->setInvalid(problem);
  }

  const std::string& FindBar::outcome() const { return m_outcome->text(); }

  InputArea& FindBar::queryArea() const { return *m_query->inputArea(); }
  InputArea& FindBar::replacementArea() const { return *m_replacement->inputArea(); }

  InputArea* FindBar::focused() const {
    for (auto* area : {&queryArea(), &replacementArea()}) {
      if (area->focused()) {
        return area;
      }
    }
    return nullptr;
  }

  void FindBar::key(const InputArea::KeyData& key) {
    auto* const area = focused();
    if (area == nullptr) {
      return;
    }
    const bool composing = key.preedit || m_query->composing() || m_replacement->composing();
    const bool shift = (key.modifiers & KeyMod::Shift) != 0;
    if (key.pressed && !composing && (key.modifiers & ~KeyMod::Shift) == 0) {
      if (KeySymbol::isEscape(key.sym)) {
        onClose();
        return;
      }
      if (KeySymbol::isEnter(key.sym)) {
        area == &queryArea() || shift ? onStep(!shift) : onReplace(false);
        return;
      }
      if (key.sym == XKB_KEY_Tab || key.sym == XKB_KEY_ISO_Left_Tab) {
        if (replaces()) {
          onFocus(area == &queryArea() ? replacementArea() : queryArea());
        }
        return;
      }
    }
    area->dispatchKey(key.sym, key.utf32, key.modifiers, key.pressed, key.preedit);
  }
} // namespace luciole
