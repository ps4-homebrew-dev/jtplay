// SPDX-License-Identifier: GPL-3.0-or-later
//
// SMB2/3 client, on libsmb2: finding servers (mDNS), listing their shares
// and folders, and reading files, for the SMB source (browse/smb_source.h),
// the player (mpv has no SMB of its own: see AddMpvProtocol) and the
// artwork cache.
//
// A file is named by "smb2://<address>:<port>/<share>/<path>". Everything
// is read as a guest: there are no credentials to carry.
//
// All of it blocks; none of it is for the UI thread. libsmb2 cannot be
// interrupted in a call, so a request given up on (net/cancel.h) is noticed
// between calls, and a server that has stopped answering by the timeout.
#ifndef SMB_SMB_H
#define SMB_SMB_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct mpv_handle;

namespace smb {

inline constexpr const char* kScheme = "smb2://";

// A server that announced itself on the network.
struct Server {
  std::string name;    // what it calls itself ("NAS"), from its service name
  std::string host;    // its host name ("nas.local"): stable, for keys
  std::string address; // "192.168.1.20:445": what to connect to
};

// Asks the network for SMB servers (mDNS, "_smb._tcp.local") and listens
// for 'wait_ms'. Samba with Avahi, macOS and most NAS announce themselves
// so; Windows does not. False with 'error' only when it could not listen.
bool DiscoverServers(int wait_ms, std::vector<Server>& out, std::string& error);

// "smb2://server/share/dir/file" in parts; 'path' is "/dir/file" ("/" for
// the share's root). False when 'uri' is not one.
struct Uri {
  std::string server; // "address:port"
  std::string share;
  std::string path;
};
bool ParseUri(const std::string& uri, Uri& out);
std::string MakeUri(const std::string& server, const std::string& share, const std::string& path);

struct DirEntry {
  std::string name;
  bool folder = false;
  int64_t size = -1;
  int64_t mtime = 0; // seconds since the epoch
};

// The disk shares of 'server' that are for browsing: not printers, not
// IPC$, not hidden ones (ADMIN$, C$).
bool ListShares(const std::string& server, std::vector<std::string>& out, std::string& error);

// One connection to one share, as a guest. Not for sharing between threads.
class Client {
public:
  Client();
  ~Client();
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  bool Connect(const std::string& server, const std::string& share, std::string& error);

  // The entries of the directory 'path' ("/" or "/a/b"), "." and ".." and
  // links left out.
  bool List(const std::string& path, std::vector<DirEntry>& out, std::string& error);

  // One file at a time.
  bool OpenFile(const std::string& path, std::string& error);
  int64_t FileSize() const;
  // At most this much in one request: the server's limit, and no more than
  // 1 MiB.
  size_t MaxRead() const;
  // Up to 'count' bytes at 'offset': how many, 0 at the end, -1 on an error.
  int64_t Read(uint64_t offset, void* buf, size_t count, std::string& error);
  void CloseFile();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The whole file behind 'uri' into 'body', unless it is over 'max_bytes'.
bool ReadFile(const std::string& uri, size_t max_bytes, std::string& body, std::string& error);

// Teaches libmpv the "smb2://" protocol. Before mpv_initialize().
bool AddMpvProtocol(mpv_handle* mpv);

} // namespace smb

#endif
