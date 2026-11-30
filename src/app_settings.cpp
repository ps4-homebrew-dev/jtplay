// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Settings page's contents: what can be set, and its choices.
// (The page itself is ui::SettingsPage.)
#include <algorithm>
#include <cstdlib>
#include <sstream>
#include "app.h"
#include "app_internal.h"
#include "browse/smb_source.h"
#include "util/atomic_file.h"
#include "browse/js_source.h"
#include "gamepad.h"
#include "icons.h"

using namespace appdetail;

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

namespace {

// Languages offered for audio and subtitles: a code we store, the name we
// show, and mpv's alang/slang list matching both tag styles files use.
struct Language {
  const char* code;
  const char* name;
  const char* mpv;
};
constexpr Language kLanguages[] = {
  {"",   "Default",    ""},
  {"en", "English",    "eng,en"},
  {"sv", "Swedish",    "swe,sv,sve"},
  {"no", "Norwegian",  "nor,no,nob,nb,nno,nn"},
  {"da", "Danish",     "dan,da"},
  {"fi", "Finnish",    "fin,fi"},
  {"de", "German",     "deu,ger,de"},
  {"fr", "French",     "fra,fre,fr"},
  {"es", "Spanish",    "spa,es"},
  {"it", "Italian",    "ita,it"},
  {"nl", "Dutch",      "nld,dut,nl"},
  {"pl", "Polish",     "pol,pl"},
  {"pt", "Portuguese", "por,pt"},
  {"ja", "Japanese",   "jpn,ja"},
};
constexpr int kLanguageCount = (int)(sizeof(kLanguages) / sizeof(kLanguages[0]));

int LanguageIndex(const std::string& code) {
  for (int i = 0; i < kLanguageCount; i++)
    if (code == kLanguages[i].code)
      return i;
  return 0;
}

constexpr int kSaverMinutes[] = {1, 3, 5, 10, 30, 0}; // 0 = never
constexpr int kSaverCount = (int)(sizeof(kSaverMinutes) / sizeof(kSaverMinutes[0]));

} // namespace

void App::ApplyLanguages() {
  player_->SetPreferredLanguages(kLanguages[LanguageIndex(audio_lang_)].mpv,
                                 kLanguages[LanguageIndex(sub_lang_)].mpv);
}

// The page under the Settings tab. Built once: the values are read back
// from the app each time the rows are made, so a setting changed elsewhere
// (night mode in the playback options) shows as it is.
void App::BuildSettings(std::vector<ui::SettingsPage::Item>& out) {
  auto language_names = [] {
    std::vector<std::string> names;
    for (int i = 0; i < kLanguageCount; i++)
      names.push_back(kLanguages[i].name);
    return names;
  };

  out.push_back({"Playback", "Next episode",
    "When an episode ends, the next one in its folder starts by itself, "
    "after a countdown over the last seconds. Music always plays on.",
    [this] { return std::string(autoplay_ ? "Plays by itself" : "Stop at the end"); },
    [this](int) { autoplay_ = !autoplay_; SaveSettings(); }});
  out.push_back({"", "Audio language",
    "The audio track to pick when a file has several. Default leaves it "
    "to the file.",
    [this] { return std::string(kLanguages[LanguageIndex(audio_lang_)].name); },
    [this, language_names](int d) {
      auto choose = [this](int i) {
        audio_lang_ = kLanguages[i].code;
        ApplyLanguages();
        SaveSettings();
      };
      if (d == 0)
        OpenChoiceMenu("Audio language", language_names(), LanguageIndex(audio_lang_), choose);
      else
        choose(StepChoice(LanguageIndex(audio_lang_), d, kLanguageCount));
    }});
  out.push_back({"", "Subtitle language",
    "Subtitles in this language are turned on when a file has them. "
    "Default leaves it to the file.",
    [this] { return std::string(kLanguages[LanguageIndex(sub_lang_)].name); },
    [this, language_names](int d) {
      auto choose = [this](int i) {
        sub_lang_ = kLanguages[i].code;
        ApplyLanguages();
        SaveSettings();
      };
      if (d == 0)
        OpenChoiceMenu("Subtitle language", language_names(), LanguageIndex(sub_lang_), choose);
      else
        choose(StepChoice(LanguageIndex(sub_lang_), d, kLanguageCount));
    }});
  out.push_back({"", "Night mode",
    "Evens out the volume: quiet dialogue is lifted and loud effects are "
    "held back, for when the others are asleep.",
    [this] { return std::string(player_->NightMode() ? "On" : "Off"); },
    [this](int) { player_->SetNightMode(!player_->NightMode()); SaveSettings(); }});
  out.push_back({"Screen", "Screensaver",
    "Dims the screen to a clock after this long without a button pressed. "
    "Never while something plays.",
    [this] {
      return screensaver_sec_ <= 0 ? std::string("Never")
        : "After " + std::to_string((int)(screensaver_sec_ / 60)) + " min";
    },
    [this](int d) {
      // Where the setting is among the choices: "Never" is the last; a
      // delay from an edited settings file counts as the next one up.
      int i = kSaverCount - 1;
      if (screensaver_sec_ > 0) {
        i = 0;
        while (i < kSaverCount - 2 && kSaverMinutes[i] * 60.0 < screensaver_sec_)
          i++;
      }
      screensaver_sec_ = kSaverMinutes[StepChoice(i, d, kSaverCount)] * 60.0;
      SaveSettings();
    }});
  out.push_back({"Library", "Forget Continue watching",
    "Empties the Continue watching row: what is in it starts from the "
    "beginning next time. Favorites stay. Asks first.",
    [this] {
      const size_t n = library_.InProgress().size();
      return n ? std::to_string(n) + (n == 1 ? " item" : " items") : std::string("Empty");
    },
    [this](int) { ConfirmForgetContinue(); }, true});
  // What the plugins ask for (a provider's 'settings', see docs/plugins.md):
  // a section each, under the plugin's name.
  if (js_provider_) {
    for (const browse::JsPluginPtr& plugin : js_provider_->Plugins()) {
      const size_t first = out.size();
      AddPluginSettings(plugin, out, nullptr);
      if (out.size() > first)
        out[first].section = plugin->ProviderName();
    }
  }
  // For finding out what a remote's buttons arrive as; not remembered.
  out.push_back({"Diagnostics", "Show input",
    "Shows every button press as a notification, with what it arrives as. "
    "For finding out what a remote's buttons do; off again at the next start.",
    [this] { return std::string(input_trace_ ? "On" : "Off"); },
    [this](int) { SetInputTrace(!input_trace_); }});
  // A line in the corner with the heap in use, to watch for a leak while
  // moving through sources. Remembered, unlike Show input.
  out.push_back({"", "Memory overlay",
    "Shows the libc heap in use, in the corner. For watching memory while "
    "browsing; it is remembered.",
    [this] { return std::string(mem_overlay_ ? "On" : "Off"); },
    [this](int) {
      mem_overlay_ = !mem_overlay_;
      mem_overlay_at_ = 0.0; // measure now, not in a second
      SaveSettings();
    }});
}

// One plugin's settings as rows: of the Settings page, or of the plugin's
// own menu ('menu' opens it, see OpenPluginMenu). The values live in
// plugin_settings_, where the scripts read them.
void App::AddPluginSettings(const std::shared_ptr<browse::JsPlugin>& plugin,
                            std::vector<ui::SettingsPage::Item>& out, std::function<void()> menu) {
  const std::string id = plugin->Id();
  for (const browse::PluginSetting& spec : plugin->Settings()) {
    auto index = [this, id, spec] {
      const std::string value = plugin_settings_->Get(id, spec.key, spec.fallback);
      for (size_t i = 0; i < spec.options.size(); i++)
        if (spec.options[i].first == value)
          return (int)i;
      return 0;
    };
    if (spec.text) {
      out.push_back({std::string(), spec.label, spec.about,
        [this, id, spec] {
          const std::string value = plugin_settings_->Get(id, spec.key, spec.fallback);
          if (value.empty())
            return std::string("Not set");
          return spec.secret ? std::string("Set") : value;
        },
        [this, id, spec, menu](int d) {
          // Left or right forgets it (signing out, for a token).
          if (d != 0) {
            if (plugin_settings_->Get(id, spec.key).empty())
              return;
            plugin_settings_->Set(id, spec.key, "");
            SaveSettings();
            return;
          }
          // A secret is typed afresh; it is not shown back.
          const std::string initial =
            spec.secret ? std::string() : plugin_settings_->Get(id, spec.key, spec.fallback);
          OpenTextEntry(spec.label, initial, kTextSettingMaxLength, spec.secret,
                        [this, id, spec, menu](const std::string& text) {
                          plugin_settings_->Set(id, spec.key, text);
                          SaveSettings();
                          if (menu)
                            menu(); // its rows, with the new value
                          else
                            settings_.Refresh();
                        });
        }});
      continue;
    }
    out.push_back({std::string(), spec.label, spec.about,
      [spec, index] { return spec.options[index()].second; },
      [this, id, spec, index, menu](int d) {
        auto choose = [this, id, spec](int i) {
          plugin_settings_->Set(id, spec.key, spec.options[i].first);
          SaveSettings();
        };
        // Select on a long list of choices (every country there is)
        // lists them, rather than stepping to the next.
        if (d == 0 && spec.options.size() > kChoiceMenuFrom) {
          std::vector<std::string> labels;
          for (const auto& option : spec.options)
            labels.push_back(option.second);
          OpenChoiceMenu(spec.label, labels, index(), choose);
          menu_.SetParent(menu); // chosen or not: back to where it was asked
          return;
        }
        choose(StepChoice(index(), d, (int)spec.options.size()));
      }});
  }
}

void App::ConfirmForgetContinue() {
  const size_t n = library_.InProgress().size();
  if (n == 0) {
    ShowToast("Continue watching is already empty", icon::kClear);
    return;
  }
  menu_.Start("Forget Continue watching?");
  menu_.Add({"Forget " + std::to_string(n) + (n == 1 ? " item" : " items"),
    nullptr, [this](int) {
      const auto items = library_.InProgress();
      for (const auto& item : items) {
        DropSnapshot(item.first.entry.image);
        library_.SetWatched(item.first, false);
      }
      SaveLibrary();
      settings_.Refresh();
    }});
  menu_.Add({"Cancel", nullptr, [](int) {}});
  menu_.ShowDialog(1); // on Cancel: a stray press of select changes nothing
}

void App::OpenChoiceMenu(const std::string& title, const std::vector<std::string>& choices,
                         int current, std::function<void(int)> pick) {
  menu_.Start(title);
  for (size_t i = 0; i < choices.size(); i++)
    menu_.Add({choices[i], nullptr, [this, pick, i](int) {
      pick((int)i);
      settings_.Refresh();
    }});
  menu_.Show(current);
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
      photos_.settings().interval = std::clamp(std::atoi(value.c_str()), 2, 120);
    } else if (key == "photo_effect") {
      const int effect = std::atoi(value.c_str());
      if (effect >= 0 && effect < (int)ui::PhotoViewer::Effect::Count)
        photos_.settings().effect = (ui::PhotoViewer::Effect)effect;
    } else if (key == "photo_shuffle") {
      photos_.settings().shuffle = value == "1";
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
      << "photo_interval=" << photos_.settings().interval << "\n"
      << "photo_effect=" << (int)photos_.settings().effect << "\n"
      << "photo_shuffle=" << (photos_.settings().shuffle ? 1 : 0) << "\n"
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
