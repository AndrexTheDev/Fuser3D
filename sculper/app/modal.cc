// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The modal vocabulary: two verbs out of the reference's eight-row `Standard Modal Map`, and the six
// axis rows of its fifty-six-row `Transform Modal Map`.

#include "modal.h"

#include <cmath>

namespace sculper::app {

ModalVerb modal_verb_from_name(std::string_view value) {
  if (value == "CANCEL") return ModalVerb::kCancel;
  // Two spellings for one verb, and both are the reference's: the generic map says `APPLY`, the transform
  // map says `CONFIRM`. They mean the same thing ("end this and keep it"), and a build that only knew one
  // of them would silently drop four of the move's rows.
  if (value == "APPLY" || value == "CONFIRM") return ModalVerb::kApply;
  return ModalVerb::kNone;
}

const char* modal_verb_name(ModalVerb verb) {
  switch (verb) {
    case ModalVerb::kCancel:
      return "CANCEL";
    case ModalVerb::kApply:
      return "APPLY";
    case ModalVerb::kNone:
      break;
  }
  return "";
}

const char* transform_axis_name(TransformAxis axis) {
  switch (axis) {
    case TransformAxis::kX:
      return "x";
    case TransformAxis::kY:
      return "y";
    case TransformAxis::kZ:
      return "z";
    case TransformAxis::kPlaneX:
      return "plane_x";
    case TransformAxis::kPlaneY:
      return "plane_y";
    case TransformAxis::kPlaneZ:
      return "plane_z";
    case TransformAxis::kNone:
      break;
  }
  return "none";
}

geometry::Vec3 transform_axis_mask(TransformAxis axis) {
  // One row per axis, written out rather than derived from bit tricks: the six masks are the whole
  // meaning of the six rows, and a reader should be able to check them against Blender's behaviour
  // without reconstructing an index from a shift.
  switch (axis) {
    case TransformAxis::kX:
      return geometry::Vec3{1.0f, 0.0f, 0.0f};
    case TransformAxis::kY:
      return geometry::Vec3{0.0f, 1.0f, 0.0f};
    case TransformAxis::kZ:
      return geometry::Vec3{0.0f, 0.0f, 1.0f};
    case TransformAxis::kPlaneX:
      return geometry::Vec3{0.0f, 1.0f, 1.0f};
    case TransformAxis::kPlaneY:
      return geometry::Vec3{1.0f, 0.0f, 1.0f};
    case TransformAxis::kPlaneZ:
      return geometry::Vec3{1.0f, 1.0f, 0.0f};
    case TransformAxis::kNone:
      break;
  }
  return geometry::Vec3{1.0f, 1.0f, 1.0f};
}

bool transform_row_is_precision(std::string_view value) { return value == "PRECISION"; }

bool transform_row_is_snap_invert(std::string_view value) {
  return value == "SNAP_INV_ON" || value == "SNAP_INV_OFF";
}

bool transform_row_is_snap_toggle(std::string_view value) { return value == "SNAP_TOGGLE"; }

bool transform_row_is_trackball(std::string_view value) { return value == "TRACKBALL"; }

bool transform_row_is_vert_edge_slide(std::string_view value) {
  return value == "VERT_EDGE_SLIDE";
}

bool transform_row_is_constraint_off(std::string_view value) { return value == "CONS_OFF"; }

bool transform_row_is_rotate_normals(std::string_view value) { return value == "ROTATE_NORMALS"; }

bool transform_row_is_passthrough_navigate(std::string_view value) {
  return value == "PASSTHROUGH_NAVIGATE";
}

bool transform_row_is_snap_source(std::string_view value) {
  return value == "ADD_SNAP" || value == "REMOVE_SNAP";
}

bool transform_row_is_snap_source_edit(std::string_view value) {
  return value == "EDIT_SNAP_SOURCE_ON" || value == "EDIT_SNAP_SOURCE_OFF";
}

bool transform_row_is_autoconstrain(std::string_view value) {
  return value == "AUTOCONSTRAIN" || value == "AUTOCONSTRAINPLANE";
}

bool transform_row_is_switch(std::string_view value) {
  return value == "TRANSLATE" || value == "ROTATE" || value == "RESIZE";
}

float snap_to(float value, float step) {
  if (!(step > 0.0f)) return value;
  const float snapped = std::round(value / step) * step;
  // `round` keeps the sign it was given, so a component that rounds to zero from below would come back
  // as `-0.0` and print as `-0.000` in a report. One zero is enough.
  return snapped == 0.0f ? 0.0f : snapped;
}

FalloffStep falloff_step_from_value(std::string_view value) {
  if (value == "PROPORTIONAL_SIZE_UP") return FalloffStep::kUp;
  if (value == "PROPORTIONAL_SIZE_DOWN") return FalloffStep::kDown;
  return FalloffStep::kNone;
}

const char* falloff_step_name(FalloffStep step) {
  switch (step) {
    case FalloffStep::kUp:
      return "up";
    case FalloffStep::kDown:
      return "down";
    case FalloffStep::kNone:
      break;
  }
  return "";
}

float falloff_weight(float distance, float radius) {
  if (radius <= 0.0f) return 0.0f;
  // Written as `>=` and not as `>`, so a NaN distance lands here: it is not a place that has a weight,
  // and returning one would drag a vertex by the whole offset because of a broken number.
  if (!(distance >= 0.0f)) return 0.0f;
  if (distance == 0.0f) return 1.0f;  // the pivot itself
  if (distance >= radius) return 0.0f;
  // `t` runs from 0 at the pivot to 1 at the radius; the weight is the *complement* of the smoothstep,
  // so the curve leaves the pivot flat and lands on the radius flat - a linear cone would make a visible
  // crease where the drag meets the still vertices.
  const float t = distance / radius;
  return 1.0f - (t * t * (3.0f - 2.0f * t));
}

TransformAxis transform_axis_from_value(std::string_view value) {
  if (value == "AXIS_X") return TransformAxis::kX;
  if (value == "AXIS_Y") return TransformAxis::kY;
  if (value == "AXIS_Z") return TransformAxis::kZ;
  if (value == "PLANE_X") return TransformAxis::kPlaneX;
  if (value == "PLANE_Y") return TransformAxis::kPlaneY;
  if (value == "PLANE_Z") return TransformAxis::kPlaneZ;
  return TransformAxis::kNone;
}

}  // namespace sculper::app
