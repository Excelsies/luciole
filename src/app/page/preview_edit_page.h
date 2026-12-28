#pragma once

#include "app/page/page_context.h"
#include "app/page/preview_edit_controller.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

// The column preview's editor for `page`: its question is a dialog of the page with Save focused, it takes the
// page's keyboard and clipboard, and it asks the page's surface for frames. `redraw` asks for one without a layout,
// `modifiers` reports the keyboard modifiers held, `scripts` makes a row of the editor's menu open the user's scripts
// for the edited file, `launch` opens a link, and `wrapChosen` keeps whether long lines are wrapped, in prose or in
// code.
std::unique_ptr<luciole::PreviewEditController> pagePreviewEditor(
    PageContext& page, std::function<void()> redraw, std::function<std::uint32_t()> modifiers,
    std::function<void(const luciole::Location& file, std::size_t row, int id)> scripts,
    std::function<void(const luciole::Location& location)> launch, std::function<void(bool prose, bool on)> wrapChosen
);

// The callbacks the page registers with PageContext::setEditing for `editor`, which outlives them.
PageEditing pageEditing(luciole::PreviewEditController& editor);
