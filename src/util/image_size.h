// SPDX-License-Identifier: GPL-3.0-or-later
//
// How big a picture is, from its header alone, before anything decodes it.
// A file's size says little about the memory its pixels take: a 12 MB PNG
// of one colour can be 30000 x 30000 pixels, 3.6 GB once decoded, and the
// artwork and photos shown come from servers and plugins nobody vetted.
#ifndef UTIL_IMAGE_SIZE_H
#define UTIL_IMAGE_SIZE_H

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace util {

// What a picture may be, decoded: a 48 megapixel phone photo fits.
constexpr int64_t kMaxImagePixels = 64ll * 1000 * 1000;
constexpr int kMaxImageSide = 16384;

namespace detail {
inline uint32_t Be16(const unsigned char* p) { return (uint32_t)p[0] << 8 | p[1]; }
inline uint32_t Be32(const unsigned char* p) { return Be16(p) << 16 | Be16(p + 2); }
inline uint32_t Le16(const unsigned char* p) { return (uint32_t)p[1] << 8 | p[0]; }
inline uint32_t Le32(const unsigned char* p) { return Le16(p + 2) << 16 | Le16(p); }
} // namespace detail

// PNG, JPEG, GIF, BMP and WebP. False for anything else, or a header cut
// short: the size is not known then.
inline bool ImageDimensions(const unsigned char* d, size_t n, int64_t& w, int64_t& h) {
  using namespace detail;
  if (n >= 24 && !std::memcmp(d, "\x89PNG\r\n\x1a\n", 8) && !std::memcmp(d + 12, "IHDR", 4)) {
    w = Be32(d + 16);
    h = Be32(d + 20);
    return true;
  }
  if (n >= 10 && (!std::memcmp(d, "GIF87a", 6) || !std::memcmp(d, "GIF89a", 6))) {
    w = Le16(d + 6);
    h = Le16(d + 8);
    return true;
  }
  if (n >= 26 && d[0] == 'B' && d[1] == 'M') {
    w = (int32_t)Le32(d + 18);
    h = (int32_t)Le32(d + 22);
    if (w < 0)
      w = -w;
    if (h < 0)
      h = -h; // top-down rows
    return true;
  }
  if (n >= 30 && !std::memcmp(d, "RIFF", 4) && !std::memcmp(d + 8, "WEBP", 4)) {
    const unsigned char* c = d + 12;
    if (!std::memcmp(c, "VP8X", 4)) {
      // After the chunk's size and 4 bytes of flags: width - 1 and
      // height - 1, 24 bits each.
      w = 1 + (int64_t)(c[12] | c[13] << 8 | c[14] << 16);
      h = 1 + (int64_t)(c[15] | c[16] << 8 | c[17] << 16);
      return true;
    }
    if (!std::memcmp(c, "VP8L", 4) && c[8] == 0x2f) {
      const uint32_t bits = Le32(c + 9);
      w = 1 + (bits & 0x3fff);
      h = 1 + ((bits >> 14) & 0x3fff);
      return true;
    }
    if (!std::memcmp(c, "VP8 ", 4)) {
      w = Le16(c + 14) & 0x3fff;
      h = Le16(c + 16) & 0x3fff;
      return true;
    }
    return false;
  }
  if (n >= 4 && d[0] == 0xff && d[1] == 0xd8) {
    // Segment by segment, to the start of frame (whatever EXIF thumbnails
    // and colour profiles come first).
    size_t at = 2;
    while (at + 4 <= n) {
      if (d[at] != 0xff) {
        at++;
        continue;
      }
      const unsigned char marker = d[at + 1];
      if (marker == 0xff) {
        at++; // fill byte
        continue;
      }
      if (marker == 0xd8 || marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) {
        at += 2; // no length
        continue;
      }
      const size_t length = Be16(d + at + 2);
      const bool sof = marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 &&
                       marker != 0xc8 && marker != 0xcc;
      if (sof) {
        if (at + 9 > n)
          return false;
        h = Be16(d + at + 5);
        w = Be16(d + at + 7);
        return true;
      }
      if (marker == 0xd9 || marker == 0xda || length < 2)
        return false; // the end, or the pixels, before any frame
      at += 2 + length;
    }
    return false;
  }
  return false;
}

// Whether the picture is too big to decode (see kMaxImagePixels). One of
// unknown size is not: SDL_image reads more than these formats, and those
// it cannot size here it bounds no worse than before.
inline bool ImageTooLarge(const unsigned char* data, size_t size) {
  int64_t w = 0, h = 0;
  if (!ImageDimensions(data, size, w, h))
    return false;
  return w <= 0 || h <= 0 || w > kMaxImageSide || h > kMaxImageSide ||
         w * h > kMaxImagePixels;
}

inline bool ImageFileTooLarge(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f)
    return false;
  // Enough for any JPEG's segments before its frame, in practice (EXIF is
  // at most 64 KiB a segment; a few of those).
  std::vector<unsigned char> head(1u << 20);
  const size_t n = std::fread(head.data(), 1, head.size(), f);
  std::fclose(f);
  return ImageTooLarge(head.data(), n);
}

} // namespace util

#endif
