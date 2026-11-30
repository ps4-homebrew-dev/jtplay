// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/settings_page.h"

#include <algorithm>

#include "app_internal.h"
#include "gamepad.h"
#include "ui/bound.h"

namespace ui {

void SettingsPage::Bind(Rml::DataModelConstructor& ctor, Hooks hooks) {
  hooks_ = std::move(hooks);
  if (auto row = ctor.RegisterStruct<Row>()) {
    row.RegisterMember("section", &Row::section);
    row.RegisterMember("label", &Row::label);
    row.RegisterMember("value", &Row::value);
    row.RegisterMember("action", &Row::action);
  }
  ctor.RegisterArray<std::vector<Row>>();
  ctor.Bind("settings_page", &shown_);
  ctor.Bind("home_settings", &focused_);
  ctor.Bind("settings", &rows_);
  ctor.Bind("sel_setting", &row_);
  ctor.Bind("setting_title", &title_);
  ctor.Bind("setting_about", &about_);
  model_ = ctor.GetModelHandle();
}

void SettingsPage::Show(bool shown) {
  Set(model_, "settings_page", shown_, shown);
  if (shown)
    Refresh();
  else
    Leave();
}

void SettingsPage::Enter() {
  Refresh();
  Set(model_, "home_settings", focused_, true);
  scroll_pending_ = true;
}

void SettingsPage::Leave() {
  Set(model_, "home_settings", focused_, false);
}

void SettingsPage::Reload() {
  items_.clear();
  if (shown_)
    Refresh();
}

void SettingsPage::Refresh() {
  if (items_.empty() && hooks_.fill)
    hooks_.fill(items_);
  rows_.clear();
  for (const Item& item : items_)
    rows_.push_back({item.section, item.label, item.value ? item.value() : "", item.action});
  model_.DirtyVariable("settings");
  if (!items_.empty())
    Select(std::clamp(row_, 0, (int)items_.size() - 1));
}

void SettingsPage::Select(int index) {
  row_ = index;
  model_.DirtyVariable("sel_setting");
  Set(model_, "setting_title", title_, Rml::String(items_[index].label));
  Set(model_, "setting_about", about_, Rml::String(items_[index].about));
  scroll_pending_ = true;
}

bool SettingsPage::HandleKey(Rml::Event& event, int key) {
  const int count = (int)items_.size();
  if (count == 0) {
    Leave();
    return false;
  }
  switch (key) {
  case Rml::Input::KI_UP:
    if (row_ > 0)
      Select(row_ - 1);
    else
      Leave(); // up out of the first row: the tabs
    break;
  case Rml::Input::KI_DOWN:
    if (row_ + 1 < count)
      Select(row_ + 1);
    break;
  case Rml::Input::KI_HOME: Select(0); break;
  case Rml::Input::KI_END:  Select(count - 1); break;
  case Rml::Input::KI_PRIOR:
  case Rml::Input::KI_NEXT: {
    const int page = appdetail::kPageSettings;
    Select(std::clamp(row_ + (key == Rml::Input::KI_PRIOR ? -page : +page), 0, count - 1));
    break;
  }
  case Rml::Input::KI_LEFT:
  case Rml::Input::KI_RIGHT:
    if (!items_[row_].action) {
      items_[row_].change(key == Rml::Input::KI_LEFT ? -1 : +1);
      Refresh();
    }
    break;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    items_[row_].change(0);
    Refresh();
    break;
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
    Leave();
    break;
  case gamepad::kKeyOptions:
    if (hooks_.options)
      hooks_.options();
    break;
  default:
    return false;
  }
  event.StopPropagation();
  return true;
}

// Rows are not all one pitch apart (headings), so this goes by the row.
void SettingsPage::Update() {
  if (!scroll_pending_ || !document_)
    return;
  scroll_pending_ = false;
  // The first row: to the very top, so its section heading shows too.
  if (row_ == 0) {
    if (Rml::Element* list = document_->GetElementById("settings-list"))
      list->SetScrollTop(0.0f);
    return;
  }
  if (Rml::Element* row = document_->GetElementById("setting-" + std::to_string(row_)))
    row->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest,
                                                   Rml::ScrollAlignment::Nearest,
                                                   Rml::ScrollBehavior::Instant,
                                                   Rml::ScrollParentage::Closest));
}

} // namespace ui
