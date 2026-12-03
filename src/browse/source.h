// SPDX-License-Identifier: GPL-3.0-or-later
//
// The browse abstraction: a Source is one browsable tree of media (a DLNA
// server, a local directory, ...) and a Provider discovers Sources of one kind.
// The app only talks to these interfaces.
//
// Browse()/Discover() are blocking; the app calls them from worker threads
// only, and may give up on one: the thread then has a cancelled token in scope
// (net/cancel.h), which the source is expected to honour. Sources are
// shared_ptrs so an in-flight browse survives a rescan.
#ifndef BROWSE_SOURCE_H
#define BROWSE_SOURCE_H

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace browse {

// One entry of a listing: a folder or a (hopefully) playable item. Only what
// the UI draws and sorts on and what the player opens; every source maps its
// native objects onto this.
struct Entry {
  enum class Type { Folder, Audio, Video, Image, Other };

  // Opaque and source specific (a path, a DIDL object id, ...): handed back to
  // Browse() for folders and Resolve() for items.
  std::string id;
  Type type = Type::Other;

  // Display strings: a title, and one line of anything else worth knowing
  // ("Miles Davis - Kind of Blue", a plot summary).
  std::string name;
  std::string description;

  // URIs the app can open (file, http, https, anything ffmpeg reads). 'image'
  // is empty without artwork; 'uri' may be empty when the source mints one on
  // demand (see Source::Resolve).
  std::string image;
  std::string uri;

  // Optional facts for sorting and the info panel; a source fills in what
  // it knows and leaves the rest at "unknown".
  int64_t size = -1;      // bytes, -1 = unknown
  int64_t date = 0;       // seconds since the epoch (UTC), 0 = unknown
  int64_t duration = 0;   // seconds, 0 = unknown

  bool IsFolder() const { return type == Type::Folder; }
  bool IsAudio() const { return type == Type::Audio; }
  bool IsVideo() const { return type == Type::Video; }
  bool IsImage() const { return type == Type::Image; }
};

using Listing = std::vector<Entry>;

// What the player is handed to play an entry. Made by Source::Resolve() as
// playback starts, so anything short-lived in it is fresh.
struct Playable {
  std::string uri;

  // Sent with every request for the stream ("Referer", "Authorization",
  // "User-Agent", ...); only meaningful for http(s).
  std::vector<std::pair<std::string, std::string>> headers;

  // Subtitles that are not in the stream itself.
  struct Subtitle {
    std::string uri;
    std::string language; // "sv", "eng", ...; "" = unknown
    std::string title;    // "Swedish (hearing impaired)"; "" = none
  };
  std::vector<Subtitle> subtitles;

  // Audio languages not to start with, though the stream marks them as its
  // default (see Player::Media).
  std::vector<std::string> avoid_audio;
};

// The type as a word ("folder", "audio", "video", "image", "other"): used by
// plugins, the library file and the UI's tile classes.
inline const char* TypeName(Entry::Type type) {
  switch (type) {
  case Entry::Type::Folder: return "folder";
  case Entry::Type::Audio:  return "audio";
  case Entry::Type::Video:  return "video";
  case Entry::Type::Image:  return "image";
  default:                  return "other";
  }
}

inline Entry::Type TypeFromName(const std::string& name) {
  if (name == "folder") return Entry::Type::Folder;
  if (name == "audio")  return Entry::Type::Audio;
  if (name == "video")  return Entry::Type::Video;
  if (name == "image")  return Entry::Type::Image;
  return Entry::Type::Other;
}

class Source {
public:
  virtual ~Source() = default;

  virtual const std::string& Name() const = 0;   // row title
  virtual const std::string& Detail() const = 0; // row subtitle (host, path)
  virtual const char* Icon() const = 0;          // emoji glyph for the row
  // A picture for it in the Sources list (a logo, a channel's artwork); ""
  // for none, when the list shows artwork seen in the source, or its icon.
  virtual const std::string& Image() const {
    static const std::string none;
    return none;
  }

  // Identifies the source across rescans and restarts ("dlna:uuid:...",
  // "fs:/mnt/usb0"), so saved favorites and resume points find it again.
  virtual std::string Key() const { return Name(); }
  // Keys this source was known by before (an older way of making them):
  // what the library kept under those is moved to Key() when it is found.
  virtual std::vector<std::string> FormerKeys() const { return {}; }
  // For a source that may come back under another key (a USB drive in another
  // port): whether 'key', not found this time, was this one, judging by 'ids'
  // saved under it. Blocking; worker thread only.
  virtual bool Adopts(const std::string& /*key*/, const std::vector<std::string>& /*ids*/) const {
    return false;
  }
  virtual std::string AdoptedId(const std::string& /*key*/, const std::string& id) const {
    return id;
  }

  // What kind of source it is (its group is looked for on its own, see
  // App::StartDiscovery).
  enum class Group { Local, Network, Plugin };
  virtual Group SourceGroup() const { return Group::Plugin; }

  // Whether a folder lists quickly and alongside another browse, so the app can
  // preview folder contents on focus. Not plugins (one call at a time).
  virtual bool QuickToList() const { return false; }

  // Id of the root folder; passed back to Browse() to start.
  virtual std::string RootId() const = 0;

  // Lists the direct children of 'id'. Blocking; worker thread only.
  virtual bool Browse(const std::string& id, Listing& out,
                      std::string& error) = 0;

  // Browse() a page at a time. 'cursor' is "" for the first page, then the
  // previous page's 'next'; 'next' is left "" at the end. The cursor is opaque
  // to the app. The default lists everything at once. Blocking; worker thread
  // only.
  virtual bool BrowsePage(const std::string& id, const std::string& cursor, Listing& out,
                          std::string& next, std::string& error) {
    next.clear();
    if (!cursor.empty()) {
      error = "this source has no more to list";
      return false;
    }
    return Browse(id, out, error);
  }

  // Whether Search() can be asked from folder 'folder_id'. Runs on the main
  // thread: must be cheap.
  virtual bool CanSearch(const std::string& /*folder_id*/) const {
    return false;
  }
  // When CanSearch() says no but there is something to tell the user (where it
  // could, what to do instead). "" leaves Search out of the menu. Cheap; main
  // thread.
  virtual std::string SearchHint(const std::string& /*folder_id*/) const { return {}; }

  // Asks the backend for content matching 'query' (unlike the app's filter,
  // which only narrows the listing). 'folder_id' scopes the search for sources
  // that support it. An empty result is a result; failure is false with
  // 'error'. Blocking; worker thread only.
  virtual bool Search(const std::string& /*folder_id*/,
                      const std::string& /*query*/, Listing& /*out*/,
                      std::string& error) {
    error = "this source cannot search";
    return false;
  }

  // Search(), a page at a time; 'cursor' and 'next' as for BrowsePage().
  virtual bool SearchPage(const std::string& folder_id, const std::string& query,
                          const std::string& cursor, Listing& out, std::string& next,
                          std::string& error) {
    next.clear();
    if (!cursor.empty()) {
      error = "this source has no more to list";
      return false;
    }
    return Search(folder_id, query, out, error);
  }

  // Turns 'entry' into something playable, right before playback. The default
  // returns the uri from browsing, enough for DLNA and local files; sources
  // whose URIs carry expiring tokens mint a fresh one from entry.id and may add
  // headers and subtitles. Blocking; worker thread only.
  virtual bool Resolve(const Entry& entry, Playable& out, std::string& error) {
    out.uri = entry.uri;
    if (out.uri.empty()) {
      error = "this item has nothing to play";
      return false;
    }
    return true;
  }
};

using SourcePtr = std::shared_ptr<Source>;

// A source's group from its key alone ("fs:", "dlna:", "smb:", "js:"), for one
// not found right now.
inline Source::Group GroupOfKey(const std::string& key) {
  if (key.compare(0, 3, "fs:") == 0)
    return Source::Group::Local;
  if (key.compare(0, 5, "dlna:") == 0 || key.compare(0, 4, "smb:") == 0)
    return Source::Group::Network;
  return Source::Group::Plugin;
}

// Discovers Sources of one kind (SSDP scan, mounted filesystems, ...).
class Provider {
public:
  virtual ~Provider() = default;

  // For error messages ("DLNA: no route to host"); "" when the provider's
  // errors say for themselves what they are about.
  virtual const char* Name() const = 0;

  // The group of the sources it finds; each group is looked for on its own.
  virtual Source::Group SourceGroup() const { return Source::Group::Plugin; }

  // Appends what it finds to 'out'. False (with 'error') means the scan failed;
  // an empty result is not an error. Blocking; worker thread only.
  virtual bool Discover(std::vector<SourcePtr>& out, std::string& error) = 0;
};

} // namespace browse

#endif
