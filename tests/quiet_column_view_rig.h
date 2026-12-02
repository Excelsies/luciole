#pragma once

#include "browser/lookahead_columns.h"
#include "core/input/key_modifiers.h"
#include "core/timer_manager.h"
#include "event_loop/glib_poll_source.h"
#include "fs/gio_interop.h"
#include "metrics_renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/file_icon_cache.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/tooltip_presenter.h"
#include "ui/style.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/quiet_column_view.h"
#include "workbench/column_plan.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <ranges>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace quiet_rig {
  namespace fs = std::filesystem;
  using luciole::DirectoryStatus;
  using luciole::EntryId;
  using luciole::Location;
  using luciole::LookaheadColumns;
  using luciole::QuietColumnContent;
  using luciole::QuietColumnView;
  using luciole::QuietNotice;
  using luciole::QuietRow;
  using luciole::QuietRowEvent;
  using luciole::WorkbenchEntry;

  constexpr std::size_t kBigFolder = 20'000;

  // root/a/{nested/, other/, b.txt, file.txt}, root/empty/, root/locked/ (unreadable) and `big` files in root/big/.
  // Icon lookups see an empty private theme.
  class Fixture {
  public:
    explicit Fixture(std::size_t big = 0) {
      fs::create_directories(path / "a" / "nested");
      fs::create_directories(path / "a" / "other");
      fs::create_directories(path / "empty");
      fs::create_directories(path / "locked" / "inside");
      fs::create_directories(path / "home");
      std::ofstream(path / "a" / "b.txt") << "b";
      std::ofstream(path / "a" / "file.txt") << "file";
      fs::permissions(path / "locked", fs::perms::none);
      fs::create_directories(path / "big");
      for (std::size_t i = 0; i < big; ++i) {
        std::ofstream(path / "big" / std::format("f{:05}", i));
      }
      for (const char* name : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_DATA_DIRS"}) {
        g_setenv(name, (path / "home").c_str(), TRUE);
      }
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    WorkbenchEntry folder(const char* name) const {
      return {.location = Location::fromPath((path / name).native()), .folder = true};
    }

    luciole::test::TempFolder tempFolder{"luciole-quiet-column"};
    fs::path path = tempFolder.path();
  };

  // Runs the main context until column one has loaded, for at most 20 seconds.
  inline void settle(GlibPollSource& source, const LookaheadColumns& columns) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (columns.count() == 0 || columns.model(0).snapshot().status == DirectoryStatus::Loading) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::vector<pollfd> fds;
      const auto start = source.addPollFds(fds);
      const int requested = source.pollTimeoutMs();
      TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
      source.dispatch(fds, start);
    }
  }

  // Column one of a LookaheadColumns over the fixture.
  struct Listed {
    Fixture fixture;
    GlibPollSource source;
    LookaheadColumns columns{{}, false, true};

    explicit Listed(const char* folder = "a", std::size_t big = 0) : fixture(big) {
      if (folder != nullptr) {
        follow(folder);
      }
    }
    void follow(const char* folder) {
      columns.follow({.target = fixture.folder(folder)});
      settle(source, columns);
    }
    QuietColumnContent content(std::uint64_t rowsSerial = 1) const {
      return {.listing = &columns.model(0), .folder = columns.location(0), .rowsSerial = rowsSerial};
    }
    EntryId id(const std::string& name) const {
      const auto& model = columns.model(0);
      const auto found =
          std::ranges::find_if(model.rows(), [&](EntryId row) { return model.entry(row)->name == name; });
      TEST_CHECK(found != model.rows().end());
      return *found;
    }
  };

  template <typename T> void collect(const Node& node, std::vector<const T*>& out, bool visibleOnly) {
    if (visibleOnly && !node.visible()) {
      return;
    }
    if (const auto* match = dynamic_cast<const T*>(&node)) {
      out.push_back(match);
    }
    for (const auto& child : node.children()) {
      collect(*child, out, visibleOnly);
    }
  }

  // Shown rows, top first.
  inline std::vector<const QuietRow*> rowsOf(const Node& view) {
    std::vector<const QuietRow*> rows;
    collect(view, rows, true);
    std::ranges::sort(rows, {}, [](const QuietRow* row) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(row, x, y);
      return y;
    });
    return rows;
  }

  inline const QuietRow* rowNamed(const Node& view, const std::string& name) {
    const auto rows = rowsOf(view);
    const auto found = std::ranges::find(rows, name, [](const QuietRow* row) { return row->nameLabel().text(); });
    TEST_CHECK(found != rows.end());
    return *found;
  }

  // Every shown label with text.
  inline std::vector<const Label*> textLabels(const Node& view) {
    std::vector<const Label*> labels;
    collect(view, labels, true);
    std::erase_if(labels, [](const Label* label) { return label->text().empty(); });
    return labels;
  }

  inline bool hasText(const Node& view, const std::string& text) {
    return std::ranges::any_of(textLabels(view), [&](const Label* label) { return label->text() == text; });
  }

  struct Center {
    float x = 0;
    float y = 0;
  };

  inline Center centerOf(const Node* node) {
    TEST_CHECK(node != nullptr);
    Center center;
    Node::absolutePosition(node, center.x, center.y);
    center.x += node->width() / 2;
    center.y += node->height() / 2;
    return center;
  }

  // The shown row whose bounds hold `at`; none over empty space.
  inline const QuietRow* rowUnder(const Node& view, Center at) {
    for (const auto* row : rowsOf(view)) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(row, x, y);
      if (at.x >= x && at.x < x + row->width() && at.y >= y && at.y < y + row->height()) {
        return row;
      }
    }
    return nullptr;
  }

  inline std::vector<std::string> hoveredNames(const Node& view) {
    std::vector<std::string> names;
    for (const auto* row : rowsOf(view)) {
      if (row->marks().hovered) {
        names.push_back(row->nameLabel().text());
      }
    }
    return names;
  }

  inline std::string tooltipOf(const Button* button) {
    TEST_CHECK(button != nullptr);
    const auto content = button->inputArea()->tooltipContent();
    const auto* text = std::get_if<std::string>(&content);
    return text != nullptr ? *text : std::string{};
  }

  inline bool same(const QuietRowEvent& left, const QuietRowEvent& right) {
    return left.entry == right.entry && left.button == right.button && left.modifiers == right.modifiers;
  }

  struct Moved {
    std::optional<EntryId> row;
    Center at;
  };

  // A column view in a scene, with every callback recorded.
  struct Rig {
    luciole::FileIconCache icons;
    test::MetricsRenderer renderer;
    Node root;
    QuietColumnView* view = nullptr;
    InputDispatcher dispatcher;
    std::uint32_t modifiers = 0;
    std::uint32_t serial = 0;
    std::uint64_t contentSerial = 0;
    float width = 260;
    float height = 400;
    std::map<EntryId, double> shares;
    std::map<EntryId, int> shareReads;
    std::vector<Moved> moves;
    int leaves = 0;
    std::vector<QuietRowEvent> clicks;
    std::vector<QuietRowEvent> activations;
    int pins = 0;
    std::vector<EntryId> contexts;

    explicit Rig(std::size_t column = 0) {
      root.setSize(2000, 2000);
      auto view = std::make_unique<QuietColumnView>(icons, column, [this] { return modifiers; });
      this->view = static_cast<QuietColumnView*>(root.addChild(std::move(view)));
      this->view->setListTextSize(14);
      this->view->share = [this](EntryId id) -> std::optional<double> {
        ++shareReads[id];
        const auto found = shares.find(id);
        return found == shares.end() ? std::nullopt : std::optional(found->second);
      };
      this->view->onPointerMoved = [this](std::optional<EntryId> row, float x, float y) {
        moves.push_back({.row = row, .at = {.x = x, .y = y}});
      };
      this->view->onPointerLeft = [this] { ++leaves; };
      this->view->onRowClick = [this](const QuietRowEvent& event) { clicks.push_back(event); };
      this->view->onRowActivate = [this](const QuietRowEvent& event) { activations.push_back(event); };
      this->view->onPinControl = [this] { ++pins; };
      this->view->onContextRequest = [this](EntryId entry, float, float) { contexts.push_back(entry); };
      dispatcher.setSceneRoot(&root);
      layout();
    }

    void layout() { view->arrange(renderer, {10, 20, width, height}); }
    void show(QuietColumnContent content) {
      view->setContent(std::move(content), ++contentSerial);
      layout();
    }
    void press(Center at, std::uint32_t button = BTN_LEFT) {
      dispatcher.pointerEnter(at.x, at.y, ++serial);
      dispatcher.pointerButton(at.x, at.y, button, true, ++serial, 1000, false);
    }
    void release(Center at, std::uint32_t button = BTN_LEFT) {
      dispatcher.pointerButton(at.x, at.y, button, false, ++serial, 1050, false);
      layout();
    }
    void click(Center at) {
      press(at);
      release(at);
    }
    void move(Center at) { dispatcher.pointerMotion(at.x, at.y, ++serial); }
    // One wheel notch down at `at`.
    void wheel(Center at) {
      TEST_CHECK(dispatcher.pointerAxis(at.x, at.y, 0, 0, 20, 1, 120, 0));
      layout();
    }
    std::map<EntryId, int> takeReads() { return std::exchange(shareReads, {}); }
    std::string firstShown() const {
      const auto rows = rowsOf(*view);
      return rows.empty() ? std::string{} : rows.front()->nameLabel().text();
    }
  };
} // namespace quiet_rig
