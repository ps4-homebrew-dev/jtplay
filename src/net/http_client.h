// SPDX-License-Identifier: GPL-3.0-or-later
//
// A blocking HTTP client on libcurl: https, redirects, content encodings and
// CA-bundle discovery in one place. Used by the plugins' 'http' global and the
// artwork cache, and under upnp/http.h for SOAP on the LAN.
//
// A request gives up early when its work is cancelled (net/cancel.h); Perform()
// then fails with net::kCancelledError.
//
// Not thread safe: one instance per thread, or guarded by a mutex. Requests
// block, so callers are worker threads.
#ifndef NET_HTTP_CLIENT_H
#define NET_HTTP_CLIENT_H

#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <curl/curl.h>

namespace net {

class HttpClient {
public:
  struct Request {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    bool has_body = false;
    bool follow_redirects = true;

    // Gives up when no data has moved for this long. Not a cap on the whole
    // transfer: a slow link may take as long as it needs while bytes arrive.
    long stall_timeout_ms = 30000;
    // Optional hard limit on the whole request, 0 = none.
    long deadline_ms = 0;

    // The body lives outside any managed heap, so each caller states how much
    // it will hold. Exceeding it aborts with an error, unless 'truncate' is
    // set: then the first max_bytes are the body and Response::truncated says
    // so.
    size_t max_bytes = 8u << 20;
    bool truncate = false;
  };

  struct Response {
    long status = 0;
    std::string url;                            // after redirects
    std::map<std::string, std::string> headers; // keys lower-cased
    std::string body;
    bool truncated = false;                     // cut at Request::max_bytes
  };

  HttpClient();
  ~HttpClient();

  HttpClient(const HttpClient&) = delete;
  HttpClient& operator=(const HttpClient&) = delete;

  // False only on transport errors (DNS, TLS, stall, ...); HTTP error statuses
  // are a successful request with res.status set.
  bool Perform(const Request& req, Response& res, std::string& error);

  // The outcome of one of several requests, as Perform() would give it.
  struct Result {
    bool ok = false;
    Response response;
    std::string error;
  };

  // Performs 'requests' concurrently (a bounded number at a time) and returns
  // results in order. A failure doesn't stop the others. Blocks until all are
  // finished or cancelled.
  std::vector<Result> PerformAll(const std::vector<Request>& requests);

private:
  struct Transfer;
  static void Setup(CURL* curl, const Request& req, Transfer& transfer, Response& res);
  static bool Finish(CURL* curl, CURLcode code, const Request& req, Transfer& transfer,
                     Response& res, std::string& error, bool* dates);
  // One try. 'dates', if given, is set when it failed only because the
  // certificate's dates didn't fit the console's clock.
  bool PerformOnce(const Request& req, Response& res, std::string& error, bool* dates);
  // Sets net/clock.h's skew from the server's Date header. Returns whether it
  // changed.
  bool LearnServerTime(const std::string& url);

  CURL* curl_ = nullptr;
  CURLM* multi_ = nullptr; // made by the first PerformAll()
};

// Headers sent with requests for URLs starting with a prefix: what a plugin
// declares for its artwork, e.g. for an image server that wants its own site as
// Referer. The prefix must name a site ("https://host/..."); a later rule for
// the same prefix replaces the earlier, an empty list removes it. Thread safe.
using HeaderList = std::vector<std::pair<std::string, std::string>>;
void SetPrefixHeaders(const std::string& prefix, HeaderList headers);
// The headers of every rule whose prefix 'url' starts with.
HeaderList PrefixHeaders(const std::string& url);

} // namespace net

#endif
