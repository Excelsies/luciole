// The measure walk on trees past 4,096 entries, where helper threads share folders, against totals the generator
// counted while it made the tree: complete walks give those totals and the same table every time, and a walk the
// item limit or a cancellation ends early marks exact only folders whose totals are the generator's, enters no folder
// twice and says which folders it never entered.
#include "fs/subtree_measure_walk.h"
#include "measure_table_text.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  using Components = std::vector<std::string>;
  // The records of the default options: the root and three levels below it.
  constexpr std::size_t kRecordDepth = 3;

  struct Expected {
    std::uint64_t apparent = 0;
    std::uint64_t files = 0;
    std::uint64_t items = 0; // direct entries
  };

  // The path of the first `count` components, as measurePathOf writes a record's path.
  std::string pathOf(const Components& dir, std::size_t count) {
    std::string path;
    for (std::size_t i = 0; i < count; ++i) {
      path += '/' + dir[i];
    }
    return path;
  }

  // Makes a tree and counts what it makes: what each record's folder must say about itself.
  class Generator {
  public:
    explicit Generator(fs::path root) : m_root(std::move(root)) { fs::create_directories(m_root); }

    void folder(const Components& dir) {
      fs::create_directories(m_root / join(dir));
      entry(parentOf(dir));
    }

    // A new file, its bytes counted under `dir`.
    void file(const Components& dir, const std::string& name, std::size_t bytes) {
      std::ofstream out(m_root / join(dir) / name, std::ios::binary);
      out << std::string(bytes, 'x');
      TEST_CHECK(out.good());
      entry(dir);
      own(dir, bytes);
    }

    // Another name of the file `target` made earlier, which moves the file's bytes when this name sorts before it.
    void link(const Components& target, const std::string& targetName, const Components& dir, const std::string& name) {
      fs::create_hard_link(m_root / join(target) / targetName, m_root / join(dir) / name);
      entry(dir);
    }

    // Counts a file's bytes under `dir` and every folder above it that has a record.
    void own(const Components& dir, std::size_t bytes) {
      for (std::size_t k = 0; k <= std::min(dir.size(), kRecordDepth); ++k) {
        auto& total = m_expected[pathOf(dir, k)];
        total.apparent += bytes;
        ++total.files;
      }
    }

    // Takes a file's bytes back from `dir`, which counted them before another name was found to own them.
    void disown(const Components& dir, std::size_t bytes) {
      for (std::size_t k = 0; k <= std::min(dir.size(), kRecordDepth); ++k) {
        auto& total = m_expected[pathOf(dir, k)];
        total.apparent -= bytes;
        --total.files;
      }
    }

    const fs::path& root() const { return m_root; }
    const std::map<std::string, Expected>& expected() const { return m_expected; }

  private:
    static Components parentOf(Components dir) {
      dir.pop_back();
      return dir;
    }

    fs::path join(const Components& dir) const {
      fs::path path;
      for (const auto& part : dir) {
        path /= part;
      }
      return path;
    }

    void entry(const Components& dir) {
      if (dir.size() <= kRecordDepth) {
        ++m_expected[pathOf(dir, dir.size())].items;
      }
    }

    fs::path m_root;
    std::map<std::string, Expected> m_expected;
  };

  // Every record says what the generator counted for its folder.
  void checkAgainst(const MeasureTable& table, const std::map<std::string, Expected>& expected) {
    TEST_CHECK(table.records.size() == expected.size());
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto found = expected.find(luciole::test::measurePathOf(table, i));
      TEST_CHECK(found != expected.end());
      const auto& totals = table.records[i].totals;
      TEST_CHECK(totals.apparentBytes == found->second.apparent);
      TEST_CHECK(totals.files == found->second.files && totals.items == found->second.items);
    }
  }

  // The name that sorts first, component by component in byte order, owns the file: lowest of the three below.
  Components pathOfName(Components dir, const std::string& name) {
    dir.push_back(name);
    return dir;
  }

  // Each of 1,500 files has three names in three folders, so the owner is found among threads that met the names in
  // any order. Each name lies at a different depth, and one of them below the records.
  Generator linkedTree(const fs::path& base) {
    Generator tree(base / "repeat");
    for (int d = 0; d < 40; ++d) {
      const std::string folder = std::format("d{:02}", d);
      tree.folder({folder});
      tree.folder({folder, "inner"});
      tree.folder({folder, "inner", "more"});
      tree.folder({folder, "inner", "more", "most"});
    }
    for (int i = 0; i < 1500; ++i) {
      const auto size = static_cast<std::size_t>(5 + i % 50);
      const std::string at = std::format("d{:02}", i % 40);
      const std::string viaG = std::format("d{:02}", (i * 7 + 3) % 40);
      const std::string viaH = std::format("d{:02}", (i * 13 + 5) % 40);
      const Components home{at, "inner", "more", "most"};
      const auto homeName = std::format("f{:04}", i);
      tree.file(home, homeName, size);
      tree.link(home, homeName, {viaG}, std::format("g{:04}", i));
      tree.link(home, homeName, {viaH, "inner"}, std::format("h{:04}", i));
      const Components first = pathOfName(home, homeName);
      const Components second = pathOfName({viaG}, std::format("g{:04}", i));
      const Components third = pathOfName({viaH, "inner"}, std::format("h{:04}", i));
      const auto owner = std::min({first, second, third});
      // The generator counted the bytes at the home folder; they belong to the owner's.
      tree.disown(home, size);
      tree.own(Components(owner.begin(), owner.end() - 1), size);
    }
    for (int i = 0; i < 1500; ++i) {
      tree.file({std::format("d{:02}", i % 40), "inner"}, std::format("plain{:04}", i), 1);
    }
    return tree;
  }

  void sameTableEveryTime(const fs::path& base) {
    const auto tree = linkedTree(base);
    const auto first = luciole::measureSubtree(luciole::Location::fromPath(tree.root().native()), {});
    TEST_CHECK(first.entries > 4096 && first.hardLinks->entries.size() == 1500);
    TEST_CHECK(!first.truncated && !first.partial && first.changed == 0);
    checkAgainst(first, tree.expected());
    const auto expected = luciole::test::measureRecordsByPath(first);
    for (int run = 0; run < 10; ++run) {
      const auto again = luciole::measureSubtree(luciole::Location::fromPath(tree.root().native()), {});
      checkAgainst(again, tree.expected());
      TEST_CHECK(luciole::test::measureRecordsByPath(again) == expected);
      TEST_CHECK(luciole::test::measureTableText(again) == luciole::test::measureTableText(first));
      TEST_CHECK(
          std::ranges::equal(again.hardLinks->entries, first.hardLinks->entries, [](const auto& a, const auto& b) {
            return a.inode == b.inode && a.apparentBytes == b.apparentBytes && a.direct == b.direct;
          })
      );
    }
  }

  // 100 folders, each with 40 files and two subfolders of 20 files: 8,300 entries.
  Generator plainTree(const fs::path& base) {
    Generator tree(base / "stash");
    for (int d = 0; d < 100; ++d) {
      const std::string folder = std::format("d{:03}", d);
      tree.folder({folder});
      for (int f = 0; f < 40; ++f) {
        tree.file({folder}, std::format("f{:02}", f), static_cast<std::size_t>(1 + f % 7));
      }
      for (const char* sub : {"s0", "s1"}) {
        tree.folder({folder, sub});
        for (int f = 0; f < 20; ++f) {
          tree.file({folder, sub}, std::format("f{:02}", f), static_cast<std::size_t>(2 + f % 5));
        }
      }
    }
    return tree;
  }

  // Exact records say what the generator counted; no folder is counted twice; a folder that was not entered says so.
  struct Seen {
    int exact = 0;
    int never = 0;
  };

  Seen checkEarlyEnd(const MeasureTable& table, const std::map<std::string, Expected>& expected, bool cancelled) {
    TEST_CHECK(!table.error && !table.partial);
    TEST_CHECK(table.records.size() <= expected.size()); // a folder never met has no record
    Seen seen;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      const auto& record = table.records[i];
      const auto& truth = expected.at(luciole::test::measurePathOf(table, i));
      TEST_CHECK(record.totals.items <= truth.items && record.totals.files <= truth.files);
      TEST_CHECK(record.totals.apparentBytes <= truth.apparent);
      if (record.flags.notEntered) {
        ++seen.never;
        TEST_CHECK(record.totals.items == 0 && record.totals.apparentBytes == 0 && record.stamp.inode == 0);
        TEST_CHECK(record.flags.truncated && !record.flags.partial && !cancelled);
        continue;
      }
      if (!record.flags.partial && !record.flags.truncated) {
        ++seen.exact;
        TEST_CHECK(record.totals.items == truth.items && record.totals.files == truth.files);
        TEST_CHECK(record.totals.apparentBytes == truth.apparent);
      }
      // Every folder of the tree has entries: one that was entered and read none of them says it was cut.
      TEST_CHECK(cancelled || record.totals.items > 0);
    }
    return seen;
  }

  void limitedAndCancelled(const fs::path& base) {
    const auto tree = plainTree(base);
    const auto location = luciole::Location::fromPath(tree.root().native());
    Seen limited;
    Seen stopped;
    for (const std::uint64_t budget : {4300U, 5000U, 6100U, 7000U, 8000U}) {
      for (int run = 0; run < 6; ++run) {
        MeasureOptions options;
        options.entryBudget = budget;
        const auto table = luciole::measureSubtree(location, options);
        TEST_CHECK(table.truncated && !table.cancelled && table.entries == budget);
        const auto seen = checkEarlyEnd(table, tree.expected(), false);
        limited.exact += seen.exact;
        limited.never += seen.never;
      }
    }
    for (const int stopAt : {2, 8, 30, 60}) {
      for (int run = 0; run < 6; ++run) {
        MeasureOptions options;
        options.progressInterval = std::chrono::milliseconds(0);
        options.progressPace = 0;
        std::atomic<int> calls = 0;
        const auto table = luciole::measureSubtree(location, options, [&](const MeasureTable&) {
          if (++calls == stopAt) {
            options.cancel.cancel();
          }
        });
        TEST_CHECK(table.cancelled);
        stopped.exact += checkEarlyEnd(table, tree.expected(), true).exact;
      }
    }
    // Some folders finished and some were never entered, so the checks above had something to check.
    TEST_CHECK(limited.exact > 0 && limited.never > 0 && stopped.exact > 0);
    const auto whole = luciole::measureSubtree(location, {});
    TEST_CHECK(!whole.truncated && whole.entries == 8300);
    checkAgainst(whole, tree.expected());
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("measure-walk-parallel");
  sameTableEveryTime(folder.path());
  limitedAndCancelled(folder.path());
  return 0;
}
