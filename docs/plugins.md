# Writing plugins

A plugin is one JavaScript file that adds sources under the Sources tab. It
runs in its own QuickJS runtime with the globals below and nothing else: no
file system, no modules, no timers. The bundled plugins in `plugins/` are
examples; `radio.js` and `podcasts.js` are the simplest.

## Plugin locations

Bundled plugins are in `/app0/plugins` on a console, or next to the assets
on a PC. Your own go in the `plugins` folder in the data directory (the log
names it at start; on a PC it is `~/.local/share/jtplay/plugins`, or use
`--user-plugins DIR`). A file of yours with the same name as a bundled one
replaces it.

Plugins are reloaded when you press square on Home, so on a console the
loop is: upload over FTP, press square. A plugin that fails to load says
why in a toast.

## Plugin structure

The file ends with `return`, not `export`, and returns a provider:

```js
return {
  name: "My provider",
  discover() {
    return [{
      name: "My source",
      icon: "📻",
      browse(id) {
        return [
          { type: "audio", name: "A stream", uri: "https://example.com/stream" },
        ];
      },
    }];
  },
};
```

`discover()` only describes the sources. It should not fetch anything. The
work happens in `browse(id)`, which lists one folder (the first call is for
the root, `"/"` unless you set `root`). Inside a source's functions `this`
is the source object.

A source can also have:

- `id`: what favorites and resume points are saved under (defaults to
  `name`). Set it if you might rename the source.
- `detail`: a line of text about it.
- `image`: a logo URL (PNG or JPEG, square, 180px or more).
- `imageHeaders`: headers to send when downloading artwork from some site,
  `{ "https://images.example.com/": { Referer: "https://example.com/" } }`.
- `search(query, folderId)`: gives the source a Search option. Return
  entries like `browse()` does.

Icons are given as an emoji and mapped to the app's own icons where there
is one: 📺 📻 🎙 🎤 🎧 🎵 🎬 🎞 🎥 📷 🖼 📁 🖥 💾.

Functions can be `async`, but nothing is really asynchronous. `http` calls
return before they come back.

## Entries

`browse()` and `search()` return an array of entries.

| Field | |
|---|---|
| `name` | Required. One line. |
| `type` | `"folder"`, `"audio"`, `"video"` or `"image"`. Anything else is listed but doesn't play. |
| `id` | Handed back to `browse()` (folders) or `resolve()` (items). Defaults to `uri`, then `name`. Keep it stable, favorites and resume points depend on it. |
| `uri` | What plays: http(s) or anything FFmpeg opens. Leave it out if you use `resolve()`. |
| `description` | A line or a paragraph. |
| `image` | Artwork URL. |
| `duration` | Seconds. |
| `size` | Bytes. |
| `date` | Anything `new Date(x)` takes. |

An entry without a name is dropped, with a note in the log.

## Paged listings

If a listing is long, return an object with the first page and a cursor
for the next:

```js
browse(id, next) {
  const page = Number(next) || 1;
  const res = http.json(API + "/items?folder=" + id + "&page=" + page);
  return {
    entries: res.items.map(toEntry),
    next: page < res.pages ? page + 1 : undefined,
  };
}
```

`next` can be a page number, offset, token or URL. It is handed back as a
string in the next call: `browse(id, next)` and `search(query, folderId,
next)`. Leave it out on the last page. The list gets a Load more row.

## resolve()

For things that can't be known when listing (a signed URL, a token, a
choice of format), add `resolve(id, entry)`. It is called when playback
starts and returns a URL, or an object:

```js
resolve(id, entry) {
  const video = http.json("https://api.example.com/videos/" + id);
  return {
    uri: video.hls,
    headers: { Referer: "https://example.com/" },
    subtitles: video.captions.map(c => ({ uri: c.url, lang: c.language, name: c.label })),
    avoidAudio: ["qas"],   // optional: audio languages not to start with
  };
}
```

Throw an `Error` if there is nothing to play. The message is shown to the
user.

## Settings

```js
settings: [{
  key: "quality",
  label: "Video quality",
  about: "High needs a fast connection.",
  options: [{ value: "hd", label: "High" }, { value: "sd", label: "Standard" }],
  default: "hd",
}],
```

They show up under the plugin's name on the Settings page and in the
options menu of its sources. Read them with `settings.get("quality")`, at
the point of use rather than once at the top, so changes take effect immediately.

For free text (a token, a server address) use `type: "text"`, and add
`secret: true` to hide it. Long text is awkward to type with a controller,
so any setting can also be set in a `settings.ini` in your plugin folder:

```ini
# <plugin file name>.<key>=<value>
tv4play.token=eyJhbGciOi...
```

## API

**http.** Calls block and return the response.

```js
http.get(url, options)
http.post(url, body, options)
http.request({ method, url, body, ...options })
http.json(url, options)        // GET, parsed; throws unless 2xx
http.all([urlA, { url: urlB, headers: {} }])   // in parallel, same order
```

Options: `headers`, `timeout` (seconds without data, default 30, max 60),
`redirect: false`, `binary: true` (body as ArrayBuffer), `maxBytes` (read
that much and set `truncated: true`).

A response is `{ ok, status, url, headers, body, truncated }`, with `json()`
and `xml()` helpers. An HTTP error status is not an exception, check
`res.ok`. Network failures do throw, except in `http.all()`, where the
failed slot holds `{ ok: false, status: 0, error }`. Responses over 8 MiB
are refused unless you set `maxBytes`.

**storage.** A small JSON file per plugin, 1 MiB at most:
`storage.get(key, fallback)`, `set(key, value)`, `remove(key)`, `keys()`.

**util.**

- `util.memo(key, seconds, produce)`: cache a result. Makes going back to
  a folder instant. `util.forget(key)` drops one, `util.forget()` all.
- `util.text(html)`: HTML or feed text as plain text.
- `util.clip(text, n)`: cut at a word, with an ellipsis.
- `util.query({a: 1, b: ["x", "y"]})`: build a query string.
- `util.resolveUrl(base, ref)`, `util.duration("1:02:03")` (to seconds),
  `util.uuid()`, `util.base64Encode()` / `base64Decode()`,
  `util.decodeEntities()`, `util.stripTags()`.
- `atob()` and `btoa()` work as in a browser.

**xml.**

```js
const feed = xml.parse(text);              // or http.get(url).xml()
const channel = xml.child(feed, "channel");
for (const item of xml.children(channel, "item")) {
  xml.text(item, "title");
  xml.attr(xml.child(item, "enclosure"), "url");
}
xml.find(feed, "item");                    // all descendants by name
```

Parsing is strict. A feed cut short with `maxBytes` is an error, which is
why `podcasts.js` uses regular expressions for those.

**console.** `log`, `info`, `debug`, `warn`, `error` write to the app log.

**jtplay.** `jtplay.api` (the interface version, now 3), `jtplay.version`
and `jtplay.platform` (`"ps4"` or `"linux"`).

## Limits

- A call may run for 10 seconds (waiting in `http` doesn't count).
- When the user backs out of a loading folder, the call is dropped and the
  script is interrupted. It can't be caught. Don't assume a function
  runs to its end.
- 32 MiB of memory per runtime.
- One call at a time per plugin.
- Throw `Error`s with a message the user can read. Other error types show
  up with their name, as the bug they are.

## Testing a plugin

`jtplay --plugin FILE` (or `jtplay-plugin`, built alongside) runs a plugin
without the app and prints the result as JSON:

```sh
jtplay --plugin plugins/radio.js                       # sources and settings
jtplay --plugin plugins/radio.js --browse              # the root folder
jtplay --plugin plugins/radio.js --browse country:SE
jtplay --plugin plugins/radio.js --search "jazz" --folder country:SE
jtplay --plugin plugins/archive.js --browse c:etree --next 2
jtplay --plugin plugins/radio.js --resolve <station uuid>
jtplay --plugin plugins/somafm.js --set quality=low --resolve dronezone
```

Logs and errors go to stderr and the exit status says if it worked. Use
`--data DIR` to keep `storage` between runs.
