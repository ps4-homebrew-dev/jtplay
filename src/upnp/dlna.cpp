// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <tinyxml2.h>

#include "dlna.h"
#include "http.h"

using tinyxml2::XMLDocument;
using tinyxml2::XMLElement;

namespace upnp {

namespace {

// UPnP documents come with XML namespaces; matching on the local part of
// the element name ("service" for "u:service") keeps this independent of
// whatever prefixes a given server chose.
bool NameIs(const XMLElement* e, const char* local) {
  const char* name = e->Name();
  if (!name)
    return false;
  const char* colon = std::strchr(name, ':');
  return std::strcmp(colon ? colon + 1 : name, local) == 0;
}

const XMLElement* FirstChildLocal(const XMLElement* parent, const char* local) {
  if (!parent)
    return nullptr;
  for (const XMLElement* e = parent->FirstChildElement(); e; e = e->NextSiblingElement())
    if (NameIs(e, local))
      return e;
  return nullptr;
}

std::string ChildText(const XMLElement* parent, const char* local) {
  const XMLElement* e = FirstChildLocal(parent, local);
  const char* t = e ? e->GetText() : nullptr;
  return t ? t : "";
}

// Depth-first search for the <device> whose <deviceType> is a MediaServer.
// Some servers nest it inside an embedded <deviceList>.
const XMLElement* FindMediaServerDevice(const XMLElement* device) {
  if (!device)
    return nullptr;
  const std::string type = ChildText(device, "deviceType");
  if (type.find(":device:MediaServer:") != std::string::npos)
    return device;

  if (const XMLElement* list = FirstChildLocal(device, "deviceList"))
    for (const XMLElement* sub = list->FirstChildElement(); sub; sub = sub->NextSiblingElement())
      if (NameIs(sub, "device"))
        if (const XMLElement* found = FindMediaServerDevice(sub))
          return found;
  return nullptr;
}

std::string XmlEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    case '\'': out += "&apos;"; break;
    default: out += c; break;
    }
  }
  return out;
}

// "H+:MM:SS[.F+]" (UPnP AV, res@duration) -> whole seconds; 0 if malformed.
int64_t ParseDuration(const char* s) {
  int64_t h = 0, m = 0, sec = 0;
  if (std::sscanf(s, "%" SCNd64 ":%" SCNd64 ":%" SCNd64, &h, &m, &sec) != 3)
    return 0;
  if (h < 0 || m < 0 || m > 59 || sec < 0 || sec > 59)
    return 0;
  return h * 3600 + m * 60 + sec;
}

// Picks the resource to hand to the player. Everything DLNA streams over
// plain HTTP announces "http-get" protocolInfo; among those, the first one
// wins (servers list the original file first and transcodes after it).
void PickResource(const XMLElement* obj, DidlObject& out) {
  const XMLElement* chosen = nullptr;
  const XMLElement* fallback = nullptr;
  for (const XMLElement* res = obj->FirstChildElement(); res; res = res->NextSiblingElement()) {
    if (!NameIs(res, "res"))
      continue;
    const char* url = res->GetText();
    if (!url || !*url)
      continue;
    const char* pi = res->Attribute("protocolInfo");
    // Servers attach downscaled preview images to videos and music as
    // extra <res> entries (DLNA.ORG_PN=JPEG_TN and friends). Remember
    // the first one as the thumbnail and keep it out of the playable
    // resource selection.
    if (pi && std::strstr(pi, ":image/") && !out.IsImage()) {
      if (out.thumb.empty())
        out.thumb = url;
      continue;
    }
    if (!fallback)
      fallback = res;
    // First http-get resource wins, but keep scanning: thumbnail
    // entries are usually listed after the playable one.
    if (!chosen && pi && std::strncmp(pi, "http-get", 8) == 0)
      chosen = res;
  }
  if (!chosen)
    chosen = fallback;
  if (!chosen)
    return;

  out.res_url = chosen->GetText();
  out.res_size = chosen->Int64Attribute("size", -1);
  if (const char* d = chosen->Attribute("duration"))
    out.res_duration = ParseDuration(d);
}

DidlObject ParseObject(const XMLElement* e, bool container, const std::string& base_url) {
  DidlObject o;
  o.container = container;
  if (const char* id = e->Attribute("id"))
    o.id = id;

  o.title = ChildText(e, "title");      // dc:title
  o.upnp_class = ChildText(e, "class"); // upnp:class
  o.artist = ChildText(e, "artist");    // upnp:artist
  if (o.artist.empty())
    o.artist = ChildText(e, "creator"); // dc:creator
  o.album = ChildText(e, "album");
  o.genre = ChildText(e, "genre");
  o.date = ChildText(e, "date");
  const std::string art = ChildText(e, "albumArtURI");
  if (!art.empty())
    o.album_art = ResolveUrl(base_url, art);

  if (!container) {
    PickResource(e, o);
    if (!o.res_url.empty())
      o.res_url = ResolveUrl(base_url, o.res_url);
    if (!o.thumb.empty())
      o.thumb = ResolveUrl(base_url, o.thumb);
  }
  return o;
}

// One ContentDirectory SOAP action: 'args' are its arguments, already XML.
// On success 'response' is the <ActionResponse> element inside 'envelope'.
bool Soap(const MediaServer& server, const char* action, const std::string& args,
          XMLDocument& envelope, const XMLElement*& response, std::string& error) {
  const std::string body =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\""
      " s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
      "<s:Body>"
      "<u:" + std::string(action) +
      " xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">" + args +
      "</u:" + action + ">"
      "</s:Body>"
      "</s:Envelope>";

  const Headers headers = {
      {"Content-Type", "text/xml; charset=\"utf-8\""},
      {"SOAPACTION",
       "\"urn:schemas-upnp-org:service:ContentDirectory:1#" + std::string(action) + "\""},
  };

  HttpResponse resp;
  if (!HttpRequest("POST", server.control_url, headers, body, resp, error))
    return false;
  if (resp.status != 200) {
    error = "the server rejected the " + std::string(action) + " request (HTTP " +
            std::to_string(resp.status) + ")";
    return false;
  }

  if (envelope.Parse(resp.body.c_str(), resp.body.size()) != tinyxml2::XML_SUCCESS) {
    error = "the server sent a malformed SOAP response";
    return false;
  }

  // Envelope -> Body -> <action>Response -> { Result, TotalMatches, ... }
  const XMLElement* env = envelope.RootElement();
  const XMLElement* soap_body = FirstChildLocal(env, "Body");
  response = FirstChildLocal(soap_body, (std::string(action) + "Response").c_str());
  if (!response) {
    error = "the server sent an unexpected SOAP response";
    return false;
  }
  return true;
}

// The page of a Browse or Search response: appends its objects to 'out'
// and reports how many the page carried plus the server's TotalMatches.
bool ParsePage(const MediaServer& server, const XMLElement* response, BrowseResult& out,
               uint32_t* returned, std::string& error) {
  const std::string didl_xml = ChildText(response, "Result");
  out.total_matches =
      (uint32_t)std::strtoul(ChildText(response, "TotalMatches").c_str(), nullptr, 10);
  const uint32_t number_returned =
      (uint32_t)std::strtoul(ChildText(response, "NumberReturned").c_str(), nullptr, 10);

  // The Result payload is DIDL-Lite XML that arrived entity-escaped inside
  // the envelope; tinyxml2 already unescaped it when reading the text.
  XMLDocument didl;
  if (didl.Parse(didl_xml.c_str(), didl_xml.size()) != tinyxml2::XML_SUCCESS ||
      !didl.RootElement()) {
    error = "the server sent malformed DIDL-Lite";
    return false;
  }

  // A relative URL in the listing is relative to the server's base, as
  // every other URL of its description is; not to the control URL, which
  // may sit in another directory. (DescribeServer always sets a base; a
  // MediaServer filled in some other way falls back on the control URL.)
  const std::string& base = server.base_url.empty() ? server.control_url : server.base_url;
  uint32_t parsed = 0;
  for (const XMLElement* e = didl.RootElement()->FirstChildElement(); e;
       e = e->NextSiblingElement()) {
    if (NameIs(e, "container"))
      out.objects.push_back(ParseObject(e, true, base));
    else if (NameIs(e, "item"))
      out.objects.push_back(ParseObject(e, false, base));
    else
      continue;
    parsed++;
  }

  // Trust the larger of the two; some servers report NumberReturned=0
  // while still returning objects.
  *returned = std::max(parsed, number_returned);
  return true;
}

// One Browse SOAP round trip; appends the page to 'out' and reports how
// many objects the page carried plus the server's TotalMatches. 'flag' is
// BrowseDirectChildren (a folder's listing) or BrowseMetadata (the object
// itself, which the spec wants asked for with start = count = 0).
bool BrowsePage(const MediaServer& server, const std::string& object_id, const char* flag,
                uint32_t start, uint32_t count, BrowseResult& out, uint32_t* returned,
                std::string& error) {
  const std::string args =
      "<ObjectID>" + XmlEscape(object_id) + "</ObjectID>"
      "<BrowseFlag>" + std::string(flag) + "</BrowseFlag>"
      "<Filter>*</Filter>"
      "<StartingIndex>" + std::to_string(start) + "</StartingIndex>"
      "<RequestedCount>" + std::to_string(count) + "</RequestedCount>"
      "<SortCriteria></SortCriteria>";
  XMLDocument envelope;
  const XMLElement* response = nullptr;
  return Soap(server, "Browse", args, envelope, response, error) &&
         ParsePage(server, response, out, returned, error);
}

// Pages of a listing (Browse or Search, as 'page' does one) from 'start'
// on, until there are none left or 'max_objects' are in. A page that fails
// after the first leaves 'next' at the object it was to start with, so
// asking again carries on from there; 'next' is 0 when it is all in.
template <typename Page>
bool Collect(Page page, uint32_t start, size_t max_objects, BrowseResult& out,
             uint32_t& next, std::string& error) {
  out = {};
  next = 0;
  const uint32_t first = start;
  for (;;) {
    uint32_t returned = 0;
    if (!page(start, out, returned, error)) {
      if (start == first)
        return false;
      next = start; // keep what is in; the rest is asked for again later
      return true;
    }
    if (returned == 0)
      break;
    start += returned;
    if (out.total_matches > 0 && start >= out.total_matches)
      break;
    if (out.objects.size() >= max_objects) {
      next = start;
      break;
    }
  }
  error.clear();
  return true;
}

// For a search criteria string: a double quote and a backslash in what is
// looked for are escaped (UPnP ContentDirectory, 2.5.5).
std::string CriteriaQuote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\')
      out += '\\';
    out += c;
  }
  return out + "\"";
}

bool HasCap(const std::string& caps, const char* property) {
  if (caps == "*")
    return true;
  size_t at = 0;
  while (at <= caps.size()) {
    const size_t end = std::min(caps.find(',', at), caps.size());
    std::string item = caps.substr(at, end - at);
    const size_t f = item.find_first_not_of(" \t");
    const size_t l = item.find_last_not_of(" \t");
    if (f != std::string::npos && item.substr(f, l - f + 1) == property)
      return true;
    at = end + 1;
  }
  return false;
}

} // namespace

bool DescribeServer(const std::string& location, MediaServer& out, std::string& error) {
  HttpResponse resp;
  if (!HttpGet(location, resp, error))
    return false;
  if (resp.status != 200) {
    error = "device description request failed (HTTP " + std::to_string(resp.status) + ")";
    return false;
  }

  XMLDocument doc;
  if (doc.Parse(resp.body.c_str(), resp.body.size()) != tinyxml2::XML_SUCCESS) {
    error = "malformed device description";
    return false;
  }

  const XMLElement* root = doc.RootElement();
  if (!root) {
    error = "empty device description";
    return false;
  }

  // Old (UPnP 1.0) descriptions may carry a URLBase that relative URLs
  // resolve against; without one, the description's own URL is the base.
  std::string base = ChildText(root, "URLBase");
  if (base.empty())
    base = location;

  const XMLElement* device = FindMediaServerDevice(FirstChildLocal(root, "device"));
  if (!device) {
    error = "not a media server";
    return false;
  }

  out = {};
  out.location = location;
  out.base_url = base;
  out.friendly_name = ChildText(device, "friendlyName");
  out.udn = ChildText(device, "UDN");
  const std::string manufacturer = ChildText(device, "manufacturer");
  const std::string model = ChildText(device, "modelName");
  out.model =
      manufacturer.empty() ? model : (model.empty() ? manufacturer : manufacturer + " " + model);
  if (out.friendly_name.empty())
    out.friendly_name = out.model.empty() ? "Media server" : out.model;

  // The device's own icons (UPnP device description, <iconList>): the
  // picture the server wants to be known by. Take the biggest raster one,
  // PNG preferred over JPEG on a tie; the UI can draw neither an SVG nor an
  // .ico, so those are skipped rather than handed to the artwork cache.
  if (const XMLElement* icons = FirstChildLocal(device, "iconList")) {
    long best = -1;
    for (const XMLElement* icon = icons->FirstChildElement(); icon;
         icon = icon->NextSiblingElement()) {
      if (!NameIs(icon, "icon"))
        continue;
      const std::string url = ChildText(icon, "url");
      if (url.empty())
        continue;
      const std::string mime = ChildText(icon, "mimetype");
      const bool png = mime == "image/png";
      if (!png && mime != "image/jpeg" && mime != "image/gif")
        continue;
      const int w = std::atoi(ChildText(icon, "width").c_str());
      const int h = std::atoi(ChildText(icon, "height").c_str());
      const long score = static_cast<long>(w) * h * 10 + (png ? 1 : 0);
      if (score <= best)
        continue;
      best = score;
      out.icon_url = ResolveUrl(base, url);
    }
  }

  const XMLElement* services = FirstChildLocal(device, "serviceList");
  if (services) {
    for (const XMLElement* svc = services->FirstChildElement(); svc;
         svc = svc->NextSiblingElement()) {
      if (!NameIs(svc, "service"))
        continue;
      const std::string type = ChildText(svc, "serviceType");
      if (type.find(":service:ContentDirectory:") == std::string::npos)
        continue;
      const std::string control = ChildText(svc, "controlURL");
      if (!control.empty()) {
        out.control_url = ResolveUrl(base, control);
        break;
      }
    }
  }

  if (out.control_url.empty()) {
    error = "the server does not expose a content directory";
    return false;
  }
  return true;
}

bool Browse(const MediaServer& server, const std::string& object_id, BrowseResult& out,
            std::string& error, size_t max_objects) {
  uint32_t next = 0;
  return BrowseFrom(server, object_id, 0, out, next, error, max_objects);
}

bool BrowseFrom(const MediaServer& server, const std::string& object_id, uint32_t start,
                BrowseResult& out, uint32_t& next, std::string& error, size_t max_objects) {
  auto page = [&](uint32_t at, BrowseResult& into, uint32_t& returned, std::string& e) {
    return BrowsePage(server, object_id, "BrowseDirectChildren", at, 200, into, &returned, e);
  };
  return Collect(page, start, max_objects, out, next, error);
}

bool SearchCapabilities(const MediaServer& server, std::string& caps, std::string& error) {
  XMLDocument envelope;
  const XMLElement* response = nullptr;
  if (!Soap(server, "GetSearchCapabilities", std::string(), envelope, response, error))
    return false;
  caps = ChildText(response, "SearchCaps");
  return true;
}

bool CanSearchTitles(const MediaServer& server) {
  return HasCap(server.search_caps, "dc:title");
}

bool Search(const MediaServer& server, const std::string& container_id,
            const std::string& query, uint32_t start, BrowseResult& out, uint32_t& next,
            std::string& error, size_t max_objects) {
  // Every word, in any of the fields the server can look in: "miles kind"
  // finds Kind of Blue by Miles Davis.
  std::vector<const char*> fields = {"dc:title"};
  for (const char* f : {"upnp:artist", "dc:creator", "upnp:album", "upnp:genre"})
    if (HasCap(server.search_caps, f))
      fields.push_back(f);
  std::string criteria;
  size_t at = 0;
  while (at < query.size()) {
    const size_t begin = query.find_first_not_of(" \t", at);
    if (begin == std::string::npos)
      break;
    const size_t end = std::min(query.find_first_of(" \t", begin), query.size());
    const std::string word = CriteriaQuote(query.substr(begin, end - begin));
    std::string any;
    for (const char* f : fields)
      any += (any.empty() ? "" : " or ") + std::string(f) + " contains " + word;
    criteria += (criteria.empty() ? "(" : " and (") + any + ")";
    at = end;
  }
  if (criteria.empty()) {
    out = {};
    next = 0;
    return true;
  }
  auto page = [&](uint32_t from, BrowseResult& into, uint32_t& returned, std::string& e) {
    const std::string args =
        "<ContainerID>" + XmlEscape(container_id) + "</ContainerID>"
        "<SearchCriteria>" + XmlEscape(criteria) + "</SearchCriteria>"
        "<Filter>*</Filter>"
        "<StartingIndex>" + std::to_string(from) + "</StartingIndex>"
        "<RequestedCount>200</RequestedCount>"
        "<SortCriteria></SortCriteria>";
    XMLDocument envelope;
    const XMLElement* response = nullptr;
    return Soap(server, "Search", args, envelope, response, e) &&
           ParsePage(server, response, into, &returned, e);
  };
  return Collect(page, start, max_objects, out, next, error);
}

bool BrowseMetadata(const MediaServer& server, const std::string& object_id, DidlObject& out,
                    std::string& error) {
  BrowseResult result;
  uint32_t returned = 0;
  if (!BrowsePage(server, object_id, "BrowseMetadata", 0, 0, result, &returned, error))
    return false;
  if (result.objects.empty()) {
    error = "the server no longer has that item";
    return false;
  }
  out = std::move(result.objects.front());
  return true;
}

} // namespace upnp
