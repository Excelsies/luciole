#include "state_palette.h"
#include "test_check.h"
#include "ui/palette.h"
#include "ui/workbench/workbench_chrome.h"
#include "workbench/scene_shapes.h"
#include "workbench_fixture.h"
#include "workbench_scene_fixture.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The six instruments take the app's item state roles: the keyboard cursor is the focus ring color and shows only
// when the view's focus is visible, and the controls the pointer rests on take the Hover roles. Everything is built
// by the real shape builders with the palette the application hands them.
namespace {
  using namespace luciole::workbench;
  using luciole::test::drawn;
  using luciole::test::findSceneShape;
  using luciole::test::firstDrawn;
  using luciole::test::sameRgb;

  const LayoutSettings kSettings{};

  LabelFont evenFont() {
    LabelFont font;
    font.ascii.fill(6);
    font.other = 12;
    return font;
  }
  const LabelFont kFont = evenFont();

  // The state palette in force, and the workbench's view of it.
  struct Roles {
    luciole::test::StatePalette colors;
    ColorPalette scene = luciole::workbenchPalette(::palette);
  };

  ShapeMarks cursorAt(NodeId node, bool visible) {
    return {.hovered = {}, .linked = kNoNode, .cursor = node, .focusVisible = visible};
  }

  NodeId heavyOf(const luciole::test::SceneFixture& fx) { return fx.tree.children[fx.tree.nodes[fx.work].firstChild]; }

  // The ring is the focus ring color, and no ring shows while the focus is hidden.
  void checkRing(const SceneShapes& shown, const SceneShapes& hidden, NodeId node, const Roles& roles) {
    TEST_CHECK(roles.scene.focusRing != roles.scene.primary);
    const auto rings = drawn(shown, {node, SceneRole::Mark});
    TEST_CHECK(!rings.empty());
    TEST_CHECK(std::ranges::any_of(rings, [&](const Shape* ring) {
      return sameRgb(ring->stroke, roles.scene.focusRing);
    }));
    TEST_CHECK(drawn(hidden, {node, SceneRole::Mark}).empty());
  }

  void nestCursor() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = buildNestScene(fx.tree, kSettings, 900, 600, roles.scene);
    const NodeId heavy = heavyOf(fx);
    const auto shown = nestShapes(fx.tree, scene, cursorAt(heavy, true), roles.scene);
    const auto hidden = nestShapes(fx.tree, scene, cursorAt(heavy, false), roles.scene);
    checkRing(shown, hidden, heavy, roles);
    // The faint halo is the same color, so no Primary shows in the cursor.
    for (const auto* ring : drawn(shown, {heavy, SceneRole::Mark})) {
      TEST_CHECK(sameRgb(ring->stroke, roles.scene.focusRing));
    }
  }

  void nestPeekCursor() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = buildNestScene(fx.tree, kSettings, 900, 600, roles.scene);
    const auto peek =
        buildNestPeek(fx.tree, kSettings, scene, nestFocus(fx.tree, scene, heavyOf(fx)).value(), roles.scene).value();
    const auto tile =
        std::ranges::find_if(peek.pieces, [](const NestPiece& piece) { return piece.kind == NestPieceKind::PeekTile; });
    TEST_CHECK(tile != peek.pieces.end());
    const auto shown = nestPeekShapes(fx.tree, peek, cursorAt(tile->node, true), roles.scene);
    const auto hidden = nestPeekShapes(fx.tree, peek, cursorAt(tile->node, false), roles.scene);
    checkRing(shown, hidden, tile->node, roles);
  }

  void flameCursor() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = flameScene(
        fx.tree, kSettings, 1000, 266, {.firstAhead = kFont, .ahead = kFont, .ancestor = kFont, .value = kFont}
    );
    NodeId target = kNoNode;
    for (const auto& row : scene.rows) {
      if (row.row.kind == FlameRowKind::Ahead && row.row.level == 1 && !row.items.empty()) {
        target = row.items.front().node;
      }
    }
    TEST_CHECK(target != kNoNode);
    const auto shown = flameShapes(fx.tree, kSettings, scene, cursorAt(target, true), roles.scene);
    const auto hidden = flameShapes(fx.tree, kSettings, scene, cursorAt(target, false), roles.scene);
    checkRing(shown, hidden, target, roles);
  }

  void flowCursor() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto layout = flowLayout(fx.tree, kSettings, 900, 300);
    const auto folder = std::ranges::find_if(layout.topology.records, [](const FlowRecord& record) {
      return record.kind == FlowRecordKind::Folder && record.column == 1;
    });
    TEST_CHECK(folder != layout.topology.records.end());
    const auto shown = flowShapes(fx.tree, kSettings, layout, cursorAt(folder->node, true), roles.scene, kFont);
    const auto hidden = flowShapes(fx.tree, kSettings, layout, cursorAt(folder->node, false), roles.scene, kFont);
    checkRing(shown, hidden, folder->node, roles);
  }

  void atlasCursor() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    PackingCache packings;
    const AtlasSource source{.tree = fx.tree, .settings = kSettings, .packings = packings};
    const ViewSize view{.width = 900, .height = 600};
    const auto scene = buildScene(source, fx.work, restCamera(view), view);
    const NodeId heavy = heavyOf(fx);
    const auto shown = atlasShapes(fx.tree, kSettings, scene, cursorAt(heavy, true), roles.scene, kFont);
    const auto hidden = atlasShapes(fx.tree, kSettings, scene, cursorAt(heavy, false), roles.scene, kFont);
    checkRing(shown, hidden, heavy, roles);
  }

  iris::Scene irisSceneOf(const Tree& tree) {
    iris::SceneInput input;
    input.width = 1400;
    input.height = 737;
    return iris::buildScene(tree, input).value();
  }

  void irisCursor() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = irisSceneOf(fx.tree);
    const NodeId heavy = heavyOf(fx);
    const auto shown = irisShapes(fx.tree, scene, cursorAt(heavy, true), roles.scene);
    const auto hidden = irisShapes(fx.tree, scene, cursorAt(heavy, false), roles.scene);
    checkRing(shown, hidden, heavy, roles);
    // The cursor's label row takes a ring and a leader in the same color, and shows neither while hidden.
    const auto* row = firstDrawn(shown, {heavy, SceneRole::Row});
    TEST_CHECK(row != nullptr && row->strokeWidth > 0 && sameRgb(row->stroke, roles.scene.focusRing));
    const auto leaders = drawn(shown, {heavy, SceneRole::Leader});
    TEST_CHECK(!leaders.empty());
    for (const auto* line : leaders) {
      TEST_CHECK(sameRgb(line->fill, roles.scene.focusRing));
    }
    TEST_CHECK(firstDrawn(hidden, {heavy, SceneRole::Row})->strokeWidth == 0);
    for (const auto* line : drawn(hidden, {heavy, SceneRole::Leader})) {
      TEST_CHECK(!sameRgb(line->fill, roles.scene.focusRing));
    }
  }

  const ShapeLabel* labelOf(const SceneShapes& out, NodeId node, std::string_view text = {}) {
    const auto found = std::ranges::find_if(out.labels, [&](const ShapeLabel& label) {
      return label.node == node && (text.empty() || label.text == text);
    });
    return found == out.labels.end() ? nullptr : &*found;
  }

  ShapeMarks hovering(ShapeId id) { return {.hovered = id, .linked = kNoNode, .cursor = kNoNode}; }

  // A control the pointer rests on is filled with Hover and its text is OnHover; at rest neither shows.
  void flameBarHover() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = flameScene(
        fx.tree, kSettings, 1000, 266, {.firstAhead = kFont, .ahead = kFont, .ancestor = kFont, .value = kFont}
    );
    NodeId bar = kNoNode;
    for (const auto& row : scene.rows) {
      for (const auto& item : row.items) {
        bar = item.bar && bar == kNoNode ? item.node : bar;
      }
    }
    TEST_CHECK(bar != kNoNode);
    const auto rest = flameShapes(fx.tree, kSettings, scene, {}, roles.scene);
    const auto hot = flameShapes(fx.tree, kSettings, scene, hovering({bar, shapeRole(SceneRole::Path)}), roles.scene);
    const auto* shape = findSceneShape(hot, {bar, SceneRole::Path});
    TEST_CHECK(shape != nullptr && sameRgb(shape->fill, roles.scene.hover));
    TEST_CHECK(!sameRgb(findSceneShape(rest, {bar, SceneRole::Path})->fill, roles.scene.hover));
    // A rest fill Hover may equal gets an edge in the quiet text color while the pointer is on it.
    TEST_CHECK(shape->strokeWidth > 0 && sameRgb(shape->stroke, roles.scene.onSurfaceVariant));
    TEST_CHECK(findSceneShape(rest, {bar, SceneRole::Path})->strokeWidth == 0);
    // Its name and its facts are read in OnHover, and nothing is at rest.
    const auto onHover = [&](const SceneShapes& out) {
      return std::ranges::count_if(out.labels, [&](const ShapeLabel& label) {
        return label.node == bar && sameRgb(label.color, roles.scene.onHover);
      });
    };
    TEST_CHECK(onHover(hot) == 2 && onHover(rest) == 0);
  }

  void irisHover() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = irisSceneOf(fx.tree);
    const NodeId heavy = heavyOf(fx);
    // A label row and the hub.
    const auto hotRow = irisShapes(fx.tree, scene, hovering({heavy, shapeRole(SceneRole::Row)}), roles.scene);
    const auto* row = firstDrawn(hotRow, {heavy, SceneRole::Row});
    TEST_CHECK(row != nullptr && sameRgb(row->fill, roles.scene.hover) && row->fill.a == 255);
    TEST_CHECK(row->strokeWidth == 0);
    TEST_CHECK(sameRgb(labelOf(hotRow, heavy)->color, roles.scene.onHover));
    const auto hotHub = irisShapes(fx.tree, scene, hovering({scene.folder, shapeRole(SceneRole::Hub)}), roles.scene);
    const auto* hub = findSceneShape(hotHub, {scene.folder, SceneRole::Hub});
    TEST_CHECK(hub != nullptr && sameRgb(hub->fill, roles.scene.hover));
    TEST_CHECK(sameRgb(hub->stroke, roles.scene.outlineVariant));
    const auto restHub = irisShapes(fx.tree, scene, {}, roles.scene);
    TEST_CHECK(!sameRgb(findSceneShape(restHub, {scene.folder, SceneRole::Hub})->fill, roles.scene.hover));
  }

  void atlasHudStates() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto layout = hudLayout({.width = 1000, .height = 800}, fx.tree.ancestors.size());
    const std::vector<Extent> natural(layout.entries.size(), Extent{.width = 90, .height = 20});
    const auto placed = placeHud(layout, natural);
    const NodeId up = fx.tree.ancestors[0];
    const auto hot = atlasHudShapes(fx.tree, layout, placed, hovering({up, shapeRole(SceneRole::Chip)}), roles.scene);
    const auto* chip = luciole::test::hitTarget(hot, {up, SceneRole::Chip});
    TEST_CHECK(chip != nullptr && sameRgb(chip->fill, roles.scene.hover) && chip->fill.a == 255);
    TEST_CHECK(sameRgb(labelOf(hot, up)->color, roles.scene.onHover));
    // The current folder's chip is the chosen look, whatever the pointer does.
    const auto* current = findSceneShape(hot, {fx.tree.root, SceneRole::Chip});
    TEST_CHECK(current != nullptr && sameRgb(current->fill, roles.scene.primaryContainer));
    TEST_CHECK(sameRgb(current->stroke, roles.scene.primary));
    TEST_CHECK(sameRgb(labelOf(hot, fx.tree.root)->color, roles.scene.onPrimaryContainer));
    const auto button =
        atlasHudShapes(fx.tree, layout, placed, hovering({kNoNode, shapeRole(SceneRole::Button, 1)}), roles.scene);
    const auto pressed = std::ranges::find_if(button.shapes, [](const Shape& shape) {
      return shape.hittable && shape.id.role == shapeRole(SceneRole::Button, 1);
    });
    TEST_CHECK(pressed != button.shapes.end() && sameRgb(pressed->fill, roles.scene.hover));
  }

  void nestCardHover() {
    const Roles roles;
    auto fx = luciole::test::sceneFixture();
    const auto scene = buildNestScene(fx.tree, kSettings, 900, 600, roles.scene);
    const auto peek =
        buildNestPeek(fx.tree, kSettings, scene, nestFocus(fx.tree, scene, heavyOf(fx)).value(), roles.scene).value();
    const auto hot = nestPeekShapes(fx.tree, peek, hovering({peek.node, shapeRole(SceneRole::Head)}), roles.scene);
    const auto* head = findSceneShape(hot, {peek.node, SceneRole::Head});
    TEST_CHECK(head != nullptr && sameRgb(head->fill, roles.scene.hover));
    const auto rest = nestPeekShapes(fx.tree, peek, {}, roles.scene);
    TEST_CHECK(!sameRgb(findSceneShape(rest, {peek.node, SceneRole::Head})->fill, roles.scene.hover));
    // The head's name and facts are read in OnHover under the pointer, in their own inks at rest.
    const auto labelOfText = [](const SceneShapes& out, const std::string& text) {
      const auto found = std::ranges::find_if(out.labels, [&](const ShapeLabel& l) { return l.text == text; });
      return found == out.labels.end() ? nullptr : &*found;
    };
    TEST_CHECK(!peek.name.empty() && !peek.facts.empty());
    for (const auto& text : {peek.name, peek.facts}) {
      TEST_CHECK(labelOfText(hot, text) != nullptr && sameRgb(labelOfText(hot, text)->color, roles.scene.onHover));
      TEST_CHECK(labelOfText(rest, text) != nullptr && !sameRgb(labelOfText(rest, text)->color, roles.scene.onHover));
    }
  }
} // namespace

int main() {
  nestCursor();
  nestPeekCursor();
  flameCursor();
  flowCursor();
  atlasCursor();
  irisCursor();
  flameBarHover();
  irisHover();
  atlasHudStates();
  nestCardHover();
  std::println("workbench instrument state checks passed");
}
