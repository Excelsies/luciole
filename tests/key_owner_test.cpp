#include "app/page/key_owner.h"
#include "test_check.h"

#include <chrono>

// Who has the keys of a page, by the three rules of KeyOwner.
namespace {
  using luciole::KeyOwner;
  using Folders = KeyOwner::Folders;
  using namespace std::chrono_literals;

  constexpr KeyOwner::Clock::time_point kNow{1h};
  const int list = 0; // stands for a browser
  const int column = 0;
  constexpr Folders kHere{.browser = &list, .opened = 3};
  constexpr Folders kNext{.browser = &list, .opened = 4};
  constexpr Folders kColumn{.browser = &column, .opened = 3};

  KeyOwner editing() {
    KeyOwner keys;
    keys.update(true, kHere, true, kNow);
    TEST_CHECK(keys.editor());
    return keys;
  }
  KeyOwner opening() {
    auto keys = editing();
    keys.open(kHere, kNow);
    TEST_CHECK(keys.nobody() && keys.opening());
    return keys;
  }

  void theFocusDecides() {
    KeyOwner keys;
    TEST_CHECK(keys.page());
    keys.update(false, kHere, true, kNow);
    TEST_CHECK(keys.page());
    // With a folder on its way as well, before and after the browser was told to open it.
    for (const auto& now : {kHere, kNext}) {
      auto other = opening();
      other.update(true, now, false, kNow);
      TEST_CHECK(other.editor() && !other.opening());
      other.update(false, now, true, kNow);
      TEST_CHECK(other.nobody()); // that folder leads nowhere any more
    }
    // What takes the focus away gives it to nobody.
    keys = editing();
    keys.update(false, kNext, true, kNow);
    TEST_CHECK(keys.nobody());
    keys.goToPage();
    TEST_CHECK(keys.page());
    keys.goToEditor();
    TEST_CHECK(keys.nobody());
  }

  void aFolderEnds() {
    // It is shown.
    auto keys = opening();
    keys.update(false, kHere, true, kNow);
    TEST_CHECK(keys.nobody() && !keys.comes(kHere) && keys.comes(kNext));
    keys.update(false, kNext, false, kNow);
    TEST_CHECK(keys.nobody() && keys.opening());
    keys.update(false, kNext, true, kNow);
    TEST_CHECK(keys.page() && !keys.opening());
    // Or in a column, which counts for itself.
    keys = opening();
    keys.update(false, kColumn, true, kNow);
    TEST_CHECK(keys.page());
    // Or that column is there already, and may still be loading.
    keys = opening();
    keys.opensListed();
    keys.update(false, kHere, false, kNow);
    TEST_CHECK(keys.nobody() && keys.opening());
    keys.update(false, kHere, true, kNow);
    TEST_CHECK(keys.page() && !keys.opening());
    // It takes too long, whether it was told to open or not, and what comes after that leads nowhere.
    for (const auto& now : {kHere, kNext}) {
      keys = opening();
      keys.update(false, now, false, kNow + KeyOwner::kPatience - 1ms);
      TEST_CHECK(keys.opening());
      keys.update(false, now, true, kNow + KeyOwner::kPatience);
      TEST_CHECK(keys.nobody() && !keys.opening());
      keys.update(false, kNext, true, kNow + KeyOwner::kPatience);
      TEST_CHECK(keys.nobody());
    }
    // But not while the user is asked for a password.
    keys = opening();
    keys.waitForUser(kNow + 14s);
    keys.update(false, kHere, false, kNow + 28s);
    TEST_CHECK(keys.opening());
    // The user goes elsewhere.
    keys = opening();
    keys.goToPage();
    TEST_CHECK(keys.page() && !keys.opening());
    keys = opening();
    keys.goToEditor();
    keys.update(false, kNext, true, kNow);
    TEST_CHECK(keys.nobody() && !keys.opening());
  }

  void aFolderThatFails() {
    auto keys = opening();
    TEST_CHECK(!keys.stopOpening(kNext) && keys.opening()); // it is on its way
    TEST_CHECK(keys.stopOpening(kHere) && !keys.opening() && keys.nobody());
    TEST_CHECK(!keys.stopOpening(kHere));
    // From the list, which keeps its keys meanwhile.
    keys.goToPage();
    keys.open(kHere, kNow);
    TEST_CHECK(keys.page() && !keys.opening() && !keys.stopOpening(kHere) && keys.page());
  }

  void whatWaitedGoesToTheEditorOnly() {
    auto keys = editing();
    TEST_CHECK(keys.takesLate(std::nullopt) && !keys.takesLate(0) && !keys.takesLate(7));
    keys.editorOpens(7);
    TEST_CHECK(keys.takesLate(7) && !keys.takesLate(8));
    keys.goToPage();
    TEST_CHECK(!keys.takesLate(std::nullopt));
    keys = editing();
    keys.update(false, kHere, true, kNow);
    TEST_CHECK(!keys.takesLate(std::nullopt));
  }
} // namespace

int main() {
  theFocusDecides();
  aFolderEnds();
  aFolderThatFails();
  whatWaitedGoesToTheEditorOnly();
  return 0;
}
