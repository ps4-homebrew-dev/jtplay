// SPDX-License-Identifier: GPL-3.0-or-later
//
// The options menu: a blade of rows on the left, or a dialog in the middle
// of the screen (resume, confirm, a list of choices).
//
//   Options                    title
//   FAVORITES                  a section heading
//   Add…                       an action: select runs it, closing the menu
//   VIEW
//   Sort by       ‹ Name ›     a setting: left / right change it
//   [⌕] [⟳]  [⛶] [■]           buttons for the screen as a whole
//
// Up from the first row (or down from the last) reaches the buttons.
// The app fills it (Start, Section, Add, AddButton) and shows it.
//
// The markup is #menu in assets/main.rml.
#ifndef UI_OPTIONS_MENU_H
#define UI_OPTIONS_MENU_H

#include <functional>
#include <string>
#include <vector>

#include <RmlUi/Core.h>

namespace ui {

class OptionsMenu {
public:
  // A row. With 'value' it is a setting: 'change' gets -1 / +1 for left /
  // right and 0 for select. Without, an action: select closes the menu,
  // then runs 'change'.
  struct Item {
    std::string label;
    std::function<std::string()> value;
    std::function<void(int)> change;
    std::string section; // set by Section()
  };
  struct Button {
    std::string icon;
    std::string label;   // shown beside the bar while it has the focus
    std::function<void()> action;
    bool on = false;     // what it toggles is on (a filter is set)
  };
  struct Hooks {
    std::function<void()> dismissed;  // closed by back, options or a button
    std::function<void()> closed;     // closed, for any reason
    std::function<bool()> taken_over; // something else opened from an action
  };

  void Bind(Rml::DataModelConstructor& ctor, Hooks hooks);

  // Starts a new menu: empty, titled 'title', as a blade.
  void Start(const std::string& title);
  void SetTitle(const std::string& title);
  // Rows added from here on go under 'title'.
  void Section(const std::string& title);
  void Add(Item item);
  // 'gap' sets it apart from the button before.
  void AddButton(Button button, bool gap = false);
  // Back (and a choice) returns to 'parent', which reopens a menu.
  void SetParent(std::function<void()> parent) { parent_ = std::move(parent); }
  bool Empty() const { return items_.empty() && buttons_.empty(); }

  void Show(int selection = 0);
  // As a dialog: 'meta' under the title, and how far along ("37%").
  void ShowDialog(int selection, const std::string& meta = std::string(),
                  const std::string& progress = "0%");
  void Close();
  bool IsOpen() const { return open_; }

  // A key while open. It is modal: every key stops here, but false for
  // one it has no use for, which the app may still act on (a remote's
  // pause).
  bool HandleKey(Rml::Event& event, int key);

  // Where the selected row is, while it wants scrolling into view.
  bool WantsScroll() const { return scroll_pending_; }
  void SelectedSpan(float& top, float& bottom) const;
  void Scrolled() { scroll_pending_ = false; }

private:
  struct Row {         // for the markup
    Rml::String section;
    Rml::String label;
    Rml::String value; // "" for an action
  };
  struct ButtonRow {
    Rml::String icon;
    bool on = false;
    bool gap = false;
  };

  void Clear();
  void Open(int selection);
  void Rebuild();
  void Select(int row);
  void FocusButtons(bool on);
  bool HandleKeyButtons(int key);
  void Dismiss();

  Rml::DataModelHandle model_;
  Hooks hooks_;
  std::vector<Item> items_;
  std::vector<Button> buttons_;
  std::string section_; // the heading the next row gets
  std::function<void()> parent_;
  bool scroll_pending_ = false;
  // Bound to the markup.
  bool open_ = false;
  bool dialog_ = false;
  Rml::String title_;
  Rml::String meta_;
  Rml::String progress_ = "0%"; // a width; never empty
  std::vector<Row> rows_;
  int row_ = 0;
  std::vector<ButtonRow> button_rows_;
  int button_ = 0;
  bool on_buttons_ = false;
  Rml::String button_label_;
};

} // namespace ui

#endif
