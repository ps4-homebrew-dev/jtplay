// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sign-in dialog: a user name and a password, asked for together.
//
//   Sign in to "Home NAS"
//   The user name or password was not accepted.     (why, when there is one)
//   User name  [me                         ]
//   Password   [••••••                     ]
//   A user of a domain: DOMAIN\user
//                                  [Cancel] [OK]
//
// Up and down go between the two fields and the buttons, left and right
// between the buttons. Select on a field types into it (on a console, the
// system keyboard comes up); Return there, or the keyboard closing, moves
// on: from the user name to the password, and from a password typed to
// signing in (with none, to OK: an account may have no password). Tab
// goes from field to field. Back or Escape
// cancels (in a field: leaves it first).
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <algorithm>

#include "app.h"
#include "app_internal.h"
#include "gamepad.h"

using namespace appdetail;

namespace {

constexpr int kLoginUser = 0;
constexpr int kLoginPassword = 1;
constexpr int kLoginButtons = 2;
constexpr int kLoginCancel = 0;
constexpr int kLoginOk = 1;

const char* LoginFieldId(int row) {
  return row == kLoginUser ? "login-user" : "login-password";
}

} // namespace

void App::OpenSignIn(const std::string& title, const std::string& why, const std::string& user,
                     std::function<void(const std::string&, const std::string&)> done) {
  if (bind_menu_open_)
    CloseMenu();
  login_done_ = std::move(done);
  Set("login_title", bind_login_title_, Rml::String(title));
  Set("login_why", bind_login_why_, Rml::String(why));
  for (int row : {kLoginUser, kLoginPassword}) {
    if (Rml::Element* input = document_->GetElementById(LoginFieldId(row))) {
      input->SetAttribute("maxlength", std::to_string(kSmbSignInMaxLength));
      static_cast<Rml::ElementFormControl*>(input)->SetValue(row == kLoginUser ? user
                                                                                : std::string());
    }
  }
  Set("login_button", bind_login_button_, kLoginOk);
  Set("login_open", bind_login_open_, true);
  // Straight into the first field that wants typing: the user name, or
  // with one given (changing a sign-in, or a password not accepted), the
  // password.
  LoginEdit(user.empty() ? kLoginUser : kLoginPassword);
}

void App::CloseSignIn() {
  LoginStopEditing();
  login_done_ = nullptr;
  // The password does not stay in the document.
  if (Rml::Element* input = document_->GetElementById("login-password"))
    static_cast<Rml::ElementFormControl*>(input)->SetValue("");
  Set("login_open", bind_login_open_, false);
}

std::string App::LoginField(int row) const {
  Rml::Element* element = document_ ? document_->GetElementById(LoginFieldId(row)) : nullptr;
  if (!element)
    return {};
  const std::string raw = static_cast<Rml::ElementFormControl*>(element)->GetValue();
  if (row == kLoginPassword) {
    // A password as typed, spaces and all; only a line break is not part of it.
    std::string password;
    for (char c : raw)
      if (c != '\n' && c != '\r')
        password += c;
    return password;
  }
  // A user name without the line break and the spaces around it.
  std::string user;
  for (char c : raw)
    if (c != '\n' && c != '\r')
      user += c;
  const size_t first = user.find_first_not_of(" \t");
  if (first == std::string::npos)
    return {};
  return user.substr(first, user.find_last_not_of(" \t") - first + 1);
}

// Puts the focus (and the system keyboard) in a field, once the dialog is
// on screen (see Update: a data-if shows its element a frame later).
void App::LoginEdit(int row) {
  Set("login_row", bind_login_row_, row);
  login_editing_ = true;
  login_focus_pending_ = true;
}

void App::LoginStopEditing() {
  login_focus_pending_ = false;
  if (!login_editing_)
    return;
  login_editing_ = false;
  // Losing the focus is what takes the system keyboard down again.
  for (int row : {kLoginUser, kLoginPassword})
    if (Rml::Element* input = document_ ? document_->GetElementById(LoginFieldId(row)) : nullptr)
      input->Blur();
}

void App::LoginMoveTo(int row) {
  LoginStopEditing();
  Set("login_row", bind_login_row_, std::clamp(row, kLoginUser, kLoginButtons));
}

void App::LoginSubmit() {
  const std::string user = LoginField(kLoginUser);
  if (user.empty()) {
    LoginEdit(kLoginUser); // nothing to sign in with yet
    return;
  }
  const std::string password = LoginField(kLoginPassword);
  const auto done = login_done_;
  CloseSignIn();
  if (done)
    done(user, password);
}

void App::UpdateSignInFocus() {
  if (!login_focus_pending_)
    return;
  Rml::Element* dialog = document_->GetElementById("login");
  Rml::Element* input = document_->GetElementById(LoginFieldId(bind_login_row_));
  if (!bind_login_open_ || bind_login_row_ == kLoginButtons) {
    login_focus_pending_ = false;
  } else if (dialog && input && dialog->IsVisible() && input->Focus()) {
    login_focus_pending_ = false;
    // The caret after what is there: a name given is there to be added to.
    const int end = (int)static_cast<Rml::ElementFormControlInput*>(input)->GetValue().size();
    static_cast<Rml::ElementFormControlInput*>(input)->SetSelectionRange(end, end);
  }
}

void App::HandleKeyLogin(Rml::Event& event, int key) {
  const int row = bind_login_row_;

  // Typing into a field: the field has the keys, but for the few that
  // leave it.
  if (login_editing_) {
    switch (key) {
    case Rml::Input::KI_RETURN:
    case Rml::Input::KI_NUMPADENTER:
      // Done with this field (on a console: the keyboard closed).
      event.StopPropagation();
      if (row == kLoginUser) {
        if (LoginField(kLoginUser).empty()) {
          LoginMoveTo(kLoginUser); // the keyboard dismissed: back to the dialog
        } else {
          LoginEdit(kLoginPassword);
        }
      } else if (!LoginField(kLoginPassword).empty()) {
        LoginSubmit(); // a password typed and confirmed: sign in with it
      } else {
        // None (the keyboard dismissed, or an account without one): OK
        // is a press away.
        LoginMoveTo(kLoginButtons);
        Set("login_button", bind_login_button_, kLoginOk);
      }
      return;
    case Rml::Input::KI_TAB:
      event.StopPropagation();
      if (row == kLoginUser)
        LoginEdit(kLoginPassword);
      else
        LoginMoveTo(kLoginButtons);
      return;
    case Rml::Input::KI_UP:
    case Rml::Input::KI_DOWN:
      event.StopPropagation();
      LoginMoveTo(row + (key == Rml::Input::KI_UP ? -1 : 1));
      return;
    case Rml::Input::KI_ESCAPE:
      event.StopPropagation();
      LoginMoveTo(row);
      return;
    case Rml::Input::KI_BACK:
      // Backspace belongs to the field; with nothing in it, back leaves it.
      if (LoginField(row).empty()) {
        event.StopPropagation();
        LoginMoveTo(row);
      }
      return;
    default:
      return; // typing and moving the caret: the field's business
    }
  }

  event.StopPropagation(); // the dialog is modal
  switch (key) {
  case Rml::Input::KI_ESCAPE:
  case Rml::Input::KI_BACK:
  case gamepad::kKeyOptions:
    CloseSignIn();
    return;
  case Rml::Input::KI_UP:
    LoginMoveTo(row - 1);
    return;
  case Rml::Input::KI_DOWN:
  case Rml::Input::KI_TAB:
    LoginMoveTo(row + 1);
    return;
  case Rml::Input::KI_LEFT:
  case Rml::Input::KI_RIGHT:
    if (row == kLoginButtons)
      Set("login_button", bind_login_button_,
          key == Rml::Input::KI_LEFT ? kLoginCancel : kLoginOk);
    return;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    if (row != kLoginButtons)
      LoginEdit(row);
    else if (bind_login_button_ == kLoginCancel)
      CloseSignIn();
    else
      LoginSubmit();
    return;
  default:
    HandleTransportKey(key); // a remote's pause and stop reach what plays
    return;
  }
}
