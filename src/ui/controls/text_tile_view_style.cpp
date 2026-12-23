#include "ui/controls/text_tile_view_style.h"

#include "formats/hex_dump.h"
#include "fs/gio_ptr.h"
#include "i18n/i18n.h"
#include "ui/palette.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <glib.h>

namespace luciole::text_tile_view {
  namespace {
    using formats::StyleRole;

    std::string sizeText(std::uint64_t bytes) {
      const GString text(g_format_size_full(bytes, G_FORMAT_SIZE_IEC_UNITS));
      return text ? std::string(text.get()) : std::to_string(bytes);
    }

    std::string cutWords(const TextDocument& source) {
      if (source.document && source.document->linesCapped) {
        return i18n::tr("preview.text.first-lines", "count", formats::kStyledTextLines);
      }
      if (source.identity) {
        return i18n::tr(
            "preview.text.first-size-of-total", "size", sizeText(source.facts.bytes), "total",
            sizeText(source.identity->size)
        );
      }
      return i18n::tr("preview.text.first-size", "size", sizeText(source.facts.bytes));
    }
  } // namespace

  TextTileTheme paletteTheme() {
    TextTileTheme theme;
    theme.roles.fill(colorForRole(ColorRole::OnSurface));
    const auto set = [&](StyleRole role, ColorRole color) {
      theme.roles[static_cast<std::size_t>(role)] = colorForRole(color);
    };
    set(StyleRole::Keyword, ColorRole::Primary);
    set(StyleRole::String, ColorRole::Tertiary);
    set(StyleRole::Number, ColorRole::Secondary);
    set(StyleRole::Literal, ColorRole::Secondary);
    set(StyleRole::Comment, ColorRole::OnSurfaceVariant);
    set(StyleRole::Punctuation, ColorRole::OnSurfaceVariant);
    set(StyleRole::Key, ColorRole::Primary);
    set(StyleRole::Tag, ColorRole::Secondary);
    set(StyleRole::Attribute, ColorRole::Tertiary);
    set(StyleRole::Addition, ColorRole::Tertiary);
    set(StyleRole::Removal, ColorRole::Error);
    set(StyleRole::Hunk, ColorRole::Secondary);
    set(StyleRole::DiffHeader, ColorRole::Primary);
    set(StyleRole::Heading, ColorRole::Primary);
    set(StyleRole::Link, ColorRole::Secondary);
    set(StyleRole::Quote, ColorRole::OnSurfaceVariant);
    theme.background = colorForRole(ColorRole::SurfaceContainerLow);
    theme.background.a = 1.0F; // tiles are uploaded as opaque pixels
    theme.codeBackground = colorForRole(ColorRole::SurfaceContainerHigh);
    theme.outline = colorForRole(ColorRole::OutlineVariant);
    theme.checkerLight = colorForRole(ColorRole::SurfaceContainerHighest);
    theme.checkerDark = colorForRole(ColorRole::SurfaceContainer);
    theme.selection = colorForRole(ColorRole::PrimaryContainer);
    theme.selection.a = 1.0F;
    theme.selectedText = colorForRole(ColorRole::OnPrimaryContainer);
    return theme;
  }

  bool wraps(const formats::StyledDocument& document) {
    return std::ranges::any_of(document.blocks, [](const formats::StyledBlock& block) {
      return block.kind != formats::BlockKind::Code || block.framed;
    });
  }

  std::pair<std::string, bool> wordsOf(const TextDocument& source) {
    switch (source.state) {
    case TextDocumentState::Shown:
      return {isEmptyText(source.facts) ? i18n::tr("preview.text.empty") : "", false};
    case TextDocumentState::Cut:
      return {cutWords(source), true};
    case TextDocumentState::NotText:
      if (source.facts.bytes == 0) {
        return {i18n::tr("preview.text.empty"), false};
      }
      return {
          source.facts.cut ? i18n::tr("preview.text.hex-first-size", "size", sizeText(formats::kHexDumpBytes))
                           : i18n::tr("preview.text.hex"),
          true
      };
    case TextDocumentState::PrivateKey:
      return {i18n::tr("preview.private-key.file-not-shown"), false};
    case TextDocumentState::Container:
      return {i18n::tr("preview.private-key.container-not-shown"), false};
    case TextDocumentState::Unreadable:
      return {
          source.message.empty() ? i18n::tr("preview.load.read-failed")
                                 : i18n::tr("preview.text.read-failed", "reason", source.message),
          false
      };
    case TextDocumentState::NotInEncoding:
      return {source.message, false};
    case TextDocumentState::Changed:
      return {i18n::tr("preview.text.changed"), false};
    case TextDocumentState::Cancelled:
      break;
    }
    return {"", false};
  }

  std::string colorText(const formats::Rgba& color) {
    return color.a == 255 ? std::format("#{:02x}{:02x}{:02x}", color.r, color.g, color.b)
                          : std::format("#{:02x}{:02x}{:02x}{:02x}", color.r, color.g, color.b, color.a);
  }
} // namespace luciole::text_tile_view
