// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse/files.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "browse/natural_sort.h"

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

bool IsCoverName(const std::string& name) {
  std::string lower = name;
  for (char& c : lower)
    c = (char)std::tolower((unsigned char)c);
  for (const char* c : {"cover.jpg", "cover.jpeg", "cover.png", "folder.jpg", "folder.jpeg",
                        "folder.png", "front.jpg", "front.png", "albumart.jpg", "albumart.png"})
    if (lower == c)
      return true;
  return false;
}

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

Listing FolderListing(Listing folders, Listing files, const std::string& cover) {
  if (!cover.empty())
    for (Entry& e : files)
      if (e.IsAudio() && e.image.empty())
        e.image = cover;
  auto by_name = [](const Entry& a, const Entry& b) { return NaturalLess(a.name, b.name); };
  std::sort(folders.begin(), folders.end(), by_name);
  std::sort(files.begin(), files.end(), by_name);
  folders.insert(folders.end(), std::make_move_iterator(files.begin()),
                 std::make_move_iterator(files.end()));
  return folders;
}

} // namespace browse
