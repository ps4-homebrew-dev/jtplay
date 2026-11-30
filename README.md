# jtplay

A media player for jailbroken PS4s and PS5s, built for the couch: a
remote or a controller is all you need. Most of its code was written by
claude.ai.

## What it plays

- **Local storage**: the whole filesystem, USB drives included (on a
  console under `/mnt/usb0` and on).
- **Media servers** on your network (UPnP/DLNA): MiniDLNA, Jellyfin,
  Plex, ...
- **SMB shares** from a NAS, Samba or a Mac, found by themselves.
- **Plugins**, bundled:
  - Radio: *Internet Radio*, *SomaFM*, *Sveriges Radio*
  - *Podcasts*, *Internet Archive*, *media.ccc.de*, *Art gallery*
  - TV: *SVT Play*, *TV4 Play* (needs a sign-in), *Pluto TV*, *Riksdagen*
  - *YouTube*: search, channels and playlists. The most fragile: when
    YouTube changes, playback breaks until the plugin is updated.

## Getting started

Install the package, start jtplay, then:

1. **Sources** (a tab at the top) lists everything you can play. Select
   opens or plays; back goes back.
2. **The options menu** has everything else: Favorites, search, filter,
   sort, list or grid. Open it with the options button, or with **left**
   in any list.
3. **Favorites** keeps what you save. **Home** shows what you left
   unfinished.
4. While something plays, **back** shows the menus and it keeps playing.
   **Hold back** to stop.

## Controls

| Button | Controller | Keyboard | Remote | Does |
|---|---|---|---|---|
| directions | d-pad | arrows | arrows | move; in a list, left opens options |
| select | cross | Return | OK | open, play |
| back | circle | Backspace | back | back; playing: to the menus |
| options | options | Menu, F4, F10 | options; or hold OK | the options menu |
| triangle | triangle | T, Tab | | add to / remove from Favorites |
| square | square | Space | | play / pause; in lists: sort |

Playing full screen, left and right seek, and up and down jump 5 minutes.
All buttons, screen by screen: [the guide](docs/guide.md#controls).

## More

- [docs/guide.md](docs/guide.md): how each screen works, settings, SMB
  sign-in, TV4 Play sign-in
- [docs/plugins.md](docs/plugins.md): writing your own plugin
- [docs/building.md](docs/building.md): building for a PC or the PS4

Your own plugins go in the `plugins` folder the log names at start. They
load without a restart: press square on Home.
