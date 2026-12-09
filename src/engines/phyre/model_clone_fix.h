// SPDX-License-Identifier: MIT
#pragma once

#include "../../core/hook_util.h"

namespace atfix {

// Rorona EN's character model builder finalizes a deep clone even when the
// root copy failed. The cloner indexes each finished child before copying
// the next. If a sibling fails, PNode teardown deletes the attached children
// while the cloner's table still contains their addresses. A finalizer call
// through a destroyed object's PBase vtable reads past its three slots. In
// the battle-entry report, slot +0x40 read the bytes 29 0a from a string.
//
// A null root takes the builder's existing cleanup tail. Only the cloner and
// source database need releasing here. The other temporaries are constructed
// after finalization. The caller already accepts the same missing-model state
// when the source database lookup fails. A successful root still goes through
// the original finalizer at its original call site. The report did not record
// the root result, so the guard logs each failed clone for comparison.
void installModelCloneFix(BYTE* base, const Game& game);

}  // namespace atfix
