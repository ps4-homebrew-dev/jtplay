// SPDX-License-Identifier: GPL-3.0-or-later
#include "smb/smb.h"

#include <fcntl.h>
#include <poll.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include <microdns/microdns.h>
#include <mpv/client.h>
#include <mpv/stream_cb.h>
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
#include <smb2/libsmb2-dcerpc.h>
#include <smb2/libsmb2-dcerpc-srvsvc.h>
#include <smb2/libsmb2-raw.h>

#include "net/cancel.h"

namespace smb {

namespace {

// How long libsmb2 waits for the server, per request.
constexpr int kTimeoutSeconds = 15;
// Read ahead of the player: one request this big serves many of mpv's
// small reads, and each request is a round trip.
constexpr size_t kReadChunk = 1u << 20;

std::string Lower(std::string s) {
  for (char& c : s)
    c = (char)std::tolower((unsigned char)c);
  return s;
}

// libsmb2 takes paths without the leading slash ("" is the share's root).
std::string ForServer(const std::string& path) {
  size_t at = 0;
  while (at < path.size() && path[at] == '/')
    at++;
  return path.substr(at);
}

// smb2_set_authentication()'s value for NTLM: SMB2_SEC_NTLMSSP, which 6.2
// has only in a header it does not install (libsmb2-private.h).
constexpr int kSecNtlmssp = 1;

// A new context, set up the same way for every use.
smb2_context* NewContext() {
  smb2_context* ctx = smb2_init_context();
  if (!ctx)
    return nullptr;
  smb2_set_timeout(ctx, kTimeoutSeconds);
  smb2_set_security_mode(ctx, SMB2_NEGOTIATE_SIGNING_ENABLED);
  // NTLM, always. Left to itself, a libsmb2 built with Kerberos (as
  // distributions build it) tries that first, and a guest, or a user of
  // a NAS that is in no realm, never gets past it ("gss_import_name: An
  // invalid name was supplied").
  smb2_set_authentication(ctx, kSecNtlmssp);
  return ctx;
}

std::string ErrorOf(smb2_context* ctx, const std::string& what) {
  const char* detail = ctx ? smb2_get_error(ctx) : nullptr;
  return what + (detail && *detail ? ": " + std::string(detail) : std::string());
}

std::mutex g_mutex;
// Which of the two guest sign-ins (see SignIn) a server took last, by
// address: tried first next time, so a connection is one round trip.
std::map<std::string, int> g_guest_form;
std::map<std::string, std::string> g_hosts;       // address -> host name
std::map<std::string, Credentials> g_credentials; // host name -> its sign-in
// Goes up with every change of credentials: connections kept for reuse
// (ReadFile) are not reused across one.
std::atomic<unsigned> g_credentials_generation{0};

bool CredentialsFor(const std::string& server, Credentials& out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto host = g_hosts.find(Lower(server));
  if (host == g_hosts.end())
    return false;
  const auto it = g_credentials.find(host->second);
  if (it == g_credentials.end())
    return false;
  out = it->second;
  return true;
}

// The NT status of the last failure, out of its message ("Session setup
// failed with (0xc000006d) STATUS_LOGON_FAILURE"); 0 when it has none.
// Not smb2_get_nterror(): libsmb2 6.2 leaves it out of the symbols a shared
// libsmb2 exports (lib/libsmb2.syms), so it links only against a static
// one, as on the console, and not against a distribution's.
uint32_t NtStatusOf(smb2_context* ctx) {
  const char* message = smb2_get_error(ctx);
  const char* at = message ? std::strstr(message, "(0x") : nullptr;
  return at ? (uint32_t)std::strtoul(at + 3, nullptr, 16) : 0;
}

// Whether the server turned the sign-in down (as opposed to not answering,
// or failing otherwise): by the status in the message, or failing that its
// name there, or the errno libsmb2 made of it ('rc').
bool Refused(smb2_context* ctx, int rc) {
  switch (NtStatusOf(ctx)) {
  case SMB2_STATUS_ACCESS_DENIED:
  case SMB2_STATUS_LOGON_FAILURE:
  case SMB2_STATUS_ACCOUNT_DISABLED:
  case SMB2_STATUS_ACCOUNT_RESTRICTION:
  case SMB2_STATUS_PASSWORD_EXPIRED:
  case SMB2_STATUS_WRONG_PASSWORD:
    return true;
  default:
    break;
  }
  const char* message = smb2_get_error(ctx);
  for (const char* name : {"STATUS_ACCESS_DENIED", "STATUS_LOGON_FAILURE",
                           "STATUS_ACCOUNT_DISABLED", "STATUS_ACCOUNT_RESTRICTION",
                           "STATUS_PASSWORD_EXPIRED", "STATUS_WRONG_PASSWORD"})
    if (message && std::strstr(message, name))
      return true;
  return rc == -EACCES;
}

// Signs in to 'share' with the credentials set for 'server', or else as a
// guest: an empty user with an empty password, or with none at all
// (servers differ in which of the two they take for a guest; websrv tries
// both too). Returns the connected context, or null with 'error' set; a
// refusal is kNeedsSignIn or kSignInRefused, which signing in may fix.
smb2_context* SignIn(const std::string& server, const std::string& share, std::string& error) {
  Credentials credentials;
  const bool signed_in = CredentialsFor(server, credentials) && !credentials.user.empty();

  int first = 0;
  if (!signed_in) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_guest_form.find(server);
    if (it != g_guest_form.end())
      first = it->second;
  }
  // The forms to try, in order: the one sign-in, or the two guest ones
  // (the one that worked last time first). A form that fails for another
  // reason than being turned down (a connection dropped, a server slow to
  // answer the first time) is tried once more: a failure of that kind must
  // not look like a share that wants a password, nor hide one that does.
  std::vector<int> forms = signed_in ? std::vector<int>{0}
                                     : std::vector<int>{first, 1 - first};
  std::map<int, bool> turned_down_as; // form -> how its last try ended
  std::string refusal_error, other_error;
  for (size_t attempt = 0; attempt < forms.size(); attempt++) {
    if (net::Cancelled()) {
      error = net::kCancelledError;
      return nullptr;
    }
    smb2_context* ctx = NewContext();
    if (!ctx) {
      error = "cannot create an SMB context";
      return nullptr;
    }
    const int form = forms[attempt];
    std::string user;
    if (signed_in) {
      // "DOMAIN\user": the domain apart, as NTLM wants it.
      user = credentials.user;
      const size_t slash = user.find('\\');
      if (slash != std::string::npos) {
        smb2_set_domain(ctx, user.substr(0, slash).c_str());
        user.erase(0, slash + 1);
      }
      smb2_set_user(ctx, user.c_str());
      smb2_set_password(ctx, credentials.password.c_str());
    } else {
      smb2_set_user(ctx, "");
      smb2_set_password(ctx, form == 0 ? "" : nullptr);
    }
    const int rc = smb2_connect_share(ctx, server.c_str(), share.c_str(), user.c_str());
    if (rc == 0) {
      if (!signed_in) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_guest_form[server] = form;
      }
      return ctx;
    }
    const bool turned_down = Refused(ctx, rc);
    turned_down_as[form] = turned_down;
    (turned_down ? refusal_error : other_error) =
      ErrorOf(ctx, "cannot connect to " + server + "/" + share);
    const bool retried = std::count(forms.begin(), forms.begin() + attempt, form) > 0;
    if (!turned_down && !retried)
      forms.insert(forms.begin() + attempt + 1, form);
    // Each attempt in the log: what a server takes and what it does not
    // differs from one to the next.
    std::fprintf(stderr, "smb: %s/%s as %s: %s (status 0x%08x, rc %d%s)\n", server.c_str(),
                 share.c_str(),
                 signed_in ? ("'" + credentials.user + "'").c_str()
                           : (form == 0 ? "guest" : "anonymous"),
                 smb2_get_error(ctx), NtStatusOf(ctx), rc, turned_down ? ", refused" : "");
    smb2_destroy_context(ctx);
  }
  // Turned down every way it was tried: signing in may help. Otherwise
  // what went wrong, as it is.
  bool refused = !turned_down_as.empty();
  for (const auto& tried : turned_down_as)
    refused = refused && tried.second;
  if (refused)
    error = signed_in ? kSignInRefused : kNeedsSignIn;
  else
    error = other_error.empty() ? refusal_error : other_error;
  return nullptr;
}

} // namespace

void SetCredentials(const std::string& host, const Credentials& credentials) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (credentials.user.empty())
    g_credentials.erase(Lower(host));
  else
    g_credentials[Lower(host)] = credentials;
  g_credentials_generation++;
}

bool GetCredentials(const std::string& host, Credentials& out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto it = g_credentials.find(Lower(host));
  if (it == g_credentials.end())
    return false;
  out = it->second;
  return true;
}

void NoteServer(const std::string& address, const std::string& host) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_hosts[Lower(address)] = Lower(host);
}

// ---------------------------------------------------------------------------
// Discovery
// ---------------------------------------------------------------------------

namespace {

constexpr const char* kService = "_smb._tcp.local";

// What the answers said, gathered over the whole wait: an announcement may
// come in pieces (the PTR in one packet, its SRV and A in others).
struct Heard {
  std::chrono::steady_clock::time_point until;
  std::vector<std::string> instances;                         // PTR targets
  std::map<std::string, std::pair<std::string, uint16_t>> srv; // instance -> host, port
  std::map<std::string, std::string> a;                       // host -> address
};

bool StopListening(void* cookie) {
  const Heard* heard = static_cast<const Heard*>(cookie);
  return net::Cancelled() || std::chrono::steady_clock::now() >= heard->until;
}

void OnAnswer(void* cookie, int status, const rr_entry* entries) {
  if (status < 0)
    return;
  Heard* heard = static_cast<Heard*>(cookie);
  for (const rr_entry* e = entries; e; e = e->next) {
    if (!e->name)
      continue;
    switch (e->type) {
    case RR_PTR:
      if (e->data.PTR.domain && Lower(e->name) == kService &&
          std::find(heard->instances.begin(), heard->instances.end(), e->data.PTR.domain) ==
            heard->instances.end())
        heard->instances.push_back(e->data.PTR.domain);
      break;
    case RR_SRV:
      if (e->data.SRV.target)
        heard->srv[Lower(e->name)] = {e->data.SRV.target, e->data.SRV.port};
      break;
    case RR_A:
      heard->a[Lower(e->name)] = e->data.A.addr_str;
      break;
    default:
      break;
    }
  }
}

// "NAS._smb._tcp.local" -> "NAS". (Service names are DNS labels that may
// hold dots of their own, escaped; they are rare enough to be shown as
// they come.)
std::string InstanceName(const std::string& instance) {
  const std::string suffix = std::string(".") + kService;
  if (instance.size() > suffix.size() &&
      Lower(instance.substr(instance.size() - suffix.size())) == suffix)
    return instance.substr(0, instance.size() - suffix.size());
  return instance;
}

} // namespace

bool DiscoverServers(int wait_ms, std::vector<Server>& out, std::string& error) {
  mdns_ctx* ctx = nullptr;
  char why[128];
  int rc = mdns_init(&ctx, MDNS_ADDR_IPV4, MDNS_PORT);
  if (rc < 0) {
    mdns_strerror(rc, why, sizeof(why));
    error = std::string("mDNS: ") + why;
    if (ctx)
      mdns_destroy(ctx);
    return false;
  }

  Heard heard;
  heard.until = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
  const char* names[] = {kService};
  // Asked again every second: a server that missed the first query (a
  // packet lost on Wi-Fi) still gets to answer within the wait.
  rc = mdns_listen(ctx, names, 1, RR_PTR, 1, StopListening, OnAnswer, &heard);
  mdns_destroy(ctx);
  if (rc < 0) {
    mdns_strerror(rc, why, sizeof(why));
    error = std::string("mDNS: ") + why;
    return false;
  }

  for (const std::string& instance : heard.instances) {
    const auto srv = heard.srv.find(Lower(instance));
    if (srv == heard.srv.end())
      continue;
    const auto a = heard.a.find(Lower(srv->second.first));
    if (a == heard.a.end())
      continue;
    Server s;
    s.name = InstanceName(instance);
    s.host = Lower(srv->second.first);
    while (!s.host.empty() && s.host.back() == '.')
      s.host.pop_back();
    s.address = a->second + ":" + std::to_string(srv->second.second ? srv->second.second : 445);
    // One server may announce itself more than once (an interface each).
    const bool known = std::any_of(out.begin(), out.end(),
                                   [&](const Server& o) { return o.host == s.host; });
    if (!known) {
      NoteServer(s.address, s.host);
      out.push_back(std::move(s));
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// URIs
// ---------------------------------------------------------------------------

bool ParseUri(const std::string& uri, Uri& out) {
  const size_t scheme = std::strlen(kScheme);
  if (uri.compare(0, scheme, kScheme) != 0)
    return false;
  const size_t server_end = uri.find('/', scheme);
  if (server_end == std::string::npos || server_end == scheme)
    return false;
  const size_t share_end = uri.find('/', server_end + 1);
  out.server = uri.substr(scheme, server_end - scheme);
  out.share = uri.substr(server_end + 1, share_end == std::string::npos
                                           ? std::string::npos
                                           : share_end - server_end - 1);
  out.path = share_end == std::string::npos ? "/" : uri.substr(share_end);
  return !out.share.empty();
}

std::string MakeUri(const std::string& server, const std::string& share, const std::string& path) {
  return std::string(kScheme) + server + "/" + share +
         (path.empty() || path[0] != '/' ? "/" : "") + path;
}

// ---------------------------------------------------------------------------
// Shares
// ---------------------------------------------------------------------------

namespace {

struct EnumState {
  bool done = false;
  int status = 0;
  std::vector<std::string>* out = nullptr;
};

void OnShares(smb2_context* ctx, int status, void* data, void* cookie) {
  EnumState* state = static_cast<EnumState*>(cookie);
  state->done = true;
  state->status = status;
  if (status != 0 || !data)
    return;
  auto* rep = static_cast<srvsvc_NetrShareEnum_rep*>(data);
  const srvsvc_SHARE_INFO_1_CONTAINER& list = rep->ses.ShareInfo.Level1;
  for (uint32_t i = 0; list.Buffer && i < list.EntriesRead; i++) {
    const srvsvc_SHARE_INFO_1& info = list.Buffer->share_info_1[i];
    const char* name = info.netname.utf8;
    if (!name || !*name)
      continue;
    // The type's low byte: 0 is a disk; printers, devices and IPC$ are
    // not for browsing, and neither are hidden shares (ADMIN$, C$).
    if ((info.type & 0xff) != 0 || (info.type & SHARE_TYPE_HIDDEN) ||
        name[std::strlen(name) - 1] == '$')
      continue;
    state->out->push_back(name);
  }
  smb2_free_data(ctx, rep);
}

} // namespace

bool ListShares(const std::string& server, std::vector<std::string>& out, std::string& error) {
  smb2_context* ctx = SignIn(server, "IPC$", error);
  if (!ctx)
    return false;

  EnumState state;
  state.out = &out;
  if (smb2_share_enum_async(ctx, SHARE_INFO_1, OnShares, &state) != 0) {
    error = ErrorOf(ctx, "cannot list the shares of " + server);
    smb2_destroy_context(ctx);
    return false;
  }
  // 6.2 has only the asynchronous call: serve the context until it is
  // answered, giving up when the request is or the server is silent.
  const auto deadline =
    std::chrono::steady_clock::now() + std::chrono::seconds(kTimeoutSeconds);
  while (!state.done) {
    if (net::Cancelled() || std::chrono::steady_clock::now() >= deadline) {
      error = net::Cancelled() ? net::kCancelledError : "the server did not answer";
      smb2_destroy_context(ctx);
      return false;
    }
    pollfd pfd = {};
    pfd.fd = smb2_get_fd(ctx);
    pfd.events = (short)smb2_which_events(ctx);
    if (::poll(&pfd, 1, 250) < 0) {
      error = "poll failed";
      smb2_destroy_context(ctx);
      return false;
    }
    if (pfd.revents && smb2_service(ctx, pfd.revents) < 0) {
      error = ErrorOf(ctx, "cannot list the shares of " + server);
      smb2_destroy_context(ctx);
      return false;
    }
  }
  if (state.status != 0)
    error = ErrorOf(ctx, "cannot list the shares of " + server);
  smb2_disconnect_share(ctx);
  smb2_destroy_context(ctx);
  return state.status == 0;
}

// ---------------------------------------------------------------------------
// Client
// ---------------------------------------------------------------------------

struct Client::Impl {
  smb2_context* ctx = nullptr;
  smb2fh* file = nullptr;
  int64_t size = 0;
  size_t max_read = kReadChunk;
};

Client::Client() : impl_(new Impl) {}

Client::~Client() {
  CloseFile();
  if (impl_->ctx) {
    smb2_disconnect_share(impl_->ctx);
    smb2_destroy_context(impl_->ctx);
  }
}

bool Client::Connect(const std::string& server, const std::string& share, std::string& error) {
  impl_->ctx = SignIn(server, share, error);
  if (!impl_->ctx)
    return false;
  const uint32_t max_read = smb2_get_max_read_size(impl_->ctx);
  if (max_read > 0)
    impl_->max_read = std::min<size_t>(max_read, kReadChunk);
  return true;
}

bool Client::List(const std::string& path, std::vector<DirEntry>& out, std::string& error) {
  smb2dir* dir = smb2_opendir(impl_->ctx, ForServer(path).c_str());
  if (!dir) {
    error = ErrorOf(impl_->ctx, "cannot open " + path);
    return false;
  }
  while (smb2dirent* ent = smb2_readdir(impl_->ctx, dir)) {
    if (!ent->name || !std::strcmp(ent->name, ".") || !std::strcmp(ent->name, ".."))
      continue;
    if (ent->st.smb2_type == SMB2_TYPE_LINK)
      continue; // nothing here follows links
    DirEntry e;
    e.name = ent->name;
    e.folder = ent->st.smb2_type == SMB2_TYPE_DIRECTORY;
    e.size = e.folder ? -1 : (int64_t)ent->st.smb2_size;
    e.mtime = (int64_t)ent->st.smb2_mtime;
    out.push_back(std::move(e));
    if (net::Cancelled()) {
      smb2_closedir(impl_->ctx, dir);
      error = net::kCancelledError;
      return false;
    }
  }
  smb2_closedir(impl_->ctx, dir);
  return true;
}

bool Client::OpenFile(const std::string& path, std::string& error) {
  CloseFile();
  smb2_stat_64 st = {};
  if (smb2_stat(impl_->ctx, ForServer(path).c_str(), &st) < 0) {
    error = ErrorOf(impl_->ctx, "cannot find " + path);
    return false;
  }
  if (st.smb2_type != SMB2_TYPE_FILE) {
    error = path + " is not a file";
    return false;
  }
  impl_->file = smb2_open(impl_->ctx, ForServer(path).c_str(), O_RDONLY);
  if (!impl_->file) {
    error = ErrorOf(impl_->ctx, "cannot open " + path);
    return false;
  }
  impl_->size = (int64_t)st.smb2_size;
  return true;
}

int64_t Client::FileSize() const {
  return impl_->size;
}

size_t Client::MaxRead() const {
  return impl_->max_read;
}

int64_t Client::Read(uint64_t offset, void* buf, size_t count, std::string& error) {
  if (!impl_->file)
    return -1;
  count = std::min(count, impl_->max_read);
  const int n = smb2_pread(impl_->ctx, impl_->file, (uint8_t*)buf, (uint32_t)count, offset);
  if (n < 0) {
    error = ErrorOf(impl_->ctx, "read failed");
    return -1;
  }
  return n;
}

void Client::CloseFile() {
  if (impl_ && impl_->file) {
    smb2_close(impl_->ctx, impl_->file);
    impl_->file = nullptr;
  }
}

// ---------------------------------------------------------------------------
// Whole files
// ---------------------------------------------------------------------------

namespace {

// A folder of pictures is a file each, so a thread keeps its connection to
// the share it read from last: one sign-in for the folder, not one a cover.
// (Not across a change of credentials: see g_credentials_generation.)
struct Cached {
  std::string key;
  std::unique_ptr<Client> client;
};

bool ReadOnce(Client& client, const Uri& parts, size_t max_bytes, std::string& body,
              std::string& error) {
  if (!client.OpenFile(parts.path, error))
    return false;
  if (client.FileSize() < 0 || (uint64_t)client.FileSize() > max_bytes) {
    client.CloseFile();
    error = "file too large";
    return false;
  }
  body.assign((size_t)client.FileSize(), '\0');
  size_t have = 0;
  while (have < body.size()) {
    if (net::Cancelled()) {
      client.CloseFile();
      error = net::kCancelledError;
      return false;
    }
    const int64_t n = client.Read(have, &body[have], body.size() - have, error);
    if (n < 0)
      return false;
    if (n == 0)
      break;
    have += (size_t)n;
  }
  body.resize(have);
  client.CloseFile();
  return true;
}

} // namespace

bool ReadFile(const std::string& uri, size_t max_bytes, std::string& body, std::string& error) {
  Uri parts;
  if (!ParseUri(uri, parts)) {
    error = "not an SMB address";
    return false;
  }
  thread_local Cached cached;
  const std::string key = Lower(parts.server) + "/" + Lower(parts.share) + "#" +
                          std::to_string(g_credentials_generation.load());

  // The kept connection first; if it has gone stale (the server closed it
  // while the thread was idle), once more on a new one.
  for (int attempt = 0; attempt < 2; attempt++) {
    const bool reused = cached.client && cached.key == key;
    if (!reused) {
      cached.client.reset();
      auto fresh = std::make_unique<Client>();
      if (!fresh->Connect(parts.server, parts.share, error))
        return false;
      cached.client = std::move(fresh);
      cached.key = key;
    }
    if (ReadOnce(*cached.client, parts, max_bytes, body, error))
      return true;
    if (error == "file too large")
      return false; // the connection is fine
    cached.client.reset();
    if (!reused || error == net::kCancelledError)
      return false;
  }
  return false;
}

// ---------------------------------------------------------------------------
// mpv
// ---------------------------------------------------------------------------

namespace {

// One open file, as libmpv sees it. mpv reads from its demuxer thread and
// may call cancel() from another, so that is all that crosses threads.
struct MpvFile {
  Client client;
  uint64_t pos = 0;
  int64_t size = 0;
  std::vector<char> chunk; // read ahead, from 'chunk_at'
  uint64_t chunk_at = 0;
  size_t chunk_len = 0;
  std::atomic<bool> cancelled{false};
};

int64_t MpvRead(void* cookie, char* buf, uint64_t nbytes) {
  MpvFile* f = static_cast<MpvFile*>(cookie);
  if (f->cancelled.load())
    return -1;
  if (nbytes == 0 || f->pos >= (uint64_t)f->size)
    return 0;
  if (f->pos < f->chunk_at || f->pos >= f->chunk_at + f->chunk_len) {
    const size_t want = (size_t)std::min<uint64_t>(f->chunk.size(), (uint64_t)f->size - f->pos);
    std::string error;
    const int64_t n = f->client.Read(f->pos, f->chunk.data(), want, error);
    if (n < 0) {
      std::fprintf(stderr, "smb: %s\n", error.c_str());
      return -1;
    }
    if (n == 0)
      return 0;
    f->chunk_at = f->pos;
    f->chunk_len = (size_t)n;
  }
  const size_t offset = (size_t)(f->pos - f->chunk_at);
  const size_t n = (size_t)std::min<uint64_t>(nbytes, f->chunk_len - offset);
  std::memcpy(buf, f->chunk.data() + offset, n);
  f->pos += n;
  return (int64_t)n;
}

int64_t MpvSeek(void* cookie, int64_t offset) {
  MpvFile* f = static_cast<MpvFile*>(cookie);
  if (offset < 0 || offset > f->size)
    return MPV_ERROR_GENERIC;
  f->pos = (uint64_t)offset;
  return offset;
}

int64_t MpvSize(void* cookie) {
  return static_cast<MpvFile*>(cookie)->size;
}

void MpvClose(void* cookie) {
  delete static_cast<MpvFile*>(cookie);
}

void MpvCancel(void* cookie) {
  static_cast<MpvFile*>(cookie)->cancelled.store(true);
}

int MpvOpen(void* /*user_data*/, char* uri, mpv_stream_cb_info* info) {
  Uri parts;
  if (!ParseUri(uri, parts))
    return MPV_ERROR_LOADING_FAILED;
  auto file = std::make_unique<MpvFile>();
  std::string error;
  if (!file->client.Connect(parts.server, parts.share, error) ||
      !file->client.OpenFile(parts.path, error)) {
    std::fprintf(stderr, "smb: %s\n", error.c_str());
    return MPV_ERROR_LOADING_FAILED;
  }
  file->size = file->client.FileSize();
  file->chunk.resize(file->client.MaxRead());
  info->cookie = file.release();
  info->read_fn = MpvRead;
  info->seek_fn = MpvSeek;
  info->size_fn = MpvSize;
  info->close_fn = MpvClose;
  info->cancel_fn = MpvCancel;
  return 0;
}

} // namespace

bool AddMpvProtocol(mpv_handle* mpv) {
  return mpv_stream_cb_add_ro(mpv, "smb2", nullptr, MpvOpen) >= 0;
}

} // namespace smb
