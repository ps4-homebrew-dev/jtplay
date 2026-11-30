// SPDX-License-Identifier: GPL-3.0-or-later
//
// The text dialog: a title and one line to type in. Used for searching,
// naming a folder, and a plugin's text settings.
//
//   Search Podcasts
//   [jazz                     ]
//
// Opening it focuses the field (on a console, the system keyboard opens).
// Return hands over what was typed; Escape, or back on an empty field,
// closes it.
//
// The markup is #search in assets/main.rml.
#ifndef UI_TEXT_DIALOG_H
#define UI_TEXT_DIALOG_H

#include <cstddef>
#include <functional>
#include <string>

#include <RmlUi/Core.h>

namespace ui {

class TextDialog {
public:
  using Done = std::function<void(const std::string& text)>;

  // Setup: its variables in the data model, then the loaded document.
  void Bind(Rml::DataModelConstructor& ctor);
  void Attach(Rml::ElementDocument* document) { document_ = document; }

  // 'initial' fills the field. With 'secret', the text shows as dots.
  // 'done' gets the text, trimmed, and is not called when nothing was typed.
  void Open(const std::string& title, const std::string& initial, size_t max_length,
            bool secret, Done done);
  void Close();
  bool IsOpen() const { return open_; }

  // A key while the dialog is open. False for a key it leaves to the field
  // or to the app (a remote's pause).
  bool HandleKey(Rml::Event& event, int key);

  // Every frame: puts the focus in the field once the dialog is on screen.
  void Update();

private:
  Rml::Element* Input() const;
  std::string Text() const;

  Rml::DataModelHandle model_;
  Rml::ElementDocument* document_ = nullptr;
  Done done_;
  bool focus_pending_ = false;
  // Bound to the markup.
  bool open_ = false;
  Rml::String title_;
};

} // namespace ui

#endif
