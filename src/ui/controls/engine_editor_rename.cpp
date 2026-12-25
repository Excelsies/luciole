#include "ui/controls/engine_editor_view.h"

#include <utility>
#include <variant>

// Renaming the name at the caret. The places in this text are found here; all else is the application's.
namespace {
  namespace request = luciole::incant::request;
} // namespace

bool EngineEditorView::renames() const {
  return hooks.renameWanted && m_text.offers(request::kChangePlaces) && m_text.offers(request::kRewrite);
}

void EngineEditorView::renameName(const Turn& turn) {
  askUses(turn, [this](const Turn& /*turn*/, luciole::incant::Places uses) { hooks.renameWanted(std::move(uses)); });
}
