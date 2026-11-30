// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sign-in dialog: a user name and a password, with Cancel and OK.
//
//   Sign in to Home NAS
//   The user name or password was not accepted.   (a reason, if any)
//   User name  [alice              ]
//   Password   [••••••             ]
//                         [Cancel] [OK]
//
// Up and down move between the fields and the buttons. Select on a field
// types into it (on a console, the system keyboard opens). Finishing the
// user name goes on to the password; finishing the password signs in.
// Back or Escape leaves a field, then cancels.
//
// The markup is #login in assets/main.rml.
#ifndef UI_SIGN_IN_DIALOG_H
#define UI_SIGN_IN_DIALOG_H

#include <functional>
#include <string>

#include <RmlUi/Core.h>

namespace ui {

class SignInDialog {
public:
  using Done = std::function<void(const std::string& user, const std::string& password)>;

  // Setup: its variables in the data model, then the loaded document.
  void Bind(Rml::DataModelConstructor& ctor);
  void Attach(Rml::ElementDocument* document) { document_ = document; }

  // 'why' is shown above the fields ("" for none); 'user' fills in the
  // first one. 'done' is called on OK only.
  void Open(const std::string& title, const std::string& why, const std::string& user,
            Done done);
  void Close();
  bool IsOpen() const { return open_; }

  // A key while the dialog is open. False for a key it has no use for,
  // which the app may still act on (a remote's pause).
  bool HandleKey(Rml::Event& event, int key);

  // Every frame: puts the focus in a field once the dialog is on screen.
  void Update();

private:
  enum Row { kUser, kPassword, kButtons };
  enum Button { kCancel, kOk };

  std::string Field(int row) const;
  void Edit(int row);      // the focus (and the keyboard) into a field
  void StopEditing();
  void MoveTo(int row);
  void Submit();

  Rml::DataModelHandle model_;
  Rml::ElementDocument* document_ = nullptr;
  Done done_;
  bool editing_ = false;
  bool focus_pending_ = false;
  // Bound to the markup.
  bool open_ = false;
  Rml::String title_;
  Rml::String why_;
  int row_ = kUser;
  int button_ = kOk;
};

} // namespace ui

#endif
