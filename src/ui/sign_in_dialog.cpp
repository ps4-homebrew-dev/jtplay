// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/sign_in_dialog.h"

#include <algorithm>

#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include "gamepad.h"
#include "ui/bound.h"

namespace ui {

namespace {

// Long enough for "DOMAIN\user" and any password.
constexpr int kMaxLength = 256;

const char* FieldId(int row) {
  return row == 0 ? "login-user" : "login-password";
}

// The text without line breaks (Return may leave one).
std::string OneLine(const std::string& raw) {
  std::string out;
  for (char c : raw)
    if (c != '\n' && c != '\r')
      out += c;
  return out;
}

} // namespace

void SignInDialog::Bind(Rml::DataModelConstructor& ctor) {
  ctor.Bind("login_open", &open_);
  ctor.Bind("login_title", &title_);
  ctor.Bind("login_why", &why_);
  ctor.Bind("login_row", &row_);
  ctor.Bind("login_button", &button_);
  model_ = ctor.GetModelHandle();
}

void SignInDialog::Open(const std::string& title, const std::string& why,
                        const std::string& user, Done done) {
  done_ = std::move(done);
  Set(model_, "login_title", title_, Rml::String(title));
  Set(model_, "login_why", why_, Rml::String(why));
  for (int row : {kUser, kPassword}) {
    if (Rml::Element* input = document_->GetElementById(FieldId(row))) {
      input->SetAttribute("maxlength", std::to_string(kMaxLength));
      static_cast<Rml::ElementFormControl*>(input)->SetValue(row == kUser ? user : std::string());
    }
  }
  Set(model_, "login_button", button_, (int)kOk);
  Set(model_, "login_open", open_, true);
  // Straight into the first field that needs typing.
  Edit(user.empty() ? kUser : kPassword);
}

void SignInDialog::Close() {
  StopEditing();
  done_ = nullptr;
  // The password does not stay in the document.
  if (Rml::Element* input = document_->GetElementById(FieldId(kPassword)))
    static_cast<Rml::ElementFormControl*>(input)->SetValue("");
  Set(model_, "login_open", open_, false);
}

std::string SignInDialog::Field(int row) const {
  Rml::Element* element = document_ ? document_->GetElementById(FieldId(row)) : nullptr;
  if (!element)
    return {};
  const std::string text = OneLine(static_cast<Rml::ElementFormControl*>(element)->GetValue());
  if (row == kPassword)
    return text; // spaces and all
  const size_t first = text.find_first_not_of(" \t");
  if (first == std::string::npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// The focus goes in on the next Update(): a dialog that has just opened is
// on screen only a frame later.
void SignInDialog::Edit(int row) {
  Set(model_, "login_row", row_, row);
  editing_ = true;
  focus_pending_ = true;
}

void SignInDialog::StopEditing() {
  focus_pending_ = false;
  if (!editing_)
    return;
  editing_ = false;
  // Losing the focus closes the system keyboard.
  for (int row : {kUser, kPassword})
    if (Rml::Element* input = document_ ? document_->GetElementById(FieldId(row)) : nullptr)
      input->Blur();
}

void SignInDialog::MoveTo(int row) {
  StopEditing();
  Set(model_, "login_row", row_, std::clamp(row, (int)kUser, (int)kButtons));
}

void SignInDialog::Submit() {
  const std::string user = Field(kUser);
  if (user.empty()) {
    Edit(kUser); // nothing to sign in with yet
    return;
  }
  const std::string password = Field(kPassword);
  const Done done = done_;
  Close();
  if (done)
    done(user, password);
}

void SignInDialog::Update() {
  if (!focus_pending_)
    return;
  Rml::Element* dialog = document_->GetElementById("login");
  Rml::Element* input = document_->GetElementById(FieldId(row_));
  if (!open_ || row_ == kButtons) {
    focus_pending_ = false;
  } else if (dialog && input && dialog->IsVisible() && input->Focus()) {
    focus_pending_ = false;
    // The caret at the end: a name already there is to be added to.
    auto* field = static_cast<Rml::ElementFormControlInput*>(input);
    const int end = (int)field->GetValue().size();
    field->SetSelectionRange(end, end);
  }
}

bool SignInDialog::HandleKey(Rml::Event& event, int key) {
  const int row = row_;

  // Typing: the field gets every key except the few that leave it.
  if (editing_) {
    switch (key) {
    case Rml::Input::KI_RETURN:
    case Rml::Input::KI_NUMPADENTER:
      // Done with the field (on a console: the keyboard closed).
      event.StopPropagation();
      if (row == kUser) {
        if (Field(kUser).empty())
          MoveTo(kUser); // keyboard dismissed
        else
          Edit(kPassword);
      } else if (!Field(kPassword).empty()) {
        Submit();
      } else {
        // No password: dismissed, or an account without one. OK is next.
        MoveTo(kButtons);
        Set(model_, "login_button", button_, (int)kOk);
      }
      return true;
    case Rml::Input::KI_TAB:
      event.StopPropagation();
      if (row == kUser)
        Edit(kPassword);
      else
        MoveTo(kButtons);
      return true;
    case Rml::Input::KI_UP:
    case Rml::Input::KI_DOWN:
      event.StopPropagation();
      MoveTo(row + (key == Rml::Input::KI_UP ? -1 : 1));
      return true;
    case Rml::Input::KI_ESCAPE:
      event.StopPropagation();
      MoveTo(row);
      return true;
    case Rml::Input::KI_BACK:
      // Backspace deletes; in an empty field, back leaves it.
      if (Field(row).empty()) {
        event.StopPropagation();
        MoveTo(row);
      }
      return true;
    default:
      return true; // typing, moving the caret
    }
  }

  event.StopPropagation(); // the dialog is modal
  switch (key) {
  case Rml::Input::KI_ESCAPE:
  case Rml::Input::KI_BACK:
  case gamepad::kKeyOptions:
    Close();
    return true;
  case Rml::Input::KI_UP:
    MoveTo(row - 1);
    return true;
  case Rml::Input::KI_DOWN:
  case Rml::Input::KI_TAB:
    MoveTo(row + 1);
    return true;
  case Rml::Input::KI_LEFT:
  case Rml::Input::KI_RIGHT:
    if (row == kButtons)
      Set(model_, "login_button", button_, key == Rml::Input::KI_LEFT ? (int)kCancel : (int)kOk);
    return true;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    if (row != kButtons)
      Edit(row);
    else if (button_ == kCancel)
      Close();
    else
      Submit();
    return true;
  default:
    return false;
  }
}

} // namespace ui
