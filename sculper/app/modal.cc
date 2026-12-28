// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The modal vocabulary: two verbs out of the reference's eight-row `Standard Modal Map`, and the six
// axis rows of its fifty-six-row `Transform Modal Map`.

#include "modal.h"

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
