// SPDX-License-Identifier: GPL-3.0-or-later
//
// Setting a value the UI shows (a data-model variable) so that the UI
// redraws only what changed.
#ifndef UI_BOUND_H
#define UI_BOUND_H

#include <utility>

#include <RmlUi/Core/DataModelHandle.h>

namespace ui {

// Assigns 'value' to 'slot', the variable bound as 'name', and marks it
// changed, but only if it differs.
template <typename T, typename U>
void Set(Rml::DataModelHandle& model, const char* name, T& slot, U&& value) {
  if (slot == value)
    return;
  slot = std::forward<U>(value);
  model.DirtyVariable(name);
}

} // namespace ui

#endif
