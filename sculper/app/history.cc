// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "history.h"

#include <utility>

namespace sculper::app {

namespace {

const std::string kNoLabel;

/// True when `mesh` describes `document`: same number of objects, same number of vertices, normals and
/// triangles - a mesh that had no normals and a step that had some are two different documents, and one
/// whose triangles were dropped is not a mesh at all. The counts are the shape of the document, and a
/// step of another shape is not a step of this document.
bool describes(const render::Scene& document, const History::MeshState& mesh) {
  if (document.objects().size() != mesh.objects.size()) return false;
  for (std::size_t index = 0; index < mesh.objects.size(); ++index) {
    const render::ObjMesh& live = document.objects()[index].mesh;
    const render::ObjMesh& step = mesh.objects[index].mesh;
    if (live.positions.size() != step.positions.size()) return false;
    if (live.normals.size() != step.normals.size()) return false;
    if (live.indices.size() != step.indices.size()) return false;
  }
  return true;
}

/// Puts the objects back, all of them: a step *is* the object list of the document it was taken from, so
/// restoring it is one assignment rather than a write per property - and a write per property is how a
/// list gets restored without its triangles. The shape was checked by `describes` before this runs (or
/// the step is a whole one, which brings its own shape); `replace_objects` bumps the revision, so the
/// picture key moves with the document.
void restore(render::Scene& document, const History::MeshState& mesh) {
  document.replace_objects(mesh.objects);
}

}  // namespace

void History::clear() {
  undo_.clear();
  redo_.clear();
}

History::MeshState History::snapshot(const render::Scene& scene) {
  MeshState mesh;
  mesh.objects = scene.objects();
  return mesh;
}

void History::record(std::string_view label, MeshState before, bool whole) {
  undo_.push_back(Step{std::string(label), std::move(before), whole});
  // The oldest step falls off the bottom rather than the stack growing until the process does not have
  // room for it - and the cap is a number in a test, not a comment about being careful.
  while (undo_.size() > kDepth) undo_.pop_front();
  // A new edit is a new future: whatever was undone can no longer be redone onto this document, and
  // keeping it would let `Ctrl+Shift+Z` restore a state that was never the successor of this one.
  redo_.clear();
}

bool History::fits(const render::Scene& document) const {
  if (undo_.empty()) return false;
  if (undo_.back().whole) return true;  // a whole step carries the document it restores
  return describes(document, undo_.back().mesh);
}

bool History::undo(render::Scene& document) {
  if (undo_.empty()) return false;
  Step step = std::move(undo_.back());
  undo_.pop_back();
  if (!step.whole && !describes(document, step.mesh)) {
    // The document gained or lost an object since this step was taken. Putting the vertices back would
    // delete the object that was added afterwards, or leave one the step never knew - so the stack goes
    // instead of the user's work. See the note at the top of the header.
    clear();
    return false;
  }
  // What the redo will put back is the document as it stands *now*, under the same name: undo followed
  // by redo has to come back to the same numbers, and the label is what the report shows while it can.
  // It inherits `whole`, because the redo of a deletion has to remove objects again - and a mesh step
  // that undoes a whole one would refuse its own redo for a shape it changed itself.
  redo_.push_back(Step{step.label, snapshot(document), step.whole});
  restore(document, step.mesh);
  return true;
}

bool History::redo(render::Scene& document) {
  if (redo_.empty()) return false;
  Step step = std::move(redo_.back());
  redo_.pop_back();
  if (!step.whole && !describes(document, step.mesh)) {
    clear();
    return false;
  }
  undo_.push_back(Step{step.label, snapshot(document), step.whole});
  restore(document, step.mesh);
  return true;
}

const std::string& History::label() const { return undo_.empty() ? kNoLabel : undo_.back().label; }

}  // namespace sculper::app
