// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playback through libmpv. mpv demuxes, decodes and plays the audio itself;
// the video is drawn with mpv's OpenGL renderer straight into the window's
// backbuffer, under the RmlUi document (see Backend::BeginFrame()). Any URL
// mpv opens plays, which covers everything a DLNA server serves and every
// plugin's stream (http, https, HLS, ...).
//
// Audio-only files get a spectrum from an ffmpeg filter in place of the
// picture ("lavfi-complex"); the visualizer turns it into the background
// the now-playing card is shown over.
#ifndef PLAYER_H
#define PLAYER_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct mpv_handle;
struct mpv_render_context;
struct mpv_node;

// One selectable elementary stream of the open file.
struct TrackInfo {
  int stream_index = -1; // mpv track id, stable while the file is open
  std::string label;     // display string ("eng · ac3 5.1(side)", ...)
};

using AudioTrackInfo = TrackInfo; // "eng · ac3 5.1(side)"
using VideoTrackInfo = TrackInfo; // "h264 1920x1080"
using SubtitleTrackInfo = TrackInfo; // "eng · Forced · subrip"

// A chapter of the open file.
struct ChapterInfo {
  int64_t start_us = 0;
  std::string title;     // "" when the file has none
};

// Threads:
//   mpv's own    demuxing, decoding, audio output
//   event thread mpv_wait_event(): file and property changes into the
//                members below
//   main thread  RenderVideo() and the small queries; the render thread, so
//                it never blocks on mpv (Blocking())
//   app worker   Open() and Stop(), which block
class Player {
public:
  Player();
  ~Player();

  // Main thread, with the window's GL context current: creates the mpv core
  // and its GL renderer. Without it nothing plays, and Open() says so.
  // 'fonts_dir' is where subtitles find a font when the system has none
  // to offer (the console has no fontconfig).
  bool Initialize(std::string& error, const std::string& fonts_dir = std::string());
  // Main thread, GL context still current.
  void Shutdown();

  // What to open: an address, and what goes with it.
  struct Media {
    std::string url;
    // Sent with every http(s) request for the stream.
    std::vector<std::pair<std::string, std::string>> headers;
    // Subtitle files beside the stream; added as tracks once it is open.
    struct Subtitle {
      std::string url;
      std::string language; // "" = unknown
      std::string title;    // "" = none
    };
    std::vector<Subtitle> subtitles;
    // Audio languages not to start with, though the stream marks them as
    // its default: the other track plays, unless the preferred audio
    // language asks for this one.
    std::vector<std::string> avoid_audio;
  };

  // Opens 'media' and starts playback at 'start_seconds', replacing whatever
  // is playing. Blocks until mpv has opened the file or given up on it, or
  // the cancel token in scope (net::CancelScope) is cancelled; call from a
  // worker thread.
  bool Open(const Media& media, std::string& error, int64_t start_seconds = 0);
  bool Open(const std::string& url, std::string& error, int64_t start_seconds = 0) {
    Media media;
    media.url = url;
    return Open(media, error, start_seconds);
  }

  // Any thread: makes an Open() in progress give up at once (it returns
  // false with "cancelled"). Does nothing when no open is in progress.
  void AbortOpen();

  // Stops playback.
  void Stop();

  bool IsPlaying() const { return active_; }

  // True once the open file has played to its end (or failed mid-way). The
  // app uses it to leave the player or advance to the next item.
  bool AtEnd() const;

  // Main thread. Draws the current video frame into framebuffer 0 at
  // width x height; called after the backbuffer has been cleared and
  // before the UI is rendered over it. Draws nothing for audio-only files.
  void RenderVideo(int width, int height);

  // Main thread, after each buffer swap: mpv paces its frames by these.
  void ReportSwap();

  // Main thread, every frame whether or not video is drawn: answers what
  // mpv asks of the render thread (picture buffers for the decoders).
  void ServeRenderer();

  // Runs a libmpv call that waits for the core. On the main thread (the
  // render thread) that must not simply block, as the core may be waiting
  // for it: the call runs on a thread of its own while this one keeps
  // serving mpv. Anywhere else it is just called.
  void Blocking(const std::function<void()>& call);

  // Audio-only files: the current spectrum frame, kSpectrumWidth x
  // kSpectrumHeight white bars on black (low frequencies left, log scaled
  // both ways: bar height spans -120..0 dB), rendered into framebuffer
  // 'fbo'. False when there is none.
  static constexpr int kSpectrumWidth = 128;
  static constexpr int kSpectrumHeight = 96;
  bool HasSpectrum() const { return vis_aid_ >= 0 && (active_ || opening_); }
  bool RenderSpectrum(unsigned fbo);

  // --- Transport ----------------------------------------------------------
  bool CanSeek() const { return seekable_; }
  // Position and duration in microseconds; -1 when unknown.
  int64_t PositionUs() const { return position_us_.load(); }
  int64_t DurationUs() const { return duration_us_.load(); }
  // False when the duration is only mpv's estimate, e.g. an EDL timeline over
  // a live stream ("source file ... has unknown duration"), where it trails
  // the position by a few seconds all the time. Not a basis for "near the end".
  bool DurationReliable() const { return !duration_unreliable_.load(); }
  // How far ahead of the position the stream is buffered, as a position
  // in microseconds; -1 when unknown (local files report nothing useful).
  int64_t BufferedUs() const { return buffered_us_.load(); }
  // Seeks by a relative amount; stops a second short of the end.
  void SeekRelative(int64_t delta_us);
  void SetPaused(bool paused);
  // Returns the new paused state.
  bool TogglePause();
  bool IsPaused() const { return paused_; }
  // Saves the current video frame (no subtitles or OSD) to 'path'; the
  // format follows the extension. Blocks until written. False when there
  // is no video or mpv could not do it.
  bool Snapshot(const std::string& path);

  // Playback speed, 1.0 = normal (mpv's; nothing here changes it, and it
  // is reset to normal for every file).
  double Speed() const { return speed_.load(); }

  // What the stream says is on right now: the song an internet radio
  // station announces (its ICY title), or a file's own "Artist - Title"
  // tags. "" when it says nothing. Changes while a station plays.
  std::string StreamTitle() const;

  // --- Chapters -------------------------------------------------------------
  std::vector<ChapterInfo> Chapters() const;
  // Index of the chapter playing, or -1 (none, or before the first).
  int CurrentChapter() const { return chapter_.load(); }
  // Jumps to the start of chapter 'index'. False without chapters or when
  // 'index' is out of range.
  bool SeekChapter(int index);

  // --- Picture and sound adjustments ----------------------------------------
  // Sticky across files: they are about the room, not the file. (Only
  // read from and kept in the settings file; nothing on screen sets them.)
  enum class Fit { Fit, Fill, Stretch, Count };
  void SetFit(Fit fit);
  Fit GetFit() const { return fit_; }
  // Seconds; positive = later.
  void SetAudioDelay(double seconds);
  double AudioDelay() const { return audio_delay_; }
  // 1.0 = normal.
  void SetSubtitleScale(double scale);
  double SubtitleScale() const { return sub_scale_; }
  // Dynamic range compression, for watching late without waking the house:
  // quiet dialogue up, explosions down.
  void SetNightMode(bool on);
  bool NightMode() const { return night_mode_; }
  // Languages tried first when a file opens, as mpv's alang/slang lists
  // ("swe,eng"); "" = the file's default. A subtitle track in a preferred
  // language is switched on by itself. Applies from the next file.
  void SetPreferredLanguages(const std::string& audio, const std::string& subs);

  // --- Video tracks -------------------------------------------------------
  // Label of the track being shown ("h264 1920x1080"); "" when there is
  // no video.
  std::string CurrentVideoLabel() const;
  // There is no switching between them: mpv picks the best one when the
  // file opens (for HLS and DASH the highest-bitrate variant) and that is
  // what plays. A switch mid-stream cannot be made seamless with mpv on a
  // live stream: the new variant joins where FFmpeg is reading, seconds
  // ahead of what is shown, and the picture stops while the sound plays on.

  // --- Audio tracks -------------------------------------------------------
  std::vector<AudioTrackInfo> AudioTracks() const;
  int CurrentAudioStream() const;
  std::string CurrentAudioLabel() const;
  bool SelectAudioTrack(int stream_index);

  // --- Subtitles ------------------------------------------------------------
  std::vector<SubtitleTrackInfo> SubtitleTracks() const;
  // mpv id of the subtitle shown, or -1 when they are off.
  int CurrentSubtitleStream() const { return sub_id_.load(); }
  // Shows track 'stream_index', or turns subtitles off for -1.
  bool SelectSubtitleTrack(int stream_index);

private:
  void EventThread();
  void LogDecoder(const char* type, std::string& last);
  void UpdateTracks(const mpv_node* list);
  void UpdateChapters(const mpv_node* list);
  void UpdateMetadata(const mpv_node* map);
  void SetDouble(const char* name, double value);
  // Feeds audio track 'aid' to the spectrum filter, or (-1) turns it off.
  void SetVisualizer(int aid);
  void Command(const char* const* args);
  bool RenderTo(unsigned fbo, int width, int height);
  // The frame mpv last drew, kept so that the frames in between (and every
  // frame while paused) are a copy rather than another mpv render call: mpv
  // allocates a little on every call, whether it has a new frame or not, and
  // at 60 calls a second that adds up to a steady leak.
  bool EnsureVideoTarget(int width, int height);
  void ReleaseVideoTarget();
  void ResetFileState();

  mpv_handle* mpv_ = nullptr;
  mpv_render_context* render_ = nullptr;
  unsigned video_fbo_ = 0;
  unsigned video_tex_ = 0;
  int video_w_ = 0;
  int video_h_ = 0;
  bool video_frame_ready_ = false;
  std::thread event_thread_;
  std::thread::id render_thread_; // the one that created the render context
  std::atomic<bool> quitting_{false};

  // --- what the event thread has seen of files (guarded by mutex_) -------
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  int64_t started_count_ = 0;   // start-file events so far
  std::string logged_video_decoder_;  // LogDecoder()'s, for this file
  std::string logged_audio_decoder_;
  int64_t started_id_ = -1;     // playlist entry of the last start-file
  int64_t loaded_id_ = -1;      // ... of the last file-loaded
  int64_t ended_id_ = -1;       // ... of the last end-file
  // A playlist entry that was itself a playlist, and the first of the
  // entries that replaced it.
  std::map<int64_t, int64_t> redirects_; // playlist entry -> its first entry
  std::string end_error_;       // why that one ended, if it failed
  std::string last_log_error_;  // mpv's last error message
  std::string log_repeat_text_; // event thread: last message printed
  int log_repeats_ = 0;         // and how often it came again since

  // --- the open file --------------------------------------------------------
  std::atomic<bool> active_{false};
  std::atomic<bool> opening_{false};
  bool abort_open_ = false;             // guarded by mutex_
  std::atomic<int64_t> playing_id_{-1}; // playlist entry being played
  std::atomic<bool> seekable_{false};
  std::atomic<bool> paused_{false};
  std::atomic<int64_t> position_us_{-1};
  std::atomic<int64_t> duration_us_{-1};
  std::atomic<bool> duration_unreliable_{false};
  std::atomic<int> video_id_{-1};
  std::atomic<int> audio_id_{-1};
  std::atomic<int> sub_id_{-1};
  std::atomic<int64_t> buffered_us_{-1};
  std::atomic<double> speed_{1.0};
  std::atomic<int> vis_aid_{-1}; // audio track feeding the spectrum, or -1
  std::atomic<int> chapter_{-1};
  std::vector<ChapterInfo> chapters_;   // guarded by tracks_mutex_
  std::string stream_title_;            // guarded by tracks_mutex_
  std::string sub_languages_;           // preferred, as mpv's slang; same guard
  std::string audio_languages_;         // ... and as its alang
  void AvoidAudio(const std::vector<std::string>& languages);

  // Adjustments (main thread).
  Fit fit_ = Fit::Fit;
  double audio_delay_ = 0.0;
  double sub_scale_ = 1.0;
  bool night_mode_ = false;

  mutable std::mutex tracks_mutex_;
  std::vector<VideoTrackInfo> video_tracks_;
  std::vector<AudioTrackInfo> audio_tracks_;
  std::vector<SubtitleTrackInfo> sub_tracks_;
  std::atomic<int> vtrack_count_{0};
  std::atomic<int> atrack_count_{0};

  // mpv's read-ahead as Initialize() found it (seconds, as mpv prints
  // them): what files and on-demand streams use. Live ones read less.
  std::string cache_secs_;
  std::string readahead_secs_;
  // mpv's own User-Agent, put back for media that brings none.
  std::string default_user_agent_;
};

#endif
