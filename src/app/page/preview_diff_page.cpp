#include "app/page/preview_diff_page.h"

#include "clipboard/text_clipboard.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_dispatcher.h"

#include <utility>

std::unique_ptr<luciole::PreviewDiffController> pagePreviewDiff(
    PageContext& page, std::function<std::uint32_t()> modifiers, std::function<void(bool sideBySide)> layoutChosen
) {
  return std::make_unique<luciole::PreviewDiffController>(luciole::PreviewDiffController::Hooks{
      .frameNeeded = [&page] { page.surface().requestUpdate(); },
      .modifiers = std::move(modifiers),
      .clipboard = &page.clipboard(),
      .focused = [&page](const InputArea& area) { return page.dispatcher().focusedArea() == &area; },
      .focus =
          [&page](InputArea& area) {
            if (page.active()) {
              page.dispatcher().setFocus(&area);
            }
          },
      .focusList =
          [&page] {
            if (page.active()) {
              page.focusFileList();
            }
          },
      .layoutChosen = std::move(layoutChosen),
  });
}
