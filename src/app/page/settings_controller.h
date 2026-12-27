#pragma once

#include "config/settings.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace luciole {
  class TextPlaceService;
  class ThumbnailService;
  class ViewPreferenceWriter;
  class VisitService;
} // namespace luciole

struct KeyboardEvent;
class SettingsDialog;
class PageContext;

// Settings: the settings dialog and applying saved preference changes to the page.
class SettingsController final {
public:
  SettingsController(
      PageContext& page, luciole::ViewPreferenceWriter& preferences, luciole::ThumbnailService& thumbnails,
      luciole::VisitService& visits, std::function<void()> clearThumbnails
  );

  // Opens the Settings dialog, or closes it when it is already open.
  void toggle();
  // True while the Settings dialog is shown.
  bool open() const { return m_view != nullptr; }
  // Preferences were saved or reloaded; `error` is empty when that worked.
  void preferencesChanged(const std::string& error);
  // Thumbnail cache state changed: sync on the next frame.
  void markDirty() { m_dirty = true; }
  // Clear Visit History forgets these as well. They outlive this.
  void setTextPlaces(luciole::TextPlaceService& places) { m_places = &places; }
  // The visit service changed. A clear started from the dialog ends once the service is idle, showing its warning.
  void visitsChanged();
  // The last preference load or save error; empty when there is none.
  const std::string& error() const { return m_error; }
  // Frame slot in BrowserPage::prepareFrame().
  void onFrame();
  // Dialog layout hook with the dialog's width: compact navigation on narrow windows.
  void layoutDialog(float width);
  // Keyboard hook for the dialog popup: the Settings shortcut closes it. False lets the dialog handle it.
  bool key(const KeyboardEvent& event);

private:
  void sync();
  // Dialog close: forgets the view.
  void teardown();
  void clearVisits();

  PageContext& m_page;
  luciole::ViewPreferenceWriter& m_preferences;
  luciole::ThumbnailService& m_thumbnails;
  luciole::VisitService& m_visits;
  luciole::TextPlaceService* m_places = nullptr; // none in a window that keeps none
  bool m_clearingVisits = false;
  bool m_clearingPlaces = false; // m_clearingVisits lasts until both are done
  std::string m_placesWarning;
  std::shared_ptr<int> m_alive = std::make_shared<int>(0); // what the places call back checks it
  std::string m_visitWarning;
  std::function<void()> m_clearThumbnails;
  SettingsDialog* m_view = nullptr;
  std::optional<luciole::Settings> m_pending;
  std::string m_error;
  bool m_dirty = false;
};
