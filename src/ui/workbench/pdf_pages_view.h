#pragma once

#include "core/timer_manager.h"
#include "render/core/texture_handle.h"
#include "render/scene/node.h"
#include "thumbnails/pdf_pages.h"
#include "ui/controls/flex.h"
#include "ui/workbench/pdf_details_card.h"
#include "ui/workbench/pdf_page_feed.h"
#include "ui/workbench/pdf_page_layout.h"
#include "ui/workbench/pdf_tile_store.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class InputArea;
class Label;
class Renderer;
class Scrollbar;
class RectNode;
namespace luciole {
  class PreviewFrame;
}

namespace luciole {
  // The pages of a PDF stacked one under another at the pane's width times a zoom, scrolled like the text preview:
  // the wheel and two bars, a page drawn when it comes into view. Only the pages in or near the viewport hold
  // pictures, a page not drawn yet shows its box, and the document's Details card follows the last page. Pages are
  // rendered one at a time by `source`'s provider process at the pixels they occupy (see PdfPageFeed), the
  // pictures of at most kMostTextures pages are kept, and the rest are released, the farthest from the viewport
  // first. A zoom, a new width or a corrected page keeps the page at the top of the viewport and the same fraction
  // of it; a zoom above 100% scrolls sideways, below it centers the pages. Requests wait kSettle after any change of
  // layout, so a resize or a run of zoom steps asks once. A page shown larger than a whole-page render of at most
  // kMaxPdfPageSide pixels is drawn sharp from tiles of kPdfTileSide pixels rendered at the pixels it occupies, only
  // for the part in view and a tile's width around it, over the whole page picture, which stays under them as the
  // placeholder; at most kMostPdfTiles tiles of at most kMostPdfTileBytes are kept, the rest are released, and a tile
  // that fails to render is written to the log once and leaves the placeholder, until the tile has left the wanted
  // tiles and come back, when it is asked for once more. Renders, of pages and of tiles, run two at a time. The owner
  // calls update() once per frame before layout; onFrameNeeded asks for that frame. Main context only.
  class PdfPagesView final : public Node {
  public:
    // Pictures kept at once. At the largest page, 2048 pixels on its longer side, a picture holds at most
    // 2048 * 2048 * 4 bytes, 16 MiB, and an A4 page 1448 * 2048 * 4, 11.3 MiB; with the renderer's two pixels of
    // rounding about 96 MiB at most, about 68 MiB of A4.
    static constexpr std::size_t kMostTextures = 6;
    // The smallest longer side a page's picture is asked at.
    static constexpr int kSmallestSide = 128;
    static constexpr std::chrono::milliseconds kSettle{150};

    explicit PdfPagesView(PdfSource source);
    ~PdfPagesView() override;
    PdfPagesView(const PdfPagesView&) = delete;
    PdfPagesView& operator=(const PdfPagesView&) = delete;
    PdfPagesView(PdfPagesView&&) = delete;
    PdfPagesView& operator=(PdfPagesView&&) = delete;

    // The pages and the Details card's rows, name and value; rows past PdfDetailsCard::kMostFacts are left out.
    void setDocument(const PdfInfo& info, const std::vector<std::pair<std::string, std::string>>& facts);
    // The Details card's text, in logical pixels.
    void setTextSize(float size);
    // 1 is a page as wide as the pane less its margins; clamped to [kMinZoom, kMaxZoom].
    void setZoom(float zoom);
    // Hiding cancels the renders and releases every picture; showing asks for the pages again.
    void setShown(bool shown);
    void update();
    // Logical pixels, clamped to the content.
    void scrollTo(float x, float y);

    static constexpr float kMinZoom = 0.5F;
    static constexpr float kMaxZoom = 4.0F;

    float zoom() const noexcept { return m_zoom; }
    float scrollX() const noexcept { return m_scrollX; }
    float scrollY() const noexcept { return m_scrollY; }
    float maxScrollX() const noexcept;
    float maxScrollY() const noexcept;
    const PdfPageLayout& layout() const noexcept { return m_layout; }
    // Pages that hold a picture, in order, and the bytes of those pictures.
    std::vector<std::size_t> residentPages() const;
    std::size_t textureBytes() const noexcept;
    // Tiles held, the bytes of their pictures, the scale (the longer side in pixels) of the tiles held for a page, or
    // 0 for none, and the tiles whose render failed.
    std::size_t residentTiles() const noexcept { return m_tiles.count(); }
    std::size_t tileBytes() const noexcept { return m_tiles.bytes(); }
    int tileSide(std::size_t page) const { return m_tiles.sideOf(page); }
    std::size_t failedTiles() const noexcept { return m_tiles.failedCount(); }
    // Tile failures since the view was made, one for each time a tile failed; the log has one line for a page and
    // reason.
    std::size_t tileFailuresLogged() const noexcept { return m_tileFailures; }
    // Log lines written for failed tiles since the document was set.
    std::size_t tileFailureLines() const noexcept { return m_tileFailureLogged.size(); }
    // The pixel size of a page's picture; zeros while it has none.
    std::pair<int, int> pictureSize(std::size_t page) const;
    std::size_t rendering() const noexcept { return m_feed.rendering(); }
    // Renders started since the view was made, cancelled ones included.
    std::uint64_t rendersStarted() const noexcept { return m_feed.started(); }
    // The reason a page shows a sentence in its box in place of its picture.
    std::optional<PdfFailure> failure(std::size_t page) const;
    // The sentence in the box of page `page`, or empty when it shows none.
    std::string noteOf(std::size_t page) const;
    // The label of that sentence, for its place; none when the page shows no sentence.
    const Label* noteLabelOf(std::size_t page) const;
    // The page's frame while it is in the viewport's reach, else none.
    const PreviewFrame* frameOf(std::size_t page) const;
    // Requests wait for the layout to settle.
    bool holding() const noexcept { return m_hold; }
    const Flex& details() const noexcept { return m_card.node(); }
    const Scrollbar& verticalBar() const noexcept { return *m_verticalBar; }
    const Scrollbar& horizontalBar() const noexcept { return *m_horizontalBar; }
    InputArea& inputArea() const noexcept { return *m_area; }

    std::function<void()> onFrameNeeded;

  protected:
    // Fills a bounded space; with a side unbounded, it keeps the size it has. Measuring lays nothing out.
    LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override;
    void doLayout(Renderer& renderer) override;
    void doInvalidateGpuResources(Renderer& renderer) override;
    void doRebindRenderer(Renderer& renderer) override { m_renderer = &renderer; }

  private:
    struct Resident {
      TextureHandle texture;
      int side = 0; // the longer side asked for
    };
    struct Slot {
      RectNode* box = nullptr;
      PreviewFrame* frame = nullptr;
      Label* note = nullptr;
      std::size_t page = 0;
    };
    // Applies `change`, keeping the place at the top; a change that asks the pages again holds the requests.
    template <typename Change> void reflow(Change&& change, bool holdsRequests = true);
    void hold();
    void needFrame();
    void clampScroll();
    int sideFor(std::size_t page) const;
    std::vector<PdfPageFeed::Wish> wishes();
    bool takeArrivals();
    bool evict();
    void release(std::size_t page);
    void releaseAll();
    Slot& slot(std::size_t index);
    // Draws the tiles held for `page` over its picture; the corner of its box, on a device pixel, or none.
    bool takeTile(PdfPageFeed::Arrived& arrived);
    // A page's picture that failed: one that ran out of time is asked again at half the size, down to the smallest.
    void noteFailure(const PdfPageFeed::Arrived& arrived);
    std::optional<std::pair<float, float>> placeTiles(Slot& place, std::size_t page, float left, float top);
    void placeSlots(Renderer& renderer);
    void layoutBars(Renderer& renderer);

    PdfPageLayout m_layout;
    PdfPageFeed m_feed;
    std::map<std::size_t, Resident> m_resident;
    std::map<std::size_t, PdfFailure> m_failed;
    // The longest side a page's picture is asked at once a larger one ran out of time; kept until the document changes.
    std::map<std::size_t, int> m_sideCap;
    // Time-outs of each page's picture so far; a page is drawn smaller after the first two, then says so.
    std::map<std::size_t, int> m_timeouts;
    // The page and reason of each tile failure written to the log.
    std::set<std::pair<std::size_t, PdfFailure>> m_tileFailureLogged;
    std::vector<std::size_t> m_wanted;
    PdfTileStore m_tiles;
    std::size_t m_tileFailures = 0;
    std::vector<PdfTileStore::Key> m_tilesWanted;
    std::vector<Slot> m_slots;
    std::size_t m_slotsShown = 0;
    Node* m_layer = nullptr;
    InputArea* m_area = nullptr;
    Scrollbar* m_verticalBar = nullptr;
    Scrollbar* m_horizontalBar = nullptr;
    PdfDetailsCard m_card;
    Renderer* m_renderer = nullptr;
    Timer m_settle;
    float m_zoom = 1;
    float m_scrollX = 0;
    float m_scrollY = 0;
    float m_viewWidth = 0;
    float m_viewHeight = 0;
    float m_detailsHeight = 0;
    float m_textSize = 12;
    bool m_hold = false;
    bool m_shown = true;
  };
} // namespace luciole
