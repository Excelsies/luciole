#include "app/workspace_layout.h"
#include "imaging/text_charset.h"
#include "metrics_renderer.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/workbench/column_preview_view.h"
#include "ui/workbench/pane_shell.h"

#include <cmath>
#include <linux/input-event-codes.h>
#include <memory>
#include <print>
#include <string>
#include <vector>

// The encoding row of a text preview, clicked through a real dispatcher. The dropdown's popup is a Wayland surface, so
// a small host stands in for the compositor's: it records what the dropdown asks for and answers with a chosen row.
namespace {
  using luciole::ColumnPreviewEditBar;
  using luciole::ColumnPreviewEncoding;
  using luciole::ColumnPreviewView;

  class PopupHost final : public SelectPopupContext {
  public:
    void openSelectDropdown(const DropdownRequest& request, DropdownCallbacks callbacks) override {
      m_request = request;
      m_callbacks = std::move(callbacks);
      m_open = true;
      ++opened;
    }
    void closeSelectDropdown() override {
      m_open = false;
      if (m_callbacks.onDismiss) {
        m_callbacks.onDismiss(); // the popup tells its dropdown it went
      }
    }
    bool isSelectDropdownOpen() const override { return m_open; }
    void choose(std::size_t index) {
      m_open = false;
      m_callbacks.onSelect(index);
    }
    const DropdownRequest& request() const { return m_request; }
    int opened = 0;

  private:
    DropdownRequest m_request;
    DropdownCallbacks m_callbacks;
    bool m_open = false;
  };

  struct Rig {
    PopupHost popup; // outlives the view, whose dropdowns ask it on their way out
    test::MetricsRenderer renderer;
    std::unique_ptr<ColumnPreviewView> view = std::make_unique<ColumnPreviewView>();
    InputDispatcher dispatcher;
    std::uint32_t serial = 0;
    std::vector<std::string> chosen;

    Rig() {
      view->setPopupContext(&popup);
      dispatcher.setSceneRoot(view.get());
      view->setFile("notes.txt", "Plain text document");
      view->encodingRow().onChosen = [this](const std::string& charset) { chosen.push_back(charset); };
      layout();
    }

    void layout() { view->arrange(renderer, {0, 0, paneWidth, 480}); }

    float paneWidth = 480;

    void click(const Node& node) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(&node, x, y);
      x += node.width() / 2;
      y += node.height() / 2;
      dispatcher.pointerEnter(x, y, ++serial);
      dispatcher.pointerButton(x, y, BTN_LEFT, true, ++serial, 0, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, false, ++serial, 0, false);
      layout();
    }

    void set(const ColumnPreviewEncoding& encoding) {
      view->encodingRow().setEncoding(encoding);
      layout();
    }
  };

  bool shown(const Node& node) {
    // Bounded by the depth of the scene.
    for (const Node* at = &node; at != nullptr; at = at->parent()) {
      if (!at->visible()) {
        return false;
      }
    }
    return node.width() > 0 && node.height() > 0;
  }

  const ColumnPreviewEncoding kWestern{
      .candidates = {"WINDOWS-1252", "ISO-8859-1", "ISO-8859-15"}, .chosen = "WINDOWS-1252"
  };

  void hiddenUntilSet() {
    Rig rig;
    TEST_CHECK(!shown(rig.view->encodingRow()));
    rig.set(kWestern);
    TEST_CHECK(shown(rig.view->encodingRow()));
    rig.set({});
    TEST_CHECK(!shown(rig.view->encodingRow()));
  }

  void listsCandidatesInOrderThenOther() {
    Rig rig;
    rig.set(kWestern);
    auto& select = rig.view->encodingRow().candidateSelect();
    TEST_CHECK(select.selectedText() == "Windows-1252");
    rig.click(select);
    TEST_CHECK(rig.popup.opened == 1);
    const auto& options = rig.popup.request().options;
    TEST_CHECK((options == std::vector<std::string>{"Windows-1252", "ISO-8859-1", "ISO-8859-15", "Other…"}));
    TEST_CHECK(rig.popup.request().selectedIndex == 0);
    TEST_CHECK(!shown(rig.view->encodingRow().otherSelect()));
  }

  void choosingACandidateAsksForIt() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(2);
    TEST_CHECK(rig.chosen == std::vector<std::string>{"ISO-8859-15"});
    // The row keeps what its owner set until the owner sets the new encoding.
    rig.set({.candidates = kWestern.candidates, .chosen = "ISO-8859-15"});
    TEST_CHECK(rig.view->encodingRow().candidateSelect().selectedText() == "ISO-8859-15");
    // Choosing the one in use asks for nothing.
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(2);
    TEST_CHECK(rig.chosen.size() == 1);
  }

  // The index of `name` in the full list, whose first entry returns to the suggested ones.
  std::size_t fullListIndex(std::string_view name) {
    const auto& supported = luciole::supportedCharsets();
    for (std::size_t i = 0; i < supported.size(); ++i) {
      if (supported[i].name == name) {
        return i + 1;
      }
    }
    TEST_CHECK(false);
    return 0;
  }

  // "Other…" puts the full list where the suggested one was, on the same line: the first dropdown goes, the second
  // shows the encoding in use, and its list starts with the way back.
  void otherListsEverySupportedEncoding() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(3); // "Other…"
    TEST_CHECK(rig.chosen.empty());
    rig.layout();
    const auto& row = rig.view->encodingRow();
    auto& other = rig.view->encodingRow().otherSelect();
    TEST_CHECK(row.otherShown() && shown(other) && !shown(row.candidateSelect()));
    TEST_CHECK(other.selectedText() == "Windows-1252");
    rig.click(other);
    const auto& options = rig.popup.request().options;
    const auto& supported = luciole::supportedCharsets();
    TEST_CHECK(options.size() == supported.size() + 1 && options.size() > 30);
    TEST_CHECK(options.front() == "Suggested…");
    for (std::size_t i = 0; i < supported.size(); ++i) {
      TEST_CHECK(options[i + 1] == supported[i].label);
    }
    TEST_CHECK(rig.popup.request().selectedIndex == fullListIndex("WINDOWS-1252"));
    rig.popup.choose(fullListIndex("KOI8-R"));
    TEST_CHECK(rig.chosen == std::vector<std::string>{"KOI8-R"});
    // The owner sets the encoding that was chosen, which is not one of the candidates: the full list stays.
    rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
    TEST_CHECK(row.otherShown() && other.selectedText() == "KOI8-R" && !shown(row.candidateSelect()));
  }

  // "Suggested…" goes back to the short list without asking for anything.
  void suggestedReturnsToTheList() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(3);
    rig.layout();
    rig.click(rig.view->encodingRow().otherSelect());
    rig.popup.choose(0);
    rig.layout();
    const auto& row = rig.view->encodingRow();
    TEST_CHECK(rig.chosen.empty() && !row.otherShown());
    TEST_CHECK(shown(row.candidateSelect()) && !shown(row.otherSelect()));
    TEST_CHECK(row.candidateSelect().selectedText() == "Windows-1252");
  }

  // An encoding picked from the full list that is also a suggested one: once it is the encoding in use the row is back
  // on the short list showing it, because the short list is where an encoding that has a place in it is shown.
  void aSuggestedChoiceFromTheFullListComesBackToTheList() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(3);
    rig.layout();
    rig.click(rig.view->encodingRow().otherSelect());
    rig.popup.choose(fullListIndex("ISO-8859-1"));
    TEST_CHECK(rig.chosen == std::vector<std::string>{"ISO-8859-1"});
    rig.set({.candidates = kWestern.candidates, .chosen = "ISO-8859-1"});
    const auto& row = rig.view->encodingRow();
    TEST_CHECK(!row.otherShown() && shown(row.candidateSelect()) && !shown(row.otherSelect()));
    TEST_CHECK(row.candidateSelect().selectedText() == "ISO-8859-1");
  }

  // The encoding in use is not suggested, so the full list shows; "Suggested…" shows the short list with "Other…"
  // selected, and "Other…" picked again shows the full list again.
  void otherCanBePickedAgainAfterSuggested() {
    Rig rig;
    rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
    const auto& row = rig.view->encodingRow();
    TEST_CHECK(row.otherShown());
    rig.click(rig.view->encodingRow().otherSelect());
    rig.popup.choose(0);
    rig.layout();
    TEST_CHECK(!row.otherShown() && shown(row.candidateSelect()) && !shown(row.otherSelect()));
    TEST_CHECK(row.candidateSelect().selectedText() == "Other…");
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(3);
    rig.layout();
    TEST_CHECK(row.otherShown() && shown(row.otherSelect()) && !shown(row.candidateSelect()));
    TEST_CHECK(row.otherSelect().selectedText() == "KOI8-R");
    TEST_CHECK(rig.chosen.empty());
  }

  // Picking the candidate in use asks for nothing and leaves the short list as it was.
  void theCandidateInUseCanBePickedAgain() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(0);
    rig.layout();
    const auto& row = rig.view->encodingRow();
    TEST_CHECK(rig.chosen.empty() && !row.otherShown() && shown(row.candidateSelect()));
    TEST_CHECK(row.candidateSelect().selectedText() == "Windows-1252");
  }

  // Picking the encoding in use in the full list, when it is also suggested, goes back to the short list.
  void theEncodingInUseFromTheFullListComesBackToTheList() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(3);
    rig.layout();
    rig.click(rig.view->encodingRow().otherSelect());
    rig.popup.choose(fullListIndex("WINDOWS-1252"));
    rig.layout();
    const auto& row = rig.view->encodingRow();
    TEST_CHECK(rig.chosen.empty() && !row.otherShown());
    TEST_CHECK(shown(row.candidateSelect()) && !shown(row.otherSelect()));
    TEST_CHECK(row.candidateSelect().selectedText() == "Windows-1252");
  }

  // The list opens on the encoding in use, which the popup scrolls into view: a suggested one has its own place in the
  // short list, and one that is not suggested has its place in the full list.
  void listOpensOnTheCurrentChoice() {
    Rig rig;
    rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
    rig.click(rig.view->encodingRow().otherSelect());
    TEST_CHECK(rig.popup.request().selectedIndex == fullListIndex("KOI8-R"));
    rig.popup.closeSelectDropdown();
    rig.set({.candidates = kWestern.candidates, .chosen = "ISO-8859-1"});
    rig.click(rig.view->encodingRow().candidateSelect());
    TEST_CHECK(rig.popup.request().selectedIndex == 1);
  }

  void utf8OnlyStillOffersOther() {
    Rig rig;
    rig.set({.candidates = {"UTF-8"}, .chosen = "UTF-8"});
    auto& select = rig.view->encodingRow().candidateSelect();
    TEST_CHECK(select.selectedText() == "UTF-8");
    rig.click(select);
    TEST_CHECK((rig.popup.request().options == std::vector<std::string>{"UTF-8", "Other…"}));
  }

  // An open list belongs to the options it was opened with: new options close it, so a click on the old list
  // cannot pick from the new one.
  void changingTheEncodingClosesTheOpenList() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    TEST_CHECK(rig.popup.isSelectDropdownOpen());
    rig.set({.candidates = {"UTF-8"}, .chosen = "UTF-8"});
    TEST_CHECK(!rig.popup.isSelectDropdownOpen());
    rig.click(rig.view->encodingRow().candidateSelect());
    TEST_CHECK(rig.popup.isSelectDropdownOpen());
    rig.view->setFile("next.txt", "Plain text document");
    TEST_CHECK(!rig.popup.isSelectDropdownOpen());
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.set(kWestern); // the same encoding again changes nothing
    TEST_CHECK(rig.popup.isSelectDropdownOpen());
  }

  void endsWithTheFileAndWhileEditing() {
    Rig rig;
    rig.set(kWestern);
    rig.view->setEditBar({.shown = true, .editing = true, .saveAvailable = true});
    rig.layout();
    TEST_CHECK(!shown(rig.view->encodingRow()));
    rig.view->setEditBar({.shown = true});
    rig.layout();
    TEST_CHECK(shown(rig.view->encodingRow()));
    rig.view->setFile("other.txt", "Plain text document");
    rig.layout();
    TEST_CHECK(!shown(rig.view->encodingRow()));
  }

  void sizedLikeTheButtonsNextToIt() {
    Rig rig;
    rig.set(kWestern);
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    for (const float size : {12.0F, 18.0F}) {
      rig.view->setTextSize(size);
      rig.layout();
      const auto& row = rig.view->encodingRow();
      TEST_CHECK(std::abs(row.candidateSelect().height() - rig.view->enableEditingButton().height()) < 0.5F);
      TEST_CHECK(
          std::abs(row.otherSelect().height() - rig.view->enableEditingButton().height()) < 0.5F
          || !shown(row.otherSelect())
      );
    }
  }

  // The row is one line in every state and ends inside the pane, whatever its width: the narrowest the preview takes
  // is 208 px, the Workbench's own is 265 px at 1400x900, and at 1150x800 and 1000x700 the preview has the same
  // width or the narrowest. Either dropdown is on that line, the other is gone, and the row is as high as one of them.
  void staysOnOneLineInsideThePane() {
    for (const float paneWidth : {208.0F, 265.0F, 400.0F}) {
      for (const float textSize : {0.0F, 18.0F}) {
        if (textSize > 0 && paneWidth < 265) {
          continue; // a zoom that leaves the label and a dropdown wider than the narrowest pane is not asked for
        }
        Rig rig;
        rig.paneWidth = paneWidth;
        if (textSize > 0) {
          rig.view->setTextSize(textSize);
        }
        rig.view->setEditBar({.shown = true, .enableAvailable = true});
        auto& row = rig.view->encodingRow();
        float suggestedHeight = 0;
        for (const bool other : {false, true}) {
          rig.set(other ? ColumnPreviewEncoding{.candidates = kWestern.candidates, .chosen = "KOI8-R"} : kWestern);
          const Select& dropdown = other ? row.otherSelect() : row.candidateSelect();
          const Select& gone = other ? row.candidateSelect() : row.otherSelect();
          TEST_CHECK(shown(dropdown) && !shown(gone));
          float rowX = 0;
          float rowY = 0;
          float x = 0;
          float y = 0;
          float labelX = 0;
          float labelY = 0;
          Node::absolutePosition(&row, rowX, rowY);
          Node::absolutePosition(&dropdown, x, y);
          Node::absolutePosition(&row.label(), labelX, labelY);
          // One line: the label and the dropdown start at the same height, and the row is the dropdown's height.
          TEST_CHECK(std::abs((y + dropdown.height() / 2) - (labelY + row.label().height() / 2)) < 1.0F);
          TEST_CHECK(row.height() <= dropdown.height() + 0.5F);
          TEST_CHECK(x >= 0 && x + dropdown.width() <= paneWidth + 0.5F);
          TEST_CHECK(labelX >= 0 && labelX + row.label().width() <= x + 0.5F);
          suggestedHeight = other ? suggestedHeight : row.height();
          TEST_CHECK(std::abs(row.height() - suggestedHeight) < 0.5F);
          // The buttons under the row stay clear of it.
          float buttonX = 0;
          float buttonY = 0;
          Node::absolutePosition(&rig.view->enableEditingButton(), buttonX, buttonY);
          TEST_CHECK(buttonY >= rowY + row.height() - 0.5F);
        }
      }
    }
  }

  struct Pane {
    const char* window;
    float width;
    float height;
  };

  // The room a preview has in the three window sizes: docked at 1400x900 beside the columns, 265 px wide under the
  // window's tab strip and toolbar, and in the place of Jump ahead in the left column at 1150x800 and 1000x700 (the
  // view is the window less the sidebar's 218 px and the strip and toolbar).
  std::vector<Pane> panes(test::MetricsRenderer& renderer) {
    std::vector<Pane> out{{"1400x900", 265.0F, 900.0F - kTabStripHeight - kNavigationToolbarHeight}};
    for (const auto& [width, height] : {std::pair{1150.0F, 800.0F}, std::pair{1000.0F, 700.0F}}) {
      luciole::PaneShell shell;
      auto* jump = shell.setContent(luciole::PaneRegion::Jump, std::make_unique<Flex>());
      shell.arrange(renderer, {0, 0, width - 218.0F, height - kTabStripHeight - kNavigationToolbarHeight});
      out.push_back({width == 1150.0F ? "1150x800" : "1000x700", jump->width(), jump->height()});
    }
    return out;
  }

  // The height the text area gets under the header, the facts and the edit bar, for a file that offers editing.
  float textAreaHeight(const Pane& pane, int dropdowns) {
    Rig rig;
    rig.paneWidth = pane.width;
    rig.view->setContent(std::make_unique<Flex>());
    rig.view->setEditBar({.shown = true, .enableAvailable = true});
    if (dropdowns == 1) {
      rig.set(kWestern);
    } else if (dropdowns == 2) {
      rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
    }
    rig.view->arrange(rig.renderer, {0, 0, pane.width, pane.height});
    return rig.view->content()->height();
  }

  // The text area loses no more than the row's own height to the encoding line, in either state, in each window size.
  void textAreaLosesOneLineAtMost() {
    test::MetricsRenderer renderer;
    for (const auto& pane : panes(renderer)) {
      const float without = textAreaHeight(pane, 0);
      const float one = textAreaHeight(pane, 1);
      const float two = textAreaHeight(pane, 2);
      std::println(
          "{} pane {}x{}: text area {} without the row, {} with the suggested list, {} with the full list", pane.window,
          pane.width, pane.height, without, one, two
      );
      TEST_CHECK(std::abs(one - two) < 0.5F);
      TEST_CHECK(without - one <= 2.0F * Style::controlHeightSm);
    }
  }
} // namespace

int main() {
  hiddenUntilSet();
  listsCandidatesInOrderThenOther();
  choosingACandidateAsksForIt();
  otherListsEverySupportedEncoding();
  listOpensOnTheCurrentChoice();
  utf8OnlyStillOffersOther();
  changingTheEncodingClosesTheOpenList();
  endsWithTheFileAndWhileEditing();
  sizedLikeTheButtonsNextToIt();
  staysOnOneLineInsideThePane();
  textAreaLosesOneLineAtMost();
  suggestedReturnsToTheList();
  aSuggestedChoiceFromTheFullListComesBackToTheList();
  otherCanBePickedAgainAfterSuggested();
  theCandidateInUseCanBePickedAgain();
  theEncodingInUseFromTheFullListComesBackToTheList();
  return 0;
}
