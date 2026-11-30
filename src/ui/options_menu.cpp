// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/options_menu.h"

#include <algorithm>

#include "app_internal.h"
#include "gamepad.h"
#include "ui/bound.h"

namespace ui {

using appdetail::StepIndex;

void OptionsMenu::Bind(Rml::DataModelConstructor& ctor, Hooks hooks) {
  hooks_ = std::move(hooks);
  if (auto row = ctor.RegisterStruct<Row>()) {
    row.RegisterMember("section", &Row::section);
    row.RegisterMember("label", &Row::label);
    row.RegisterMember("value", &Row::value);
  }
  ctor.RegisterArray<std::vector<Row>>();
  if (auto row = ctor.RegisterStruct<ButtonRow>()) {
    row.RegisterMember("icon", &ButtonRow::icon);
    row.RegisterMember("on", &ButtonRow::on);
    row.RegisterMember("gap", &ButtonRow::gap);
  }
  ctor.RegisterArray<std::vector<ButtonRow>>();
  ctor.Bind("menu_open", &open_);
  ctor.Bind("menu_dialog", &dialog_);
  ctor.Bind("menu_title", &title_);
  ctor.Bind("menu_meta", &meta_);
  ctor.Bind("menu_progress", &progress_);
  ctor.Bind("menu", &rows_);
  ctor.Bind("sel_menu", &row_);
  ctor.Bind("menu_buttons", &button_rows_);
  ctor.Bind("sel_menu_button", &button_);
  ctor.Bind("menu_on_buttons", &on_buttons_);
  ctor.Bind("menu_button_label", &button_label_);
  model_ = ctor.GetModelHandle();
}

void OptionsMenu::Clear() {
  items_.clear();
  buttons_.clear();
  button_rows_.clear();
  model_.DirtyVariable("menu_buttons");
  section_.clear();
  parent_ = nullptr;
  FocusButtons(false);
}

void OptionsMenu::Start(const std::string& title) {
  Clear();
  SetTitle(title);
  Set(model_, "menu_meta", meta_, Rml::String());
  Set(model_, "menu_progress", progress_, Rml::String("0%"));
  Set(model_, "menu_dialog", dialog_, false);
}

void OptionsMenu::SetTitle(const std::string& title) {
  Set(model_, "menu_title", title_, Rml::String(title));
}

void OptionsMenu::Section(const std::string& title) {
  section_ = title;
}

void OptionsMenu::Add(Item item) {
  item.section = std::move(section_);
  section_.clear();
  items_.push_back(std::move(item));
}

void OptionsMenu::AddButton(Button button, bool gap) {
  button_rows_.push_back({button.icon, button.on, gap && !buttons_.empty()});
  buttons_.push_back(std::move(button));
}

void OptionsMenu::Show(int selection) {
  Open(selection);
  // Nothing but buttons (the tabs, with something playing): start on them.
  button_ = 0;
  FocusButtons(items_.empty());
}

void OptionsMenu::ShowDialog(int selection, const std::string& meta,
                             const std::string& progress) {
  Set(model_, "menu_dialog", dialog_, true);
  Set(model_, "menu_meta", meta_, Rml::String(meta));
  Set(model_, "menu_progress", progress_, Rml::String(progress));
  Open(selection);
}

void OptionsMenu::Open(int selection) {
  section_.clear();
  row_ = std::clamp(selection, 0, std::max(0, (int)items_.size() - 1));
  Rebuild();
  Set(model_, "menu_open", open_, true);
}

void OptionsMenu::Close() {
  if (!open_)
    return;
  Set(model_, "menu_open", open_, false);
  Set(model_, "menu_meta", meta_, Rml::String());
  Clear();
  if (hooks_.closed)
    hooks_.closed();
}

void OptionsMenu::Dismiss() {
  if (hooks_.dismissed)
    hooks_.dismissed();
  Close();
}

void OptionsMenu::Rebuild() {
  rows_.clear();
  for (const Item& item : items_)
    rows_.push_back({item.section, item.label, item.value ? item.value() : ""});
  model_.DirtyVariable("menu");
  model_.DirtyVariable("sel_menu");
  model_.DirtyVariable("menu_buttons");
  scroll_pending_ = true;
  if (buttons_.empty() && on_buttons_)
    FocusButtons(false);
}

void OptionsMenu::Select(int row) {
  row_ = row;
  model_.DirtyVariable("sel_menu");
  scroll_pending_ = true;
}

void OptionsMenu::FocusButtons(bool on) {
  on = on && !buttons_.empty();
  Set(model_, "menu_on_buttons", on_buttons_, on);
  button_ = std::clamp(button_, 0, std::max(0, (int)buttons_.size() - 1));
  model_.DirtyVariable("sel_menu_button");
  Set(model_, "menu_button_label", button_label_,
      Rml::String(on ? buttons_[button_].label : std::string()));
}

// Rows have headings between their groups, so are not all one pitch apart.
void OptionsMenu::SelectedSpan(float& top, float& bottom) const {
  using appdetail::kMenuRowPitch;
  using appdetail::kMenuSectionPitch;
  top = 0.0f;
  for (int i = 0; i < row_ && i < (int)rows_.size(); i++)
    top += kMenuRowPitch + (rows_[i].section.empty() ? 0.0f : kMenuSectionPitch);
  bottom = top + kMenuRowPitch;
  if (row_ < (int)rows_.size() && !rows_[row_].section.empty())
    bottom += kMenuSectionPitch; // its heading comes into view with it
}

bool OptionsMenu::HandleKey(Rml::Event& event, int key) {
  event.StopPropagation();
  if (on_buttons_)
    return HandleKeyButtons(key);
  const int count = (int)items_.size();
  if (count == 0) {
    Close();
    return true;
  }

  // A change may open another menu in this one's place (a list of
  // choices), so it runs as a copy, and the rows are only remade for the
  // same menu.
  auto change = [this](int d) {
    const std::function<void(int)> fn = items_[row_].change;
    fn(d);
    if (open_)
      Rebuild();
  };

  switch (key) {
  case Rml::Input::KI_UP:
  case Rml::Input::KI_DOWN: {
    const bool up = key == Rml::Input::KI_UP;
    if (!buttons_.empty() && (up ? row_ == 0 : row_ == count - 1))
      FocusButtons(true); // past the end of the rows: onto the bar
    else
      Select(StepIndex(row_, up ? -1 : +1, count));
    break;
  }
  case Rml::Input::KI_PRIOR:
  case Rml::Input::KI_NEXT:
    Select(StepIndex(row_, key == Rml::Input::KI_PRIOR ? -appdetail::kPageRows
                                                        : +appdetail::kPageRows, count));
    break;
  case Rml::Input::KI_HOME: Select(0); break;
  case Rml::Input::KI_END:  Select(count - 1); break;
  case Rml::Input::KI_LEFT:
  case Rml::Input::KI_RIGHT:
    if (items_[row_].value)
      change(key == Rml::Input::KI_LEFT ? -1 : +1);
    break;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER: {
    if (items_[row_].value) {
      change(0);
      break;
    }
    // Closed first: the action may replace what the menu was for, or
    // open the next menu.
    const std::function<void(int)> action = items_[row_].change;
    const std::function<void()> parent = parent_;
    Close();
    action(0);
    // Opened from another menu: back to it, unless the action opened
    // something itself.
    if (parent && !open_ && !(hooks_.taken_over && hooks_.taken_over()))
      parent();
    break;
  }
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
    if (parent_) {
      const std::function<void()> parent = parent_;
      Close();
      parent();
    } else {
      Dismiss();
    }
    break;
  case gamepad::kKeyOptions:
    Dismiss();
    break;
  default:
    return false;
  }
  return true;
}

// On the bar: left / right go along it, up / down back to the rows.
bool OptionsMenu::HandleKeyButtons(int key) {
  const int count = (int)buttons_.size();
  if (count == 0) {
    FocusButtons(false);
    return true;
  }
  switch (key) {
  case Rml::Input::KI_LEFT:
  case Rml::Input::KI_RIGHT:
    button_ = StepIndex(button_, key == Rml::Input::KI_LEFT ? -1 : +1, count);
    FocusButtons(true);
    break;
  case Rml::Input::KI_UP:
  case Rml::Input::KI_DOWN:
    if (items_.empty())
      break;
    Select(key == Rml::Input::KI_UP ? (int)items_.size() - 1 : 0);
    FocusButtons(false);
    break;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER: {
    const std::function<void()> action = buttons_[button_].action;
    Dismiss();
    action();
    break;
  }
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
  case gamepad::kKeyOptions:
    Dismiss();
    break;
  default:
    return false;
  }
  return true;
}

} // namespace ui
