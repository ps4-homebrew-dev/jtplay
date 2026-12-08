// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playback through libmpv. mpv demuxes, decodes and plays the audio; the video
// is drawn by mpv's OpenGL renderer into the window's backbuffer, under the
// RmlUi document. Anything mpv opens plays: every DLNA stream and every
// plugin's (http, https, HLS, ...).
//
// Audio-only files get a spectrum from an ffmpeg filter in place of the
// picture; the visualizer turns it into the now-playing background.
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

  // Main thread, with the window's GL context current: creates the mpv core and
  // its GL renderer. 'fonts_dir' holds subtitle fonts (the console has no
  // fontconfig).
  bool Initialize(std::string& error, const std::string& fonts_dir = std::string());
  // Main thread, GL context still current.
  void Shutdown();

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

  // Opens 'media' at 'start_seconds', replacing whatever plays. Blocks until
  // mpv opened the file or gave up, or the cancel token in scope
  // (net::CancelScope) is cancelled; worker thread only.
  bool Open(const Media& media, std::string& error, int64_t start_seconds = 0);
  bool Open(const std::string& url, std::string& error, int64_t start_seconds = 0) {
    Media media;
    media.url = url;
    return Open(media, error, start_seconds);
  }

  // Any thread: makes an Open() in progress fail with "cancelled".
  void AbortOpen();

  void Stop();

  bool IsPlaying() const { return active_; }

  // True once the file played to its end (or failed mid-way).
  bool AtEnd() const;

  // Main thread. Draws the current video frame into framebuffer 0, after the
  // clear and before the UI. Nothing for audio-only files.
  void RenderVideo(int width, int height);

  // Main thread, after each buffer swap: mpv paces its frames by these.
  void ReportSwap();

  // Main thread, every frame whether or not video is drawn: answers what
  // mpv asks of the render thread (picture buffers for the decoders).
  void ServeRenderer();

  // Runs a libmpv call that waits for the core. The render (main) thread must
  // not block, as the core may be waiting for it: the call gets its own thread
  // while this one keeps serving mpv. Elsewhere it is just called.
  void Blocking(const std::function<void()>& call);

  // Audio-only: the current spectrum, kSpectrumWidth x kSpectrumHeight white
  // bars on black (lows left, log scaled; bar height spans -120..0 dB),
  // rendered into framebuffer 'fbo'. False when there is none.
  static constexpr int kSpectrumWidth = 128;
  static constexpr int kSpectrumHeight = 96;
  bool HasSpectrum() const { return vis_aid_ >= 0 && (active_ || opening_); }
  bool RenderSpectrum(unsigned fbo);

  // --- HDR ------------------------------------------------------------------
  // The video playing is HDR (PQ or HLG).
  bool IsHdrVideo() const { return hdr_video_.load() && (active_ || opening_) && !HasSpectrum(); }
  // Main thread: whether the screen shows HDR10. mpv then renders the video
  // for it (BT.2020 primaries, PQ), HLG included; otherwise HDR video is tone
  // mapped to SDR.
  void SetHdrOutput(bool hdr);

  // --- Transport ----------------------------------------------------------
  bool CanSeek() const { return seekable_; }
  // Position and duration in microseconds; -1 when unknown.
  int64_t PositionUs() const { return position_us_.load(); }
  int64_t DurationUs() const { return duration_us_.load(); }
  // False when the duration is mpv's estimate, e.g. an EDL timeline over a live
  // stream, where it trails the position. Not a basis for "near the end".
  bool DurationReliable() const { return !duration_unreliable_.load(); }
  // Buffered position in microseconds; -1 when unknown (local files report
  // nothing useful).
  int64_t BufferedUs() const { return buffered_us_.load(); }
  // Seeks by a relative amount; stops a second short of the end.
  void SeekRelative(int64_t delta_us);
  void SetPaused(bool paused);
  bool TogglePause();
  bool IsPaused() const { return paused_; }
  // Saves the current video frame (no subtitles or OSD) to 'path', format by
  // extension. Blocks until written.
  bool Snapshot(const std::string& path);

  // 1.0 = normal. Reset by mpv for every file.
  double Speed() const { return speed_.load(); }

  // What the stream says is on now: a radio station's ICY title, or a file's
  // "Artist - Title" tags. "" when none.
  std::string StreamTitle() const;

  // --- Chapters -------------------------------------------------------------
  std::vector<ChapterInfo> Chapters() const;
  // Index of the chapter playing, or -1 (none, or before the first).
  int CurrentChapter() const { return chapter_.load(); }
  // Jumps to the start of chapter 'index'. False without chapters or when
  // 'index' is out of range.
  bool SeekChapter(int index);

  // --- Picture and sound adjustments ----------------------------------------
  // Sticky across files: they are about the room, not the file. Kept in the
  // settings file only; nothing on screen sets them.
  enum class Fit { Fit, Fill, Stretch, Count };
  void SetFit(Fit fit);
  Fit GetFit() const { return fit_; }
  // Seconds; positive = later.
  void SetAudioDelay(double seconds);
  double AudioDelay() const { return audio_delay_; }
  // 1.0 = normal.
  void SetSubtitleScale(double scale);
  double SubtitleScale() const { return sub_scale_; }
  // Languages tried first when a file opens, as mpv's alang/slang lists
  // ("swe,eng"); "" = the file's default. A subtitle in a preferred language is
  // switched on. Applies from the next file.
  void SetPreferredLanguages(const std::string& audio, const std::string& subs);

  // --- Video tracks -------------------------------------------------------
  // "" when there is no video.
  std::string CurrentVideoLabel() const;
  // No switching: mpv picks the best track when the file opens (for HLS and
  // DASH the highest-bitrate variant). A switch can't be seamless on a live
  // stream: the new variant joins where FFmpeg is reading, seconds ahead of the
  // picture.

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
  // The frame mpv last drew. Frames in between (and while paused) are copied
  // from it instead of another mpv render call, which allocates a little each
  // time and leaks steadily at 60 calls a second.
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
  std::atomic<bool> hdr_video_{false};
  bool hdr_output_ = false;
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

  mutable std::mutex tracks_mutex_;
  std::vector<VideoTrackInfo> video_tracks_;
  std::vector<AudioTrackInfo> audio_tracks_;
  std::vector<SubtitleTrackInfo> sub_tracks_;
  std::atomic<int> vtrack_count_{0};
  std::atomic<int> atrack_count_{0};

  // mpv's read-ahead as Initialize() found it (seconds): used for files and on-
  // demand streams. Live ones read less.
  std::string cache_secs_;
  std::string readahead_secs_;
  // mpv's own User-Agent, put back for media that brings none.
  std::string default_user_agent_;
};

#endif
