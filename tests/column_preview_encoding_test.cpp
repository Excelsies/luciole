#include "imaging/text_charset.h"
#include "metrics_renderer.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/workbench/column_preview_view.h"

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

    void set(ColumnPreviewEncoding encoding) {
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

  void otherListsEverySupportedEncoding() {
    Rig rig;
    rig.set(kWestern);
    rig.click(rig.view->encodingRow().candidateSelect());
    rig.popup.choose(3); // "Other…"
    TEST_CHECK(rig.chosen.empty());
    rig.layout();
    TEST_CHECK(rig.view->encodingRow().otherShown());
    auto& other = rig.view->encodingRow().otherSelect();
    TEST_CHECK(shown(other));
    TEST_CHECK(rig.view->encodingRow().candidateSelect().selectedText() == "Other…");
    rig.click(other);
    const auto& options = rig.popup.request().options;
    const auto& supported = luciole::supportedCharsets();
    TEST_CHECK(options.size() == supported.size() && options.size() > 30);
    std::size_t koi8 = options.size();
    for (std::size_t i = 0; i < options.size(); ++i) {
      TEST_CHECK(options[i] == supported[i].label);
      if (supported[i].name == "KOI8-R") {
        koi8 = i;
      }
    }
    TEST_CHECK(koi8 < options.size());
    rig.popup.choose(koi8);
    TEST_CHECK(rig.chosen == std::vector<std::string>{"KOI8-R"});
    // The owner sets the encoding that was chosen, which is not one of the candidates: the second dropdown stays.
    rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
    TEST_CHECK(rig.view->encodingRow().otherShown() && other.selectedText() == "KOI8-R");
    TEST_CHECK(rig.view->encodingRow().candidateSelect().selectedText() == "Other…");
  }

  // The list opens on the encoding in use, which the popup scrolls into view: for one that is not a candidate that is
  // "Other…", the last entry, and for a candidate its own place.
  void listOpensOnTheCurrentChoice() {
    Rig rig;
    rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
    rig.click(rig.view->encodingRow().candidateSelect());
    TEST_CHECK(rig.popup.request().selectedIndex == kWestern.candidates.size());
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

  // The row's parts end inside the pane, whatever its width: the narrowest the preview takes is 208 px, the Workbench's
  // own is 265 px at 1400x900, and at 1150x800 and 1000x700 the docked preview has the same width or the narrowest.
  // With "Other…" chosen both dropdowns show; the second goes on a line of its own when the first does not leave
  // room.
  void staysInsideThePane() {
    for (const float paneWidth : {208.0F, 265.0F, 400.0F}) {
      for (const float textSize : {0.0F, 18.0F}) {
        if (textSize > 0 && paneWidth < 265) {
          continue; // a zoom that leaves one dropdown wider than the narrowest pane is not asked for
        }
        Rig rig;
        rig.paneWidth = paneWidth;
        if (textSize > 0) {
          rig.view->setTextSize(textSize);
        }
        rig.set(kWestern);
        auto& row = rig.view->encodingRow();
        const float oneLine = row.height(); // the first dropdown alone, which may sit under the label in a narrow pane
        rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
        TEST_CHECK(row.otherShown() && shown(row.otherSelect()));
        for (const Node* part :
             {static_cast<const Node*>(&row.label()), static_cast<const Node*>(&row.candidateSelect()),
              static_cast<const Node*>(&row.otherSelect())}) {
          float x = 0;
          float y = 0;
          Node::absolutePosition(part, x, y);
          TEST_CHECK(x >= 0);
          TEST_CHECK(x + part->width() <= paneWidth + 0.5F);
        }
        // Where the two dropdowns do not fit side by side the second is below the first, and the row's own height holds
        // both: the buttons under it stay clear.
        rig.view->setEditBar({.shown = true, .enableAvailable = true});
        rig.layout();
        float firstX = 0;
        float firstY = 0;
        float otherX = 0;
        float otherY = 0;
        float buttonX = 0;
        float buttonY = 0;
        Node::absolutePosition(&row.candidateSelect(), firstX, firstY);
        Node::absolutePosition(&row.otherSelect(), otherX, otherY);
        Node::absolutePosition(&rig.view->enableEditingButton(), buttonX, buttonY);
        if (paneWidth <= 265.0F) {
          TEST_CHECK(otherY >= firstY + row.candidateSelect().height() - 0.5F);
        }
        TEST_CHECK(buttonY >= otherY + row.otherSelect().height() - 0.5F);
        // Hiding the second dropdown again brings the row back to one line.
        rig.set(kWestern);
        TEST_CHECK(!shown(row.otherSelect()));
        TEST_CHECK(std::abs(row.height() - oneLine) < 0.5F);
        rig.set({.candidates = kWestern.candidates, .chosen = "KOI8-R"});
        // The second dropdown shows its whole label: it keeps its own width.
        TEST_CHECK(row.otherSelect().width() >= 12 * (textSize > 0 ? textSize : 12.0F));
      }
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
  staysInsideThePane();
  return 0;
}
