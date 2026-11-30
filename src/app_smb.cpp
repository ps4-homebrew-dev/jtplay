// SPDX-License-Identifier: GPL-3.0-or-later
//
// Signing in to SMB servers. A share is read as a guest until its server is
// given a user name and password: asked for (in the sign-in dialog,
// ui/sign_in_dialog.h) as soon as a folder fails for want of one, and again on
// select there after Cancel. Kept by the server's host name in the settings
// file.
#include "app.h"
#include "app_internal.h"
#ifdef JTPLAY_SMB
#include "browse/smb_source.h"
#endif

using namespace appdetail;

namespace {

#ifdef JTPLAY_SMB
const browse::SmbSource* AsSmb(const browse::SourcePtr& source) {
  return dynamic_cast<const browse::SmbSource*>(source.get());
}
#endif

} // namespace

bool App::SmbSignInError(const std::string& error) const {
#ifdef JTPLAY_SMB
  return AsSmb(current_source_) && smb::IsSignInError(error);
#else
  (void)error;
  return false;
#endif
}

bool App::SmbSignInWanted() {
  const BrowseLevel* level = CurrentLevel();
  return level && SmbSignInError(level->error);
}

void App::SetSmbSignIn(const std::string& host, const std::string& user,
                       const std::string& password) {
  if (user.empty())
    smb_sign_ins_.erase(host);
  else
    smb_sign_ins_[host] = {user, password};
#ifdef JTPLAY_SMB
  smb::SetCredentials(host, {user, password});
#endif
  SaveSettings();
}

void App::PromptSmbSignIn(const browse::SourcePtr& source, std::function<void()> then) {
#ifdef JTPLAY_SMB
  const browse::SmbSource* smb = AsSmb(source);
  if (!smb)
    return;
  const std::string host = smb->Host();
  const auto known = smb_sign_ins_.find(host);
  const std::string user = known == smb_sign_ins_.end() ? std::string() : known->second.first;
  // Asked for again after a refusal: why, above the fields.
  const BrowseLevel* level = CurrentLevel();
  const std::string why = level && source == current_source_ &&
                              level->error == smb::kSignInRefused
                            ? level->error : std::string();
  if (menu_.IsOpen())
    menu_.Close();
  sign_in_.Open("Sign in to " + smb->Name(), why, user,
    [this, host, then](const std::string& user, const std::string& password) {
      SetSmbSignIn(host, user, password);
      if (then)
        then();
    });
#else
  (void)source;
  (void)then;
#endif
}
