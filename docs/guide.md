# Using jtplay

How each screen works, and every button. New here? The
[README](../README.md) has the short version.

[Controls](#controls) · [Home](#home) · [Browsing](#browsing) ·
[The options menu](#the-options-menu) · [Filter and search](#filter-and-search) ·
[Favorites](#favorites) · [Continue watching](#continue-watching) ·
[Playing](#playing) · [Photos](#photos) · [Settings](#settings) ·
[SMB shares](#smb-shares) · [TV4 Play](#tv4-play-signing-in) ·
[Files and tweaks](#files-and-tweaks)

## Controls

A game controller, a keyboard and a TV remote work the same way. You need
five buttons: the directions, select and back. Everything else is in the
options menu.

| Button | Controller | Keyboard | Remote (HDMI-CEC) |
|---|---|---|---|
| directions | d-pad, left stick | arrows | arrows |
| select | cross (A) | Return | OK |
| back | circle (B) | Backspace | back |
| options | options (start) | Menu, F4, F10 | options, menu; or hold OK |
| square | square (X) | Space | |
| triangle | triangle (Y) | T, Tab | |
| previous / next | L1 / R1 | | |
| page / channel | | PageUp / PageDown | channel up / down |
| first / last | L2 / R2 | Home / End | |
| leave | back (select) | Escape | |
| stop | | X | stop |

What they do on each screen:

| Button | Lists and menus | Playing full screen | Photos |
|---|---|---|---|
| up / down | move (lists wrap around) | jump 5 minutes | show the caption |
| left | options menu | seek back | previous picture |
| right | scroll bar (up / down: a page) | seek forward | next picture |
| select | open, play, choose | show the controls | slideshow on / off |
| back | back; closes a menu | to the menus, still playing; hold: stop | close |
| options | options menu | show / hide the bar | photo menu |
| square | next sort order | play / pause | slideshow on / off |
| triangle | add to / remove from Favorites | to the menus, still playing | rotate |
| L1 / R1 | a page up / down | previous / next chapter or item | previous / next |
| channel up / down | a page up / down | next / previous item | next / previous |
| L2 / R2 | first / last | first / last control | first / last |

On Home, left and right move along a row, and square looks for sources
again.

Good to know:

- **Seeking speeds up** when you hold left or right: 10 s steps, then 30 s,
  1, 2 and 5 minutes.
- **A remote's media keys** (play, pause, stop, previous, next, rewind,
  fast forward) work anywhere, even over a menu or a text field. So do its
  audio and subtitle keys (F1 on a keyboard: next subtitle).
- **No options key?** Hold OK for a moment. Once you press a real options
  key, OK reacts at once again.
- **Keyboard shortcuts:** Ctrl+F filters, Ctrl+S searches, Ctrl+Q quits.
- **Unsure what your remote sends?** Turn on Settings > Show input.

## Home

Four tabs run along the top: **Home**, **Favorites**, **Sources** and
**Settings**. Up from a page reaches them.

**Home** shows rows of cards:

- **Now playing**, while something plays: the way back to it.
- **Continue watching**: what you left unfinished. Select resumes it, in
  the folder you played it from.

A large banner at the top shows the card in focus.

**Favorites** shows what you saved. See [Favorites](#favorites).

**Sources** lists everything there is to play: local storage, network
servers and plugins, the ones you use most first.

- The list from last time shows at once. Sources are looked for again in
  the background.
- A source that isn't found says so. Its options menu can forget it.
- **Refresh** (options menu, or square) looks for all sources again.
  Servers that come and go on the network are noticed by themselves.
- **Search** (options menu) searches everything at once: your library
  first, then every source that can search.

## Browsing

A folder is a **list** (with an info panel) or a **grid** of artwork.
Switch in the options menu under View > Display as. Each folder remembers
its choice.

- **Folders come first.** Files show without their extension.
- **Sort** by name, date or size, or keep the source's own order
  (Default). Square steps through them. Name sorting puts "Episode 2"
  before "Episode 10".
- **Long folders load in pages.** The list then ends in **Load more**;
  moving onto it loads the next page.
- **Sources reopen where you left them**, in the same folder, on the same
  item.
- **A folder with only one folder in it** is skipped over, on the way in
  and out.
- **Previews:** rest on a folder from local storage or a server and the info
  panel lists what is in it.
- **Artwork** carries a small badge saying what it is: video, music or a
  picture.
- **Waiting** always shows as dots by the clock. Back gives up on a folder
  that is still loading.
- **A folder that fails** says why. Select tries again.

## The options menu

Press options (or left, in a list). The menu is titled with the item in
focus. Its sections always come in this order:

1. **The item**: play from beginning, mark as watched.
2. **Favorites**: add, move, rename, remove.
3. **Find**: save this search, clear the filter.
4. **Folder**: play all, shuffle all, slideshow, load more.
5. **View**: sort by, order, display as.
6. **Plugin**: the settings of the plugin this is from.

A row of buttons sits at the bottom: **Search**, **Filter**, **Refresh**,
and while something plays, **Back to full screen** and **Stop playback**.
Up from the first row reaches them.

"…" after a name means a dialog asks something first.

## Filter and search

**Filter** narrows the list on screen to entries that contain every word
you type. It works in every source. Return keeps the filter; Escape drops
it. While a filter is on, back clears it first.

**Search** asks the source for things that aren't listed. It is only
offered where the source can search:

- **Plugins** search their whole catalogue: all podcasts, all of SVT
  Play, all of Pluto TV, all of YouTube.
- **Media servers** search from the folder on screen down. Servers that
  can't search by title themselves (Kodi's) are walked instead: four
  levels deep, for at most 15 seconds. From the top of such a server,
  open a folder first.
- **Local storage** searches folder and file names below the folder on
  screen, for at most 10 seconds. Open a folder first: the whole
  filesystem is too much.
- **In Favorites**, search covers your favorites and the folders saved
  there.

Results are a folder like any other. Back returns to where you were.
**Save search…** keeps the search in Favorites; opening it searches again,
so it is always current.

## Favorites

Press triangle to add anything (a file, a folder, a whole source) to
Favorites. Press it again to remove it. A saved folder is a shortcut: it
works while its source is there.

Triangle opens the **folder picker**, so you can sort favorites into
folders of your own:

- Select goes into a folder, back comes out.
- **New folder**, **Cancel** and **OK** are at the bottom. OK saves into
  the folder on screen.
- It opens where the last favorite went, on OK: saving another there is
  triangle, then select.

In the options menu, the Favorites section offers:

| In focus | Choices |
|---|---|
| anything not in Favorites | Add… |
| a favorite or saved search | Move…, Rename…, Remove |
| a folder of yours | Move…, Rename…, Delete |

Delete removes everything inside the folder too. It asks first, unless
the folder is empty. On the Favorites tab, the section also has
**New folder…**.

## Continue watching

Videos, and audio over 20 minutes, remember where you stopped.

- Playing one again asks whether to resume. From Continue watching it
  resumes at once.
- Unfinished items show a progress bar and gather under Continue
  watching on Home.
- Past 92 %, an item counts as watched and gets a tick.
- A video without artwork gets a snapshot of where you stopped.
- Going on to the next item in a folder resumes it without asking.

## Playing

Playback starts full screen.

- **Back** shows the menus over the video, which keeps playing. You can
  browse meanwhile. Back, step by step, returns to full screen.
- **Stop** with the stop button of the controls, Stop playback in the
  options menu, a remote's stop key, or by holding back.
- **The next item plays by itself**, through the folder it was started
  from, loading more pages as needed. Settings > Next episode turns this
  off.
- **Up next**: in the last 15 seconds of an episode a card counts down.
  Select plays the next one now; back cancels it.
- **An item that fails to open** is skipped.

**The bar** along the bottom shows the title, the time and the timeline.
Below them are the **controls**: previous, play / pause, next, stop,
audio track, subtitles, shuffle and repeat.

- Select puts the focus on the controls. Left and right move along them;
  select presses one. Back takes the focus off again.
- Without the focus, the keys steer playback: left and right seek, up and
  down jump 5 minutes.
- The bar hides 5 seconds after the last key, unless you opened it with
  select.
- Chapters show as notches on the timeline. L1 / R1 skip between them.
- Live streams say LIVE and have no timeline.

**Music** shows a card with cover art, title and what plays next, over a
moving visualizer.

## Photos

Pictures open full screen.

- Left and right step through the folder.
- Select starts or pauses a **slideshow**. It cross-fades and slowly pans
  and zooms (Ken Burns).
- Up and down show the caption: name, position, date, size.
- Triangle rotates.
- The options menu has rotation, Favorites, and the slideshow settings:
  seconds per picture, the transition (pan and zoom, cross-fade, none),
  and shuffle.

Photos are turned upright by themselves, and large camera files are
shrunk in the background so they open quickly.

## Settings

The last tab. Left and right change the setting in focus; what it does is
shown beside the list. Select on a long list (a language) shows all its
choices.

| Group | Setting | What it does |
|---|---|---|
| Playback | Next episode | Plays the next item by itself, or stops at the end |
| | Audio language | The audio track picked when a file opens |
| | Subtitle language | The subtitles picked when a file opens |
| | Night mode | Evens out the volume: dialogue up, explosions down |
| Screen | Screensaver | Dims to a drifting clock after a while with nothing playing |
| Library | Forget Continue watching | Empties it (asks first) |
| *Plugins* | *their own settings* | Also in the plugin's options menu |
| Diagnostics | Show input | Shows every key as it arrives, for testing a remote |
| | Memory overlay | Shows memory use in a corner |

## SMB shares

SMB (Windows file sharing) servers are found by themselves, like media
servers. Their shares are their top folders, and work like local storage.

- **Found if it announces itself.** Samba with Avahi, Synology, QNAP,
  TrueNAS and macOS (with File Sharing on) do. Windows does not.
- **Guest first.** Where guests aren't allowed, a sign-in dialog asks for
  a user name and password. Type a domain user as `DOMAIN\user`. Leave
  the password empty for an account without one.
- **A sign-in covers the whole server** and is saved in `settings.ini`,
  password included. Use an account that can only read.
- **To sign in as someone else**, remove the two `smb.<host>.` lines from
  `settings.ini`, with jtplay closed.
- Pictures over 24 MiB are not shown. A server that stops answering is
  given up on after 15 seconds.

## TV4 Play: signing in

TV4 Play needs an account, even for free content. A free account is
enough. The plugin uses the token the website keeps:

1. Sign in at tv4play.se in a computer's browser.
2. Open the developer tools (F12), then Application (Storage in Firefox),
   Cookies, `https://www.tv4play.se`. Copy the value of
   `tv4-refresh-token`, a long text starting with `ey`.
3. On a PC, paste it under Settings, TV4 Play, Sign-in token. On a
   console, put this line in `settings.ini` in your own plugin folder
   (the log shows where) over FTP, then press square on Home:

       tv4play.token=ey...

The token lasts for months. When it runs out, the plugin says so. Left or
right on the setting signs out.

## Files and tweaks

jtplay keeps its files in its cache directory (on a console, the title's
download data):

- `library.xml`: favorites, resume points, recent items, known sources.
- `settings.ini`: settings. Three have no menu and can be set here:
  `fit` (picture scaling), `audio_delay` and `sub_scale` (subtitle size).
- Both are written safely, and last start's copy is kept as `.bak`. A
  damaged library is set aside as `library.xml.broken` and the backup is
  used.

Environment variables, for testing:

| Variable | Does |
|---|---|
| `JTPLAY_MPV="hwdec=auto-safe ..."` | Extra mpv options |
| `JTPLAY_MPV_LOG=v` | A more detailed mpv log |
| `JTPLAY_INPUT_LOG=1` | Show input from the start |
| `SSL_CERT_FILE` | A CA bundle, if HTTPS fails with certificate errors |
