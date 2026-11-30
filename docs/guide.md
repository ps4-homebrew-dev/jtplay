# The jtplay guide

How jtplay behaves, screen by screen, and every key. The
[README](../README.md) is the short version; this is the reference.

- [Home](#home) · [Browsing](#browsing) · [Filter and search](#filter-and-search)
  · [Photos](#photos) · [Favorites and Continue watching](#favorites-and-continue-watching)
  · [Playing](#playing) · [Settings](#settings) · [Controls](#controls)
  · [TV4 Play: signing in](#tv4-play-signing-in) · [Playback engine](#playback-engine)

## Home

Across the top are four tabs: **Home**, **Favorites**, **Sources** and
**Settings**; at the start the focus is on Home. Up from a page reaches
them; down, select or back returns.

Home is rows of cards, the first of them a press of down away, so that
what you last watched or listened to is a press of select after that:

- **Now playing**, while something does: the way back to it.
- **Continue watching**: unfinished items. Select resumes at once, back in
  the folder it was played from: the next item is the one that came next
  there, and back from the player and from the folder leads where it did
  then. The options menu has *Play from beginning*.

The banner shows the card in focus, large, over its artwork across the
top of the screen -- where it is from, what is left of it, its
description -- and follows the focus along the rows; the focused row
sits right under it. Whatever a card has no data for is left out. Back on
the rows goes to the first card, or to what plays behind the menus.
Triangle adds the card in focus to Favorites (see the folder picker
below), or removes it from them.

**Favorites** has for its page what you pinned, in the folders you sort it
into (see [Favorites and Continue watching](#favorites-and-continue-watching)), shown as soon as the tab has
the focus, as the list of sources is under Sources; back from its top
returns to the tabs.

**Sources** has for its page the list of every source there is, local
drives, network servers and plugins alike, the ones you open most first,
shown as soon as the tab has the focus; down (or select) moves into it, up
from its first row returns to the tabs. It is a folder like any other (see
[Browsing](#browsing)): a list or a grid, sorted and filtered the same way, with the
same keys, each source with its logo where it has one (a plugin's, a media
server's own icon), shown whole on the colour of its edge, otherwise the
first artwork seen in it (or of something from it in the library),
otherwise its icon. The list is remembered from one start to the next, so
it is there at once, as it was. Meanwhile all of the sources are looked
for again in the background (local drives and plugins first, network
servers last), and one that has not been found yet is looked for when
selected, then opened; one that is not found at all says so, and its
options menu can forget it. Triangle adds a source to Favorites (or
removes it), where it keeps its logo. Back from
the top of a source returns to it in the list; back from the list, to the
tabs.

The options menu on the Sources tab has the buttons **Search...** and
**Refresh** (also in the list's options menu, as *Search all sources...* and
*Refresh*; square on the tab refreshes too). Refresh looks for every source again (a media server switched on later,
or off, is noticed by itself as it announces it); Search
(or Ctrl+S on the list) searches everything at once: your library by name
(Continue watching, what you played lately and Favorites), then every
source that can search, most used first, all of them side by side so the
slowest sets the pace rather than the sum. A source that fails is left
out; back from the results returns to the list.

## Browsing

Folders are always listed first, and files are named without their
extension ("Episode 1", not "Episode 1.mkv"). A folder is shown as a
**list** (with a thumbnail per row and an info panel with artwork, type,
size, duration, date and resume point) or as a **grid** of artwork tiles
with the focused item's details along the bottom; switch with View > Display
as in the options menu. List or grid is set per folder and remembered; a folder that
has not been set is shown as the folder it is in, and the top of a source
as the list of sources (whose Display as, also in the options menu on
the Sources tab, so goes for every source not set otherwise). Artwork is
loaded in the background, newest request first, and shrunk to thumbnails
so even a folder of camera photos stays light; the selected item's artwork
is the backdrop.

The list can be sorted by name (natural order, so "Episode 2" comes before
"Episode 10"), date or size, ascending or descending, or kept in the order
the source returned it ("Default", which is track order on most DLNA
servers). The right-hand column of the list shows whatever it is sorted by.
The sort is remembered between sessions.

Moving past the last row of a list (or the last row of the grid) wraps
around to the first, and the other way round, once all of it is there:
while there is more to load, down goes on to Load more and loads it (it
says how many are listed so far; a media server's folder comes a thousand at
a time, and one that broke off part-way also ends in Load more, which asks
for the rest). Left opens the options menu
(in the grid: from the first tile of a row) and right moves the focus to
the scroll bar (in the grid: from the last tile of a row), when there is
more than fits on the screen: there up and down move a page (three rows
of the grid), whatever the list is sorted by. Left, select or back return
to the list. Until left has opened the options menu a few times, the head
of the list says so ("‹ Options").

A source opens where it was left: in the folder it was left in, on the
entry it was left on, with the folders above it in the path (listed as
back reaches them). A folder that holds nothing but one folder (a media
server's "Video" holding only "All video") is passed over to that one,
both on the way down and on the way back up; not a folder of your
favorites, nor one with more to load.

A source that hands out a long listing in pages (a plugin's search
results, a collection of thousands) lists the first, and the list ends in
**Load more**, below the entries whatever they are sorted by: reaching it
(down from the last entry, or End) or selecting it lists the next page,
which joins the rest in the order the list is sorted in. The head of the
list says "so far" meanwhile, and the options menu has *Load more* too.
Refresh, and opening a source again where it was left, list the first
page, then load the pages after it until the entry the cursor was on is
there again (five pages at most; moving the cursor meanwhile stops it).

With the focus on a folder from a drive or a media server, the info panel
lists what is in it (the first eight entries, folders first, and how many
more) in place of its icon, a moment after the focus stops there.

Waiting of any kind -- a folder on a slow server, an item opening,
sources being looked for (on the Sources tab, or when something waits
for its source; not the search at start), a picture loading -- has one sign: the dots by
the clock (over full-screen video and pictures, in that corner, beside the
time when a bar is up). Back gives up on a folder on its way and stays
put. A folder that cannot be listed says why in place of the list;
select tries again. The item that is playing is marked in the list.

The options button opens a side menu, titled with the name of the
selected item, in groups under headings that come in the same order in
every menu, from the item out to what is around it: first what can be
done with the item itself (resume, play from the beginning, mark as
watched); then **Favorites** (see [Favorites](#favorites-and-continue-watching)), **Find** (save the
search on screen, clear the filter), **Folder** (play it all in order or
shuffled, a slideshow of its pictures, load more), **View** (sort key,
order, list or grid) and **Plugin** (the settings of the plugin the folder is from, see
Settings). Within each, what is used most comes first, and what removes
something last; "..." after a name means a dialog asks something first.

What acts on the screen as a whole is a bar of buttons along the bottom of
the menu, as Kodi has it: **Search**, where the source has it, **Filter**
(lit while a filter is set), **Refresh** and, set apart while something plays behind the menus,
**Back to full screen** (*Show player* for music) and **Stop playback**. Up
from the first row, or down from the last, goes onto the bar; left and right
go along it, its name shows under it, and select runs it. A menu with
nothing but buttons (the tabs, while something plays) opens on the bar.

## Filter and search

**Filter**, a button of a folder's options menu (or Ctrl+F on a keyboard), narrows
the list on screen to the entries whose name or description hold every word
you type. A bar opens above the list and the list follows the typing; on the
console, focusing the field brings up the system keyboard. Up and down still
move in the list meanwhile. Return keeps the filter and goes back to the
list, Escape drops it (so does back, on an empty field). While a filter is
on, the head of the list says how many of the entries are shown, the options
menu has Clear filter and back clears it before it leaves the folder. A
filter belongs to its folder, survives a refresh and works in every source,
since it only looks at what is listed. Names match in any case for plain
letters; other characters have to match as typed.

**Search**, a button of the options menu (or Ctrl+S), is for sources that can ask a
backend for content that is not listed, and is only there for those. The
podcast plugin searches all of Apple Podcasts in the country you are in,
not just its chart, and SVT
Play searches its whole catalogue (shows, episodes, clips and genres), and
Pluto TV everything its region can watch (channels, films and series). A media
server searches from the folder on screen down (from its top: all of it),
for entries holding every word typed, in one of two ways:

- one that can search by title itself (MiniDLNA, Jellyfin, Plex, ...) is
  asked to, and looks in artist, album and genre too where it can;
- one that cannot (Kodi's, for one) has the folders under the one on screen
  looked through, nearest first, up to four levels deep and for at most 15
  seconds. From such a server's top Search says to open a folder first, or
  to use Filter: a server's whole library is too much to walk.

A drive (USB, extended or internal storage, the home folder on a PC)
searches its folders under the one on screen for folders and playable
files whose names hold every word, nearest first, for at most 10 seconds;
Entire filesystem only from one of its folders, not from its top.

What the backend finds is a folder of its own that sorts, filters, plays and takes
favorites like any other, and back returns to the folder, with the selection
where it was. Searching from the hits searches again; Refresh asks again. **Save search...** in the options menu of the results
keeps the search itself in Favorites (in the folder picked), named by what
was searched for: opening it there searches again, so what it lists is
always current, a page at a time where the source pages. (Not Search all
sources, which spans several.)

In Favorites, Search searches what is in the folder (and the folders in
it), or at the top all favorites: the favorites themselves by name, and
every source or folder saved there, asked from where it was saved (from
its top, when its source cannot search from there). So a folder of a few
sources is a search of just those.

## Photos

Pictures open full screen. Left / right step through the folder's
pictures; select starts and pauses a slideshow that cross-fades from one
picture to the next while slowly panning and zooming across each (Ken
Burns); up / down show the caption (name, position, date, size); triangle
turns a picture a quarter. The options menu has rotation, the picture's
Favorites section, the slideshow (on / off, seconds per picture, the
transition -- pan & zoom, cross-fade, none -- and shuffle) and Close.

Pictures are shown from screen-sized copies the artwork cache makes in
the background, so a camera original is never uploaded as a 100 MiB
texture, and photos are turned upright from their EXIF orientation.

## Favorites and Continue watching

Any folder or item, from any source, can be added to **Favorites**, with
triangle or the options menu. A
favorite folder is a shortcut: it browses (and plays) through the source it
came from, so a DLNA folder works as long as that server is on the network.

The Favorites tab lists them, the latest first, under folders of your own
to sort them into, folders inside folders as deep as you like. Your
folders stay on top whatever the list is sorted by, then favorite folders,
then the rest.

Triangle opens a folder picker, a file dialog in the middle of the screen:
the path to a folder of favorites, the folders in it (*..* goes up;
select goes into one, back comes out), and **New folder**, **Cancel** and
**OK**. OK saves into the folder on screen. It opens in the folder the
last favorite went to, on OK, so saving the next one there is triangle
then select. On a favorite already, triangle removes it. A source added
from the list of sources keeps its logo.

Every options menu runs in the same order, so that what is wanted most is
the fewest presses away: what can be done to the item in focus (*Play
from beginning*, *Mark as watched*; select plays and resumes, so neither
has a row), its **Favorites** section, **Find** (*Save search...*, *Clear
filter*), the **Folder** (*Play all*, *Shuffle all*, *Slideshow*, *Load
more*), **View** (*Sort by*, *Order*, *Display as*) and the plugin's
settings; then the bar of buttons (search, filter, refresh; back to full screen
and stop, while something plays), one press up from the top, so *Stop
playback* is up, then left.

The **Favorites** section is the same wherever it is, under the name of
what is in focus ("..." means a dialog asks first):

| In focus | Favorites section |
|---|---|
| anything not in Favorites | *Add...* (the folder picker) |
| a favorite (or a saved search) | *Move...* (the folder picker, on where it is), *Rename...* (its name in Favorites), *Remove* |
| a folder of yours | *Move...*, *Rename...*, *Delete* |

In the Favorites tab the section also has *New folder...* (made in the
folder on screen), just before *Remove* or *Delete*. Favorites are the
library's own, so there is no Refresh there, nor Search; Filter works as
anywhere.

*Delete* (and triangle on a folder of yours) removes everything in the
folder from your favorites as well, the folders inside it included; it
asks first, unless the folder is empty. Moving a favorite keeps its resume
point and watched mark.

Videos (and audio longer than 20 minutes) remember where they were
stopped. Playing one again from a folder asks whether to resume (from
Continue watching it resumes at once), unfinished items show a progress
bar on their art and gather under **Continue watching**, and anything
played past 92% is marked watched with a tick. A video without artwork of
its own gets a snapshot of the frame it was stopped on, so its card shows
where you left off. Moving to the next item in a folder resumes it without
asking. All of this, and what was played lately and the sources seen, is
stored in `library.xml` in the cache directory. The copy that loaded at
the last start is kept beside it as `library.xml.bak` (and `settings.ini`
as `settings.ini.bak`): a library cut short by a power cut or a full disk
is moved aside as `library.xml.broken` and the backup used instead.

## Playing

Playback starts full screen. Back leaves full screen without stopping, as
in Kodi: the menus fade in over the video, which plays on behind them as
it is, under a shade that keeps them readable (on Home the video takes
the place of the banner's picture), and can be used as ever while it
plays on (music too, its visualizer behind them). It keeps moving through
the folder it was started from, wherever the menus are by then, and on
past its Load more: the next page is fetched as the last item listed
starts (so Up next shows what follows), and comes after it in the list
too when that folder is on screen.

What plays is in the bottom right corner, with its time and progress (and
a station's song under its name); Home's first
row, **Now playing**, holds its card. The way back to full screen is the
way out of it: back, step by step (from a list to Home, from the rows to
the video), as on any remote; or selecting the
Now playing card or the item that is playing, or the options menu's
**Back to full screen** button. The stop button
of the controls, holding back in full screen (a bar fills while it is held;
let go before it is full and it is back to the menus), the options menu's **Stop
playback** button, a remote's stop key or X on a keyboard stops it.

The bar along the bottom has the title and, on the right, elapsed and total
time; under them one line across the bar (chapter, description); then the
controls, and on the right the tracks being played.
Its top edge
is the timeline, with the played part in the accent colour,
what a network stream has buffered ahead in a lighter shade, and a knob at
the playhead. Seeking shows the jump ("+30 s") in a bubble on the knob, a
paused video shows a large pause badge, and streams that cannot seek are
marked LIVE and have no timeline.

Audio-only playback shows a now-playing card (cover art, title, the song a
radio station says is on or a file's own artist and title, track,
progress, what plays next) in frosted glass over a visualizer drawn with
OpenGL: an aurora night sky, the spectrum as a mirrored mountain range on
the horizon (bass at the edges, treble in the middle) with its reflection,
and a perspective grid floor that rolls faster with louder music and
flashes on beats. mpv has no PCM tap, so the player has it render a small
`showfreqs` spectrum into an offscreen framebuffer and reads the bars back;
mpv keeps those frames in step with what is audible.

The last row of the bar (and of the now-playing card) is the **controls**,
a button each: previous item, play / pause, next item and stop; audio
track and subtitles, each where there is a choice, picked from a list;
shuffle and repeat (all / one). Select puts the focus on them, on play /
pause: left and right then go along them, select presses the one in focus,
and what that one is (the name of the previous or next item, what a track
is set to) stands beside the row. Back takes the focus off them again.
Without the focus the keys steer playback directly: left and right seek,
up and down seek five minutes on or back.

When an item starts, the thin bar along the top (below) shows it for five
seconds -- unless it was started from the bar's own buttons, which then
stay up as they were. The video bar comes up by itself when it pauses or
plays on, and with options, and goes again five seconds after the last
key. Brought up with select, for its buttons, it stays until back (or
options) sends it away; once its buttons start another item or play on
from a pause, it goes by itself again. Select does not pause: a second
press, on play / pause, does. A seek with the bar away shows on a thin bar
along the top instead -- the title, the time, the timeline and where the
seek lands (a live stream: LIVE, no timeline) -- which goes three seconds
after the last seek. Artwork, where an item has any, is at the left of the
bar, as tall as its rows.

Holding (or repeatedly pressing) left / right seeks faster and faster: 10 s
steps, then 30 s, a minute, two and five. Files with chapters show them
as notches on the timeline and by name in the bar, and L1 / R1 skip by
chapter (going on to the previous / next item past either end).

Over the last 15 seconds of an episode an **Up next** card counts down
to the next item in the folder; select plays it at once, back waves it
away and the player then stops at the end.

An item that fails to open while going through a folder is skipped.

## Settings

Settings, the last of the tabs, lists the settings right under the tab:
down from the tab into the list, left and right change the one in focus
(select steps it on), and what it does is shown beside the list. Select on
a setting with many choices (a language, a plugin's country) lists them
all. They are grouped as playback, screen, library, a section for each
plugin that has settings of its own, and diagnostics. A plugin's settings
are also in the options menu of anything that is the plugin's (its source
in the list of sources, its folders, a favorite from it), as **Plugin** >
*name* **settings**: a menu of their own, and a folder on screen is listed
again when they have changed. The others: whether the next episode plays
by itself, the preferred audio and subtitle language (a matching track is
picked when a file opens), the screensaver delay, night mode (dynamic
range compression: dialogue up, explosions down), forgetting Continue
watching (which asks first) and **Show input** (every key and button as it
arrives, in a corner of the screen and the log, also those nothing reacts
to: for finding out what a TV remote sends; `JTPLAY_INPUT_LOG=1` turns it
on from the start). These and repeat and shuffle are kept in
`settings.ini` in the cache directory; so are picture scaling (`fit`),
audio delay (`audio_delay`) and subtitle size (`sub_scale`), which have no
menu and are set there.

After three minutes (see [Settings](#settings)) without input, and no media playing
(video, audio or a slideshow), the screen dims to a slowly drifting clock;
the first key press only wakes it.

## Controls

Keyboard, game controller (any pad SDL knows, and the DualShock 4 on a PS4)
and media remote do the same things: each button below is the same button
whichever device it is on, and does the same kind of thing in every view.
The UI shows no button hints; the options button is the way into everything
that is not on the d-pad.

| Button      | Controller            | Keyboard          | Remote (HDMI-CEC)       |
|-------------|-----------------------|-------------------|-------------------------|
| directions  | d-pad, left stick     | arrows            | arrows                  |
| select      | cross (A)             | Return            | OK                      |
| back        | circle (B)            | Backspace         | back                    |
| options     | options (start)       | Menu, F4, F10     | options, menu (F4), disc menu (F10); OK held |
| square      | square (X)            | Space             |                         |
| triangle    | triangle (Y)          | T, Tab            |                         |
| previous / next | L1 / R1           |                   |                         |
| page / channel  |                   | PageUp / PageDown | channel up / down       |
| first / last    | L2 / R2           | Home / End        |                         |
| leave       | back (select)         | Escape            |                         |
| stop        |                       | X                 | stop                    |

| Button          | Home                        | Lists, menus, Settings            | Playing (full screen)                       | Photos             |
|-----------------|-----------------------------|-----------------------------------|---------------------------------------------|--------------------|
| up / down       | between rows; tabs above    | move (lists and menus wrap; up from the top of the favorites or the list of sources: the tabs) | seek +5 / -5 min                            | caption            |
| left / right    | along a row (or the tabs)   | left: options, right: the scroll bar (up / down: a page); grid: along the row, then the same; menu, Settings: change the value | seek (speeds up); on the controls: along them | previous / next |
| select          | open / play                 | open / play / choose              | onto the controls, on play / pause; there: press the button; up next: play now | slideshow on / off |
| back            | first card; full screen*    | back (a source's top: its place in the list of sources; that list, and the top of the favorites: the tabs); closes a menu; folder picker: up a folder, at the top Cancel | off the controls; else the menus, playing on; held: stop; up next: dismiss | close |
| options         | options for the card        | options menu; closes a menu       | info bar / away                             | photo menu         |
| square          | look for sources again      | next sort key                     | play / pause                                | slideshow on / off |
| triangle        | add to / remove from Favorites | add to Favorites (folder picker) / remove; a folder of yours: delete | the menus, playing on          | rotate             |
| previous / next | a page of rows              | page up / down                    | previous / next chapter or item             | previous / next    |
| page / channel  | a page of rows              | page up / down                    | up: next item; down: previous item          | up: next; down: previous |
| first / last    | first / last in the row     | first / last                      | on the controls: first / last button        | first / last       |
| leave           | as back                     | as back                           | the menus, playing on                       | close              |
| stop            | stop*                       | stop*                             | stop                                        | stop*; else close  |

\* While something plays behind the menus.

L1 / R1 and PageUp / PageDown are the same thing in lists (a page up, a page
down) and opposite things where there is a previous and a next: L1 is
previous and R1 next, by their place on the pad, while channel up (which
arrives as PageUp) is next and channel down previous, as channels go.

A media remote's (or keyboard's) play/pause, pause, stop and previous/next
keys work on playback wherever it is, also over an open menu or a text
field; with nothing playing, in the photo viewer they are the slideshow's
(play / pause, previous / next picture, close). Its rewind / fast forward
(as left / right in full screen, 10 s steps behind the menus), audio (the
next audio track) and subtitle (the next subtitle track, F1 on a keyboard)
keys work on playback too. Its menu (or display) key arrives as F4 and is
options, as the disc menu key (F10) is: in full screen, that shows or hides
the bar. Since not every remote has an options key, nor every TV passes it
on, holding OK (Return) for a moment is options too -- until an options
key has been pressed: from then on, for the session, OK acts the moment it
is pressed rather than when it is let go. What a TV remote
connected over HDMI-CEC sends depends on the console and the TV; Settings
> Show input shows it.

Held directions repeat. Ctrl+Q quits, Ctrl+F filters the folder on screen
and Ctrl+S searches the source (on the list of sources: all of them). The
mapping lives in `src/gamepad.cpp` and `RmlSDL::ConvertKey`.

## TV4 Play: signing in

TV4 Play plays only for a signed-in account, even what is free (a free
account will do). There is no sign-in from a TV yet, so the plugin uses the
token the website keeps, as svtplay-dl does:

1. Sign in at tv4play.se in a computer's browser.
2. Open the developer tools (F12), then Application (Storage in Firefox),
   Cookies, `https://www.tv4play.se`, and copy the value of
   `tv4-refresh-token`: a long text starting with `ey`.
3. On a PC, paste it under Settings, TV4 Play, Sign-in token. On a console,
   put this line in a file `settings.ini` in the folder of your own
   plugins (see [Plugins](../README.md#plugins); the log names it at start) over FTP, then press
   square on Home:

       tv4play.token=ey...

The token lasts for months; when TV4 stops accepting it, the plugin says so,
and a new one goes in the same way. Left or right on the setting signs out
(and removing the line from the file, for good).

If the build's libcurl has no default CA bundle, point it at one with the
`SSL_CERT_FILE` (or `CURL_CA_BUNDLE`) environment variable, otherwise https
requests fail with a certificate error.

## SMB shares

SMB servers (Windows file sharing, as Samba, most NAS and macOS speak it)
are found by themselves, the same way media servers are: one that
announces itself on the network (mDNS, `_smb._tcp`) shows among the
network servers under its own name, with nothing to set up. Its shares are
its top folders; in them it lists, plays and shows pictures like a drive,
and a folder's `cover.jpg` (`folder.jpg`, ...) is the art of the tracks
beside it.

Things to know:

- Shares are read as a guest until the server is given a user name and
  password. Where guests are turned away (a share, or a server's list of
  shares), the sign-in dialog comes up by itself: the user name and the
  password together, with OK and Cancel. Select on a field types into it
  (on a console, with the system keyboard); finishing the user name goes
  on to the password, and finishing the password signs in. Up and down go
  between the fields and the buttons; back cancels, which leaves the
  folder saying why it did not load, and select there asks again. A
  sign-in that is not accepted says so in the dialog, with the name kept.
  A user of a domain is typed `DOMAIN\user`; an account without a
  password signs in with the field left empty.
- A sign-in is for the whole server, and kept in `settings.ini` (as
  `smb.<host>.user` and `smb.<host>.password`), the password as typed: as
  private as that file is. Use an account that can only read. To sign in
  as someone else, or as a guest again, take those two lines out (with
  jtplay closed).
- A server is found only if it announces itself. Samba does with Avahi
  running, Synology, QNAP and TrueNAS do by default, macOS does with File
  Sharing on; Windows does not, so its shares are not found.
- A picture is read whole before it is shown; one over 24 MiB is not shown.
- A server that stops answering is waited for 15 seconds at most.

## Playback engine

Playback is libmpv's: mpv opens the URL, decodes and plays the audio, and
draws the video with its OpenGL renderer under the UI. Audio-only items get
the visualizer (`src/visualizer.cpp`) behind the now-playing card. Extra mpv
options can be given for testing or tuning, and mpv's log made more verbose:

    JTPLAY_MPV="hwdec=auto-safe profile=high-quality" JTPLAY_MPV_LOG=v ./jtplay
