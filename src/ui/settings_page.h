// SPDX-License-Identifier: GPL-3.0-or-later
//
// The page under the Settings tab: rows in sections, and beside them what
// the row in focus does.
//
//   PLAYBACK
//   Next episode     ‹ Plays by itself ›     a setting: left / right change it
//   Audio language   ‹ Default ›
//   LIBRARY
//   Forget Continue watching     3 items     an action: select runs it
//
// Down from the tab enters it, up from the first row (or back) leaves.
// The app says what is on it (Hooks::fill).
//
// The markup is #settings in assets/main.rml.
#ifndef UI_SETTINGS_PAGE_H
#define UI_SETTINGS_PAGE_H

#include <functional>
#include <string>
#include <vector>

#include <RmlUi/Core.h>

namespace ui {

class SettingsPage {
public:
  struct Item {
    std::string section; // a heading over it: the first of a section
    std::string label;
    std::string about;   // shown beside the list
    std::function<std::string()> value;
    std::function<void(int)> change; // -1 / +1 left / right, 0 select
    bool action = false; // select runs it; 'value' is what it acts on
  };
  struct Hooks {
    std::function<void(std::vector<Item>&)> fill;
    std::function<void()> options; // the options key
  };

  void Bind(Rml::DataModelConstructor& ctor, Hooks hooks);
  void Attach(Rml::ElementDocument* document) { document_ = document; }

  // On screen (the Settings tab is selected), and with the focus.
  void Show(bool shown);
  bool Shown() const { return shown_; }
  void Enter();
  void Leave();
  bool Focused() const { return focused_; }

  // The values again, as a setting may have changed elsewhere.
  void Refresh();
  // The rows again too: what the plugins ask for has changed.
  void Reload();

  bool HandleKey(Rml::Event& event, int key);
  void Update(); // per frame: scrolls the row in focus into view

private:
  struct Row {         // for the markup
    Rml::String section;
    Rml::String label;
    Rml::String value;
    bool action = false;
  };

  void Select(int index);

  Rml::DataModelHandle model_;
  Rml::ElementDocument* document_ = nullptr;
  Hooks hooks_;
  std::vector<Item> items_;
  bool scroll_pending_ = false;
  // Bound to the markup.
  bool shown_ = false;
  bool focused_ = false;
  std::vector<Row> rows_;
  int row_ = 0;
  Rml::String title_; // of the row in focus, beside the list
  Rml::String about_;
};

} // namespace ui

#endif
