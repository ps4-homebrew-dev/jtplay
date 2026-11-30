// SPDX-License-Identifier: GPL-3.0-or-later
//
// A new picture goes onto the hidden layer, which is then brought to the
// front; the layers' opacity transition makes that a cross-fade. While the
// slideshow runs, each picture zooms and pans by one of a handful of RCSS
// animations (photo.rcss), restarted per picture.
#include "ui/photo_viewer.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "app_internal.h"
#include "artcache.h"
#include "gamepad.h"
#include "icons.h"
#include "ui/bound.h"

namespace ui {

namespace {

constexpr int kIntervals[] = {3, 5, 6, 8, 12, 20, 30};
constexpr int kIntervalCount = (int)(sizeof(kIntervals) / sizeof(kIntervals[0]));
// Distinct moves (keyframes kb0..kb4 in photo.rcss). An odd number, so a
// layer never gets the same one twice in a row: an animation property set
// to the value it already has would not start again.
constexpr int kKenBurnsMoves = 5;
constexpr double kInfoSec = 4.0;

const char* ArtName(int layer) { return layer ? "photo_art1" : "photo_art0"; }
const char* AnimName(int layer) { return layer ? "photo_anim1" : "photo_anim0"; }

std::string UriOf(const browse::Entry& e) { return e.uri.empty() ? e.image : e.uri; }

} // namespace

void PhotoViewer::Bind(Rml::DataModelConstructor& ctor, Hooks hooks) {
  hooks_ = std::move(hooks);
  ctor.Bind("photo", &open_);
  ctor.Bind("photo_info", &info_);
  ctor.Bind("photo_playing", &playing_);
  ctor.Bind("photo_fade", &fade_);
  ctor.Bind("photo_front", &front_);
  ctor.Bind("photo_art0", &art_[0]);
  ctor.Bind("photo_art1", &art_[1]);
  ctor.Bind("photo_anim0", &anim_[0]);
  ctor.Bind("photo_anim1", &anim_[1]);
  ctor.Bind("photo_rotate", &rotate_);
  ctor.Bind("photo_sideways", &sideways_);
  ctor.Bind("photo_name", &name_);
  ctor.Bind("photo_meta", &meta_);
  model_ = ctor.GetModelHandle();
}

void PhotoViewer::Open(const browse::Listing& photos, int index, bool slideshow) {
  if (photos.empty())
    return;
  list_ = photos;
  rotation_.assign(list_.size(), 0);
  for (int i = 0; i < 2; i++) {
    Set(model_, ArtName(i), art_[i], Rml::String("none"));
    Set(model_, AnimName(i), anim_[i], Rml::String("none"));
  }
  Set(model_, "photo", open_, true);
  Set(model_, "photo_fade", fade_, settings_.effect != Effect::None);
  SetSlideshow(slideshow);
  Show(std::clamp(index, 0, (int)list_.size() - 1));
  ShowInfo(kInfoSec);
}

void PhotoViewer::Close() {
  if (!open_)
    return;
  const std::string id = index_ < (int)list_.size() ? list_[index_].id : std::string();
  Set(model_, "photo", open_, false);
  Set(model_, "photo_playing", playing_, false);
  Set(model_, "photo_info", info_, false);
  pending_ = false;
  loading_ = false;
  list_.clear();
  // Let the textures go.
  for (int i = 0; i < 2; i++)
    Set(model_, ArtName(i), art_[i], Rml::String("none"));
  if (hooks_.closed)
    hooks_.closed(id);
}

const browse::Entry* PhotoViewer::Current() const {
  return index_ < (int)list_.size() ? &list_[index_] : nullptr;
}

// Makes 'index' the current picture. It goes on screen once its screen
// copy is ready (at once if cached); until then the previous one stays up,
// so stepping quickly through a folder never flashes black.
void PhotoViewer::Show(int index) {
  const int n = (int)list_.size();
  if (n == 0)
    return;
  index_ = (index % n + n) % n;
  const browse::Entry& e = list_[index_];

  Set(model_, "photo_name", name_, Rml::String(appdetail::DisplayName(e)));
  std::string meta = std::to_string(index_ + 1) + " / " + std::to_string(n);
  const std::string date = appdetail::FormatDate(e.date, true);
  if (!date.empty())
    meta += "  ·  " + date;
  const std::string size = appdetail::FormatSize(e.size);
  if (!size.empty())
    meta += "  ·  " + size;
  Set(model_, "photo_meta", meta_, Rml::String(meta));

  const int turns = rotation_[index_];
  Set(model_, "photo_rotate", rotate_,
      turns ? Rml::String("rotate(" + std::to_string(turns * 90) + "deg)") : Rml::String("none"));
  Set(model_, "photo_sideways", sideways_, (turns & 1) != 0);

  pending_ = true;
  loading_ = false;

  // The neighbours first: the art thread takes the newest request first,
  // so the picture asked for last -- this one -- comes before them.
  if (n > 1 && hooks_.load) {
    hooks_.load(UriOf(list_[(index_ + 1) % n]));
    hooks_.load(UriOf(list_[(index_ + n - 1) % n]));
  }
  Update(appdetail::Now(), false);
}

void PhotoViewer::Step(int direction) {
  const int n = (int)list_.size();
  if (n == 0)
    return;
  int next = index_ + direction;
  if (settings_.shuffle && playing_ && n > 2 && direction > 0)
    next = index_ + 1 + std::rand() % (n - 1); // anything but the one showing
  Show(next);
}

// A quarter turn clockwise, remembered for as long as the viewer is open.
void PhotoViewer::Rotate() {
  if (index_ >= (int)rotation_.size())
    return;
  rotation_[index_] = (rotation_[index_] + 1) % 4;
  Show(index_);
}

void PhotoViewer::SetSlideshow(bool playing) {
  Set(model_, "photo_playing", playing_, playing);
  next_at_ = appdetail::Now() + settings_.interval;
  if (!playing) {
    // Hold the picture where the move has got to rather than snapping
    // back: a paused slideshow is for looking at.
    for (int i = 0; i < 2; i++)
      Set(model_, AnimName(i), anim_[i], Rml::String("none"));
  }
}

void PhotoViewer::StepInterval(int direction) {
  int i = 0;
  while (i < kIntervalCount - 1 && kIntervals[i] < settings_.interval)
    i++;
  i = direction == 0 ? (i + 1) % kIntervalCount
                     : std::clamp(i + (direction < 0 ? -1 : 1), 0, kIntervalCount - 1);
  settings_.interval = kIntervals[i];
  next_at_ = appdetail::Now() + settings_.interval;
}

void PhotoViewer::StepEffect(int direction) {
  const int n = (int)Effect::Count;
  settings_.effect = (Effect)(((int)settings_.effect + (direction < 0 ? n - 1 : 1)) % n);
  Set(model_, "photo_fade", fade_, settings_.effect != Effect::None);
}

const char* PhotoViewer::EffectName(Effect effect) {
  static const char* const kNames[] = {"Pan & zoom", "Cross-fade", "None"};
  return kNames[(int)effect];
}

void PhotoViewer::ShowInfo(double seconds) {
  info_until_ = appdetail::Now() + seconds;
  Set(model_, "photo_info", info_, true);
}

void PhotoViewer::Update(double now, bool held) {
  if (!open_)
    return;

  if (pending_ && index_ < (int)list_.size()) {
    const std::string uri = UriOf(list_[index_]);
    std::string path;
    const artcache::Status status = uri.empty() ? artcache::Status::Failed
                                                : artcache::LookupScreen(uri, path);
    if (status == artcache::Status::Missing) {
      if (hooks_.load)
        hooks_.load(uri); // queues it (once)
      loading_ = true;
    } else {
      pending_ = false;
      loading_ = false;
      if (status == artcache::Status::Failed) {
        if (hooks_.toast)
          hooks_.toast("Cannot show " + appdetail::DisplayName(list_[index_]), icon::kWarning);
      } else {
        const int back = 1 - front_;
        if (hooks_.show)
          hooks_.show(path);
        // "contain": the whole picture, letterboxed, never cropped.
        Set(model_, ArtName(back), art_[back], Rml::String("image(\"" + path + "\" contain)"));
        if (playing_ && settings_.effect == Effect::KenBurns) {
          // Longer than the picture is up, so it never comes to a stop.
          char buf[64];
          std::snprintf(buf, sizeof(buf), "%ds linear-in-out kb%d",
                        settings_.interval + 3, moves_++ % kKenBurnsMoves);
          Set(model_, AnimName(back), anim_[back], Rml::String(buf));
        } else {
          Set(model_, AnimName(back), anim_[back], Rml::String("none"));
        }
        Set(model_, "photo_front", front_, back);
      }
      next_at_ = now + settings_.interval;
    }
  }

  if (playing_ && !pending_ && !held && now >= next_at_ && list_.size() > 1)
    Step(+1);

  if (info_ && !held && now > info_until_)
    Set(model_, "photo_info", info_, false);
}

bool PhotoViewer::HandleKey(Rml::Event& event, int key, bool transport) {
  // A remote's play / pause starts and pauses the slideshow, previous /
  // next (and rewind / fast forward) step, stop closes the viewer.
  if (transport) {
    switch (key) {
    case Rml::Input::KI_PAUSE:
    case Rml::Input::KI_MEDIA_PLAY_PAUSE: key = Rml::Input::KI_RETURN; break;
    case Rml::Input::KI_MEDIA_PREV_TRACK:
    case gamepad::kKeyRewind:             key = Rml::Input::KI_LEFT; break;
    case Rml::Input::KI_MEDIA_NEXT_TRACK:
    case gamepad::kKeyFastForward:        key = Rml::Input::KI_RIGHT; break;
    case Rml::Input::KI_X: // a keyboard's stop key
    case Rml::Input::KI_MEDIA_STOP:
      Close();
      event.StopPropagation();
      return true;
    default: break;
    }
  }

  switch (key) {
  // L1 is the previous picture and R1 the next; a remote's channel up
  // (PageUp) the next and channel down the previous, as in the player.
  case Rml::Input::KI_LEFT:
  case gamepad::kKeyShoulderLeft:
  case Rml::Input::KI_NEXT:
    Step(-1);
    next_at_ = appdetail::Now() + settings_.interval; // a manual step restarts the clock
    break;
  case Rml::Input::KI_RIGHT:
  case gamepad::kKeyShoulderRight:
  case Rml::Input::KI_PRIOR:
    Step(+1);
    next_at_ = appdetail::Now() + settings_.interval;
    break;
  case Rml::Input::KI_HOME: Show(0); break;
  case Rml::Input::KI_END:  Show((int)list_.size() - 1); break;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
  case Rml::Input::KI_SPACE: // square, the space bar: as in the player
    if (list_.size() > 1) {
      SetSlideshow(!playing_);
      if (hooks_.toast)
        hooks_.toast(playing_ ? "Slideshow" : "Slideshow paused",
                     playing_ ? icon::kPlay : icon::kPause);
    }
    break;
  case Rml::Input::KI_UP:
  case Rml::Input::KI_DOWN:
    if (info_)
      Set(model_, "photo_info", info_, false);
    else
      ShowInfo(playing_ ? kInfoSec : 1e9); // stays until dismissed, unless playing
    break;
  case Rml::Input::KI_T: // triangle: turn the picture
    Rotate();
    break;
  case gamepad::kKeyOptions:
    if (hooks_.options)
      hooks_.options();
    break;
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
    Close();
    break;
  default:
    return false;
  }
  event.StopPropagation();
  return true;
}

} // namespace ui
