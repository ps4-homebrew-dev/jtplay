// SPDX-License-Identifier: GPL-3.0-or-later
//
// browse::Source over a local directory tree, and the provider that offers
// the filesystem root.
#ifndef BROWSE_FS_SOURCE_H
#define BROWSE_FS_SOURCE_H

#include "browse/source.h"
#include "../icons.h"

namespace browse {

class FsSource : public Source {
public:
  FsSource(std::string name, std::string root);

  const std::string& Name() const override { return name_; }
  const std::string& Detail() const override { return root_; }
  const char* Icon() const override { return icon::kDrive; }
  std::string Key() const override { return "fs:" + root_; }
  Group SourceGroup() const override { return Group::Local; }
  std::string RootId() const override { return root_; }
  bool Browse(const std::string& id, Listing& out, std::string& error) override;
  // By name, through the folders under the one searched from (not from
  // the top of the whole filesystem: that is the system's, and endless).
  bool CanSearch(const std::string& folder_id) const override;
  std::string SearchHint(const std::string& folder_id) const override;
  bool Search(const std::string& folder_id, const std::string& query, Listing& out,
              std::string& error) override;
  // A drive of the same kind (USB) left in another port: when most of the
  // files saved from there are here, at the same place under this root.
  bool Adopts(const std::string& key, const std::vector<std::string>& ids) const override;
  std::string AdoptedId(const std::string& key, const std::string& id) const override;

private:
  std::string name_;
  std::string root_;
};

// The type of a file going by its extension ("clip.MKV" is a video); false
// for anything the browser does not list.
bool ClassifyFileName(const std::string& name, Entry::Type& type);

// Offers the places media usually lives as their own sources, so they are
// one press away: USB drives and /data on the console, the home directory
// on a PC; plus the whole filesystem as a last resort.
class FsProvider : public Provider {
public:
  const char* Name() const override { return "fs"; }
  Source::Group SourceGroup() const override { return Source::Group::Local; }
  bool Discover(std::vector<SourcePtr>& out, std::string& error) override;
};

} // namespace browse

#endif
