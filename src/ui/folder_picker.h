// SPDX-License-Identifier: GPL-3.0-or-later
//
// The folder picker: where something goes in Favorites, like a file dialog.
//
//   Save "Track 26" to favorites
//   Favorites › Music                     the folder on screen
//   ..                                    up (below the top)
//   Jazz                        12  >     select goes in
//   Rock                         4  >
//                  [New folder] [Cancel] [OK]
//
// OK picks the folder on screen. Down from the last row reaches the
// buttons, up from them the list. Back goes up a folder; at the top it
// cancels.
//
// The markup is #sheet in assets/main.rml.
#ifndef UI_FOLDER_PICKER_H
#define UI_FOLDER_PICKER_H

#include <functional>
#include <string>
#include <vector>

#include <RmlUi/Core.h>

#include "library.h"

namespace ui {

class FolderPicker {
public:
  struct Request {
    std::string title;   // "Save “Track 26” to favorites"
    std::string start;   // the folder to open in ("" the top)
    std::string current; // the folder it is in now, marked; "" none
    std::string moving;  // a folder being moved: it and its insides are left out
  };
  using Picked = std::function<void(const std::string& folder)>;
  using NewFolder = std::function<void(const std::string& parent)>;

  // Setup: its variables in the data model.
  void Bind(Rml::DataModelConstructor& ctor);

  // 'picked' gets the folder on OK. 'new_folder' is asked to make one in
  // the folder on screen; once made, call ShowNewFolder().
  void Open(const library::Library& library, Request request, Picked picked,
            NewFolder new_folder);
  void Close();
  bool IsOpen() const { return open_; }
  void ShowNewFolder(const std::string& folder);

  // A key while open. False for a key it has no use for, which the app may
  // still act on (a remote's pause).
  bool HandleKey(Rml::Event& event, int key);

  // The row to scroll into view, while it is wanted.
  bool WantsScroll() const { return scroll_pending_; }
  int SelectedRow() const { return row_; }
  void Scrolled() { scroll_pending_ = false; }

private:
  struct Row {          // for the markup
    Rml::String icon;
    Rml::String label;
    Rml::String detail; // how much is in a folder
    Rml::String kind;   // "up", "folder"
    bool current = false;
  };
  struct Line {         // what a row stands for
    bool up = false;
    std::string folder;
  };
  enum Button { kNewFolder, kCancel, kOk, kButtonCount };

  void Show(const std::string& folder, const std::string& select = std::string());
  void Up();
  void SelectRow(int row);
  void OnButtons(bool on);
  void SelectButton(int button);

  Rml::DataModelHandle model_;
  const library::Library* library_ = nullptr;
  Request request_;
  Picked picked_;
  NewFolder new_folder_;
  std::string at_;      // the folder on screen, "" the top
  std::vector<Line> lines_;
  bool scroll_pending_ = false;
  // Bound to the markup.
  bool open_ = false;
  bool on_buttons_ = true;
  Rml::String title_;
  Rml::String path_;
  std::vector<Row> rows_;
  int row_ = 0;
  int button_ = kOk;
};

} // namespace ui

#endif
