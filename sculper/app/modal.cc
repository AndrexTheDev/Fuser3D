// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The modal vocabulary: two verbs out of the reference's eight-row `Standard Modal Map`.

#include "modal.h"

namespace sculper::app {

ModalVerb modal_verb_from_name(std::string_view value) {
  if (value == "CANCEL") return ModalVerb::kCancel;
  if (value == "APPLY") return ModalVerb::kApply;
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

}  // namespace sculper::app
