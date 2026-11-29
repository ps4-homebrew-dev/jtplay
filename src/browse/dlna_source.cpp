// SPDX-License-Identifier: GPL-3.0-or-later
//
// browse::Source / browse::Provider backed by UPnP/DLNA media servers:
// SSDP discovery on one side, ContentDirectory Browse plus the DIDL ->
// browse::Entry conversion on the other.
#include "browse/dlna_source.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "net/cancel.h"
#include "upnp/http.h"
#include "upnp/ssdp.h"

namespace browse {

namespace {

std::string HostOf(const std::string& url) {
  upnp::Url u;
  if (!upnp::Url::Parse(url, u))
    return url;
  return u.host;
}

Entry::Type TypeOf(const upnp::DidlObject& o) {
  if (o.container)
    return Entry::Type::Folder;
  if (o.IsAudio())
    return Entry::Type::Audio;
  if (o.IsVideo())
    return Entry::Type::Video;
  if (o.IsImage())
    return Entry::Type::Image;
  return Entry::Type::Other;
}

// DIDL scatters its metadata over half a dozen elements; the entry has one
// description line, so pick the ones a viewer actually reads.
std::string DescriptionOf(const upnp::DidlObject& o) {
  std::string desc;
  auto add = [&desc](const std::string& value) {
    if (!value.empty())
      desc += (desc.empty() ? "" : "  -  ") + value;
  };
  add(o.artist);
  add(o.album);
  if (desc.empty()) {
    add(o.genre);
    add(o.date);
  }
  return desc;
}

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
// days_from_civil); avoids timegm(), which not every libc has.
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

// dc:date is ISO 8601: "YYYY", "YYYY-MM-DD" or "YYYY-MM-DDThh:mm:ss[...]".
// Any zone suffix is ignored. Returns seconds since the epoch, 0 if none.
int64_t ParseDate(const std::string& s) {
  int y = 0, mo = 1, d = 1, h = 0, mi = 0, sec = 0;
  const int n = std::sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d",
                            &y, &mo, &d, &h, &mi, &sec);
  if (n < 1 || y < 1900 || mo < 1 || mo > 12 || d < 1 || d > 31)
    return 0;
  return DaysFromCivil(y, (unsigned)mo, (unsigned)d) * 86400 +
         h * 3600 + mi * 60 + sec;
}

Entry Convert(const upnp::DidlObject& o) {
  Entry e;
  e.id = o.id;
  e.type = TypeOf(o);
  e.name = o.title;
  e.description = DescriptionOf(o);
  e.image = o.ArtUrl();  // absolute http URL, or ""
  e.uri = o.res_url;
  e.size = o.res_size;
  e.date = ParseDate(o.date);
  e.duration = o.res_duration;
  return e;
}

} // namespace

// ---------------------------------------------------------------------------
// DlnaSource
// ---------------------------------------------------------------------------

DlnaSource::DlnaSource(upnp::MediaServer server) : server_(std::move(server)) {
  const std::string host = HostOf(server_.location);
  detail_ = server_.model.empty() ? host : server_.model + "  -  " + host;
}

bool DlnaSource::Browse(const std::string& id, Listing& out,
                        std::string& error) {
  upnp::BrowseResult result;
  if (!upnp::Browse(server_, id, result, error))
    return false;
  Take(result, out);
  return true;
}

namespace {

// A cursor is where the next page starts, as a number.
bool ParseCursor(const std::string& cursor, uint32_t& start, std::string& error) {
  start = 0;
  if (cursor.empty())
    return true;
  char* end = nullptr;
  const unsigned long n = std::strtoul(cursor.c_str(), &end, 10);
  if (!end || *end || n == 0 || n > UINT32_MAX) {
    error = "this listing cannot be continued";
    return false;
  }
  start = (uint32_t)n;
  return true;
}

} // namespace

// In pages of up to a thousand: most folders in one, while one of every
// song on the server comes a page at a time ("Load more") rather than cut
// off at some count without a word. A page that breaks off part-way shows
// what came, and Load more asks for the rest again.
bool DlnaSource::BrowsePage(const std::string& id, const std::string& cursor, Listing& out,
                            std::string& next, std::string& error) {
  uint32_t start = 0, more = 0;
  if (!ParseCursor(cursor, start, error))
    return false;
  upnp::BrowseResult result;
  if (!upnp::BrowseFrom(server_, id, start, result, more, error))
    return false;
  Take(result, out);
  next = more ? std::to_string(more) : std::string();
  return true;
}

// ---------------------------------------------------------------------------
// Search
//
// Three ways, best first: the server's own Search (where it can look by
// title); on Kodi, which can only search by kind of item, its library's
// flat lists of every film, show, artist and album, looked through here;
// and on any other server, its folders under the one on screen, walked
// within limits.
// ---------------------------------------------------------------------------

namespace {

// Lower case for matching: ASCII, and the Latin-1 letters ("Å" is "å").
std::string Fold(const std::string& s) {
  std::string out = s;
  for (size_t i = 0; i < out.size(); i++) {
    unsigned char c = (unsigned char)out[i];
    if (c >= 'A' && c <= 'Z') {
      out[i] = (char)(c - 'A' + 'a');
    } else if (c == 0xc3 && i + 1 < out.size()) {
      unsigned char d = (unsigned char)out[i + 1];
      if (d >= 0x80 && d <= 0x9e && d != 0x97) // À..Þ but not ×
        out[i + 1] = (char)(d + 0x20);
      i++;
    }
  }
  return out;
}

std::vector<std::string> Words(const std::string& query) {
  std::vector<std::string> words;
  const std::string q = Fold(query);
  size_t at = 0;
  while (at < q.size()) {
    const size_t begin = q.find_first_not_of(" \t", at);
    if (begin == std::string::npos)
      break;
    const size_t end = std::min(q.find_first_of(" \t", begin), q.size());
    words.push_back(q.substr(begin, end - begin));
    at = end;
  }
  return words;
}

// Every word in the name or in the description (artist, album).
bool Matches(const upnp::DidlObject& o, const std::vector<std::string>& words) {
  const std::string text = Fold(o.title + "\n" + o.artist + "\n" + o.album);
  for (const std::string& w : words)
    if (text.find(w) == std::string::npos)
      return false;
  return !words.empty();
}

std::string Base64(const std::string& in) {
  static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  uint32_t v = 0;
  int bits = 0;
  for (unsigned char c : in) {
    v = v << 8 | c;
    bits += 8;
    while (bits >= 6) {
      bits -= 6;
      out += k[(v >> bits) & 0x3f];
    }
  }
  if (bits > 0)
    out += k[(v << (6 - bits)) & 0x3f];
  while (out.size() % 4)
    out += '=';
  return out;
}

std::string Unbase64(const std::string& in) {
  std::string out;
  uint32_t v = 0;
  int bits = 0;
  for (char c : in) {
    int d;
    if (c >= 'A' && c <= 'Z') d = c - 'A';
    else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
    else if (c >= '0' && c <= '9') d = c - '0' + 52;
    else if (c == '+') d = 62;
    else if (c == '/') d = 63;
    else if (c == '=') break;
    else return {}; // not base64: not one of Kodi's ids
    v = v << 6 | (uint32_t)d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += (char)((v >> bits) & 0xff);
    }
  }
  return out;
}

// Kodi's library lists of everything of a kind, by the Kodi path its
// object id is the base64 of; in the order hits are listed.
struct KodiView {
  const char* path;
  bool music;
  bool large; // may be tens of thousands: only looked through when smaller
};
constexpr KodiView kKodiViews[] = {
  {"library://video/movies/titles.xml/", false, false},
  {"library://video/tvshows/titles.xml/", false, false},
  {"library://video/musicvideos/titles.xml/", false, false},
  {"musicdb://artists/", true, false},
  {"musicdb://albums/", true, false},
  {"musicdb://songs/", true, true},
};

// Songs are a list of their own only up to this many (above it, a minute's
// listing on a Raspberry Pi): past it, a song is found by its artist or
// album.
constexpr uint32_t kMaxKodiSongs = 3000;

// The walk of the folders of a server that cannot search at all.
constexpr size_t kWalkMaxFolders = 60;
constexpr size_t kWalkMaxObjects = 6000;
constexpr int kWalkMaxDepth = 4;
constexpr auto kWalkMaxTime = std::chrono::seconds(15); // started by then

// More hits than this is a query too short to be of use.
constexpr size_t kMaxHits = 500;

} // namespace

bool DlnaSource::IsKodi() const {
  return server_.model.find("Kodi") != std::string::npos ||
         server_.model.find("XBMC") != std::string::npos;
}

// Which of Kodi's lists a search from 'folder_id' looks through: all of
// them from the top, the music ones under the music library, the video
// ones under the video library (but not its plain folders of files, which
// are walked like any server's).
std::vector<std::string> DlnaSource::KodiViewsUnder(const std::string& folder_id) const {
  std::vector<std::string> ids;
  if (!IsKodi())
    return ids;
  const std::string path = folder_id == RootId() ? std::string() : Unbase64(folder_id);
  const bool top = folder_id == RootId();
  const bool music = path.compare(0, 10, "musicdb://") == 0;
  const bool video = path.compare(0, 16, "library://video/") == 0 &&
                     path.find("files.xml") == std::string::npos &&
                     path.find("playlists.xml") == std::string::npos;
  if (!top && !music && !video)
    return ids;
  for (const KodiView& v : kKodiViews)
    if (top || (music && v.music) || (video && !v.music))
      ids.push_back(Base64(v.path));
  return ids;
}

bool DlnaSource::CanSearch(const std::string& folder_id) const {
  // From a folder, any server: its folders are walked. From the top only
  // where that is not the whole server walked: a search of every source
  // at once must not wait on that.
  return upnp::CanSearchTitles(server_) || IsKodi() || folder_id != RootId();
}

std::string DlnaSource::SearchHint(const std::string& folder_id) const {
  if (CanSearch(folder_id))
    return {};
  return "This media server cannot search by name from its top. Open one of its "
         "folders to search in it, or use Filter to narrow a folder";
}

bool DlnaSource::Search(const std::string& folder_id, const std::string& query, Listing& out,
                        std::string& error) {
  std::string next;
  return SearchPage(folder_id, query, std::string(), out, next, error);
}

// Under the folder on screen (at the top, "0": all of it).
bool DlnaSource::SearchPage(const std::string& folder_id, const std::string& query,
                            const std::string& cursor, Listing& out, std::string& next,
                            std::string& error) {
  const std::string folder = folder_id.empty() ? RootId() : folder_id;
  if (upnp::CanSearchTitles(server_)) {
    uint32_t start = 0, more = 0;
    if (!ParseCursor(cursor, start, error))
      return false;
    upnp::BrowseResult result;
    if (!upnp::Search(server_, folder, query, start, result, more, error))
      return false;
    Take(result, out);
    next = more ? std::to_string(more) : std::string();
    return true;
  }
  next.clear();
  if (!cursor.empty()) {
    error = "this search has no more to list";
    return false;
  }
  const std::vector<std::string> words = Words(query);
  upnp::BrowseResult hits;
  if (!words.empty()) {
    const std::vector<std::string> views = KodiViewsUnder(folder);
    if (!(views.empty() ? WalkSearch(folder, words, hits, error)
                        : KodiSearch(views, words, hits, error)))
      return false;
  }
  Take(hits, out);
  return true;
}

// Kodi: its lists, each listed once in a while and kept (searching again,
// or for something else, is then at once).
bool DlnaSource::KodiSearch(const std::vector<std::string>& views,
                            const std::vector<std::string>& words, upnp::BrowseResult& hits,
                            std::string& error) {
  const std::string songs = Base64("musicdb://songs/");
  for (const std::string& id : views) {
    if (net::Cancelled()) {
      error = net::kCancelledError;
      return false;
    }
    std::shared_ptr<const std::vector<upnp::DidlObject>> list;
    {
      std::lock_guard<std::mutex> lock(listed_mutex_);
      auto it = views_.find(id);
      if (it != views_.end() && std::chrono::steady_clock::now() - it->second.at < kViewsFor)
        list = it->second.objects;
    }
    if (!list) {
      const bool large = id == songs;
      upnp::BrowseResult all;
      uint32_t more = 0;
      std::string e;
      if (large) {
        // How many first: a page of one says.
        upnp::BrowseResult probe;
        if (!upnp::BrowseFrom(server_, id, 0, probe, more, e, 1))
          continue;
        if (probe.total_matches > kMaxKodiSongs) {
          // Kept as nothing to look through, so it is not asked again.
          std::lock_guard<std::mutex> lock(listed_mutex_);
          views_[id] = View{std::make_shared<const std::vector<upnp::DidlObject>>(),
                            std::chrono::steady_clock::now()};
          continue;
        }
      }
      if (!upnp::BrowseFrom(server_, id, 0, all, more, e, 50000)) {
        if (e == net::kCancelledError) {
          error = e;
          return false;
        }
        continue; // a list this Kodi has not (no films): the others
      }
      list = std::make_shared<const std::vector<upnp::DidlObject>>(std::move(all.objects));
      std::lock_guard<std::mutex> lock(listed_mutex_);
      views_[id] = View{list, std::chrono::steady_clock::now()};
    }
    for (const upnp::DidlObject& o : *list) {
      if (hits.objects.size() >= kMaxHits)
        return true;
      if (Matches(o, words))
        hits.objects.push_back(o);
    }
  }
  return true;
}

// Any other server: breadth first from 'folder', so what is near comes
// first, until one of the limits is reached.
bool DlnaSource::WalkSearch(const std::string& folder, const std::vector<std::string>& words,
                            upnp::BrowseResult& hits, std::string& error) {
  const auto deadline = std::chrono::steady_clock::now() + kWalkMaxTime;
  std::vector<std::pair<std::string, int>> queue{{folder, 0}};
  size_t seen = 0;
  for (size_t at = 0; at < queue.size() && at < kWalkMaxFolders; at++) {
    if (net::Cancelled()) {
      error = net::kCancelledError;
      return false;
    }
    if (std::chrono::steady_clock::now() > deadline || seen >= kWalkMaxObjects)
      break;
    upnp::BrowseResult page;
    uint32_t more = 0;
    std::string e;
    if (!upnp::BrowseFrom(server_, queue[at].first, 0, page, more, e,
                          kWalkMaxObjects - seen)) {
      if (e == net::kCancelledError) {
        error = e;
        return false;
      }
      continue;
    }
    seen += page.objects.size();
    for (upnp::DidlObject& o : page.objects) {
      if (o.container && queue[at].second + 1 < kWalkMaxDepth)
        queue.emplace_back(o.id, queue[at].second + 1);
      if (Matches(o, words)) {
        hits.objects.push_back(std::move(o));
        if (hits.objects.size() >= kMaxHits)
          return true;
      }
    }
  }
  return true;
}

void DlnaSource::Take(const upnp::BrowseResult& result, Listing& out) {
  out.reserve(out.size() + result.objects.size());
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(listed_mutex_);
  if (listed_.size() > kMaxListed)
    listed_.clear(); // a cache, not a record: starting over is fine
  for (const upnp::DidlObject& o : result.objects) {
    out.push_back(Convert(o));
    if (!o.container && !o.res_url.empty())
      listed_[o.id] = Listed{o.res_url, now};
  }
}

// The URL in an entry is whatever the server announced when it was listed.
// For an item picked from a fresh listing that is as good as any, but one
// that comes back from the library (Continue watching, Favorites) was listed
// in an earlier session, and servers readily change host, port or path
// between runs (DHCP, a random listening port, a rescanned database). Ask
// the server again for the object's current URL, unless it was listed with
// that very URL a short while ago; the saved one is only the fallback for a
// server that cannot answer.
bool DlnaSource::Resolve(const Entry& entry, Playable& out, std::string& error) {
  {
    std::lock_guard<std::mutex> lock(listed_mutex_);
    const auto it = listed_.find(entry.id);
    if (it != listed_.end() && it->second.url == entry.uri && !entry.uri.empty() &&
        std::chrono::steady_clock::now() - it->second.at < kFreshFor) {
      out.uri = entry.uri;
      return true;
    }
  }
  upnp::DidlObject object;
  std::string lookup_error;
  if (!entry.id.empty() &&
      upnp::BrowseMetadata(server_, entry.id, object, lookup_error) &&
      !object.res_url.empty()) {
    out.uri = object.res_url;
    return true;
  }
  return Source::Resolve(entry, out, error);
}

// ---------------------------------------------------------------------------
// DlnaProvider
// ---------------------------------------------------------------------------

DlnaProvider::DlnaProvider(int discovery_wait_ms)
  : discovery_wait_ms_(discovery_wait_ms) {}

bool DlnaProvider::Discover(std::vector<SourcePtr>& out, std::string& error) {
  std::vector<upnp::SsdpResult> found =
    upnp::SsdpSearch(discovery_wait_ms_, error);
  if (found.empty() && !error.empty())
    return false;

  std::vector<upnp::MediaServer> servers;
  for (const upnp::SsdpResult& r : found) {
    upnp::MediaServer server;
    std::string derr;
    if (upnp::DescribeServer(r.location, server, derr)) {
      // Asked once, here on the worker: the app asks CanSearch() on the
      // main thread, where nothing may wait for the network.
      std::string serr;
      if (!upnp::SearchCapabilities(server, server.search_caps, serr))
        server.search_caps.clear();
      servers.push_back(std::move(server));
    }
  }

  // The same server can answer on several interfaces with different
  // LOCATIONs but one UDN.
  std::sort(servers.begin(), servers.end(),
    [](const upnp::MediaServer& a, const upnp::MediaServer& b) {
      return a.udn < b.udn;
    });
  servers.erase(std::unique(servers.begin(), servers.end(),
    [](const upnp::MediaServer& a, const upnp::MediaServer& b) {
      return !a.udn.empty() && a.udn == b.udn;
    }), servers.end());
  std::sort(servers.begin(), servers.end(),
    [](const upnp::MediaServer& a, const upnp::MediaServer& b) {
      return a.friendly_name < b.friendly_name;
    });

  for (upnp::MediaServer& s : servers)
    out.push_back(std::make_shared<DlnaSource>(std::move(s)));
  return true;
}

} // namespace browse
