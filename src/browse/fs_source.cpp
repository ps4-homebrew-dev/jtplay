// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse/fs_source.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "browse/files.h"
#include "browse/match.h"
#include "net/cancel.h"

namespace browse {


namespace {

std::string TrimTrailingSlashes(std::string path) {
  while (path.size() > 1 && path.back() == '/')
    path.pop_back();
  return path;
}

// Ids stay plain absolute paths (that is what Browse() takes); the playable
// and artwork URIs get a scheme, like every other source. Not
// percent-encoded: both consumers (the player's file protocol and the
// app's artwork cache) strip the prefix and open the rest verbatim, which
// is what a path with spaces or '#' in it needs.
std::string FileUri(const std::string& path) {
  return "file://" + path;
}

} // namespace

FsSource::FsSource(std::string name, std::string root)
  : name_(std::move(name)), root_(TrimTrailingSlashes(std::move(root))) {}

bool FsSource::Browse(const std::string& id, Listing& out, std::string& error) {
  const std::string dir = TrimTrailingSlashes(id);

  // Ids come back from the UI verbatim, but stay paranoid: only paths
  // inside this source's root are browsable, and "a/../.." is not inside
  // 'a' however it starts.
  if (HasDotSegment(dir) ||
      (root_ != "/" &&
       (dir.compare(0, root_.size(), root_) != 0 ||
        (dir.size() > root_.size() && dir[root_.size()] != '/')))) {
    error = "path outside this source";
    return false;
  }

  DIR* d = ::opendir(dir.c_str());
  if (!d) {
    error = "cannot open " + dir + ": " + std::strerror(errno);
    return false;
  }

  const std::string prefix = dir == "/" ? std::string() : dir;
  std::string cover; // cover art for this directory, if any
  Listing folders;
  Listing files;

  while (struct dirent* de = ::readdir(d)) {
    const std::string name = de->d_name;
    if (name.empty() || name[0] == '.')
      continue;

    const std::string path = prefix + "/" + name;
    struct stat st = {};
    if (::stat(path.c_str(), &st) != 0)
      continue;

    Entry e;
    e.id = path;
    e.name = name;
    e.date = (int64_t)st.st_mtime;

    if (S_ISDIR(st.st_mode)) {
      e.type = Entry::Type::Folder;
      folders.push_back(std::move(e));
      continue;
    }
    if (!S_ISREG(st.st_mode))
      continue;
    if (!ClassifyFileName(name, e.type))
      continue;
    if (cover.empty() && IsCoverName(name))
      cover = path;

    e.size = (int64_t)st.st_size;
    e.uri = FileUri(path);
    if (e.IsImage())
      e.image = e.uri; // the image previews itself in the info panel
    files.push_back(std::move(e));
  }
  ::closedir(d);

  out = FolderListing(std::move(folders), std::move(files),
                      cover.empty() ? std::string() : FileUri(cover));
  return true;
}

namespace {

// How far a search looks: past these it lists what it found by then.
constexpr size_t kSearchMaxFolders = 5000;
constexpr int kSearchMaxDepth = 16;
constexpr auto kSearchMaxTime = std::chrono::seconds(10);
constexpr size_t kSearchMaxHits = 500;

std::string NormalFolder(const std::string& id) {
  std::string dir = id;
  while (dir.size() > 1 && dir.back() == '/')
    dir.pop_back();
  return dir;
}

} // namespace

bool FsSource::CanSearch(const std::string& folder_id) const {
  return NormalFolder(folder_id.empty() ? root_ : folder_id) != "/";
}

std::string FsSource::SearchHint(const std::string& folder_id) const {
  if (CanSearch(folder_id))
    return {};
  return "The whole filesystem is too much to search. Open a folder to search in it";
}

// Breadth first, so what is near comes first; every folder and playable
// file whose name holds all the words. Each folder is read once, however
// many ways lead to it (a link back up the tree).
bool FsSource::Search(const std::string& folder_id, const std::string& query, Listing& out,
                      std::string& error) {
  const std::vector<std::string> words = SearchWords(query);
  if (words.empty())
    return true;
  const std::string start = NormalFolder(folder_id.empty() ? root_ : folder_id);
  const auto deadline = std::chrono::steady_clock::now() + kSearchMaxTime;
  std::vector<std::pair<std::string, int>> queue{{start, 0}};
  std::set<std::pair<dev_t, ino_t>> seen;
  for (size_t at = 0; at < queue.size() && at < kSearchMaxFolders; at++) {
    if (net::Cancelled()) {
      error = net::kCancelledError;
      return false;
    }
    if (std::chrono::steady_clock::now() > deadline)
      break;
    const std::string dir = queue[at].first;
    const int depth = queue[at].second;
    struct stat st = {};
    if (::stat(dir.c_str(), &st) != 0 || !seen.insert({st.st_dev, st.st_ino}).second)
      continue;
    Listing listing;
    std::string e;
    if (!Browse(dir, listing, e)) {
      if (at == 0) {
        error = e;
        return false;
      }
      continue; // a folder that cannot be read: the others
    }
    for (Entry& entry : listing) {
      if (entry.IsFolder() && depth + 1 < kSearchMaxDepth)
        queue.emplace_back(entry.id, depth + 1);
      if (MatchesWords(entry.name, words)) {
        out.push_back(std::move(entry));
        if (out.size() >= kSearchMaxHits)
          return true;
      }
    }
  }
  return true;
}

// Local storage is the whole filesystem now. Sources there were once one
// per drive ("fs:/mnt/usb0", "fs:/data", a PC's home folder): what was
// saved under those is taken over here. Their ids are absolute paths, so
// they read the same.
bool FsSource::Adopts(const std::string& key, const std::vector<std::string>&) const {
  return root_ == "/" && key.compare(0, 3, "fs:") == 0 && key != Key();
}

std::string FsSource::AdoptedId(const std::string&, const std::string& id) const {
  return id;
}

bool FsProvider::Discover(std::vector<SourcePtr>& out, std::string&) {
  out.push_back(std::make_shared<FsSource>("Local storage", "/"));
  return true;
}

} // namespace browse
