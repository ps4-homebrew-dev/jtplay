// SPDX-License-Identifier: GPL-3.0-or-later
//
// browse::Source / browse::Provider for SMB servers (Samba, a NAS, a Mac),
// found on the network by mDNS and read as a guest through libsmb2
// (smb/smb.h). Nothing to configure: a server that announces itself shows
// up among the network servers, its shares as its top folders.
#ifndef BROWSE_SMB_SOURCE_H
#define BROWSE_SMB_SOURCE_H

#include <string>

#include "browse/source.h"
#include "smb/smb.h"
#include "../icons.h"

namespace browse {

class SmbSource : public Source {
public:
  explicit SmbSource(smb::Server server);

  const std::string& Name() const override { return server_.name; }
  // Its host name: what its sign-in is kept under (smb::SetCredentials).
  const std::string& Host() const { return server_.host; }
  const std::string& Detail() const override { return detail_; }
  const char* Icon() const override { return icon::kServer; }
  // By host name, which outlives an address handed out again by DHCP.
  std::string Key() const override { return "smb:" + server_.host; }
  Group SourceGroup() const override { return Group::Network; }
  bool QuickToList() const override { return true; }

  // "/" lists the shares; "/<share>/<path>" a folder in one.
  std::string RootId() const override { return "/"; }
  bool Browse(const std::string& id, Listing& out, std::string& error) override;
  // The address as of now: the one listed with may be out of date (an item
  // played from Continue watching after the server got a new address).
  bool Resolve(const Entry& entry, Playable& out, std::string& error) override;

private:
  smb::Server server_;
  std::string detail_;
};

class SmbProvider : public Provider {
public:
  explicit SmbProvider(int discovery_wait_ms);

  const char* Name() const override { return "SMB"; }
  Source::Group SourceGroup() const override { return Source::Group::Network; }
  bool Discover(std::vector<SourcePtr>& out, std::string& error) override;

private:
  int discovery_wait_ms_;
};

// "/share/a/b" -> ("share", "/a/b"); "/share" -> ("share", "/"). False for
// "/", for anything with a "." or ".." in it, and for what is not a path.
bool SplitSmbId(const std::string& id, std::string& share, std::string& path);

} // namespace browse

#endif
