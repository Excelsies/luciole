#include "atlas_view_rig.h"
#include "instrument_rig.h"
#include "metrics_renderer.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/shape_view.h"
#include "ui/workbench/ribbon_view.h"
#include "workbench/scene_shapes.h"
#include "workbench/shape.h"
#include "workbench_fixture.h"

#include <cstddef>
#include <format>
#include <memory>
#include <string>
#include <variant>
#include <vector>

// A folder with more subfolders than the measure keeps: the piece for the folders it folded and every piece that
// merges entries give the tooltip the other pictures give for them.
namespace {
  using namespace luciole;
  using namespace luciole::workbench;
  namespace fixture = luciole::test;
  using luciole::test::instrument::inside;

  constexpr double kMiB = 1048576;
  constexpr std::size_t kKept = 512;

  // top holds `kKept` folders d00.. of 5 MiB down, and the unnamed piece of 1,488 folders of 400 MiB. The folded
  // piece is the heaviest entry.
  Tree wideTree() {
    std::vector<fixture::WorkbenchRow> rows{
        {.parent = -1, .name = "top", .folder = true, .bytes = 700 * kMiB, .items = kKept + 1488, .files = 2000}
    };
    std::vector<std::string> names;
    names.reserve(kKept);
    for (std::size_t i = 0; i < kKept; ++i) {
      names.push_back(std::format("d{:02}", i));
      rows.push_back(
          {.parent = 0,
           .name = names.back(),
           .folder = true,
           .bytes = (10.0 - 0.0195 * static_cast<double>(i)) * kMiB,
           .items = 3,
           .files = 3}
      );
    }
    rows.push_back({.parent = 0, .name = "", .folder = true, .bytes = 400 * kMiB, .items = 1488, .files = 1488});
    return fixture::workbenchTree(rows, 7200);
  }

  PartInputs inputsOf(Tree tree) {
    return {
        .snapshot = {.tree = std::make_shared<const Tree>(std::move(tree)), .serial = 1}, .settings = {}, .palette = {}
    };
  }

  std::string textOf(const TooltipContent& content) {
    const auto* text = std::get_if<std::string>(&content);
    return text != nullptr ? *text : std::string{};
  }

  struct RibbonRig {
    ::test::MetricsRenderer renderer;
    AnimationManager animations;
    ::Node root;
    RibbonView* view = nullptr;
    InputDispatcher dispatcher;
    LayoutRect rect{.x = 0, .y = 0, .width = 700, .height = 280};

    explicit RibbonRig(WorkbenchRibbon kind) {
      root.setSize(2000, 2000);
      root.setAnimationManager(&animations);
      view = static_cast<RibbonView*>(root.addChild(std::make_unique<RibbonView>(kind, [] { return 0U; })));
      dispatcher.setSceneRoot(&root);
      view->arrange(renderer, rect);
    }

    void show(const PartInputs& inputs) {
      for (int turn = 0; turn < 3 && view->shapeView().shapes().empty(); ++turn) {
        view->update(inputs, false);
        view->arrange(renderer, rect);
      }
      view->update(inputs, true);
      view->arrange(renderer, rect);
      TEST_CHECK(!view->shapeView().shapes().empty());
    }

    std::string tipAt(ShapePoint at) {
      dispatcher.pointerMotion(at.x, at.y, 1);
      return textOf(view->shapeView().inputArea().tooltipContent());
    }
  };

  // The Flow draws the folded piece as a bar and the folders its column leaves out as a More record: both speak.
  void theFlowSpeaksForTheFoldedPieceAndItsMoreRecord() {
    const auto tree = wideTree();
    const NodeId folded = static_cast<NodeId>(kKept + 1);
    RibbonRig rig(WorkbenchRibbon::Flow);
    rig.show(inputsOf(tree));
    std::size_t spoken = 0;
    bool foldedSeen = false;
    bool moreSeen = false;
    for (const auto& shape : rig.view->shapeView().shapes()) {
      const auto role = sceneRole(shape.id.role);
      if (!shape.hittable || (role != SceneRole::Piece && role != SceneRole::More)) {
        continue;
      }
      const auto tip = rig.tipAt(inside(shape));
      if (shape.id.node == 0 && role == SceneRole::Piece) {
        continue; // the current folder
      }
      ++spoken;
      TEST_CHECK(!tip.empty());
      if (shape.id.node == folded) {
        foldedSeen = true;
        TEST_CHECK(tip.starts_with("1,488 more folders\n400.0 MiB"));
      }
      if (role == SceneRole::More) {
        moreSeen = true;
        TEST_CHECK(tip.contains(" more entries\n"));
      }
    }
    TEST_CHECK(spoken > 0 && foldedSeen && moreSeen);
  }

  // The Atlas's dashed bubble stands for the entries its folder leaves out and says what the other pictures say of
  // them: their count, summed size and share.
  void theAtlasMergedBubbleSpeaks() {
    const auto inputs = inputsOf(wideTree());
    luciole::test::instrument::Rig rig(WorkbenchInstrument::Atlas, 520, 560);
    rig.show(inputs);
    luciole::test::atlas_view::settle(rig, inputs);
    const auto* more = luciole::test::instrument::shapeOf(rig.view->shapeView(), 0, SceneRole::More);
    TEST_CHECK(more != nullptr);
    if (more == nullptr) {
      return;
    }
    const auto at = inside(*more);
    rig.dispatcher.pointerMotion(at.x, at.y, 1);
    const auto tip = textOf(rig.view->shapeView().inputArea().tooltipContent());
    TEST_CHECK(tip.contains(" more entries\n") && tip.contains("iB  ·  ") && tip.ends_with("%"));
  }
} // namespace

int main() {
  theAtlasMergedBubbleSpeaks();
  theFlowSpeaksForTheFoldedPieceAndItsMoreRecord();
  return 0;
}
