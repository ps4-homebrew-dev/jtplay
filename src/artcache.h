// SPDX-License-Identifier: GPL-3.0-or-later
//
// Artwork cache: where an Entry::image URI becomes something RmlUi can draw.
// RmlUi only loads local paths, so local artwork (file:// or a bare path) is
// returned as is, and remote artwork (http, https) is downloaded once into a
// cache directory. Sources just put a URI in Entry::image.
//
// Fetch() blocks on the network: worker threads only. Lookup() never touches
// the network and is safe on the UI thread; both share one index behind a
// mutex.
#ifndef ARTCACHE_H
#define ARTCACHE_H

#include <string>

namespace artcache {

enum class Status {
  Ready,   // 'path' is a local file the renderer can load
  Missing, // not cached yet; someone has to call Fetch() on a worker thread
  Failed,  // no artwork to be had, and not worth asking again
};

// Creates 'dir' (one level) and indexes what a previous run left there, so a
// restart doesn't re-download every cover. False if the directory is unusable:
// remote artwork is then skipped, local still works.
bool Initialize(const std::string& dir);

// Drops the in-memory index. The files stay valid for next time.
void Shutdown();

// Resolves 'uri' without I/O: Ready with 'path' for local artwork and anything
// already cached.
Status Lookup(const std::string& uri, std::string& path);

// Lookup(), and on Missing the download: fetches the URI, checks the bytes are
// an image, stores them under a name derived from the URI and returns the path.
// "" on failure, remembered so a dead URL isn't retried this run. Blocking;
// worker thread only.
std::string Fetch(const std::string& uri);

// The same for a small copy (at most kThumbSize on the long side) for tiles and
// rows: a folder of camera photos must not become dozens of full-size textures.
// Smaller artwork is used as is. LookupThumb() does no I/O; FetchThumb()
// decodes, scales and stores (worker thread only).
constexpr int kThumbSize = 400;
Status LookupThumb(const std::string& uri, std::string& path);
std::string FetchThumb(const std::string& uri);

// The same at screen size, for the photo viewer: a 24-megapixel photo is a 96
// MiB texture, a 1920-pixel copy a tenth of that. Both variants are turned
// upright per the JPEG's EXIF orientation.
constexpr int kScreenSize = 1920;
Status LookupScreen(const std::string& uri, std::string& path);
std::string FetchScreen(const std::string& uri);

// The colour of the image's border ("#1e6fd9") when it is one opaque colour, as
// with an app-icon style logo: a larger box filled with it looks as if the
// picture filled it. "" otherwise. Decodes the file; for small images.
std::string EdgeColor(const std::string& path);

} // namespace artcache

#endif
