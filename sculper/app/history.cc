// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "history.h"

#include <utility>

namespace sculper::app {

namespace {

const std::string kNoLabel;

/// True when `mesh` describes `document`: same number of objects, same number of vertices - and the same
/// number of normals, because a mesh that had none and a step that had some are two different documents.
/// The counts are the shape of the document, and a step of another shape is not a step of this document.
bool describes(const render::Scene& document, const History::MeshState& mesh) {
  if (document.objects().size() != mesh.positions.size()) return false;
  if (mesh.hidden.size() != mesh.positions.size()) return false;
  for (std::size_t index = 0; index < mesh.positions.size(); ++index) {
    if (document.objects()[index].mesh.positions.size() != mesh.positions[index].size()) return false;
    if (document.objects()[index].mesh.normals.size() != mesh.normals[index].size()) return false;
  }
  return true;
}

/// Puts a mesh back: vertices, normals and which objects were showing. The shape was checked by
/// `describes` before this runs; a `set_*` that still refuses is a bug in that check and not a state to
/// paper over.
void restore(render::Scene& document, const History::MeshState& mesh) {
  for (std::size_t index = 0; index < mesh.positions.size(); ++index) {
    document.set_positions(index, mesh.positions[index]);
    document.set_normals(index, mesh.normals[index]);
    document.set_hidden(index, mesh.hidden[index]);
  }
}

}  // namespace

void History::clear() {
  undo_.clear();
  redo_.clear();
}

History::MeshState History::snapshot(const render::Scene& scene) {
  MeshState mesh;
  mesh.positions.reserve(scene.objects().size());
  mesh.normals.reserve(scene.objects().size());
  mesh.hidden.reserve(scene.objects().size());
  for (const render::SceneObject& object : scene.objects()) {
    mesh.positions.push_back(object.mesh.positions);
    mesh.normals.push_back(object.mesh.normals);
    mesh.hidden.push_back(object.hidden);
  }
  return mesh;
}

void History::record(std::string_view label, MeshState before) {
  undo_.push_back(Step{std::string(label), std::move(before)});
  // The oldest step falls off the bottom rather than the stack growing until the process does not have
  // room for it - and the cap is a number in a test, not a comment about being careful.
  while (undo_.size() > kDepth) undo_.pop_front();
  // A new edit is a new future: whatever was undone can no longer be redone onto this document, and
  // keeping it would let `Ctrl+Shift+Z` restore a state that was never the successor of this one.
  redo_.clear();
}

bool History::fits(const render::Scene& document) const {
  if (undo_.empty()) return false;
  return describes(document, undo_.back().mesh);
}

bool History::undo(render::Scene& document) {
  if (undo_.empty()) return false;
  Step step = std::move(undo_.back());
  undo_.pop_back();
  if (!describes(document, step.mesh)) {
    // The document gained or lost an object since this step was taken. Putting the vertices back would
    // delete the object that was added afterwards, or leave one the step never knew - so the stack goes
    // instead of the user's work. See the note at the top of the header.
    clear();
    return false;
  }
  // What the redo will put back is the document as it stands *now*, under the same name: undo followed
  // by redo has to come back to the same numbers, and the label is what the report shows while it can.
  redo_.push_back(Step{step.label, snapshot(document)});
  restore(document, step.mesh);
  return true;
}

bool History::redo(render::Scene& document) {
  if (redo_.empty()) return false;
  Step step = std::move(redo_.back());
  redo_.pop_back();
  if (!describes(document, step.mesh)) {
    clear();
    return false;
  }
  undo_.push_back(Step{step.label, snapshot(document)});
  restore(document, step.mesh);
  return true;
}

const std::string& History::label() const { return undo_.empty() ? kNoLabel : undo_.back().label; }

}  // namespace sculper::app
