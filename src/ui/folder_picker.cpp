// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/folder_picker.h"

#include <algorithm>
#include <map>

#include "gamepad.h"
#include "icons.h"
#include "ui/bound.h"

namespace ui {

namespace {

constexpr size_t kPathFolders = 4; // the path shows this many folders, then "…"
constexpr int kPageRows = 10;      // PageUp / PageDown

} // namespace

void FolderPicker::Bind(Rml::DataModelConstructor& ctor) {
  if (auto row = ctor.RegisterStruct<Row>()) {
    row.RegisterMember("icon", &Row::icon);
    row.RegisterMember("label", &Row::label);
    row.RegisterMember("detail", &Row::detail);
    row.RegisterMember("kind", &Row::kind);
    row.RegisterMember("current", &Row::current);
  }
  ctor.RegisterArray<std::vector<Row>>();
  ctor.Bind("sheet_open", &open_);
  ctor.Bind("sheet_title", &title_);
  ctor.Bind("sheet_path", &path_);
  ctor.Bind("sheet_rows", &rows_);
  ctor.Bind("sel_sheet_row", &row_);
  ctor.Bind("sel_sheet_button", &button_);
  ctor.Bind("sheet_on_buttons", &on_buttons_);
  model_ = ctor.GetModelHandle();
}

void FolderPicker::Open(const library::Library& library, Request request, Picked picked,
                        NewFolder new_folder) {
  library_ = &library;
  request_ = std::move(request);
  picked_ = std::move(picked);
  new_folder_ = std::move(new_folder);
  Set(model_, "sheet_title", title_, Rml::String(request_.title));
  Show(request_.start);
  OnButtons(true);
  SelectButton(kOk);
  Set(model_, "sheet_open", open_, true);
}

void FolderPicker::Close() {
  Set(model_, "sheet_open", open_, false);
  lines_.clear();
  rows_.clear();
  model_.DirtyVariable("sheet_rows");
  picked_ = nullptr;
  new_folder_ = nullptr;
}

void FolderPicker::ShowNewFolder(const std::string& folder) {
  if (!open_)
    return;
  Show(folder);
  OnButtons(true);
  SelectButton(kOk); // made and gone into: OK saves there
}

// Shows 'at' ("" the top), on the row of folder 'select' if given.
void FolderPicker::Show(const std::string& at, const std::string& select) {
  const std::vector<library::FavoriteFolder> folders = library_->FavoriteFolders();
  const std::map<std::string, size_t> counts = library_->FavoriteFolderCounts();
  auto find = [&folders](const std::string& id) -> const library::FavoriteFolder* {
    for (const library::FavoriteFolder& f : folders)
      if (f.id == id)
        return &f;
    return nullptr;
  };
  // Whether 'id' is 'ancestor' or inside it.
  auto inside = [&](std::string id, const std::string& ancestor) {
    for (size_t steps = 0; !id.empty() && steps <= folders.size(); steps++) {
      if (id == ancestor)
        return true;
      const library::FavoriteFolder* f = find(id);
      id = f ? f->parent : std::string();
    }
    return false;
  };
  // Not a folder that has gone, nor the one being moved or one inside it.
  auto usable = [&](const std::string& id) {
    return id.empty() ||
           (find(id) && !(!request_.moving.empty() && inside(id, request_.moving)));
  };
  at_ = usable(at) ? at : std::string();

  // The path down to it, the start left out when it is long.
  std::vector<std::string> names;
  for (std::string id = at_; !id.empty() && names.size() <= folders.size();) {
    const library::FavoriteFolder* f = find(id);
    if (!f)
      break;
    names.push_back(f->name);
    id = f->parent;
  }
  names.push_back("Favorites");
  std::reverse(names.begin(), names.end());
  std::string path;
  const size_t from = names.size() > kPathFolders ? names.size() - kPathFolders : 0;
  if (from > 0)
    path = "…";
  for (size_t i = from; i < names.size(); i++)
    path += (path.empty() ? "" : "  ›  ") + names[i];
  Set(model_, "sheet_path", path_, Rml::String(path));

  lines_.clear();
  rows_.clear();
  if (!at_.empty()) {
    lines_.push_back({true, std::string()});
    Row row;
    row.kind = "up";
    row.icon = icon::kFolder;
    row.label = "..";
    rows_.push_back(std::move(row));
  }
  for (const library::FavoriteFolder& f : folders) {
    if (f.parent != at_ || !usable(f.id))
      continue;
    lines_.push_back({false, f.id});
    Row row;
    row.kind = "folder";
    row.icon = icon::kFavoriteFolder;
    row.label = f.name;
    const auto it = counts.find(f.id);
    if (it != counts.end() && it->second > 0)
      row.detail = std::to_string(it->second);
    // Where it is now, or the way there.
    row.current = !request_.current.empty() && inside(request_.current, f.id);
    rows_.push_back(std::move(row));
  }

  int selected = 0;
  for (size_t i = 0; i < lines_.size(); i++) {
    if (!select.empty() && !lines_[i].up && lines_[i].folder == select) {
      selected = (int)i;
      break;
    }
  }
  if (lines_.empty())
    OnButtons(true); // nothing to choose from
  model_.DirtyVariable("sheet_rows");
  SelectRow(selected);
}

void FolderPicker::Up() {
  library::FavoriteFolder f;
  const std::string from = at_;
  Show(library_->FindFavoriteFolder(from, f) ? f.parent : std::string(), from);
  OnButtons(false);
}

void FolderPicker::SelectRow(int row) {
  row_ = row;
  model_.DirtyVariable("sel_sheet_row");
  scroll_pending_ = true;
}

void FolderPicker::OnButtons(bool on) {
  Set(model_, "sheet_on_buttons", on_buttons_, on);
}

void FolderPicker::SelectButton(int button) {
  button_ = button;
  model_.DirtyVariable("sel_sheet_button");
}

bool FolderPicker::HandleKey(Rml::Event& event, int key) {
  event.StopPropagation(); // the dialog is modal
  const int n = (int)lines_.size();

  switch (key) {
  case Rml::Input::KI_ESCAPE:
  case gamepad::kKeyOptions:
  case Rml::Input::KI_T: // triangle again: never mind
  case Rml::Input::KI_TAB:
    Close();
    return true;
  case Rml::Input::KI_BACK:
    if (at_.empty())
      Close();
    else
      Up();
    return true;
  default:
    break;
  }

  if (on_buttons_) {
    switch (key) {
    case Rml::Input::KI_LEFT:
    case Rml::Input::KI_RIGHT:
      SelectButton(std::clamp(button_ + (key == Rml::Input::KI_LEFT ? -1 : 1), 0,
                              kButtonCount - 1));
      return true;
    case Rml::Input::KI_UP:
      if (n > 0) {
        OnButtons(false);
        SelectRow(n - 1);
      }
      return true;
    case Rml::Input::KI_RETURN:
    case Rml::Input::KI_NUMPADENTER:
      if (button_ == kNewFolder) {
        if (new_folder_)
          new_folder_(at_);
      } else if (button_ == kCancel) {
        Close();
      } else {
        const Picked picked = picked_;
        const std::string folder = at_;
        Close();
        if (picked)
          picked(folder);
      }
      return true;
    default:
      return false;
    }
  }

  const Line line = n > 0 ? lines_[std::clamp(row_, 0, n - 1)] : Line();
  switch (key) {
  case Rml::Input::KI_UP:
    if (row_ > 0)
      SelectRow(row_ - 1);
    return true;
  case Rml::Input::KI_DOWN:
    if (row_ + 1 < n)
      SelectRow(row_ + 1);
    else
      OnButtons(true);
    return true;
  case Rml::Input::KI_PRIOR:
  case Rml::Input::KI_NEXT:
    SelectRow(std::clamp(row_ + (key == Rml::Input::KI_PRIOR ? -kPageRows : kPageRows), 0,
                         std::max(0, n - 1)));
    return true;
  case Rml::Input::KI_RIGHT:
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    if (n == 0)
      return true;
    if (line.up)
      Up();
    else
      Show(line.folder);
    return true;
  case Rml::Input::KI_LEFT:
    if (!at_.empty())
      Up();
    return true;
  default:
    return false;
  }
}

} // namespace ui
