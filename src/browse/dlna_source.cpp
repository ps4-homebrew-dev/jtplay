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

#include "browse/match.h"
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

// DIDL scatters metadata over half a dozen elements; the entry has one
// description line, so pick what a viewer reads.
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

// Pages of up to a thousand: most folders fit one, while "all songs" comes a
// page at a time ("Load more") rather than cut off silently. A page broken off
// part-way shows what came, and Load more retries.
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
// Either the server's own Search, where it can search titles, or a bounded walk
// of the folders under the one on screen.
// ---------------------------------------------------------------------------

namespace {

// Every word in the name, the artist or the album.
bool Matches(const upnp::DidlObject& o, const std::vector<std::string>& words) {
  return MatchesWords(o.title + "\n" + o.artist + "\n" + o.album, words);
}

// Limits of the folder walk for servers that cannot search.
constexpr size_t kWalkMaxFolders = 60;
constexpr size_t kWalkMaxObjects = 6000;
constexpr int kWalkMaxDepth = 4;
constexpr auto kWalkMaxTime = std::chrono::seconds(15); // started by then

// More hits than this means a query too short to be useful.
constexpr size_t kMaxHits = 500;

} // namespace

bool DlnaSource::CanSearch(const std::string& folder_id) const {
  // From a folder, any server: walk it. From the top only where the server
  // searches itself: walking everything would be slow, and a search of all
  // sources must not wait for it.
  return upnp::CanSearchTitles(server_) || folder_id != RootId();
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
  const std::vector<std::string> words = SearchWords(query);
  upnp::BrowseResult hits;
  if (!words.empty() && !WalkSearch(folder, words, hits, error))
    return false;
  Take(hits, out);
  return true;
}

// Breadth first from 'folder', so near results come first, until a limit is
// reached.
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

// An entry's URL is what the server announced when listed. Entries from the
// library (Continue watching, Favorites) may be from an earlier session, and
// servers change host, port or path between runs (DHCP, a random port, a
// rescan). So ask the server for the current URL, unless it was listed with
// that URL shortly before; the saved one is only the fallback.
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
      // Asked once, here on the worker: CanSearch() runs on the main thread,
      // which may not wait for the network.
      std::string serr;
      if (!upnp::SearchCapabilities(server, server.search_caps, serr))
        server.search_caps.clear();
      servers.push_back(std::move(server));
    }
  }

  // A server answering on several interfaces has different LOCATIONs but one
  // UDN.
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
