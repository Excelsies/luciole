#pragma once

#include "app/page/page_context.h"
#include "app/page/preview_diff_controller.h"

#include <cstdint>
#include <functional>
#include <memory>

// The column preview's view of changes for `page`, whose keyboard, clipboard and frames it uses. `modifiers` reports
// the keyboard modifiers held; `layoutChosen` saves the layout the user chose.
std::unique_ptr<luciole::PreviewDiffController> pagePreviewDiff(
    PageContext& page, std::function<std::uint32_t()> modifiers, std::function<void(bool sideBySide)> layoutChosen
);
