// SPDX-License-Identifier: GPL-3.0-or-later
//
// The info bar over playback: title, timeline and seeking, the up-next card,
// track switching, and the playback controls (ui::ControlBar).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <random>
#include <unordered_set>
#include "app.h"
#include "app_internal.h"
#include "gamepad.h"
#include "icons.h"

using namespace appdetail;

namespace {

// Up next: the card shows over the last this many seconds of a video long
// enough to be an episode.
constexpr int64_t kUpNextSec = 15;
constexpr int64_t kUpNextMinDurationSec = 5 * 60;
// Up and down: one large step.
constexpr int64_t kSeekLargeSec = 5 * 60;

const char* RepeatName(int repeat) {
  static const char* const kNames[] = {"Off", "All", "One"};
  return kNames[repeat];
}

// Index of the next track after the one with id 'current' in 'direction',
// wrapping around; 'current' not found counts as before the first.
template <typename T>
size_t NextTrack(const std::vector<T>& tracks, int current, int direction) {
  size_t i = 0;
  while (i < tracks.size() && tracks[i].stream_index != current)
    i++;
  if (i == tracks.size())
    return direction > 0 ? 0 : tracks.size() - 1;
  return (i + tracks.size() + (direction > 0 ? 1 : -1)) % tracks.size();
}

} // namespace

// The focus onto the buttons of the bar (or of the now-playing card),
// which select asks for; the bar comes with it, and stays until back
// sends it away (see App::Update).
void App::ShowControls() {
  info_deadline_ = Now() + kWatchInfoSec;
  info_stay_ = true;
  Set("info_visible", bind_info_visible_, true);
  FocusControls(true);
}

// The bar, for a while (longer): back to full screen, a pause, a track
// picked with a remote's key, the options key. Up already, it is left as it is, a while longer
// (and if select brought it up, it stays). The focus is left where it is,
// which with the bar away is not on its buttons, so the keys go on
// steering playback.
void App::PeekWatchInfo() {
  info_deadline_ = Now() + kWatchInfoSec;
  if (!bind_info_visible_)
    info_stay_ = false;
  Set("info_visible", bind_info_visible_, true);
}

// Away with the bar, and the focus off its buttons. (The now-playing card
// stays; only the focus goes.)
void App::HideWatchInfo() {
  info_stay_ = false;
  Set("info_visible", bind_info_visible_, false);
  FocusControls(false);
}

void App::ShowSeek() {
  if (bind_watch_audio_ || bind_info_visible_) {
    PeekWatchInfo(); // (the card, or the bar that is up, shows it)
    return;
  }
  seekbar_deadline_ = Now() + kSeekBarSec;
  Set("seekbar_visible", bind_seekbar_visible_, true);
}

// One step of a seek, back (-1) or on (+1). A run of them in one direction
// (a held button, a button pressed again and again) speeds up: 10 s steps
// at first, then 30 s, a minute, two, five. 'large': five minutes at once.
void App::SeekStep(int sign, bool large) {
  if (!player_->CanSeek())
    return;
  if (Now() > seek_bubble_until_ || (seek_accum_us_ < 0) != (sign < 0)) {
    seek_accum_us_ = 0;
    seek_run_ = 0;
  }
  const int64_t step_s =
    large ? kSeekLargeSec : kSeekSteps[std::min(seek_run_, kSeekStepCount - 1)];
  seek_run_++;
  const int64_t delta = sign * step_s * 1000000;
  player_->SeekRelative(delta);
  // How far this run of presses has jumped, Kodi style ("+30 s"), in a
  // bubble that rides on the knob.
  seek_accum_us_ += delta;
  seek_bubble_until_ = Now() + 1.5;
  const int64_t secs = std::llabs(seek_accum_us_) / 1000000;
  char label[48];
  if (secs >= 60 && secs % 60 == 0)
    std::snprintf(label, sizeof(label), "%s %c%lld min",
                  seek_accum_us_ < 0 ? icon::kRewind : icon::kForward, seek_accum_us_ < 0 ? '-' : '+',
                  (long long)(secs / 60));
  else
    std::snprintf(label, sizeof(label), "%s %c%s",
                  seek_accum_us_ < 0 ? icon::kRewind : icon::kForward, seek_accum_us_ < 0 ? '-' : '+',
                  secs >= 60 ? FormatTime(secs * 1000000).c_str()
                             : (std::to_string(secs) + " s").c_str());
  Set("watch_seek", bind_watch_seek_, Rml::String(label));
}

void App::UpdateWatchOverlay() {
  const int64_t pos = player_->PositionUs();
  const int64_t dur = player_->DurationUs();
  if (pos >= 0 && player_->IsPlaying()) {
    watch_last_pos_us_ = pos;
    watch_last_dur_us_ = dur;
    watch_last_seekable_ = player_->CanSeek();
  }

  // Only worth drawing while it runs ahead of the position, i.e. for a
  // network stream that is still filling its cache.
  int64_t buffered = player_->BufferedUs();
  if (buffered <= pos || dur <= 0)
    buffered = 0;

  Set("watch_pos", bind_watch_pos_, pos >= 0 ? FormatTime(pos) : Rml::String());
  Set("watch_dur", bind_watch_dur_, dur > 0 ? FormatTime(dur) : Rml::String());
  Set("watch_progress", bind_watch_progress_, Percent(pos, dur));
  if (!bind_watch_seek_.empty() && dur > 0) {
    // Half the bubble's width (100px) as a share of the 1920px bar.
    const double half = 100.0 * 100.0 / 1920.0;
    const double at = std::clamp((double)std::max<int64_t>(pos, 0) * 100.0 / (double)dur,
                                 half, 100.0 - half);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2f%%", at);
    Set("watch_seek_at", bind_watch_seek_at_, Rml::String(buf));
  }
  Set("watch_buffered", bind_watch_buffered_, Percent(buffered, dur));
  Set("watch_paused", bind_watch_paused_, player_->IsPaused());
  Set("watch_seekable", bind_watch_seekable_, player_->CanSeek());

  // The labels of the streams actually being decoded, so they follow a
  // track switch.
  Set("watch_vtrack", bind_watch_vtrack_, player_->CurrentVideoLabel());
  Set("watch_atrack", bind_watch_atrack_, player_->CurrentAudioLabel());

  // The song a station says is on, or a file's own tags; not when that is
  // what the title already reads.
  {
    Rml::String title = player_->StreamTitle();
    if (title == bind_watch_name_ || title == playing_.name)
      title.clear();
    Set("watch_stream_title", bind_watch_stream_title_, title);
  }

  // What plays after this one, for the "Up next" line.
  Rml::String next;
  if ((bind_watch_audio_ || autoplay_) && repeat_ != Repeat::One) {
    const int i = NeighborIndex(+1);
    if (i >= 0)
      next = DisplayName(queue_.entries[i]);
  }
  Set("watch_next", bind_watch_next_, next);

  // Chapters: ticks on the timeline, and where we are among them.
  const std::vector<ChapterInfo> chapters = player_->Chapters();
  std::vector<MarkRow> marks;
  if (dur > 0 && chapters.size() > 1) {
    for (size_t i = 1; i < chapters.size(); i++) // the first starts at 0
      marks.push_back({Percent(chapters[i].start_us, dur)});
  }
  if (marks != chapter_marks_) {
    chapter_marks_ = std::move(marks);
    model_.DirtyVariable("chapter_marks");
  }
  Rml::String chapter;
  const int ci = player_->CurrentChapter();
  if (chapters.size() > 1 && ci >= 0 && ci < (int)chapters.size()) {
    chapter = "Chapter " + std::to_string(ci + 1) + "/" + std::to_string(chapters.size());
    if (!chapters[ci].title.empty())
      chapter += "  ·  " + chapters[ci].title;
  }
  Set("watch_chapter", bind_watch_chapter_, chapter);

  UpdateControls();
  UpdateUpNext(pos, dur);
}

// The last seconds of an episode: a card with what comes next and a
// countdown, Netflix style. Select plays it at once, back dismisses it (and
// then the player stops at the end rather than going on).
void App::UpdateUpNext(int64_t pos, int64_t dur) {
  bool show = false;
  if (bind_fullscreen_ && !bind_watch_audio_ && autoplay_ && !upnext_dismissed_ &&
      repeat_ != Repeat::One && !launch_request_ && player_->CanSeek() &&
      player_->DurationReliable() && pos >= 0 && dur >= kUpNextMinDurationSec * 1000000 &&
      dur - pos <= kUpNextSec * 1000000) {
    const int i = NeighborIndex(+1);
    if (i >= 0) {
      const browse::Entry& next = queue_.entries[i];
      show = true;
      Set("upnext_name", bind_upnext_name_, DisplayName(next));
      const double speed = std::max(0.1, player_->Speed());
      const int left = (int)std::ceil((double)(dur - pos) / 1e6 / speed);
      Set("upnext_count", bind_upnext_count_,
          Rml::String("Playing in " + std::to_string(std::max(0, left))));
      const std::string uri = ArtUri(next);
      const std::string path = uri.empty() ? std::string() : ImagePathFor(uri, true);
      Set("upnext_art", bind_upnext_art_, CoverDecorator(path));
    }
  }
  Set("upnext", bind_upnext_, show);
}

// A remote's audio key: the next audio track, wrapping around.
void App::CycleAudioTrack(int direction) {
  const std::vector<AudioTrackInfo> tracks = player_->AudioTracks();
  if (tracks.size() < 2) {
    if (!tracks.empty())
      ShowToast("Only one audio track");
    return;
  }
  const size_t next = NextTrack(tracks, player_->CurrentAudioStream(), direction);
  if (player_->SelectAudioTrack(tracks[next].stream_index)) {
    ShowToast("Audio " + std::to_string(next + 1) + "/" +
              std::to_string(tracks.size()) + ": " + tracks[next].label, icon::kAudio);
  }
}

// Subtitles cycle through "off" and every track.
// 'toast': say what it picked (a remote's subtitle key).
void App::CycleSubtitleTrack(int direction, bool toast) {
  std::vector<SubtitleTrackInfo> choices = player_->SubtitleTracks();
  if (choices.empty()) {
    if (toast)
      ShowToast("No subtitles");
    return;
  }
  SubtitleTrackInfo off;
  off.stream_index = -1;
  off.label = "Off";
  choices.insert(choices.begin(), off);
  const size_t next = NextTrack(choices, player_->CurrentSubtitleStream(), direction);
  if (player_->SelectSubtitleTrack(choices[next].stream_index) && toast)
    ShowToast("Subtitles: " + choices[next].label);
}

// ---------------------------------------------------------------------------
// Playback controls
// ---------------------------------------------------------------------------
//
// A row of buttons in the info bar (and on the now-playing card): previous,
// play / pause, next, stop; audio and subtitles where there is a choice;
// shuffle, repeat. The focus follows a button, not a position: buttons
// come and go with what plays.

void App::UpdateControls() {
  if (!bind_fullscreen_)
    return; // out of sight
  std::vector<ui::ControlBar::Button> buttons;
  auto add = [&](Control control, const char* icon, bool on = false, bool dim = false,
                 bool gap = false) {
    buttons.push_back({(int)control, icon, on, dim, gap});
  };
  // Previous and next (item: chapters are L1 / R1) are always there, so
  // the others keep their place; with nowhere to go they are dimmed.
  add(Control::Previous, icon::kPrevious, false, NeighborIndex(-1) < 0);
  add(Control::PlayPause, player_->IsPaused() ? icon::kPlay : icon::kPause);
  add(Control::Next, icon::kNext, false, NeighborIndex(+1) < 0);
  add(Control::Stop, icon::kStop);
  bool gap = true; // the first there is of the next two starts their group
  if (player_->AudioTracks().size() > 1) {
    add(Control::Audio, icon::kAudio, false, false, gap);
    gap = false;
  }
  if (!player_->SubtitleTracks().empty()) {
    add(Control::Subtitles, icon::kSubtitles, player_->CurrentSubtitleStream() >= 0, false, gap);
    gap = false;
  }
  gap = true;
  if (PlayOrder().size() > 1) {
    add(Control::Shuffle, icon::kShuffle, shuffle_, false, gap);
    gap = false;
  }
  add(Control::Repeat, repeat_ == Repeat::One ? icon::kRepeatOne : icon::kRepeat,
      repeat_ != Repeat::Off, false, gap);
  controls_.SetButtons(buttons, (int)Control::PlayPause);
}

void App::FocusControls(bool on) {
  // On play / pause: where select is what it is without the bar.
  controls_.Focus(on, (int)Control::PlayPause);
  if (bind_watching_)
    UpdateControls();
}

// What the button in focus is, and where it stands: "Subtitles  ·  Off".
std::string App::ControlLabel(Control control) const {
  auto with = [](const char* what, const std::string& value) {
    return value.empty() ? std::string(what) : std::string(what) + "  ·  " + value;
  };
  switch (control) {
  case Control::Previous: {
    const int i = NeighborIndex(-1);
    return i < 0 ? "Previous" : with("Previous", DisplayName(queue_.entries[i]));
  }
  case Control::PlayPause:
    return player_->IsPaused() ? "Play" : "Pause";
  case Control::Next: {
    const int i = NeighborIndex(+1);
    return i < 0 ? "Next" : with("Next", DisplayName(queue_.entries[i]));
  }
  case Control::Stop:
    return "Stop";
  case Control::Audio:
    return with("Audio", player_->CurrentAudioLabel());
  case Control::Subtitles: {
    const int id = player_->CurrentSubtitleStream();
    for (const SubtitleTrackInfo& t : player_->SubtitleTracks())
      if (t.stream_index == id)
        return with("Subtitles", t.label);
    return with("Subtitles", "Off");
  }
  case Control::Shuffle:
    return with("Shuffle", shuffle_ ? "On" : "Off");
  case Control::Repeat:
    return with("Repeat", RepeatName((int)repeat_));
  }
  return {};
}

void App::ActivateControl(Control control) {
  switch (control) {
  case Control::Previous:
    PlayNeighbor(-1);
    break;
  case Control::PlayPause:
    player_->TogglePause();
    break;
  case Control::Next:
    PlayNeighbor(+1);
    break;
  case Control::Stop:
    StopPlayback();
    break;
  // Tracks are picked from a list of them all, on the one that is on:
  // stepping through six audio tracks to hear which is which takes a
  // reload of each.
  case Control::Audio: {
    const std::vector<AudioTrackInfo> tracks = player_->AudioTracks();
    std::vector<std::string> labels;
    int current = 0;
    for (size_t i = 0; i < tracks.size(); i++) {
      labels.push_back(tracks[i].label);
      if (tracks[i].stream_index == player_->CurrentAudioStream())
        current = (int)i;
    }
    OpenChoiceMenu("Audio", labels, current, [this, tracks](int i) {
      player_->SelectAudioTrack(tracks[i].stream_index);
    });
    break;
  }
  case Control::Subtitles: {
    const std::vector<SubtitleTrackInfo> tracks = player_->SubtitleTracks();
    std::vector<std::string> labels = {"Off"};
    int current = 0;
    for (size_t i = 0; i < tracks.size(); i++) {
      labels.push_back(tracks[i].label);
      if (tracks[i].stream_index == player_->CurrentSubtitleStream())
        current = (int)i + 1;
    }
    OpenChoiceMenu("Subtitles", labels, current, [this, tracks](int i) {
      player_->SelectSubtitleTrack(i == 0 ? -1 : tracks[i - 1].stream_index);
    });
    break;
  }
  case Control::Shuffle:
    SetShuffle(!shuffle_);
    break;
  case Control::Repeat:
    repeat_ = (Repeat)(((int)repeat_ + 1) % (int)Repeat::Count);
    SaveSettings();
    break;
  }
}

// Keys with the focus on the controls (select put it there). Any of them
// tells the bar that somebody is there: it, and the focus, stay a while
// longer.
bool App::HandleKeyControls(int key) {
  if (controls_.Empty())
    return false;
  // The up-next card says what select and back do while it is up.
  const bool select = key == Rml::Input::KI_RETURN || key == Rml::Input::KI_NUMPADENTER;
  const bool back = key == Rml::Input::KI_BACK || key == Rml::Input::KI_ESCAPE;
  if (bind_upnext_ && (select || back))
    return false;

  if (back) { // off the buttons (and away with the bar)
    HideWatchInfo();
    return true;
  }
  if (select) {
    const Control control = (Control)controls_.Selected();
    const bool resume = control == Control::PlayPause && player_->IsPaused();
    ActivateControl(control);
    // Playing on from a pause: the bar has done what it was up for, and
    // goes by itself, as when an item starts.
    if (resume && FullscreenPlayback()) {
      UpdateControls();
      info_deadline_ = Now() + kWatchInfoSec;
      info_stay_ = false;
      return true;
    }
  } else if (!controls_.HandleKey(key)) {
    return false;
  }
  // (Stop, or the end of the queue, has left the player.)
  if (FullscreenPlayback()) {
    info_deadline_ = Now() + kWatchInfoSec;
    UpdateControls();
  }
  return true;
}
