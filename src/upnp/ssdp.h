// SPDX-License-Identifier: GPL-3.0-or-later
//
// SSDP discovery: multicasts an M-SEARCH for MediaServer devices and
// collects the unicast responses. Blocking; run it on a worker thread.
#ifndef UPNP_SSDP_H
#define UPNP_SSDP_H

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace upnp {

struct SsdpResult {
  std::string location; // URL of the device description document
  std::string usn;      // unique service name, used for de-duplication
};

// Sends an M-SEARCH for urn:schemas-upnp-org:device:MediaServer:1 on every
// usable IPv4 interface and gathers responses for roughly 'wait_ms'.
// Results are de-duplicated by USN (falling back to LOCATION). An empty
// vector with an empty 'error' simply means nobody answered.
std::vector<SsdpResult> SsdpSearch(int wait_ms, std::string& error);

// Listens for the NOTIFY messages media servers multicast when they come
// up (ssdp:alive) and go (ssdp:byebye), so that one started after the
// search is found without a refresh. 'changed' is called on the listener's
// own thread for every server that came or went (its device USN, the UDN:
// "uuid:..."); a server repeating its alive is not news, but the first
// alive heard of each is, known already or not.
class SsdpListener {
public:
  using Changed = std::function<void(const std::string& usn, bool alive)>;
  SsdpListener() = default;
  ~SsdpListener() { Stop(); }
  SsdpListener(const SsdpListener&) = delete;
  SsdpListener& operator=(const SsdpListener&) = delete;

  // False when port 1900 cannot be listened on (then there is only the
  // search).
  bool Start(Changed changed);
  void Stop();

private:
  void Main();

  Changed changed_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  int fd_ = -1;
  int wake_[2] = {-1, -1}; // a pipe, to end the wait in Stop()
};

} // namespace upnp

#endif
