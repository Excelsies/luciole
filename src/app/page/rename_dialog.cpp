#include "app/page/rename_dialog.h"

#include "app/page/project_files.h"
#include "app/page/uses_dialog.h"
#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/place_list.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/style.h"

#include <algorithm>
#include <format>
#include <glib.h>
#include <utility>

namespace luciole {
  namespace {
    using Check = PlaceList::Check;
    constexpr std::size_t kRows = 14;
    constexpr int kNoteLines = 4;
    constexpr std::size_t kLongestName = 1000; // in bytes, as the engine's longest

    Check checkOf(std::size_t chosen, std::size_t all) {
      return chosen == 0 ? Check::Off : chosen == all ? Check::On : Check::Some;
    }
  } // namespace

  bool namesSomething(std::string_view name) {
    if (name.empty() || name.size() > kLongestName || g_utf8_validate_len(name.data(), name.size(), nullptr) == FALSE) {
      return false;
    }
    const char* const end = name.data() + name.size();
    for (const char* at = name.data(); at < end; at = g_utf8_next_char(at)) {
      const auto character = g_utf8_get_char(at);
      if (g_unichar_isspace(character) != FALSE || g_unichar_isgraph(character) == FALSE) {
        return false;
      }
    }
    return true;
  }

  RenameDialog::RenameDialog(
      const Location& file, incant::Places own, std::optional<std::filesystem::path> program, Hooks hooks
  )
      : m_hooks(std::move(hooks)), m_name(own.name) {
    auto list = std::make_unique<PlaceList>("", kRows);
    m_list = list.get();
    // As high as it can get, so the dialog does not grow while results come in.
    const auto size = list->sizeWithin(PlaceList::kWidth, 1000);
    list->setSize(size.width, size.height);
    list->onToggled = [this](std::size_t index) { toggle(index); };
    m_root = ui::column(
        {.align = FlexAlign::Stretch},
        dialogHeader(i18n::tr("editing.rename.title", "name", own.name), "pencil", m_hooks.close),
        ui::input(
            {.out = &m_field,
             .value = own.name,
             .placeholder = i18n::tr("editing.rename.field"),
             .onChange = [this](const std::string&) { refresh(); },
             .onSubmit = [this](const std::string&) { start(); }}
        ),
        ui::label(
            {.out = &m_note,
             .text = i18n::tr("editing.rename.note"),
             .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
             .maxLines = kNoteLines}
        ),
        std::move(list),
        ui::row(
            {.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm},
            ui::button({.out = &m_cancel, .text = i18n::tr("common.cancel"), .onClick = m_hooks.close}),
            ui::button(
                {.out = &m_rename,
                 .text = i18n::tr("editing.rename.start"),
                 .variant = ButtonVariant::Primary,
                 .onClick = [this] { start(); }}
            )
        )
    );
    applyDialogStyle(*m_root);
    m_field->selectAll();
    const auto native = file.nativePath();
    const std::filesystem::path path = native ? std::filesystem::path(*native) : std::filesystem::path();
    add(native ? path.filename().native() : file.uri(), std::nullopt, own.places);
    if (program && native) {
      m_search = std::make_unique<ProjectUses>(
          std::move(*program), std::move(own.name), path,
          [this](const ProjectUses::Found& found) {
            m_folder = m_search->root();
            add(found.name, found.identity, found.places);
            refresh();
            m_hooks.changed();
          },
          [this](const ProjectUses::End& end) { searched(end); }
      );
      m_remark = i18n::tr("editing.uses.searching");
    }
    refresh();
  }

  RenameDialog::~RenameDialog() = default;

  std::unique_ptr<Flex> RenameDialog::takeRoot() { return std::move(m_root); }

  void RenameDialog::add(
      std::string name, std::optional<UserFileIdentity> identity, const std::vector<incant::Place>& places
  ) {
    if (places.empty()) {
      return;
    }
    if (places.size() >= kMostInFile) {
      ++m_leftOut;
      m_told.push_back({.name = std::move(name), .changed = false, .remark = i18n::tr("editing.rename.too-many")});
      return;
    }
    std::vector<PlaceList::Item> items;
    items.reserve(places.size() + 1);
    items.push_back({.where = {}, .text = name, .heading = true, .check = Check::On});
    m_lines.push_back({.file = m_files.size(), .start = 0, .heading = true});
    for (const auto& place : places) {
      items.push_back({.where = std::to_string(place.line + 1), .text = shortened(place.text), .check = Check::On});
      m_lines.push_back({.file = m_files.size(), .start = place.start, .heading = false});
    }
    m_files.push_back(
        {.name = std::move(name),
         .identity = identity,
         .first = m_lines.size() - places.size() - 1,
         .places = places.size(),
         .chosen = places.size()}
    );
    m_places += places.size();
    m_chosen += places.size();
    m_list->append(std::move(items));
  }

  void RenameDialog::toggle(std::size_t index) {
    if (m_started) {
      return;
    }
    const auto line = m_lines.at(index);
    auto& file = m_files[line.file];
    const bool on = line.heading ? file.chosen < file.places : m_list->item(index).check == Check::Off;
    const auto before = file.chosen;
    if (line.heading) {
      m_list->check(index + 1, file.places, on ? Check::On : Check::Off);
      file.chosen = on ? file.places : 0;
    } else {
      m_list->check(index, 1, on ? Check::On : Check::Off);
      file.chosen = on ? file.chosen + 1 : file.chosen - 1;
    }
    m_chosen = m_chosen - before + file.chosen;
    m_list->check(file.first, 1, checkOf(file.chosen, file.places));
    refresh();
    m_hooks.changed();
  }

  void RenameDialog::searched(const ProjectUses::End& end) {
    m_search.reset();
    if (!end.failure.empty()) {
      m_remark = i18n::tr("editing.uses.failed", "reason", end.failure);
    } else if (end.cut) {
      m_remark = i18n::tr("editing.uses.cut");
    } else if (end.tooLarge > 0) {
      m_remark = i18n::tr("editing.uses.too-large", "count", end.tooLarge);
    } else {
      m_remark.clear();
    }
    refresh();
    m_hooks.changed();
  }

  void RenameDialog::refresh() {
    if (m_started) {
      return;
    }
    const auto files = std::ranges::count_if(m_files, [](const File& file) { return file.chosen > 0; });
    auto status = i18n::tr("editing.rename.chosen", "chosen", m_chosen, "places", m_places, "files", files);
    if (m_leftOut > 0) {
      status += std::format(" · {}", i18n::tr("editing.rename.left-out", "count", m_leftOut));
    }
    if (!m_remark.empty()) {
      status += std::format(" · {}", m_remark);
    }
    m_list->setTitle(status);
    const bool named = namesSomething(m_field->value());
    m_field->setInvalid(!named && !m_field->value().empty());
    m_rename->setEnabled(named && m_field->value() != m_name && m_chosen > 0 && !m_search);
  }

  void RenameDialog::start() {
    if (m_started || !m_rename->enabled()) {
      return; // the list has not all places yet, or there is nothing to do
    }
    m_started = true;
    RenameChoice choice{.to = m_field->value(), .own = {}, .root = m_folder, .files = {}};
    for (const auto& file : m_files) {
      if (file.chosen == 0) {
        continue;
      }
      std::vector<std::uint32_t> starts;
      starts.reserve(file.chosen);
      for (auto at = file.first + 1; at <= file.first + file.places; ++at) {
        if (m_list->item(at).check == Check::On) {
          starts.push_back(m_lines[at].start);
        }
      }
      ++m_wanted;
      if (file.identity) {
        choice.files.push_back({.name = file.name, .identity = *file.identity, .starts = std::move(starts)});
      } else {
        choice.own = std::move(starts);
      }
    }
    m_lines = {};
    m_files = {};
    m_list->clear();
    m_list->setTitle(i18n::tr("editing.rename.running", "done", 0, "files", m_wanted));
    m_field->setEnabled(false);
    m_rename->setEnabled(false);
    m_cancel->setText(i18n::tr("editing.rename.stop"));
    m_hooks.focus(m_list->takeKeys());
    m_hooks.changed();
    const auto start = m_hooks.start; // which may tell at once
    start(std::move(choice));
  }

  void RenameDialog::tell(const ProjectRename::Told& told) {
    m_told.push_back(told);
    m_list->setTitle(i18n::tr("editing.rename.running", "done", m_told.size() - m_leftOut, "files", m_wanted));
    m_hooks.changed();
  }

  void RenameDialog::ended() {
    // What was not changed comes first, each file with the reason.
    std::vector<PlaceList::Item> items;
    items.reserve((m_told.size() * 2) + 1);
    std::size_t changed = 0;
    for (const auto& file : m_told) {
      if (!file.changed) {
        items.push_back({.where = {}, .text = file.name, .heading = true});
        items.push_back({.where = {}, .text = file.remark});
      }
    }
    for (const auto& file : m_told) {
      if (file.changed) {
        if (changed++ == 0) {
          items.push_back({.where = {}, .text = i18n::tr("editing.rename.changed-files"), .heading = true});
        }
        items.push_back(
            {.where = {}, .text = file.remark.empty() ? file.name : std::format("{} · {}", file.name, file.remark)}
        );
      }
    }
    m_list->append(std::move(items));
    auto status = i18n::tr("editing.rename.ended", "changed", changed, "unchanged", m_told.size() - changed);
    if (!m_remark.empty()) {
      status += std::format(" · {}", m_remark); // files that were not searched are not in the list
    }
    m_list->setTitle(status);
    m_cancel->setText(i18n::tr("common.close"));
    m_hooks.changed();
  }
} // namespace luciole
