# jtplay

A media player for jailbroken PS4 and PS5 consoles. Made for the couch: a
controller or the TV remote is all you need. Most of its code was written
by claude.ai.

![Home](docs/screenshots/home.png)

## Supported media sources

- Files on the console and on USB drives
- UPnP/DLNA servers (MiniDLNA, Jellyfin, Plex, Kodi, ...)
- SMB shares from a NAS, Samba or a Mac
- Online sources through plugins: internet radio, SomaFM, Sveriges Radio,
  podcasts, Internet Archive, media.ccc.de, SVT Play, TV4 Play, Pluto TV,
  Riksdagen, an art gallery and YouTube

YouTube is the fragile one. When YouTube changes, playback breaks until
the plugin is updated.

![Browsing](docs/screenshots/browse.png)

## Install

Build the package (see [docs/building.md](docs/building.md)) or take the
`.pkg` from the latest CI run under Actions, and install it like any other
homebrew package. Start jtplay from the home screen.

Servers and shares on the network are listed under Sources.

## Usage

D-pad to move, cross to select, circle to go back. The options menu has
the rest; open it with the options button, or left in a list. Triangle
adds to Favorites. Square plays/pauses, or changes the sort order in a
list. Hold back to stop playback.

Video and long audio resume where you left off and are listed under
Continue watching on Home.

More in [docs/guide.md](docs/guide.md).

![Playing](docs/screenshots/playing.png)

## Plugins

A plugin is a single JavaScript file. Put yours in the `plugins` folder
the log names at start and press square on Home. See
[docs/plugins.md](docs/plugins.md).

## License

GPL-3.0, see [LICENSE](LICENSE). Icons are from [Lucide](https://lucide.dev)
(ISC).
