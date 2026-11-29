#pragma once

#include "thumbnails/preview_service.h"
#include "ui/controls/flex.h"
#include "ui/workbench/status_badge.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class AnimatedImageView;
class Label;
class Renderer;
class ScrollView;
struct LoadedImageFile;

namespace luciole {
  class FileIcon;
  class FileIconCache;

  // The page's own preview of a file in a Workbench column slot, below the slot's header: the rendered picture, or
  // the type icon while there is none, the text it read on a page card, and its facts and its place under "Details",
  // a card like the side preview's with the preview's status as a badge in its heading. The slot's header names the
  // file, its kind, size and date and holds Open, so none of them repeat here. All its text
  // has one size, which the owner keeps below the list's. The preview size scales that size, the icon and the
  // picture, which is drawn the way the Workbench draws a picture and pans inside its box when it is zoomed past it.
  // It scrolls when it is taller than the slot.
  class ColumnPreviewPage final : public Flex {
  public:
    // Facts past this many are left out; the file's place always has its own row after them.
    static constexpr std::size_t kMaxFacts = 32;

    explicit ColumnPreviewPage(FileIconCache& icons);
    ~ColumnPreviewPage() override;
    ColumnPreviewPage(const ColumnPreviewPage&) = delete;
    ColumnPreviewPage& operator=(const ColumnPreviewPage&) = delete;
    ColumnPreviewPage(ColumnPreviewPage&&) = delete;
    ColumnPreviewPage& operator=(ColumnPreviewPage&&) = delete;

    // Ignores sizes that are not positive and finite.
    void setTextSize(float size);
    // The preview size as a factor, 1 by default: the text is drawn at its size times this, the icon is that many
    // times as large, and the picture is zoomed by it inside its box. Ignores factors that are not positive and
    // finite.
    void setScale(float scale);
    // Shows `snapshot` in a slot `width` logical pixels wide, the picture boxed by the slot's width and its own
    // shape. Only the facts meant for a preview show.
    void sync(const PreviewSnapshot& snapshot, float width);
    // Releases the picture's texture.
    void clear(Renderer& renderer);

    float textSize() const noexcept { return m_textSize; }
    float scale() const noexcept { return m_scale; }
    const AnimatedImageView& picture() const noexcept { return *m_picture; }
    const StatusBadge& statusBadge() const noexcept { return m_badge; }

  private:
    struct Fact {
      Flex* row = nullptr;
      Label* key = nullptr;
      Label* value = nullptr;
    };

    void applyTextSize();

    FileIcon* m_image = nullptr;
    AnimatedImageView* m_picture = nullptr;
    std::shared_ptr<const LoadedImageFile> m_shownPixels;
    ScrollView* m_scroll = nullptr;
    Label* m_text = nullptr;
    Flex* m_pageCard = nullptr;
    Flex* m_detailsCard = nullptr;
    Label* m_details = nullptr;
    StatusBadge m_badge;
    std::string m_badgeText;
    bool m_badgeProblem = false;
    std::vector<Fact> m_facts;
    std::string m_location; // the file shown, whose change scrolls back to the top
    float m_textSize;
    float m_scale = 1;
  };
} // namespace luciole
