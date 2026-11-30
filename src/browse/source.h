// SPDX-License-Identifier: GPL-3.0-or-later
//
// The browse abstraction: a Source is one browsable tree of media (a DLNA
// server, a local directory, ...) and a Provider discovers Sources of one
// kind. The app only ever talks to these interfaces; everything protocol
// specific lives in the implementations (dlna_source.cpp, fs_source.cpp).
//
// All Browse()/Discover() calls are blocking I/O; the app invokes them from
// its worker threads only, and may give up on one that is under way: the
// calling thread then has a cancelled token in scope (net/cancel.h), which
// whatever the source waits on is expected to honour. Sources are handed
// around as shared_ptr so an in-flight browse survives a rescan that
// replaces the source list.
#ifndef BROWSE_SOURCE_H
#define BROWSE_SOURCE_H

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace browse {

// One entry of a listing: either a folder or a (hopefully) playable item.
//
// What the UI draws, sorts on and what the player opens, and nothing else.
// It is not modelled on any one protocol; every source projects its native
// objects onto this, dropping whatever does not fit.
struct Entry {
  enum class Type { Folder, Audio, Video, Image, Other };

  // Opaque and source specific: a path, a DIDL object id, a uuid, ...
  // Handed back to Browse() for folders and to Resolve() for items, so it
  // has to mean something to the source that minted it and to nobody else.
  std::string id;
  Type type = Type::Other;

  // What to show: one line of title, one line of anything else worth
  // knowing ("Miles Davis - Kind of Blue", a plot summary, a station
  // tagline). Both are display strings; nothing parses them.
  std::string name;
  std::string description;

  // Artwork and media, as URIs the app can open: file://, http://,
  // https://, or anything else ffmpeg understands. 'image' is empty when
  // there is no artwork; 'uri' may be empty when the source mints one on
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

// What the player is handed to play an entry: the address, and what it takes
// to be let in and understood. Made by Source::Resolve() at the moment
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

// The type as a word ("folder", "audio", "video", "image", "other"): what
// plugins write, what the library file stores, and the class the UI tints
// artwork tiles by.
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

// One browsable tree of media.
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
  // "fs:/mnt/usb0"), so favorites and resume points saved against it can
  // find it again. Entry ids are only meaningful together with this.
  virtual std::string Key() const { return Name(); }
  // Keys this source was known by before (an older way of making them):
  // what the library kept under those is moved to Key() when it is found.
  virtual std::vector<std::string> FormerKeys() const { return {}; }
  // For a source that may come back under another key (a USB drive in
  // another port): whether 'key', a source not found this time, was this
  // one, judging by 'ids' that were saved under it; and how such an id
  // reads here. Blocking (it may look at the disk); worker thread only.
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

  // Whether a folder lists quickly and can be listed beside another
  // browse: then the app previews a folder's contents while it has the
  // focus. Not a plugin's (its script runs one call at a time).
  virtual bool QuickToList() const { return false; }

  // Id of the root folder; passed back to Browse() to start.
  virtual std::string RootId() const = 0;

  // Lists the direct children of 'id'. Blocking; worker thread only.
  virtual bool Browse(const std::string& id, Listing& out,
                      std::string& error) = 0;

  // Browse(), a page at a time, for backends that hand out long listings
  // in pieces. 'cursor' is "" for the first page and otherwise what the
  // page before left in 'next'; 'next' is left "" when there is no more.
  // What a cursor holds (an offset, a page number, a URL) is the source's
  // business: the app only hands it back. The default lists everything at
  // once. Blocking; worker thread only.
  virtual bool BrowsePage(const std::string& id, const std::string& cursor, Listing& out,
                          std::string& next, std::string& error) {
    next.clear();
    if (!cursor.empty()) {
      error = "this source has no more to list";
      return false;
    }
    return Browse(id, out, error);
  }

  // Whether Search() can be asked from the folder 'folder_id' that is on
  // screen; the app offers Search only then. Cheap, and must not call into
  // anything slow: it runs on the main thread.
  virtual bool CanSearch(const std::string& /*folder_id*/) const {
    return false;
  }
  // When CanSearch() says no from 'folder_id' but there is something to
  // say about it (where it could, what to do instead): that, for the user.
  // "" (the default) leaves Search out of the menu. Cheap; main thread.
  virtual std::string SearchHint(const std::string& /*folder_id*/) const { return {}; }

  // Asks the source's backend for content matching 'query' (as opposed to
  // the app's own filter, which only narrows what is listed) and lists the
  // hits like Browse() lists a folder. 'folder_id' is the folder on screen,
  // for sources whose searches have a scope; most ignore it. An empty result
  // is a result; a failure is false with the reason in 'error'. Only called
  // when CanSearch() said yes. Blocking; worker thread only.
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

  // Turns 'entry' into something the player can open, immediately before
  // playback starts. The default hands back the uri captured while
  // browsing, which is all a DLNA server or a local file needs; sources
  // whose URIs carry a token that expires between listing and playing
  // override this and mint a fresh one from entry.id, and may add request
  // headers and subtitles while at it.
  //
  // Blocking (it may do I/O); worker thread only.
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

// The group of a source from its key alone, for one that is not found right
// now (a server switched off): where to look for it. Keys start with the
// kind of source: "fs:", "dlna:", "smb:" or "js:".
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

  // Appends whatever it finds to 'out'. Returning false (with a reason in
  // 'error') means the scan itself failed; an empty result is not an error.
  // Blocking; worker thread only.
  virtual bool Discover(std::vector<SourcePtr>& out, std::string& error) = 0;
};

} // namespace browse

#endif
