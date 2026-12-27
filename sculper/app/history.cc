// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "history.h"

#include <utility>

namespace sculper::app {

namespace {

const std::string kNoLabel;

}  // namespace

void History::clear() {
  undo_.clear();
  redo_.clear();
}

void History::record(std::string_view label, const render::Scene& before) {
  undo_.push_back(Step{std::string(label), before});
  // The oldest step falls off the bottom rather than the stack growing until the process does not have
  // room for it - and the cap is a number in a test, not a comment about being careful.
  while (undo_.size() > kDepth) undo_.pop_front();
  // A new edit is a new future: whatever was undone can no longer be redone onto this document, and
  // keeping it would let `Ctrl+Shift+Z` restore a state that was never the successor of this one.
  redo_.clear();
}

bool History::undo(render::Scene& document) {
  if (undo_.empty()) return false;
  Step step = std::move(undo_.back());
  undo_.pop_back();
  // What the redo will put back is the document as it stands *now*, under the same name: undo followed
  // by redo has to come back to the same bytes, and the label is what the report shows while it can.
  redo_.push_back(Step{step.label, document});
  if (!document.copy_from(step.scene)) {
    // The snapshot did not fit the document's limits. It cannot: every step was taken from this very
    // scene. If it ever happens, the step has to go back where it was, or the stack and the document
    // would disagree about what the next `Ctrl+Z` means.
    redo_.pop_back();
    undo_.push_back(std::move(step));
    return false;
  }
  return true;
}

bool History::redo(render::Scene& document) {
  if (redo_.empty()) return false;
  Step step = std::move(redo_.back());
  redo_.pop_back();
  undo_.push_back(Step{step.label, document});
  if (!document.copy_from(step.scene)) {
    undo_.pop_back();
    redo_.push_back(std::move(step));
    return false;
  }
  return true;
}

const std::string& History::label() const { return undo_.empty() ? kNoLabel : undo_.back().label; }

}  // namespace sculper::app
