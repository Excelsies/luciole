// The Workbench's Items measure of a folder is the number the folder list shows for it: both follow Show hidden and
// Hide backups. On a real tree with dot names, a .hidden file and backups, the label of a folder in the Workbench
// snapshot equals the count of countFolderItems() under each rule combination, also after the rules change while the
// snapshot is shown; the size measure still counts every name.
#include "browser/workbench_model.h"
#include "fs/file_query.h"
#include "fs/folder_item_count.h"
#include "fs/subtree_measure.h"
#include "temp_folder.h"
#include "test_check.h"
#include "workbench/format.h"
#include "workbench/measure.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <print>
#include <string>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  using luciole::FolderItemRules;
  using luciole::Location;
  using luciole::workbench::kNoNode;
  using luciole::workbench::LayoutSettings;
  using luciole::workbench::NodeId;

  void pumpUntil(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!done()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  void say(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << text;
  }

  Location at(const fs::path& path) { return Location::fromPath(path.native()); }

  std::uint64_t counted(const fs::path& folder, FolderItemRules rules) {
    luciole::DirectoryEntry row{.place = at(folder), .name = {}, .size = {}, .modifiedSeconds = {}};
    const auto facts = luciole::readFileDetails(row.location(), {});
    row.type = facts.type;
    row.setIdentity(facts.identity);
    return luciole::countFolderItems(row, rules, {}).items;
  }

  // The root holds four names (a dot folder and a backup among them); many holds six, hid five.
  fs::path tree(const fs::path& base) {
    const auto root = base / "agree";
    for (int i = 0; i < 4; ++i) {
      say(root / "many" / ("item-" + std::to_string(i)));
    }
    say(root / "many" / ".secret");
    say(root / "many" / "draft~");
    say(root / "hid" / ".a");
    say(root / "hid" / ".b~");
    say(root / "hid" / "c");
    say(root / "hid" / "d");
    say(root / "hid" / ".hidden", "c\n");
    say(root / ".dotdir" / "x");
    say(root / "n~");
    return root;
  }

  NodeId named(const luciole::workbench::Tree& tree, const std::string& name) {
    for (const auto id : luciole::workbench::children(tree, tree.root)) {
      if (tree.nodes[id].name == name) {
        return id;
      }
    }
    return kNoNode;
  }

  void agrees(const fs::path& root, const luciole::WorkbenchModel& model, const LayoutSettings& settings) {
    pumpUntil([&] { return model.snapshot() && model.snapshot()->settings == settings && !model.measuring(); });
    const auto snapshot = model.snapshot();
    const FolderItemRules rules{.hidden = settings.showHidden, .backups = settings.showBackups};
    for (const auto* name : {"many", "hid", ".dotdir"}) {
      const auto id = named(snapshot->tree, name);
      TEST_CHECK(id != kNoNode);
      const auto want = counted(root / name, rules);
      TEST_CHECK(luciole::workbench::itemsLabel(snapshot->tree, id) == luciole::workbench::itemsText(want));
    }
    const auto& top = snapshot->tree.nodes[snapshot->tree.root];
    TEST_CHECK(top.items == static_cast<double>(counted(root, rules)));
  }

  void followsTheListsRules(const fs::path& base) {
    const auto root = tree(base);
    luciole::MeasureServiceOptions options;
    options.publishInterval = std::chrono::milliseconds(1);
    options.walk.progressPace = 0;
    luciole::SubtreeMeasureService service(options);
    luciole::MeasureCache cache(service);
    luciole::WorkbenchModel model(cache, {.ancestorLevels = 0});
    LayoutSettings settings;
    settings.showHidden = false;
    settings.showBackups = true;
    model.setSettings(settings);
    model.setLocation(at(root));
    // Literal numbers for the default listing, counted by hand: many shows 5 of its 6 names, hid 1 of its 5.
    agrees(root, model, settings);
    const auto first = model.snapshot();
    TEST_CHECK(first->tree.nodes[named(first->tree, "many")].items == 5);
    TEST_CHECK(first->tree.nodes[named(first->tree, "hid")].items == 1);
    for (const bool hidden : {true, false}) {
      for (const bool backups : {false, true}) {
        settings.showHidden = hidden;
        settings.showBackups = backups;
        model.setSettings(settings);
        agrees(root, model, settings);
      }
    }
    // The sizes count every name whatever the rules say: hidden files stay in the folder's file count.
    const auto last = model.snapshot();
    TEST_CHECK(last->tree.nodes[named(last->tree, "many")].files == 6);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("workbench-items-agree");
  followsTheListsRules(folder.path());
  std::println("workbench_items_agree_test passed");
  return 0;
}
