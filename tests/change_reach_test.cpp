#include "fs/change_reach.h"
#include "test_check.h"

#include <format>
#include <print>
#include <string>
#include <vector>

// Which direct children of a folder hold a change two or more levels down, and when a notice is too large to name them.
namespace {
  using luciole::Location;
  using luciole::Reach;
  using luciole::reachBelow;
  using luciole::reachBelowFolder;

  Location at(const std::string& path) { return Location::fromPath(path); }

  Reach reach(const std::string& folder, const std::vector<std::string>& changed) {
    std::vector<Location> locations;
    locations.reserve(changed.size());
    for (const auto& path : changed) {
      locations.push_back(at(path));
    }
    return reachBelow(at(folder), locations);
  }

  void aChangeTwoLevelsDownNamesItsChild() {
    const auto found = reach("/t/open", {"/t/open/C/new.txt"});
    TEST_CHECK((found.children == std::vector<std::string>{"C"}));
    TEST_CHECK(!found.whole);
    const auto deeper = reach("/t/open", {"/t/open/C/x/y/z"});
    TEST_CHECK((deeper.children == std::vector<std::string>{"C"}));
  }

  void aNameWithASpaceOrAnEscapeComesBackAsTheName() {
    const auto found = reach("/t/open", {"/t/open/my folder/a", "/t/open/100%/b"});
    TEST_CHECK((found.children == std::vector<std::string>{"my folder", "100%"}));
  }

  void aDirectChildTheFolderItselfAndStrangersAddNothing() {
    for (const auto* path :
         {"/t/open/C", "/t/open", "/t", "/t/open2/C/new.txt", "/t/open2", "/elsewhere/C/x", "/t/ope"}) {
      const auto found = reach("/t/open", {path});
      TEST_CHECK(found.children.empty() && !found.whole);
    }
  }

  void severalChangesInOneChildNameItOnce() {
    const auto found = reach("/t/open", {"/t/open/C/a", "/t/open/D/b/c", "/t/open/C/d/e"});
    TEST_CHECK((found.children == std::vector<std::string>{"C", "D"}));
  }

  void aTrailingSlashChangesNothing() {
    TEST_CHECK((reach("/t/open/", {"/t/open/C/new.txt"}).children == std::vector<std::string>{"C"}));
    TEST_CHECK((reach("/t/open", {"/t/open/C/"}).children.empty()));
    TEST_CHECK((reach("/t/open", {"/t/open/C/x/"}).children == std::vector<std::string>{"C"}));
  }

  void moreThanSixteenChildrenIsWhole() {
    std::vector<std::string> changed;
    changed.reserve(Reach::kMaxChildren + 1);
    for (std::size_t i = 0; i < Reach::kMaxChildren; ++i) {
      changed.push_back(std::format("/t/open/c{:02}/f", i));
    }
    const auto sixteen = reach("/t/open", changed);
    TEST_CHECK(sixteen.children.size() == Reach::kMaxChildren && !sixteen.whole);
    changed.emplace_back("/t/open/c16/f");
    const auto seventeen = reach("/t/open", changed);
    TEST_CHECK(seventeen.whole && seventeen.children.empty());
  }

  void moreThanTheLocationLimitIsWhole() {
    std::vector<std::string> changed;
    changed.reserve(Reach::kMaxLocations + 1);
    for (std::size_t i = 0; i < Reach::kMaxLocations; ++i) {
      changed.emplace_back("/elsewhere/f");
    }
    TEST_CHECK(!reach("/t/open", changed).whole);
    changed.emplace_back("/elsewhere/f");
    const auto over = reach("/t/open", changed);
    TEST_CHECK(over.whole && over.children.empty());
  }

  void aChangeInsideAFolderNamesTheChildThatHoldsIt() {
    const auto folder = at("/t/open");
    TEST_CHECK((reachBelowFolder(folder, at("/t/open/C")).children == std::vector<std::string>{"C"}));
    TEST_CHECK((reachBelowFolder(folder, at("/t/open/C/x/y")).children == std::vector<std::string>{"C"}));
    for (const auto* path : {"/t/open", "/t", "/t/open2/C", "/other"}) {
      const auto found = reachBelowFolder(folder, at(path));
      TEST_CHECK(found.children.empty() && !found.whole);
    }
  }
} // namespace

int main() {
  aChangeTwoLevelsDownNamesItsChild();
  aNameWithASpaceOrAnEscapeComesBackAsTheName();
  aDirectChildTheFolderItselfAndStrangersAddNothing();
  severalChangesInOneChildNameItOnce();
  aTrailingSlashChangesNothing();
  moreThanSixteenChildrenIsWhole();
  moreThanTheLocationLimitIsWhole();
  aChangeInsideAFolderNamesTheChildThatHoldsIt();
  std::println("change-reach: all checks passed");
  return 0;
}
