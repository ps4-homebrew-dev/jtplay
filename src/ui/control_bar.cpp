// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/control_bar.h"

#include <algorithm>

#include "ui/bound.h"

namespace ui {

void ControlBar::Bind(Rml::DataModelConstructor& ctor, Label label) {
  label_ = std::move(label);
  if (auto row = ctor.RegisterStruct<Row>()) {
    row.RegisterMember("icon", &Row::icon);
    row.RegisterMember("on", &Row::on);
    row.RegisterMember("dim", &Row::dim);
    row.RegisterMember("gap", &Row::gap);
  }
  ctor.RegisterArray<std::vector<Row>>();
  ctor.Bind("controls", &rows_);
  ctor.Bind("sel_control", &index_);
  ctor.Bind("control_focus", &focus_);
  ctor.Bind("control_label", &label_text_);
  model_ = ctor.GetModelHandle();
}

void ControlBar::SetButtons(const std::vector<Button>& buttons, int fallback) {
  std::vector<Row> rows;
  ids_.clear();
  for (const Button& b : buttons) {
    ids_.push_back(b.id);
    rows.push_back({b.icon, b.on, b.dim, b.gap});
  }
  if (rows != rows_) {
    rows_ = std::move(rows);
    model_.DirtyVariable("controls");
  }
  const bool there = std::find(ids_.begin(), ids_.end(), selected_) != ids_.end();
  Select(there ? selected_ : fallback);
}

void ControlBar::Focus(bool on, int start) {
  if (on && !focus_)
    selected_ = start;
  Set(model_, "control_focus", focus_, on);
  Select(selected_);
}

void ControlBar::Select(int id) {
  selected_ = id;
  const auto at = std::find(ids_.begin(), ids_.end(), id);
  Set(model_, "sel_control", index_, at == ids_.end() ? 0 : (int)(at - ids_.begin()));
  Set(model_, "control_label", label_text_,
      Rml::String(focus_ && label_ && at != ids_.end() ? label_(id) : std::string()));
}

bool ControlBar::HandleKey(int key) {
  if (ids_.empty())
    return false;
  switch (key) {
  case Rml::Input::KI_LEFT:
  case Rml::Input::KI_RIGHT: {
    const int to = std::clamp(index_ + (key == Rml::Input::KI_LEFT ? -1 : +1), 0,
                              (int)ids_.size() - 1);
    Select(ids_[to]);
    return true;
  }
  case Rml::Input::KI_HOME: Select(ids_.front()); return true;
  case Rml::Input::KI_END:  Select(ids_.back()); return true;
  case Rml::Input::KI_UP:
  case Rml::Input::KI_DOWN:
    return true; // nothing above or below them
  default:
    return false;
  }
}

} // namespace ui
