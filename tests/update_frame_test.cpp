#include "app/page/update_frame.h"
#include "render/scene/node.h"
#include "test_check.h"

#include <functional>
#include <vector>

// The frame that asks for no layout: the pass runs for the page that asked, and the frame lays out only when the pass
// left the root layout-dirty. A page stands for the pass the application runs for it.
namespace {
  struct Page {
    Node root;
    int asked = 0;   // update-only frames asked of the window
    int updates = 0; // passes run
    int placed = 0;  // previews placed after a clean pass
    bool dirties = false;
    UpdateFrame frame{[this] { ++asked; }};

    Page() { root.clearDirty(); }
    void pass() {
      frame.run(
          root,
          [this] {
            ++updates;
            if (dirties) {
              root.markLayoutDirty();
            }
          },
          [this] { ++placed; }
      );
    }
  };

  bool lays(Node& root, const std::vector<Page*>& pages) {
    std::vector<std::function<void()>> passes;
    passes.reserve(pages.size());
    for (auto* page : pages) {
      passes.emplace_back([page] { page->pass(); });
    }
    return runUpdatePasses(root, passes);
  }

  // A requested frame runs the pass once and lays nothing out.
  void aRequestRunsThePassWithoutALayout() {
    Page page;
    page.frame.request();
    TEST_CHECK(page.asked == 1);
    TEST_CHECK(!lays(page.root, {&page}));
    TEST_CHECK(page.updates == 1);
  }

  // A pass that leaves the root layout-dirty has its frame laid out, and does not place the preview before that.
  void aDirtyPassIsLaidOutInTheSameFrame() {
    Page page;
    page.dirties = true;
    page.frame.request();
    TEST_CHECK(lays(page.root, {&page}));
    TEST_CHECK(page.updates == 1 && page.placed == 0);
  }

  // A clean pass places the preview; a request that nothing asked for runs nothing.
  void aCleanPassPlacesThePreview() {
    Page page;
    page.pass();
    TEST_CHECK(page.updates == 0 && page.placed == 0);
    page.frame.request();
    TEST_CHECK(!lays(page.root, {&page}));
    TEST_CHECK(page.placed == 1);
  }

  // The request is spent by the pass, so the next frame runs nothing, and a request made inside the pass survives.
  void thePendingFlagIsClearedByThePass() {
    Page page;
    page.frame.request();
    page.pass();
    page.pass();
    TEST_CHECK(page.updates == 1);
    page.frame.request();
    page.frame.clear();
    page.pass();
    TEST_CHECK(page.updates == 1); // a cleared request runs nothing
    int ran = 0;
    UpdateFrame again([] {});
    again.run(
        page.root,
        [&] {
          ++ran;
          again.request();
        },
        [] {}
    );
    TEST_CHECK(ran == 0); // nothing was asked, so the pass did not run
    again.request();
    again.run(
        page.root,
        [&] {
          ++ran;
          again.request();
        },
        [] {}
    );
    TEST_CHECK(ran == 1);
    again.run(page.root, [&] { ++ran; }, [] {});
    TEST_CHECK(ran == 2); // the request made inside the pass is still pending
  }

  // A request on one page runs that page's pass alone.
  void aRequestRunsOnlyItsOwnPage() {
    Page a;
    Page b;
    a.frame.request();
    lays(a.root, {&a, &b});
    TEST_CHECK(a.updates == 1 && b.updates == 0);
    TEST_CHECK(b.asked == 0);
  }
} // namespace

int main() {
  aRequestRunsThePassWithoutALayout();
  aDirtyPassIsLaidOutInTheSameFrame();
  aCleanPassPlacesThePreview();
  thePendingFlagIsClearedByThePass();
  aRequestRunsOnlyItsOwnPage();
  return 0;
}
