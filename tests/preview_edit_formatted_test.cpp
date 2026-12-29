#include "app/page/preview_edit_engine.h"
#include "editing/link_address.h"
#include "incant/engine_path.h"
#include "mail_uri_form.h"
#include "preview_edit_rig.h"
#include "ui/controls/drop_later.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/markdown_view.h"

#include <csignal>
#include <format>
#include <print>

// The switch between a Markdown file's text and how it reads, in the column preview's editor.
namespace {
  using namespace luciole;
  using namespace luciole::test::edit;

  std::filesystem::path program() { return incant::findEngine(incant::EnginePlaces::fromProcess()).value(); }

  std::string paragraphs(int count) {
    std::string text;
    for (int i = 0; i < count; ++i) {
      text += std::format("Paragraph {}.\n\n", i);
    }
    return text;
  }

  struct FormattedRig : Rig {
    FormattedRig(const Files& files, ::test::SceneCapture& capture) : Rig(files, capture, files.folder) {
      editor->setUsesEngine(true);
    }
    EngineEditorView* source() const { return viewIn<EngineEditorView>(slot().content()); }
    MarkdownView* formatted() const { return viewIn<MarkdownView>(slot().content()); }

    void settle() {
      frames([this] {
        return source() != nullptr && source()->settled() && (formatted() == nullptr || formatted()->settled());
      });
    }
    void edit(std::string_view name) {
      visit(name);
      TEST_CHECK(bar().enableAvailable && !slot().formattedButton().visible());
      click(slot().enableEditingButton());
      settle();
    }
    void press() {
      click(slot().formattedButton());
      settle();
    }
  };

  void switches(::test::SceneCapture& capture) {
    const Files files;
    const auto text = paragraphs(300) + "[mail](mailto:keeper@example.org)\n";
    files.write("notes.md", text);
    FormattedRig rig(files, capture);
    rig.edit("notes.md");
    TEST_CHECK(rig.bar().formatted == false && rig.slot().formattedButton().visible() && rig.formatted() == nullptr);
    rig.type("A");
    rig.settle();
    rig.source()->scrollToLine(100);
    rig.settle();
    rig.press();
    auto* const view = rig.formatted();
    TEST_CHECK(view != nullptr && rig.bar().formatted == true && !rig.source()->visible() && view->visible());
    TEST_CHECK(rig.editor->textFocused() && view->topLine() >= 99 && view->topLine() <= 101);
    TEST_CHECK(view->width() > 100 && view->height() > 100);
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-formatted.png");

    // Keys do not edit, and Save saves what was typed before.
    rig.type("B");
    TEST_CHECK(rig.bar().unsaved && files.read("notes.md") == text);
    rig.saveKeys();
    TEST_CHECK(files.read("notes.md") == "A" + text && !rig.editor->unsaved());

    // Back at the place it was left at, with the caret as it was.
    TEST_CHECK(rig.key(XKB_KEY_Escape));
    rig.settle();
    TEST_CHECK(rig.formatted() == nullptr && rig.bar().formatted == false && rig.bar().editing);
    TEST_CHECK(rig.source()->visible() && rig.source()->topLine() == 100 && rig.editor->textFocused());
    TEST_CHECK(rig.key('M', KeyMod::Ctrl | KeyMod::Shift));
    rig.settle();
    TEST_CHECK(rig.formatted() != nullptr && rig.key(XKB_KEY_End));
    rig.settle();

    // A click on a link opens the address as it is, whatever GIO makes of it.
    luciole::test::writeMailAsGvfsDoes();
    const auto place = [&] -> std::optional<std::pair<float, float>> {
      auto& shown = *rig.formatted();
      for (float y = 1; y < shown.height(); y += 3) {
        for (float x = 1; x < shown.width(); x += 3) {
          if (shown.linkAt(x, y)) {
            return std::pair{x, y};
          }
        }
      }
      return std::nullopt;
    }();
    TEST_CHECK(place.has_value() && rig.links.empty());
    float x = 0;
    float y = 0;
    Node::absolutePosition(rig.formatted(), x, y);
    x += place->first;
    y += place->second;
    rig.dispatcher.pointerEnter(x, y, ++rig.serial);
    (void)rig.dispatcher.pointerButton(x, y, BTN_LEFT, true, ++rig.serial, 0, false);
    (void)rig.dispatcher.pointerButton(x, y, BTN_LEFT, false, ++rig.serial, 0, false);
    TEST_CHECK(rig.links == std::vector<std::string>{"mailto:keeper@example.org"} && rig.editor->textFocused());

    // Scrolled there, the text opens at the same place, and takes the keys again.
    rig.press();
    TEST_CHECK(rig.formatted() == nullptr && rig.source()->topLine() > 500);
    rig.type("C");
    rig.saveKeys();
    TEST_CHECK(files.read("notes.md") == "AC" + text);
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(!rig.bar().formatted && !rig.slot().formattedButton().visible() && rig.source() == nullptr);
  }

  // The place goes from one view to the other also where the lines of the text are broken.
  void keepsThePlaceInWrappedText(::test::SceneCapture& capture) {
    const Files files;
    std::string text;
    for (int i = 0; i < 200; ++i) {
      text += std::format("## Part {}\n\n", i);
      for (int word = 0; word < 60; ++word) {
        text += std::format("word{} ", word);
      }
      text += "\n\n";
    }
    files.write("long.md", text);
    FormattedRig rig(files, capture);
    rig.editor->setWraps(true, false);
    rig.edit("long.md");
    TEST_CHECK(rig.source()->wrapped());
    TEST_CHECK(!rig.source()->mayWrap() || rig.source()->maxScrollX() == 0);
    for (const std::uint32_t line : {400U, 200U, 640U}) {
      rig.source()->scrollToLine(line);
      rig.settle();
      TEST_CHECK(rig.source()->topLine() == line);
      rig.press();
      TEST_CHECK(rig.formatted() != nullptr && rig.formatted()->topLine() == line);
      rig.press();
      TEST_CHECK(rig.formatted() == nullptr && rig.source()->topLine() == line);
    }
  }

  // Inside a paragraph of many rows the place is kept to about a row, both ways.
  void keepsThePlaceInALongParagraph(::test::SceneCapture& capture) {
    for (const int words : {550, 8000}) {
      const Files files;
      std::string text = "# Start\n\n";
      for (int word = 0; word < words; ++word) {
        text += std::format("w{:05} ", word);
      }
      text += "\n\n# After\n\n" + paragraphs(100);
      files.write("long.md", text);
      FormattedRig rig(files, capture);
      rig.editor->setWraps(true, false);
      rig.edit("long.md");
      TEST_CHECK(rig.source()->wrapped());
      const auto at = [&](std::uint32_t line) {
        rig.source()->scrollToLine(line);
        rig.settle();
        return rig.source()->scrollY();
      };
      const double start = at(2);
      const double row = rig.source()->cellRect(2, 0).value().height;
      const double high = at(3) - start;
      TEST_CHECK(high > 40 * row);
      // How far into the paragraph the top of the formatted view is, as a share of it.
      const auto shown = [&] {
        const auto top = rig.formatted()->topLine();
        return top.line + top.part - 2;
      };
      rig.source()->scrollTo(0, start + (0.6 * high));
      rig.settle();
      const double share = (rig.source()->scrollY() - start) / high;
      rig.press();
      TEST_CHECK(rig.formatted() != nullptr);
      std::println("{} words: source {:.4f}, formatted {:.4f}", words, share, shown());
      TEST_CHECK(std::abs(shown() - share) * high < 2 * row);
      rig.formatted()->scrollBy(-200);
      rig.settle();
      const double moved = shown();
      TEST_CHECK(moved < share - (2 * row / high) && moved > 0);
      rig.press();
      const double back = (rig.source()->scrollY() - start) / high;
      std::println("{} words: formatted {:.4f}, source {:.4f}", words, moved, back);
      TEST_CHECK(std::abs(back - moved) * high < 2 * row);
    }
  }

  // The page makes a location of the address, which throws for one that is none and must not change the others.
  void givesAddressesThePageTakes() {
    for (const std::string address :
         {"https://example.org/a?b=c&d=%20#e", "http://example.org", "https://[::1]:8080/", "mailto:a@b.org",
          "https://example.org/\xC3\xBC", "https://a.org/[x]|^`{}\"<>\\"}) {
      const auto opened = editing::openableAddress(address);
      if (opened) {
        TEST_CHECK(Location::fromUri(*opened).uri() == *opened);
      } else {
        std::println("not opened: {}", address);
      }
    }
    TEST_CHECK(
        editing::openableAddress("mailto:a@b.org") && editing::openableAddress("https://example.org/a?b=c&d=%20#e")
    );
  }

  // A node that does something when it goes.
  struct LastWords final : Node {
    std::function<void()> said;
    ~LastWords() override { said(); }
  };

  // What still waits to run when the application ends goes without running, with what that leaves waiting in turn.
  void discardsWhatStillWaits() {
    int gone = 0;
    bool ran = false;
    {
      const DiscardDeferredCalls discarded;
      auto outer = std::make_unique<LastWords>();
      outer->said = [&] {
        ++gone;
        auto inner = std::make_unique<LastWords>();
        inner->said = [&] { ++gone; };
        dropLater(std::move(inner));
      };
      dropLater(std::move(outer));
      DeferredCall::callLater([&ran] { ran = true; });
      TEST_CHECK(gone == 0);
    }
    TEST_CHECK(gone == 2 && !ran && DeferredCall::takePending().empty());
  }

  // What the file holds now shows in the formatted view as well, and the view goes when the file does.
  void followsTheFile(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.md", "one\n");
    FormattedRig rig(files, capture);
    rig.edit("a.md");
    rig.press();
    TEST_CHECK(rig.formatted()->itemCount() == 1);
    files.write("a.md", "one\n\ntwo\n\nthree\n");
    rig.frames([&] { return rig.formatted()->settled() && rig.formatted()->itemCount() == 3; });
    TEST_CHECK(!rig.bar().unsaved);
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(rig.formatted() == nullptr);
  }

  // Another kind of file has neither the button nor the key, and no node more than the editor.
  void staysAwayFromOthers(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "fn main() {}\n");
    FormattedRig rig(files, capture);
    rig.edit("a.rs");
    TEST_CHECK(!rig.bar().formatted && !rig.slot().formattedButton().visible());
    TEST_CHECK(dynamic_cast<EngineEditorView*>(rig.slot().content()) != nullptr);
    (void)rig.key('M', KeyMod::Ctrl | KeyMod::Shift);
    rig.settle();
    TEST_CHECK(rig.formatted() == nullptr && !rig.editor->unsaved());
  }

  // The session by itself: a jump shows the text, a hidden view holds nothing, and a text whose engine is gone has no
  // formatted view to open but can be left from one.
  void leavesTheFormattedView(::test::SceneCapture& capture) {
    auto engine = incant::Engine::shared(program()).value();
    EngineEditSession session(engine);
    luciole::test::editor::MemoryClipboard clipboard;
    bool opened = false;
    session.open("a.md", paragraphs(200), [&](auto result) { opened = result.has_value(); });
    const auto until = [](const std::function<bool()>& done) {
      const auto deadline = Clock::now() + std::chrono::seconds(20);
      while (!done() && Clock::now() < deadline) {
        Rig::pump();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      TEST_CHECK(done());
    };
    until([&] { return opened; });
    TEST_CHECK(!session.formatted());
    PreviewEditEvents events;
    events.formattedWanted = [&](bool formatted) { session.setFormatted(formatted); };
    std::size_t frames = 0;
    events.frameNeeded = [&] { ++frames; };
    auto node = session.makeView(clipboard, std::move(events));
    auto* const source = viewIn<EngineEditorView>(node.get());
    const auto draw = [&] {
      until([&] {
        session.update(12);
        (void)capture.capture(*node, 500, 400, 1);
        const auto* const shown = viewIn<MarkdownView>(node.get());
        return source->settled() && (shown == nullptr || shown->settled());
      });
    };
    draw();
    // An edit still on its way shows as well.
    TEST_CHECK(session.key({.sym = 'x', .utf32 = 'x', .modifiers = 0, .pressed = true, .preedit = false}));
    session.setFormatted(true);
    session.setFormatted(true);
    draw();
    // A view that was not scrolled leaves the editor where it was, to the pixel.
    session.setFormatted(false);
    draw();
    source->scrollTo(0, 30);
    draw();
    session.setFormatted(true);
    draw();
    session.setFormatted(false);
    draw();
    TEST_CHECK(source->scrollY() == 30);
    session.setFormatted(true);
    draw();
    TEST_CHECK(session.formatted() == true && viewIn<MarkdownView>(node.get())->shownNodes() > 5);
    TEST_CHECK(source->textureBytes() == 0 && source->quads() == 0);

    // A change of the text asks for a frame, whether it is an edit from before the switch or what the file holds now.
    session.setFormatted(false);
    draw();
    TEST_CHECK(session.key({.sym = 'y', .utf32 = 'y', .modifiers = 0, .pressed = true, .preedit = false}));
    session.setFormatted(true);
    frames = 0;
    until([&] { return session.text().settled(); });
    TEST_CHECK(frames > 0);
    draw();
    frames = 0;
    session.reload(paragraphs(300));
    TEST_CHECK(frames > 0);
    draw();

    session.setShown(false);
    TEST_CHECK(!source->visible() && viewIn<MarkdownView>(node.get())->shownNodes() == 0);
    session.setShown(true);
    draw();
    TEST_CHECK(!source->visible() && viewIn<MarkdownView>(node.get())->shownNodes() > 5);

    session.goTo(2000);
    draw();
    TEST_CHECK(session.formatted() == false && source->visible() && source->caretPosition() == 2000);

    session.setFormatted(true);
    draw();
    TEST_CHECK(engine->pid() > 0 && ::kill(engine->pid(), SIGKILL) == 0);
    until([&] { return session.text().closed(); });
    TEST_CHECK(session.formatted() == true);
    session.setFormatted(false);
    TEST_CHECK(!session.formatted());
    session.setFormatted(true);
    TEST_CHECK(viewIn<MarkdownView>(node.get()) == nullptr);
    session.dropView();
    TEST_CHECK(!session.formatted() && session.focusArea() == nullptr);
  }
} // namespace

int main() {
  if (const auto found = incant::findEngine(incant::EnginePlaces::fromProcess()); !found) {
    std::println("skipped, as there is no text engine: {}", found.error());
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  discardsWhatStillWaits();
  // As the application has it: a view that was dropped goes while there still is what drew it.
  const DiscardDeferredCalls discarded;
  givesAddressesThePageTakes();
  if (::geteuid() == 0) {
    std::println("the preview's part is skipped: file permissions do not hold for root");
  } else {
    switches(*capture);
    keepsThePlaceInWrappedText(*capture);
    keepsThePlaceInALongParagraph(*capture);
    followsTheFile(*capture);
    staysAwayFromOthers(*capture);
  }
  // Last, as it ends with a dropped view still waiting to go.
  leavesTheFormattedView(*capture);
  std::println("formatted view in the preview: all checks passed");
  return 0;
}
