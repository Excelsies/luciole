#include "column_preview_page_rig.h"

// The status badge and the page card of a column slot's own preview, drawn pixel for pixel as the side preview draws
// them.
namespace {
  using namespace luciole::test::page;
  using luciole::ColumnPreviewPage;

  // Each status is the badge in the Details heading, an error one in the error color; the heading keeps its room.
  void statusBadges(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    Palette colors = luciole::test::tiles::testPalette();
    setPalette(colors);
    ColumnPreviewPage page(icons);
    page.setTextSize(slotTextSize());
    for (const auto& [message, status, problem] :
         {std::tuple<std::string_view, luciole::PreviewStatus, bool>{
              "Remote file", luciole::PreviewStatus::Unavailable, false
          },
          {"No text preview", luciole::PreviewStatus::Unavailable, false},
          {"Not UTF-8 text", luciole::PreviewStatus::Unavailable, false},
          {"Low resolution", luciole::PreviewStatus::Ready, false},
          {"File changed", luciole::PreviewStatus::Unavailable, false},
          {"Empty", luciole::PreviewStatus::Ready, false},
          {"Read error", luciole::PreviewStatus::Error, true}}) {
      auto snapshot = pdfSnapshot();
      snapshot.message = std::string(message);
      snapshot.status = status;
      page.sync(snapshot, kWidth);
      const auto shown = show(capture, page, 1, std::format("badge-{}", message));
      TEST_CHECK(shown.badge != nullptr && shown.badge->text() == message);
      const auto expected = problem ? colors.error : colors.onSurfaceVariant;
      TEST_NEAR(shown.badge->color().r, expected.r, 0.001F);
      TEST_NEAR(shown.badge->color().g, expected.g, 0.001F);
      // The pill is in the Details heading's row, right of the heading, inside the page.
      const auto* heading = shown.find("Details");
      TEST_CHECK(heading != nullptr);
      float hx = 0, hy = 0, bx = 0, by = 0;
      Node::absolutePosition(heading, hx, hy);
      Node::absolutePosition(shown.badgePill, bx, by);
      TEST_CHECK(bx >= hx + heading->width() - 0.5F && std::abs(by - hy) < 14);
      TEST_CHECK(bx + shown.badgePill->width() <= kWidth);
    }
  }

  // The badge in the state `message` and `problem` say, at `scale`, drawn pixel for pixel as the side preview draws it.
  void badgeMatches(
      ::test::SceneCapture& capture, luciole::FileIconCache& icons, std::string_view message, bool problem, float scale
  ) {
    FilePreviewView side(icons, false, [] {}, [] {}, [] {}, [] {});
    auto snapshot = pdfSnapshot();
    snapshot.image = nullptr;
    snapshot.message = std::string(message);
    snapshot.status = problem ? luciole::PreviewStatus::Error : luciole::PreviewStatus::Ready;
    side.sync(snapshot, 300, 600);
    const auto sidePixels = capture.capture(side, 300, 600, scale);
    Shown sideShown;
    sideShown.collect(side);
    const auto* text = sideShown.find(message);
    TEST_CHECK(text != nullptr && text->parent() != nullptr);
    const Node* pill = text->parent();
    float x = 0;
    float y = 0;
    Node::absolutePosition(pill, x, y);
    const int left = static_cast<int>(std::lround(x * scale));
    const int top = static_cast<int>(std::lround(y * scale));
    const int width = static_cast<int>(std::lround(pill->width() * scale));
    const int height = static_cast<int>(std::lround(pill->height() * scale));
    TEST_NEAR(pill->height(), luciole::kStatusBadgeHeight, 0.01F);
    TEST_NEAR(text->fontSize(), Style::fontSizeCaption, 0.001F);

    auto root = std::make_unique<Flex>();
    root->setDirection(FlexDirection::Vertical);
    root->setAlign(FlexAlign::Start);
    root->setPadding(y, 0, 0, x);
    root->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
    luciole::StatusBadge badge;
    root->addChild(luciole::makeStatusBadge(badge));
    luciole::showStatusBadge(badge, message, problem, Style::fontSizeCaption);
    const auto mine = capture.capture(*root, 300, 600, scale);
    TEST_NEAR(badge.pill->width(), pill->width(), 1.0F);
    TEST_NEAR(badge.pill->height(), pill->height(), 0.5F);
    int differing = 0;
    for (int row = top; row < top + height; ++row) {
      for (int column = left; column < left + width; ++column) {
        const auto a = sidePixels.at(column, row);
        const auto b = mine.at(column, row);
        differing += std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) > 6 ? 1 : 0;
      }
    }
    std::println("badge '{}' at {}x: {} pixels differ from the side preview's", message, scale, differing);
    TEST_CHECK(differing == 0);
    const auto name = std::format("badge-{}-{}x", problem ? "problem" : "neutral", scale);
    keepForViewing(sidePixels, name + "-side-preview.png");
    keepForViewing(mine, name + "-workbench.png");
  }

  // The badge mirrors the one the side preview builds inline: this fails when that one is restyled, in either state
  // and at either scale.
  void badgeMatchesTheSidePreview(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    setPalette(luciole::test::tiles::testPalette());
    for (const float scale : {1.0F, 1.5F}) {
      badgeMatches(capture, icons, "Truncated", false, scale);
      badgeMatches(capture, icons, "Read error", true, scale);
    }
  }

  // The card around the text of the side preview's text page: the nearest clipping box above the text that is no
  // scrolling view.
  const Node* sidePageCard(const FilePreviewView& side, const Label& text) {
    for (const Node* node = text.parent(); node != nullptr && node != &side; node = node->parent()) {
      if (node->clipChildren()
          && dynamic_cast<const Flex*>(node) != nullptr
          && dynamic_cast<const ScrollView*>(node) == nullptr) {
        return node;
      }
    }
    return nullptr;
  }

  // The Workbench's page card is drawn as the side preview's text page is: corners, outline and fill, pixel for pixel.
  void pageCardMatchesTheSidePreview(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    setPalette(luciole::test::tiles::testPalette());
    for (const float scale : {1.0F, 1.5F}) {
      FilePreviewView side(icons, false, [] {}, [] {}, [] {}, [] {});
      auto snapshot = pdfSnapshot();
      snapshot.image = nullptr;
      snapshot.text = " "; // a page with nothing drawn on it
      side.sync(snapshot, 300, 600);
      const auto sidePixels = capture.capture(side, 300, 600, scale);
      Shown shown;
      shown.collect(side);
      const auto* text = shown.find(" ");
      TEST_CHECK(text != nullptr);
      const Node* page = sidePageCard(side, *text);
      TEST_CHECK(page != nullptr);
      float x = 0;
      float y = 0;
      Node::absolutePosition(page, x, y);
      auto root = std::make_unique<Flex>();
      root->setDirection(FlexDirection::Vertical);
      root->setAlign(FlexAlign::Start);
      root->setPadding(y, 0, 0, x);
      root->setFill(colorSpecFromRole(ColorRole::Surface)); // the side preview's pane
      auto card = luciole::makePageCard(0.0F);
      card->setMinWidth(page->width());
      card->setMaxWidth(page->width());
      card->setMinHeight(page->height());
      card->setMaxHeight(page->height());
      root->addChild(std::move(card));
      const auto mine = capture.capture(*root, 300, 600, scale);
      int differing = 0;
      const int left = static_cast<int>(std::lround(x * scale));
      const int top = static_cast<int>(std::lround(y * scale));
      for (int row = top; row < top + static_cast<int>(std::lround(page->height() * scale)); ++row) {
        for (int column = left; column < left + static_cast<int>(std::lround(page->width() * scale)); ++column) {
          const auto a = sidePixels.at(column, row);
          const auto b = mine.at(column, row);
          differing += std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) > 6 ? 1 : 0;
        }
      }
      std::println("page card at {}x: {} pixels differ from the side preview's", scale, differing);
      keepForViewing(sidePixels, std::format("card-{}x-side-preview.png", scale));
      keepForViewing(mine, std::format("card-{}x-workbench.png", scale));
      TEST_CHECK(differing == 0);
    }
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  luciole::FileIconCache icons;
  statusBadges(*capture, icons);
  badgeMatchesTheSidePreview(*capture, icons);
  pageCardMatchesTheSidePreview(*capture, icons);
  std::println("column-preview-badge: all checks passed");
  return 0;
}
