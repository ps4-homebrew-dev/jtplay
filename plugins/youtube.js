// SPDX-License-Identifier: GPL-3.0-or-later
//
// YouTube, through the private API its own apps use ("InnerTube"): search,
// channels and playlists, as the web site lists them, and playback as HLS
// from one of the apps that needs neither a PO token nor the web player's
// JavaScript challenges (as yt-dlp does without a JavaScript runtime).
//
// No account: what YouTube shows a stranger. The root folder is the searches
// made lately; channels and playlists go to Favorites like any folder.
//
// This is the most fragile plugin there is. YouTube changes its API and its
// defences every few months; the client names and versions below are
// yt-dlp's (yt_dlp/extractor/youtube/_base.py, 2026-11-24), and when
// playback stops working, those are what to compare first.

const API = "https://www.youtube.com/youtubei/v1/";
const WEB_VERSION = "2.20261019.01.00";
const UA_WEB = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 " +
               "(KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36";
const MAX_HISTORY = 30;
const LISTING_SECS = 300;

// The apps whose streams play without a PO token or the web player's
// JavaScript. ios_producer has only H.264 and AAC, up to 1080p: what a
// console decodes in software. visionos has everything up to 4K, in VP9
// and AV1 too. android is a last resort with one file of 360p.
const PLAYERS = {
  ios_producer: { id: 92, client: {
      clientName: "IOS_PRODUCER", clientVersion: "0.147.945",
      deviceMake: "Apple", deviceModel: "iPhone16,2",
      userAgent: "com.google.ios.youtubeproducer/0.147.945 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)",
      osName: "iPhone", osVersion: "18.3.2.22D82" } },
  visionos: { id: 101, client: {
      clientName: "VISIONOS", clientVersion: "1.02",
      deviceMake: "Apple", deviceModel: "RealityDevice17,1",
      userAgent: "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 " +
                 "(KHTML, like Gecko) Version/26.0 Safari/605.1.15",
      osName: "visionOS", osVersion: "26.5.23O471" } },
  android: { id: 3, client: {
      clientName: "ANDROID", clientVersion: "21.26.364", androidSdkVersion: 30,
      userAgent: "com.google.android.youtube/21.26.364 (Linux; U; Android 11) gzip",
      osName: "Android", osVersion: "11" } },
};

// The tabs of a channel worth a folder, by the name inside their params
// (the titles are in the language asked for).
const TAB_KINDS = ["videos", "streams", "shorts", "playlists", "podcasts"];
// Asks a channel for its Videos tab, which also lists the others.
const VIDEOS_TAB = "EgZ2aWRlb3PyBgQKAjoA";

// ---------------------------------------------------------------------------
// Requests
// ---------------------------------------------------------------------------

function language() {
  const [hl, gl] = (settings.get("language") || "en-US").split("-");
  return { hl, gl };
}

// The visitor id YouTube hands a first-time visitor. Requests without one
// are the likeliest to be asked to sign in "to confirm you're not a bot".
// sw.js_data is a few kilobytes; the watch page, where it is too, a
// megabyte and a half.
function visitorData() {
  return util.memo("visitor", 6 * 3600, () => {
    const res = http.get("https://www.youtube.com/sw.js_data", {
      headers: { "User-Agent": UA_WEB, Origin: "https://www.youtube.com",
                 Referer: "https://www.youtube.com", Cookie: "SOCS=CAI" },
    });
    if (!res.ok)
      return "";
    try {
      const data = JSON.parse(res.body.replace(/^\)\]\}'\s*/, ""));
      const id = data[0][2][0][0][13];
      if (typeof id === "string" && id)
        return id;
    } catch (e) { /* the place moved: look for its shape instead */ }
    const m = /"(Cg[A-Za-z0-9_\-%]{20,})"/.exec(res.body);
    return m ? m[1] : "";
  });
}

function headers(id, client, visitor) {
  const h = {
    "Content-Type": "application/json",
    "User-Agent": client.userAgent || UA_WEB,
    "X-YouTube-Client-Name": String(id),
    "X-YouTube-Client-Version": client.clientVersion,
    Origin: "https://www.youtube.com",
    Cookie: "SOCS=CAI",
  };
  if (visitor)
    h["X-Goog-Visitor-Id"] = visitor;
  return h;
}

// A request of the web site's: search and browse.
function web(endpoint, body) {
  const visitor = visitorData();
  const client = Object.assign({ clientName: "WEB", clientVersion: WEB_VERSION }, language());
  if (visitor)
    client.visitorData = visitor;
  const res = http.post(API + endpoint + "?prettyPrint=false",
                        JSON.stringify(Object.assign({ context: { client } }, body)),
                        { headers: headers(1, client, visitor) });
  if (!res.ok)
    throw new Error("YouTube answered " + res.status);
  return res.json();
}

// ---------------------------------------------------------------------------
// Listings
// ---------------------------------------------------------------------------
//
// YouTube lays its pages out differently for search, channels and
// playlists, and changes the layout now and then; what it puts in them
// changes less. So a response is walked whole, in order, for the kinds of
// item there are, wherever they are, and for the token of the page after.

const SKIP = { frameworkUpdates: 1, topbar: 1, responseContext: 1, sidebar: 1,
               microformat: 1, menu: 1, header: 1 };

function walk(node, found) {
  if (Array.isArray(node)) {
    for (const n of node)
      walk(n, found);
    return;
  }
  if (!node || typeof node !== "object")
    return;
  for (const key in node) {
    if (SKIP[key])
      continue;
    const value = node[key];
    if (ITEMS[key]) {
      const entry = ITEMS[key](value);
      if (entry)
        found.entries.push(entry);
      continue; // an item's insides are its own: buttons, menus, overlays
    }
    if (key === "continuationItemRenderer") {
      const token = dig(value, "continuationEndpoint", "continuationCommand", "token") ||
                    dig(value, "button", "buttonRenderer", "command", "continuationCommand", "token");
      if (token)
        found.next = token;
      continue;
    }
    if (typeof value === "object")
      walk(value, found);
  }
}

function listing(response) {
  const found = { entries: [], next: undefined };
  walk(response, found);
  // The same video can come twice (a search shows it in a shelf too).
  const seen = {};
  found.entries = found.entries.filter(e => !seen[e.id] && (seen[e.id] = true));
  return found;
}

function dig(o, ...path) {
  for (const p of path) {
    if (o == null)
      return undefined;
    o = o[p];
  }
  return o;
}

// "runs" or "simpleText", or a view model's "content".
function str(t) {
  if (!t)
    return "";
  if (typeof t === "string")
    return t;
  if (t.simpleText)
    return t.simpleText;
  if (t.content)
    return t.content;
  if (t.runs)
    return t.runs.map(r => r.text).join("");
  return "";
}

function https(url) {
  return url && url.startsWith("//") ? "https:" + url : url;
}

// The thumbnail nearest 480 pixels wide: what a tile and the info panel
// want, without fetching a 1280-pixel picture for every row.
function thumb(list) {
  if (!list || !list.length)
    return undefined;
  let best = list[0];
  for (const t of list)
    if (Math.abs((t.width || 0) - 480) < Math.abs((best.width || 0) - 480))
      best = t;
  return https(best.url);
}

// "3 days ago", "Streamed 2 weeks ago": roughly when, for sorting by date.
const UNIT = { second: 1, minute: 60, hour: 3600, day: 86400, week: 604800,
               month: 2629800, year: 31557600 };
function ago(text) {
  const m = /(\d+)\s+(second|minute|hour|day|week|month|year)s?\s+ago/.exec(text || "");
  return m ? Date.now() - Number(m[1]) * UNIT[m[2]] * 1000 : undefined;
}

function videoEntry(id, name, image, duration, lines, live) {
  if (!id || !name)
    return null;
  return {
    id, type: "video", name,
    image: image || "https://i.ytimg.com/vi/" + id + "/hqdefault.jpg",
    duration: live ? undefined : duration || undefined,
    description: (live ? ["Live"] : []).concat(lines.filter(Boolean)).join("  ·  "),
    date: lines.map(ago).find(Boolean),
  };
}

// The older renderers: search results, and some lists still.
function fromVideoRenderer(v) {
  const overlays = v.thumbnailOverlays || [];
  const live = (v.badges || []).some(b => /LIVE/.test(dig(b, "metadataBadgeRenderer", "style") || "")) ||
               overlays.some(o => dig(o, "thumbnailOverlayTimeStatusRenderer", "style") === "LIVE");
  return videoEntry(v.videoId, str(v.title),
                    thumb(dig(v, "thumbnail", "thumbnails")),
                    util.duration(str(v.lengthText)),
                    [str(v.longBylineText || v.ownerText || v.shortBylineText),
                     str(v.viewCountText), str(v.publishedTimeText)],
                    live);
}

// The lockup, the newer one: channels' tabs, playlists, some search results.
function fromLockup(l) {
  const meta = dig(l, "metadata", "lockupMetadataViewModel") || {};
  const name = str(meta.title);
  const lines = (dig(meta, "metadata", "contentMetadataViewModel", "metadataRows") || [])
    .map(row => (row.metadataParts || []).map(p => str(p.text)).filter(Boolean).join(" · "))
    .filter(line => line && !/^(View full playlist|Playlist|Mix)$/i.test(line));
  const image = l.contentImage || {};
  const sources = dig(image, "thumbnailViewModel", "image", "sources") ||
                  dig(image, "collectionThumbnailViewModel", "primaryThumbnail",
                      "thumbnailViewModel", "image", "sources");
  switch (l.contentType) {
  case "LOCKUP_CONTENT_TYPE_VIDEO": {
    let duration = 0, live = false;
    const badges = JSON.stringify(dig(image, "thumbnailViewModel", "overlays") || []);
    const time = /"text":"((?:\d+:)?\d+:\d\d)"/.exec(badges);
    if (time)
      duration = util.duration(time[1]);
    live = /"text":"LIVE"|BADGE_STYLE_LIVE/.test(badges);
    return videoEntry(l.contentId, name, thumb(sources), duration, lines, live);
  }
  case "LOCKUP_CONTENT_TYPE_PLAYLIST":
  case "LOCKUP_CONTENT_TYPE_PODCAST":
    // A mix (RD...) is made for the one watching it; it has no page.
    if (!l.contentId || /^RD/.test(l.contentId))
      return null;
    return { id: "p:" + l.contentId, type: "folder", name, image: thumb(sources),
             description: lines.join("  ·  ") };
  default:
    return null;
  }
}

function fromShort(s) {
  const id = dig(s, "onTap", "innertubeCommand", "reelWatchEndpoint", "videoId");
  return videoEntry(id, str(dig(s, "overlayMetadata", "primaryText")),
                    thumb(dig(s, "thumbnailViewModel", "image", "sources")), 0,
                    ["Short", str(dig(s, "overlayMetadata", "secondaryText"))], false);
}

function fromChannel(c) {
  if (!c.channelId)
    return null;
  return {
    id: "c:" + c.channelId, type: "folder", name: str(c.title),
    image: thumb(dig(c, "thumbnail", "thumbnails")),
    // (subscriberCountText has the handle these days, videoCountText the
    // subscribers: both are worth a line, whatever they are called.)
    description: [str(c.subscriberCountText), str(c.videoCountText)].filter(Boolean).join("  ·  ") +
                 (c.descriptionSnippet ? "\n" + str(c.descriptionSnippet) : ""),
  };
}

function fromPlaylist(p) {
  if (!p.playlistId)
    return null;
  return { id: "p:" + p.playlistId, type: "folder", name: str(p.title),
           image: thumb(dig(p, "thumbnails", 0, "thumbnails") || dig(p, "thumbnail", "thumbnails")),
           description: [str(p.longBylineText || p.shortBylineText),
                         str(p.videoCountText) ? str(p.videoCountText) + " videos" : ""]
                          .filter(Boolean).join("  ·  ") };
}

const ITEMS = {
  videoRenderer: fromVideoRenderer,
  gridVideoRenderer: fromVideoRenderer,
  compactVideoRenderer: fromVideoRenderer,
  playlistVideoRenderer: fromVideoRenderer,
  lockupViewModel: fromLockup,
  shortsLockupViewModel: fromShort,
  channelRenderer: fromChannel,
  gridChannelRenderer: fromChannel,
  playlistRenderer: fromPlaylist,
  gridPlaylistRenderer: fromPlaylist,
};

// ---------------------------------------------------------------------------
// Folders
// ---------------------------------------------------------------------------

function search(query, next) {
  const res = util.memo("s\n" + query + "\n" + (next || ""), LISTING_SECS, () =>
    listing(web("search", next ? { continuation: next } : { query })));
  if (!next)
    remember(query);
  return res;
}

// What kind a channel tab is: "videos", "streams", ... from its params, a
// protobuf whose first field is that name.
function tabKind(params) {
  try {
    const raw = atob(decodeURIComponent(params).replace(/-/g, "+").replace(/_/g, "/"));
    const m = /^\x12[\s\S]([a-z]+)/.exec(raw);
    return m ? m[1] : "";
  } catch (e) {
    return "";
  }
}

// A channel: its videos, with its other tabs as folders above them.
function channel(channelId, next) {
  return util.memo("c\n" + channelId + "\n" + (next || ""), LISTING_SECS, () => {
    if (next)
      return listing(web("browse", { continuation: next }));
    const res = web("browse", { browseId: channelId, params: VIDEOS_TAB });
    const found = listing(res);
    const tabs = (dig(res, "contents", "twoColumnBrowseResultsRenderer", "tabs") || [])
      .map(t => t.tabRenderer)
      .filter(t => t && dig(t, "endpoint", "browseEndpoint", "params"));
    const folders = [];
    for (const t of tabs) {
      const params = t.endpoint.browseEndpoint.params;
      const kind = tabKind(params);
      if (kind === "videos" || TAB_KINDS.indexOf(kind) < 0)
        continue;
      folders.push({ id: "t:" + channelId + ":" + params, type: "folder", name: t.title || kind });
    }
    found.entries = folders.concat(found.entries);
    return found;
  });
}

function tab(channelId, params, next) {
  return util.memo("t\n" + channelId + params + "\n" + (next || ""), LISTING_SECS, () =>
    listing(web("browse", next ? { continuation: next } : { browseId: channelId, params })));
}

function playlist(playlistId, next) {
  return util.memo("p\n" + playlistId + "\n" + (next || ""), LISTING_SECS, () =>
    listing(web("browse", next ? { continuation: next } : { browseId: "VL" + playlistId })));
}

// The searches made lately, newest first.
function remember(query) {
  const history = storage.get("searches", []).filter(q => q !== query);
  history.unshift(query);
  storage.set("searches", history.slice(0, MAX_HISTORY));
}

function root() {
  const history = storage.get("searches", []);
  if (!history.length) {
    return [{ id: "hint", name: "Search YouTube from the options menu", type: "other",
              description: "What you search for is kept here. Channels and playlists " +
                           "can be added to Favorites." }];
  }
  return history.map(q => ({ id: "s:" + q, type: "folder", name: q, description: "Search" }));
}

// ---------------------------------------------------------------------------
// Playing
// ---------------------------------------------------------------------------

function playerOrder() {
  const quality = settings.get("quality") || "auto";
  const h264 = quality === "h264" || (quality === "auto" && jtplay.platform === "ps4");
  return h264 ? ["ios_producer", "visionos", "android"] : ["visionos", "ios_producer", "android"];
}

function player(name, videoId, visitor) {
  const p = PLAYERS[name];
  const client = Object.assign({}, p.client, language());
  if (visitor)
    client.visitorData = visitor;
  const res = http.post(API + "player?prettyPrint=false", JSON.stringify({
    context: { client },
    videoId,
    playbackContext: { contentPlaybackContext: { html5Preference: "HTML5_PREF_WANTS" } },
    contentCheckOk: true,
    racyCheckOk: true,
  }), { headers: headers(p.id, client, visitor) });
  return res.ok ? res.json() : { playabilityStatus: { status: "HTTP " + res.status } };
}

// Whether a stream is served to us, not refused: a manifest refused here
// would be refused to the player as well, and then another app's is tried.
function served(url, ua) {
  try {
    return http.get(url, { headers: { "User-Agent": ua }, maxBytes: 4096, timeout: 10 }).ok;
  } catch (e) {
    return false;
  }
}

function subtitles(data) {
  const tracks = dig(data, "captions", "playerCaptionsTracklistRenderer", "captionTracks") || [];
  return tracks.filter(t => t.baseUrl).map(t => ({
    uri: https(t.baseUrl).replace(/&fmt=[^&]*/, "") + "&fmt=vtt",
    lang: t.languageCode || "",
    name: str(t.name) + (t.kind === "asr" ? " (auto-generated)" : ""),
  }));
}

function resolve(videoId) {
  const visitor = visitorData();
  let reason = "";
  for (const name of playerOrder()) {
    const ua = PLAYERS[name].client.userAgent;
    let data;
    try {
      data = player(name, videoId, visitor);
    } catch (e) {
      reason = e.message;
      continue;
    }
    const status = dig(data, "playabilityStatus", "status");
    if (status !== "OK") {
      reason = dig(data, "playabilityStatus", "reason") || status || reason;
      console.log(name + ": " + (status || "no answer") + (reason ? " (" + reason + ")" : ""));
      continue;
    }
    const sd = data.streamingData || {};
    if (sd.hlsManifestUrl && served(sd.hlsManifestUrl, ua))
      return { uri: sd.hlsManifestUrl, headers: { "User-Agent": ua }, subtitles: subtitles(data) };
    const muxed = (sd.formats || []).filter(f => f.url)
                                    .sort((a, b) => (b.height || 0) - (a.height || 0))[0];
    if (muxed && served(muxed.url, ua))
      return { uri: muxed.url, headers: { "User-Agent": ua }, subtitles: subtitles(data) };
    console.log(name + ": nothing served" + (sd.hlsManifestUrl ? " (HLS refused)" : ""));
    reason = reason || "YouTube would not serve this video here";
  }
  throw new Error(reason || "YouTube would not play this");
}

// ---------------------------------------------------------------------------
// The provider
// ---------------------------------------------------------------------------

function page(found) {
  return { entries: found.entries, next: found.next };
}

return {
  name: "YouTube",
  settings: [
    { key: "quality", label: "Quality",
      about: "Automatic is H.264 up to 1080p on a console, which it decodes without " +
             "stuttering, and up to 4K elsewhere. Best may be VP9 or AV1.",
      options: [
        { value: "auto", label: "Automatic" },
        { value: "h264", label: "H.264, up to 1080p" },
        { value: "best", label: "Best, up to 4K" },
      ],
      default: "auto" },
    { key: "language", label: "Language and region",
      about: "What YouTube answers in, and the country its results are for.",
      options: [
        { value: "en-US", label: "English (US)" },
        { value: "en-GB", label: "English (UK)" },
        { value: "sv-SE", label: "Svenska" },
        { value: "da-DK", label: "Dansk" },
        { value: "no-NO", label: "Norsk" },
        { value: "fi-FI", label: "Suomi" },
        { value: "de-DE", label: "Deutsch" },
        { value: "fr-FR", label: "Français" },
        { value: "es-ES", label: "Español" },
        { value: "it-IT", label: "Italiano" },
        { value: "nl-NL", label: "Nederlands" },
        { value: "pl-PL", label: "Polski" },
        { value: "pt-BR", label: "Português (Brasil)" },
        { value: "ja-JP", label: "日本語" },
      ],
      default: "en-US" },
  ],
  discover() {
    return [{
      name: "YouTube",
      detail: "Search, channels and playlists",
      icon: "🎬",
      image: "https://www.youtube.com/img/desktop/yt_1200.png",
      imageHeaders: { "https://i.ytimg.com/": { Referer: "https://www.youtube.com/" } },
      browse(id, next) {
        if (id === "/" || !id)
          return root();
        const [kind] = id.split(":", 1);
        const rest = id.slice(kind.length + 1);
        switch (kind) {
        case "s": return page(search(rest, next));
        case "c": return page(channel(rest, next));
        case "p": return page(playlist(rest, next));
        case "t": {
          const colon = rest.indexOf(":");
          return page(tab(rest.slice(0, colon), rest.slice(colon + 1), next));
        }
        default:
          throw new Error("not a YouTube folder: " + id);
        }
      },
      search(query, folderId, next) {
        return page(search(query, next));
      },
      resolve(id) {
        if (!/^[A-Za-z0-9_-]{11}$/.test(id))
          throw new Error("not a YouTube video");
        return resolve(id);
      },
    }];
  },
};
