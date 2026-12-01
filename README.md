# jtplay
A media player for jailbroken PS4 and PS5 consoles. Made for the couch: a
controller or the TV remote is all you need. Most of its code was written
by claude.ai.

![Home](docs/screenshots/home.png)

## Supported media sources
- Files on the console
- UPnP/DLNA servers
- SMB shares
- Online sources through plugins

![Browsing](docs/screenshots/browse.png)

## Install
Build the package (see [docs/building.md](docs/building.md)) or take the
`.pkg` from the latest CI run under Actions, and install it like any other
homebrew package.

## Plugins
A plugin is a single JavaScript file. Put yours in the `plugins` folder
See [docs/plugins.md](docs/plugins.md).

## License
GPL-3.0, see [LICENSE](LICENSE). Icons are from [Lucide](https://lucide.dev)
(ISC).
