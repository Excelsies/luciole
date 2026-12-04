#pragma once

#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "fs/gio_ptr.h"
#include "fs/location.h"
#include "test_check.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/label.h"
#include "ui/workbench/list_rows.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// What the content look tests share: files added to the fixture folder of a rig and waited for, the wait for a result
// with the state it stopped in, and the parts of the view the checks read.
namespace luciole::test::look {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  std::string text(const std::vector<std::uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

  // A real JPEG made by the picture library.
  std::string jpeg() {
    gchar* buffer = nullptr;
    gsize length = 0;
    const luciole::GioPtr<GdkPixbuf> rgb(gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 64, 48));
    gdk_pixbuf_fill(rgb.get(), 0x3080c0ffU);
    TEST_CHECK(gdk_pixbuf_save_to_buffer(rgb.get(), &buffer, &length, "jpeg", nullptr, "quality", "90", nullptr));
    std::string bytes(buffer, length);
    g_free(buffer);
    return bytes;
  }

  void waitForRow(Rig& rig, std::string_view name) {
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  void addFile(Rig& rig, std::string_view name, std::string_view bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    waitForRow(rig, name);
  }

  void
  until(Rig& rig, const std::function<bool()>& done, std::source_location where = std::source_location::current()) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!done()) {
      const auto* load = rig.preview->load();
      std::println(
          stderr, "no result for the wait at line {}: status {} message '{}' badge '{}' note '{}' facts '{}'",
          where.line(), load != nullptr ? static_cast<int>(load->status()) : -1, rig.view->message(),
          rig.view->statusBadge().label->text(), rig.view->noteLabel().text(), rig.view->factsLabel().text()
      );
    }
    TEST_CHECK(done());
    (void)rig.frame(kWidth, kHeight, 1);
  }

  const AnimatedImageView* picture(const Rig& rig) {
    return dynamic_cast<const AnimatedImageView*>(rig.view->content());
  }

  std::string note(const Rig& rig) { return std::string(rig.view->noteLabel().text()); }

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

} // namespace luciole::test::look
