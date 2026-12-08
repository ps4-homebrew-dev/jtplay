// SPDX-License-Identifier: GPL-3.0-or-later
//
// See player.h.
#include "player.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <utility>

#include <strings.h>

#include <SDL.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>

#include "RmlUi/RmlUi_Include_GL3.h"

#include "net/cancel.h"
#include "net/http_client.h"
#ifdef JTPLAY_SMB
#include "smb/smb.h"
#endif

namespace {

// Only bounds an mpv that never answers: a stalled server is mpv's to notice
// (network-timeout), and the user can back out with AbortOpen().
constexpr auto kOpenTimeout = std::chrono::minutes(5);

// A duration that moves by more than this after playback started is an estimate
// (see Player::DurationReliable).
constexpr int64_t kDurationDriftUs = 2 * 1000000;

// How far ahead mpv reads a live stream, in seconds. An audio track picked on a
// live stream (an HLS rendition) joins where the demuxer is reading, not where
// playback is, as mpv cannot seek a live demuxer back. With mpv's default read-
// ahead the new language starts ten seconds or more out of step; at one second
// it is back in step at once, at the price of less buffer against network
// hiccups.
constexpr const char* kLiveReadaheadSecs = "1";

// FFmpeg's http options for plain files: DLNA servers recycle sockets
// aggressively, and a dropped transfer should resume.
constexpr const char* kReconnectOptions =
  "reconnect=1,reconnect_streamed=1,reconnect_delay_max=5";

// True for an HLS or DASH playlist. FFmpeg's reconnect on a segment a CDN keeps
// cutting short is an endless busy loop; without it the segment is skipped and
// playback goes on.
bool IsAdaptivePlaylist(const std::string& url) {
  std::string lower = url;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  return lower.find(".m3u8") != std::string::npos ||
         lower.find(".mpd") != std::string::npos;
}

// True for a list of clips: an mpv EDL of HLS playlists inlined as data: URIs
// (see plugins/plutotv.js), played as one timeline. Only its scheme tells it
// apart.
bool IsClipList(const std::string& url) {
  return url.compare(0, 6, "edl://") == 0;
}

// 'ref' from inside a playlist, made absolute against 'base' (the playlist's
// URL after redirects).
std::string ResolveUrl(const std::string& base, const std::string& ref) {
  if (ref.find("://") != std::string::npos)
    return ref;
  const size_t scheme_end = base.find("://");
  if (scheme_end == std::string::npos)
    return ref;
  if (ref.compare(0, 2, "//") == 0)
    return base.substr(0, scheme_end + 1) + ref;
  const size_t host_end = base.find('/', scheme_end + 3);
  if (!ref.empty() && ref[0] == '/')
    return base.substr(0, host_end) + ref;
  const std::string path = base.substr(0, base.find_first_of("?#"));
  const size_t dir_end = path.rfind('/');
  return (dir_end != std::string::npos && dir_end >= scheme_end + 3
            ? path.substr(0, dir_end + 1) : path + "/") + ref;
}

// Whether 'language' ("sv", "swe", "sv-SE") is in the comma separated list
// 'list' ("swe,sv,sve"), as in mpv's slang.
bool LanguageListed(const std::string& list, const std::string& language) {
  std::string code = language.substr(0, language.find_first_of("-_"));
  std::transform(code.begin(), code.end(), code.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  if (code.empty())
    return false;
  size_t at = 0;
  while (at <= list.size()) {
    const size_t end = std::min(list.find(',', at), list.size());
    // "en, sv" and "EN" as well as "en,sv".
    std::string item = list.substr(at, end - at);
    const size_t first = item.find_first_not_of(" \t");
    const size_t last = item.find_last_not_of(" \t");
    item = first == std::string::npos ? std::string() : item.substr(first, last - first + 1);
    std::transform(item.begin(), item.end(), item.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    if (item == code)
      return true;
    at = end + 1;
  }
  return false;
}

// Whether the HLS or DASH stream at 'url' is live rather than on demand, from
// the manifest: an HLS media playlist with #EXT-X-ENDLIST is on demand (for a
// master playlist, its first variant is asked); a DASH manifest of type
// "dynamic" is live. Anything unreadable counts as on demand: live settings
// make an on-demand stream stutter, the reverse costs nothing.
bool IsLiveStream(const std::string& url,
                  const std::vector<std::pair<std::string, std::string>>& headers) {
  // One client per thread (Open() runs on the playback lane only), kept so the
  // next open from the same CDN reuses its connection.
  static thread_local net::HttpClient http;
  net::HttpClient::Request req;
  req.headers = headers; // what lets the player in lets this in
  req.stall_timeout_ms = 4000;
  req.deadline_ms = 5000;
  req.max_bytes = 4u << 20; // a long title, short segments, signed URLs
  req.truncate = true;
  net::HttpClient::Response res;
  std::string error;

  req.url = url;
  // A UTF-8 byte order mark before the first tag is allowed (RFC 8216 says no,
  // servers say otherwise).
  auto strip_bom = [](std::string& text) {
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0)
      text.erase(0, 3);
  };
  if (!http.Perform(req, res, error) || res.status != 200)
    return false;
  strip_bom(res.body);
  if (res.body.find("<MPD") != std::string::npos)
    return res.body.find("\"dynamic\"") != std::string::npos ||
           res.body.find("'dynamic'") != std::string::npos;
  if (res.body.compare(0, 7, "#EXTM3U") != 0)
    return false;

  // A master playlist's variants are all live or all on demand: the first
  // speaks for them.
  const size_t inf = res.body.find("#EXT-X-STREAM-INF");
  if (inf != std::string::npos) {
    size_t at = res.body.find('\n', inf);
    std::string variant;
    while (at != std::string::npos && variant.empty()) {
      const size_t end = res.body.find('\n', at + 1);
      std::string line = res.body.substr(at + 1, end == std::string::npos
                                                   ? std::string::npos : end - at - 1);
      while (!line.empty() && std::isspace((unsigned char)line.back()))
        line.pop_back();
      if (!line.empty() && line[0] != '#')
        variant = line;
      at = end;
    }
    if (variant.empty())
      return false;
    req.url = ResolveUrl(res.url.empty() ? url : res.url, variant);
    res = {};
    if (!http.Perform(req, res, error) || res.status != 200)
      return false;
    strip_bom(res.body);
    if (res.body.compare(0, 7, "#EXTM3U") != 0)
      return false;
  }
  return res.body.find("#EXT-X-ENDLIST") == std::string::npos &&
         res.body.find("#EXT-X-PLAYLIST-TYPE:VOD") == std::string::npos;
}

// The spectrum shown for audio-only files, fed from track 'aid': the audio goes
// to the output untouched ([ao]), a copy is drawn as a small bar spectrum
// ([vo]). The visualizer has mpv render that offscreen, reads the bar heights
// back and draws its own scene from them, in step with what is heard. No alpha:
// mpv would draw a checkerboard behind the bars.
std::string VisualizerGraph(int aid) {
  char graph[512];
  std::snprintf(graph, sizeof(graph),
                "[aid%d] asplit [ao] [viz];"
                "[viz] showfreqs=s=%dx%d:mode=bar:ascale=log:fscale=log:"
                "win_size=2048:overlap=0.5:averaging=1:cmode=combined:"
                "colors=white,format=rgb24 [vo]",
                aid, Player::kSpectrumWidth, Player::kSpectrumHeight);
  return graph;
}

// Property ids for mpv_observe_property's reply_userdata.
enum : uint64_t {
  kPropTimePos = 1,
  kPropDuration,
  kPropPause,
  kPropSeekable,
  kPropVid,
  kPropAid,
  kPropTrackList,
  kPropSid,
  kPropCacheTime,
  kPropSpeed,
  kPropChapterList,
  kPropChapter,
  kPropMetadata,
  kPropGamma,
};

const mpv_node* MapGet(const mpv_node* map, const char* key) {
  if (!map || map->format != MPV_FORMAT_NODE_MAP || !map->u.list)
    return nullptr;
  for (int i = 0; i < map->u.list->num; i++)
    if (!std::strcmp(map->u.list->keys[i], key))
      return &map->u.list->values[i];
  return nullptr;
}

std::string NodeString(const mpv_node* node) {
  return (node && node->format == MPV_FORMAT_STRING && node->u.string)
           ? std::string(node->u.string) : std::string();
}

// A codec's name as shown on a box: "H.264", "Dolby Digital". Unknown ones as
// they are, upper-cased.
std::string CodecName(const std::string& codec) {
  static const struct { const char* ffmpeg; const char* name; } kNames[] = {
    {"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}, {"vp9", "VP9"}, {"vp8", "VP8"},
    {"mpeg2video", "MPEG-2"}, {"mpeg4", "MPEG-4"}, {"vc1", "VC-1"},
    {"aac", "AAC"}, {"ac3", "Dolby Digital"}, {"eac3", "Dolby Digital+"},
    {"truehd", "Dolby TrueHD"}, {"dts", "DTS"}, {"mp3", "MP3"}, {"mp2", "MP2"},
    {"opus", "Opus"}, {"vorbis", "Vorbis"}, {"flac", "FLAC"}, {"alac", "ALAC"},
    {"pcm_s16le", "PCM"}, {"pcm_s24le", "PCM"},
    {"subrip", "SRT"}, {"ass", "ASS"}, {"webvtt", "WebVTT"}, {"mov_text", "Text"},
    {"hdmv_pgs_subtitle", "PGS"}, {"dvd_subtitle", "VobSub"}, {"dvb_subtitle", "DVB"},
  };
  for (const auto& n : kNames)
    if (codec == n.ffmpeg)
      return n.name;
  std::string upper = codec;
  for (char& c : upper)
    c = (char)std::toupper((unsigned char)c);
  return upper;
}

// A picture's size as it is sold: "4K", "1080p", "720p", "SD".
std::string ResolutionName(int64_t width, int64_t height) {
  if (width <= 0 || height <= 0)
    return {};
  // Wide films are short for their width: go by whichever says more.
  if (width >= 3800 || height >= 2100) return "4K";
  if (width >= 2500 || height >= 1400) return "1440p";
  if (width >= 1900 || height >= 1000) return "1080p";
  if (width >= 1260 || height >= 700) return "720p";
  return "SD";
}

// "60fps", "23.976fps", "29.97fps".
std::string FrameRateName(double fps) {
  if (!(fps > 0) || fps > 1000)
    return {};
  char text[32];
  if (std::fabs(fps - std::round(fps)) < 0.01) {
    std::snprintf(text, sizeof(text), "%dfps", (int)std::lround(fps));
  } else {
    std::snprintf(text, sizeof(text), "%.3f", fps);
    std::string s = text;
    s.erase(s.find_last_not_of('0') + 1);
    return s + "fps";
  }
  return text;
}

// "48 kHz", "44.1 kHz".
std::string SampleRateName(int64_t hz) {
  if (hz <= 0)
    return {};
  char text[32];
  std::snprintf(text, sizeof(text), "%g kHz", hz / 1000.0);
  return text;
}

// "192 kbps", "1.5 Mbps".
std::string BitrateName(int64_t bps) {
  if (bps <= 0)
    return {};
  char text[32];
  if (bps < 999500)
    std::snprintf(text, sizeof(text), "%lld kbps", (long long)((bps + 500) / 1000));
  else
    std::snprintf(text, sizeof(text), "%.1f Mbps", bps / 1000000.0);
  return text;
}

// mpv's channel layout as shown: "Mono", "Stereo", "5.1".
std::string ChannelsName(const std::string& layout) {
  if (layout.empty())
    return {};
  if (layout == "mono") return "Mono";
  if (layout == "stereo") return "Stereo";
  // "5.1(side)" and the like: the count is what matters.
  const size_t paren = layout.find('(');
  return paren == std::string::npos ? layout : layout.substr(0, paren);
}

int64_t NodeInt(const mpv_node* node, int64_t fallback) {
  if (!node)
    return fallback;
  if (node->format == MPV_FORMAT_INT64)
    return node->u.int64;
  if (node->format == MPV_FORMAT_DOUBLE)
    return (int64_t)node->u.double_;
  return fallback;
}

bool NodeFlag(const mpv_node* node) {
  return node && node->format == MPV_FORMAT_FLAG && node->u.flag;
}

// Seconds (an mpv double property) to microseconds, -1 if unknown.
int64_t PropertyUs(const mpv_event_property* prop) {
  if (prop->format != MPV_FORMAT_DOUBLE || !prop->data)
    return -1;
  const double s = *static_cast<const double*>(prop->data);
  return std::isfinite(s) && s >= 0 ? (int64_t)(s * 1e6) : -1;
}

int64_t PropertyInt(const mpv_event_property* prop, int64_t fallback) {
  if (prop->format != MPV_FORMAT_INT64 || !prop->data)
    return fallback;
  return *static_cast<const int64_t*>(prop->data);
}

bool PropertyFlag(const mpv_event_property* prop) {
  return prop->format == MPV_FORMAT_FLAG && prop->data &&
         *static_cast<const int*>(prop->data);
}

void* GetProcAddress(void*, const char* name) {
  return SDL_GL_GetProcAddress(name);
}

} // namespace

Player::Player() = default;

Player::~Player() {
  Shutdown();
}

bool Player::Initialize(std::string& error, const std::string& fonts_dir) {
  if (mpv_)
    return true;

  mpv_ = mpv_create();
  if (!mpv_) {
    error = "mpv_create failed";
    return false;
  }

  // mpv draws through the render API and takes no input; the rest is tuned for
  // playing from a network server. 'quiet' options are skipped silently by an
  // mpv that doesn't know them.
  struct Option { const char* name; const char* value; bool quiet; };
  static const Option options[] = {
    // Bilinear scaling, no dithering, no LUT scalers: what the PS4's GPU
    // affords at 1080p next to the UI.
    {"profile", "fast", false},
    {"vo", "libmpv", false},
    {"idle", "yes", false},
    {"keep-open", "no", false},
    {"terminal", "no", false},
    {"config", "no", false},
    {"load-scripts", "no", false},
    {"osc", "no", true},
    {"load-stats-overlay", "no", true},
    {"load-console", "no", true},
    {"load-osd-console", "no", true},
    {"load-auto-profiles", "no", true},
    {"load-select", "no", true},
    {"load-commands", "no", true},
    {"load-context-menu", "no", true},
    {"load-positioning", "no", true},
    {"ytdl", "no", true},
    {"input-default-bindings", "no", false},
    {"input-vo-keyboard", "no", false},
    {"osd-level", "0", false},
    {"hwdec", "no", false},
#if defined(__ORBIS__)
    // H.264 and HEVC on the console's hardware decoder (FFmpeg's
    // h264_videodec2, hevc_videodec2). To mpv these are ordinary decoders that
    // write each picture straight into the renderer's buffers (direct
    // rendering, below). A stream they cannot open goes to the rest of the
    // list; one the hardware refuses later is handed over by the decoder.
    // The console's decoders first; mpv falls back to FFmpeg's own after
    // them. h264_videodec2 leaves H.264 beyond 1080p at more than 30 fps to
    // FFmpeg's decoder, as the console's doesn't keep up with it.
    {"vd", "h264_videodec2,hevc_videodec2", false},
    // FFmpeg's own decoders on all the cores the application has, rather
    // than as many as FFmpeg finds.
    {"vd-lavc-threads", "7", false},
    // mpv thinks direct rendering is slow on Mesa's GL (zink) and turns it off;
    // on the console's unified memory it is not.
    {"vd-lavc-dr", "yes", false},
#endif
    // From the decoded picture: the renderer's would have to run on the main
    // thread (see Blocking()).
    {"screenshot-sw", "yes", false},
    // Cover art is shown by the UI, from the server's metadata.
    {"audio-display", "no", false},
    // A subtitle language picked by hand means subtitles on, even when the
    // sound is in that language too.
    {"subs-with-matching-audio", "yes", true},
    {"network-timeout", "30", false},
    // HLS and DASH: the highest-bitrate variant for the whole stream (see
    // player.h).
    {"hls-bitrate", "max", false},
    // Set again for every file by Open(); see kReconnectOptions.
    {"stream-lavf-o", kReconnectOptions, false},
#if defined(__ORBIS__)
    // The demuxer cache shares the pool with the GPU's memory.
    {"demuxer-max-bytes", "64MiB", false},
    {"demuxer-max-back-bytes", "16MiB", false},
#endif
  };
  for (const Option& o : options) {
    const int rc = mpv_set_option_string(mpv_, o.name, o.value);
    if (rc < 0 && !o.quiet)
      std::fprintf(stderr, "mpv: option %s=%s: %s\n", o.name, o.value,
                   mpv_error_string(rc));
  }
  if (const char* ca = std::getenv("SSL_CERT_FILE"))
    mpv_set_option_string(mpv_, "tls-ca-file", ca);

  // Subtitles in the UI's typeface, from the app's font directory, so they look
  // the same without a system font setup.
  if (!fonts_dir.empty()) {
    mpv_set_option_string(mpv_, "sub-fonts-dir", fonts_dir.c_str());
    mpv_set_option_string(mpv_, "osd-fonts-dir", fonts_dir.c_str());
    mpv_set_option_string(mpv_, "sub-font", "LatoLatin");
    mpv_set_option_string(mpv_, "sub-bold", "yes");
  }

#if defined(__ORBIS__)
  // Frames paced to the display's refresh (ReportSwap() tells mpv when the
  // screen flips), with the audio resampled slightly to keep up. With A/V sync
  // instead, 60 fps video on a 60 Hz screen drops frames in runs as the clocks
  // drift. Video far from the refresh rate (25 fps on 60 Hz) keeps A/V sync.
  SDL_DisplayMode mode = {};
  const int refresh =
    SDL_GetCurrentDisplayMode(0, &mode) == 0 && mode.refresh_rate > 0 ? mode.refresh_rate : 60;
  mpv_set_option_string(mpv_, "video-sync", "display-resample");
  mpv_set_option_string(mpv_, "display-fps-override", std::to_string(refresh).c_str());
#endif

  // Extra mpv options for testing, as "name=value" words:
  //
  //   JTPLAY_MPV="hwdec=auto-safe ao=pulse" ./jtplay
  if (const char* extra = std::getenv("JTPLAY_MPV")) {
    std::string words = extra;
    size_t at = 0;
    while (at < words.size()) {
      const size_t end = std::min(words.find(' ', at), words.size());
      const std::string word = words.substr(at, end - at);
      const size_t eq = word.find('=');
      if (eq != std::string::npos) {
        const int rc = mpv_set_option_string(mpv_, word.substr(0, eq).c_str(),
                                             word.substr(eq + 1).c_str());
        if (rc < 0)
          std::fprintf(stderr, "mpv: option %s: %s\n", word.c_str(), mpv_error_string(rc));
      }
      at = end + 1;
    }
  }

#ifdef JTPLAY_SMB
  // Playing from SMB: mpv reads "smb2://" addresses through libsmb2.
  if (!smb::AddMpvProtocol(mpv_))
    std::fprintf(stderr, "smb: mpv would not take the smb2 protocol; SMB files will not play\n");
#endif
  int rc = mpv_initialize(mpv_);
  if (rc < 0) {
    error = std::string("mpv_initialize: ") + mpv_error_string(rc);
    mpv_terminate_destroy(mpv_);
    mpv_ = nullptr;
    return false;
  }

  // The read-ahead for files and on-demand streams, JTPLAY_MPV included; Open()
  // shortens it for live streams.
  for (auto [name, into] : {std::pair{"cache-secs", &cache_secs_},
                            std::pair{"demuxer-readahead-secs", &readahead_secs_},
                            std::pair{"user-agent", &default_user_agent_}}) {
    if (char* value = mpv_get_property_string(mpv_, name)) {
      *into = value;
      mpv_free(value);
    }
  }

  mpv_opengl_init_params gl_init = {};
  gl_init.get_proc_address = GetProcAddress;
  // Advanced control: the decoders get their picture buffers from the renderer
  // (direct rendering), which mpv asks this thread for. So this thread may
  // never wait for the mpv core, which may be waiting for it; see Blocking()
  // and ServeRenderer().
  int advanced_control = 1;
  mpv_render_param params[] = {
    {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
    {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
    {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced_control},
    {MPV_RENDER_PARAM_INVALID, nullptr},
  };
  render_thread_ = std::this_thread::get_id();
  rc = mpv_render_context_create(&render_, mpv_, params);
  if (rc < 0) {
    error = std::string("mpv's OpenGL renderer: ") + mpv_error_string(rc);
    mpv_terminate_destroy(mpv_);
    mpv_ = nullptr;
    render_ = nullptr;
    return false;
  }

  // mpv's messages go to stderr; JTPLAY_MPV_LOG=v (or debug) for more.
  const char* log_level = std::getenv("JTPLAY_MPV_LOG");
  mpv_request_log_messages(mpv_, log_level && *log_level ? log_level : "warn");
  mpv_observe_property(mpv_, kPropTimePos, "time-pos", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, kPropDuration, "duration", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, kPropPause, "pause", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, kPropSeekable, "seekable", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, kPropVid, "vid", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, kPropAid, "aid", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, kPropTrackList, "track-list", MPV_FORMAT_NODE);
  mpv_observe_property(mpv_, kPropSid, "sid", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, kPropCacheTime, "demuxer-cache-time", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, kPropSpeed, "speed", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, kPropChapterList, "chapter-list", MPV_FORMAT_NODE);
  mpv_observe_property(mpv_, kPropChapter, "chapter", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, kPropMetadata, "metadata", MPV_FORMAT_NODE);
  mpv_observe_property(mpv_, kPropGamma, "video-params/gamma", MPV_FORMAT_STRING);

  quitting_ = false;
  event_thread_ = std::thread(&Player::EventThread, this);
  return true;
}

void Player::Shutdown() {
  if (!mpv_)
    return;
  active_ = false;
  quitting_ = true;
  mpv_wakeup(mpv_);
  Blocking([this] {
    if (event_thread_.joinable())
      event_thread_.join();
  });
  // The renderer goes first, while the GL context is still current.
  if (render_) {
    ReleaseVideoTarget(); // GL objects; the context is still current here
    mpv_render_context_free(render_);
  }
  render_ = nullptr;
  mpv_terminate_destroy(mpv_);
  mpv_ = nullptr;
}

void Player::Command(const char* const* args) {
  if (mpv_)
    mpv_command_async(mpv_, 0, const_cast<const char**>(args));
}

void Player::ResetFileState() {
  active_ = false;
  // A new file's first frame must be rendered, not the last one's copy.
  video_frame_ready_ = false;
  playing_id_ = -1;
  seekable_ = false;
  paused_ = false;
  position_us_ = -1;
  duration_us_ = -1;
  video_id_ = -1;
  audio_id_ = -1;
  sub_id_ = -1;
  buffered_us_ = -1;
  chapter_ = -1;
  {
    std::lock_guard<std::mutex> lock(tracks_mutex_);
    chapters_.clear();
    stream_title_.clear();
    video_tracks_.clear();
    audio_tracks_.clear();
    sub_tracks_.clear();
  }
  vtrack_count_ = 0;
  atrack_count_ = 0;
}

// ---------------------------------------------------------------------------
// Opening and stopping (app worker thread)
// ---------------------------------------------------------------------------

bool Player::Open(const Media& media, std::string& error, int64_t start_seconds) {
  if (!mpv_) {
    error = "the player is not available";
    return false;
  }
  const std::string& url = media.url;

  Stop();

  // The stream's request headers, for this file only. mpv has options of its
  // own for two of them (and would send those twice); the rest go as a list.
  {
    std::string user_agent = default_user_agent_;
    std::string referrer;
    std::vector<std::string> fields;
    for (const auto& header : media.headers) {
      if (!::strcasecmp(header.first.c_str(), "User-Agent"))
        user_agent = header.second;
      else if (!::strcasecmp(header.first.c_str(), "Referer"))
        referrer = header.second;
      else
        fields.push_back(header.first + ": " + header.second);
    }
    mpv_set_property_string(mpv_, "user-agent", user_agent.c_str());
    mpv_set_property_string(mpv_, "referrer", referrer.c_str());
    std::vector<mpv_node> values(fields.size());
    for (size_t i = 0; i < fields.size(); i++) {
      values[i].format = MPV_FORMAT_STRING;
      values[i].u.string = const_cast<char*>(fields[i].c_str());
    }
    mpv_node_list list = {};
    list.num = (int)values.size();
    list.values = values.data();
    mpv_node node = {};
    node.format = MPV_FORMAT_NODE_ARRAY;
    node.u.list = &list;
    mpv_set_property(mpv_, "http-header-fields", MPV_FORMAT_NODE, &node);
  }

  // Undo what the last file left set.
  mpv_set_property_string(mpv_, "pause", "no");
  mpv_set_property_string(mpv_, "speed", "1");
  speed_ = 1.0;
  mpv_set_property_string(mpv_, "sub-delay", "0");
  // "start" applies to every later file, so it is set for each one.
  const std::string start = start_seconds > 0 ? std::to_string(start_seconds) : "none";
  mpv_set_property_string(mpv_, "start", start.c_str());
  // Per file too: reconnecting suits plain files, not HLS/DASH segments.
  const bool clips = IsClipList(url);
  const bool adaptive = clips || IsAdaptivePlaylist(url);
  mpv_set_property_string(mpv_, "stream-lavf-o",
                          adaptive ? "" : kReconnectOptions);
  const bool live = adaptive && !clips && IsLiveStream(url, media.headers);
  // A live stream reads only a little ahead, so an audio switch is quick; see
  // kLiveReadaheadSecs.
  //
  // demuxer-lavf-linearize-timestamps stays off on purpose. It would hide the
  // position jumping back at every ad break of a live stream (Pluto TV), but it
  // corrects only the tracks being read at the time: an audio track picked
  // later is never heard, and on demand an audio switch left the picture
  // minutes behind.
  for (auto [name, normal] : {std::pair{"cache-secs", &cache_secs_},
                              std::pair{"demuxer-readahead-secs", &readahead_secs_}}) {
    const char* value = live ? kLiveReadaheadSecs : normal->c_str();
    if (*value)
      mpv_set_property_string(mpv_, name, value);
  }
  // A clip list's playlists are data: URIs, so the demuxer is told they are
  // HLS.
  mpv_set_property_string(mpv_, "demuxer-lavf-format", clips ? "hls" : "");
  // Some mpv builds refuse the ffmpeg:// parts of an EDL as "potentially
  // unsafe". A clip list comes from a plugin, not a server, so it is trusted;
  // other files keep the default.
  mpv_set_property_string(mpv_, "load-unsafe-playlists", clips ? "yes" : "no");
  // mpv keeps the subtitles it has read across a seek and drops repeats only by
  // file position and time. The WebVTT segments of HLS and DASH are read again
  // after a seek and showed every line twice (TV4 Play), so they are dropped on
  // seek. Plain files keep the default, which mpv recommends.
  mpv_set_property_string(mpv_, "sub-clear-on-seek", adaptive ? "yes" : "no");

  int64_t starts_before;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    starts_before = started_count_;
    // Together, so an AbortOpen() sees either no open or this one.
    opening_ = true;
    abort_open_ = false;
    redirects_.clear();
    end_error_.clear();
    last_log_error_.clear();
  }

  // loadfile answers with the playlist entry it made; the event thread reports
  // its start, load and end.
  const char* cmd[] = {"loadfile", url.c_str(), "replace", nullptr};
  mpv_node result = {};
  int rc = mpv_command_ret(mpv_, cmd, &result);
  if (rc < 0) {
    opening_ = false;
    error = std::string("unable to open the stream: ") + mpv_error_string(rc);
    return false;
  }
  int64_t id = NodeInt(MapGet(&result, "playlist_entry_id"), -1);
  mpv_free_node_contents(&result);

  std::unique_lock<std::mutex> lock(mutex_);
  const auto deadline = std::chrono::steady_clock::now() + kOpenTimeout;
  auto done = [&] {
    if (quitting_ || abort_open_)
      return true;
    // An mpv too old to name the entry: the first file started after the
    // command is the one.
    if (id < 0 && started_count_ > starts_before)
      id = started_id_;
    // What was opened was a playlist (a station's .pls or .m3u): wait for its
    // first entry instead, which may be a playlist again.
    for (int hops = 0; id >= 0 && hops < 16; hops++) {
      const auto next = redirects_.find(id);
      if (next == redirects_.end())
        break;
      id = next->second;
    }
    return id >= 0 && (loaded_id_ == id || ended_id_ == id);
  };
  // In steps, so that the opener's cancel token (see net::Cancel) ends the wait
  // too: an AbortOpen() from before this open began found nothing to abort.
  bool settled = false;
  while (!(settled = done())) {
    if (net::Cancelled()) {
      abort_open_ = true;
      settled = true;
      break;
    }
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    cv_.wait_for(lock, std::chrono::milliseconds(100));
  }

  // A file that loaded and already ended (a very short clip) counts as opened;
  // AtEnd() then moves on.
  if (!settled || quitting_ || abort_open_ || loaded_id_ != id) {
    std::string why = !settled ? "timed out" : end_error_;
    if (!last_log_error_.empty())
      why = last_log_error_;
    if (abort_open_)
      why = "cancelled";
    lock.unlock();
    opening_ = false;
    const char* stop[] = {"stop", nullptr};
    mpv_command(mpv_, stop);
    error = "unable to open the stream" + (why.empty() ? "" : ": " + why);
    return false;
  }
  lock.unlock();

  playing_id_ = id;

  // The tracks are known once the file is loaded: ask now rather than wait for
  // the property event, so the UI has them from the start.
  mpv_node tracks = {};
  if (mpv_get_property(mpv_, "track-list", MPV_FORMAT_NODE, &tracks) >= 0) {
    UpdateTracks(&tracks);
    mpv_free_node_contents(&tracks);
  }
  int seekable = 0;
  if (mpv_get_property(mpv_, "seekable", MPV_FORMAT_FLAG, &seekable) >= 0)
    seekable_ = seekable != 0;
  mpv_node chapters = {};
  if (mpv_get_property(mpv_, "chapter-list", MPV_FORMAT_NODE, &chapters) >= 0) {
    UpdateChapters(&chapters);
    mpv_free_node_contents(&chapters);
  }

  // External subtitles, added without waiting (a slow or missing file must not
  // hold up the picture). They come after mpv picked among the file's own
  // tracks, so the preferred language is applied here, unless the file had a
  // subtitle on already.
  std::string preferred;
  {
    std::lock_guard<std::mutex> tracks_lock(tracks_mutex_);
    preferred = sub_languages_;
  }
  bool selected = sub_id_ >= 0;
  for (const Media::Subtitle& sub : media.subtitles) {
    if (sub.url.empty())
      continue;
    const std::string title = !sub.title.empty() ? sub.title : sub.language;
    const bool select = !selected && LanguageListed(preferred, sub.language);
    selected = selected || select;
    const char* add[] = {"sub-add", sub.url.c_str(), select ? "select" : "auto", title.c_str(),
                         sub.language.c_str(), nullptr};
    // Without a language, the trailing arguments are left off.
    if (sub.language.empty())
      add[title.empty() ? 3 : 4] = nullptr;
    mpv_command_async(mpv_, 0, add);
  }

  if (!media.avoid_audio.empty())
    AvoidAudio(media.avoid_audio);

  // Nothing to look at: draw the sound instead. Decided on a copy of the track
  // list, which the event thread may replace meanwhile.
  if (vtrack_count_ == 0) {
    const std::vector<AudioTrackInfo> audio = AudioTracks();
    if (!audio.empty())
      SetVisualizer(audio_id_ >= 0 ? audio_id_.load() : audio.front().stream_index);
  }

  active_ = true;
  opening_ = false;
  return true;
}

void Player::AbortOpen() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!opening_)
    return;
  abort_open_ = true;
  cv_.notify_all();
}

void Player::Stop() {
  if (!mpv_)
    return;
  active_ = false;
  // Synchronous, so a stop the app asks for is done when this returns.
  Blocking([this] {
    const char* stop[] = {"stop", nullptr};
    mpv_command(mpv_, stop);
  });
  if (vis_aid_ >= 0)
    SetVisualizer(-1);
  ResetFileState();
}

bool Player::AtEnd() const {
  if (!active_)
    return false;
  std::lock_guard<std::mutex> lock(mutex_);
  return ended_id_ >= 0 && ended_id_ == playing_id_;
}

void Player::SetVisualizer(int aid) {
  const std::string graph = aid >= 0 ? VisualizerGraph(aid) : std::string();
  int rc = 0;
  Blocking([&] { rc = mpv_set_property_string(mpv_, "lavfi-complex", graph.c_str()); });
  if (rc < 0) {
    std::fprintf(stderr, "mpv: no spectrum: %s\n", mpv_error_string(rc));
    vis_aid_ = -1;
    return;
  }
  vis_aid_ = aid;
}

// ---------------------------------------------------------------------------
// Events (event thread)
// ---------------------------------------------------------------------------

namespace {
// At most this much of a long text goes to the log. A clip list's URL holds
// all its playlists (hundreds of KB, see IsClipList), and the console's log
// is slow: printed whole, it held up playback for half a minute.
constexpr size_t kMaxLogText = 300;

// 'text' cut to kMaxLogText, saying how long it was.
std::string LogClip(std::string text) {
  if (text.size() > kMaxLogText) {
    const size_t size = text.size();
    text.resize(kMaxLogText);
    text += "... (" + std::to_string(size) + " bytes)";
  }
  return text;
}

// A URL without its user name and password (smb://user:pass@host/...), for the
// log, cut short if long.
std::string LogSafeUrl(const char* url) {
  std::string s = url ? url : "";
  const size_t scheme = s.find("://");
  if (scheme != std::string::npos) {
    const size_t host = scheme + 3;
    const size_t at = s.find('@', host);
    const size_t slash = s.find('/', host);
    if (at != std::string::npos && (slash == std::string::npos || at < slash))
      s.erase(host, at + 1 - host);
  }
  return LogClip(std::move(s));
}
} // namespace

// Logs the selected track of a type ("video", "audio") and its decoder, once
// per file and again when the decoder changes.
void Player::LogDecoder(const char* type, std::string& last) {
  mpv_node list;
  if (mpv_get_property(mpv_, "track-list", MPV_FORMAT_NODE, &list) < 0)
    return;
  if (list.format == MPV_FORMAT_NODE_ARRAY && list.u.list) {
    for (int i = 0; i < list.u.list->num; i++) {
      const mpv_node* track = &list.u.list->values[i];
      const mpv_node* selected = MapGet(track, "selected");
      if (NodeString(MapGet(track, "type")) != type || !selected ||
          selected->format != MPV_FORMAT_FLAG || !selected->u.flag)
        continue;
      const std::string decoder = NodeString(MapGet(track, "decoder"));
      if (decoder.empty() || decoder == last)
        break;
      last = decoder;
      // FFmpeg's *_videodec2 decoders are the console's hardware decoder
      const bool hardware = decoder.find("_videodec2") != std::string::npos;
      const std::string codec = NodeString(MapGet(track, "codec"));
      if (!std::strcmp(type, "video")) {
        std::fprintf(stderr, "jtplay: video %s %lldx%lld, decoder %s (%s)\n", codec.c_str(),
                     (long long)NodeInt(MapGet(track, "demux-w"), 0),
                     (long long)NodeInt(MapGet(track, "demux-h"), 0), decoder.c_str(),
                     hardware ? "hardware" : "software");
      } else {
        std::fprintf(stderr, "jtplay: audio %s %lld Hz %s, decoder %s\n", codec.c_str(),
                     (long long)NodeInt(MapGet(track, "demux-samplerate"), 0),
                     NodeString(MapGet(track, "demux-channels")).c_str(), decoder.c_str());
      }
      break;
    }
  }
  mpv_free_node_contents(&list);
}

void Player::EventThread() {
  while (!quitting_) {
    mpv_event* event = mpv_wait_event(mpv_, -1);
    switch (event->event_id) {
    case MPV_EVENT_SHUTDOWN:
      quitting_ = true;
      cv_.notify_all();
      return;

    case MPV_EVENT_LOG_MESSAGE: {
      const auto* msg = static_cast<const mpv_event_log_message*>(event->data);
      // A message repeated back to back is counted, not printed again: a flood
      // of them would keep this thread busy writing to a slow console.
      if (log_repeat_text_ == msg->text) {
        log_repeats_++;
      } else {
        if (log_repeats_ > 0)
          std::fprintf(stderr, "mpv: last message repeated %d more times\n",
                       log_repeats_);
        log_repeats_ = 0;
        log_repeat_text_ = msg->text;
        std::string text = msg->text;
        if (!text.empty() && text.back() == '\n')
          text.pop_back();
        std::fprintf(stderr, "mpv[%s] %s: %s\n", msg->prefix, msg->level,
                     LogClip(std::move(text)).c_str());
      }
      if (msg->log_level <= MPV_LOG_LEVEL_ERROR) {
        std::string text = msg->text;
        while (!text.empty() && (text.back() == '\n' || text.back() == '.'))
          text.pop_back();
        std::lock_guard<std::mutex> lock(mutex_);
        last_log_error_ = text;
      }
      // mpv's EDL demuxer warns "has unknown duration" and then makes the
      // timeline as long as what it has seen so far.
      if (std::strstr(msg->text, "has unknown duration"))
        duration_unreliable_ = true;
      break;
    }

    case MPV_EVENT_START_FILE: {
      const auto* start = static_cast<const mpv_event_start_file*>(event->data);
      std::lock_guard<std::mutex> lock(mutex_);
      started_count_++;
      started_id_ = start ? start->playlist_entry_id : -1;
      duration_unreliable_ = false; // per file; the log may set it again
      logged_video_decoder_.clear();
      logged_audio_decoder_.clear();
      cv_.notify_all();
      break;
    }

    case MPV_EVENT_FILE_LOADED: {
      // Open() goes on first; the log can wait.
      {
        std::lock_guard<std::mutex> lock(mutex_);
        loaded_id_ = started_id_;
        cv_.notify_all();
      }
      char* path = mpv_get_property_string(mpv_, "path");
      char* format = mpv_get_property_string(mpv_, "file-format");
      std::fprintf(stderr, "jtplay: playing %s (%s)\n", LogSafeUrl(path).c_str(),
                   format ? format : "unknown format");
      mpv_free(path);
      mpv_free(format);
      break;
    }

    case MPV_EVENT_VIDEO_RECONFIG:
      LogDecoder("video", logged_video_decoder_);
      break;

    case MPV_EVENT_AUDIO_RECONFIG:
      LogDecoder("audio", logged_audio_decoder_);
      break;

    case MPV_EVENT_END_FILE: {
      const auto* end = static_cast<const mpv_event_end_file*>(event->data);
      std::lock_guard<std::mutex> lock(mutex_);
      // A playlist ends as soon as it is read: its entries take its place.
      if (end->reason == MPV_END_FILE_REASON_REDIRECT && end->playlist_insert_id > 0) {
        redirects_[end->playlist_entry_id] = end->playlist_insert_id;
        cv_.notify_all();
        break;
      }
      ended_id_ = end->playlist_entry_id;
      if (end->reason != MPV_END_FILE_REASON_STOP && end->reason != MPV_END_FILE_REASON_REDIRECT)
        std::fprintf(stderr, "mpv: entry %lld ended (%s)\n", (long long)end->playlist_entry_id,
                     end->reason == MPV_END_FILE_REASON_EOF ? "eof"
                     : end->reason == MPV_END_FILE_REASON_ERROR ? mpv_error_string(end->error)
                     : "quit");
      if (end->reason == MPV_END_FILE_REASON_ERROR)
        end_error_ = mpv_error_string(end->error);
      cv_.notify_all();
      break;
    }

    case MPV_EVENT_PROPERTY_CHANGE: {
      const auto* prop = static_cast<const mpv_event_property*>(event->data);
      switch (event->reply_userdata) {
      case kPropTimePos:
        position_us_ = PropertyUs(prop);
        break;
      case kPropDuration: {
        // A real duration is fixed once playback has started; one that keeps
        // moving (a growing live playlist, a bitrate estimate) is not.
        const int64_t now = PropertyUs(prop);
        const int64_t before = duration_us_.load();
        if (now >= 0 && before >= 0 && position_us_.load() >= 0 &&
            std::llabs(now - before) > kDurationDriftUs)
          duration_unreliable_ = true;
        duration_us_ = now;
        break;
      }
      case kPropPause:
        paused_ = PropertyFlag(prop);
        break;
      case kPropSeekable:
        seekable_ = PropertyFlag(prop);
        break;
      case kPropVid:
        video_id_ = (int)PropertyInt(prop, -1);
        break;
      case kPropAid:
        audio_id_ = (int)PropertyInt(prop, -1);
        break;
      case kPropSid:
        sub_id_ = (int)PropertyInt(prop, -1); // "no" arrives as no int
        break;
      case kPropCacheTime:
        buffered_us_ = PropertyUs(prop);
        break;
      case kPropSpeed:
        if (prop->format == MPV_FORMAT_DOUBLE && prop->data)
          speed_ = *static_cast<const double*>(prop->data);
        break;
      case kPropTrackList:
        if (prop->format == MPV_FORMAT_NODE && prop->data)
          UpdateTracks(static_cast<const mpv_node*>(prop->data));
        break;
      case kPropChapterList:
        if (prop->format == MPV_FORMAT_NODE && prop->data)
          UpdateChapters(static_cast<const mpv_node*>(prop->data));
        break;
      case kPropChapter:
        chapter_ = (int)PropertyInt(prop, -1);
        break;
      case kPropMetadata:
        if (prop->format == MPV_FORMAT_NODE && prop->data)
          UpdateMetadata(static_cast<const mpv_node*>(prop->data));
        break;
      case kPropGamma: {
        // The video's transfer function; unavailable without video.
        const char* gamma = prop->format == MPV_FORMAT_STRING && prop->data
                              ? *static_cast<char* const*>(prop->data) : nullptr;
        hdr_video_ = gamma && (!std::strcmp(gamma, "pq") || !std::strcmp(gamma, "hlg"));
        break;
      }
      }
      break;
    }

    case MPV_EVENT_COMMAND_REPLY:
    case MPV_EVENT_SET_PROPERTY_REPLY:
      if (event->error < 0)
        std::fprintf(stderr, "mpv: %s\n", mpv_error_string(event->error));
      break;

    default:
      break;
    }
  }
}

// The file's or station's tags, from mpv's "metadata" map (key case varies with
// the container). A station's ICY title wins; otherwise artist and title.
void Player::UpdateMetadata(const mpv_node* map) {
  std::string icy, title, artist;
  if (map && map->format == MPV_FORMAT_NODE_MAP && map->u.list) {
    for (int i = 0; i < map->u.list->num; i++) {
      const char* key = map->u.list->keys[i];
      const std::string value = NodeString(&map->u.list->values[i]);
      if (!::strcasecmp(key, "icy-title"))
        icy = value;
      else if (!::strcasecmp(key, "title"))
        title = value;
      else if (!::strcasecmp(key, "artist"))
        artist = value;
    }
  }
  std::string text = !icy.empty() ? icy
                     : !artist.empty() && !title.empty() ? artist + " \u2013 " + title
                     : title;
  // Stations pad theirs, and some send only a separator between songs.
  const size_t begin = text.find_first_not_of(" \t\r\n-");
  const size_t end = text.find_last_not_of(" \t\r\n-");
  text = begin == std::string::npos ? std::string() : text.substr(begin, end - begin + 1);
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  stream_title_ = text;
}

// See Media::avoid_audio. Called once the file is open and mpv has made its
// pick.
void Player::AvoidAudio(const std::vector<std::string>& languages) {
  std::string preferred;
  {
    std::lock_guard<std::mutex> lock(tracks_mutex_);
    preferred = audio_languages_;
  }
  auto avoided = [&](const std::string& lang) {
    for (const std::string& a : languages)
      if (!::strcasecmp(a.c_str(), lang.c_str()))
        return true;
    return false;
  };

  mpv_node list;
  if (mpv_get_property(mpv_, "track-list", MPV_FORMAT_NODE, &list) < 0)
    return;
  const mpv_node* selected = nullptr;
  if (list.format == MPV_FORMAT_NODE_ARRAY && list.u.list) {
    for (int i = 0; i < list.u.list->num; i++) {
      const mpv_node* track = &list.u.list->values[i];
      if (NodeString(MapGet(track, "type")) == "audio" && NodeFlag(MapGet(track, "selected")))
        selected = track;
    }
  }
  const std::string lang = selected ? NodeString(MapGet(selected, "lang")) : std::string();
  if (selected && avoided(lang) && !LanguageListed(preferred, lang)) {
    // Another language, from the same variant of the stream if it has one.
    const int64_t program = NodeInt(MapGet(selected, "program-id"), -1);
    int64_t pick = -1;
    for (int pass = 0; pass < 2 && pick < 0; pass++) {
      for (int i = 0; i < list.u.list->num && pick < 0; i++) {
        const mpv_node* track = &list.u.list->values[i];
        if (NodeString(MapGet(track, "type")) != "audio" ||
            avoided(NodeString(MapGet(track, "lang"))))
          continue;
        if (pass == 0 && program >= 0 && NodeInt(MapGet(track, "program-id"), -1) != program)
          continue;
        pick = NodeInt(MapGet(track, "id"), -1);
      }
    }
    if (pick >= 0) {
      const std::string id = std::to_string(pick);
      mpv_set_property_string(mpv_, "aid", id.c_str());
    }
  }
  mpv_free_node_contents(&list);
}

std::string Player::StreamTitle() const {
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  return stream_title_;
}

// The tracks from mpv's track-list, labelled from their language and title, the
// codec, and for video the size and frame rate, for audio the channels, sample
// rate and bitrate.
//
// An HLS or DASH stream with audio inside each variant (Pluto TV) has an audio
// track per variant, all the same sound. Only the playing variant's is listed:
// picking another would only make FFmpeg fetch a second variant, out of step
// with the picture. Such tracks carry their variant's bitrate ("hls-bitrate");
// separate audio renditions (another language, SVT Play) have none and are all
// listed.
void Player::UpdateTracks(const mpv_node* list) {
  std::vector<VideoTrackInfo> video;
  std::vector<AudioTrackInfo> audio;
  std::vector<SubtitleTrackInfo> subs;

  // The variant playing: the shown video track's, or without video the audio
  // track's. -1 for plain files.
  int64_t program = -1, program_bitrate = 0;
  if (list && list->format == MPV_FORMAT_NODE_ARRAY && list->u.list) {
    for (const char* kind : {"video", "audio"}) {
      for (int i = 0; i < list->u.list->num && program < 0; i++) {
        const mpv_node* track = &list->u.list->values[i];
        if (NodeString(MapGet(track, "type")) != kind ||
            !NodeFlag(MapGet(track, "selected")) ||
            NodeFlag(MapGet(track, "albumart")) ||
            NodeInt(MapGet(track, "hls-bitrate"), 0) <= 0)
          continue;
        program = NodeInt(MapGet(track, "program-id"), -1);
        program_bitrate = NodeInt(MapGet(track, "hls-bitrate"), 0);
      }
    }
  }

  if (list && list->format == MPV_FORMAT_NODE_ARRAY && list->u.list) {
    for (int i = 0; i < list->u.list->num; i++) {
      const mpv_node* track = &list->u.list->values[i];
      const std::string type = NodeString(MapGet(track, "type"));
      const bool is_video = type == "video";
      const bool is_sub = type == "sub";
      if (!is_video && !is_sub && type != "audio")
        continue;
      // Cover art is a video track in name only; not selectable.
      if (is_video && NodeFlag(MapGet(track, "albumart")))
        continue;
      // Another variant's copy of the sound; see above.
      if (type == "audio" && program >= 0 && !NodeFlag(MapGet(track, "selected"))) {
        const int64_t bitrate = NodeInt(MapGet(track, "hls-bitrate"), 0);
        if (bitrate > 0 && bitrate != program_bitrate &&
            NodeInt(MapGet(track, "program-id"), -1) != program)
          continue;
      }

      std::string label;
      auto append = [&label](const std::string& part) {
        if (!part.empty())
          label += (label.empty() ? "" : " · ") + part;
      };
      const std::string lang = NodeString(MapGet(track, "lang"));
      if (lang != "und")
        append(lang);
      append(NodeString(MapGet(track, "title")));

      const std::string codec = CodecName(NodeString(MapGet(track, "codec")));
      if (is_sub) {
        append(codec);
        if (NodeFlag(MapGet(track, "forced")))
          append("Forced");
        if (NodeFlag(MapGet(track, "external")))
          append("External");
      } else if (is_video) {
        append(codec);
        append(ResolutionName(NodeInt(MapGet(track, "demux-w"), 0),
                              NodeInt(MapGet(track, "demux-h"), 0)));
        const mpv_node* fps = MapGet(track, "demux-fps");
        if (fps && fps->format == MPV_FORMAT_DOUBLE)
          append(FrameRateName(fps->u.double_));
      } else {
        append(codec);
        // A layout the container doesn't name comes out as "unknownN".
        std::string channels = NodeString(MapGet(track, "demux-channels"));
        if (channels.empty() || channels.compare(0, 7, "unknown") == 0) {
          const int64_t n = NodeInt(MapGet(track, "demux-channel-count"), 0);
          channels = n == 1 ? "mono" : n == 2 ? "stereo" : n > 0 ? std::to_string(n) + "ch" : "";
        }
        append(ChannelsName(channels));
        append(SampleRateName(NodeInt(MapGet(track, "demux-samplerate"), 0)));
        // Where the container says.
        append(BitrateName(NodeInt(MapGet(track, "demux-bitrate"), 0)));
      }

      std::vector<TrackInfo>& into = is_sub ? subs : is_video ? video : audio;
      TrackInfo t;
      t.stream_index = (int)NodeInt(MapGet(track, "id"), -1);
      t.label = label.empty() ? "Track " + std::to_string(into.size() + 1) : label;
      into.push_back(std::move(t));
    }
  }

  std::lock_guard<std::mutex> lock(tracks_mutex_);
  video_tracks_ = std::move(video);
  audio_tracks_ = std::move(audio);
  sub_tracks_ = std::move(subs);
  vtrack_count_ = (int)video_tracks_.size();
  atrack_count_ = (int)audio_tracks_.size();
}

void Player::UpdateChapters(const mpv_node* list) {
  std::vector<ChapterInfo> chapters;
  if (list && list->format == MPV_FORMAT_NODE_ARRAY && list->u.list) {
    for (int i = 0; i < list->u.list->num; i++) {
      const mpv_node* item = &list->u.list->values[i];
      const mpv_node* time = MapGet(item, "time");
      ChapterInfo c;
      if (time && time->format == MPV_FORMAT_DOUBLE)
        c.start_us = (int64_t)(time->u.double_ * 1e6);
      else
        c.start_us = NodeInt(time, 0) * 1000000;
      c.title = NodeString(MapGet(item, "title"));
      chapters.push_back(std::move(c));
    }
  }
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  chapters_ = std::move(chapters);
}

// ---------------------------------------------------------------------------
// Main thread
// ---------------------------------------------------------------------------

void Player::ReportSwap() {
  // mpv times its frames by these; ignored while no video is up.
  if (render_ && (active_ || opening_))
    mpv_render_context_report_swap(render_);
}

void Player::ServeRenderer() {
  // mpv's requests to the render thread: picture buffers for the decoders and
  // their release. Cheap when there are none.
  if (render_ && std::this_thread::get_id() == render_thread_)
    mpv_render_context_update(render_);
}

void Player::Blocking(const std::function<void()>& call) {
  // Off the render thread a call may simply wait.
  if (!render_ || std::this_thread::get_id() != render_thread_) {
    call();
    return;
  }
  // On it, the core may be waiting for this thread (a decoder for a buffer)
  // while the call waits for the core: the call gets a thread of its own, and
  // this one serves mpv's requests until it is done.
  std::atomic<bool> done{false};
  std::thread caller([&] {
    call();
    done = true;
  });
  while (!done) {
    mpv_render_context_update(render_);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  caller.join();
}

void Player::RenderVideo(int width, int height) {
  // Audio-only: the "video" is spectrum data, which the visualizer fetches
  // itself (RenderSpectrum).
  if (HasSpectrum())
    return;
  // Rendering starts with the open: mpv hands over the first frame before
  // Open() returns, and gives up on a renderer that doesn't take it within 200
  // ms.
  if (!render_ || !(active_ || opening_))
    return;

  // mpv renders a frame only when it has one. Rendering in between would be
  // wasted work, and the renderer allocates a little on every call (10 KB a
  // second at 60 calls). The last frame is kept in a texture and copied to the
  // screen instead.
  if (!EnsureVideoTarget(width, height)) {
    RenderTo(0, width, height); // no offscreen target: draw straight out
    return;
  }

  const uint64_t flags = mpv_render_context_update(render_);
  if ((flags & MPV_RENDER_UPDATE_FRAME) || !video_frame_ready_) {
    if (!RenderTo(video_fbo_, width, height))
      return;
    video_frame_ready_ = true;
  }

  // Same size and orientation: mpv drew into the target with FLIP_Y, just as
  // into the window.
  glBindFramebuffer(GL_READ_FRAMEBUFFER, video_fbo_);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT,
                    GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool Player::EnsureVideoTarget(int width, int height) {
  if (width <= 0 || height <= 0)
    return false;
  if (video_fbo_ && video_w_ == width && video_h_ == height)
    return true;
  ReleaseVideoTarget();

  glGenTextures(1, &video_tex_);
  if (!video_tex_)
    return false;
  glBindTexture(GL_TEXTURE_2D, video_tex_);
  // 10 bits per component, as the window has on the console: HDR10 video
  // needs them, and SDR video bands less.
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB10_A2, width, height, 0, GL_RGBA,
               GL_UNSIGNED_INT_2_10_10_10_REV, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glGenFramebuffers(1, &video_fbo_);
  if (!video_fbo_) {
    glBindTexture(GL_TEXTURE_2D, 0);
    ReleaseVideoTarget();
    return false;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, video_fbo_);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, video_tex_, 0);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, 0);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    ReleaseVideoTarget();
    return false;
  }
  video_w_ = width;
  video_h_ = height;
  video_frame_ready_ = false;
  return true;
}

void Player::ReleaseVideoTarget() {
  if (video_fbo_) {
    glDeleteFramebuffers(1, &video_fbo_);
    video_fbo_ = 0;
  }
  if (video_tex_) {
    glDeleteTextures(1, &video_tex_);
    video_tex_ = 0;
  }
  video_w_ = 0;
  video_h_ = 0;
  video_frame_ready_ = false;
}

bool Player::RenderSpectrum(unsigned fbo) {
  if (!HasSpectrum())
    return false;
  if (render_)
    mpv_render_context_update(render_);
  return RenderTo(fbo, kSpectrumWidth, kSpectrumHeight);
}

void Player::SetHdrOutput(bool hdr) {
  if (!mpv_ || hdr == hdr_output_)
    return;
  hdr_output_ = hdr;
  // Not mpv_set_option_string, which waits for the core (see Blocking()).
  const char* trc = hdr ? "pq" : "auto";
  const char* prim = hdr ? "bt.2020" : "auto";
  mpv_set_property_async(mpv_, 0, "target-trc", MPV_FORMAT_STRING, &trc);
  mpv_set_property_async(mpv_, 0, "target-prim", MPV_FORMAT_STRING, &prim);
  // A frame in the new color space, rather than the last one kept.
  video_frame_ready_ = false;
  std::fprintf(stderr, "video: %s output\n", hdr ? "HDR10" : "SDR");
}

bool Player::RenderTo(unsigned target, int width, int height) {
  // See RenderVideo.
  if (!render_ || !(active_ || opening_))
    return false;

  mpv_opengl_fbo fbo = {};
  fbo.fbo = (int)target;
  fbo.w = width;
  fbo.h = height;
  // The video target has 10 bits per component: mpv dithers to them.
  if (target && target == video_fbo_)
    fbo.internal_format = GL_RGB10_A2;
  int flip_y = 1;
  // The UI renders every frame anyway; mpv must not hold it up waiting for the
  // next video frame.
  int block = 0;
  mpv_render_param params[] = {
    {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
    {MPV_RENDER_PARAM_FLIP_Y, &flip_y},
    {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
    {MPV_RENDER_PARAM_INVALID, nullptr},
  };
  return mpv_render_context_render(render_, params) >= 0;
}

void Player::SeekRelative(int64_t delta_us) {
  if (!active_ || !CanSeek())
    return;

  // Seeking past the end would end the file and go on to the next item: stop a
  // second short instead.
  const int64_t pos = PositionUs();
  const int64_t dur = DurationUs();
  char amount[32];
  if (delta_us > 0 && pos >= 0 && dur > 0 && pos + delta_us > dur - 1000000) {
    std::snprintf(amount, sizeof(amount), "%.3f",
                  std::max<int64_t>(0, dur - 1000000) / 1e6);
    const char* cmd[] = {"seek", amount, "absolute", nullptr};
    Command(cmd);
    return;
  }
  std::snprintf(amount, sizeof(amount), "%.3f", delta_us / 1e6);
  const char* cmd[] = {"seek", amount, "relative", nullptr};
  Command(cmd);
}

void Player::SetPaused(bool paused) {
  if (!mpv_)
    return;
  paused_ = paused; // at once, for the UI; the property event confirms it
  int flag = paused ? 1 : 0;
  mpv_set_property_async(mpv_, 0, "pause", MPV_FORMAT_FLAG, &flag);
}

bool Player::TogglePause() {
  const bool paused = !paused_;
  SetPaused(paused);
  return paused;
}

std::vector<AudioTrackInfo> Player::AudioTracks() const {
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  return audio_tracks_;
}

int Player::CurrentAudioStream() const {
  // The spectrum's track is the filter's, not mpv's "aid".
  const int vis = vis_aid_;
  return vis >= 0 ? vis : audio_id_.load();
}

std::string Player::CurrentVideoLabel() const {
  const int id = video_id_;
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  for (const TrackInfo& t : video_tracks_)
    if (t.stream_index == id)
      return t.label;
  return {};
}

std::string Player::CurrentAudioLabel() const {
  const int id = CurrentAudioStream();
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  for (const TrackInfo& t : audio_tracks_)
    if (t.stream_index == id)
      return t.label;
  return {};
}

bool Player::SelectAudioTrack(int stream_index) {
  if (!active_ || stream_index == CurrentAudioStream())
    return false;
  bool known = false;
  for (const TrackInfo& t : AudioTracks())
    known |= t.stream_index == stream_index;
  if (!known)
    return false;
  if (vis_aid_ >= 0) {
    // The spectrum's graph names its track; build it again for this one.
    SetVisualizer(stream_index);
    return vis_aid_ == stream_index;
  }
  int64_t id = stream_index;
  mpv_set_property_async(mpv_, 0, "aid", MPV_FORMAT_INT64, &id);
  audio_id_ = stream_index;
  return true;
}

std::vector<SubtitleTrackInfo> Player::SubtitleTracks() const {
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  return sub_tracks_;
}

bool Player::SelectSubtitleTrack(int stream_index) {
  if (!active_ || stream_index == CurrentSubtitleStream())
    return false;
  if (stream_index >= 0) {
    bool known = false;
    for (const TrackInfo& t : SubtitleTracks())
      known |= t.stream_index == stream_index;
    if (!known)
      return false;
  }
  const std::string value = stream_index >= 0 ? std::to_string(stream_index) : "no";
  Blocking([&] { mpv_set_property_string(mpv_, "sid", value.c_str()); });
  sub_id_ = stream_index;
  return true;
}

bool Player::Snapshot(const std::string& path) {
  if (!mpv_ || !active_ || video_id_ < 0)
    return false;
  const char* cmd[] = {"screenshot-to-file", path.c_str(), "video", nullptr};
  int rc = 0;
  Blocking([&] { rc = mpv_command(mpv_, cmd); });
  return rc >= 0;
}

// ---------------------------------------------------------------------------
// Chapters and adjustments
// ---------------------------------------------------------------------------

std::vector<ChapterInfo> Player::Chapters() const {
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  return chapters_;
}

bool Player::SeekChapter(int index) {
  if (!mpv_ || !active_)
    return false;
  {
    std::lock_guard<std::mutex> lock(tracks_mutex_);
    if (index < 0 || index >= (int)chapters_.size())
      return false;
  }
  int64_t value = index;
  mpv_set_property_async(mpv_, 0, "chapter", MPV_FORMAT_INT64, &value);
  chapter_ = index; // at once, for the UI
  return true;
}

void Player::SetDouble(const char* name, double value) {
  if (mpv_)
    mpv_set_property_async(mpv_, 0, name, MPV_FORMAT_DOUBLE, &value);
}

void Player::SetFit(Fit fit) {
  fit_ = fit;
  if (!mpv_)
    return;
  // Fill crops to the screen (panscan), Stretch ignores the aspect ratio.
  Blocking([&] {
    mpv_set_property_string(mpv_, "keepaspect", fit == Fit::Stretch ? "no" : "yes");
  });
  SetDouble("panscan", fit == Fit::Fill ? 1.0 : 0.0);
}

void Player::SetAudioDelay(double seconds) {
  audio_delay_ = seconds;
  SetDouble("audio-delay", seconds);
}

void Player::SetSubtitleScale(double scale) {
  sub_scale_ = scale;
  SetDouble("sub-scale", scale);
}

void Player::SetPreferredLanguages(const std::string& audio, const std::string& subs) {
  if (!mpv_)
    return;
  Blocking([&] {
    mpv_set_property_string(mpv_, "alang", audio.c_str());
    mpv_set_property_string(mpv_, "slang", subs.c_str());
  });
  std::lock_guard<std::mutex> lock(tracks_mutex_);
  sub_languages_ = subs;
  audio_languages_ = audio;
}
