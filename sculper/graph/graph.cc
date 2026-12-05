// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame graph evaluation: cull, order, report. No allocation happens per frame in the real
// implementation; here the vectors are graph construction, which happens once at startup or when
// the graph topology changes.

#include "../graph/graph.h"

#include <algorithm>

namespace sculper::graph {
namespace {

bool contains(const std::vector<ResourceId>& list, ResourceId resource) {
  return std::find(list.begin(), list.end(), resource) != list.end();
}

}  // namespace

PassIndex FrameGraph::add_pass(const char* name) {
  Pass pass;
  pass.name = name == nullptr ? "" : name;
  passes_.push_back(pass);
  return static_cast<PassIndex>(passes_.size() - 1);
}

void FrameGraph::read(PassIndex pass, ResourceId resource) {
  if (pass >= passes_.size() || resource == kInvalidResource) {
    return;
  }
  if (!contains(passes_[pass].reads, resource)) {
    passes_[pass].reads.push_back(resource);
  }
}

void FrameGraph::write(PassIndex pass, ResourceId resource) {
  if (pass >= passes_.size() || resource == kInvalidResource) {
    return;
  }
  if (!contains(passes_[pass].writes, resource)) {
    passes_[pass].writes.push_back(resource);
  }
}

void FrameGraph::add_output(ResourceId resource) {
  if (resource != kInvalidResource && !contains(outputs_, resource)) {
    outputs_.push_back(resource);
  }
}

const char* FrameGraph::name(PassIndex pass) const {
  return pass < passes_.size() ? passes_[pass].name : "";
}

bool FrameGraph::executes(PassIndex pass) const {
  return pass < passes_.size() && passes_[pass].needed;
}

const std::vector<ResourceId>& FrameGraph::reads(PassIndex pass) const {
  static const std::vector<ResourceId> empty;
  return pass < passes_.size() ? passes_[pass].reads : empty;
}

const std::vector<ResourceId>& FrameGraph::writes(PassIndex pass) const {
  static const std::vector<ResourceId> empty;
  return pass < passes_.size() ? passes_[pass].writes : empty;
}

void FrameGraph::clear() {
  passes_.clear();
  outputs_.clear();
  order_.clear();
  error_ = "";
}

PassStats FrameGraph::stats() const {
  PassStats stats;
  stats.declared = passes_.size();
  stats.outputs = outputs_.size();
  for (const Pass& pass : passes_) {
    if (pass.needed) {
      ++stats.executed;
    } else {
      ++stats.culled;
    }
  }
  return stats;
}

bool FrameGraph::build() {
  order_.clear();
  error_ = "";

  if (passes_.empty()) {
    error_ = "empty graph";
    return false;
  }
  if (passes_.size() > kMaxPasses) {
    error_ = "too many passes";
    return false;
  }
  if (outputs_.empty()) {
    // Culling everything is mathematically right and practically a bug: nobody declared what the
    // frame is for.
    error_ = "no output resource declared";
    return false;
  }
  for (const Pass& pass : passes_) {
    for (ResourceId resource : pass.writes) {
      if (resource >= kMaxResources) {
        error_ = "resource id out of range";
        return false;
      }
    }
  }

  // Exactly one writer per resource. Two writers mean the caller believes two different things
  // about who produces the data.
  std::vector<std::uint8_t> writer_of(kMaxResources, 0);
  for (std::size_t index = 0; index < passes_.size(); ++index) {
    for (ResourceId resource : passes_[index].writes) {
      if (writer_of[resource] != 0) {
        error_ = "resource has more than one writer";
        return false;
      }
      writer_of[resource] = static_cast<std::uint8_t>(index + 1);
    }
  }

  // Backwards fixed point: a pass is needed when it writes an output, or when it writes something
  // a needed pass reads.
  for (Pass& pass : passes_) {
    pass.needed = false;
    for (ResourceId resource : pass.writes) {
      if (contains(outputs_, resource)) {
        pass.needed = true;
        break;
      }
    }
  }
  bool changed = true;
  while (changed) {
    changed = false;
    for (Pass& pass : passes_) {
      if (pass.needed) {
        continue;
      }
      for (ResourceId resource : pass.writes) {
        for (const Pass& other : passes_) {
          if (other.needed && contains(other.reads, resource)) {
            pass.needed = true;
            changed = true;
            break;
          }
        }
        if (pass.needed) {
          break;
        }
      }
    }
  }

  // Kahn, restricted to needed passes, ties broken by declaration order.
  std::vector<std::size_t> indegree(passes_.size(), 0);
  for (std::size_t index = 0; index < passes_.size(); ++index) {
    if (!passes_[index].needed) {
      continue;
    }
    for (ResourceId resource : passes_[index].reads) {
      if (resource >= kMaxResources) {
        continue;
      }
      const std::uint8_t writer = writer_of[resource];
      if (writer == 0) {
        continue;  // external input
      }
      const std::size_t producer = static_cast<std::size_t>(writer) - 1;
      if (producer != index && passes_[producer].needed) {
        ++indegree[index];
      }
    }
  }

  for (Pass& pass : passes_) {
    pass.used = false;
  }
  while (order_.size() < passes_.size()) {
    bool progress = false;
    for (std::size_t index = 0; index < passes_.size(); ++index) {
      if (!passes_[index].needed || passes_[index].used || indegree[index] != 0) {
        continue;
      }
      passes_[index].used = true;
      order_.push_back(static_cast<PassIndex>(index));
      progress = true;
      // Release everything that waited on this pass.
      for (std::size_t other = 0; other < passes_.size(); ++other) {
        if (!passes_[other].needed || passes_[other].used) {
          continue;
        }
        for (ResourceId resource : passes_[other].reads) {
          if (resource >= kMaxResources) {
            continue;
          }
          if (writer_of[resource] != 0 &&
              static_cast<std::size_t>(writer_of[resource]) - 1 == index) {
            if (indegree[other] > 0) {
              --indegree[other];
            }
            break;
          }
        }
      }
      break;  // restart the scan to keep the tie-break honest
    }
    if (!progress) {
      break;
    }
  }

  std::size_t needed = 0;
  for (const Pass& pass : passes_) {
    if (pass.needed) {
      ++needed;
    }
  }
  if (order_.size() != needed) {
    error_ = "cycle in the frame graph";
    order_.clear();
    return false;
  }
  return true;
}

}  // namespace sculper::graph
