// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The undo stack, and the reason it is a stack of *document states* instead of a list of diffs.
//
// A transform is the first operation in this build that changes a document and then *stops*. Until it
// existed, every edit was "add an object" or "select something", and neither needs an undo: a selection
// is not a document change, and an object that was added can be removed by resetting the scene. A move
// is different - the vertices went somewhere, and the only way back is a record of where they were.
//
// Three decisions, and each is about not lying to the reader of a number:
//
//   * **Snapshots, not commands.** A command list ("translate by v") is smaller, and it is also a second
//     implementation of every operator: the undo of a move is a move backwards, which has to be right in
//     exactly the cases where the forward one is. A snapshot of the document is a few kilobytes for the
//     worst case this build allows and exactly correct for any operation that changes it - including
//     the ones a later step writes. When scenes get big enough that this is the wrong trade, it is a
//     trade with a number behind it, and this comment is what a later step gets to argue with.
//   * **The document, because that is what an operator here edits.** The camera, the light, the
//     background and the selection are *not* in a step. That is deliberate - see the note at the bottom.
//     Hiding joined the step late and on purpose: it is neither an edit of the geometry nor a view of it,
//     it is a flag of the document that a `Ctrl+Z` has to be able to take back with the picture it belongs
//     to (see `MeshState::hidden`).
//   * **A step only applies to a document of the same shape.** A position snapshot says nothing about a
//     document that has gained or lost an object: restoring it would silently delete the object that was
//     added after the move, or leave one the snapshot never knew. So a step whose object count or vertex
//     counts no longer match is refused, and the stack is dropped - "cannot undo across a structural
//     change" is a sentence, "undid something else" is a bug.
//
// Bounded, and honest about the bound: `kDepth` steps, and the oldest falls off the end. A stack that
// grows without a limit is a memory leak the user pays for with a crash at the worst moment; one that
// silently stops recording is worse. The depth is in the report, so a script reads it instead of
// assuming.
//
// What is *not* in here: the selection, the camera, the tool. Blender keeps those in undo steps too, and
// this build deliberately does not - an undo that also jumps the view back is the one people complain
// about, and a selection that changes under `Ctrl+Z` makes "undo" mean two things at once.

#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "../geometry/vec3.h"
#include "../render/scene.h"

namespace sculper::app {

/// The undo and redo stacks. Both hold the vertices of every object; the label is the name of the step
/// ("Move"), and it is the label of the *undo* step that is on top, because that is the one `Ctrl+Z`
/// would take.
class History {
 public:
  /// How many steps `Ctrl+Z` reaches. Older ones fall off the bottom - see the note at the top.
  static constexpr std::uint32_t kDepth = 32;

  /// The mesh of a document, in object order: the vertices, their normals - and which objects the picture
  /// was showing. Normals are part of the picture - `N` during a turn decides whether they follow the
  /// geometry - so a step that dropped them would undo the shape and keep the shading, which is a
  /// half-undone document nobody can read. Visibility is here for the same reason and not because it is
  /// geometry: `H` is the first step that changes *only* that, and a `Ctrl+Z` which brought the geometry
  /// back but left the object hidden would restore a picture nobody had made.
  /// The objects of a document, whole: vertices, normals, triangles, name, colour and whether the object
  /// is shown. Whole, and not one list per property, because a step that restored only *some* of an
  /// object would be a state nobody made - the first version of this struct kept the vertices and the
  /// normals, and a deletion brought back two point clouds with no triangles in them: the report said
  /// `triangles: 0`, which is exactly what a half-restored mesh is. A copy of the object list cannot
  /// forget a field that a later step adds.
  struct MeshState {
    std::vector<render::SceneObject> objects;
  };

  /// One step: the document *before* it, and what to call it. `whole` says the step restores the object
  /// list itself - the shape - and not only the data inside it: `X`/`Del` is the first operation whose
  /// undo has to make objects exist again, and a step that is one list of vertices short cannot. A whole
  /// step therefore applies to any document (it *is* the document), which is safe only because every
  /// door that changes the shape forgets the history before a stale step could be applied - see the note
  /// at the top of `application.cc` where `forget_history` is called.
  struct Step {
    std::string label;
    MeshState mesh;
    bool whole = false;
  };

  /// Forgets everything - a new document has no history, and an old history that outlives its document
  /// would undo somebody else's edits into it.
  void clear();

  /// The mesh of a document, in object order - what a step holds. Taken when an operation begins,
  /// because by the time it ends the document is no longer what it was.
  static MeshState snapshot(const render::Scene& scene);

  /// Records one step: `before` is what `snapshot` returned, `label` names the operation, and `whole`
  /// marks a step that restores the object list too (`X`/`Del`). Recording invalidates the redo stack,
  /// because the future that was undone no longer follows from this present.
  void record(std::string_view label, MeshState before, bool whole = false);

  /// Puts the top step's mesh back into `document` - vertices and normals, the whole of what a step
  /// holds - and moves it to the redo stack. False when there
  /// is nothing to undo, or when the document's shape changed since the step was taken - in which case
  /// the stack is dropped, because a step that does not describe this document describes nothing.
  bool undo(render::Scene& document);
  bool redo(render::Scene& document);

  std::uint32_t undo_depth() const { return static_cast<std::uint32_t>(undo_.size()); }
  std::uint32_t redo_depth() const { return static_cast<std::uint32_t>(redo_.size()); }
  /// What `Ctrl+Z` would undo, or an empty string when there is nothing.
  const std::string& label() const;
  /// Whether a step could be applied to this document right now: same object count, same vertex counts -
  /// or a whole step, which carries the document it restores and needs no check.
  bool fits(const render::Scene& document) const;

 private:
  std::deque<Step> undo_;
  std::deque<Step> redo_;
};

}  // namespace sculper::app
