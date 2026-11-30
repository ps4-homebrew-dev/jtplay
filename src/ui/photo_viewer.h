// SPDX-License-Identifier: GPL-3.0-or-later
//
// The photo viewer: pictures full screen, one at a time with left / right,
// or as a slideshow that cross-fades from one to the next and slowly pans
// and zooms across each (Ken Burns).
//
// Pictures are the artwork cache's screen-sized copies, turned upright from
// their EXIF: a camera original is never decoded on the UI thread.
//
// The markup is #photo in assets/main.rml.
#ifndef UI_PHOTO_VIEWER_H
#define UI_PHOTO_VIEWER_H

#include <functional>
#include <string>
#include <vector>

#include <RmlUi/Core.h>

#include "browse/source.h"

namespace ui {

class PhotoViewer {
public:
  enum class Effect { KenBurns, Fade, None, Count };
  struct Settings {       // kept in settings.ini
    int interval = 6;     // seconds per picture
    Effect effect = Effect::KenBurns;
    bool shuffle = false;
  };
  // What it needs from the app.
  struct Hooks {
    std::function<void(const std::string& uri)> load;  // queue a screen copy
    std::function<void(const std::string& path)> show; // a texture now in use
    std::function<void(const std::string& text, const char* icon)> toast;
    std::function<void()> options;                     // the options key
    // Closed while 'id' was on screen.
    std::function<void(const std::string& id)> closed;
  };

  // Setup: its variables in the data model.
  void Bind(Rml::DataModelConstructor& ctor, Hooks hooks);

  // 'photos' are the pictures to step through, 'index' the one to start at.
  void Open(const browse::Listing& photos, int index, bool slideshow);
  void Close();
  bool IsOpen() const { return open_; }

  // Per frame: puts a picture on screen once loaded, moves the slideshow
  // on. 'held' (a menu over it) holds the slideshow and the caption.
  void Update(double now, bool held);

  // A key while open. 'transport' says whether a remote's play / pause,
  // previous / next and stop are its own: they are not while music plays
  // under the slideshow. False for a key it has no use for.
  bool HandleKey(Rml::Event& event, int key, bool transport);

  // For the options menu.
  const browse::Entry* Current() const;
  size_t Count() const { return list_.size(); }
  bool Playing() const { return playing_; }
  void SetSlideshow(bool playing);
  void Rotate();
  Settings& settings() { return settings_; }
  void StepInterval(int direction); // 0 wraps around
  void StepEffect(int direction);
  static const char* EffectName(Effect effect);

  bool Loading() const { return loading_; }
  const Rml::String& Art(int layer) const { return art_[layer]; }

private:
  void Show(int index);
  void Step(int direction);
  void ShowInfo(double seconds);

  Rml::DataModelHandle model_;
  Hooks hooks_;
  Settings settings_;
  browse::Listing list_;
  std::vector<int> rotation_; // quarter turns, per picture
  int index_ = 0;
  bool pending_ = false;      // waiting for the current picture
  bool loading_ = false;      // ... and it is not cached
  double next_at_ = 0.0;      // slideshow: when to move on
  double info_until_ = 0.0;
  int moves_ = 0;             // picks the next Ken Burns move
  // Bound to the markup. Two layers take turns: a new picture goes onto
  // the hidden one, which then comes to the front.
  bool open_ = false;
  bool info_ = false;         // caption along the bottom
  bool playing_ = false;
  bool fade_ = true;
  int front_ = 0;
  Rml::String art_[2] = {"none", "none"};  // decorators
  Rml::String anim_[2] = {"none", "none"}; // Ken Burns moves
  Rml::String rotate_ = "none";            // a transform
  bool sideways_ = false;                  // turned 90 or 270 degrees
  Rml::String name_;
  Rml::String meta_;                       // "3 / 24  ·  2024-03-01 14:22"
};

} // namespace ui

#endif
