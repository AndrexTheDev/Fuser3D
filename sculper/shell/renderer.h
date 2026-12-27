// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The shell's draw layer: a retained display list, a damage region, and the command stream a
// backend turns into draw calls.
//
// Purpose: docs/03 §6 asks for four things of the Shell - a retained display list so a frame
// does not re-layout, damage rectangles so idle costs nothing, batched text/icon draws, and theme
// tokens instead of literal colours. Everything that decides *what* gets drawn lives here; the
// backend only receives batches. That split is what makes the layer testable without a GPU: the
// tests below compare command streams, not pixels, and a golden image can only ever say "the
// picture changed", never "the Outliner emitted 200 batches instead of 3".
//
// Design decisions:
//
//  * **Retained, not rebuilt.** A `DisplayList` survives frames; a widget updates its item by id
//    when its state changes. The list owns no strings, no callbacks and no tree - the editor
//    keeps its own structure and hands over rectangles. Rebuilding a display list every frame is
//    how an idle application ends up using a core.
//
//  * **No allocation in the frame path.** Item storage, quad storage and the batch array are
//    caller-provided. A list that is full refuses an item and counts the refusal; a plan that is
//    full refuses quads and says so in `DrawStats`. Both are visible numbers, not a crash and not
//    a silent drop.
//
//  * **Damage is a region, not a list of guesses.** Overlapping rectangles are subtracted from
//    each other, so the region is disjoint and its area is exact. Above `max_rects` the region
//    collapses into one bounding rectangle - redrawing more than necessary is a cost, missing a
//    pixel is a bug, and the collapse errs on the safe side.
//
//  * **Batching is a strict ordering, not a sort by colour.** Items are drawn in `layer` order
//    (then insertion order), and neighbours sharing colour, radius and layer become one batch.
//    Reordering by colour alone would change what overlaps what - a UI drawn in the wrong order
//    is not a faster UI, it is a wrong one.
//
//  * **Colours come from tokens** (docs/05 §9). The layer takes `Rgba` values and never a hex
//    literal: where a colour comes from is `btheme_assignments.h`'s business, and that is what
//    makes a theme switch a data change instead of a code change.
//
//  * **Text is not here yet.** Glyph runs join the same batching once the font atlas exists
//    (`sculper/shell/text/font.h`, M6); the `Batch` key already reserves the atlas field so that
//    adding text does not change the command stream's shape.

#pragma once

#include <cstddef>
#include <cstdint>

namespace sculper::shell {

/// One colour, four channels, in that order. A std::uint32_t would be one byte cheaper and one
/// channel-order bug richer: `0xFF0000FF` is red in one convention and blue in the other.
struct Rgba {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;
};

constexpr bool operator==(const Rgba& left, const Rgba& right) {
  return left.r == right.r && left.g == right.g && left.b == right.b && left.a == right.a;
}
constexpr bool operator!=(const Rgba& left, const Rgba& right) { return !(left == right); }

/// Premultiplied blend of `top` over `bottom`, integer only. Used when a theme token carries
/// alpha (a hover overlay) and the layer has to know the resulting colour for batching.
Rgba blend(const Rgba& top, const Rgba& bottom);

/// An axis-aligned pixel rectangle, half-open: [x, x+w) x [y, y+h). Integer pixels on purpose -
/// a UI that lands on half pixels is blurry at 100 % and wrong at 125 %.
struct Rect {
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::int32_t w = 0;
  std::int32_t h = 0;

  constexpr bool empty() const { return w <= 0 || h <= 0; }
  constexpr std::int32_t right() const { return x + w; }
  constexpr std::int32_t bottom() const { return y + h; }
};

constexpr bool operator==(const Rect& left, const Rect& right) {
  return left.x == right.x && left.y == right.y && left.w == right.w && left.h == right.h;
}

Rect intersect(const Rect& left, const Rect& right);
Rect unite(const Rect& left, const Rect& right);
bool overlaps(const Rect& left, const Rect& right);
bool contains(const Rect& outer, const Rect& inner);
std::int64_t area(const Rect& rect);

/// One drawable rectangle. `radius` rounds all four corners; it is clamped to half the shorter
/// side, so an oversized radius is a pill, never a negative extent.
///
/// `source` is the atlas region to sample and `atlas` names the page; an empty `source` means a
/// solid fill. Text and icons use the same item type as panels, which is the point of the atlas -
/// one command stream, not a second renderer for glyphs.
struct Item {
  Rect rect{};
  Rgba color{};
  std::uint16_t radius = 0;
  std::uint16_t layer = 0;
  Rect source{};             ///< atlas region in pixels; empty = solid fill
  std::uint32_t atlas = 0;   ///< atlas page id; 0 = none (solid)
  bool visible = true;
};

using ItemId = std::uint32_t;
inline constexpr ItemId kNoItem = 0;

/// Identifies a display-list slot across frames: index in the low 16 bits, generation above it.
/// A stale id (the slot was removed and reused) names nothing, which is exactly what a widget
/// that was destroyed between two frames deserves.
///
/// The limit, stated instead of discovered: the generation is 16 bits, so an id is unique among
/// the items added in any window of 65 536 additions. An id held longer than that can, in the
/// one case where the same slot comes back with the same generation, answer to a different item.
/// At a thousand items per frame that is a minute of frames; no widget keeps an id that long, and
/// the alternative - a 64-bit id - doubles the storage of the only array the caller owns.
constexpr std::uint32_t kIndexMask = 0xFFFFu;

class DisplayList {
 public:
  /// Storage is the caller's: two arrays of `capacity` entries, both zero-initialised for the
  /// ids. Ids start at 1 so that `kNoItem` is never a valid one, and a slot's id carries a
  /// generation so a removed item's id does not come back to life when its slot is reused.
  DisplayList(Item* items, ItemId* ids, std::uint32_t capacity);

  DisplayList(const DisplayList&) = delete;
  DisplayList& operator=(const DisplayList&) = delete;
  /// Moving is copying three pointers - the list owns no storage, the caller does. A window that
  /// resizes hands the same arrays to a new list, and that is a move, not an allocation.
  DisplayList(DisplayList&&) noexcept = default;
  DisplayList& operator=(DisplayList&&) noexcept = default;

  /// Empties the list and keeps the storage. The generation counter deliberately keeps counting: an
  /// id from before the reset must name nothing afterwards, or a widget that was destroyed by the
  /// reset would repaint the item that took its slot.
  void reset();

  /// Append an item, or return `kNoItem` when the list is full (counted in `dropped()`).
  ItemId add(const Item& item);

  /// Change an item in place. Returns false for an unknown or removed id.
  bool update(ItemId id, const Item& item);
  bool set_visible(ItemId id, bool visible);
  bool remove(ItemId id);

  const Item* find(ItemId id) const;
  /// The item a slot currently holds, or nullptr for a free slot. Renderers use this to walk the
  /// list without caring about ids.
  const Item* item_at(std::uint32_t slot) const;
  ItemId id_at(std::uint32_t slot) const;

  std::uint32_t capacity() const { return capacity_; }
  std::uint32_t size() const { return size_; }
  std::uint32_t dropped() const { return dropped_; }
  std::uint32_t removed() const { return removed_; }

  /// The bounding box of every visible item, or an empty rect. Cheap enough to recompute when a
  /// frame asks for it, and it keeps `Damage` from having to trust the caller's bookkeeping.
  Rect bounds() const;

 private:
  std::uint32_t slot_of(ItemId id) const;

  Item* items_ = nullptr;
  ItemId* ids_ = nullptr;
  std::uint32_t capacity_ = 0;
  std::uint32_t size_ = 0;
  std::uint32_t dropped_ = 0;
  std::uint32_t removed_ = 0;
  std::uint32_t next_generation_ = 1;
};

/// The region that has to be redrawn this frame.
///
/// Rectangles are kept disjoint by subtracting each new rectangle from the existing ones, so the
/// area is exact rather than an over-estimate that turns every small change into a full redraw.
/// Above `max_rects` pieces the region collapses to one bounding rectangle; `collapsed()` counts
/// how often that happened, because constant collapsing is the signal that the caller is
/// invalidating too finely.
class Damage {
 public:
  static constexpr std::uint32_t kMaxRects = 8;

  explicit Damage(std::uint32_t max_rects = kMaxRects);

  /// Add a rectangle. Empty rectangles are ignored; a full region swallows everything after it.
  void add(const Rect& rect);

  /// Mark the whole surface dirty, e.g. after a resize or a theme switch.
  void add_full(const Rect& surface);

  void clear();

  bool empty() const { return count_ == 0 || full_; }
  bool full() const { return full_; }
  std::uint32_t count() const { return count_; }
  const Rect& rect(std::uint32_t index) const { return rects_[index]; }
  std::uint32_t collapsed() const { return collapsed_; }

  /// Exact, because the pieces are disjoint.
  std::int64_t area() const;

  /// Covered fraction in permille, computed against `surface`. 1000 means "all of it".
  std::uint32_t coverage_permille(const Rect& surface) const;

 private:
  void collapse(const Rect& extra);

  Rect rects_[kMaxRects]{};
  std::uint32_t count_ = 0;
  std::uint32_t max_rects_ = kMaxRects;
  bool full_ = false;
  std::uint32_t collapsed_ = 0;
};

/// Where a command stream goes. The RHI backend implements it; tests record it.
class CommandSink {
 public:
  virtual ~CommandSink() = default;
  virtual void begin(const Rect& surface, bool clear) = 0;
  virtual void batch(const struct Batch& batch, const struct Quad* quads) = 0;
  virtual void end() = 0;
};

/// One quad in draw order. The item id is kept so a debugging backend can name what it drew.
struct Quad {
  Rect rect{};
  Rect source{};  ///< atlas region, empty for a solid fill
  Rgba color{};
  std::uint16_t radius = 0;
  std::uint16_t layer = 0;
  std::uint32_t atlas = 0;
  ItemId item = kNoItem;
};

/// A run of quads a single draw call can cover: same atlas page, colour, corner radius, layer
/// and scissor. The individual source rectangles differ inside a batch - that is exactly what an
/// atlas is for - so `source` is a per-quad field and not part of the batch key.
struct Batch {
  Rgba color{};
  std::uint16_t radius = 0;
  std::uint16_t layer = 0;
  std::uint32_t atlas = 0;
  Rect scissor{};
  std::uint32_t first = 0;  ///< index into the plan's quad array
  std::uint32_t count = 0;
};

struct DrawStats {
  std::uint32_t items = 0;          ///< visible items the build looked at (0 when nothing changed)
  std::uint32_t culled = 0;         ///< inside the list, outside the damage region
  std::uint32_t quads = 0;          ///< quads that reached the command stream
  std::uint32_t batches = 0;        ///< draw calls the stream asks for
  std::uint32_t refused = 0;        ///< quads dropped because the plan's storage was full
  std::uint32_t damage_rects = 0;
  std::uint32_t damage_permille = 0;
  bool full_damage = false;

  /// Bytes a backend would read for the quads: the number that decides whether the CPU side of
  /// the Shell is cheap, so it is part of the stats and not a guess.
  std::size_t quad_bytes() const { return static_cast<std::size_t>(quads) * sizeof(Quad); }
};

/// The renderer's whole output: quads, the batches over them, and what happened on the way.
///
/// Sized once by the caller. 4096 quads is roughly a dense Outliner plus a Properties editor at
/// 100 %; an editor that needs more reports `refused`, and the number shows up in the overlay
/// rather than in a frame that silently lost a row.
struct Plan {
  static constexpr std::uint32_t kMaxQuads = 4096;
  static constexpr std::uint32_t kMaxBatches = 512;
  static constexpr std::uint32_t kMaxBatchQuads = 256;

  Quad* quads = nullptr;
  std::uint32_t quad_capacity = 0;
  Batch* batches = nullptr;
  std::uint32_t batch_capacity = 0;
  std::uint32_t quad_count = 0;
  std::uint32_t batch_count = 0;
  DrawStats stats{};

  /// Bind caller-provided storage. Returns false when either capacity is zero.
  bool bind(Quad* quad_storage, std::uint32_t quad_storage_count, Batch* batch_storage,
            std::uint32_t batch_storage_count);

  void reset();
};

/// Build the command stream for `damage` over `list` into `plan`.
///
/// Returns false only when the plan cannot hold anything at all (unbound storage). Everything else
/// - a full plan, a full list - is a `DrawStats` number, because a frame that draws 4000 of 4096
/// quads is a frame that happened.
bool build(const DisplayList& list, const Damage& damage, const Rect& surface, Plan& plan);

/// Feed a plan to a sink, which is what a backend does with it.
void submit(const Plan& plan, const Rect& surface, bool clear, CommandSink& sink);

}  // namespace sculper::shell
