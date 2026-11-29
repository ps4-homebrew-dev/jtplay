// SPDX-License-Identifier: GPL-3.0-or-later
//
// The DLNA client side: turning an SSDP LOCATION into a usable MediaServer
// (device description + ContentDirectory control URL), and browsing that
// server's content tree with SOAP Browse calls.
//
// Everything here is blocking network I/O; the app calls it from a worker
// thread only.
#ifndef UPNP_DLNA_H
#define UPNP_DLNA_H

#include <cstdint>
#include <string>
#include <vector>

namespace upnp {

// A discovered media server, ready to be browsed.
struct MediaServer {
  std::string friendly_name;
  std::string model;       // "<manufacturer> <modelName>", best effort
  std::string udn;         // uuid:... from the description
  std::string location;    // description document URL (shown as the host)
  std::string control_url; // absolute ContentDirectory control URL
  // What relative URLs of the server's resolve against: the description's
  // <URLBase>, or the description's own URL without one.
  std::string base_url;
  // The server's own icon from the description's <iconList>, absolute; ""
  // when it announces none.
  std::string icon_url;
  // GetSearchCapabilities: the properties Search can look in, comma
  // separated ("*" for all); "" when it cannot search.
  std::string search_caps;
};

// One entry of a DIDL-Lite listing: either a container ("folder") or an
// item with at least one <res> to play. Only what browse::Entry can carry
// is kept; DIDL's remaining metadata is dropped while parsing.
struct DidlObject {
  std::string id;
  std::string title;
  std::string upnp_class; // object.container..., object.item.videoItem...
  bool container = false;

  // Metadata, all optional.
  std::string artist; // dc:creator or upnp:artist
  std::string album;
  std::string genre;
  std::string date;      // dc:date
  std::string album_art; // upnp:albumArtURI, absolute
  std::string thumb;     // image <res> on a non-image item (JPEG_TN etc)

  std::string res_url;      // best playable resource (http-get preferred)
  int64_t res_size = -1;    // <res size="...">, bytes; -1 = unknown
  int64_t res_duration = 0; // <res duration="H:MM:SS.F">, seconds; 0 = unknown

  // Best artwork URL for this object: cover art if announced, otherwise a
  // server-generated thumbnail (videos), otherwise nothing.
  const std::string& ArtUrl() const { return album_art.empty() ? thumb : album_art; }

  bool IsAudio() const { return upnp_class.rfind("object.item.audioItem", 0) == 0; }
  bool IsVideo() const { return upnp_class.rfind("object.item.videoItem", 0) == 0; }
  bool IsImage() const { return upnp_class.rfind("object.item.imageItem", 0) == 0; }
};

struct BrowseResult {
  std::vector<DidlObject> objects;
  uint32_t total_matches = 0;
};

// Fetches and parses the device description at 'location'. Returns false
// (with a reason in 'error') if the document is unreachable, is not a
// MediaServer, or exposes no ContentDirectory service.
bool DescribeServer(const std::string& location, MediaServer& out, std::string& error);

// ContentDirectory Browse with BrowseFlag=BrowseDirectChildren. The root of
// every server is object id "0". Handles the server's paging internally and
// returns up to 'max_objects' (a first page of a long listing).
bool Browse(const MediaServer& server, const std::string& object_id, BrowseResult& out,
            std::string& error, size_t max_objects = 5000);

// Browse() from the 'start'th child on. 'next' is where to go on from for
// the rest, or 0 when it is all in: past 'max_objects', or when a request
// failed after some had come (the error then is not reported; asking from
// 'next' again shows it, or gets the rest).
bool BrowseFrom(const MediaServer& server, const std::string& object_id, uint32_t start,
                BrowseResult& out, uint32_t& next, std::string& error,
                size_t max_objects = 1000);

// GetSearchCapabilities, into 'caps' (see MediaServer::search_caps).
bool SearchCapabilities(const MediaServer& server, std::string& caps, std::string& error);
// Whether the server can search by title (its search_caps say so).
bool CanSearchTitles(const MediaServer& server);

// ContentDirectory Search under 'container_id' for objects whose title (and
// artist, album, genre, where the server can look in those) holds every
// word of 'query'. Paged as BrowseFrom().
bool Search(const MediaServer& server, const std::string& container_id,
            const std::string& query, uint32_t start, BrowseResult& out, uint32_t& next,
            std::string& error, size_t max_objects = 1000);

// ContentDirectory Browse with BrowseFlag=BrowseMetadata: the object itself
// rather than its children. Used to get a playable URL that is current,
// since the one seen while browsing (host, port, session) can be stale by
// the time a saved item is played again.
bool BrowseMetadata(const MediaServer& server, const std::string& object_id, DidlObject& out,
                    std::string& error);

} // namespace upnp

#endif
