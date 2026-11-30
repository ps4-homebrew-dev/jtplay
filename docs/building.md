# Building jtplay

## What it needs

- SDL2 and SDL2_image
- RmlUi 6.2 or later
- libmpv
- tinyxml2
- [QuickJS](https://bellard.org/quickjs/)
- libcurl and OpenSSL
- For SMB shares (optional): libsmb2 6 or later, and libmicrodns. Both are
  in pacbrew. Without them, CMake prints "SMB support: OFF" and builds
  the rest.

## On a PC

    cmake -S . -B build && cmake --build build
    ./build/jtplay -a assets

This also builds `jtplay-plugin`, which runs a plugin without the app (see
[plugins.md](plugins.md#trying-a-plugin-without-the-app)).

If your compiler warns about things the code isn't kept clean of, add
`-DJTPLAY_WERROR=OFF`.

## For the PS4

With the ps4-homebrew-dev SDK:

    source $PS4_HOMEBREW_SDK/toolchain/orbis.sh
    cmake -S . -B build-ps4 -DCMAKE_TOOLCHAIN_FILE=$PS4_HOMEBREW_SDK/toolchain/orbis.cmake
    cmake --build build-ps4

This makes `build-ps4/IV0000-BREW04327_00-JTPLAY0000000000.pkg`.

### About the package

- **It is a media app, not a game** (param.sfo category `gdc`). A PS5
  then hands it the remote's play, pause, stop, previous / next and seek
  keys, which it keeps from games.
- **Its files live in the title's download data**, `/download0` (1 GiB).
  That is where the artwork cache, `settings.ini` and `library.xml` go.
  Artwork may use up to 512 MiB, so the library always has room.
- `/download0` is set up by SDL2main, which needs the SDL port's
  `0006-ps4-SDL2main-the-XDG-base-directories-in-download0` patch. Without
  it, files go to `common_temp`, which all homebrew shares.
- Versions built as a game kept their files in `/temp0`. A media app
  cannot reach that, so favorites, resume points and settings start over
  after the switch.

## Icons

The UI's icons come from [Lucide](https://lucide.dev) (ISC licence, see
`fonts/LICENSE-lucide.txt`).

- `fonts/lucide.ttf` holds only the icons in use, nudged down to sit
  centred in text.
- It loads as a fallback font, so an icon is just a character in any
  string (`src/icons.h`).
- A plugin names its icon with an emoji; jtplay shows the matching Lucide
  icon where there is one.
