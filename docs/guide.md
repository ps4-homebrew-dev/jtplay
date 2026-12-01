# Guide

## Controls

Controller, keyboard and HDMI-CEC remote work the same way. Navigation
needs only the directions, select and back.

While a video plays full screen, left and right seek (hold to go faster),
up and down jump 5 minutes, and select shows the controls. Back shows the
menus while the video keeps playing. Hold back to stop.

Other keys:

- Options: options/start, Menu or F4/F10 on a keyboard. If your remote has
  no options key, hold OK.
- Triangle (T or Tab): add to or remove from Favorites.
- Square (Space): play/pause. In a list it changes the sort order.
- L1/R1: previous/next, or a page up/down in a list.
- Keyboard: Ctrl+F filter, Ctrl+S search, Ctrl+Q quit.

To view what remote sends, turn on Settings > Show input.

## Home, Favorites, Sources

**Home** has Continue watching and, while something plays, a card to get
back to it. **Favorites** is whatever you saved with triangle, in folders
of your own. **Sources** is everything you can play. Press
square on Home to look for sources again.

## Browsing

Folders show as a list or a grid, which you pick under View in the options
menu. Sorting is by name, date or size, or the source's own order. Long
folders load a page at a time: go past the end, or pick **Load more**.

**Filter** narrows what is on screen. **Search** asks the source, and is
only there where the source supports it. On local storage and media
servers it searches from the current folder down, so open a folder first.
You can save a search to Favorites.

## Playing

The next item in the folder plays automatically, with an "up next" card
in the last seconds. Settings > Next episode turns this off. Items that
fail to open are skipped.

Videos, and audio longer than 20 minutes, remember where you stopped. Past
92 % they count as watched.

Photos open full screen. Left/right step, select starts a slideshow,
triangle rotates.

## Settings

Left and right change a value. Available: audio and subtitle language,
next episode, night mode, screensaver, and each plugin's settings.

## SMB shares

Shares are found if the server announces itself (Samba with Avahi,
Synology, QNAP, TrueNAS, macOS). Windows does not. jtplay tries as guest
first and asks for a login if that fails. Use `DOMAIN\user` for domain
accounts.

The login is saved in `settings.ini` in plain text, so use a read-only account.

## TV4 Play

TV4 Play needs an account. A free one works.

1. Sign in at tv4play.se in a browser.
2. Open the developer tools, Cookies for `https://www.tv4play.se`, and copy
   the value of `tv4-refresh-token` (starts with `ey`).
3. Put it in `settings.ini` in your own plugin folder as
   `tv4play.token=ey...` and press square on Home. On a PC you can paste it
   under Settings > TV4 Play instead.

The token lasts for months.

## Data files

jtplay keeps `library.xml` (favorites, resume points) and `settings.ini` in
its data folder, which on a console is `/download0`. Last session's copy is
kept as `.bak`.

For debugging: `JTPLAY_MPV="..."` passes extra mpv options,
`JTPLAY_MPV_LOG=v` gives a more detailed mpv log, `SSL_CERT_FILE` sets a CA
bundle if HTTPS fails on certificates.
