// SPDX-License-Identifier: GPL-3.0-or-later
//
// Artwork: where an image is in the cache, and the textures made of them.
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <SDL.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include "app.h"
#include "app_internal.h"
#include "artcache.h"
#include "browse/dlna_source.h"
#include "browse/fs_source.h"
#include "browse/js_source.h"
#include "browse/smb_source.h"
#include "gamepad.h"
#include "icons.h"
#include "util/atomic_file.h"

using namespace appdetail;

// ---------------------------------------------------------------------------
// Artwork
// ---------------------------------------------------------------------------

std::string App::CoverDecorator(const std::string& path) {
  if (path.empty())
    return "none";
  // Quoted, so a path with spaces or parentheses stays one argument.
  return "image(\"" + path + "\" cover)";
}

std::string App::LogoDecorator(const std::string& path) {
  if (path.empty())
    return "none";
  return "image(\"" + path + "\" contain)";
}

std::string App::EdgeColorOf(const std::string& path) {
  if (path.empty())
    return {};
  auto it = edge_colors_.find(path);
  if (it == edge_colors_.end())
    it = edge_colors_.emplace(path, artcache::EdgeColor(path)).first;
  return it->second;
}

std::string App::ImagePathFor(const std::string& uri, bool thumb) {
  // Anything shown large (details, backdrop, now playing, the photo viewer)
  // uses the screen-sized copy, so a camera original never becomes a
  // texture. artcache answers for an already-made copy without any I/O;
  // everything else goes to the artwork thread, because RmlUi wants a path
  // now and the download is a blocking request.
  std::string path;
  const artcache::Status status =
    thumb ? artcache::LookupThumb(uri, path) : artcache::LookupScreen(uri, path);
  switch (status) {
  case artcache::Status::Ready:
    TrackTexture(path);
    return path;
  case artcache::Status::Failed:
    return {};
  case artcache::Status::Missing:
    break;
  }

  const std::string key = (thumb ? "t:" : "f:") + uri;
  if (!image_inflight_.insert(key).second)
    return {}; // already asked for; the next refresh picks it up

  {
    std::lock_guard<std::mutex> lock(art_mutex_);
    art_queue_.emplace_front(uri, thumb);
    // Scrolling fast through a big wall asks for far more than it shows;
    // what fell off the end is asked for again if it comes back on screen.
    while (art_queue_.size() > kArtQueueMax) {
      const auto& dropped = art_queue_.back();
      image_inflight_.erase((dropped.second ? "t:" : "f:") + dropped.first);
      art_queue_.pop_back();
    }
  }
  art_cv_.notify_one();
  return {};
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------
//
// RmlUi keeps every image it loaded for good, so every path handed to the
// UI is noted, and a sweep releases those no binding uses. A path must be
// unused on two sweeps in a row: a binding just changed may still draw its
// old image once.

namespace {

constexpr double kTextureSweepSec = 1.0;

// The path inside an image() decorator; "" for "none" and anything else.
std::string DecoratorPath(const std::string& decorator) {
  const std::string prefix = "image(\"";
  if (decorator.compare(0, prefix.size(), prefix) != 0)
    return {};
  const size_t end = decorator.find('"', prefix.size());
  return end == std::string::npos ? std::string()
                                  : decorator.substr(prefix.size(), end - prefix.size());
}

} // namespace

void App::TrackTexture(const std::string& path) {
  if (!path.empty())
    textures_[path] = 0;
}

void App::ReleaseUnusedTextures(double now) {
  if (textures_.empty())
    return;
  if (now - textures_swept_at_ < kTextureSweepSec)
    return;
  textures_swept_at_ = now;

  // Everything the UI can be showing right now.
  std::set<std::string> live;
  auto add = [&live](const std::string& path) {
    if (!path.empty())
      live.insert(path);
  };
  add(DecoratorPath(bind_backdrop_));
  add(DecoratorPath(bind_detail_cover_));
  add(bind_detail_image_);
  add(bind_watch_image_);
  add(DecoratorPath(bind_upnext_art_));
  for (int layer = 0; layer < 2; layer++)
    add(DecoratorPath(photos_.Art(layer)));
  for (const EntryRow& row : entry_rows_)
    add(DecoratorPath(row.art));
  for (const ShelfRow& shelf : shelf_rows_)
    for (const CardRow& card : shelf.cards)
      add(DecoratorPath(card.art));

  for (auto it = textures_.begin(); it != textures_.end();) {
    if (live.count(it->first)) {
      it->second = 0;
      ++it;
    } else if (++it->second >= 2) {
      Rml::ReleaseTexture(it->first);
      it = textures_.erase(it);
    } else {
      ++it;
    }
  }
}

void App::ArtworkMain() {
  for (;;) {
    std::pair<std::string, bool> job;
    {
      std::unique_lock<std::mutex> lock(art_mutex_);
      art_cv_.wait(lock, [&] { return !art_queue_.empty() || !art_running_; });
      if (!art_running_)
        return;
      job = std::move(art_queue_.front());
      art_queue_.pop_front();
    }
    // The cache holds the result; the main thread only needs the signal.
    if (job.second)
      artcache::FetchThumb(job.first);
    else
      artcache::FetchScreen(job.first);
    const std::string key = (job.second ? "t:" : "f:") + job.first;
    Reply([this, key] {
      image_inflight_.erase(key);
      image_refresh_pending_ = true; // coalesced: one refresh per frame
    });
  }
}

void App::RefreshImageBindings() {
  // Details pane follows the browse selection.
  Rml::String detail;
  bool logo = false;
  std::string edge;
  if (view_ == View::Browse) {
    if (const browse::Entry* entry = SelectedEntry()) {
      const std::string uri = ArtUri(*entry);
      detail = ImagePathFor(uri);
      logo = !detail.empty() && ShowsLogo(*entry);
      // The colour around a logo, from its thumbnail rather than the
      // screen-sized copy shown: the same border, a twentieth of the pixels
      // to decode (on this thread). Until the thumbnail is there, none; its
      // arrival refreshes these bindings.
      if (logo) {
        const std::string thumb = ImagePathFor(uri, true);
        if (!thumb.empty())
          edge = EdgeColorOf(thumb);
      }
    }
  }
  Set("detail_image", bind_detail_image_, detail);
  Set("detail_cover", bind_detail_cover_, CoverDecorator(detail));
  Set("detail_logo", bind_detail_logo_, logo);
  Set("detail_bg", bind_detail_bg_, Rml::String(edge.empty() ? "transparent" : edge));

  // Now-playing card / transport bar follows the playing item.
  Rml::String watch;
  if (bind_watching_)
    watch = ImagePathFor(playing_.image);
  Set("watch_image", bind_watch_image_, watch);

  UpdateBackdrop();
}

// The selected item's artwork behind everything: at home, the featured
// card's, large across the top as the banner's picture; while browsing,
// the selection's, dim (Kodi's fanart).
