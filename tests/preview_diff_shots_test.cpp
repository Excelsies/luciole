#include "desktop_palette_fixtures.h"
#include "preview_diff_rig.h"

// The preview's view of changes as a page shows it, inline and side by side, in a dark and a light theme, and in the
// narrowest preview. LUCIOLE_CAPTURE_DIR keeps the pictures.
namespace {
  using namespace luciole;
  using namespace luciole::test::changes;
  using luciole::test::Repository;

  constexpr std::string_view kBefore = R"(use std::collections::HashMap;

/// How often each word occurs.
pub struct Tally {
    words: HashMap<String, usize>,
}

impl Tally {
    pub fn add(&mut self, text: &str) {
        for word in text.split(' ') {
            *self.words.entry(word.to_string()).or_insert(0) += 1;
        }
    }

    pub fn len(&self) -> usize {
        self.words.len()
    }

    pub fn is_empty(&self) -> bool {
        self.words.is_empty()
    }

    pub fn clear(&mut self) {
        self.words.clear();
    }

    /// The number of times this word was added.
    pub fn count(&self, word: &str) -> usize {
        self.words.get(word).copied().unwrap_or(0)
    }
}

fn main() {
    let mut tally = Tally { words: HashMap::new() };
    tally.add("the cat and the hat");
    println!("{}", tally.count("the"));
}
)";
  constexpr std::string_view kAfter = R"(use std::collections::HashMap;

/// How often each word occurs.
pub struct Tally {
    words: HashMap<String, usize>,
    total: usize,
}

impl Tally {
    pub fn add(&mut self, text: &str) {
        for word in text.split_whitespace() {
            // Upper case and lower case count as one word.
            *self.words.entry(word.to_lowercase()).or_insert(0) += 1;
            self.total += 1;
        }
    }

    pub fn len(&self) -> usize {
        self.words.len()
    }

    pub fn is_empty(&self) -> bool {
        self.words.is_empty()
    }

    pub fn clear(&mut self) {
        self.words.clear();
    }

    /// The number of times this word was added.
    pub fn count(&self, word: &str) -> usize {
        self.words.get(word).copied().unwrap_or(0)
    }
}

fn main() {
    let mut tally = Tally { words: HashMap::new(), total: 0 };
    tally.add("the cat and the hat");
    println!("{} of {}", tally.count("the"), tally.total);
}
)";

  void shows(Rig& rig, const std::string& theme) {
    // Every color comes from the palette set now, also in a view that was open under another.
    TEST_CHECK(rig.view()->colors().addedLine != rig.view()->colors().removedLine);
    rig.idle();
    rig.settle();
    keepForViewing(rig.pixels, "preview-changes-" + theme + ".png");
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture || !luciole::test::haveGit() || !incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped: {}", capture ? "no git or no engine" : reason);
    return 77;
  }
  luciole::test::isolateGit();
  const Files files;
  const Repository repository(files.folder / "repo");
  repository.write("tally.rs", kBefore);
  repository.commit();
  repository.write("tally.rs", kAfter);
  Color before{};
  for (const auto& fixture : desktop_palette_fixtures::fixtures()) {
    if (fixture.name != "noctalia dark" && fixture.name != "noctalia light") {
      continue;
    }
    setPalette(fixture.palette);
    const std::string name = fixture.dark ? "dark" : "light";
    Rig rig(files, *capture, repository.folder);
    rig.width = 1700;
    rig.openChanges("tally.rs");
    TEST_CHECK(rig.view()->colors().addedLine != before);
    before = rig.view()->colors().addedLine;
    shows(rig, name + "-inline");
    rig.diff->setSideBySide(true);
    rig.settle();
    TEST_CHECK(rig.view()->sideBySide() && rig.state().note.empty());
    shows(rig, name + "-side-by-side");
    // A view this small has the preview in the place of Jump ahead, too narrow for both texts.
    rig.width = 883;
    rig.height = 606;
    rig.idle();
    rig.settle();
    TEST_CHECK(!rig.view()->sideBySide() && rig.state().note == i18n::tr("diff-view.note.too-narrow"));
    for (const Node* control : std::initializer_list<const Node*>{
             &rig.row().closeButton(), &rig.row().layoutChoice(), &rig.row().previousButton(), &rig.row().nextButton(),
             &rig.row().countLabel(), &rig.row().blanksButton(), &rig.slot().changesNoteLabel()
         }) {
      TEST_CHECK(rig.within(*control));
    }
    shows(rig, name + "-narrow");
    std::println("{} high in a pane of {}x{}", rig.view()->height(), rig.slot().width(), rig.slot().height());
    TEST_CHECK(rig.view()->height() > 40); // a few rows, inside the page card
  }
  return 0;
}
