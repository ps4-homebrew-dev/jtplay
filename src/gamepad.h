// SPDX-License-Identifier: GPL-3.0-or-later
//
// Game controller navigation. Pad input becomes the same RmlUi key presses the
// keyboard produces, so every view handles a pad like the keys it already
// knows:
//
//   d-pad, left stick     arrows (held: repeats)
//   cross / A             Return       open, play; in full screen: onto
//                                      the playback controls
//   circle / B            Backspace    back; in full screen: the menus,
//                                      playing on (held: stop)
//   square / X            Space        Home: look for sources again; lists:
//                                      next sort key; full screen: play / pause
//   triangle / Y          T, Tab       Home, lists: add to Favorites (picking
//                                      the folder) or remove from them;
//                                      full screen: the menus (Kodi's FullScreen)
//   L1 / R1               PageUp/Down  page; in full screen: previous / next
//                                      chapter or item (repeats)
//   L2 / R2               Home / End   first / last row
//   options / start       Menu         options menu
//   back / select         Escape       back; in full screen: the menus,
//                                      playing on (not on a PS4: the
//                                      system keeps SHARE)
//
// A remote's options, menu (F4) and disc menu keys, and a keyboard's menu key
// and F10, are options too (see RmlSDL::ConvertKey). So is holding OK, for
// remotes without an options key or whose TV doesn't pass it over HDMI-CEC: see
// HoldOk(). Not F1: a remote's subtitle key arrives as that.
//
// SDL turns the DualShock 4 into a game controller, so the same code serves the
// console and any pad SDL knows on a PC.
#ifndef GAMEPAD_H
#define GAMEPAD_H

#include <functional>
#include <string>

#include <SDL.h>

#include <RmlUi/Core/Input.h>

namespace Rml {
class Context;
}

namespace gamepad {

// A remote's rewind and fast forward. RmlUi has no names for them, so
// RmlSDL::ConvertKey maps them to these, which no other key produces.
inline constexpr Rml::Input::KeyIdentifier kKeyRewind = Rml::Input::KI_BROWSER_BACK;
inline constexpr Rml::Input::KeyIdentifier kKeyFastForward = Rml::Input::KI_BROWSER_FORWARD;

// A pad's L1 and R1: PageUp/PageDown everywhere but full-screen playback
// (App::ProcessEvent maps them). There L1 is previous and R1 next, while a
// remote's channel up (PageUp) is next and down previous, as in Kodi, so they
// need identifiers of their own that no key produces.
inline constexpr Rml::Input::KeyIdentifier kKeyShoulderLeft = Rml::Input::KI_F23;
inline constexpr Rml::Input::KeyIdentifier kKeyShoulderRight = Rml::Input::KI_F24;

// The options button, from any source: a pad's options/start, a held OK, a
// remote's options, menu (F4) or disc menu key, a keyboard's menu key, F4 or
// F10.
inline constexpr Rml::Input::KeyIdentifier kKeyOptions = Rml::Input::KI_APPS;

// Opens the controller subsystem and connected pads; call after SDL_Init().
// Failure only means no pads.
void Initialize();
void Shutdown();

// True if it was a controller event, which needs no further handling.
bool HandleEvent(Rml::Context* context, const SDL_Event& event);

// Once per frame, after the events: repeats the held direction, and turns
// an OK held long enough into options (kKeyOptions).
void Update(Rml::Context* context);

// The long press of OK (Return or keypad Enter; a remote's OK arrives as
// Return). The press is held back until it is clear: released within kOkHoldMs
// it was OK; held that long, Update() sends kKeyOptions and the press and
// release go nowhere. Any other press while OK is held back makes it OK,
// delivered first. Once a key that is options itself (Menu, F4, F10) has been
// seen, OK is OK at once, as on a controller.
//
// Feed every event before handling it. What to do with it:
enum class Hold {
  kPass,    // handle it as usual
  kSwallow, // drop it
  kReplay,  // handle *press (the held-back OK) first, then it as usual
};
Hold HoldOk(const SDL_Event& event, SDL_Event* press);

// Input tracing: with a callback set, every SDL input event (including ones
// nothing reacts to) is described in a line, 'press' set for a key or button
// going down or an axis or hat leaving rest. nullptr ends it. For finding out
// what a remote (over HDMI-CEC, say) sends.
void SetTrace(std::function<void(const std::string& line, bool press)> trace);
// Call for every event, before handling it.
void Trace(const SDL_Event& event);

} // namespace gamepad

#endif
