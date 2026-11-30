// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/text_dialog.h"

#include <RmlUi/Core/Elements/ElementFormControl.h>

#include "ui/bound.h"
#include "ui/text.h"

namespace ui {

void TextDialog::Bind(Rml::DataModelConstructor& ctor) {
  ctor.Bind("search_open", &open_);
  ctor.Bind("search_title", &title_);
  model_ = ctor.GetModelHandle();
}

Rml::Element* TextDialog::Input() const {
  return document_ ? document_->GetElementById("search-input") : nullptr;
}

std::string TextDialog::Text() const {
  Rml::Element* input = Input();
  return input ? Trimmed(static_cast<Rml::ElementFormControl*>(input)->GetValue()) : "";
}

void TextDialog::Open(const std::string& title, const std::string& initial,
                      size_t max_length, bool secret, Done done) {
  done_ = std::move(done);
  Set(model_, "search_title", title_, Rml::String(title));
  if (Rml::Element* input = Input()) {
    input->SetAttribute("maxlength", std::to_string(max_length));
    input->SetAttribute("type", secret ? "password" : "text");
    static_cast<Rml::ElementFormControl*>(input)->SetValue(initial);
  }
  focus_pending_ = true;
  Set(model_, "search_open", open_, true);
}

void TextDialog::Close() {
  focus_pending_ = false;
  done_ = nullptr;
  // Losing the focus closes the system keyboard.
  if (Rml::Element* input = Input())
    input->Blur();
  Set(model_, "search_open", open_, false);
}

// The focus goes in once the dialog is on screen, a frame after opening.
void TextDialog::Update() {
  if (!focus_pending_)
    return;
  Rml::Element* dialog = document_->GetElementById("search");
  Rml::Element* input = Input();
  if (!open_)
    focus_pending_ = false;
  else if (dialog && input && dialog->IsVisible() && input->Focus())
    focus_pending_ = false;
}

bool TextDialog::HandleKey(Rml::Event& event, int key) {
  switch (key) {
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER: {
    event.StopPropagation();
    const std::string text = Text();
    if (text.empty()) {
      // Nothing typed, or the system keyboard dismissed: open it again.
      if (Rml::Element* input = Input()) {
        input->Blur();
        input->Focus();
      }
      return true;
    }
    const Done done = done_;
    Close();
    if (done)
      done(text);
    return true;
  }
  case Rml::Input::KI_ESCAPE:
    event.StopPropagation();
    Close();
    return true;
  case Rml::Input::KI_BACK:
    // Backspace deletes; in an empty field, back closes the dialog.
    if (!Text().empty())
      return true;
    event.StopPropagation();
    Close();
    return true;
  default:
    return false; // typing, moving the caret; or the app's
  }
}

} // namespace ui
