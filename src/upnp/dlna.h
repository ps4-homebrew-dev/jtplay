// SPDX-License-Identifier: GPL-3.0-or-later
//
// The DLNA client: turning an SSDP LOCATION into a MediaServer (device
// description and ContentDirectory control URL), and browsing it with SOAP
// calls. All blocking network I/O, for worker threads only.
#ifndef UPNP_DLNA_H
#define UPNP_DLNA_H

#include <cstdint>
#include <string>
#include <vector>

namespace upnp {

struct MediaServer {
  std::string friendly_name;
  std::string model;       // "<manufacturer> <modelName>", best effort
  std::string udn;         // uuid:... from the description
  std::string location;    // description document URL (shown as the host)
  std::string control_url; // absolute ContentDirectory control URL
  // What the server's relative URLs resolve against: the description's
  // <URLBase>, or else the description's own URL.
  std::string base_url;
  // The server's icon from its <iconList>, absolute; "" if none.
  std::string icon_url;
  // GetSearchCapabilities: the properties Search can look in, comma separated
  // ("*" for all); "" when it cannot search.
  std::string search_caps;
};

// One DIDL-Lite entry: a container ("folder") or an item with at least one
// <res> to play. Only what browse::Entry can carry is kept.
struct DidlObject {
  std::string id;
  std::string title;
  std::string upnp_class; // object.container..., object.item.videoItem...
  bool container = false;

  std::string artist; // dc:creator or upnp:artist
  std::string album;
  std::string genre;
  std::string date;      // dc:date
  std::string album_art; // upnp:albumArtURI, absolute
  std::string thumb;     // image <res> on a non-image item (JPEG_TN etc)

  std::string res_url;      // best playable resource (http-get preferred)
  int64_t res_size = -1;    // <res size="...">, bytes; -1 = unknown
  int64_t res_duration = 0; // <res duration="H:MM:SS.F">, seconds; 0 = unknown

  // Best artwork: announced cover art, else a server thumbnail (videos), else
  // nothing.
  const std::string& ArtUrl() const { return album_art.empty() ? thumb : album_art; }

  bool IsAudio() const { return upnp_class.rfind("object.item.audioItem", 0) == 0; }
  bool IsVideo() const { return upnp_class.rfind("object.item.videoItem", 0) == 0; }
  bool IsImage() const { return upnp_class.rfind("object.item.imageItem", 0) == 0; }
};

struct BrowseResult {
  std::vector<DidlObject> objects;
  uint32_t total_matches = 0;
};

// Fetches and parses the device description at 'location'. False (with 'error')
// if it is unreachable, not a MediaServer, or has no ContentDirectory.
bool DescribeServer(const std::string& location, MediaServer& out, std::string& error);

// ContentDirectory Browse of the direct children. The root is "0". Pages
// internally, returning up to 'max_objects'.
bool Browse(const MediaServer& server, const std::string& object_id, BrowseResult& out,
            std::string& error, size_t max_objects = 5000);

// Browse() from the 'start'th child. 'next' is where to continue, or 0 when all
// is in. If a request fails after some results came, the error is not reported;
// asking again from 'next' shows it or gets the rest.
bool BrowseFrom(const MediaServer& server, const std::string& object_id, uint32_t start,
                BrowseResult& out, uint32_t& next, std::string& error,
                size_t max_objects = 1000);

// GetSearchCapabilities, into 'caps' (see MediaServer::search_caps).
bool SearchCapabilities(const MediaServer& server, std::string& caps, std::string& error);
bool CanSearchTitles(const MediaServer& server);

// ContentDirectory Search under 'container_id' for objects whose title (and
// artist, album, genre, where supported) holds every word of 'query'. Paged as
// BrowseFrom().
bool Search(const MediaServer& server, const std::string& container_id,
            const std::string& query, uint32_t start, BrowseResult& out, uint32_t& next,
            std::string& error, size_t max_objects = 1000);

// Browse of the object itself (BrowseMetadata), for a current playable URL: the
// one seen while browsing (host, port, session) may be stale by the time a
// saved item is replayed.
bool BrowseMetadata(const MediaServer& server, const std::string& object_id, DidlObject& out,
                    std::string& error);

} // namespace upnp

#endif
