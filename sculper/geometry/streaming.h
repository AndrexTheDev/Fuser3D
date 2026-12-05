// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Streaming: which clusters are resident this frame, and in which slot.
//
// The last piece of M5's geometry pipeline, and the only one that runs *every frame*. It answers two
// questions that a rendered scene asks continuously: "how much detail does this page still need at
// this distance?" and "where does a page that just became needed go?". Both answers have to be
// stable, because the failure mode of a streaming system is not a wrong pixel - it is a wrong pixel
// that flickers.
//
// Five decisions:
//
//  * **The cut is a frontier of a threshold, not a list of LODs.** A page is selected when its own
//    screen-space error is below the pixel threshold *and* its parent's is not: the point where the
//    error crosses the threshold from above. That single rule covers every case the recursive
//    formulations enumerate (root only when even the root is fine enough, children only when the
//    parent is too coarse) and it cannot produce an overlap, because a selected page blocks its
//    descendants by construction.
//
//  * **The finest page is always drawn, even when it is too coarse.** A chain whose last level still
//    exceeds the pixel threshold - the camera flew into geometry nobody built a finer level for -
//    would otherwise select *nothing*, and an object with a hole is never the better frame. The
//    page is drawn and `CutStats::coarse` counts it, so the missing level shows up in telemetry.
//
//  * **Hysteresis, because a threshold is a knife edge.** A page that is already resident is only
//    given up when its error exceeds 125 % of the threshold, while a page that is not resident has
//    to be under 100 % to be taken. Without that band, a camera resting exactly on a LOD boundary
//    swaps two levels every frame - the classic popping that no amount of extra geometry fixes,
//    because the geometry is being *replaced* by its neighbour each frame. The band is asymmetric
//    on purpose: entering costs full detail immediately, leaving is delayed.
//
//  * **The budget is enforced by dropping, and dropping leaves a hole.** When the cut is larger than
//    the residency budget, the pages with the smallest error go first: the ones that buy the fewest
//    pixels. What is left is incomplete geometry, which is visible - but it is *bounded* work, and
//    the alternative (a frame that waits for a page to arrive) is a stall, which is worse than a
//    missing rock. `CutStats::dropped_budget` is how a telemetry line sees it happening.
//
//  * **No allocation in the frame path.** `choose_cut` writes into three caller-owned buffers: the
//    output cut, one scratch byte per page, and one slot per cut entry. `SlotTable` allocates once,
//    at construction, when the page count is known. That is the same boundary the shell's renderer
//    keeps (M6), applied to geometry: a frame path that allocates is a frame path whose worst case
//    is unbounded, and the one thing a 30 fps target cannot have is an unbounded frame.
//
//  * **A page slot is a lease, and the table is an LRU.** Loading a page into a slot is what the
//    renderer sees; the table does not care *how* the bytes arrive (this file never touches a file).
//    A page that is in this frame's cut keeps its slot and is touched; a page that is not in the cut
//    is the eviction candidate, oldest first. A cut entry that finds neither a free slot nor an
//    evictable one is `pending` - it is drawn as what it was (nothing), and counted.
//
// The LOD hierarchy itself (`parent`, `lod`, `error`) is built by the page builder below from one
// level of clusters; deeper trees come from `cluster_lod.h`, and this file neither knows nor cares
// how many levels a chain has.

#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "cluster.h"
#include "vec3.h"

namespace sculper::geometry {

inline constexpr std::uint32_t kNoPage = 0xFFFFFFFFu;
inline constexpr std::uint32_t kNoSlot = 0xFFFFFFFFu;

/// A page: a run of clusters drawn together, and the LOD node the streaming cut is computed over.
struct PageDesc {
  std::uint32_t first_cluster = 0;
  std::uint32_t cluster_count = 0;
  std::uint32_t bytes = 0;         ///< vertex + index bytes while resident
  float error = 0.0f;              ///< geometric error of this level, in object units
  Vec3 center{};                   ///< centre of the sphere the clusters' spheres span
  float radius = 0.0f;
  std::uint32_t parent = kNoPage;  ///< the coarser page this one replaces; `kNoPage` for a root
  std::uint8_t lod = 0;
  bool leaf = true;  ///< no page is finer than this one; set by `PageSet::finalize()`

  bool is_root() const { return parent == kNoPage; }
};

/// The page table of one mesh. Pages appear parents-first, which is what lets the cut be a single
/// pass: a page's parent always has a smaller index.
struct PageSet {
  std::vector<PageDesc> pages;

  std::uint64_t bytes() const {
    std::uint64_t total = 0;
    for (const PageDesc& page : pages) total += page.bytes;
    return total;
  }

  /// Marks every page that no other page refines. Parents come first, so one pass over the pages
  /// overwrites the flag of each page that has a child - no recursion and no allocation. Call this
  /// after a hierarchy has been built; `build_pages` already does.
  void finalize() {
    for (PageDesc& page : pages) page.leaf = true;
    for (const PageDesc& page : pages) {
      if (page.parent != kNoPage && page.parent < pages.size()) pages[page.parent].leaf = false;
    }
  }
};

struct PageOptions {
  std::uint32_t max_clusters = 32;  ///< 1 .. 4096
  float error = 0.0f;
};

/// Groups the clusters of one level into pages, in cluster order.
PageSet build_pages(const ClusterSet& clusters, const PageOptions& options = {});

/// Camera and screen: everything the pixel error of a page depends on.
struct StreamView {
  Vec3 position{};
  float vertical_fov = 1.0471976f;  ///< 60 degrees, in radians
  float screen_height = 1080.0f;    ///< in pixels
  float scale = 1.0f;               ///< render scale; an upscaled frame resolves less detail
  float near_distance = 0.05f;      ///< the closest a page is ever assumed to be
};

/// Pixels per object unit at one unit of distance: `height / (2 tan(fov/2))`. Everything else in
/// this file is a multiplication by this number.
inline float pixels_per_unit(const StreamView& view) {
  const float tangent = std::tan(view.vertical_fov * 0.5f);
  if (!(tangent > 0.0f)) return 0.0f;
  return view.screen_height / (2.0f * tangent);
}

/// How many pixels the error of a page at `center` covers, from the camera's position. Clamped at
/// `near_distance`, so a page the camera is inside of reports a large error rather than an infinity
/// (and a projection that divides by zero on the first frame of a fly-through).
inline float screen_space_error(float error, const Vec3& center, const StreamView& view) {
  float distance = length(center - view.position);
  if (!(distance > view.near_distance)) distance = view.near_distance;
  return error * pixels_per_unit(view) * view.scale / distance;
}

/// One entry of the frame's cut: which page, and the error that justified it.
struct PageCut {
  std::uint32_t page = kNoPage;
  float error_px = 0.0f;
};

/// What the cut did. Counters again, never silence.
struct CutStats {
  std::uint32_t selected = 0;
  std::uint32_t kept_by_hysteresis = 0;  ///< stayed because it was resident, not because it was needed
  std::uint32_t dropped_budget = 0;      ///< selected, then dropped: geometry is missing this frame
  std::uint32_t coarse = 0;              ///< drawn although too coarse: nothing finer exists
  std::uint32_t refused = 0;             ///< selected but no room in the output buffer
  std::uint64_t bytes = 0;               ///< bytes of the pages that survived the budget
};

/// How far above the threshold an already resident page may drift before it is given up. Entering
/// needs 100 % of the threshold, leaving needs 125 % - the band is what stops the swap loop.
inline constexpr float kStreamHysteresis = 0.8f;

/// Chooses this frame's cut.
///
/// `state` is scratch of `pages.pages.size()` bytes, owned by the caller; `previous` is the same
/// shape and says which pages were resident last frame (or is null on the first frame). `out` holds
/// at most `capacity` entries. Nothing here allocates, and nothing here touches a file: this is the
/// per-frame function, and it is the one place in the geometry stack that must not.
std::uint32_t choose_cut(const PageSet& pages, const StreamView& view, float threshold_px,
                         std::uint64_t budget_bytes, const std::uint8_t* previous,
                         std::uint8_t* state, PageCut* out, std::uint32_t capacity,
                         CutStats* stats);

/// What a slot assignment did.
struct SlotStats {
  std::uint32_t kept = 0;      ///< already resident, touched
  std::uint32_t loaded = 0;    ///< took a free or evicted slot
  std::uint32_t evicted = 0;
  std::uint32_t pending = 0;   ///< no slot and nothing evictable: the page waits
  std::uint32_t unknown = 0;   ///< a cut entry naming a page this table does not know
};

/// A fixed pool of page slots with LRU eviction, allocated once when the page count is known.
class SlotTable {
 public:
  SlotTable(std::uint32_t slot_capacity, std::uint32_t page_capacity);

  std::uint32_t slot_capacity() const { return static_cast<std::uint32_t>(page_of_slot_.size()); }
  std::uint32_t resident() const { return resident_; }
  /// The page in a slot, or `kNoPage` for a free one.
  std::uint32_t page_in_slot(std::uint32_t slot) const { return page_of_slot_[slot]; }
  /// The slot a page lives in, or `kNoSlot`.
  std::uint32_t slot_of_page(std::uint32_t page) const;
  std::uint64_t last_used(std::uint32_t slot) const { return used_of_slot_[slot]; }

  void clear();

  /// Gives every page of `cut` a slot (keeping the ones it had) and writes the slot per entry into
  /// `slots`, `cut_count` entries. A page that finds no slot is written as `kNoSlot`.
  void assign(const PageCut* cut, std::uint32_t cut_count, std::uint64_t frame,
              std::uint32_t* slots, SlotStats* stats);

 private:
  std::vector<std::uint32_t> page_of_slot_;
  std::vector<std::uint64_t> used_of_slot_;
  std::vector<std::uint32_t> slot_of_page_;
  std::uint32_t resident_ = 0;
};

/// Whether `page` is one of the `count` entries of `cut`. Linear on purpose: the cut is tens of
/// entries and this runs only while looking for something to evict.
inline bool cut_contains(const PageCut* cut, std::uint32_t count, std::uint32_t page) {
  for (std::uint32_t index = 0; index < count; ++index) {
    if (cut[index].page == page) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------------------------
// Implementation. Header-only because this file is the frame path: a small translation unit that
// nothing links against is one fewer thing between the renderer and the numbers below.
// ---------------------------------------------------------------------------------------------

inline PageSet build_pages(const ClusterSet& clusters, const PageOptions& options) {
  PageSet set;
  if (options.max_clusters < 1 || options.max_clusters > 4096) return set;
  if (clusters.clusters.empty()) return set;

  const std::uint32_t total = static_cast<std::uint32_t>(clusters.clusters.size());
  for (std::uint32_t first = 0; first < total; first += options.max_clusters) {
    const std::uint32_t count =
        (total - first) < options.max_clusters ? (total - first) : options.max_clusters;
    PageDesc page;
    page.first_cluster = first;
    page.cluster_count = count;
    page.error = options.error;
    page.lod = 0;

    // The page's sphere is the sphere of its clusters' spheres: centre of the bounding box of the
    // sub-spheres, radius far enough to reach every one of them. Conservative, and cheap.
    Vec3 low{};
    Vec3 high{};
    for (std::uint32_t index = 0; index < count; ++index) {
      const Cluster& cluster = clusters.clusters[first + index];
      const Vec3 extent{cluster.radius, cluster.radius, cluster.radius};
      const Vec3 cluster_low = cluster.center - extent;
      const Vec3 cluster_high = cluster.center + extent;
      if (index == 0) {
        low = cluster_low;
        high = cluster_high;
      } else {
        low = Vec3{std::min(low.x, cluster_low.x), std::min(low.y, cluster_low.y),
                   std::min(low.z, cluster_low.z)};
        high = Vec3{std::max(high.x, cluster_high.x), std::max(high.y, cluster_high.y),
                    std::max(high.z, cluster_high.z)};
      }
      page.bytes += cluster.vertex_count * static_cast<std::uint32_t>(sizeof(RenderVertex)) +
                    cluster.triangle_count * 3u * static_cast<std::uint32_t>(sizeof(std::uint32_t));
    }
    page.center = (low + high) * 0.5f;
    float radius = 0.0f;
    for (std::uint32_t index = 0; index < count; ++index) {
      const Cluster& cluster = clusters.clusters[first + index];
      radius = std::max(radius, length(cluster.center - page.center) + cluster.radius);
    }
    page.radius = radius;
    set.pages.push_back(page);
  }
  set.finalize();
  return set;
}

inline std::uint32_t choose_cut(const PageSet& pages, const StreamView& view, float threshold_px,
                                std::uint64_t budget_bytes, const std::uint8_t* previous,
                                std::uint8_t* state, PageCut* out, std::uint32_t capacity,
                                CutStats* stats) {
  CutStats local{};
  CutStats& report = stats != nullptr ? *stats : local;
  report = CutStats{};
  if (state == nullptr || out == nullptr) {
    report.refused = static_cast<std::uint32_t>(pages.pages.size());
    return 0;
  }
  if (!(threshold_px > 0.0f)) threshold_px = 1.0f;
  const float upper = threshold_px / kStreamHysteresis;

  const std::uint32_t total = static_cast<std::uint32_t>(pages.pages.size());

  // Pass 1: the frontier. `state` holds 0 = not selected, 1 = blocked by a selected ancestor,
  // 2 = selected. Parents have smaller indices, so one pass in order is a full tree walk.
  for (std::uint32_t index = 0; index < total; ++index) {
    const PageDesc& page = pages.pages[index];
    // 1 (blocked by an ancestor) and 2 (selected itself) both mean "a coarser page covers this
    // one", so a child of either must not be drawn. 3 (dropped for budget) is already dead.
    const bool blocked = page.parent != kNoPage && state[page.parent] != 0;
    const bool was_resident = previous != nullptr && previous[index] != 0;
    const float error_px = screen_space_error(page.error, page.center, view);
    const bool wants = error_px < (was_resident ? upper : threshold_px);
    // The finest page of a chain is drawn even when it is too coarse: there is nothing finer, and a
    // hole in the object is never the better answer. `coarse` counts those frames so that a camera
    // flying into a level nobody built yet is visible in the numbers and not only on the screen.
    const bool forced = page.leaf && !wants;
    if ((wants || forced) && !blocked) {
      state[index] = 2;
      if (was_resident && !(error_px < threshold_px)) ++report.kept_by_hysteresis;
      if (forced) ++report.coarse;
    } else {
      state[index] = blocked ? 1 : 0;
    }
  }

  // Pass 2: into the output buffer, in page order, so the cut is deterministic.
  std::uint32_t count = 0;
  for (std::uint32_t index = 0; index < total; ++index) {
    if (state[index] != 2) continue;
    if (count >= capacity) {
      ++report.refused;
      state[index] = 0;
      continue;
    }
    out[count].page = index;
    out[count].error_px = screen_space_error(pages.pages[index].error, pages.pages[index].center, view);
    ++count;
  }

  // Pass 3: the budget. Drop the pages that buy the fewest pixels until it fits, one per round,
  // and stop after `total` rounds - the loop is bounded even if the arithmetic is not.
  std::uint64_t bytes = 0;
  for (std::uint32_t index = 0; index < count; ++index) bytes += pages.pages[out[index].page].bytes;
  for (std::uint32_t round = 0; round < total && bytes > budget_bytes; ++round) {
    std::uint32_t worst = kNoPage;
    float worst_error = 0.0f;
    for (std::uint32_t index = 0; index < count; ++index) {
      if (state[out[index].page] != 2) continue;
      if (worst == kNoPage || out[index].error_px < worst_error) {
        worst = index;
        worst_error = out[index].error_px;
      }
    }
    if (worst == kNoPage) break;
    state[out[worst].page] = 3;
    bytes -= pages.pages[out[worst].page].bytes;
    ++report.dropped_budget;
  }

  // Pass 4: compact, keeping the page order.
  std::uint32_t written = 0;
  for (std::uint32_t index = 0; index < count; ++index) {
    if (state[out[index].page] != 2) continue;
    out[written] = out[index];
    ++written;
  }
  report.selected = written;
  report.bytes = bytes;
  return written;
}

inline SlotTable::SlotTable(std::uint32_t slot_capacity, std::uint32_t page_capacity)
    : page_of_slot_(slot_capacity, kNoPage),
      used_of_slot_(slot_capacity, 0),
      slot_of_page_(page_capacity, kNoSlot) {}

inline std::uint32_t SlotTable::slot_of_page(std::uint32_t page) const {
  if (page >= slot_of_page_.size()) return kNoSlot;
  return slot_of_page_[page];
}

inline void SlotTable::clear() {
  for (std::uint32_t& page : page_of_slot_) page = kNoPage;
  for (std::uint64_t& used : used_of_slot_) used = 0;
  for (std::uint32_t& slot : slot_of_page_) slot = kNoSlot;
  resident_ = 0;
}

inline void SlotTable::assign(const PageCut* cut, std::uint32_t cut_count, std::uint64_t frame,
                              std::uint32_t* slots, SlotStats* stats) {
  SlotStats local{};
  SlotStats& report = stats != nullptr ? *stats : local;
  report = SlotStats{};
  if (cut == nullptr || slots == nullptr) return;

  // The pages that already live somewhere keep their slot; touching them is what makes the LRU
  // know that they are still wanted this frame.
  for (std::uint32_t index = 0; index < cut_count; ++index) {
    slots[index] = kNoSlot;
    const std::uint32_t page = cut[index].page;
    if (page >= slot_of_page_.size()) {
      ++report.unknown;
      continue;
    }
    const std::uint32_t slot = slot_of_page_[page];
    if (slot == kNoSlot) continue;
    used_of_slot_[slot] = frame;
    slots[index] = slot;
    ++report.kept;
  }

  // Then the new ones: a free slot first, and when there is none, the least recently used slot that
  // holds a page this frame does not want. A page in the cut is never evicted to make room for
  // another page in the same cut - that is a swap loop, and it costs a load per frame forever.
  for (std::uint32_t index = 0; index < cut_count; ++index) {
    if (slots[index] != kNoSlot) continue;
    const std::uint32_t page = cut[index].page;
    if (page >= slot_of_page_.size()) continue;
    std::uint32_t target = kNoSlot;
    for (std::uint32_t slot = 0; slot < page_of_slot_.size(); ++slot) {
      if (page_of_slot_[slot] == kNoPage) {
        target = slot;
        break;
      }
    }
    if (target == kNoSlot) {
      std::uint64_t oldest = 0;
      for (std::uint32_t slot = 0; slot < page_of_slot_.size(); ++slot) {
        const std::uint32_t resident_page = page_of_slot_[slot];
        if (cut_contains(cut, cut_count, resident_page)) continue;
        if (target == kNoSlot || used_of_slot_[slot] < oldest) {
          target = slot;
          oldest = used_of_slot_[slot];
        }
      }
      if (target == kNoSlot) {
        ++report.pending;
        continue;
      }
      slot_of_page_[page_of_slot_[target]] = kNoSlot;
      ++report.evicted;
      --resident_;
    }
    page_of_slot_[target] = page;
    used_of_slot_[target] = frame;
    slot_of_page_[page] = target;
    ++resident_;
    slots[index] = target;
    ++report.loaded;
  }
}

}  // namespace sculper::geometry
