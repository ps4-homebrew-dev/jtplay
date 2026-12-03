// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pluto TV: free, ad-supported live channels and on-demand films and series.
//
// Pluto is anonymous: boot.pluto.tv trades a device description for a short-
// lived session token (a JWT), the only credential there is. The token also
// fixes the region, from the address the boot request comes from, so the
// catalogue is what the console's connection may see.
//
// Live channels and their guide come from api.pluto.tv/v2/channels in one
// response; on demand from /v3/vod/categories, which carries its items inline.
// Search uses Pluto's search service, whose bare hits are dressed up from those
// two lists.
//
// Playback is a URL built from the token: the stitcher takes a channel or
// episode id and answers with an HLS manifest with the ads spliced in.
// drmCapabilities is deliberately not sent at boot, so Pluto serves the
// unencrypted rendition.
//
// The request parameters are the web player's; see
// https://github.com/ps5-payload-dev/plutotv for the browser version this was
// written from.

const BOOT_API = "https://boot.pluto.tv/v4/start";
const API = "https://api.pluto.tv";
const CHANNELS_API = "https://service-channels.clusters.pluto.tv";
const IMAGE_HOST = "https://images.pluto.tv";

// Where the manifests come from when the boot response names no stitcher.
const STITCHER_FALLBACK =
      "https://cfd-v4-service-channel-stitcher-use1-1.prd.pluto.tv";

// The search service when the boot response names none.
const SEARCH_FALLBACK = "https://service-media-search.clusters.pluto.tv";

// Hits a search asks for. Pluto pads a thin answer with loosely related titles,
// so the tail of a long one is mostly that.
const SEARCH_LIMIT = 100;

// What this client claims to be. Pluto picks the catalogue by these; the web
// values give an ordinary HLS stream.
const DEVICE = {
    appName: "web",
    appVersion: "9.1.0",
    deviceType: "web",
    deviceModel: "web",
    deviceMake: "chrome",
    deviceVersion: "122.0.0",
    clientModelNumber: "1.0.0"
};

// How far ahead of now to ask for programme data: "now, and what follows".
const EPG_WINDOW_MIN = 120;

// The guide goes stale faster than the catalogue does.
const CACHE_TTL_MS = 10 * 60 * 1000;
const CHANNEL_TTL_MS = 5 * 60 * 1000;

// The API caps items per category however asked; totalItemsCount says when a
// category held more.
const VOD_ITEM_CAP = 100;

const FILM_TYPES = {movie: true, film: true, feature: true};

const cache = {};

function cached(key, ttl, produce) {
    const hit = cache[key];
    const now = Date.now();
    if (hit && now - hit.time < ttl) {
        return hit.value;
    }
    const value = produce();
    cache[key] = {time: now, value: value};
    return value;
}

function text(s) {
    return String(s == null ? "" : s).trim();
}

function get(obj, path) {
    let cur = obj;
    const parts = path.split(".");
    for (let i = 0; i < parts.length; i++) {
        if (cur == null) {
            return null;
        }
        cur = cur[parts[i]];
    }
    return cur == null ? null : cur;
}

function query(params) {
    return Object.keys(params).filter((k) => {
        return params[k] !== null && params[k] !== undefined;
    }).map((k) => {
        return encodeURIComponent(k) + "=" + encodeURIComponent(params[k]);
    }).join("&");
}

function uuid() {
    let s = "";
    for (let i = 0; i < 36; i++) {
        if (i === 8 || i === 13 || i === 18 || i === 23) {
            s += "-";
        } else if (i === 14) {
            s += "4";
        } else {
            const r = Math.floor(Math.random() * 16);
            s += (i === 19 ? (r & 3) | 8 : r).toString(16);
        }
    }
    return s;
}

// QuickJS has no atob().
const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

function base64Decode(s) {
    let bits = 0;
    let nbits = 0;
    let out = "";
    for (let i = 0; i < s.length; i++) {
        const v = B64.indexOf(s.charAt(i));
        if (v < 0) {
            continue;
        }
        bits = (bits << 6) | v;
        nbits += 6;
        if (nbits >= 8) {
            nbits -= 8;
            out += String.fromCharCode((bits >> nbits) & 255);
            bits &= (1 << nbits) - 1;
        }
    }
    // The payload is UTF-8; city names are not always ASCII.
    try {
        return decodeURIComponent(out.replace(/[^\x00-\x7f]/g, (c) => {
            return "%" + ("0" + c.charCodeAt(0).toString(16)).slice(-2);
        }));
    } catch (e) {
        return out;
    }
}

function jwtPayload(token) {
    try {
        const part = token.split(".")[1].replace(/-/g, "+").replace(/_/g, "/");
        return JSON.parse(base64Decode(part));
    } catch (e) {
        return null;
    }
}

/* ---------------------------------------------------------------- session */

// One device id kept between runs, and one session id per plugin lifetime. No
// account behind either; they only tie requests together.
const deviceId = (() => {
    let id = storage.get("deviceId");
    if (typeof id !== "string" || id.length < 30) {
        id = uuid();
        try {
            storage.set("deviceId", id);
        } catch (e) {
            console.warn("device id not kept: " + e.message);
        }
    }
    return id;
})();
const sessionId = uuid();

let session = null;

function bootParams() {
    return Object.assign({}, DEVICE, {
        deviceId: deviceId,
        clientID: deviceId,
        sid: sessionId,
        serverSideAds: "false",
        blockingMode: ""
    });
}

function boot() {
    const res = http.get(BOOT_API + "?" + query(bootParams()), {
        headers: {Accept: "application/json"},
        timeout: 20
    });
    if (!res.ok) {
        throw new Error("Pluto session request: HTTP " + res.status);
    }

    const json = JSON.parse(res.body);
    const token = text(json.sessionToken);
    if (!token) {
        throw new Error("no session token from Pluto");
    }
    const claims = jwtPayload(token) || {};

    // The stitcher wants the device description the boot request carried; the
    // response usually supplies it as a query string. If not, resend what was
    // sent.
    let params = text(json.stitcherParams);
    if (params.charAt(0) === "?") {
        params = params.substring(1);
    }
    if (!params) {
        params = query(bootParams());
    }

    session = {
        token: token,
        params: params,
        stitcher: text(get(json, "servers.stitcher")) || STITCHER_FALLBACK,
        search: text(get(json, "servers.search")) || SEARCH_FALLBACK,
        region: text(claims.activeRegion) || text(claims.country),
        language: text(claims.preferredLanguage),
        expires: claims.exp ? claims.exp * 1000 : Date.now() + 3600 * 1000
    };
    console.log("pluto session: region " + (session.region || "?") +
                ", stitcher " + session.stitcher);
    return session;
}

// The live session, minting one when what is held has (nearly) expired.
function authorize() {
    if (!session || Date.now() > session.expires - 60000) {
        boot();
    }
    return session;
}

// A GET against one of the JSON services, with the session token attached.
function api(base, path, params, retried) {
    const s = authorize();
    let url = base + path;
    const q = query(params || {});
    if (q) {
        url += (url.indexOf("?") < 0 ? "?" : "&") + q;
    }

    const res = http.get(url, {
        headers: {Accept: "application/json", Authorization: "Bearer " + s.token},
        timeout: 30
    });
    if (res.status === 401 || res.status === 403) {
        // The token went stale early, or the region moved under us.
        session = null;
        if (!retried) {
            return api(base, path, params, true);
        }
        throw new Error("Pluto rejected the session (HTTP " + res.status + ")");
    }
    if (!res.ok) {
        throw new Error("Pluto: HTTP " + res.status + " for " + path);
    }
    return JSON.parse(res.body);
}

/* ----------------------------------------------------------------- images */

function absUrl(u) {
    u = text(u);
    if (!u) {
        return "";
    }
    if (u.indexOf("//") === 0) {
        return "https:" + u;
    }
    if (u.charAt(0) === "/") {
        return IMAGE_HOST + u;
    }
    return u;
}

// Cards are 16:9, so look for that first. Pluto describes artwork three ways
// depending on the service (covers with aspect ratios, named fields, typed
// images), so try each shape.
function pickImage(obj) {
    if (!obj) {
        return "";
    }

    const covers = obj.covers;
    if (covers && covers.length) {
        for (let i = 0; i < covers.length; i++) {
            if (text(covers[i].aspectRatio) === "16:9") {
                return absUrl(covers[i].url || covers[i].path);
            }
        }
    }

    const named = ["poster16_9.path", "featuredImage.path", "tile.path",
                   "thumbnail.path", "poster.path", "logo.path",
                   "colorLogoPNG.path"];
    for (let i = 0; i < named.length; i++) {
        const hit = get(obj, named[i]);
        if (hit) {
            return absUrl(hit);
        }
    }

    const images = obj.images;
    if (images && images.length) {
        const want = ["featuredImage", "tile", "thumbnail", "colorLogoPNG",
                      "solidLogoPNG", "logo"];
        for (let j = 0; j < want.length; j++) {
            for (let i = 0; i < images.length; i++) {
                if (text(images[i].type) === want[j]) {
                    return absUrl(images[i].url || images[i].path);
                }
            }
        }
        return absUrl(images[0].url || images[0].path);
    }

    if (covers && covers.length) {
        return absUrl(covers[0].url || covers[0].path);
    }
    return "";
}

/* ------------------------------------------------------------ collation */

// QuickJS is built without Intl, so compare by a folded key: case-insensitive,
// accents dropped, Nordic letters after Z.
const NORDIC = {"Å": "Z1", "Ä": "Z2", "Ö": "Z3", "Æ": "Z2", "Ø": "Z3"};

function sortKey(name) {
    let key = text(name).toUpperCase();
    if (/^(sv|da|nb|nn|no|fi)/i.test(session ? session.language : "")) {
        key = key.replace(/[ÅÄÖÆØ]/g, (c) => NORDIC[c]);
    }
    try {
        key = key.normalize("NFD").replace(/[̀-ͯ]/g, "");
    } catch (e) {
        // No normalize(): leave the accents in.
    }
    return key;
}

function byName(a, b) {
    const ka = sortKey(a);
    const kb = sortKey(b);
    return ka < kb ? -1 : (ka > kb ? 1 : 0);
}

function byEntryName(a, b) {
    return byName(a.name, b.name);
}

/* ---------------------------------------------------------------- entries */

function durationText(ms) {
    const mins = Math.round((ms || 0) / 60000);
    if (mins <= 0) {
        return "";
    }
    if (mins < 60) {
        return mins + " min";
    }
    const m = mins % 60;
    return Math.floor(mins / 60) + " h" + (m ? " " + m + " min" : "");
}

function describe(parts) {
    return parts.filter((p) => !!text(p)).join(" · ");
}

function plural(n, one, many) {
    return n + " " + (n === 1 ? one : many);
}

// Where a playable item's manifest lives. Items carry their own stitcher path,
// better than one built from the id (right for titles whose media id differs).
// Remembered for resolve(); anything resolved without a listing this run (a
// favorite) is addressed by id instead.
const paths = {};

function rememberPath(id, obj) {
    const stitched = obj && obj.stitched;
    if (!stitched) {
        return;
    }
    let found = "";
    const list = stitched.paths || stitched.urls || [];
    for (let i = 0; i < list.length && !found; i++) {
        const candidate = text(list[i].path || list[i].url);
        const kind = text(list[i].type);
        if (candidate && (!kind || kind === "hls")) {
            found = candidate;
        }
    }
    found = found || text(stitched.path);
    if (found) {
        paths[id] = found;
    }
}

function itemId(item) {
    return text(item._id || item.id);
}

function isSeries(item) {
    return text(item.type) === "series" ||
        !!(item.seasonsNumbers && item.seasonsNumbers.length > 0);
}

// A film by its own type, not by elimination: Sports and News are full of
// single items that are neither film nor series.
function isMovie(item) {
    return !isSeries(item) && FILM_TYPES[text(item.type).toLowerCase()] === true;
}

function seconds(ms) {
    return ms > 0 ? Math.round(ms / 1000) : undefined;
}

function channelEntry(item) {
    const id = itemId(item);
    rememberPath("channel:" + id, item);

    // What is on now and next: what someone scanning channel logos wants. No
    // clock times: the console's time zone is not the viewer's.
    const timelines = item.timelines || [];
    const now = Date.now();
    let current = 0;
    for (let i = 0; i < timelines.length; i++) {
        if (Date.parse(timelines[i].start) <= now &&
            now < Date.parse(timelines[i].stop)) {
            current = i;
            break;
        }
    }
    const title = (t) => t ? text(t.title) || text(get(t, "episode.name")) : "";
    const next = title(timelines[current + 1]);
    const showing = title(timelines[current]);

    return {
        id: "channel:" + id,
        type: "video",
        name: (item.number ? item.number + ". " : "") + text(item.name),
        description: showing
            ? describe([showing, next ? "Next: " + next : ""])
            : text(item.summary),
        image: pickImage(item)
    };
}

function vodEntry(item) {
    const id = itemId(item);

    if (isSeries(item)) {
        const n = (item.seasonsNumbers || []).length;
        return {
            id: "series:" + id,
            type: "folder",
            name: text(item.name),
            description: describe([
                text(item.genre), n ? plural(n, "season", "seasons") : ""
            ]) || text(item.summary),
            image: pickImage(item)
        };
    }

    rememberPath("episode:" + id, item);
    return {
        id: "episode:" + id,
        type: "video",
        name: text(item.name),
        description: describe([
            text(item.genre), durationText(item.duration), text(item.rating)
        ]) || text(item.summary),
        image: pickImage(item),
        duration: seconds(item.duration)
    };
}

function episodeEntry(item, seasonNumber) {
    const id = itemId(item);
    rememberPath("episode:" + id, item);

    const season = item.season || seasonNumber;
    let label = "";
    if (season && item.number) {
        label = "S" + season + "E" + item.number;
    } else if (item.number) {
        label = "Episode " + item.number;
    }

    return {
        id: "episode:" + id,
        type: "video",
        name: (label ? label + " - " : "") + text(item.name),
        description: describe([
            durationText(item.duration),
            text(item.description) || text(item.summary)
        ]),
        image: pickImage(item),
        duration: seconds(item.duration)
    };
}

/* --------------------------------------------------------------- channels */

function fetchChannels() {
    const start = new Date();
    const stop = new Date(start.getTime() + EPG_WINDOW_MIN * 60000);
    const span = {start: start.toISOString(), stop: stop.toISOString()};

    try {
        const json = api(API, "/v2/channels", span);
        const list = json && json.length ? json : (json && json.data) || [];
        if (list.length) {
            return list;
        }
        console.warn("empty channel list, trying the channels service");
    } catch (e) {
        console.warn("channel list failed (" + e.message +
                     "), trying the channels service");
    }

    // The same channels in a different shape: a second door, not a first.
    const json = api(CHANNELS_API, "/v2/guide/channels", Object.assign({
        offset: 0, limit: 1000, sort: "number:asc"
    }, span));
    const list = (json && json.data) || json || [];
    if (!list.length) {
        throw new Error("Pluto has no live channels for this region");
    }
    return list;
}

// Number zero and hidden channels are Pluto's own filler, not a lineup entry.
function isRealChannel(channel) {
    return text(channel.visibility) !== "hidden" && itemId(channel) !== "";
}

function channels() {
    return cached("channels", CHANNEL_TTL_MS, () => {
        const list = fetchChannels().filter(isRealChannel);
        list.sort((a, b) => (a.number || 0) - (b.number || 0));
        return list;
    });
}

// Pluto's own category for a channel, under whichever key the answering
// service uses.
function categoryOf(channel) {
    return text(channel.category) ||
        text(get(channel, "categories.0.name")) ||
        text(channel.genre) || "Other";
}

function channelCategories() {
    const counts = {};
    const order = [];
    channels().forEach((c) => {
        const name = categoryOf(c);
        if (!counts[name]) {
            counts[name] = 0;
            order.push(name);
        }
        counts[name]++;
    });

    return [{
        id: "live:*",
        type: "folder",
        name: "All channels",
        description: plural(channels().length, "channel", "channels")
    }].concat(order.map((name) => ({
        id: "live:" + name,
        type: "folder",
        name: name,
        description: plural(counts[name], "channel", "channels")
    })));
}

function channelsIn(category) {
    return channels().filter((c) => {
        return category === "*" || categoryOf(c) === category;
    }).map(channelEntry);
}

/* ------------------------------------------------------------- on demand */

// The whole on-demand catalogue in one request. The runtime caps an answer at 8
// MiB; should Pluto outgrow that, this fails with the runtime's message.
function vodCategories() {
    return cached("vod", CACHE_TTL_MS, () => {
        // offset is the category list's page size, not a start: it defaults to
        // 100 and there are more categories than that. limit is ignored here
        // but harmless.
        const json = api(API, "/v3/vod/categories", {
            includeItems: "true",
            deviceType: DEVICE.deviceType,
            offset: 1000,
            limit: 1000
        });
        return ((json && json.categories) || []).filter((c) => {
            return (c.items || []).length > 0;
        });
    });
}

function categoryEntry(category) {
    const held = (category.items || []).length;
    const total = category.totalItemsCount || held;
    const more = held >= VOD_ITEM_CAP && total > held;
    return {
        id: "cat:" + itemId(category),
        type: "folder",
        name: text(category.name),
        description: held ? held + (more ? "+" : "") +
            (held === 1 && !more ? " title" : " titles") : "",
        image: pickImage(category) || pickImage((category.items || [])[0])
    };
}

function categoryItems(id) {
    const list = vodCategories();
    for (let i = 0; i < list.length; i++) {
        if (itemId(list[i]) === id) {
            return (list[i].items || []).map(vodEntry);
        }
    }
    throw new Error("unknown category " + id);
}

// pluto.tv doesn't present Movies and Shows by category: the ~400 categories
// overlap heavily and many are editorial. It offers a short row of genres
// instead. Every item names its genre, so the same grouping is built from the
// items: collect, de-duplicate, bucket.
//
// Typed "movie" is not enough for Movies: matches and concerts come back typed
// as films too. mainCategories groups the categories into a dozen sections, one
// holding only films; the genres in it are the film genres. Every film in those
// genres counts, wherever filed. Nothing is hard-coded, as the ids are
// regional.
function filmGenres(list) {
    const known = {};
    const mixed = {};
    list.forEach((c) => {
        const holdsSeries = (c.items || []).some(isSeries);
        (c.mainCategories || []).forEach((m) => {
            const id = text(m.categoryID);
            if (id) {
                known[id] = true;
                if (holdsSeries) {
                    mixed[id] = true;
                }
            }
        });
    });

    const genres = {};
    let found = false;
    list.forEach((c) => {
        const filed = (c.mainCategories || []).some((m) => {
            const id = text(m.categoryID);
            return known[id] && !mixed[id];
        });
        if (!filed) {
            return;
        }
        (c.items || []).forEach((item) => {
            if (!isSeries(item)) {
                genres[text(item.genre) || "Other"] = true;
                found = true;
            }
        });
    });

    // Null when the catalogue has no film section: films stay where they are,
    // so Movies is looser than the site, not empty.
    return found ? genres : null;
}

function vodIndex() {
    return cached("index", CACHE_TTL_MS, () => {
        const list = vodCategories();

        // Not every region labels its films. If none is, accept anything not a
        // series rather than show an empty Movies.
        const loose = !list.some((c) => (c.items || []).some(isMovie));
        const films = filmGenres(list);

        const seen = {};
        const index = {movies: {}, shows: {}};
        list.forEach((c) => {
            (c.items || []).forEach((item) => {
                const id = itemId(item);
                if (!id || seen[id]) {
                    return;
                }
                let kind = "";
                if (isSeries(item)) {
                    kind = "shows";
                } else if (loose || isMovie(item)) {
                    kind = "movies";
                }
                if (!kind) {
                    return;
                }
                seen[id] = true;

                const genre = text(item.genre) || "Other";
                if (kind === "movies" && films && films[genre] !== true) {
                    return;
                }
                (index[kind][genre] = index[kind][genre] || []).push(item);
            });
        });

        Object.keys(index).forEach((kind) => {
            Object.keys(index[kind]).forEach((genre) => {
                index[kind][genre].sort((a, b) => byName(a.name, b.name));
            });
        });
        return index;
    });
}

function genres(kind) {
    const by = vodIndex()[kind] || {};
    return Object.keys(by).sort(byName).map((genre) => {
        const items = by[genre];
        let art = "";
        // The first title alphabetically may have no artwork; take one that has.
        for (let i = 0; i < items.length && !art; i++) {
            art = pickImage(items[i]);
        }
        return {
            id: "genre:" + kind + ":" + genre,
            type: "folder",
            name: genre,
            description: plural(items.length, "title", "titles"),
            image: art
        };
    });
}

function genreItems(kind, genre) {
    const items = (vodIndex()[kind] || {})[genre];
    if (!items) {
        throw new Error("unknown genre " + genre);
    }
    return items.map(vodEntry);
}

// A series: every episode of every season comes in one response.
function seriesData(id) {
    return cached("series:" + id, CACHE_TTL_MS, () => {
        return api(API, "/v3/vod/series/" + encodeURIComponent(id) + "/seasons", {
            includeItems: "true",
            deviceType: DEVICE.deviceType
        });
    });
}

function seasonEntries(id, number) {
    const seasons = seriesData(id).seasons || [];
    for (let i = 0; i < seasons.length; i++) {
        if (String(seasons[i].number) === String(number)) {
            return (seasons[i].episodes || []).map((e) => {
                return episodeEntry(e, seasons[i].number);
            });
        }
    }
    throw new Error("unknown season " + number);
}

function seriesEntries(id) {
    const data = seriesData(id);
    const seasons = data.seasons || [];

    // One season is not worth a folder of its own.
    if (seasons.length === 1) {
        return seasonEntries(id, seasons[0].number);
    }
    const image = pickImage(data);
    return seasons.map((s) => ({
        id: "season:" + id + ":" + s.number,
        type: "folder",
        name: "Season " + s.number,
        description: plural((s.episodes || []).length, "episode", "episodes"),
        image: image
    }));
}

/* --------------------------------------------------------------- playback */

// Normalises a catalogue stitcher path into a path below /v2. Values vary by
// service and age (relative, absolute on a retired host, with a version prefix
// or query); only the path is kept, the rest comes from the session.
function stitchPath(path) {
    let p = text(path).replace(/^https?:\/\/[^/]+/, "").split("?")[0];
    if (p.charAt(0) !== "/") {
        p = "/" + p;
    }
    return "/v2" + p.replace(/^\/v\d+(?=\/)/, "");
}

// Below /v2 on this session's stitcher, with the session's parameters. v1, or
// v2 without the full set, answers with a playable slate saying Pluto is
// unavailable on this device: wrong content, not an error.
// includeExtendedEvents belongs to the set, though it reads like a metadata
// request. masterJWTPassthrough carries the token into the variant playlists.
function stitchUrl(s, path) {
    return s.stitcher + stitchPath(path) + "?" + s.params +
        "&jwt=" + encodeURIComponent(s.token) +
        "&masterJWTPassthrough=true" +
        "&includeExtendedEvents=true";
}

/* ---------------------------------------------------------- clip stitching */

// The stitcher splices ads into an on-demand title as separate clips, with a
// discontinuity between them, each numbering its timestamps from the start
// again. Played as one HLS stream, the position restarts at every ad break, and
// seeking fails: FFmpeg's HLS demuxer picks the right segment, then drops
// packets until one reaches the target timestamp, which none in a later clip
// does, so it reads to the end.
//
// So on-demand titles are cut at their discontinuities into one playlist per
// clip, handed over as an mpv EDL: the clips play as one seamless timeline,
// each started like its own file, and a seek stays inside one clip. The
// playlists travel inline as data: URIs.
//
// Live channels, and anything this can't make sense of, keep the plain manifest
// URL.

// Pluto numbers every clip from one second (90000 ticks); mpv needs the number
// to line the clips up, or each ad loses most of a second.
const CLIP_START_S = 1.0;

// Set to false to play on-demand titles as one stream again.
const STITCH_CLIPS = true;

// ref against base, as a URL (QuickJS has no URL class).
function urlJoin(base, ref) {
    if (/^[a-z][a-z0-9+.-]*:/i.test(ref)) {
        return ref;
    }
    const m = /^([a-z][a-z0-9+.-]*:)\/\/([^\/?#]*)([^?#]*)/i.exec(base);
    if (!m) {
        return ref;
    }
    if (ref.indexOf("//") === 0) {
        return m[1] + ref;
    }
    const cut = ref.search(/[?#]/);
    const rpath = cut < 0 ? ref : ref.substring(0, cut);
    const rest = cut < 0 ? "" : ref.substring(cut);
    let path;
    if (rpath === "") {
        path = m[3];
    } else if (rpath.charAt(0) === "/") {
        path = rpath;
    } else {
        path = m[3].substring(0, m[3].lastIndexOf("/") + 1) + rpath;
    }
    const out = [];
    const segs = path.split("/");
    for (let i = 0; i < segs.length; i++) {
        const seg = segs[i];
        const last = i === segs.length - 1;
        if (seg === "..") {
            if (out.length > 1) {
                out.pop();
            }
            if (last) {
                out.push("");
            }
        } else if (seg === ".") {
            if (last) {
                out.push("");
            }
        } else {
            out.push(seg);
        }
    }
    return m[1] + "//" + m[2] + out.join("/") + rest;
}

// An attribute of a tag line: URI="x" -> x, BANDWIDTH=12 -> 12.
function tagAttr(line, name) {
    const m = new RegExp("[:,]" + name + "=(\"[^\"]*\"|[^,]*)").exec(line);
    return m ? m[1].replace(/^"|"$/g, "") : "";
}

// The URI="..." inside a tag, made absolute.
function absoluteTagUri(line, base) {
    return line.replace(/URI="([^"]*)"/, (all, uri) => {
        return 'URI="' + urlJoin(base, uri) + '"';
    });
}

function fetchPlaylist(url) {
    const res = http.get(url, {timeout: 20});
    if (!res.ok) {
        throw new Error("HTTP " + res.status + " for a playlist");
    }
    return {body: String(res.body), url: res.url || url};
}

// The media playlist mpv would play for this master: the highest bandwidth
// variant (mpv's default), with its audio in the stream.
function mediaPlaylist(masterUrl) {
    const master = fetchPlaylist(masterUrl);
    const lines = master.body.split(/\r?\n/);
    let best = null;
    for (let i = 0; i < lines.length; i++) {
        const line = lines[i].trim();
        if (line.indexOf("#EXT-X-STREAM-INF:") !== 0) {
            continue;
        }
        let j = i + 1;
        while (j < lines.length &&
               (lines[j].trim() === "" || lines[j].trim().charAt(0) === "#")) {
            j++;
        }
        if (j >= lines.length) {
            break;
        }
        const bw = parseInt(tagAttr(line, "BANDWIDTH"), 10) || 0;
        if (!best || bw > best.bw) {
            best = {bw: bw, url: urlJoin(master.url, lines[j].trim())};
        }
    }
    if (!best) {
        // Not a master after all: this is the media playlist itself.
        return master;
    }
    return fetchPlaylist(best.url);
}

// Cuts a media playlist at its discontinuities: the clips, each with its own
// playlist text and length in seconds, or null when there is nothing to cut
// (live, or no discontinuity).
function splitClips(body, baseUrl) {
    const lines = body.split(/\r?\n/);
    if (lines[0].trim().indexOf("#EXTM3U") !== 0) {
        return null;
    }

    let version = "";
    let sequence = 0;
    let ended = false;
    let key = null;   // the tags in force at this point, which a new clip
    let map = null;   // inherits when it does not set its own
    let seen = 0;     // segments before the current clip, for MEDIA-SEQUENCE
    const clips = [];
    let cur = {lines: [], dur: 0, segments: 0, key: key, map: map, first: 0};

    for (let i = 1; i < lines.length; i++) {
        const line = lines[i].trim();
        if (line === "") {
            continue;
        }
        if (line.indexOf("#EXT-X-ENDLIST") === 0) {
            ended = true;
        } else if (line.indexOf("#EXT-X-VERSION:") === 0) {
            version = line;
        } else if (line.indexOf("#EXT-X-MEDIA-SEQUENCE:") === 0) {
            sequence = parseInt(line.substring(22), 10) || 0;
        } else if (line.indexOf("#EXT-X-TARGETDURATION:") === 0 ||
                   line.indexOf("#EXT-X-PLAYLIST-TYPE:") === 0 ||
                   line.indexOf("#EXT-X-DISCONTINUITY-SEQUENCE:") === 0) {
            continue; // rebuilt for each clip
        } else if (line.indexOf("#EXT-X-DISCONTINUITY") === 0) {
            if (cur.segments > 0) {
                clips.push(cur);
                seen += cur.segments;
                cur = {lines: [], dur: 0, segments: 0, key: key, map: map,
                       first: seen};
            }
        } else if (line.indexOf("#EXT-X-KEY:") === 0) {
            key = absoluteTagUri(line, baseUrl);
            cur.lines.push(key);
        } else if (line.indexOf("#EXT-X-MAP:") === 0) {
            map = absoluteTagUri(line, baseUrl);
            cur.lines.push(map);
        } else if (line.charAt(0) === "#") {
            if (line.indexOf("#EXTINF:") === 0) {
                cur.dur += parseFloat(line.substring(8)) || 0;
            }
            cur.lines.push(line);
        } else {
            cur.lines.push(urlJoin(baseUrl, line));
            cur.segments++;
        }
    }
    if (cur.segments > 0) {
        clips.push(cur);
    }
    if (!ended || clips.length < 2) {
        return null;
    }

    return clips.map((c) => {
        const own = [];
        for (let i = 0; i < c.lines.length &&
             c.lines[i].indexOf("#EXTINF:") !== 0; i++) {
            own.push(c.lines[i]);
        }
        const has = (tag) => own.some((l) => l.indexOf(tag) === 0);
        let target = 0;
        c.lines.forEach((l) => {
            if (l.indexOf("#EXTINF:") === 0) {
                target = Math.max(target, Math.ceil(parseFloat(l.substring(8)) || 0));
            }
        });
        const head = ["#EXTM3U", version || "#EXT-X-VERSION:3",
                      "#EXT-X-TARGETDURATION:" + Math.max(target, 1),
                      // Segments with no IV of their own are decrypted with
                      // their sequence number, so it must not start over.
                      "#EXT-X-MEDIA-SEQUENCE:" + (sequence + c.first),
                      "#EXT-X-PLAYLIST-TYPE:VOD"];
        if (c.key && !has("#EXT-X-KEY:")) {
            head.push(c.key);
        }
        if (c.map && !has("#EXT-X-MAP:")) {
            head.push(c.map);
        }
        return {
            text: head.concat(c.lines, ["#EXT-X-ENDLIST"]).join("\n") + "\n",
            seconds: c.dur
        };
    });
}

function base64Encode(s) {
    const bytes = unescape(encodeURIComponent(s)); // UTF-8, one char per byte
    let out = "";
    for (let i = 0; i < bytes.length; i += 3) {
        const n = (bytes.charCodeAt(i) << 16) |
            ((i + 1 < bytes.length ? bytes.charCodeAt(i + 1) : 0) << 8) |
            (i + 2 < bytes.length ? bytes.charCodeAt(i + 2) : 0);
        out += B64.charAt((n >> 18) & 63) + B64.charAt((n >> 12) & 63) +
            (i + 1 < bytes.length ? B64.charAt((n >> 6) & 63) : "=") +
            (i + 2 < bytes.length ? B64.charAt(n & 63) : "=");
    }
    return out;
}

// Each clip playlist travels in its source name as a data: URI that FFmpeg
// reads (via ffmpeg://; its HLS demuxer reopens playlists by name, so mpv-only
// names like memory:// don't work). The player must be told these are HLS; see
// Player::Open().
function clipsEdl(clips) {
    const parts = clips.map((c) => {
        const source = "ffmpeg://data:application/vnd.apple.mpegurl;base64," +
            base64Encode(c.text);
        // %n% is the length of the name in bytes; it is all ASCII here.
        return "%" + source.length + "%" + source +
            ",start=" + CLIP_START_S + ",length=" + c.seconds.toFixed(3);
    });
    return "edl://!no_chapters;" + parts.join(";");
}

// The EDL for the title behind 'manifest', or null to play the manifest
// as it is.
function stitchedUrl(manifest) {
    try {
        const media = mediaPlaylist(manifest);
        const clips = splitClips(media.body, media.url);
        if (!clips) {
            return null;
        }
        let total = 0;
        clips.forEach((c) => { total += c.seconds; });
        console.log("playing " + clips.length + " clips, " +
                    Math.round(total) + " s");
        return clipsEdl(clips);
    } catch (e) {
        console.warn("not stitching: " + e);
        return null;
    }
}

function resolveStream(id) {
    const s = authorize();
    let path = paths[id];
    if (!path) {
        if (id.indexOf("channel:") === 0) {
            path = "/stitch/hls/channel/" +
                encodeURIComponent(id.substring(8)) + "/master.m3u8";
        } else if (id.indexOf("episode:") === 0) {
            path = "/stitch/hls/episode/" +
                encodeURIComponent(id.substring(8)) + "/master.m3u8";
        } else {
            throw new Error("nothing to play for " + id);
        }
    }
    const url = stitchUrl(s, path);
    if (STITCH_CLIPS && id.indexOf("channel:") !== 0) {
        const edl = stitchedUrl(url);
        if (edl) {
            return edl;
        }
    }
    console.log("playing hls: " + url);
    return url;
}

/* ----------------------------------------------------------------- search */

// The catalogue's films and series by id, for dressing up search hits.
function vodById() {
    return cached("byid", CACHE_TTL_MS, () => {
        const byId = {};
        vodCategories().forEach((c) => {
            (c.items || []).forEach((item) => {
                const id = itemId(item);
                if (id && !byId[id]) {
                    byId[id] = item;
                }
            });
        });
        return byId;
    });
}

function channelsById() {
    const byId = {};
    channels().forEach((c) => {
        byId[itemId(c)] = c;
    });
    return byId;
}

// A lookup made only when a hit needs it; a failure costs only the details, the
// hits are still listed.
function lazyLookup(load) {
    let table = null;
    return (id) => {
        if (table === null) {
            try {
                table = load();
            } catch (e) {
                console.warn("search: " + e.message);
                table = {};
            }
        }
        return table[id] || null;
    };
}

// Pluto's search over everything this region can watch, in Pluto's order. Hits
// are listed as browsing lists them when the catalogue has them, else from the
// hit itself; either way they play by id.
function search(q) {
    q = text(q);
    if (!q) {
        return [];
    }
    const s = authorize();
    const json = api(s.search, "/v1/search", {
        q: q,
        limit: SEARCH_LIMIT,
        includeItems: "true",
        deviceType: DEVICE.deviceType
    });
    const hits = (json && json.data) || [];
    const vod = lazyLookup(vodById);
    const channel = lazyLookup(channelsById);

    const seen = {};
    const out = [];
    hits.forEach((hit) => {
        const id = text(hit && hit.id);
        const type = text(hit && hit.type).toLowerCase();
        // A timeline is a scheduled programme, not playable on its own; and
        // what isn't free to stream won't play.
        if (!id || type === "timeline" ||
            get(hit, "distributeAs.AVOD") === false) {
            return;
        }

        let entry = null;
        if (type === "channel") {
            const c = channel(id);
            entry = c ? channelEntry(c) : {
                id: "channel:" + id,
                type: "video",
                name: (hit.number ? hit.number + ". " : "") + text(hit.name),
                description: "Live channel"
            };
        } else if (type === "series") {
            const item = vod(id);
            entry = item ? vodEntry(item) : {
                id: "series:" + id,
                type: "folder",
                name: text(hit.name),
                description: "Series"
            };
        } else if (FILM_TYPES[type] || type === "episode") {
            const item = vod(id);
            entry = item && !isSeries(item) ? vodEntry(item) : {
                id: "episode:" + id,
                type: "video",
                name: text(hit.name),
                description: describe([
                    hit.season ? "Season " + hit.season : "", text(hit.rating)
                ])
            };
        } else {
            console.log("search: skipping a " + type);
            return;
        }
        if (entry && entry.name && !seen[entry.id]) {
            seen[entry.id] = true;
            out.push(entry);
        }
    });
    return out;
}

/* ----------------------------------------------------------------- browse */

const ROOT = [
    {id: "live", type: "folder", name: "Live TV",
     description: "Channels, grouped by category"},
    {id: "movies", type: "folder", name: "Movies",
     description: "On demand, by genre"},
    {id: "shows", type: "folder", name: "TV Shows",
     description: "On demand, by genre"},
    {id: "cats", type: "folder", name: "Collections",
     description: "Pluto's own on-demand categories"}
];

// "a:b:rest" -> ["a", "b", "rest"]; the rest may hold colons of its own.
function split3(id) {
    const first = id.indexOf(":");
    const second = id.indexOf(":", first + 1);
    return [id.substring(0, first), id.substring(first + 1, second),
            id.substring(second + 1)];
}

return {
    name: "Pluto TV",

    discover() {
        return [{
            name: "Pluto TV",
            detail: "Free live channels and on-demand TV",
            icon: "📺",
            image: "https://pluto.tv/favicon/large.png",
            root: "",

            browse(id) {
                if (!id) {
                    return ROOT;
                }
                if (id === "live") {
                    return channelCategories();
                }
                if (id === "movies" || id === "shows") {
                    return genres(id);
                }
                if (id === "cats") {
                    return vodCategories().map(categoryEntry);
                }
                if (id.indexOf("live:") === 0) {
                    return channelsIn(id.substring(5));
                }
                if (id.indexOf("genre:") === 0) {
                    const p = split3(id);
                    return genreItems(p[1], p[2]);
                }
                if (id.indexOf("cat:") === 0) {
                    return categoryItems(id.substring(4));
                }
                if (id.indexOf("series:") === 0) {
                    return seriesEntries(id.substring(7));
                }
                if (id.indexOf("season:") === 0) {
                    const p = split3(id);
                    return seasonEntries(p[1], p[2]);
                }
                console.warn("cannot browse " + id);
                return [];
            },

            // The folder on screen does not matter: Pluto searches everything.
            search(q) {
                return search(q);
            },

            resolve(id) {
                return resolveStream(id);
            }
        }];
    }
};
