// SPDX-License-Identifier: GPL-3.0-or-later
//
// The playback controls: a row of round buttons in the info bar and on
// the now-playing card, with the focused one's label beside them.
//
//   (⏮) (⏸) (⏭) (■)   (♪) (CC)   (⤮) (↻)    Pause
//
// Left / right go along the row, stopping at its ends. The app says which
// buttons there are (SetButtons) and what they do; the focus stays on the
// same button as buttons come and go with what plays.
//
// The markup is the two .controls rows bound to 'controls' in
// assets/main.rml.
#ifndef UI_CONTROL_BAR_H
#define UI_CONTROL_BAR_H

#include <functional>
#include <string>
#include <vector>

#include <RmlUi/Core.h>

namespace ui {

class ControlBar {
public:
  struct Button {
    int id = 0;
    const char* icon = "";
    bool on = false;  // a mode that is on: shuffle, subtitles
    bool dim = false; // nothing to do now: no previous item
    bool gap = false; // starts a group: set apart from the one before
  };
  // The focused button's label ("Subtitles  ·  English"), by its id.
  using Label = std::function<std::string(int id)>;

  void Bind(Rml::DataModelConstructor& ctor, Label label);

  // The buttons there are now. If the focused one went, 'fallback' (which
  // is always there) gets the focus.
  void SetButtons(const std::vector<Button>& buttons, int fallback);
  // On: the focus to the buttons, on 'start'.
  void Focus(bool on, int start);
  bool Focused() const { return focus_; }
  bool Empty() const { return ids_.empty(); }
  int Selected() const { return selected_; }

  // Left, right, Home, End, up and down; false for any other key.
  bool HandleKey(int key);

private:
  struct Row {
    Rml::String icon;
    bool on = false;
    bool dim = false;
    bool gap = false;
    bool operator==(const Row& o) const {
      return icon == o.icon && on == o.on && dim == o.dim && gap == o.gap;
    }
    bool operator!=(const Row& o) const { return !(*this == o); }
  };

  void Select(int id);

  Rml::DataModelHandle model_;
  Label label_;
  std::vector<int> ids_;
  int selected_ = 0;   // an id
  // Bound to the markup.
  std::vector<Row> rows_;
  int index_ = 0;      // of the selected button
  bool focus_ = false;
  Rml::String label_text_;
};

} // namespace ui

#endif
