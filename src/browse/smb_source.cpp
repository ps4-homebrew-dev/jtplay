// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse/smb_source.h"

#include <algorithm>
#include <cctype>
#include <utility>
#include <vector>

#include "browse/files.h"

namespace browse {

bool SplitSmbId(const std::string& id, std::string& share, std::string& path) {
  if (id.empty() || id[0] != '/')
    return false;
  // The parts, empty ones (a doubled or trailing slash) dropped.
  std::vector<std::string> parts;
  size_t at = 1;
  while (at <= id.size()) {
    size_t end = id.find('/', at);
    if (end == std::string::npos)
      end = id.size();
    std::string part = id.substr(at, end - at);
    if (part == "." || part == ".." || part.find('\\') != std::string::npos)
      return false;
    if (!part.empty())
      parts.push_back(std::move(part));
    at = end + 1;
  }
  if (parts.empty())
    return false;
  share = parts[0];
  path.clear();
  for (size_t i = 1; i < parts.size(); i++)
    path += "/" + parts[i];
  if (path.empty())
    path = "/";
  return true;
}

// ---------------------------------------------------------------------------
// SmbSource
// ---------------------------------------------------------------------------

SmbSource::SmbSource(smb::Server server) : server_(std::move(server)) {
  smb::NoteServer(server_.address, server_.host);
  const size_t colon = server_.address.rfind(':');
  const std::string address =
    colon == std::string::npos || server_.address.substr(colon + 1) != "445"
      ? server_.address
      : server_.address.substr(0, colon);
  detail_ = "SMB  -  " + address;
}

bool SmbSource::Browse(const std::string& id, Listing& out, std::string& error) {
  // The server: its shares, as folders.
  if (id.find_first_not_of('/') == std::string::npos) {
    std::vector<std::string> shares;
    if (!smb::ListShares(server_.address, shares, error))
      return false;
    Listing folders;
    for (const std::string& share : shares) {
      Entry e;
      e.id = "/" + share;
      e.name = share;
      e.type = Entry::Type::Folder;
      folders.push_back(std::move(e));
    }
    out = FolderListing(std::move(folders), {}, std::string());
    return true;
  }

  std::string share, dir;
  if (!SplitSmbId(id, share, dir)) {
    error = "not a folder of this server";
    return false;
  }

  smb::Client client;
  std::vector<smb::DirEntry> entries;
  if (!client.Connect(server_.address, share, error) || !client.List(dir, entries, error))
    return false;

  const std::string prefix = "/" + share + (dir == "/" ? std::string() : dir);
  std::string cover;
  Listing folders, files;
  for (const smb::DirEntry& de : entries) {
    if (de.name.empty() || de.name[0] == '.')
      continue;
    Entry e;
    e.id = prefix + "/" + de.name;
    e.name = de.name;
    e.date = de.mtime;
    if (de.folder) {
      e.type = Entry::Type::Folder;
      folders.push_back(std::move(e));
      continue;
    }
    if (!ClassifyFileName(de.name, e.type))
      continue;
    const std::string path = (dir == "/" ? std::string() : dir) + "/" + de.name;
    if (cover.empty() && IsCoverName(de.name))
      cover = path;
    e.size = de.size;
    e.uri = smb::MakeUri(server_.address, share, path);
    if (e.IsImage())
      e.image = e.uri; // the image previews itself in the info panel
    files.push_back(std::move(e));
  }

  out = FolderListing(std::move(folders), std::move(files),
                      cover.empty() ? std::string() : smb::MakeUri(server_.address, share, cover));
  return true;
}

bool SmbSource::Resolve(const Entry& entry, Playable& out, std::string& error) {
  std::string share, path;
  if (!SplitSmbId(entry.id, share, path) || path == "/") {
    error = "this item has nothing to play";
    return false;
  }
  out.uri = smb::MakeUri(server_.address, share, path);
  return true;
}

// ---------------------------------------------------------------------------
// SmbProvider
// ---------------------------------------------------------------------------

SmbProvider::SmbProvider(int discovery_wait_ms) : discovery_wait_ms_(discovery_wait_ms) {}

bool SmbProvider::Discover(std::vector<SourcePtr>& out, std::string& error) {
  std::vector<smb::Server> servers;
  const bool ok = smb::DiscoverServers(discovery_wait_ms_, servers, error);
  for (smb::Server& s : servers)
    out.push_back(std::make_shared<SmbSource>(std::move(s)));
  return ok;
}

} // namespace browse
