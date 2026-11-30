// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unit tests of the parts that need no window, player or network: run by
// ctest on the PC build (see CMakeLists.txt). No framework: each CHECK that
// fails prints where, and the program exits non-zero.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "browse/dlna_source.h"
#include "browse/fs_source.h"
#include "library.h"
#include "upnp/http.h"
#include "util/image_size.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, \
                   #cond);                                                 \
      g_failures++;                                                        \
    }                                                                      \
  } while (0)

#define CHECK_EQ(a, b)                                                     \
  do {                                                                     \
    const auto va = (a);                                                   \
    const auto vb = (b);                                                   \
    if (!(va == vb)) {                                                     \
      std::fprintf(stderr, "%s:%d: CHECK_EQ(%s, %s) failed\n", __FILE__,   \
                   __LINE__, #a, #b);                                      \
      g_failures++;                                                        \
    }                                                                      \
  } while (0)

using Bytes = std::vector<unsigned char>;

void Put32Be(Bytes& b, size_t at, uint32_t v) {
  b[at] = v >> 24; b[at + 1] = v >> 16; b[at + 2] = v >> 8; b[at + 3] = v;
}
void Put32Le(Bytes& b, size_t at, uint32_t v) {
  b[at] = v; b[at + 1] = v >> 8; b[at + 2] = v >> 16; b[at + 3] = v >> 24;
}

void TestImageSize() {
  int64_t w = 0, h = 0;

  Bytes png(32, 0);
  std::memcpy(png.data(), "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
  Put32Be(png, 16, 640);
  Put32Be(png, 20, 480);
  CHECK(util::ImageDimensions(png.data(), png.size(), w, h));
  CHECK_EQ(w, 640);
  CHECK_EQ(h, 480);
  CHECK(!util::ImageTooLarge(png.data(), png.size()));
  Put32Be(png, 16, 30000);
  Put32Be(png, 20, 30000);
  CHECK(util::ImageTooLarge(png.data(), png.size()));

  Bytes gif = {'G', 'I', 'F', '8', '9', 'a', 0x20, 0x03, 0x58, 0x02};
  CHECK(util::ImageDimensions(gif.data(), gif.size(), w, h));
  CHECK_EQ(w, 800);
  CHECK_EQ(h, 600);

  Bytes bmp(30, 0);
  bmp[0] = 'B'; bmp[1] = 'M';
  Put32Le(bmp, 18, 1024);
  Put32Le(bmp, 22, (uint32_t)-768); // top-down
  CHECK(util::ImageDimensions(bmp.data(), bmp.size(), w, h));
  CHECK_EQ(w, 1024);
  CHECK_EQ(h, 768);

  // SOI, an APP1 (EXIF) of 100 bytes, a DHT (not a frame), then SOF0.
  Bytes jpeg = {0xff, 0xd8, 0xff, 0xe1, 0x00, 102};
  jpeg.resize(jpeg.size() + 100, 0);
  for (unsigned char c : {0xff, 0xc4, 0x00, 0x04, 0x00, 0x00})
    jpeg.push_back(c);
  for (unsigned char c : {0xff, 0xc0, 0x00, 0x11, 0x08, 0x0b, 0xb8, 0x0f, 0xa0})
    jpeg.push_back(c); // 3000 high, 4000 wide
  CHECK(util::ImageDimensions(jpeg.data(), jpeg.size(), w, h));
  CHECK_EQ(w, 4000);
  CHECK_EQ(h, 3000);
  CHECK(!util::ImageTooLarge(jpeg.data(), jpeg.size()));

  Bytes webp(32, 0);
  std::memcpy(webp.data(), "RIFF\0\0\0\0WEBPVP8X", 16);
  webp[24] = 0xff; webp[25] = 0x3f; // width - 1 = 0x3fff: 16384
  webp[27] = 0x00; webp[28] = 0x40; // height - 1 = 0x4000: 16385
  CHECK(util::ImageDimensions(webp.data(), webp.size(), w, h));
  CHECK_EQ(w, 16384);
  CHECK_EQ(h, 16385);
  CHECK(util::ImageTooLarge(webp.data(), webp.size()));

  Bytes junk = {'h', 'e', 'l', 'l', 'o'};
  CHECK(!util::ImageDimensions(junk.data(), junk.size(), w, h));
  CHECK(!util::ImageTooLarge(junk.data(), junk.size()));
}

void TestUrl() {
  upnp::Url u;
  CHECK(upnp::Url::Parse("http://192.168.1.2:8200/rootDesc.xml", u));
  CHECK_EQ(u.host, std::string("192.168.1.2"));
  CHECK_EQ(u.port, 8200);
  CHECK_EQ(u.path, std::string("/rootDesc.xml"));
  CHECK(upnp::Url::Parse("http://[fe80::1]:80?x", u));
  CHECK_EQ(u.host, std::string("fe80::1"));
  CHECK_EQ(u.path, std::string("/?x"));
  CHECK(!upnp::Url::Parse("http://host:99999/", u));
  CHECK(!upnp::Url::Parse("ftp://host/", u));

  CHECK_EQ(upnp::ResolveUrl("http://h:1/a/desc.xml", "/ctl"), std::string("http://h:1/ctl"));
  CHECK_EQ(upnp::ResolveUrl("http://h:1/a/desc.xml", "https://x/y"), std::string("https://x/y"));
}

library::Ref MakeRef(const std::string& key, const std::string& id) {
  library::Ref r;
  r.source_key = key;
  r.source_name = "src";
  r.entry.id = id;
  r.entry.name = id;
  r.entry.type = browse::Entry::Type::Video;
  r.entry.uri = "file://" + id;
  return r;
}

void TestRenameSource() {
  library::Library lib;
  const std::string old_key = "js:Old Name/Main";
  const std::string new_key = "js:plugin/main";

  const std::string folder = lib.AddFavoriteFolder("", "Shows");
  lib.AddFavorite(MakeRef(old_key, "a"), "");
  lib.AddFavorite(MakeRef(old_key, "b"), folder);
  lib.AddFavorite(MakeRef("dlna:other", "c"), "");
  lib.SetResume(MakeRef(old_key, "a"), 120, 3600);
  lib.SetPlace(old_key, {{"/", "Top", "a"}});

  CHECK(lib.RenameSource(old_key, new_key));
  CHECK(!lib.IsFavorite(old_key, "a"));
  CHECK(lib.IsFavorite(new_key, "a"));
  CHECK(lib.IsFavorite(new_key, "b"));
  CHECK(lib.IsFavorite("dlna:other", "c"));
  CHECK_EQ(lib.FavoriteFolderOf(new_key, "b"), folder);
  library::Progress p;
  CHECK(lib.GetProgress(new_key, "a", p));
  CHECK_EQ(p.position, 120);
  CHECK(!lib.GetProgress(old_key, "a", p));
  // Done once: nothing is left under the old key.
  CHECK(!lib.RenameSource(old_key, new_key));

  // With the ids rewritten, as for a drive in another port.
  library::Library drive;
  drive.AddFavorite(MakeRef("fs:/mnt/usb0", "/mnt/usb0/Films/x.mkv"), "");
  drive.SetResume(MakeRef("fs:/mnt/usb0", "/mnt/usb0/Films/y.mkv"), 60, 600);
  const std::vector<std::string> sample = drive.SampleIds("fs:/mnt/usb0", 8);
  CHECK_EQ(sample.size(), (size_t)2);
  browse::FsSource usb1("USB drive 2", "/mnt/usb1");
  CHECK(drive.RenameSource("fs:/mnt/usb0", "fs:/mnt/usb1", [&](const std::string& id) {
    return usb1.AdoptedId("fs:/mnt/usb0", id);
  }));
  CHECK(drive.IsFavorite("fs:/mnt/usb1", "/mnt/usb1/Films/x.mkv"));
  CHECK(drive.GetProgress("fs:/mnt/usb1", "/mnt/usb1/Films/y.mkv", p));
  const std::vector<library::Ref> favs = drive.Favorites();
  CHECK(!favs.empty() && favs[0].entry.uri == "file:///mnt/usb1/Films/x.mkv");
}

void TestAdopt(const std::string& scratch) {
  // A drive's files at another mount point, numbered like a USB port.
  const std::string root = scratch + "/usb3";
  ::mkdir(root.c_str(), 0755);
  ::mkdir((root + "/Films").c_str(), 0755);
  FILE* f = std::fopen((root + "/Films/x.mkv").c_str(), "w");
  if (f)
    std::fclose(f);
  browse::FsSource here("USB", root);
  const std::string old_key = "fs:" + scratch + "/usb0";
  CHECK(here.Adopts(old_key, {scratch + "/usb0/Films/x.mkv"}));
  CHECK(!here.Adopts(old_key, {scratch + "/usb0/Films/missing.mkv"}));
  CHECK(!here.Adopts("fs:/data", {"/data/Films/x.mkv"}));
  CHECK_EQ(here.AdoptedId(old_key, scratch + "/usb0/Films/x.mkv"), root + "/Films/x.mkv");
  CHECK_EQ(here.AdoptedId(old_key, "/elsewhere"), std::string("/elsewhere"));
  std::remove((root + "/Films/x.mkv").c_str());
  ::rmdir((root + "/Films").c_str());
  ::rmdir(root.c_str());
}

void TestDlnaSearchOffered() {
  // A server that searches by title: everywhere.
  upnp::MediaServer native;
  native.model = "MiniDLNA";
  native.search_caps = "dc:creator,dc:title,upnp:album";
  browse::DlnaSource a(native);
  CHECK(a.CanSearch("0"));

  // One that searches by kind only (upnp:class), not by title: as any
  // other that cannot search.
  upnp::MediaServer by_kind;
  by_kind.model = "Some Server";
  by_kind.search_caps = "upnp:class";
  browse::DlnaSource k(by_kind);
  CHECK(!k.CanSearch("0"));
  CHECK(k.CanSearch("64"));

  // Any other: its folders are walked, but not the whole server from the
  // top, which says why instead.
  upnp::MediaServer plain;
  plain.model = "Some Server";
  browse::DlnaSource p(plain);
  CHECK(!p.CanSearch("0"));
  CHECK(!p.SearchHint("0").empty());
  CHECK(p.CanSearch("64"));
  CHECK(p.SearchHint("64").empty());
}

void TestFsSearch(const std::string& scratch) {
  const std::string root = scratch + "/fs-search";
  const std::vector<std::string> dirs = {root, root + "/Films", root + "/Films/Åke Show",
                                         root + "/Music"};
  for (const std::string& d : dirs)
    ::mkdir(d.c_str(), 0755);
  const std::vector<std::string> files = {root + "/Films/Midnight Run.mkv",
                                          root + "/Films/Åke Show/S01E01 Pilot.mkv",
                                          root + "/Music/midnight.mp3",
                                          root + "/Music/notes.txt"};
  for (const std::string& f : files)
    if (FILE* fp = std::fopen(f.c_str(), "w"))
      std::fclose(fp);
  // A link back up the tree: read once, not for ever.
  const std::string loop = root + "/Music/up";
  if (::symlink(root.c_str(), loop.c_str()) != 0) {
    // (a filesystem without links: the rest still holds)
  }

  browse::FsSource fs("Test", root);
  CHECK(fs.CanSearch(root));
  CHECK(!fs.CanSearch("/"));
  CHECK(!fs.SearchHint("/").empty());

  browse::Listing out;
  std::string error;
  CHECK(fs.Search(root, "MIDNIGHT", out, error));
  CHECK_EQ(out.size(), (size_t)2); // the film and the song, not the .txt
  out.clear();
  CHECK(fs.Search(root, "åke", out, error)); // "Å" matches "å"
  CHECK_EQ(out.size(), (size_t)1);
  CHECK(!out.empty() && out[0].IsFolder());
  out.clear();
  CHECK(fs.Search(root + "/Music", "pilot", out, error)); // only under Music...
  CHECK_EQ(out.size(), (size_t)1);                       // ... and the link up

  std::remove(loop.c_str());
  for (const std::string& f : files)
    std::remove(f.c_str());
  for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
    ::rmdir(it->c_str());
}

} // namespace

int main(int argc, char** argv) {
  const std::string scratch = argc > 1 ? argv[1] : ".";
  TestImageSize();
  TestUrl();
  TestRenameSource();
  TestAdopt(scratch);
  TestDlnaSearchOffered();
  TestFsSearch(scratch);
  if (g_failures) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("all passed\n");
  return 0;
}
