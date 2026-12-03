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
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::MeasureOptions;
  using luciole::MeasureTable;
  using Components = std::vector<std::string>;
  // The records of the default options: the root and three levels below it.
  constexpr std::size_t kRecordDepth = 3;

  struct Expected {
    std::uint64_t apparent = 0; // counted as du counts, a linked file once in every folder with a name of it below
    std::uint64_t files = 0;
    std::uint64_t items = 0;         // direct entries
    std::uint64_t ownedApparent = 0; // a linked file at the folders above its owning name only
    std::uint64_t ownedFiles = 0;
  };

  // A file with several names: its size and the folder and name of each.
  struct Linked {
    std::size_t bytes = 0;
    std::vector<std::pair<std::vector<std::string>, std::string>> names;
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
      for (std::size_t k = 0; k <= std::min(dir.size(), kRecordDepth); ++k) {
        auto& total = m_expected[pathOf(dir, k)];
        total.apparent += bytes;
        ++total.files;
        total.ownedApparent += bytes;
        ++total.ownedFiles;
      }
    }

    // A file with several names, the first made as a file and the others as links to it.
    void linked(std::size_t bytes, const std::vector<std::pair<Components, std::string>>& names) {
      const auto& [home, homeName] = names.front();
      std::ofstream out(m_root / join(home) / homeName, std::ios::binary);
      out << std::string(bytes, 'x');
      TEST_CHECK(out.good());
      entry(home);
      for (std::size_t i = 1; i < names.size(); ++i) {
        fs::create_hard_link(m_root / join(home) / homeName, m_root / join(names[i].first) / names[i].second);
        entry(names[i].first);
      }
      m_linked.push_back({.bytes = bytes, .names = names});
    }

    // The records' values, with each linked file worked out: counted once in every folder with a name below, and
    // owned by the name whose record is first in the table's numbering (by depth, then by path), a name in the record's
    // own folder before one below it, then by name.
    std::map<std::string, Expected> expected() const {
      auto all = m_expected;
      for (const auto& file : m_linked) {
        std::set<std::string> counted;
        for (const auto& [dir, name] : file.names) {
          for (std::size_t k = 0; k <= std::min(dir.size(), kRecordDepth); ++k) {
            counted.insert(pathOf(dir, k));
          }
        }
        for (const auto& path : counted) {
          all[path].apparent += file.bytes;
          ++all[path].files;
        }
        const auto owner = ownerOf(file);
        for (std::size_t k = 0; k <= std::min(owner.first.size(), kRecordDepth); ++k) {
          all[pathOf(owner.first, k)].ownedApparent += file.bytes;
          ++all[pathOf(owner.first, k)].ownedFiles;
        }
      }
      return all;
    }

    // The folder and name that own `file`.
    static std::pair<Components, std::string> ownerOf(const Linked& file) {
      const auto key = [](const std::pair<Components, std::string>& name) {
        const auto& [dir, text] = name;
        const auto record = std::min(dir.size(), kRecordDepth);
        return std::tuple(
            record, Components(dir.begin(), dir.begin() + static_cast<std::ptrdiff_t>(record)),
            dir.size() > kRecordDepth, text
        );
      };
      return *std::ranges::min_element(file.names, {}, key);
    }

    const std::vector<Linked>& linkedFiles() const { return m_linked; }
    const fs::path& root() const { return m_root; }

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
    std::vector<Linked> m_linked;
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
      TEST_CHECK(table.records[i].owned.apparentBytes == found->second.ownedApparent);
      TEST_CHECK(table.records[i].owned.files == found->second.ownedFiles);
    }
  }

  // Each of 1,500 files has three names in three folders, so the owner is found among threads that met the names in
  // any order. The home name lies below the records; the other two lie at depths that make a name at a shallower
  // record, a name at the same record as the other, and a name at a deeper record each own in turn.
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
      Components gDir{viaG};
      switch (i % 3) {
      case 1:
        gDir = {viaG, "inner", "more"};
        break;
      case 2:
        gDir = {viaG, "inner"};
        break;
      default:
        break;
      }
      tree.linked(
          size,
          {{{at, "inner", "more", "most"}, std::format("f{:04}", i)},
           {gDir, std::format("g{:04}", i)},
           {{viaH, "inner"}, std::format("h{:04}", i)}}
      );
    }
    for (int i = 0; i < 1500; ++i) {
      tree.file({std::format("d{:02}", i % 40), "inner"}, std::format("plain{:04}", i), 1);
    }
    return tree;
  }

  // The names in a record's own folder say who owns each file: the owner shows its bytes, any other name none.
  void ownersShowInTheFileLists(const Generator& tree) {
    luciole::MeasureOptions options;
    options.fileCap = 100'000;
    const auto table = luciole::measureSubtree(luciole::Location::fromPath(tree.root().native()), options);
    std::map<std::string, std::uint32_t> byPath;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
      byPath.emplace(luciole::test::measurePathOf(table, i), i);
    }
    int checked = 0;
    for (const auto& file : tree.linkedFiles()) {
      const auto owner = Generator::ownerOf(file);
      for (const auto& [dir, name] : file.names) {
        if (dir.size() > kRecordDepth) {
          continue; // below the records: nothing shows which name owns
        }
        const auto& record = table.records[byPath.at(pathOf(dir, dir.size()))];
        const auto found = std::ranges::find(*record.files, name, &luciole::MeasureFile::name);
        TEST_CHECK(found != record.files->end());
        const bool owns = owner.second == name;
        TEST_CHECK(found->repeatedLink == !owns && found->apparentBytes == (owns ? file.bytes : 0));
        ++checked;
      }
    }
    TEST_CHECK(checked == 3000);
  }

  void sameTableEveryTime(const fs::path& base) {
    const auto tree = linkedTree(base);
    const auto first = luciole::measureSubtree(luciole::Location::fromPath(tree.root().native()), {});
    TEST_CHECK(first.entries > 4096 && first.hardLinks->entries.size() == 1500);
    TEST_CHECK(!first.truncated && !first.partial && first.changed == 0);
    checkAgainst(first, tree.expected());
    ownersShowInTheFileLists(tree);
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
        // A held folder keeps the sums it counted, owned by it, and no list, stamp or entry count.
        TEST_CHECK(record.totals.items == 0 && record.stamp.inode == 0 && record.files == nullptr);
        TEST_CHECK(record.owned.apparentBytes == record.totals.apparentBytes);
        TEST_CHECK(record.flags.truncated && !record.flags.partial && !cancelled);
        continue;
      }
      if (!record.flags.partial && !record.flags.truncated) {
        ++seen.exact;
        TEST_CHECK(record.totals.items == truth.items && record.totals.files == truth.files);
        TEST_CHECK(record.totals.apparentBytes == truth.apparent);
        TEST_CHECK(record.owned.apparentBytes == truth.ownedApparent && record.owned.files == truth.ownedFiles);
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
    // The budgets count the entries below the root's hundred.
    for (const std::uint64_t budget : {4200U, 4900U, 6000U, 6900U, 7900U}) {
      for (int run = 0; run < 6; ++run) {
        MeasureOptions options;
        options.entryBudget = budget;
        const auto table = luciole::measureSubtree(location, options);
        TEST_CHECK(table.truncated && !table.cancelled && table.entries == 100 + budget);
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
