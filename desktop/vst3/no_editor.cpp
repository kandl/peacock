// no_editor.cpp - the headless build: the host shows its own parameter list.
//
// SPDX-License-Identifier: MIT

#include "adapter.h"

namespace peacock::vst3 {

IPlugView* createEditor(Adapter*) { return nullptr; }

}  // namespace peacock::vst3
