// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include <sys/stat.h>
#include <unistd.h>

#include <SDL.h>

#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include "app.h"
#include "app_internal.h"
#include "artcache.h"
#include "browse/dlna_source.h"
#include "browse/fs_source.h"
#include "browse/js_source.h"
#ifdef JTPLAY_SMB
#include "browse/smb_source.h"
#endif
#include "gamepad.h"
#include "icons.h"
#include "util/atomic_file.h"

#ifndef JTPLAY_VERSION
#define JTPLAY_VERSION "dev"
#endif

using namespace appdetail;

App::App() : player_(std::make_unique<Player>()) {}

App::~App() = default;

bool App::Initialize(Rml::Context* context, const Options& options, std::string& error) {
  context_ = context;
  std::srand((unsigned)std::time(nullptr));
  shuffle_seed_ = (uint32_t)std::rand() | 1u;

  if (!SetupDataModel(context, error))
    return false;

  const std::string doc_path = options.assets_dir + "/main.rml";
  if (!(document_ = context->LoadDocument(doc_path))) {
    error = "failed to load " + doc_path;
    return false;
  }

  document_->Show();
  document_->AddEventListener(Rml::EventId::Keydown, this, true);
  // Releases too: a short press of back and a held one do different things.
  document_->AddEventListener(Rml::EventId::Keyup, this, true);

  // The player draws with the window's GL context, current here. Without it
  // the app still browses; playing says why it can't.
  std::string player_error;
  if (!player_->Initialize(player_error, options.fonts_dir))
    Rml::Log::Message(Rml::Log::LT_WARNING, "No playback: %s", player_error.c_str());

  // Cache directory: artwork, plus the settings and the library. If it
  // can't be used, remote art is simply skipped and nothing is remembered.
  std::string cache_dir = options.cache_dir;
  if (cache_dir.empty()) {
    const char* base = std::getenv("XDG_CACHE_HOME");
    cache_dir = (base && *base) ? std::string(base)
      : (std::getenv("HOME") ? std::string(std::getenv("HOME")) + "/.cache"
                             : std::string("/tmp"));
    ::mkdir(cache_dir.c_str(), 0755); // the parent; artcache makes the leaf
    cache_dir += "/jtplay";
  }
  if (!artcache::Initialize(cache_dir))
    Rml::Log::Message(Rml::Log::LT_WARNING,
      "Cannot use cache directory '%s' (%s); remote artwork disabled",
      cache_dir.c_str(), std::strerror(errno));
  settings_path_ = cache_dir + "/settings.ini";
  cache_dir_ = cache_dir;
  LoadSettings();
  ApplyLanguages();
  library_.Load(cache_dir + "/library.xml");
  library_seen_ = library_.Generation();
  favorites_source_ = std::make_shared<library::LibrarySource>(
    library::LibrarySource::Kind::Favorites, library_, registry_);
  continue_source_ = std::make_shared<library::LibrarySource>(
    library::LibrarySource::Kind::ContinueWatching, library_, registry_);
  sources_source_ = std::make_shared<library::LibrarySource>(
    library::LibrarySource::Kind::Sources, library_, registry_);

  providers_.push_back(std::make_unique<browse::FsProvider>());
  providers_.push_back(std::make_unique<browse::DlnaProvider>(kDiscoveryWaitMs));
#ifdef JTPLAY_SMB
  // SMB servers that announce themselves over mDNS (browse/smb_source.h).
  providers_.push_back(std::make_unique<browse::SmbProvider>(kSmbDiscoveryWaitMs));
#endif

  // Plugins: the bundled scripts, then the user's own. They are only named
  // here; the scripts are read and run by the first search of their group,
  // on the discovery lane, so a slow or broken one cannot delay start-up.
  std::vector<std::string> plugin_dirs;
  for (const std::string& dir : {options.plugins_dir, options.user_plugins_dir})
    if (!dir.empty())
      plugin_dirs.push_back(dir);
  if (!plugin_dirs.empty()) {
    auto env = std::make_shared<browse::JsEnvironment>();
    env->data_dir = cache_dir + "/plugin-data";
    env->app_version = JTPLAY_VERSION;
#if defined(__SCE__)
    env->platform = "ps4";
#else
    env->platform = "linux";
#endif
    env->settings = plugin_settings_;
    env->log = [](browse::JsLogLevel level, const std::string& plugin, const std::string& text) {
      Rml::Log::Message(level == browse::JsLogLevel::Error ? Rml::Log::LT_ERROR
                        : level == browse::JsLogLevel::Warning ? Rml::Log::LT_WARNING
                                                               : Rml::Log::LT_INFO,
                        "[%s] %s", plugin.c_str(), text.c_str());
    };
    auto provider = std::make_unique<browse::JsProvider>(std::move(plugin_dirs), std::move(env));
    js_provider_ = provider.get();
    providers_.push_back(std::move(provider));
  }

  for (util::Worker& lane : lanes_)
    lane.Start();
  // Without it (port 1900 taken, no multicast) there is still the search,
  // and Refresh.
  if (!ssdp_listener_.Start([this](const std::string& udn, bool alive) {
        std::lock_guard<std::mutex> lock(ssdp_mutex_);
        if (ssdp_news_.size() < 256)
          ssdp_news_.emplace_back(udn, alive);
      }))
    std::fprintf(stderr, "ssdp: not listening for media servers coming and going\n");
  {
    std::lock_guard<std::mutex> lock(art_mutex_);
    art_running_ = true;
  }
  // Artwork comes from wherever a source's pictures are, often a server
  // that scales each one as it is asked: several at once, or a listing
  // fills in at the pace of the slowest.
  for (int i = 0; i < kArtThreads; i++)
    art_threads_.emplace_back(&App::ArtworkMain, this);

  Set("options_hint", bind_options_hint_, options_hint_left_ > 0);
  Set("view_mode", bind_view_mode_,
      Rml::String(view_mode_ == ViewMode::Grid ? "grid" : "list"));
  // JTPLAY_INPUT_LOG=1: Settings > Show input from the start.
  if (const char* trace = std::getenv("JTPLAY_INPUT_LOG"); trace && *trace && *trace != '0')
    SetInputTrace(true);
  // Home as it was left: its rows, the sources remembered from last time
  // among them, while every group of sources is looked for again.
  RebuildHome();
  SearchAllSources();
  return true;
}

void App::Shutdown() {
  ssdp_listener_.Stop(); // its callback captures 'this' too
  // Stop the workers first; their tasks capture 'this'. Whatever they are
  // waiting on is told to give up, so quitting does not wait out a server.
  net::Cancel(browse_cancel_);
  net::Cancel(launch_cancel_);
  player_->AbortOpen();
  for (util::Worker& lane : lanes_)
    lane.Stop();
  {
    std::lock_guard<std::mutex> lock(art_mutex_);
    art_running_ = false;
    art_queue_.clear();
  }
  art_cv_.notify_all();
  for (std::thread& thread : art_threads_)
    if (thread.joinable())
      thread.join();
  art_threads_.clear();
  {
    // Nothing is left to apply them to.
    std::lock_guard<std::mutex> lock(replies_mutex_);
    replies_.clear();
  }

  artcache::Shutdown(); // after both threads are joined; they call Fetch()

  if (bind_watching_)
    RecordProgress(true);
  RememberPlace();
  library_.Save();
  // A write still queued on the Disk lane was dropped with the lanes: the
  // settings as they are, once more, directly (the lanes are stopped).
  SaveSettings();

  visualizer_.Shutdown(); // GL context still current
  if (player_) {
    player_->Stop();
    player_->Shutdown();
  }

  gamepad::SetTrace(nullptr); // it calls back into this
  if (document_) {
    document_->RemoveEventListener(Rml::EventId::Keydown, this, true);
    document_->RemoveEventListener(Rml::EventId::Keyup, this, true);
    document_->Close();
    document_ = nullptr;
  }
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

// A handful of "key=value" lines; unknown keys and bad values are ignored,
// so the file never stops the app from starting.
void App::LoadSettings() {
  // As the library: an empty or missing file (a power cut) falls back on
  // the copy from the last start.
  std::string text;
  bool restored = false;
  util::ReadWithBackup(settings_path_, text, [](const std::string&) { return true; }, restored);
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    const size_t eq = line.find('=');
    if (eq == std::string::npos)
      continue;
    const std::string key = line.substr(0, eq);
    const std::string value = line.substr(eq + 1);
    if (key == "sort") {
      const int mode = std::atoi(value.c_str());
      if (mode >= 0 && mode < (int)SortMode::Count)
        sort_mode_ = (SortMode)mode;
    } else if (key == "sort_desc") {
      sort_desc_ = value == "1";
    } else if (key == "view") {
      default_view_ = view_mode_ = value == "grid" ? ViewMode::Grid : ViewMode::List;
    } else if (key == "photo_interval") {
      photo_interval_ = std::clamp(std::atoi(value.c_str()), 2, 120);
    } else if (key == "photo_effect") {
      const int effect = std::atoi(value.c_str());
      if (effect >= 0 && effect < (int)PhotoEffect::Count)
        photo_effect_ = (PhotoEffect)effect;
    } else if (key == "photo_shuffle") {
      photo_shuffle_ = value == "1";
    } else if (key == "repeat") {
      const int mode = std::atoi(value.c_str());
      if (mode >= 0 && mode < (int)Repeat::Count)
        repeat_ = (Repeat)mode;
    } else if (key == "shuffle") {
      shuffle_ = value == "1";
    } else if (key == "autoplay") {
      autoplay_ = value != "0";
    } else if (key == "night_mode") {
      player_->SetNightMode(value == "1");
    } else if (key == "fit") {
      const int fit = std::atoi(value.c_str());
      if (fit >= 0 && fit < (int)Player::Fit::Count)
        player_->SetFit((Player::Fit)fit);
    } else if (key == "audio_delay") {
      player_->SetAudioDelay(std::clamp(std::atof(value.c_str()), -5.0, 5.0));
    } else if (key == "audio_lang") {
      audio_lang_ = value;
    } else if (key == "sub_lang") {
      sub_lang_ = value;
    } else if (key == "screensaver") {
      screensaver_sec_ = std::max(0.0, std::atof(value.c_str()));
    } else if (key == "mem_overlay") {
      mem_overlay_ = value == "1";
    } else if (key == "options_hint") {
      options_hint_left_ = std::max(0, std::atoi(value.c_str()));
    } else if (key == "sub_scale") {
      player_->SetSubtitleScale(std::clamp(std::atof(value.c_str()), 0.5, 2.5));
    } else if (key.compare(0, 4, "smb.") == 0) {
      // "smb.<host>.user" and "smb.<host>.password": a server's sign-in
      // (the host name has dots of its own; the field is after the last).
      const size_t dot = key.rfind('.');
      const std::string host = dot > 4 ? key.substr(4, dot - 4) : std::string();
      const std::string field = key.substr(dot + 1);
      if (!host.empty() && field == "user")
        smb_sign_ins_[host].first = value;
      else if (!host.empty() && field == "password")
        smb_sign_ins_[host].second = value;
    } else if (key.compare(0, 7, "plugin.") == 0) {
      // "plugin.<plugin id>.<setting>": a plugin's own (see BuildSettings).
      // Kept as found, whether or not that plugin is around this time.
      plugin_settings_->SetNamed(key.substr(7), value);
    }
  }
#ifdef JTPLAY_SMB
  for (const auto& sign_in : smb_sign_ins_)
    smb::SetCredentials(sign_in.first, {sign_in.second.first, sign_in.second.second});
#endif
  if (restored)
    SaveSettings();
}

void App::SaveSettings() {
  if (settings_path_.empty())
    return;
  std::ostringstream out;
  out << "sort=" << (int)sort_mode_ << "\n"
      << "sort_desc=" << (sort_desc_ ? 1 : 0) << "\n"
      << "view=" << (default_view_ == ViewMode::Grid ? "grid" : "list") << "\n"
      << "photo_interval=" << photo_interval_ << "\n"
      << "photo_effect=" << (int)photo_effect_ << "\n"
      << "photo_shuffle=" << (photo_shuffle_ ? 1 : 0) << "\n"
      << "repeat=" << (int)repeat_ << "\n"
      << "shuffle=" << (shuffle_ ? 1 : 0) << "\n"
      << "autoplay=" << (autoplay_ ? 1 : 0) << "\n"
      << "night_mode=" << (player_->NightMode() ? 1 : 0) << "\n"
      << "fit=" << (int)player_->GetFit() << "\n"
      << "audio_delay=" << player_->AudioDelay() << "\n"
      << "sub_scale=" << player_->SubtitleScale() << "\n"
      << "audio_lang=" << audio_lang_ << "\n"
      << "sub_lang=" << sub_lang_ << "\n"
      << "screensaver=" << screensaver_sec_ << "\n"
      << "mem_overlay=" << (mem_overlay_ ? 1 : 0) << "\n"
      << "options_hint=" << options_hint_left_ << "\n";
  for (const auto& setting : plugin_settings_->All())
    out << "plugin." << setting.first << "=" << setting.second << "\n";
  for (const auto& sign_in : smb_sign_ins_)
    out << "smb." << sign_in.first << ".user=" << sign_in.second.first << "\n"
        << "smb." << sign_in.first << ".password=" << sign_in.second.second << "\n";
  // Whole or not at all: a console switched off mid-write must not come
  // back with half its settings. Written on the Disk lane, which keeps the
  // fsync out of the frame the setting was changed in; one after another
  // there, so the last change is the one that stays. Before the lanes run
  // (a restored file, at start) and after they stop, here.
  auto write = [path = settings_path_, text = out.str()] {
    if (!util::WriteFileAtomic(path, text))
      Rml::Log::Message(Rml::Log::LT_WARNING, "Cannot write %s: %s", path.c_str(),
                        std::strerror(errno));
  };
  if (!lanes_[(int)Lane::Disk].Post(write))
    write();
}

// A server that came up and is not listed, or went and is: the network is
// searched again (once for a burst of them, and not while a search runs).
// An alive from one listed already, as each sends now and then, is not.
void App::NoteSsdpNews(double now) {
  std::vector<std::pair<std::string, bool>> news;
  {
    std::lock_guard<std::mutex> lock(ssdp_mutex_);
    news.swap(ssdp_news_);
  }
  for (const auto& [udn, alive] : news)
    if (alive != (registry_.Find(browse::DlnaKey(udn)) != nullptr))
      ssdp_rescan_due_ = true;
  GroupScan& scan = scans_[(int)browse::Source::Group::Network];
  if (!ssdp_rescan_due_ || scan.running || now < ssdp_rescan_after_)
    return;
  ssdp_rescan_due_ = false;
  ssdp_rescan_after_ = now + 10.0;
  StartDiscovery(browse::Source::Group::Network);
}

// ---------------------------------------------------------------------------
// Worker
// ---------------------------------------------------------------------------

void App::PostTask(Lane lane, std::function<void()> task, bool busy) {
  if (!busy) {
    lanes_[(int)lane].Post(std::move(task));
    return;
  }
  busy_ops_++;
  const bool posted = lanes_[(int)lane].Post([this, task = std::move(task)] {
    // Also when the task throws: the indicator must not spin for ever.
    struct Done {
      std::atomic<int>& ops;
      ~Done() { ops--; }
    } done{busy_ops_};
    task();
  });
  if (!posted)
    busy_ops_--;
}

void App::SaveLibrary() {
  if (library_save_queued_.exchange(true))
    return; // one is waiting already, and will have this change too
  PostTask(Lane::Disk, [this] {
    // Cleared before saving: a change from here on is not in this save,
    // and asks for one of its own.
    library_save_queued_ = false;
    library_.Save();
  }, false);
}

App::BrowseTicket App::NewBrowseRequest() {
  AbandonBrowse();
  browse_cancel_ = net::MakeCancelToken();
  browse_pending_ = true;
  return {browse_request_, browse_cancel_};
}

void App::AbandonBrowse() {
  browse_request_++;
  net::Cancel(browse_cancel_);
  browse_cancel_.reset();
  browse_pending_ = false;
}

void App::BrowseArrived() {
  browse_cancel_.reset();
  browse_pending_ = false;
}

// Worker thread: hands a result to the main thread. Replies are applied in
// the order they were posted, so a result that has since been superseded
// still arrives -- and is dropped by its own request-id check.
void App::Reply(std::function<void()> apply) {
  std::lock_guard<std::mutex> lock(replies_mutex_);
  replies_.push_back(std::move(apply));
}

void App::RunReplies() {
  std::deque<std::function<void()>> ready;
  {
    std::lock_guard<std::mutex> lock(replies_mutex_);
    ready.swap(replies_);
  }
  for (std::function<void()>& apply : ready)
    apply();
}

// ---------------------------------------------------------------------------
// Data model
// ---------------------------------------------------------------------------

bool App::SetupDataModel(Rml::Context* context, std::string& error) {
  Rml::DataModelConstructor ctor = context->CreateDataModel("jtplay");
  if (!ctor) {
    error = "failed to create data model";
    return false;
  }

  if (auto row = ctor.RegisterStruct<TabRow>()) {
    row.RegisterMember("icon", &TabRow::icon);
    row.RegisterMember("label", &TabRow::label);
  }
  ctor.RegisterArray<std::vector<TabRow>>();

  if (auto row = ctor.RegisterStruct<CardRow>()) {
    row.RegisterMember("title", &CardRow::title);
    row.RegisterMember("subtitle", &CardRow::subtitle);
    row.RegisterMember("glyph", &CardRow::glyph);
    row.RegisterMember("kind", &CardRow::kind);
    row.RegisterMember("art", &CardRow::art);
    row.RegisterMember("progress", &CardRow::progress);
    row.RegisterMember("watched", &CardRow::watched);
  }
  ctor.RegisterArray<std::vector<CardRow>>();

  if (auto row = ctor.RegisterStruct<ShelfRow>()) {
    row.RegisterMember("title", &ShelfRow::title);
    row.RegisterMember("count", &ShelfRow::count);
    row.RegisterMember("cards", &ShelfRow::cards);
  }
  ctor.RegisterArray<std::vector<ShelfRow>>();

  if (auto row = ctor.RegisterStruct<EntryRow>()) {
    row.RegisterMember("icon", &EntryRow::icon);
    row.RegisterMember("kind", &EntryRow::kind);
    row.RegisterMember("art", &EntryRow::art);
    row.RegisterMember("name", &EntryRow::name);
    row.RegisterMember("meta", &EntryRow::meta);
    row.RegisterMember("progress", &EntryRow::progress);
    row.RegisterMember("folder", &EntryRow::folder);
    row.RegisterMember("favorite", &EntryRow::favorite);
    row.RegisterMember("watched", &EntryRow::watched);
    row.RegisterMember("playing", &EntryRow::playing);
    row.RegisterMember("logo", &EntryRow::logo);
    row.RegisterMember("bg", &EntryRow::bg);
    row.RegisterMember("more", &EntryRow::more);
  }
  ctor.RegisterArray<std::vector<EntryRow>>();
  if (auto row = ctor.RegisterStruct<SheetRow>()) {
    row.RegisterMember("icon", &SheetRow::icon);
    row.RegisterMember("label", &SheetRow::label);
    row.RegisterMember("detail", &SheetRow::detail);
    row.RegisterMember("kind", &SheetRow::kind);
    row.RegisterMember("current", &SheetRow::current);
  }
  ctor.RegisterArray<std::vector<SheetRow>>();


  if (auto row = ctor.RegisterStruct<ChildRow>()) {
    row.RegisterMember("icon", &ChildRow::icon);
    row.RegisterMember("name", &ChildRow::name);
  }
  ctor.RegisterArray<std::vector<ChildRow>>();
  if (auto row = ctor.RegisterStruct<PropRow>()) {
    row.RegisterMember("label", &PropRow::label);
    row.RegisterMember("value", &PropRow::value);
  }
  ctor.RegisterArray<std::vector<PropRow>>();

  if (auto row = ctor.RegisterStruct<ControlRow>()) {
    row.RegisterMember("icon", &ControlRow::icon);
    row.RegisterMember("on", &ControlRow::on);
    row.RegisterMember("dim", &ControlRow::dim);
    row.RegisterMember("gap", &ControlRow::gap);
  }
  ctor.RegisterArray<std::vector<ControlRow>>();
  if (auto row = ctor.RegisterStruct<MenuRow>()) {
    row.RegisterMember("section", &MenuRow::section);
    row.RegisterMember("label", &MenuRow::label);
    row.RegisterMember("value", &MenuRow::value);
  }
  ctor.RegisterArray<std::vector<MenuRow>>();
  if (auto row = ctor.RegisterStruct<SettingRow>()) {
    row.RegisterMember("section", &SettingRow::section);
    row.RegisterMember("label", &SettingRow::label);
    row.RegisterMember("value", &SettingRow::value);
    row.RegisterMember("action", &SettingRow::action);
  }
  ctor.RegisterArray<std::vector<SettingRow>>();
  if (auto row = ctor.RegisterStruct<MarkRow>())
    row.RegisterMember("at", &MarkRow::at);
  ctor.RegisterArray<std::vector<MarkRow>>();

  ctor.Bind("view", &bind_view_);
  ctor.Bind("view_mode", &bind_view_mode_);
  ctor.Bind("toast", &bind_toast_);
  ctor.Bind("toast_icon", &bind_toast_icon_);
  ctor.Bind("backdrop", &bind_backdrop_);
  ctor.Bind("crumb", &bind_crumb_);
  ctor.Bind("source_name", &bind_source_name_);
  ctor.Bind("clock", &bind_clock_);
  ctor.Bind("date", &bind_date_);
  ctor.Bind("mem_overlay", &bind_mem_overlay_);
  ctor.Bind("busy", &bind_busy_);
  ctor.Bind("browse_loading", &bind_browse_loading_);
  ctor.Bind("browse_error", &bind_browse_error_);
  ctor.Bind("browse_signin", &bind_browse_signin_);

  ctor.Bind("tabs", &tab_rows_);
  ctor.Bind("sel_tab", &sel_tab_);
  ctor.Bind("shelves", &shelf_rows_);
  ctor.Bind("sel_shelf", &sel_shelf_);
  ctor.Bind("sel_card", &sel_card_);
  ctor.Bind("home_shelves", &bind_home_shelves_);
  ctor.Bind("hero_icon", &bind_hero_icon_);
  ctor.Bind("hero_title", &bind_hero_title_);
  ctor.Bind("hero_detail", &bind_hero_detail_);
  ctor.Bind("hero_note", &bind_hero_note_);
  ctor.Bind("feat_title", &bind_feat_title_);
  ctor.Bind("feat_eyebrow", &bind_feat_eyebrow_);
  ctor.Bind("feat_meta", &bind_feat_meta_);
  ctor.Bind("feat_desc", &bind_feat_desc_);
  ctor.Bind("feat_progress", &bind_feat_progress_);
  ctor.Bind("feat_live", &bind_feat_live_);
  ctor.Bind("home_compact", &bind_home_compact_);
  ctor.Bind("settings_page", &bind_settings_page_);
  ctor.Bind("tab_page", &bind_tab_page_);
  ctor.Bind("browse_tabs", &bind_browse_tabs_);
  ctor.Bind("list_scroll", &bind_list_scroll_);
  ctor.Bind("home_settings", &bind_home_settings_);
  ctor.Bind("settings", &setting_rows_);
  ctor.Bind("sel_setting", &sel_setting_);
  ctor.Bind("setting_title", &bind_setting_title_);
  ctor.Bind("setting_about", &bind_setting_about_);

  ctor.Bind("entries", &window_rows_); // see SyncEntryWindow()
  ctor.Bind("sel_window", &bind_sel_window_);
  ctor.Bind("spacer_top", &bind_spacer_top_);
  ctor.Bind("spacer_bottom", &bind_spacer_bottom_);
  ctor.Bind("entry_count", &entry_count_);
  ctor.Bind("entry_total", &entry_total_);
  ctor.Bind("item_count", &item_count_);
  ctor.Bind("has_more", &bind_has_more_);
  ctor.Bind("empty_text", &bind_empty_text_);
  ctor.Bind("sheet_open", &bind_sheet_open_);
  ctor.Bind("sheet_title", &bind_sheet_title_);
  ctor.Bind("sheet_path", &bind_sheet_path_);
  ctor.Bind("sheet_rows", &sheet_rows_);
  ctor.Bind("sel_sheet_row", &sel_sheet_row_);
  ctor.Bind("sel_sheet_button", &sel_sheet_button_);
  ctor.Bind("sheet_on_buttons", &bind_sheet_on_buttons_);
  ctor.Bind("sel_entry", &sel_entry_);
  ctor.Bind("sort_label", &bind_sort_label_);

  ctor.Bind("detail_name", &bind_detail_name_);
  ctor.Bind("detail_icon", &bind_detail_icon_);
  ctor.Bind("detail_kind", &bind_detail_kind_);
  ctor.Bind("detail_description", &bind_detail_description_);
  ctor.Bind("detail_props", &detail_props_);
  ctor.Bind("detail_children", &detail_children_);
  ctor.Bind("detail_more", &bind_detail_more_);
  ctor.Bind("detail_preview", &bind_detail_preview_);
  ctor.Bind("detail_image", &bind_detail_image_);
  ctor.Bind("detail_cover", &bind_detail_cover_);
  ctor.Bind("detail_favorite", &bind_detail_favorite_);
  ctor.Bind("detail_logo", &bind_detail_logo_);
  ctor.Bind("detail_bg", &bind_detail_bg_);

  ctor.Bind("saver", &bind_saver_);
  ctor.Bind("saver_x", &bind_saver_x_);
  ctor.Bind("saver_y", &bind_saver_y_);
  ctor.Bind("saver_now", &bind_saver_now_);

  ctor.Bind("filter_open", &bind_filter_open_);
  ctor.Bind("filter_text", &bind_filter_text_);
  ctor.Bind("search_open", &bind_search_open_);
  ctor.Bind("search_title", &bind_search_title_);
  ctor.Bind("login_open", &bind_login_open_);
  ctor.Bind("login_title", &bind_login_title_);
  ctor.Bind("login_why", &bind_login_why_);
  ctor.Bind("login_row", &bind_login_row_);
  ctor.Bind("login_button", &bind_login_button_);

  ctor.Bind("menu_open", &bind_menu_open_);
  ctor.Bind("menu_dialog", &bind_menu_dialog_);
  ctor.Bind("menu_title", &bind_menu_title_);
  ctor.Bind("menu_meta", &bind_menu_meta_);
  ctor.Bind("menu_progress", &bind_menu_progress_);
  ctor.Bind("menu", &menu_rows_);
  ctor.Bind("sel_menu", &sel_menu_);
  ctor.Bind("menu_buttons", &menu_button_rows_);
  ctor.Bind("sel_menu_button", &sel_menu_button_);
  ctor.Bind("menu_on_buttons", &bind_menu_on_buttons_);
  ctor.Bind("menu_button_label", &bind_menu_button_label_);

  ctor.Bind("photo", &bind_photo_);
  ctor.Bind("photo_info", &bind_photo_info_);
  ctor.Bind("photo_playing", &bind_photo_playing_);
  ctor.Bind("photo_fade", &bind_photo_fade_);
  ctor.Bind("photo_front", &bind_photo_front_);
  ctor.Bind("photo_art0", &bind_photo_art_[0]);
  ctor.Bind("photo_art1", &bind_photo_art_[1]);
  ctor.Bind("photo_anim0", &bind_photo_anim_[0]);
  ctor.Bind("photo_anim1", &bind_photo_anim_[1]);
  ctor.Bind("photo_rotate", &bind_photo_rotate_);
  ctor.Bind("photo_sideways", &bind_photo_sideways_);
  ctor.Bind("photo_name", &bind_photo_name_);
  ctor.Bind("photo_meta", &bind_photo_meta_);

  ctor.Bind("watching", &bind_watching_);
  ctor.Bind("fullscreen", &bind_fullscreen_);
  ctor.Bind("video_behind", &bind_video_behind_);
  ctor.Bind("info_visible", &bind_info_visible_);
  ctor.Bind("seekbar_visible", &bind_seekbar_visible_);
  ctor.Bind("controls", &control_rows_);
  ctor.Bind("sel_control", &bind_sel_control_);
  ctor.Bind("control_focus", &bind_control_focus_);
  ctor.Bind("control_label", &bind_control_label_);
  ctor.Bind("watch_audio", &bind_watch_audio_);
  ctor.Bind("watch_paused", &bind_watch_paused_);
  ctor.Bind("watch_seekable", &bind_watch_seekable_);
  ctor.Bind("watch_name", &bind_watch_name_);
  ctor.Bind("watch_description", &bind_watch_description_);
  ctor.Bind("watch_stream_title", &bind_watch_stream_title_);
  ctor.Bind("watch_pos", &bind_watch_pos_);
  ctor.Bind("watch_dur", &bind_watch_dur_);
  ctor.Bind("watch_buffered", &bind_watch_buffered_);
  ctor.Bind("watch_next", &bind_watch_next_);
  ctor.Bind("watch_seek", &bind_watch_seek_);
  ctor.Bind("watch_seek_at", &bind_watch_seek_at_);
  ctor.Bind("back_hold", &bind_back_hold_);
  ctor.Bind("options_hint", &bind_options_hint_);
  ctor.Bind("watch_progress", &bind_watch_progress_);
  ctor.Bind("watch_chapter", &bind_watch_chapter_);
  ctor.Bind("chapter_marks", &chapter_marks_);
  ctor.Bind("upnext", &bind_upnext_);
  ctor.Bind("upnext_name", &bind_upnext_name_);
  ctor.Bind("upnext_art", &bind_upnext_art_);
  ctor.Bind("upnext_count", &bind_upnext_count_);
  ctor.Bind("watch_vtrack", &bind_watch_vtrack_);
  ctor.Bind("watch_atrack", &bind_watch_atrack_);
  ctor.Bind("watch_image", &bind_watch_image_);

  model_ = ctor.GetModelHandle();
  return true;
}

// ---------------------------------------------------------------------------
// Per-frame update
// ---------------------------------------------------------------------------

void App::Update() {
  const double now = Now();

  // Clock and date in the top bar.
  {
    const std::time_t t = std::time(nullptr);
    std::tm tm = {};
    localtime_r(&t, &tm);
    char buf[32] = {};
    std::strftime(buf, sizeof(buf), "%H:%M", &tm);
    Set("clock", bind_clock_, Rml::String(buf));
    std::strftime(buf, sizeof(buf), "%A, %d %B", &tm);
    Set("date", bind_date_, Rml::String(buf));
  }

  // Waiting: the dots by the clock, one sign of it for everything (a
  // folder, a search, an item opening, sources looked for, a picture).
  // Over full-screen playback and pictures they are in the corner there.
  Set("browse_loading", bind_browse_loading_, view_ == View::Browse && browse_pending_);
  Set("busy", bind_busy_, busy_ops_.load() > 0 || photo_loading_ || DiscoveryShown());

  UpdateMemoryOverlay(now);

  RunReplies();
  NoteSsdpNews(now);

  // Favorites or progress changed (here or in a worker reply): bring the
  // views that show them up to date, and save now and then.
  if (library_.Generation() != library_seen_) {
    library_seen_ = library_.Generation();
    OnLibraryChanged();
  }
  if (bind_watching_ && player_->IsPlaying() && now - progress_saved_at_ > 15.0) {
    progress_saved_at_ = now;
    RecordProgress(false);
  }

  UpdateScreensaver(now);
  UpdatePhotos(now);
  ReleaseUnusedTextures(now);

  if (image_refresh_pending_) {
    image_refresh_pending_ = false;
    art_scan_pending_ = true;
    RefreshImageBindings();
  }

  if (bind_watching_) {
    UpdateWatchOverlay();
    // Once per item: the player keeps reporting the end of the item that
    // finished until the launch of the next one stops it, which takes a
    // resolve() and an open. Handled again on every frame meanwhile, each
    // time from the item being launched, the end walked through the rest of
    // the folder and left the player at its end.
    if (!launch_request_ && player_->IsPlaying() && player_->AtEnd())
      HandlePlaybackEnd();
    // The info bar that came by itself (an item started, a pause, a seek,
    // the options key) goes after a while without a key; the one select
    // brought up, for its buttons, stays until back sends it away. A list
    // of tracks open over it holds it. (The now-playing card always stays.)
    if (bind_info_visible_ && !bind_watch_audio_ && !bind_menu_open_ && !info_stay_ &&
        now > info_deadline_)
      HideWatchInfo();
    // On the card the focus leaves its buttons the same way.
    if (bind_watch_audio_ && bind_control_focus_ && !bind_menu_open_ && !info_stay_ &&
        now > info_deadline_)
      FocusControls(false);
    // The top seek bar: always a moment after the last seek.
    if (bind_seekbar_visible_ && now > seekbar_deadline_)
      Set("seekbar_visible", bind_seekbar_visible_, false);
    if (!bind_watch_seek_.empty() && now > seek_bubble_until_)
      Set("watch_seek", bind_watch_seek_, Rml::String());
    // Back held long enough in full screen: stop (see HandleKeyUp).
    if (back_held_ && now - back_down_at_ >= kHoldStopSec) {
      back_held_ = false;
      back_swallow_ = true;
      if (bind_fullscreen_)
        StopPlayback();
    }
  }

  // Back held in full screen: a bar filling up to the stop, once it is
  // clearly held and not pressed (a press goes back to the menus).
  {
    Rml::String hold;
    const double held = now - back_down_at_;
    if (back_held_ && bind_fullscreen_ && held >= kHoldShowSec) {
      char pct[16];
      std::snprintf(pct, sizeof(pct), "%d%%",
                    (int)std::min(100.0, 100.0 * held / kHoldStopSec));
      hold = pct;
    }
    Set("back_hold", bind_back_hold_, hold);
  }

  // An item that takes its time to open (a slow server, a plugin minting
  // its URL): after a few seconds, that it is still being opened, for how
  // long, and how to give up on it -- not just the dots by the clock.
  if (launch_request_ && !launch_behind_ && now - launch_started_at_ >= kSlowOpenSec) {
    char text[64];
    std::snprintf(text, sizeof(text), " \u2013 %d s. Back to cancel",
                  (int)(now - launch_started_at_));
    const std::string toast = "Opening " + DisplayName(launch_entry_) + text;
    if (bind_toast_ != toast)
      ShowToast(toast, icon::kResume);
    launch_toast_ = toast;
  } else if (!launch_toast_.empty()) {
    if (bind_toast_ == launch_toast_)
      Set("toast", bind_toast_, Rml::String()); // opened (or not): it is over
    launch_toast_.clear();
  }

  if (!bind_toast_.empty() && now > toast_deadline_)
    Set("toast", bind_toast_, Rml::String());

  // Scrolling to the selection, once the list is laid out for it (see
  // EnsureSpanVisible), by the fixed row pitch.
  if (scroll_entries_pending_) {
    const Scrolled done = view_mode_ == ViewMode::Grid
      ? EnsureRowVisible("entry-list", sel_entry_ / kGridColumns, kGridRowPitch)
      : EnsureRowVisible("entry-list", sel_entry_, kEntryRowPitch);
    if (ScrollSettled(done, scroll_entries_waited_)) {
      scroll_entries_pending_ = false;
      art_scan_pending_ = true;
    }
  }
  if (scroll_sheet_pending_ &&
      ScrollSettled(EnsureRowVisible("sheet-rows", sel_sheet_row_, kSheetRowPitch),
                    scroll_sheet_waited_))
    scroll_sheet_pending_ = false;
  // The menu has headings between its groups: rows are not all one pitch
  // apart, so where the selected one is, is added up.
  if (scroll_menu_pending_) {
    float top = 0.0f;
    for (int i = 0; i < sel_menu_ && i < (int)menu_rows_.size(); i++)
      top += kMenuRowPitch + (menu_rows_[i].section.empty() ? 0.0f : kMenuSectionPitch);
    float bottom = top + kMenuRowPitch;
    if (sel_menu_ < (int)menu_rows_.size() && !menu_rows_[sel_menu_].section.empty())
      bottom += kMenuSectionPitch; // its heading comes into view with it
    if (ScrollSettled(EnsureSpanVisible("menu-rows", top, bottom, kMenuRowPitch),
                      scroll_menu_waited_))
      scroll_menu_pending_ = false;
  }
  // The Settings page has headings between its rows, so it goes by the row
  // itself rather than by a pitch.
  if (scroll_settings_pending_) {
    scroll_settings_pending_ = false;
    const std::string id = "setting-" + std::to_string(sel_setting_);
    if (Rml::Element* row = document_->GetElementById(id))
      row->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest,
                                                     Rml::ScrollAlignment::Nearest,
                                                     Rml::ScrollBehavior::Instant,
                                                     Rml::ScrollParentage::Closest));
  }
  // Focusing a text field is what brings up the system keyboard. It waits
  // until the field is on screen: a data-if only hides its element
  // (display: none), and shows it in the context update after the change.
  if (search_focus_pending_) {
    Rml::Element* dialog = document_->GetElementById("search");
    Rml::Element* input = document_->GetElementById("search-input");
    if (!bind_search_open_)
      search_focus_pending_ = false;
    else if (dialog && input && dialog->IsVisible() && input->Focus())
      search_focus_pending_ = false;
  }
  UpdateSignInFocus();
  if (filter_focus_pending_) {
    Rml::Element* bar = document_->GetElementById("filter-bar");
    Rml::Element* input = document_->GetElementById("filter-input");
    if (!bind_filter_open_)
      filter_focus_pending_ = false;
    else if (bar && input && bar->IsVisible() && input->Focus()) {
      filter_focus_pending_ = false;
      scroll_entries_pending_ = true; // the list got shorter
      // The filter put back in the field is there to be added to: the caret
      // goes after it (this only holds once the field has the focus).
      const int end = (int)static_cast<Rml::ElementFormControlInput*>(input)->GetValue().size();
      static_cast<Rml::ElementFormControlInput*>(input)->SetSelectionRange(end, end);
    }
  }
  // The list follows what is typed into the filter bar, a key at a time.
  // (Polled: the field has no change event worth depending on, and the
  // system keyboard hands over its text all at once anyway.)
  if (bind_filter_open_ && !filter_focus_pending_)
    ApplyFilter(FilterFieldText());
  if (preview_at_ > 0.0 && Now() >= preview_at_ && !preview_running_)
    RequestPreview();

  if (scroll_rows_pending_ && ScrollRows())
    scroll_rows_pending_ = false;

  if (art_scan_pending_) {
    art_scan_pending_ = false;
    UpdateVisibleArt();
  }
  SyncEntryWindow();
}

void App::RenderVideo(int width, int height) {
  // Audio-only: the visualizer is the picture, full screen and behind the
  // menus alike. It also covers the moment before the player is up, so the
  // screen never flashes black.
  if (bind_watching_ && bind_watch_audio_) {
    if (bind_fullscreen_ || bind_video_behind_)
      visualizer_.Render(*player_, width, height, player_->IsPaused());
    return;
  }
  // Behind the menus as in full screen: the picture as it is, the menus'
  // shade over it (#video-shade).
  player_->RenderVideo(width, height);
}

// Home's rows: the focused one at the top, as the streaming apps do, the
// next one peeking in below it; then the focused card in its row. False
// when the page does not have the rows yet.
bool App::ScrollRows() {
  if (Rml::Element* shelves = document_->GetElementById("shelves")) {
    // (By the heights the rows have, rather than one figure for them all.)
    Rml::ElementList rows;
    shelves->QuerySelectorAll(rows, ".shelf");
    // (Not the hidden one the rows are made from, which keeps 'data-for'.)
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [](Rml::Element* e) { return e->HasAttribute("data-for"); }),
               rows.end());
    // Rows just added or taken away are only on the page from the next
    // update of the data views: until then, measuring would go by the
    // rows that were.
    if (rows.size() != shelves_.size())
      return false;
    float top = 0.0f;
    for (int i = 0; i < sel_shelf_ && i < (int)rows.size(); i++)
      top += rows[i]->GetOffsetHeight();
    shelves->SetScrollTop(top);
    const std::string id = "cards-" + std::to_string(sel_shelf_);
    if (Rml::Element* row = document_->GetElementById(id)) {
      const float view_w = row->GetClientWidth();
      float left = row->GetScrollLeft();
      const float card_left = sel_card_ * kCardPitch;
      if (card_left < left + kCardPitch * 0.5f)
        left = card_left - kCardPitch * 0.5f;
      else if (card_left + kCardPitch * 1.5f > left + view_w)
        left = card_left + kCardPitch * 1.5f - view_w;
      row->SetScrollLeft(std::max(0.0f, left));
    }
  }
  return true;
}

App::Scrolled App::EnsureRowVisible(const char* list_id, int index, float row_pitch) {
  return EnsureSpanVisible(list_id, index * row_pitch, (index + 1) * row_pitch, row_pitch);
}

bool App::ScrollSettled(Scrolled result, int& waited) {
  if (result == Scrolled::NotLaidOut && ++waited <= kScrollWaitFrames)
    return false;
  if (result == Scrolled::Hidden)
    return false;
  waited = 0;
  return true;
}

App::Scrolled App::EnsureSpanVisible(const char* list_id, float top, float bottom, float row_pitch) {
  Rml::Element* list = document_ ? document_->GetElementById(list_id) : nullptr;
  if (!list)
    return Scrolled::Done; // nothing to scroll
  if (list->GetClientHeight() <= 0.0f)
    return Scrolled::Hidden;
  if (top > 0.0f && top >= list->GetScrollHeight())
    return Scrolled::NotLaidOut;

  // Keep a few rows of context around the selection (fewer if the list is
  // too short for that), so the next item is visible before it is reached.
  const float view_h = list->GetClientHeight();
  const int fit = (int)(view_h / row_pitch);
  const int margin = std::max(0, std::min(kScrollMarginRows, (fit - 1) / 2));
  const float row_top = top - margin * row_pitch;
  const float row_bottom = bottom + margin * row_pitch;
  float scroll = list->GetScrollTop();

  if (row_top < scroll)
    scroll = row_top;
  else if (row_bottom > scroll + view_h)
    scroll = row_bottom - view_h;
  scroll = std::max(0.0f, scroll);
  list->SetScrollTop(scroll);
  // Held short by the end of the list: rows just added may not be laid out
  // yet. Again next frame (ScrollSettled gives up after a few, at the real
  // end of a list).
  if (list->GetScrollTop() < scroll - 0.5f)
    return Scrolled::NotLaidOut;
  return Scrolled::Done;
}

void App::ShowToast(const std::string& text, const char* icon) {
  toast_deadline_ = Now() + kToastSec;
  Set("toast", bind_toast_, text);
  Set("toast_icon", bind_toast_icon_, Rml::String(icon ? icon : "ℹ"));
}

// Every input event SDL delivers goes to the log, and each press to a toast
// as well, whether anything reacts to it or not: what a TV remote's buttons
// arrive as (over HDMI-CEC, say) is otherwise anyone's guess.
void App::SetInputTrace(bool on) {
  input_trace_ = on;
  if (!on) {
    gamepad::SetTrace(nullptr);
    return;
  }
  gamepad::SetTrace([this](const std::string& line, bool press) {
    SDL_Log("input: %s", line.c_str());
    if (press)
      ShowToast(line, icon::kGamepad);
  });
}

// ---------------------------------------------------------------------------
// Input routing
// ---------------------------------------------------------------------------

void App::ProcessEvent(Rml::Event& event) {
  if (event.GetId() == Rml::EventId::Keyup) {
    HandleKeyUp(event.GetParameter<int>("key_identifier", 0));
    return;
  }
  if (event.GetId() != Rml::EventId::Keydown)
    return;

  int key = event.GetParameter<int>("key_identifier", 0);

  // A pad's L1 and R1 are PageUp and PageDown, except to full screen
  // playback and the photo viewer, which tell them from a remote's channel
  // keys (see gamepad.h): there L1 / R1 are previous / next, and channel up
  // / down (PageUp / PageDown) next / previous.
  const bool own_shoulders = !bind_filter_open_ && !bind_search_open_ && !bind_menu_open_ &&
                             !bind_sheet_open_ && !bind_login_open_ &&
                             (bind_photo_ || FullscreenPlayback());
  if (!own_shoulders) {
    if (key == gamepad::kKeyShoulderLeft)
      key = Rml::Input::KI_PRIOR;
    else if (key == gamepad::kKeyShoulderRight)
      key = Rml::Input::KI_NEXT;
  }

  if (back_swallow_ && key == Rml::Input::KI_BACK) {
    event.StopPropagation();
    return;
  }

  // The first key after the screensaver came up only wakes the screen.
  last_input_ = Now();
  if (bind_saver_) {
    Set("saver", bind_saver_, false);
    event.StopPropagation();
    return;
  }

  // Global quit (keyboard only; controllers use the system's own menu).
  if (key == Rml::Input::KI_Q &&
      (event.GetParameter<int>("ctrl_key", 0) != 0)) {
    SDL_Event quit = {};
    quit.type = SDL_QUIT;
    SDL_PushEvent(&quit);
    event.StopPropagation();
    return;
  }

  // From a folder: Ctrl+F filters it, Ctrl+S searches the source. Not
  // buttons of the controller; there the options menu has both.
  if ((key == Rml::Input::KI_F || key == Rml::Input::KI_S) &&
      (event.GetParameter<int>("ctrl_key", 0) != 0) &&
      view_ == View::Browse && !bind_filter_open_ && !bind_search_open_ &&
      !bind_menu_open_ && !bind_sheet_open_ && !bind_login_open_ && !bind_photo_ &&
      !FullscreenPlayback()) {
    if (key == Rml::Input::KI_F)
      OpenFilter();
    else
      OpenSearch();
    event.StopPropagation();
    return;
  }

  // The text fields come first: they have to see the typing. The sign-in
  // dialog is over everything else.
  if (bind_login_open_) {
    HandleKeyLogin(event, key);
    return;
  }
  if (bind_filter_open_) {
    HandleKeyFilter(event, key);
    return;
  }
  if (bind_search_open_) {
    HandleKeySearch(event, key);
    return;
  }
  if (bind_sheet_open_) {
    HandleKeySheet(event, key);
    return;
  }
  if (bind_menu_open_) {
    HandleKeyMenu(event, key);
    return;
  }
  if (bind_photo_) {
    HandleKeyPhoto(event, key);
    return;
  }
  if (FullscreenPlayback()) {
    HandleKeyWatch(event, key);
    return;
  }
  // Playing behind the menus: a few keys still go to playback.
  if (bind_watching_ && HandleKeyBehind(key)) {
    event.StopPropagation();
    return;
  }
  if (view_ == View::Home) {
    HandleKeyHome(event, key);
    return;
  }
  HandleKeyBrowse(event, key);
}

// ---------------------------------------------------------------------------
// Artwork
// ---------------------------------------------------------------------------

std::string App::CoverDecorator(const std::string& path) {
  if (path.empty())
    return "none";
  // Quoted, so a path with spaces or parentheses stays one argument.
  return "image(\"" + path + "\" cover)";
}

std::string App::LogoDecorator(const std::string& path) {
  if (path.empty())
    return "none";
  return "image(\"" + path + "\" contain)";
}

std::string App::EdgeColorOf(const std::string& path) {
  if (path.empty())
    return {};
  auto it = edge_colors_.find(path);
  if (it == edge_colors_.end())
    it = edge_colors_.emplace(path, artcache::EdgeColor(path)).first;
  return it->second;
}

std::string App::ImagePathFor(const std::string& uri, bool thumb) {
  // Anything shown large (details, backdrop, now playing, the photo viewer)
  // uses the screen-sized copy, so a camera original never becomes a
  // texture. artcache answers for an already-made copy without any I/O;
  // everything else goes to the artwork thread, because RmlUi wants a path
  // now and the download is a blocking request.
  std::string path;
  const artcache::Status status =
    thumb ? artcache::LookupThumb(uri, path) : artcache::LookupScreen(uri, path);
  switch (status) {
  case artcache::Status::Ready:
    TrackTexture(path);
    return path;
  case artcache::Status::Failed:
    return {};
  case artcache::Status::Missing:
    break;
  }

  const std::string key = (thumb ? "t:" : "f:") + uri;
  if (!image_inflight_.insert(key).second)
    return {}; // already asked for; the next refresh picks it up

  {
    std::lock_guard<std::mutex> lock(art_mutex_);
    art_queue_.emplace_front(uri, thumb);
    // Scrolling fast through a big wall asks for far more than it shows;
    // what fell off the end is asked for again if it comes back on screen.
    while (art_queue_.size() > kArtQueueMax) {
      const auto& dropped = art_queue_.back();
      image_inflight_.erase((dropped.second ? "t:" : "f:") + dropped.first);
      art_queue_.pop_back();
    }
  }
  art_cv_.notify_one();
  return {};
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------
//
// RmlUi's texture database keeps an image loaded for as long as the
// process runs: a decorator or <img> that stops using it does not free it.
// Every cover scrolled past and every photo of a slideshow would stay in
// video memory until the app ran out. So every path handed to the UI is
// noted, and a sweep now and then releases the ones that no binding refers
// to any more. Releasing one that is still drawn is harmless (RmlUi loads
// it again on the next draw), but a path must be found unused on two
// sweeps in a row first: a binding that was just changed may still be
// drawn with its old image once before the data model catches up, and a
// texture released then would be loaded again behind the sweep's back.

namespace {

constexpr double kTextureSweepSec = 1.0;

// The path inside an image() decorator; "" for "none" and anything else.
std::string DecoratorPath(const std::string& decorator) {
  const std::string prefix = "image(\"";
  if (decorator.compare(0, prefix.size(), prefix) != 0)
    return {};
  const size_t end = decorator.find('"', prefix.size());
  return end == std::string::npos ? std::string()
                                  : decorator.substr(prefix.size(), end - prefix.size());
}

} // namespace

void App::TrackTexture(const std::string& path) {
  if (!path.empty())
    textures_[path] = 0;
}

void App::ReleaseUnusedTextures(double now) {
  if (textures_.empty())
    return;
  if (now - textures_swept_at_ < kTextureSweepSec)
    return;
  textures_swept_at_ = now;

  // Everything the UI can be showing right now.
  std::set<std::string> live;
  auto add = [&live](const std::string& path) {
    if (!path.empty())
      live.insert(path);
  };
  add(DecoratorPath(bind_backdrop_));
  add(DecoratorPath(bind_detail_cover_));
  add(bind_detail_image_);
  add(bind_watch_image_);
  add(DecoratorPath(bind_upnext_art_));
  for (const Rml::String& art : bind_photo_art_)
    add(DecoratorPath(art));
  for (const EntryRow& row : entry_rows_)
    add(DecoratorPath(row.art));
  for (const ShelfRow& shelf : shelf_rows_)
    for (const CardRow& card : shelf.cards)
      add(DecoratorPath(card.art));

  for (auto it = textures_.begin(); it != textures_.end();) {
    if (live.count(it->first)) {
      it->second = 0;
      ++it;
    } else if (++it->second >= 2) {
      Rml::ReleaseTexture(it->first);
      it = textures_.erase(it);
    } else {
      ++it;
    }
  }
}

void App::ArtworkMain() {
  for (;;) {
    std::pair<std::string, bool> job;
    {
      std::unique_lock<std::mutex> lock(art_mutex_);
      art_cv_.wait(lock, [&] { return !art_queue_.empty() || !art_running_; });
      if (!art_running_)
        return;
      job = std::move(art_queue_.front());
      art_queue_.pop_front();
    }
    // The cache holds the result; the main thread only needs the signal.
    if (job.second)
      artcache::FetchThumb(job.first);
    else
      artcache::FetchScreen(job.first);
    const std::string key = (job.second ? "t:" : "f:") + job.first;
    Reply([this, key] {
      image_inflight_.erase(key);
      image_refresh_pending_ = true; // coalesced: one refresh per frame
    });
  }
}

void App::RefreshImageBindings() {
  // Details pane follows the browse selection.
  Rml::String detail;
  bool logo = false;
  std::string edge;
  if (view_ == View::Browse) {
    if (const browse::Entry* entry = SelectedEntry()) {
      const std::string uri = ArtUri(*entry);
      detail = ImagePathFor(uri);
      logo = !detail.empty() && ShowsLogo(*entry);
      // The colour around a logo, from its thumbnail rather than the
      // screen-sized copy shown: the same border, a twentieth of the pixels
      // to decode (on this thread). Until the thumbnail is there, none; its
      // arrival refreshes these bindings.
      if (logo) {
        const std::string thumb = ImagePathFor(uri, true);
        if (!thumb.empty())
          edge = EdgeColorOf(thumb);
      }
    }
  }
  Set("detail_image", bind_detail_image_, detail);
  Set("detail_cover", bind_detail_cover_, CoverDecorator(detail));
  Set("detail_logo", bind_detail_logo_, logo);
  Set("detail_bg", bind_detail_bg_, Rml::String(edge.empty() ? "transparent" : edge));

  // Now-playing card / transport bar follows the playing item.
  Rml::String watch;
  if (bind_watching_)
    watch = ImagePathFor(playing_.image);
  Set("watch_image", bind_watch_image_, watch);

  UpdateBackdrop();
}

// The selected item's artwork behind everything: at home, the featured
// card's, large across the top as the banner's picture; while browsing,
// the selection's, dim (Kodi's fanart).
// ---------------------------------------------------------------------------
// Memory overlay
// ---------------------------------------------------------------------------
//
// One line for watching memory while navigating: the libc's heap, which every
// allocation in the process shares and which is what a leak fills. Measured
// once a second, not every frame: the call is not free and nothing here
// changes faster.

namespace {

#if defined(__SCE__)
extern "C" {
int malloc_stats_fast(void* managed_size);
}

// SceLibcMallocManagedSize, as malloc_stats_fast() fills it in.
struct LibcManagedSize {
  unsigned short size;
  unsigned short version;
  unsigned int reserved;
  uint64_t max_system_size;
  uint64_t current_system_size;
  uint64_t max_inuse_size;
  uint64_t current_inuse_size;
};

// malloc_stats_fast() answers only when the caller has put the version and
// size it speaks into the struct first (it refuses anything else, so that a
// caller with an older layout is not written over). The decompiled check
// names them the other way round from the struct's own comments, so both
// readings are tried; one of them is the one this libc wants.
bool ReadLibcHeap(LibcManagedSize& out) {
  for (int attempt = 0; attempt < 2; attempt++) {
    LibcManagedSize managed{};
    managed.size = attempt == 0 ? 40 : 1;
    managed.version = attempt == 0 ? 1 : 40;
    if (malloc_stats_fast(&managed) == 0) {
      out = managed;
      return true;
    }
  }
  return false;
}

std::string MemoryLine() {
  LibcManagedSize managed{};
  if (!ReadLibcHeap(managed))
    return "heap n/a";
  char buf[64];
  std::snprintf(buf, sizeof(buf), "heap %.1f MB",
                (double)managed.current_inuse_size / (1024.0 * 1024.0));
  return buf;
}
#else
// On a PC, the process's resident size is the closest thing to the libc heap
// number a console reports: enough to see a leak while developing.
std::string MemoryLine() {
  unsigned long long rss_kb = 0;
  if (FILE* f = std::fopen("/proc/self/statm", "r")) {
    unsigned long long total = 0, resident = 0;
    if (std::fscanf(f, "%llu %llu", &total, &resident) == 2)
      rss_kb = resident * (unsigned long long)(sysconf(_SC_PAGESIZE) / 1024);
    std::fclose(f);
  }
  char buf[64];
  std::snprintf(buf, sizeof(buf), "rss %.1f MB", (double)rss_kb / 1024.0);
  return buf;
}
#endif

} // namespace

void App::UpdateMemoryOverlay(double now) {
  if (!mem_overlay_) {
    Set("mem_overlay", bind_mem_overlay_, Rml::String());
    return;
  }
  if (!bind_mem_overlay_.empty() && now - mem_overlay_at_ < 1.0)
    return;
  mem_overlay_at_ = now;
  Set("mem_overlay", bind_mem_overlay_, Rml::String(MemoryLine()));
}

void App::UpdateBackdrop() {
  std::string uri;
  if (view_ == View::Browse) {
    // (Not a logo: it is no picture to fill the screen with.)
    if (const browse::Entry* entry = SelectedEntry(); entry && !ShowsLogo(*entry))
      uri = ArtUri(*entry);
  } else if (const browse::Entry* card = FeaturedCard()) {
    uri = ArtUri(*card);
  }
  if (view_ == View::Home)
    UpdateFeature();
  // Keep the last picture while the next one loads, rather than flash to
  // nothing between two items that both have art.
  const std::string path = uri.empty() ? std::string() : ImagePathFor(uri);
  if (!path.empty() || uri.empty())
    Set("backdrop", bind_backdrop_, CoverDecorator(path));
}
