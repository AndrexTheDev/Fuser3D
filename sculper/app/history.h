// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The undo stack, and the reason it is a stack of whole scenes instead of a list of diffs.
//
// A transform is the first operation in this build that changes a document and then *stops*. Until it
// existed, every edit was "add an object" or "select something", and neither needs an undo: a selection
// is not a document change, and an object that was added can be removed by resetting the scene. A move
// is different - the vertices went somewhere, and the only way back is a copy of where they were.
//
// Two decisions, and both are about not lying to the reader of a number:
//
//   * **Snapshots, not commands.** A command list ("translate by v, delete object 3") is smaller, and it
//     is also a second implementation of every operator: the undo of a move is a move backwards, which
//     has to be right in exactly the cases where the forward one is. A snapshot of the scene is a
//     megabyte in the worst case this build allows (400 000 triangles) and exactly correct for any
//     operation anyone writes later, including the ones that mutate a mesh instead of translating it.
//     When the scenes get big enough that this is the wrong trade, it is a trade with a *number*
//     behind it, and this comment is what a later step gets to argue with.
//   * **Bounded, and honest about the bound.** `kDepth` steps, and the oldest falls off the end. An
//     undo stack that grows without a limit is a memory leak that the user pays for with a crash at
//     the worst moment; one that silently stops recording is worse. Thirty-two steps is what `Ctrl+Z`
//     reaches here, and the depth is in the report, so a script can read it instead of assuming.
//
// What is *not* in here: the selection, the camera, the tool. Blender keeps those in undo steps too,
// and this build deliberately does not - an undo that also jumps the view back is the one people
// complain about, and a selection that changes under `Ctrl+Z` makes "undo" mean two things at once.

#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

#include "../render/scene.h"

namespace sculper::app {

/// The undo and redo stacks. Both hold whole scenes; the label is the name of the step ("Move"), and it
/// is the label of the *undo* step that is on top, because that is the one `Ctrl+Z` would take.
class History {
 public:
  /// How many steps `Ctrl+Z` reaches. Older ones fall off the bottom - see the note at the top.
  static constexpr std::uint32_t kDepth = 32;

  /// One step: what the scene looked like *before* it, and what to call it.
  struct Step {
    std::string label;
    render::Scene scene;
  };

  /// Forgets everything - a new document has no history, and an old history that outlives its document
  /// would undo somebody else's edits into it.
  void clear();

  /// Records one step: `before` is the document as it was, `label` names the operation. Recording
  /// invalidates the redo stack, because the future that was undone no longer follows from this present.
  void record(std::string_view label, const render::Scene& before);

  /// Puts the top step back into `document` and moves it to the redo stack. False when there is
  /// nothing to undo - and false is an answer, not an error: `Ctrl+Z` on an empty stack did nothing.
  bool undo(render::Scene& document);
  bool redo(render::Scene& document);

  std::uint32_t undo_depth() const { return static_cast<std::uint32_t>(undo_.size()); }
  std::uint32_t redo_depth() const { return static_cast<std::uint32_t>(redo_.size()); }
  /// What `Ctrl+Z` would undo, or an empty string when there is nothing.
  const std::string& label() const;

 private:
  std::deque<Step> undo_;
  std::deque<Step> redo_;
};

}  // namespace sculper::app
