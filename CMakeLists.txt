cmake_minimum_required(VERSION 3.16)

project(jtplay VERSION 1.1.0 LANGUAGES C CXX)

option(JTPLAY_WERROR "Treat compiler warnings as errors" ON)
option(JTPLAY_SMB "SMB servers as media sources (libsmb2 and libmicrodns; left out if not found)" ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SDL2 REQUIRED)
find_package(RmlUi REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(FREETYPE2 REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(SDL2_IMAGE REQUIRED IMPORTED_TARGET SDL2_image)
pkg_check_modules(TINYXML2 REQUIRED IMPORTED_TARGET tinyxml2)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)
find_path(QUICKJS_INCLUDE_DIR NAMES quickjs.h PATH_SUFFIXES quickjs)
find_library(QUICKJS_LIBRARY NAMES quickjs PATH_SUFFIXES quickjs)
if(NOT QUICKJS_INCLUDE_DIR OR NOT QUICKJS_LIBRARY)
    message(FATAL_ERROR
        "QuickJS not found (quickjs.h and libquickjs.a, each in a directory "
        "'quickjs' under include/ and lib/). See Building in README.md.")
endif()

# When this was built (SOURCE_DATE_EPOCH, if set, for a reproducible build):
# the earliest time a server's Date header may set the clock that
# certificates are checked by (see net/clock.h).
string(TIMESTAMP JTPLAY_BUILD_EPOCH "%s" UTC)

# The JavaScript plugin host, on its own: what the app and the headless
# plugin runner (and through it the tests) share.
set(JTPLAY_PLUGIN_HOST_SOURCES
    src/browse/js_http.cpp
    src/browse/js_plugin.cpp
    src/browse/js_source.cpp
    src/net/http_client.cpp
    src/plugin_cli.cpp
)

add_executable(jtplay
    src/main.cpp
    src/app.cpp
    src/app_browse.cpp
    src/app_home.cpp
    src/app_infobar.cpp
    src/app_library.cpp
    src/app_menu.cpp
    src/app_photo.cpp
    src/app_queue.cpp
    src/app_search.cpp
    src/app_settings.cpp
    src/app_sources.cpp
    src/app_favorites.cpp
    src/app_smb.cpp
    src/app_view.cpp
    src/app_art.cpp
    src/ui/sign_in_dialog.cpp
    src/ui/control_bar.cpp
    src/ui/folder_picker.cpp
    src/ui/options_menu.cpp
    src/ui/photo_viewer.cpp
    src/ui/settings_page.cpp
    src/ui/text_dialog.cpp
    src/app_watch.cpp
    src/artcache.cpp
    src/gamepad.cpp
    src/library.cpp
    src/player.cpp
    src/visualizer.cpp
    src/browse/dlna_source.cpp
    src/browse/files.cpp
    src/browse/fs_source.cpp
    ${JTPLAY_PLUGIN_HOST_SOURCES}
    src/upnp/http.cpp
    src/upnp/ssdp.cpp
    src/upnp/dlna.cpp
    src/RmlUi/RmlUi_Backend_SDL_GL3.cpp
    src/RmlUi/RmlUi_Renderer_GL3.cpp
    src/RmlUi/RmlUi_Platform_SDL.cpp
)

target_compile_options(jtplay PRIVATE -Wall)
if(JTPLAY_WERROR)
    target_compile_options(jtplay PRIVATE -Werror)
endif()
# SMB: libsmb2 6 or later (its share listing changed shape before that) and
# libmicrodns, both in pacbrew. Without them the app is built without SMB.
set(JTPLAY_HAVE_SMB OFF)
if(JTPLAY_SMB)
    pkg_check_modules(SMB2 IMPORTED_TARGET libsmb2>=6)
    pkg_check_modules(MICRODNS IMPORTED_TARGET microdns)
    if(SMB2_FOUND AND MICRODNS_FOUND)
        set(JTPLAY_HAVE_SMB ON)
        target_sources(jtplay PRIVATE src/smb/smb.cpp src/browse/smb_source.cpp)
        target_compile_definitions(jtplay PRIVATE JTPLAY_SMB=1)
        target_link_libraries(jtplay PRIVATE PkgConfig::SMB2 PkgConfig::MICRODNS)
    endif()
endif()
message(STATUS "SMB support: ${JTPLAY_HAVE_SMB}")
target_compile_definitions(jtplay PRIVATE JTPLAY_VERSION="${PROJECT_VERSION}"
                           JTPLAY_BUILD_EPOCH=${JTPLAY_BUILD_EPOCH})
# Antialiasing of the UI's edges (rounded corners, curves): the renderer's
# default of 2 samples leaves them visibly stepped. Clamped to what the
# driver supports (RmlUi_Renderer_GL3.cpp).
target_compile_definitions(jtplay PRIVATE RMLUI_NUM_MSAA_SAMPLES=4)
target_include_directories(jtplay PRIVATE ${QUICKJS_INCLUDE_DIR} src)

target_link_libraries(jtplay PRIVATE
    SDL2::SDL2
    SDL2::SDL2main
    RmlUi::Core
    PkgConfig::FREETYPE2
    PkgConfig::MPV
    PkgConfig::SDL2_IMAGE
    PkgConfig::TINYXML2
    PkgConfig::CURL
    PkgConfig::OPENSSL
    Threads::Threads
    ${QUICKJS_LIBRARY}
    ${ORBIS_LIBRARIES}
    m
)

# jtplay-plugin: the plugin runner as a program of its own ("jtplay --plugin"
# without the window, the player and their libraries), for trying plugins
# out on a PC. Not for the console: there is nowhere to run it.
if(NOT ORBIS)
    add_executable(jtplay-plugin ${JTPLAY_PLUGIN_HOST_SOURCES})
    target_compile_options(jtplay-plugin PRIVATE -Wall)
    if(JTPLAY_WERROR)
        target_compile_options(jtplay-plugin PRIVATE -Werror)
    endif()
    target_compile_definitions(jtplay-plugin PRIVATE
        JTPLAY_PLUGIN_TOOL JTPLAY_VERSION="${PROJECT_VERSION}"
        JTPLAY_BUILD_EPOCH=${JTPLAY_BUILD_EPOCH})
    target_include_directories(jtplay-plugin PRIVATE ${QUICKJS_INCLUDE_DIR} src)
    target_link_libraries(jtplay-plugin PRIVATE
        PkgConfig::TINYXML2 PkgConfig::CURL PkgConfig::OPENSSL
        Threads::Threads ${QUICKJS_LIBRARY} m)

    # Tests (ctest): the parts that need neither a window nor the network,
    # and every bundled plugin loading and describing its sources offline.
    enable_testing()
    add_executable(jtplay-tests
        tests/unit_tests.cpp
        src/library.cpp
        src/browse/dlna_source.cpp
        src/browse/files.cpp
        src/browse/fs_source.cpp
        src/upnp/dlna.cpp
        src/upnp/ssdp.cpp
        src/upnp/http.cpp
        src/net/http_client.cpp
    )
    target_compile_options(jtplay-tests PRIVATE -Wall)
    if(JTPLAY_WERROR)
        target_compile_options(jtplay-tests PRIVATE -Werror)
    endif()
    target_include_directories(jtplay-tests PRIVATE src)
    target_link_libraries(jtplay-tests PRIVATE
        PkgConfig::TINYXML2 PkgConfig::CURL PkgConfig::OPENSSL Threads::Threads)
    add_test(NAME unit COMMAND jtplay-tests ${CMAKE_CURRENT_BINARY_DIR})

    file(GLOB JTPLAY_BUNDLED_PLUGINS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/*.js)
    foreach(plugin ${JTPLAY_BUNDLED_PLUGINS})
        get_filename_component(name ${plugin} NAME_WE)
        add_test(NAME plugin-${name} COMMAND jtplay-plugin --plugin ${plugin})
        set_tests_properties(plugin-${name} PROPERTIES
            PASS_REGULAR_EXPRESSION "\"key\": \"js:${name}/"
            FAIL_REGULAR_EXPRESSION "error")
    endforeach()
endif()

if(ORBIS)
    pkg_check_modules(EGL REQUIRED egl)
    pkg_check_modules(GL REQUIRED gl)
    pkg_check_modules(VULKAN REQUIRED vulkan)

    # The package's version ("XX.YY" in param.sfo) from the git tag: v0.8 is
    # 00.08, v1.12 is 01.12. A tag build on GitHub names its tag; elsewhere
    # the nearest tag before HEAD (run cmake again after tagging), or 00.00
    # where there is none (a shallow clone).
    if("$ENV{GITHUB_REF_TYPE}" STREQUAL "tag")
        set(JTPLAY_TAG "$ENV{GITHUB_REF_NAME}")
    else()
        execute_process(COMMAND git describe --tags --abbrev=0
                        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                        OUTPUT_VARIABLE JTPLAY_TAG OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET)
        # Configured again when a tag comes or HEAD moves, so a build after
        # tagging is named after the tag.
        execute_process(COMMAND git rev-parse --absolute-git-dir
                        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                        OUTPUT_VARIABLE git_dir OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET)
        if(git_dir)
            foreach(ref HEAD refs/tags packed-refs)
                if(EXISTS ${git_dir}/${ref})
                    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${git_dir}/${ref})
                endif()
            endforeach()
        endif()
    endif()
    # The package is named after it too: jtplay-v0.08.pkg.
    set(major 0)
    set(minor 0)
    if(JTPLAY_TAG MATCHES "^v?([0-9]+)\\.([0-9]+)")
        math(EXPR major "${CMAKE_MATCH_1}" OUTPUT_FORMAT DECIMAL)
        math(EXPR minor "${CMAKE_MATCH_2}" OUTPUT_FORMAT DECIMAL)
    endif()
    if(minor LESS 10)
        set(minor "0${minor}")
    endif()
    set(JTPLAY_VERSION_NAME "${major}.${minor}")
    if(major LESS 10)
        set(major "0${major}")
    endif()
    set(JTPLAY_PKG_VERSION "${major}.${minor}")
    message(STATUS "jtplay: package version ${JTPLAY_PKG_VERSION}, jtplay-v${JTPLAY_VERSION_NAME}.pkg (tag '${JTPLAY_TAG}')")

    file(COPY ${CMAKE_SYSROOT}/usr/etc/ca-bundle.crt DESTINATION ${CMAKE_CURRENT_SOURCE_DIR})

    # A non-game application ("gdc"), which a PS5 running it as a PS4 app
    # treats as a media app: only that gets the remote's media keys there.
    # A non-game has no /temp0 (temporary data, games only), so it asks for
    # download data instead, mounted at /download0, where SDL2main puts the
    # XDG base directories (the cache, settings and library: see README).
    # Its size is in MiB; 1 GiB is the most param.sfo allows.
    set(JTPLAY_CONTENT_ID IV0000-BREW04327_00-JTPLAY0000000000)
    orbis_add_pkg(jtplay
        TITLE jtplay
        TITLE_ID BREW04327
        CONTENT_ID ${JTPLAY_CONTENT_ID}
        VERSION ${JTPLAY_PKG_VERSION}
        CATEGORY gdc
        DOWNLOAD_DATA_SIZE 1024
        # 0x2 | 0x10000 (7 CPU mode) | 0x800000 (PS4 Pro mode)
        ATTRIBUTE 8454146
        ASSETS sce_sys assets fonts plugins ca-bundle.crt
        MODULES libEGL.so.1 libGL.so.1 libgallium-${EGL_VERSION}.so libvulkan.so.1
    )

    # Create a symlink to the pkg with a nicer name
    set(JTPLAY_PKG ${CMAKE_CURRENT_BINARY_DIR}/jtplay-v${JTPLAY_VERSION_NAME}.pkg)
    add_custom_command(OUTPUT ${JTPLAY_PKG}
        COMMAND ${CMAKE_COMMAND} -E create_symlink ${JTPLAY_CONTENT_ID}.pkg ${JTPLAY_PKG}
        DEPENDS jtplay_pkg ${CMAKE_CURRENT_BINARY_DIR}/${JTPLAY_CONTENT_ID}.pkg
        VERBATIM)
    add_custom_target(jtplay_named_pkg ALL DEPENDS ${JTPLAY_PKG})
endif()
