#include "app/page/uses_dialog.h"

#include "fs/filename.h"
#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/place_list.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/style.h"

#include <algorithm>
#include <format>
#include <utility>

namespace luciole {
  namespace {
    constexpr std::size_t kRows = 16;
    constexpr std::size_t kMostTextBytes = 300; // of a line, which the row cuts at its width anyway

    // Whether a use in another file declares the name for this one: no plain use, no import and no parameter.
    bool declares(const incant::Place& place) {
      using enum incant::PlaceKind;
      return place.kind != Use && place.kind != Import && place.kind != Parameter;
    }
  } // namespace

  std::string shortened(std::string text) {
    if (text.size() > kMostTextBytes) {
      auto end = kMostTextBytes;
      while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
      }
      text.resize(end);
      text.shrink_to_fit();
    }
    return text;
  }

  UsesDialog::UsesDialog(
      const Location& file, incant::Places own, std::optional<std::filesystem::path> program, Hooks hooks
  )
      : m_hooks(std::move(hooks)), m_declares(own.of == incant::PlacesOf::Declarations) {
    auto list = std::make_unique<PlaceList>("", kRows);
    m_list = list.get();
    // As high as it can get, so the dialog does not grow while results come in.
    const auto size = list->sizeWithin(PlaceList::kWidth, 1000);
    list->setSize(size.width, size.height);
    list->onChosen = [this](std::size_t index) {
      const auto target = m_targets.at(index);
      m_hooks.chosen(target.file, target.position);
    };
    m_root = ui::column(
        {.align = FlexAlign::Stretch},
        dialogHeader(
            m_declares ? i18n::tr("editing.declaration.title", "name", own.name)
                       : i18n::tr("editing.uses.title", "name", own.name),
            "search", m_hooks.close
        ),
        std::move(list)
    );
    applyDialogStyle(*m_root);
    const auto path = file.nativePath();
    if (!own.places.empty()) {
      add(file, path ? std::filesystem::path(*path).filename().native() : file.uri(), own.places);
    }
    if (program && path) {
      m_search = std::make_unique<ProjectUses>(
          std::move(*program), std::move(own.name), std::filesystem::path(*path),
          [this, listed = !own.places.empty()](const ProjectUses::Found& found) {
            if (listed && m_files == 1) {
              m_list->rename(
                  0, filenameDisplayText(m_search->ownName())
              ); // told apart from a file of that name in another folder
            }
            add(Location::fromPath(found.file.native()), found.name, found.places);
            say(i18n::tr("editing.uses.searching"));
            m_hooks.changed();
          },
          [this](const ProjectUses::End& end) { ended(end); }
      );
    }
    say(m_search ? i18n::tr("editing.uses.searching") : std::string());
  }

  UsesDialog::~UsesDialog() = default;

  std::unique_ptr<Flex> UsesDialog::takeRoot() { return std::move(m_root); }

  InputArea& UsesDialog::focusArea() const { return m_list->takeKeys(); }

  void UsesDialog::add(const Location& file, const std::string& name, std::vector<incant::Place> places) {
    if (m_declares) {
      std::erase_if(places, [](const auto& place) { return !declares(place); });
      if (places.empty()) {
        return;
      }
    }
    std::vector<PlaceList::Item> items;
    items.reserve(places.size() + 1);
    items.push_back({.where = {}, .text = filenameDisplayText(name), .heading = true});
    m_targets.push_back({.file = file, .position = 0});
    for (const auto& place : places) {
      items.push_back({.where = std::to_string(place.line + 1), .text = shortened(place.text)});
      m_targets.push_back({.file = file, .position = place.start});
    }
    m_uses += places.size();
    ++m_files;
    m_list->append(std::move(items));
  }

  void UsesDialog::say(const std::string& remark) {
    auto status = m_declares ? i18n::tr("editing.declaration.found", "count", m_uses)
                             : i18n::tr("editing.uses.found", "uses", m_uses, "files", m_files);
    if (!remark.empty()) {
      status += std::format(" · {}", remark);
    }
    m_list->setTitle(status);
  }

  void UsesDialog::ended(const ProjectUses::End& end) {
    m_search.reset();
    if (m_declares && m_uses == 1 && end.failure.empty() && !end.cut) {
      const auto chosen = m_hooks.chosen; // which may destroy this
      const auto target = m_targets.back();
      chosen(target.file, target.position);
      return;
    }
    if (!end.failure.empty()) {
      say(i18n::tr("editing.uses.failed", "reason", end.failure));
    } else if (end.cut) {
      say(i18n::tr("editing.uses.cut"));
    } else if (end.by == ListedBy::FailedGit) {
      say(i18n::tr("editing.uses.git-failed"));
    } else if (end.leftOutCount > 0) {
      say(i18n::tr("editing.uses.left-out", "count", end.leftOutCount));
    } else if (m_declares && m_uses == 0) {
      m_list->setTitle(i18n::tr("editing.declaration.none"));
    } else {
      say({});
    }
    m_hooks.changed();
  }
} // namespace luciole
