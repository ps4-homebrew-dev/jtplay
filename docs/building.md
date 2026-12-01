# Building

## Dependencies

SDL2, SDL2_image, RmlUi 6.2+, libmpv, tinyxml2, QuickJS, libcurl and
OpenSSL.

SMB support is optional and needs libsmb2 6+ and libmicrodns (both in
pacbrew). Without them CMake prints "SMB support: OFF" and builds the rest.

## PC

    cmake -S . -B build && cmake --build build
    ./build/jtplay -a assets

This also builds `jtplay-plugin`, for running plugins without the app (see
[plugins.md](plugins.md#testing-a-plugin)). If your compiler warns about
something and the build fails, add `-DJTPLAY_WERROR=OFF`.

## PS4

With the ps4-homebrew-dev SDK:

    source $PS4_HOMEBREW_SDK/toolchain/orbis.sh
    cmake -S . -B build-ps4 -DCMAKE_TOOLCHAIN_FILE=$PS4_HOMEBREW_SDK/toolchain/orbis.cmake
    cmake --build build-ps4

The package ends up as `build-ps4/IV0000-BREW04327_00-JTPLAY0000000000.pkg`.

About the package:

- It is a media app, not a game (category `gdc`). That makes a PS5 pass the
  remote's play, pause, stop and seek keys on to it.
- Its files (`settings.ini`, `library.xml`, the artwork cache) live in
  `/download0`. This needs the SDL port's
  `0006-ps4-SDL2main-the-XDG-base-directories-in-download0` patch. Without
  it, files go to `common_temp`, which all homebrew shares.
- Older builds that were set up as a game kept their files in `/temp0`,
  which a media app cannot read. Favorites and settings start over after
  upgrading.
