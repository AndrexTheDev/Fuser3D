// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pass submission. The order is the graph's, the barriers are the planner's, the textures are the
// pool's; this file only makes sure the three agree and that a refusal is a refusal.

#include "../graph/submit.h"

#include <algorithm>

namespace sculper::graph {

namespace {

constexpr std::size_t kNever = static_cast<std::size_t>(-1);

bool contains(const std::vector<ResourceId>& list, ResourceId resource) {
  return std::find(list.begin(), list.end(), resource) != list.end();
}

}  // namespace

rhi::TextureHandle transient_handle(const PassContext& context, ResourceId resource) {
  if (context.transients == nullptr) {
    return {};
  }
  for (std::size_t i = 0; i < context.transient_count; ++i) {
    if (context.transients[i].resource == resource) {
      return context.transients[i].handle;
    }
  }
  return {};
}

bool FrameSubmitter::declare(PassIndex pass, ResourceId resource, Access access) {
  if (resource == kInvalidResource || access == Access::Undefined || pass >= kMaxPasses) {
    return false;
  }
  for (const Declaration& existing : declarations_) {
    if (existing.pass == pass && existing.resource == resource) {
      // The first declaration stands. A second, different one is a caller bug; saying so here is
      // cheaper than a barrier for the wrong usage.
      return existing.access == access;
    }
  }
  declarations_.push_back(Declaration{pass, resource, access});
  return true;
}

bool FrameSubmitter::declare_transient(ResourceId resource, const rhi::TextureDesc& desc,
                                       rhi::Priority priority) {
  if (resource == kInvalidResource || desc.width == 0 || desc.height == 0) {
    return false;
  }
  for (const TransientRequest& existing : transients_) {
    if (existing.resource == resource) {
      return false;
    }
  }
  transients_.push_back(TransientRequest{resource, desc, priority});
  return true;
}

bool FrameSubmitter::bind(PassIndex pass, PassBody body, void* user) {
  if (pass >= kMaxPasses) {
    return false;
  }
  for (Binding& existing : bindings_) {
    if (existing.pass == pass) {
      existing.body = body;
      existing.user = user;
      return true;
    }
  }
  bindings_.push_back(Binding{pass, body, user});
  return true;
}

void FrameSubmitter::select(const std::vector<PassIndex>& selection) {
  selection_ = selection;
  filtered_ = true;
}

void FrameSubmitter::select_all() {
  selection_.clear();
  filtered_ = false;
}

bool FrameSubmitter::selected(PassIndex pass) const {
  if (!filtered_) {
    return true;
  }
  return std::find(selection_.begin(), selection_.end(), pass) != selection_.end();
}

const FrameSubmitter::Binding* FrameSubmitter::find_binding(PassIndex pass) const {
  for (const Binding& binding : bindings_) {
    if (binding.pass == pass) {
      return &binding;
    }
  }
  return nullptr;
}

const FrameSubmitter::TransientRequest* FrameSubmitter::find_transient(ResourceId resource) const {
  for (const TransientRequest& request : transients_) {
    if (request.resource == resource) {
      return &request;
    }
  }
  return nullptr;
}

bool FrameSubmitter::declares(PassIndex pass, ResourceId resource) const {
  for (const Declaration& declaration : declarations_) {
    if (declaration.pass == pass && declaration.resource == resource) {
      return true;
    }
  }
  return false;
}

bool FrameSubmitter::matches(const FrameGraph& graph, PassIndex pass, ResourceId resource,
                             Access access) const {
  return is_write(access) ? contains(graph.writes(pass), resource)
                          : contains(graph.reads(pass), resource);
}

void FrameSubmitter::reset() {
  declarations_.clear();
  bindings_.clear();
  transients_.clear();
  selection_.clear();
  filtered_ = false;
  planner_.reset();
  stats_ = SubmitStats{};
  barriers_.clear();
  bindings_this_frame_.clear();
  transient_first_.clear();
  transient_last_.clear();
}

const SubmitStats& FrameSubmitter::submit(const FrameGraph& graph, PassSink& sink,
                                          std::uint64_t frame, TransientPool* pool) {
  stats_ = SubmitStats{};
  planner_.reset();
  barriers_.clear();
  bindings_this_frame_.clear();

  const std::vector<PassIndex>& order = graph.order();
  stats_.passes = static_cast<std::uint32_t>(order.size());

  // Where each transient is first and last used. The graph already decided that order, so this is
  // the exact lifetime - and the reason two targets can share one texture.
  transient_first_.assign(transients_.size(), kNever);
  transient_last_.assign(transients_.size(), kNever);
  for (std::size_t position = 0; position < order.size(); ++position) {
    if (!selected(order[position])) {
      continue;
    }
    for (std::size_t t = 0; t < transients_.size(); ++t) {
      for (const Declaration& declaration : declarations_) {
        if (declaration.pass == order[position] &&
            declaration.resource == transients_[t].resource) {
          if (transient_first_[t] == kNever) {
            transient_first_[t] = position;
          }
          transient_last_[t] = position;
        }
      }
    }
  }
  for (std::size_t t = 0; t < transients_.size(); ++t) {
    if (transient_first_[t] == kNever) {
      stats_.unused_transients = stats_.unused_transients + 1u;
    }
  }

  for (std::size_t position = 0; position < order.size(); ++position) {
    const PassIndex pass = order[position];
    if (!selected(pass)) {
      // Dropped by the budget: no barriers, no textures, no body.
      stats_.skipped = stats_.skipped + 1u;
      continue;
    }

    // 1. Acquire the transient textures this pass is the first to use. A refusal means the pass
    //    cannot run at all: rendering into a texture that does not exist is not a degraded frame,
    //    it is a wrong one.
    bool denial = false;
    if (pool != nullptr) {
      for (std::size_t t = 0; t < transients_.size(); ++t) {
        if (transient_first_[t] != position) {
          continue;
        }
        const rhi::TextureHandle handle =
            pool->acquire(transients_[t].desc, transients_[t].priority);
        if (!handle) {
          stats_.transient_denials = stats_.transient_denials + 1u;
          denial = true;
          continue;
        }
        stats_.transient_acquires = stats_.transient_acquires + 1u;
        bindings_this_frame_.push_back(TransientBinding{transients_[t].resource, handle});
      }
    }

    // 2. Plan and emit the barriers, but only for a pass that will actually run.
    barriers_.clear();
    if (!denial) {
      for (const Declaration& declaration : declarations_) {
        if (declaration.pass != pass) {
          continue;
        }
        stats_.accesses = stats_.accesses + 1u;
        if (!matches(graph, pass, declaration.resource, declaration.access)) {
          stats_.mismatched = stats_.mismatched + 1u;
          continue;
        }
        planner_.plan(declaration.resource, declaration.access, pass, barriers_);
      }
      for (const ResourceId resource : graph.reads(pass)) {
        if (!declares(pass, resource)) {
          stats_.undeclared = stats_.undeclared + 1u;
        }
      }
      for (const ResourceId resource : graph.writes(pass)) {
        if (!declares(pass, resource)) {
          stats_.undeclared = stats_.undeclared + 1u;
        }
      }
    }

    // 3. Run the pass: transitions, then the backend's begin/body/end.
    if (!denial) {
      for (const Barrier& barrier : barriers_) {
        sink.barrier(barrier, pass);
        stats_.barriers = stats_.barriers + 1u;
      }

      PassContext context{};
      context.pass = pass;
      context.name = graph.name(pass);
      context.frame = frame;
      context.barriers = barriers_.data();
      context.barrier_count = barriers_.size();
      context.transients = bindings_this_frame_.data();
      context.transient_count = bindings_this_frame_.size();

      if (sink.begin_pass(context)) {
        if (const Binding* binding = find_binding(pass); binding != nullptr && binding->body != nullptr) {
          binding->body(context, binding->user);
        }
        sink.end_pass(context);
        stats_.executed = stats_.executed + 1u;
      } else {
        stats_.skipped = stats_.skipped + 1u;
      }
    } else {
      stats_.skipped = stats_.skipped + 1u;
    }

    // 4. Release what nobody will touch again, whatever happened to the pass.
    if (pool != nullptr) {
      for (std::size_t t = 0; t < transients_.size(); ++t) {
        if (transient_last_[t] != position) {
          continue;
        }
        for (const TransientBinding& binding : bindings_this_frame_) {
          if (binding.resource == transients_[t].resource) {
            pool->release(binding.handle);
          }
        }
      }
    }
  }

  return stats_;
}

}  // namespace sculper::graph
