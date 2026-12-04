#include "fs/measure_totals.h"
#include "fs/measure_walk_state.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace luciole::measure_walk {
  namespace {
    using measure_totals::add;

    // The names are spread over this many buckets by inode and settled one bucket at a time, so only a part of them
    // is held twice.
    constexpr std::size_t kBuckets = 64;
    constexpr int kBucketShift = 58; // 64 - log2(kBuckets)

    std::size_t bucketOf(std::uint64_t inode) { return (inode * 0x9E3779B97F4A7C15ULL) >> kBucketShift; }

    // The names in a record's own folder that the workers kept, by number over all workers.
    class Directs {
    public:
      explicit Directs(std::span<Worker* const> workers) : m_workers(workers) {
        std::uint32_t base = 0;
        for (const auto* worker : workers) {
          m_bases.push_back(base);
          base = nextDirectBase(base, worker->links.directs.end());
        }
      }

      std::uint32_t base(std::size_t worker) const { return m_bases[worker]; }

      std::pair<const DirectName&, std::string_view> operator[](std::uint32_t index) const {
        const auto found = std::ranges::upper_bound(m_bases, index) - m_bases.begin() - 1;
        const auto& links = m_workers[static_cast<std::size_t>(found)]->links;
        const auto& direct = links.directs.at(index - m_bases[static_cast<std::size_t>(found)]);
        return {direct, links.textOf(direct)};
      }

    private:
      std::span<Worker* const> m_workers;
      std::vector<std::uint32_t> m_bases;
    };

    // Whether `a` owns the file before `b` does: the lower record number, then a name in the record's own folder, then
    // the name that sorts first in byte order. Names below a record, in one record, tie.
    bool owns(const LinkName& a, const LinkName& b, std::span<const std::uint32_t> rank, const Directs& directs) {
      if (rank[a.record] != rank[b.record]) {
        return rank[a.record] < rank[b.record];
      }
      const bool aDirect = a.direct != kNoDirect;
      if (aDirect != (b.direct != kNoDirect)) {
        return aDirect;
      }
      return aDirect && directs[a.direct].second < directs[b.direct].second;
    }

    struct Context {
      std::span<RecordState* const> records;
      std::span<const std::uint32_t> rank;
      const Directs& directs;
      std::vector<Acc>& accs;
      std::uint32_t fileCap;
      Settled& settled;
      std::vector<std::uint32_t> marks; // the group that last counted a record
      std::uint32_t group = 0;
    };

    // One file: every name of one inode.
    void settleGroup(Context& in, std::span<const LinkName> names, std::vector<HardLinkEntry>& owners) {
      const LinkName* owner = names.data();
      for (const auto& name : names) {
        if (owns(name, *owner, in.rank, in.directs)) {
          owner = &name;
        }
      }
      // A record's chain of parents is counted from the record up and stops at one the file already reached, since
      // everything above that one was reached with it.
      ++in.group;
      for (const auto& name : names) {
        for (auto record = name.record; record != kNoMeasureRecord && in.marks[record] != in.group;
             record = in.records[record]->parent) {
          in.marks[record] = in.group;
          auto& sums = in.settled.counted[record];
          sums.apparentBytes = add(sums.apparentBytes, owner->apparentBytes);
          sums.allocatedBytes = add(sums.allocatedBytes, owner->allocatedBytes);
          sums.files = add(sums.files, 1);
          auto& kinds = in.settled.countedKinds[record];
          kinds.links = add(kinds.links, owner->linkKind() == LinkKind::Symlink ? 1 : 0);
          kinds.special = add(kinds.special, owner->linkKind() == LinkKind::Special ? 1 : 0);
        }
      }
      auto& owned = in.settled.owned[owner->record];
      owned.apparentBytes = add(owned.apparentBytes, owner->apparentBytes);
      owned.files = add(owned.files, 1);
      owners.push_back(
          {.inode = owner->inode,
           .apparentBytes = owner->apparentBytes,
           .allocatedBytes = owner->allocatedBytes,
           .record = owner->record,
           .direct = owner->direct != kNoDirect,
           .kind = owner->linkKind()}
      );
      for (const auto& name : names) {
        if (name.direct == kNoDirect) {
          continue;
        }
        const bool mine = &name == owner;
        const auto [direct, text] = in.directs[name.direct];
        offer(
            in.accs[name.record],
            {.name = std::string(text),
             .apparentBytes = mine ? name.apparentBytes : 0,
             .allocatedBytes = mine ? name.allocatedBytes : 0,
             .modified = direct.modified,
             .hidden = text.starts_with('.'),
             .symlink = direct.symlink,
             .repeatedLink = !mine,
             .inode = name.inode},
            in.fileCap
        );
        in.settled.touched[name.record] = true;
      }
    }

    // The names of one bucket, moved into one list and sorted by inode; the bucket's chunks are freed as they go.
    std::vector<LinkName> takeBucket(Chunks<LinkName>& bucket) {
      std::vector<LinkName> list;
      list.reserve(bucket.end());
      for (std::size_t c = 0; c < bucket.chunkCount(); ++c) {
        list.insert(list.end(), bucket.chunkBegin(c), bucket.chunkBegin(c) + bucket.chunkSize(c));
        bucket.release(c);
      }
      bucket.clear();
      std::ranges::sort(list, {}, &LinkName::inode);
      return list;
    }
  } // namespace

  Settled settleLinks(
      std::span<RecordState* const> records, std::span<const std::uint32_t> rank, std::span<Worker* const> workers,
      std::vector<Acc>& accs, std::uint32_t fileCap
  ) {
    Settled settled;
    std::size_t count = 0;
    for (const auto* worker : workers) {
      count += worker->links.names.end();
    }
    if (count == 0) {
      return settled;
    }
    settled.touched.assign(records.size(), false);
    settled.counted.assign(records.size(), {});
    settled.owned.assign(records.size(), {});
    settled.countedKinds.assign(records.size(), {});
    const Directs directs(workers);
    // Each worker's names move into the buckets chunk by chunk, so the names are never held in full twice.
    std::array<Chunks<LinkName>, kBuckets> buckets;
    for (std::size_t w = 0; w < workers.size(); ++w) {
      auto& names = workers[w]->links.names;
      for (std::size_t c = 0; c < names.chunkCount(); ++c) {
        const auto* first = names.chunkBegin(c);
        for (std::size_t i = 0; i < names.chunkSize(c); ++i) {
          auto name = first[i];
          if (rank[name.record] == kNoMeasureRecord) {
            continue; // in a folder that vanished
          }
          name.direct = name.direct == kNoDirect ? kNoDirect : name.direct + directs.base(w);
          buckets[bucketOf(name.inode)].push(name);
        }
        names.release(c);
      }
      names.clear();
    }
    Context context{
        .records = records,
        .rank = rank,
        .directs = directs,
        .accs = accs,
        .fileCap = fileCap,
        .settled = settled,
        .marks = std::vector<std::uint32_t>(records.size(), 0)
    };
    std::vector<std::vector<HardLinkEntry>> owners(kBuckets);
    for (std::size_t b = 0; b < kBuckets; ++b) {
      const auto list = takeBucket(buckets[b]);
      // Each pass takes one file's names and moves past them, so the passes are bounded by the number of names.
      for (std::size_t first = 0; first < list.size();) {
        std::size_t last = first + 1;
        while (last < list.size() && list[last].inode == list[first].inode) {
          ++last;
        }
        settleGroup(context, std::span(list).subspan(first, last - first), owners[b]);
        first = last;
      }
    }
    std::size_t total = 0;
    for (const auto& part : owners) {
      total += part.size();
    }
    settled.owners.reserve(total);
    for (auto& part : owners) {
      settled.owners.insert(settled.owners.end(), part.begin(), part.end());
      part = {};
    }
    std::ranges::sort(settled.owners, {}, &HardLinkEntry::inode);
    for (auto* worker : workers) {
      worker->links = {};
    }
    return settled;
  }
} // namespace luciole::measure_walk
