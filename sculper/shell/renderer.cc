// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Implementation of the shell's draw layer. The header states the rules; this file keeps them,
// and the comments explain the arithmetic that is easy to get subtly wrong: damage subtraction,
// the layer ordering, and the batch boundary.

#include "renderer.h"

#include <algorithm>
#include <cstring>

namespace sculper::shell {
namespace {

std::int32_t min32(std::int32_t left, std::int32_t right) { return left < right ? left : right; }
std::int32_t max32(std::int32_t left, std::int32_t right) { return left > right ? left : right; }

/// Split `rect` into the parts that are *not* covered by `hole`. At most four pieces, and every
/// piece is disjoint from `hole` - which is what makes the damage region's area exact.
///
/// Order: above, below, left, right. The left and right pieces are clipped to the vertical band
/// of the hole, so they cannot overlap the top and bottom pieces.
std::uint32_t subtract(const Rect& rect, const Rect& hole, Rect out[4]) {
  if (rect.empty() || hole.empty() || !overlaps(rect, hole)) {
    out[0] = rect;
    return rect.empty() ? 0 : 1;
  }
  const std::int32_t top = min32(hole.y, rect.bottom());
  const std::int32_t bottom = max32(hole.bottom(), rect.y);
  std::uint32_t count = 0;
  const Rect above{rect.x, rect.y, rect.w, top - rect.y};
  if (!above.empty()) out[count++] = above;
  const Rect below{rect.x, bottom, rect.w, rect.bottom() - bottom};
  if (!below.empty()) out[count++] = below;
  const std::int32_t band_top = max32(rect.y, hole.y);
  const std::int32_t band_bottom = min32(rect.bottom(), hole.bottom());
  const std::int32_t band_height = band_bottom - band_top;
  if (band_height > 0) {
    const Rect left{rect.x, band_top, hole.x - rect.x, band_height};
    if (!left.empty()) out[count++] = left;
    const Rect right{hole.right(), band_top, rect.right() - hole.right(), band_height};
    if (!right.empty()) out[count++] = right;
  }
  return count;
}

std::uint8_t channel(std::uint32_t numerator, std::uint32_t denominator) {
  if (denominator == 0) return 0;
  const std::uint32_t value = (numerator + denominator / 2) / denominator;
  return static_cast<std::uint8_t>(value > 255 ? 255 : value);
}

}  // namespace

Rgba blend(const Rgba& top, const Rgba& bottom) {
  if (top.a == 255) return top;
  if (top.a == 0) return bottom;
  // Straight (non-premultiplied) source-over in 8-bit integer arithmetic: an overlay colour in a
  // UI has no more precision than this, and floating point here would make the result depend on
  // the FPU's rounding mode for a value that ends up in an 8-bit target anyway.
  const std::uint32_t top_a = top.a;
  const std::uint32_t bottom_a = bottom.a;
  const std::uint32_t out_a = top_a + bottom_a * (255 - top_a) / 255;
  if (out_a == 0) return Rgba{0, 0, 0, 0};
  const std::uint32_t denominator = out_a * 255;
  Rgba out;
  for (std::uint32_t i = 0; i < 3; ++i) {
    const std::uint32_t t = i == 0 ? top.r : (i == 1 ? top.g : top.b);
    const std::uint32_t b = i == 0 ? bottom.r : (i == 1 ? bottom.g : bottom.b);
    const std::uint32_t numerator = t * top_a * 255 + b * bottom_a * (255 - top_a);
    const std::uint8_t value = channel(numerator, denominator);
    if (i == 0) out.r = value;
    if (i == 1) out.g = value;
    if (i == 2) out.b = value;
  }
  out.a = static_cast<std::uint8_t>(out_a > 255 ? 255 : out_a);
  return out;
}

Rect intersect(const Rect& left, const Rect& right) {
  if (left.empty() || right.empty()) return Rect{};
  const std::int32_t x = max32(left.x, right.x);
  const std::int32_t y = max32(left.y, right.y);
  const std::int32_t right_edge = min32(left.right(), right.right());
  const std::int32_t bottom_edge = min32(left.bottom(), right.bottom());
  if (right_edge <= x || bottom_edge <= y) return Rect{};
  return Rect{x, y, right_edge - x, bottom_edge - y};
}

Rect unite(const Rect& left, const Rect& right) {
  if (left.empty()) return right;
  if (right.empty()) return left;
  const std::int32_t x = min32(left.x, right.x);
  const std::int32_t y = min32(left.y, right.y);
  const std::int32_t right_edge = max32(left.right(), right.right());
  const std::int32_t bottom_edge = max32(left.bottom(), right.bottom());
  return Rect{x, y, right_edge - x, bottom_edge - y};
}

bool overlaps(const Rect& left, const Rect& right) { return !intersect(left, right).empty(); }

bool contains(const Rect& outer, const Rect& inner) {
  if (inner.empty()) return true;
  if (outer.empty()) return false;
  return outer.x <= inner.x && outer.y <= inner.y && outer.right() >= inner.right() &&
         outer.bottom() >= inner.bottom();
}

std::int64_t area(const Rect& rect) {
  if (rect.empty()) return 0;
  return static_cast<std::int64_t>(rect.w) * static_cast<std::int64_t>(rect.h);
}

// ---------------------------------------------------------------------------------------------
// DisplayList
// ---------------------------------------------------------------------------------------------

DisplayList::DisplayList(Item* items, ItemId* ids, std::uint32_t capacity)
    : items_(items), ids_(ids), capacity_(capacity) {
  if (ids_ != nullptr) {
    std::memset(ids_, 0, sizeof(ItemId) * static_cast<std::size_t>(capacity_));
  }
}

void DisplayList::reset() {
  if (ids_ != nullptr) {
    std::memset(ids_, 0, sizeof(ItemId) * static_cast<std::size_t>(capacity_));
  }
  size_ = 0;
  dropped_ = 0;
  removed_ = 0;
}

ItemId DisplayList::add(const Item& item) {
  if (items_ == nullptr || ids_ == nullptr) {
    ++dropped_;
    return kNoItem;
  }
  for (std::uint32_t slot = 0; slot < capacity_; ++slot) {
    if (ids_[slot] != kNoItem) continue;
    // The generation makes a reused slot answer to a new id only: a widget that kept the old one
    // gets `false` from update() instead of silently repainting somebody else's rectangle.
    const std::uint32_t generation = next_generation_ & 0xFFFFu;
    next_generation_ = generation + 1;
    const ItemId id = (generation << 16) | (slot + 1);
    items_[slot] = item;
    ids_[slot] = id;
    ++size_;
    return id;
  }
  ++dropped_;
  return kNoItem;
}

std::uint32_t DisplayList::slot_of(ItemId id) const {
  const std::uint32_t slot = (id & kIndexMask) == 0 ? 0xFFFFFFFFu : (id & kIndexMask) - 1;
  if (id == kNoItem || slot >= capacity_ || ids_ == nullptr) return 0xFFFFFFFFu;
  return ids_[slot] == id ? slot : 0xFFFFFFFFu;
}

bool DisplayList::update(ItemId id, const Item& item) {
  const std::uint32_t slot = slot_of(id);
  if (slot == 0xFFFFFFFFu) return false;
  items_[slot] = item;
  return true;
}

bool DisplayList::set_visible(ItemId id, bool visible) {
  const std::uint32_t slot = slot_of(id);
  if (slot == 0xFFFFFFFFu) return false;
  items_[slot].visible = visible;
  return true;
}

bool DisplayList::remove(ItemId id) {
  const std::uint32_t slot = slot_of(id);
  if (slot == 0xFFFFFFFFu) return false;
  ids_[slot] = kNoItem;
  items_[slot] = Item{};
  --size_;
  ++removed_;
  return true;
}

const Item* DisplayList::find(ItemId id) const {
  const std::uint32_t slot = slot_of(id);
  return slot == 0xFFFFFFFFu ? nullptr : &items_[slot];
}

const Item* DisplayList::item_at(std::uint32_t slot) const {
  if (ids_ == nullptr || slot >= capacity_ || ids_[slot] == kNoItem) return nullptr;
  return &items_[slot];
}

ItemId DisplayList::id_at(std::uint32_t slot) const {
  if (ids_ == nullptr || slot >= capacity_) return kNoItem;
  return ids_[slot];
}

Rect DisplayList::bounds() const {
  Rect result{};
  for (std::uint32_t slot = 0; slot < capacity_; ++slot) {
    const Item* item = item_at(slot);
    if (item == nullptr || !item->visible || item->rect.empty()) continue;
    result = unite(result, item->rect);
  }
  return result;
}

// ---------------------------------------------------------------------------------------------
// Damage
// ---------------------------------------------------------------------------------------------

Damage::Damage(std::uint32_t max_rects)
    : max_rects_(std::clamp(max_rects, 1u, kMaxRects)) {}

void Damage::clear() {
  count_ = 0;
  full_ = false;
}

void Damage::add_full(const Rect& surface) {
  rects_[0] = surface;
  count_ = surface.empty() ? 0 : 1;
  full_ = !surface.empty();
}

void Damage::collapse(const Rect& extra) {
  Rect box = extra;
  for (std::uint32_t i = 0; i < count_; ++i) box = unite(box, rects_[i]);
  rects_[0] = box;
  count_ = box.empty() ? 0 : 1;
  ++collapsed_;
}

void Damage::add(const Rect& rect) {
  if (rect.empty() || full_) return;
  if (count_ == 0) {
    rects_[0] = rect;
    count_ = 1;
    return;
  }

  // Subtract every existing rectangle from the new one: the pieces left over are the part of
  // `rect` that is not drawn yet.
  //
  // The buffer is sized at `kMaxRects * 4` = 32 pieces, and that is not a guess: with at most 8
  // disjoint rectangles there are at most 8 horizontal and vertical cut lines, so the new
  // rectangle can be divided into at most (h+1)(v+1) cells with h+v <= 8 - and the largest such
  // product is 25, at h = v = 4. The two `kMaxRects * 4` guards below therefore cannot truncate a
  // real arrangement; they exist so that a future increase of kMaxRects without redoing this
  // arithmetic fails towards `collapse()` (over-coverage, a repaint too many) instead of towards
  // dropping a piece (a hole nobody repaints).
  Rect pieces[kMaxRects * 4];
  std::uint32_t piece_count = 0;
  pieces[piece_count++] = rect;
  for (std::uint32_t i = 0; i < count_ && piece_count < kMaxRects * 4; ++i) {
    Rect next[kMaxRects * 4];
    std::uint32_t next_count = 0;
    for (std::uint32_t p = 0; p < piece_count; ++p) {
      Rect split[4];
      const std::uint32_t split_count = subtract(pieces[p], rects_[i], split);
      for (std::uint32_t s = 0; s < split_count && next_count < kMaxRects * 4; ++s) {
        next[next_count++] = split[s];
      }
    }
    std::memcpy(pieces, next, sizeof(Rect) * next_count);
    piece_count = next_count;
    if (piece_count == 0) return;  // already covered, nothing new to redraw
  }

  if (count_ + piece_count > max_rects_) {
    collapse(rect);
    return;
  }
  for (std::uint32_t p = 0; p < piece_count; ++p) rects_[count_++] = pieces[p];
}

std::int64_t Damage::area() const {
  std::int64_t total = 0;
  for (std::uint32_t i = 0; i < count_; ++i) total += sculper::shell::area(rects_[i]);
  return total;
}

std::uint32_t Damage::coverage_permille(const Rect& surface) const {
  if (full_) return 1000;
  const std::int64_t surface_area = sculper::shell::area(surface);
  if (surface_area <= 0) return 0;
  const std::int64_t covered = area() * 1000 / surface_area;
  return static_cast<std::uint32_t>(covered > 1000 ? 1000 : covered);
}

// ---------------------------------------------------------------------------------------------
// Plan and build
// ---------------------------------------------------------------------------------------------

bool Plan::bind(Quad* quad_storage, std::uint32_t quad_storage_count, Batch* batch_storage,
                std::uint32_t batch_storage_count) {
  if (quad_storage == nullptr || batch_storage == nullptr || quad_storage_count == 0 ||
      batch_storage_count == 0) {
    quads = nullptr;
    batches = nullptr;
    quad_capacity = 0;
    batch_capacity = 0;
    return false;
  }
  quads = quad_storage;
  batches = batch_storage;
  quad_capacity = quad_storage_count;
  batch_capacity = batch_storage_count;
  reset();
  return true;
}

void Plan::reset() {
  quad_count = 0;
  batch_count = 0;
  stats = DrawStats{};
}

namespace {

/// Stable insertion sort by layer. Stable because two quads on the same layer must keep the order
/// the list gave them: a background drawn after its label is not a rendering detail, it is a
/// missing label.
void sort_by_layer(Quad* quads, std::uint32_t count) {
  for (std::uint32_t i = 1; i < count; ++i) {
    const Quad moving = quads[i];
    std::uint32_t j = i;
    while (j > 0 && quads[j - 1].layer > moving.layer) {
      quads[j] = quads[j - 1];
      --j;
    }
    quads[j] = moving;
  }
}

}  // namespace

bool build(const DisplayList& list, const Damage& damage, const Rect& surface, Plan& plan) {
  plan.reset();
  if (plan.quads == nullptr || plan.batches == nullptr) return false;

  plan.stats.damage_rects = damage.count();
  plan.stats.full_damage = damage.full();
  plan.stats.damage_permille = damage.full() ? 1000 : damage.coverage_permille(surface);

  const bool everything = damage.full();
  if (!everything && damage.empty()) return true;  // nothing changed: the frame draws nothing

  // Damage is clipped to the surface once, so every later test is a single intersection.
  Rect holes[Damage::kMaxRects];
  std::uint32_t hole_count = 0;
  if (!everything) {
    for (std::uint32_t i = 0; i < damage.count(); ++i) {
      const Rect clipped = intersect(damage.rect(i), surface);
      if (!clipped.empty()) holes[hole_count++] = clipped;
    }
    if (hole_count == 0) return true;
  }

  for (std::uint32_t slot = 0; slot < list.capacity(); ++slot) {
    const Item* item = list.item_at(slot);
    if (item == nullptr || !item->visible) continue;
    ++plan.stats.items;
    if (item->rect.empty()) continue;
    if (!everything) {
      bool inside = false;
      for (std::uint32_t i = 0; i < hole_count && !inside; ++i) {
        inside = overlaps(item->rect, holes[i]);
      }
      if (!inside) {
        ++plan.stats.culled;
        continue;
      }
    }
    if (plan.quad_count >= plan.quad_capacity) {
      ++plan.stats.refused;
      continue;
    }
    // A radius larger than half the shorter side is a pill, not a smaller rectangle: clamping
    // here keeps the shader's `min` honest and the batch key canonical. A sprite has no corners
    // to round, so its radius is forced to zero rather than left as a value nobody reads.
    const std::uint16_t longest =
        static_cast<std::uint16_t>(std::min(min32(item->rect.w, item->rect.h) / 2, 65535));
    std::uint16_t radius = item->radius > longest ? longest : item->radius;
    if (!item->source.empty()) radius = 0;
    Quad& quad = plan.quads[plan.quad_count++];
    quad.rect = item->rect;
    quad.source = item->source;
    quad.color = item->color;
    quad.radius = radius;
    quad.layer = item->layer;
    quad.atlas = item->source.empty() ? 0 : item->atlas;
    quad.item = list.id_at(slot);
  }

  plan.stats.quads = plan.quad_count;
  if (plan.quad_count == 0) return true;
  sort_by_layer(plan.quads, plan.quad_count);

  // Batch: a new draw call whenever the batch key changes, and also when a batch would exceed the
  // per-batch quad limit - a driver that gets 4096 quads in one call may retire it slowly, and a
  // fixed limit is one number to look at when that happens.
  Batch* current = nullptr;
  for (std::uint32_t i = 0; i < plan.quad_count; ++i) {
    const Quad& quad = plan.quads[i];
    const bool fresh = current == nullptr || quad.color != current->color ||
                       quad.radius != current->radius || quad.layer != current->layer ||
                       quad.atlas != current->atlas || current->count >= Plan::kMaxBatchQuads;
    if (fresh) {
      if (plan.batch_count >= plan.batch_capacity) {
        plan.stats.refused += plan.quad_count - i;
        plan.quad_count = i;
        break;
      }
      current = &plan.batches[plan.batch_count++];
      current->color = quad.color;
      current->radius = quad.radius;
      current->layer = quad.layer;
      current->atlas = quad.atlas;
      current->first = i;
      current->count = 0;
      current->scissor = Rect{};
    }
    current->count += 1;
    current->scissor = unite(current->scissor, intersect(quad.rect, surface));
  }
  plan.stats.batches = plan.batch_count;
  plan.stats.quads = plan.quad_count;
  return true;
}

void submit(const Plan& plan, const Rect& surface, bool clear, CommandSink& sink) {
  sink.begin(surface, clear);
  for (std::uint32_t i = 0; i < plan.batch_count; ++i) {
    sink.batch(plan.batches[i], plan.quads);
  }
  sink.end();
}

}  // namespace sculper::shell
