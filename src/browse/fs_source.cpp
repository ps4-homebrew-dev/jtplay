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

#include "browse/match.h"
#include "browse/natural_sort.h"
#include "net/cancel.h"

namespace browse {

namespace {

std::string LowerExt(const std::string& name) {
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot + 1 >= name.size())
    return {};
  std::string ext = name.substr(dot + 1);
  for (char& c : ext)
    c = (char)std::tolower((unsigned char)c);
  return ext;
}

// Extension -> entry type; anything not listed here is not shown at all.
// Deliberately permissive on the video side; the player will tell us soon
// enough if it cannot open something.
bool ClassifyExt(const std::string& ext, Entry::Type& type) {
  static const std::pair<const char*, Entry::Type> kMap[] = {
    // Audio
    {"mp3",  Entry::Type::Audio},
    {"flac", Entry::Type::Audio},
    {"ogg",  Entry::Type::Audio},
    {"oga",  Entry::Type::Audio},
    {"opus", Entry::Type::Audio},
    {"m4a",  Entry::Type::Audio},
    {"aac",  Entry::Type::Audio},
    {"wav",  Entry::Type::Audio},
    {"wma",  Entry::Type::Audio},
    {"ape",  Entry::Type::Audio},
    {"mka",  Entry::Type::Audio},
    // Playlists, as stations hand them out; the player follows them.
    {"m3u",  Entry::Type::Audio},
    {"pls",  Entry::Type::Audio},
    // Video
    {"mkv",  Entry::Type::Video},
    {"mp4",  Entry::Type::Video},
    {"m4v",  Entry::Type::Video},
    {"mov",  Entry::Type::Video},
    {"avi",  Entry::Type::Video},
    {"webm", Entry::Type::Video},
    {"ts",   Entry::Type::Video},
    {"m2ts", Entry::Type::Video},
    {"mts",  Entry::Type::Video},
    {"mpg",  Entry::Type::Video},
    {"mpeg", Entry::Type::Video},
    {"vob",  Entry::Type::Video},
    {"wmv",  Entry::Type::Video},
    {"flv",  Entry::Type::Video},
    {"3gp",  Entry::Type::Video},
    // Images
    {"jpg",  Entry::Type::Image},
    {"jpeg", Entry::Type::Image},
    {"png",  Entry::Type::Image},
    {"gif",  Entry::Type::Image},
    {"bmp",  Entry::Type::Image},
    {"webp", Entry::Type::Image},
  };
  for (const auto& m : kMap) {
    if (ext == m.first) {
      type = m.second;
      return true;
    }
  }
  return false;
}

} // namespace

bool ClassifyFileName(const std::string& name, Entry::Type& type) {
  return ClassifyExt(LowerExt(name), type);
}

namespace {

// Case-insensitive match against the usual cover art file names.
bool IsCoverName(const std::string& name) {
  std::string lower = name;
  for (char& c : lower)
    c = (char)std::tolower((unsigned char)c);
  for (const char* c : {"cover.jpg", "cover.jpeg", "cover.png", "folder.jpg",
                        "folder.jpeg", "folder.png", "front.jpg", "front.png",
                        "albumart.jpg", "albumart.png"}) {
    if (lower == c)
      return true;
  }
  return false;
}

// Whether 'path' has a "." or ".." among its components. No id this
// source hands out has one (names starting with a dot are not listed), so
// one that does was made elsewhere, and ".." would climb out of the root
// past a check by prefix.
bool HasDotSegment(const std::string& path) {
  size_t at = 0;
  while (at <= path.size()) {
    size_t end = path.find('/', at);
    if (end == std::string::npos)
      end = path.size();
    const std::string part = path.substr(at, end - at);
    if (part == "." || part == "..")
      return true;
    at = end + 1;
  }
  return false;
}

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

  // Audio tracks inherit the directory's cover art, album-folder style.
  if (!cover.empty()) {
    for (Entry& e : files) {
      if (e.IsAudio() && e.image.empty())
        e.image = FileUri(cover);
    }
  }

  auto by_name = [](const Entry& a, const Entry& b) {
    return NaturalLess(a.name, b.name);
  };
  std::sort(folders.begin(), folders.end(), by_name);
  std::sort(files.begin(), files.end(), by_name);

  out = std::move(folders);
  out.insert(out.end(),
             std::make_move_iterator(files.begin()),
             std::make_move_iterator(files.end()));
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

namespace {

// "/mnt/usb3" -> "/mnt/usb": the kind of mount point, which a drive moved
// to another port keeps.
std::string MountKind(const std::string& root) {
  size_t end = root.size();
  while (end > 0 && std::isdigit((unsigned char)root[end - 1]))
    end--;
  return end < root.size() ? root.substr(0, end) : std::string();
}

bool Exists(const std::string& path) {
  struct stat st = {};
  return ::stat(path.c_str(), &st) == 0;
}

} // namespace

bool FsSource::Adopts(const std::string& key, const std::vector<std::string>& ids) const {
  if (key.compare(0, 3, "fs:") != 0 || ids.empty())
    return false;
  const std::string old_root = key.substr(3);
  const std::string kind = MountKind(root_);
  // (Asked only of a key not found this time: no drive is in that port
  // now, though its empty mount point may be there.)
  if (kind.empty() || old_root == root_ || MountKind(old_root) != kind)
    return false; // not a numbered mount of the same kind
  size_t under = 0, here = 0;
  for (const std::string& id : ids) {
    if (id.compare(0, old_root.size() + 1, old_root + "/") != 0)
      continue;
    under++;
    if (Exists(AdoptedId(key, id)))
      here++;
  }
  return under > 0 && here * 2 > under;
}

std::string FsSource::AdoptedId(const std::string& key, const std::string& id) const {
  if (key.compare(0, 3, "fs:") != 0)
    return id;
  const std::string old_root = key.substr(3);
  for (const char* prefix : {"", "file://"}) {
    const std::string from = prefix + old_root;
    if (id == from)
      return prefix + root_;
    if (id.compare(0, from.size() + 1, from + "/") == 0)
      return std::string(prefix) + root_ + id.substr(from.size());
  }
  return id;
}

namespace {

bool IsDirectory(const std::string& path) {
  struct stat st = {};
  return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

#if defined(__ORBIS__)
// A mount point with nothing in it is a USB port without a drive.
bool HasEntries(const std::string& path) {
  DIR* d = ::opendir(path.c_str());
  if (!d)
    return false;
  bool any = false;
  while (struct dirent* de = ::readdir(d)) {
    if (std::strcmp(de->d_name, ".") != 0 && std::strcmp(de->d_name, "..") != 0) {
      any = true;
      break;
    }
  }
  ::closedir(d);
  return any;
}
#endif

} // namespace

bool FsProvider::Discover(std::vector<SourcePtr>& out, std::string&) {
#if defined(__ORBIS__)
  for (int i = 0; i < 8; i++) {
    const std::string path = "/mnt/usb" + std::to_string(i);
    if (IsDirectory(path) && HasEntries(path))
      out.push_back(std::make_shared<FsSource>("USB drive " + std::to_string(i + 1), path));
  }
  if (IsDirectory("/mnt/ext0") && HasEntries("/mnt/ext0"))
    out.push_back(std::make_shared<FsSource>("Extended storage", "/mnt/ext0"));
  if (IsDirectory("/data"))
    out.push_back(std::make_shared<FsSource>("Internal storage", "/data"));
#else
  if (const char* home = std::getenv("HOME")) {
    if (*home && IsDirectory(home) && std::string(home) != "/")
      out.push_back(std::make_shared<FsSource>("Home folder", home));
  }
#endif
  out.push_back(std::make_shared<FsSource>("Entire filesystem", "/"));
  return true;
}

} // namespace browse
