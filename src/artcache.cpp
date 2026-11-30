// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <ctime>
#include <set>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <strings.h>

#include <SDL.h>
#include <SDL_image.h>

#include "artcache.h"
#include "net/http_client.h"
#ifdef JTPLAY_SMB
#include "smb/smb.h"
#endif
#include "util/image_size.h"


#ifndef JTPLAY_VERSION
#define JTPLAY_VERSION "dev"
#endif
namespace artcache {
namespace {

// Artwork is decoration; nothing here is worth a long stall on the worker
// thread or a large allocation on a console with no swap.
constexpr size_t kMaxImageBytes = 12u << 20;
// From an SMB share, where a folder of camera originals is the usual case:
// read whole into memory, so not without a limit either.
constexpr size_t kMaxSmbImageBytes = 24u << 20;
constexpr long kStallTimeoutMs = 15000; // no data for this long: give up
// Artwork downloads say who is asking (see Fetch).
constexpr const char* kUserAgent =
  "jtplay/" JTPLAY_VERSION " (+https://github.com/ps4-homebrew-dev/jtplay)";

// What the cache may keep, in files and in bytes; past either, the least
// lately used go, down to nine tenths, so that one more file does not mean
// another sweep. The disk the cache is on also holds the library and the
// settings, which must still fit when the disk is nearly full.
constexpr size_t kMaxCachedFiles = 8192;            // covers and their copies
constexpr uint64_t kMaxCachedBytes = 512ull << 20;  // of /download0's 1 GiB on a PS4
// URIs that failed (a dead host, an HTML error page) are remembered so the
// same one is not asked for again, but they have no file behind them for
// TrimLocked to drop them by: without a bound of their own they accumulate
// for the life of the process, one per dead image.
constexpr size_t kMaxFailedUris = 256;

std::mutex g_mutex;               // guards everything below
std::string g_dir;                // "" = cache unavailable
std::map<std::string, std::string> g_index;  // uri -> path ("" = failed)
struct OnDisk {
  std::string path;
  uint64_t bytes = 0;
  time_t used = 0; // last written or looked up: what Trim() keeps
};
std::map<std::string, OnDisk> g_ondisk; // "<hash>" -> its file
uint64_t g_bytes = 0;                   // of everything in g_ondisk
// The index keys that resolved to nothing (""), oldest first: they have no
// file for TrimLocked to drop them by, so they are bounded on their own.
std::deque<std::string> g_failed;

// A name for a file being written, unique to this process and call: two
// threads may be making the same file at once (a cover and its thumbnail
// asked for together), and each renames its own into place.
std::string TempSuffix() {
  static std::atomic<unsigned> counter{0};
  return ".tmp" + std::to_string(counter++);
}

// Tiny FNV-1a, good enough to key cache filenames by URI.
uint64_t HashUri(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}

std::string HashKey(const std::string& uri) {
  char buf[17];
  std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)HashUri(uri));
  return std::string(buf);
}

// SDL_image picks the decoder from the extension we store under, so sniff
// the actual bytes rather than trusting the server's Content-Type. A server
// that answers an <img> request with an HTML error page is the common case
// this catches.
const char* SniffImageExt(const std::string& b) {
  if (b.size() >= 3 && (unsigned char)b[0] == 0xff && (unsigned char)b[1] == 0xd8)
    return "jpg";
  if (b.size() >= 8 && b.compare(0, 4, "\x89PNG") == 0)
    return "png";
  if (b.size() >= 6 && (b.compare(0, 6, "GIF87a") == 0 || b.compare(0, 6, "GIF89a") == 0))
    return "gif";
  if (b.size() >= 2 && b[0] == 'B' && b[1] == 'M')
    return "bmp";
  if (b.size() >= 12 && b.compare(0, 4, "RIFF") == 0 && b.compare(8, 4, "WEBP") == 0)
    return "webp";
  return nullptr;
}

// True for a URI RmlUi can already load: "file:///path" or a bare "/path".
// 'out' gets the plain path.
bool LocalPath(const std::string& uri, std::string& out) {
  if (uri.compare(0, 7, "file://") == 0) {
    out = uri.substr(7);
    return true;
  }
  if (!uri.empty() && uri[0] == '/') {
    out = uri;
    return true;
  }
  return false;
}

// Whether Fetch() can get 'uri': from a web server or, where it is built in,
// an SMB share.
bool Downloadable(const std::string& uri) {
  if (uri.compare(0, 7, "http://") == 0 || uri.compare(0, 8, "https://") == 0)
    return true;
#ifdef JTPLAY_SMB
  if (uri.compare(0, 7, "smb2://") == 0)
    return true;
#endif
  return false;
}

// Splits "art-<16 hex>.<ext>" back into its hash. Returns "" for anything
// else in the directory, which is then left alone.
std::string HashFromFilename(const std::string& name) {
  if (name.compare(0, 4, "art-") != 0 || name.size() < 4 + 16 + 2)
    return {};
  if (name[4 + 16] != '.')
    return {};
  const std::string hash = name.substr(4, 16);
  if (hash.find_first_not_of("0123456789abcdef") != std::string::npos)
    return {};
  return hash;
}

// Forgets the least lately used files once the cache is past either limit,
// and unlinks them. 'keep' (the file just written) stays in any case.
void TrimLocked(const std::string& keep = std::string()) {
  if (g_ondisk.size() <= kMaxCachedFiles && g_bytes <= kMaxCachedBytes)
    return;

  std::vector<std::pair<time_t, std::string>> by_age; // (used, hash)
  by_age.reserve(g_ondisk.size());
  for (const auto& entry : g_ondisk)
    by_age.emplace_back(entry.second.used, entry.first);
  std::sort(by_age.begin(), by_age.end()); // oldest first

  std::set<std::string> removed;
  for (const auto& old : by_age) {
    if (g_ondisk.size() <= kMaxCachedFiles * 9 / 10 && g_bytes <= kMaxCachedBytes / 10 * 9)
      break;
    auto it = g_ondisk.find(old.second);
    if (it == g_ondisk.end() || it->second.path == keep)
      continue;
    ::remove(it->second.path.c_str());
    removed.insert(it->second.path);
    g_bytes -= std::min(g_bytes, it->second.bytes);
    g_ondisk.erase(it);
  }
  // Whatever resolved to those files must be looked for again.
  for (auto it = g_index.begin(); it != g_index.end();)
    it = removed.count(it->second) ? g_index.erase(it) : std::next(it);
}

// Indexes a file now in the cache directory.
void AddLocked(const std::string& hash, const std::string& path, bool trim) {
  struct stat st = {};
  if (::stat(path.c_str(), &st) != 0)
    return;
  OnDisk& entry = g_ondisk[hash];
  g_bytes -= std::min(g_bytes, entry.bytes);
  entry.path = path;
  entry.bytes = (uint64_t)st.st_size;
  entry.used = trim ? std::time(nullptr) : st.st_mtime;
  g_bytes += entry.bytes;
  if (trim)
    TrimLocked(path);
}

// A copy found on disk is in use again: the last to be trimmed.
void TouchLocked(OnDisk& entry) {
  entry.used = std::time(nullptr);
}

// Records what a URI resolved to. An empty path is a failure, kept so the
// same dead URL is not asked for again; those have no file behind them, so
// only the oldest kMaxFailedUris are kept.
void RememberLocked(const std::string& key, const std::string& path) {
  auto it = g_index.find(key);
  const bool was_failed = it != g_index.end() && it->second.empty();
  g_index[key] = path;
  if (!path.empty()) {
    if (was_failed) // it resolved this time: no longer one of the dead ones
      g_failed.erase(std::remove(g_failed.begin(), g_failed.end(), key), g_failed.end());
    return;
  }
  if (was_failed)
    return; // already counted
  g_failed.push_back(key);
  while (g_failed.size() > kMaxFailedUris) {
    g_index.erase(g_failed.front());
    g_failed.pop_front();
  }
}

// True when no pixel of 'rgba' (RGBA32) is transparent at all: a photo or
// a cover, stored as a JPEG a fraction of the PNG's size. Logos and station
// icons with a transparent background stay PNG.
bool Opaque(const SDL_Surface* rgba) {
  for (int y = 0; y < rgba->h; y++) {
    const uint8_t* row = (const uint8_t*)rgba->pixels + (size_t)y * rgba->pitch;
    for (int x = 0; x < rgba->w; x++)
      if (row[x * 4 + 3] != 0xff)
        return false;
  }
  return true;
}

} // namespace

bool Initialize(const std::string& dir) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_dir.clear();
  g_index.clear();
  g_ondisk.clear();
  g_failed.clear();
  g_bytes = 0;

  if (dir.empty())
    return false;
  if (::mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST)
    return false;

  // Whatever a previous run downloaded is still good: index it by hash so
  // Lookup() resolves without touching the network.
  if (DIR* d = ::opendir(dir.c_str())) {
    while (struct dirent* de = ::readdir(d)) {
      const std::string name = de->d_name;
      // Half of a write that never finished (the process was stopped
      // before the rename): not artwork, and nothing will finish it.
      if (name.find(".tmp") != std::string::npos) {
        ::remove((dir + "/" + name).c_str());
        continue;
      }
      const std::string hash = HashFromFilename(name);
      if (!hash.empty())
        AddLocked(hash, dir + "/" + name, false);
    }
    ::closedir(d);
  }

  g_dir = dir;
  TrimLocked();
  return true;
}

void Shutdown() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_dir.clear();
  g_index.clear();
  g_ondisk.clear();
  g_failed.clear();
  g_bytes = 0;
}

Status Lookup(const std::string& uri, std::string& path) {
  path.clear();
  if (uri.empty())
    return Status::Failed;

  // Local artwork never enters the cache; it is already a file.
  if (LocalPath(uri, path))
    return Status::Ready;

  if (!Downloadable(uri))
    return Status::Failed; // nothing else can be downloaded

  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_dir.empty())
    return Status::Failed;

  auto it = g_index.find(uri);
  if (it != g_index.end()) {
    path = it->second;
    return path.empty() ? Status::Failed : Status::Ready;
  }

  auto disk = g_ondisk.find(HashKey(uri));
  if (disk != g_ondisk.end()) {
    path = disk->second.path;
    TouchLocked(disk->second);
    RememberLocked(uri, path);
    return Status::Ready;
  }

  return Status::Missing;
}

namespace {

// The cache key of a scaled copy: its own entry, next to the original's.
// The thumbnail keeps the suffix it always had, so existing caches stay
// valid.
std::string ScaledKey(const std::string& uri, int size) {
  return size == kThumbSize ? uri + "#thumb" : uri + "#s" + std::to_string(size);
}

// Box-filter downscale of an RGBA32 surface: every destination pixel is
// the average of the source pixels it covers, which keeps fine detail from
// turning into the shimmer a nearest-neighbour scale gives.
SDL_Surface* Downscale(SDL_Surface* src, int w, int h) {
  SDL_Surface* dst = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
  if (!dst)
    return nullptr;
  const int sw = src->w, sh = src->h;
  for (int y = 0; y < h; y++) {
    const int y0 = (int)((int64_t)y * sh / h);
    const int y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * sh / h));
    uint8_t* out = (uint8_t*)dst->pixels + (size_t)y * dst->pitch;
    for (int x = 0; x < w; x++) {
      const int x0 = (int)((int64_t)x * sw / w);
      const int x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * sw / w));
      uint32_t sum[4] = {0, 0, 0, 0};
      for (int sy = y0; sy < y1; sy++) {
        const uint8_t* in = (const uint8_t*)src->pixels + (size_t)sy * src->pitch + (size_t)x0 * 4;
        for (int sx = x0; sx < x1; sx++, in += 4) {
          sum[0] += in[0]; sum[1] += in[1]; sum[2] += in[2]; sum[3] += in[3];
        }
      }
      const uint32_t n = (uint32_t)((y1 - y0) * (x1 - x0));
      for (int c = 0; c < 4; c++)
        out[x * 4 + c] = (uint8_t)(sum[c] / n);
    }
  }
  return dst;
}

// The EXIF orientation of a JPEG (1..8; 1 = as stored), from the APP1
// segment at the start of the file. Cameras and phones store the sensor's
// pixels as they came and only note how the camera was held; SDL_image
// ignores the note, so without this every portrait photo lies on its side.
int ExifOrientation(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f)
    return 1;
  std::vector<uint8_t> b(128 * 1024);
  b.resize(std::fread(b.data(), 1, b.size(), f));
  std::fclose(f);
  if (b.size() < 4 || b[0] != 0xff || b[1] != 0xd8)
    return 1;

  size_t at = 2;
  while (at + 4 <= b.size() && b[at] == 0xff) {
    const uint8_t marker = b[at + 1];
    const size_t len = ((size_t)b[at + 2] << 8) | b[at + 3];
    if (marker == 0xda || len < 2) // start of scan: no more metadata
      break;
    const size_t seg = at + 4;
    if (marker == 0xe1 && seg + 14 <= b.size() && std::memcmp(&b[seg], "Exif\0\0", 6) == 0) {
      const size_t tiff = seg + 6;
      const bool le = b[tiff] == 'I';
      auto u16 = [&](size_t o) -> unsigned {
        if (o + 2 > b.size()) return 0;
        return le ? b[o] | (b[o + 1] << 8) : (b[o] << 8) | b[o + 1];
      };
      auto u32 = [&](size_t o) -> size_t {
        if (o + 4 > b.size()) return 0;
        return le ? (size_t)b[o] | ((size_t)b[o + 1] << 8) | ((size_t)b[o + 2] << 16) | ((size_t)b[o + 3] << 24)
                  : ((size_t)b[o] << 24) | ((size_t)b[o + 1] << 16) | ((size_t)b[o + 2] << 8) | (size_t)b[o + 3];
      };
      const size_t ifd = tiff + u32(tiff + 4);
      const unsigned count = u16(ifd);
      for (unsigned i = 0; i < count; i++) {
        const size_t entry = ifd + 2 + i * 12;
        if (entry + 12 > b.size())
          break;
        if (u16(entry) == 0x0112) {
          const unsigned v = u16(entry + 8);
          return v >= 1 && v <= 8 ? (int)v : 1;
        }
      }
      return 1;
    }
    at = seg + len - 2;
  }
  return 1;
}

// A copy of 'src' (RGBA32) turned upright for EXIF 'orientation'.
SDL_Surface* Orient(SDL_Surface* src, int orientation) {
  const bool swap = orientation >= 5;
  const int w = swap ? src->h : src->w;
  const int h = swap ? src->w : src->h;
  SDL_Surface* dst = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
  if (!dst)
    return nullptr;
  const int sw = src->w, sh = src->h;
  for (int y = 0; y < sh; y++) {
    const uint32_t* in = (const uint32_t*)((const uint8_t*)src->pixels + (size_t)y * src->pitch);
    for (int x = 0; x < sw; x++) {
      int dx = x, dy = y;
      switch (orientation) {
      case 2: dx = sw - 1 - x; break;                       // mirrored
      case 3: dx = sw - 1 - x; dy = sh - 1 - y; break;      // 180
      case 4: dy = sh - 1 - y; break;                       // mirrored 180
      case 5: dx = y; dy = x; break;                        // transpose
      case 6: dx = sh - 1 - y; dy = x; break;               // 90 cw
      case 7: dx = sh - 1 - y; dy = sw - 1 - x; break;      // transverse
      case 8: dx = y; dy = sw - 1 - x; break;               // 90 ccw
      default: break;
      }
      *(uint32_t*)((uint8_t*)dst->pixels + (size_t)dy * dst->pitch + (size_t)dx * 4) = in[x];
    }
  }
  return dst;
}

Status LookupScaled(const std::string& uri, int size, std::string& path) {
  path.clear();
  if (uri.empty())
    return Status::Failed;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_dir.empty()) {
      const std::string key = ScaledKey(uri, size);
      auto it = g_index.find(key);
      if (it != g_index.end()) {
        path = it->second;
        return path.empty() ? Status::Failed : Status::Ready;
      }
      auto disk = g_ondisk.find(HashKey(key));
      if (disk != g_ondisk.end()) {
        path = disk->second.path;
        TouchLocked(disk->second);
        RememberLocked(key, path);
        return Status::Ready;
      }
      return Status::Missing;
    }
  }
  // No cache directory: nowhere to put a scaled copy, so the original it is.
  return Lookup(uri, path);
}

// Decodes the original, turns it upright, scales it to fit 'size' and
// stores it; the original itself when it is small and upright already.
// JPEG, unless something in the picture is transparent (logos, station
// icons): a PNG of a photo's thumbnail is larger than the photo itself.
std::string FetchScaled(const std::string& uri, int size) {
  std::string path;
  const Status status = LookupScaled(uri, size, path);
  if (status != Status::Missing)
    return path;

  const std::string original = Fetch(uri);
  std::string result;
  if (!original.empty() && util::ImageFileTooLarge(original)) {
    std::fprintf(stderr, "artcache: %s is too large a picture to show\n", uri.c_str());
  } else if (!original.empty()) {
    if (SDL_Surface* loaded = IMG_Load(original.c_str())) {
      const int orientation = ExifOrientation(original);
      const int w = loaded->w, h = loaded->h;
      if (w <= size && h <= size && orientation == 1) {
        result = original; // small already
      } else if (SDL_Surface* rgba = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_RGBA32, 0)) {
        const double scale = std::min(1.0, (double)size / (double)std::max(w, h));
        const int tw = std::max(1, (int)(w * scale + 0.5));
        const int th = std::max(1, (int)(h * scale + 0.5));
        SDL_Surface* small = scale < 1.0 ? Downscale(rgba, tw, th) : rgba;
        SDL_Surface* upright = small && orientation != 1 ? Orient(small, orientation) : small;
        if (upright) {
          std::string dir;
          {
            std::lock_guard<std::mutex> lock(g_mutex);
            dir = g_dir;
          }
#if SDL_IMAGE_VERSION_ATLEAST(2, 0, 2)
          const bool jpeg = Opaque(upright);
#else
          const bool jpeg = false; // no JPEG writer
#endif
          const std::string final_path = dir + "/art-" + HashKey(ScaledKey(uri, size)) +
                                         (jpeg ? ".jpg" : ".png");
          const std::string tmp_path = final_path + TempSuffix();
          int rc = -1;
          if (!dir.empty()) {
#if SDL_IMAGE_VERSION_ATLEAST(2, 0, 2)
            rc = jpeg ? IMG_SaveJPG(upright, tmp_path.c_str(), 88)
                      : IMG_SavePNG(upright, tmp_path.c_str());
#else
            rc = IMG_SavePNG(upright, tmp_path.c_str());
#endif
          }
          if (rc == 0 && ::rename(tmp_path.c_str(), final_path.c_str()) == 0)
            result = final_path;
          else
            ::remove(tmp_path.c_str());
        }
        if (upright && upright != small)
          SDL_FreeSurface(upright);
        if (small && small != rgba)
          SDL_FreeSurface(small);
        SDL_FreeSurface(rgba);
      }
      SDL_FreeSurface(loaded);
    }
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  const std::string key = ScaledKey(uri, size);
  RememberLocked(key, result);
  if (!result.empty() && result != original)
    AddLocked(HashKey(key), result, true);
  return result;
}

} // namespace

Status LookupThumb(const std::string& uri, std::string& path) {
  return LookupScaled(uri, kThumbSize, path);
}

std::string FetchThumb(const std::string& uri) {
  return FetchScaled(uri, kThumbSize);
}

Status LookupScreen(const std::string& uri, std::string& path) {
  return LookupScaled(uri, kScreenSize, path);
}

std::string FetchScreen(const std::string& uri) {
  return FetchScaled(uri, kScreenSize);
}

std::string Fetch(const std::string& uri) {
  std::string path;
  const Status status = Lookup(uri, path);
  if (status != Status::Missing)
    return path; // Ready gives a path, Failed gives ""

  std::string dir;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    dir = g_dir;
  }
  if (dir.empty())
    return {};

  std::string body; // what came; empty on any failure
#ifdef JTPLAY_SMB
  if (uri.compare(0, 7, "smb2://") == 0) {
    std::string error;
    if (!smb::ReadFile(uri, kMaxSmbImageBytes, body, error))
      body.clear();
  } else
#endif
  {
    // A client per artwork thread, for the life of the thread: it keeps its
    // connections and TLS sessions warm across a listing (HttpClient is not
    // for sharing between threads).
    thread_local net::HttpClient client;

    net::HttpClient::Request req;
    req.url = uri;
    req.headers = net::PrefixHeaders(uri); // what the plugin said the server wants
    // Who is asking, unless that says: some image hosts (Wikimedia's) turn
    // away a request that names only a program. Only here: what plugins
    // fetch keeps the plain name, as the services they talk to may serve
    // another stream to another client (Pluto TV's ads went out of step).
    bool named = false;
    for (const auto& header : req.headers)
      named = named || !::strcasecmp(header.first.c_str(), "User-Agent");
    if (!named)
      req.headers.emplace_back("User-Agent", kUserAgent);
    req.stall_timeout_ms = kStallTimeoutMs;
    req.max_bytes = kMaxImageBytes;

    net::HttpClient::Response res;
    std::string error;
    if (client.Perform(req, res, error) && res.status == 200)
      body = std::move(res.body);
  }

  std::string full; // stays empty on any failure
  if (!body.empty()) {
    if (const char* ext = SniffImageExt(body)) {
      const std::string name = "art-" + HashKey(uri) + "." + ext;
      const std::string final_path = dir + "/" + name;

      // Write beside the target and rename: Lookup() runs on the UI thread
      // and must never see a half-written file.
      const std::string tmp_path = final_path + TempSuffix();
      bool ok = false;
      if (FILE* f = std::fopen(tmp_path.c_str(), "wb")) {
        ok = std::fwrite(body.data(), 1, body.size(), f) == body.size();
        ok = (std::fclose(f) == 0) && ok;
      }
      if (ok && ::rename(tmp_path.c_str(), final_path.c_str()) == 0)
        full = final_path;
      else
        ::remove(tmp_path.c_str());
    }
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  RememberLocked(uri, full); // "" is remembered too: do not retry a dead URL
  if (!full.empty())
    AddLocked(HashKey(uri), full, true);
  return full;
}

std::string EdgeColor(const std::string& path) {
  if (util::ImageFileTooLarge(path))
    return {};
  SDL_Surface* loaded = IMG_Load(path.c_str());
  if (!loaded)
    return {};
  SDL_Surface* s = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_RGBA32, 0);
  SDL_FreeSurface(loaded);
  if (!s)
    return {};
  // Every pixel of the outermost ring: their average, and how far they
  // stray from it.
  std::vector<const uint8_t*> ring;
  auto at = [s](int x, int y) {
    return (const uint8_t*)s->pixels + (size_t)y * s->pitch + (size_t)x * 4;
  };
  for (int x = 0; x < s->w; x++) {
    ring.push_back(at(x, 0));
    ring.push_back(at(x, s->h - 1));
  }
  for (int y = 1; y + 1 < s->h; y++) {
    ring.push_back(at(0, y));
    ring.push_back(at(s->w - 1, y));
  }
  std::string out;
  if (!ring.empty()) {
    double sum[4] = {0, 0, 0, 0};
    for (const uint8_t* p : ring)
      for (int c = 0; c < 4; c++)
        sum[c] += p[c];
    const double n = (double)ring.size();
    const double mean[4] = {sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n};
    // One colour: hardly any pixel of the ring more than a little off.
    size_t off = 0;
    for (const uint8_t* p : ring) {
      const double d = std::abs(p[0] - mean[0]) + std::abs(p[1] - mean[1]) +
                       std::abs(p[2] - mean[2]);
      if (d > 36.0 || p[3] < 240)
        off++;
    }
    if (mean[3] >= 245.0 && off * 20 <= ring.size()) {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", (int)(mean[0] + 0.5),
                    (int)(mean[1] + 0.5), (int)(mean[2] + 0.5));
      out = buf;
    }
  }
  SDL_FreeSurface(s);
  return out;
}

} // namespace artcache
