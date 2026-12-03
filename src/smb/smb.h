// SPDX-License-Identifier: GPL-3.0-or-later
//
// SMB2/3 client on libsmb2: finding servers (mDNS), listing shares and folders,
// and reading files, for the SMB source, the player (mpv has no SMB of its own:
// see AddMpvProtocol) and the artwork cache.
//
// Files are named "smb2://<address>:<port>/<share>/<path>", with no
// credentials: servers are signed in to as a guest, or with what
// SetCredentials() set for the server's host name (addresses change; discovery
// notes which host each address is).
//
// All of it blocks; not for the UI thread. libsmb2 calls can't be interrupted,
// so a cancel (net/cancel.h) is noticed between calls, and a silent server by
// the timeout.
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

struct Server {
  std::string name;    // what it calls itself ("NAS"), from its service name
  std::string host;    // its host name ("nas.local"): stable, for keys
  std::string address; // "192.168.1.20:445": what to connect to
};

// Asks for SMB servers over mDNS ("_smb._tcp.local") and listens for 'wait_ms'.
// Samba with Avahi, macOS and most NAS announce themselves; Windows does not.
// False only when it could not listen.
bool DiscoverServers(int wait_ms, std::vector<Server>& out, std::string& error);

// A user name and password for a server. 'user' may be "DOMAIN\user".
struct Credentials {
  std::string user;
  std::string password;
};

// The credentials for 'host' (a Server's host name); empty ones mean guest. Any
// thread.
void SetCredentials(const std::string& host, const Credentials& credentials);
bool GetCredentials(const std::string& host, Credentials& out);

// Notes that 'address' is 'host' (DiscoverServers does so for what it finds).
void NoteServer(const std::string& address, const std::string& host);

// Errors a sign-in may fix, as the user sees them: a refused guest, and
// rejected credentials.
inline constexpr const char* kNeedsSignIn = "This needs a user name and password.";
inline constexpr const char* kSignInRefused = "The user name or password was not accepted.";
inline bool IsSignInError(const std::string& error) {
  return error == kNeedsSignIn || error == kSignInRefused;
}

// "smb2://server/share/dir/file" in parts; 'path' is "/dir/file" ("/" for the
// share's root). False when 'uri' is not one.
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

// The browsable disk shares of 'server' ("address:port"): no printers, IPC$ or
// hidden ones (ADMIN$, C$).
bool ListShares(const std::string& server, std::vector<std::string>& out, std::string& error);

// One connection to one share, signed in with its server's credentials (or as
// guest). Not thread safe.
class Client {
public:
  Client();
  ~Client();
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  bool Connect(const std::string& server, const std::string& share, std::string& error);

  // The entries of directory 'path' ("/" or "/a/b"), without ".", ".." and
  // links.
  bool List(const std::string& path, std::vector<DirEntry>& out, std::string& error);

  // One file at a time.
  bool OpenFile(const std::string& path, std::string& error);
  int64_t FileSize() const;
  // The most per request: the server's limit, at most 1 MiB.
  size_t MaxRead() const;
  // Up to 'count' bytes at 'offset': the count, 0 at the end, -1 on error.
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
