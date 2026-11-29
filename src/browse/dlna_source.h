// SPDX-License-Identifier: GPL-3.0-or-later
//
// browse::Source / browse::Provider backed by UPnP/DLNA media servers.
#ifndef BROWSE_DLNA_SOURCE_H
#define BROWSE_DLNA_SOURCE_H

#include <chrono>
#include <map>
#include <memory>
#include <mutex>

#include "browse/source.h"
#include "upnp/dlna.h"
#include "../icons.h"

namespace browse {

class DlnaSource : public Source {
public:
  explicit DlnaSource(upnp::MediaServer server);

  const std::string& Name() const override { return server_.friendly_name; }
  const std::string& Detail() const override { return detail_; }
  const char* Icon() const override { return icon::kServer; }
  // The server's own icon, when its description carries one.
  const std::string& Image() const override { return server_.icon_url; }
  std::string Key() const override {
    return "dlna:" + (server_.udn.empty() ? server_.location : server_.udn);
  }

  Group SourceGroup() const override { return Group::Network; }
  std::string RootId() const override { return "0"; } // ContentDirectory root

  bool Browse(const std::string& id, Listing& out, std::string& error) override;
  bool BrowsePage(const std::string& id, const std::string& cursor, Listing& out,
                  std::string& next, std::string& error) override;
  // With the ContentDirectory's Search, where the server has one.
  // Where it cannot search by title, by looking through Kodi's library
  // lists, or the folders under the one searched from (see the .cpp).
  bool CanSearch(const std::string& folder_id) const override;
  std::string SearchHint(const std::string& folder_id) const override;
  bool Search(const std::string& folder_id, const std::string& query, Listing& out,
              std::string& error) override;
  bool SearchPage(const std::string& folder_id, const std::string& query,
                  const std::string& cursor, Listing& out, std::string& next,
                  std::string& error) override;
  bool Resolve(const Entry& entry, Playable& out, std::string& error) override;

private:
  // The objects of a page into 'out', noting the items' URLs (see Resolve).
  void Take(const upnp::BrowseResult& result, Listing& out);

  bool IsKodi() const;
  std::vector<std::string> KodiViewsUnder(const std::string& folder_id) const;
  bool KodiSearch(const std::vector<std::string>& views, const std::vector<std::string>& words,
                  upnp::BrowseResult& hits, std::string& error);
  bool WalkSearch(const std::string& folder, const std::vector<std::string>& words,
                  upnp::BrowseResult& hits, std::string& error);

  upnp::MediaServer server_;
  std::string detail_; // "<model>  -  <host>", best effort

  // Items listed lately, and the URL they were listed with: playing one of
  // those needs no BrowseMetadata round trip first.
  struct Listed {
    std::string url;
    std::chrono::steady_clock::time_point at;
  };
  static constexpr auto kFreshFor = std::chrono::minutes(30);
  static constexpr size_t kMaxListed = 20000;
  std::mutex listed_mutex_;
  std::map<std::string, Listed> listed_; // by object id; listed_mutex_
  // Kodi's library lists, as last listed (see KodiSearch).
  struct View {
    std::shared_ptr<const std::vector<upnp::DidlObject>> objects;
    std::chrono::steady_clock::time_point at;
  };
  static constexpr auto kViewsFor = std::chrono::minutes(10);
  std::map<std::string, View> views_; // by object id; listed_mutex_
};

// SSDP discovery; every reachable MediaServer becomes one DlnaSource.
class DlnaProvider : public Provider {
public:
  explicit DlnaProvider(int discovery_wait_ms);

  const char* Name() const override { return "DLNA"; }
  Source::Group SourceGroup() const override { return Source::Group::Network; }
  bool Discover(std::vector<SourcePtr>& out, std::string& error) override;

private:
  int discovery_wait_ms_;
};

} // namespace browse

#endif
