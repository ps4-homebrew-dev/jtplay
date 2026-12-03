// SPDX-License-Identifier: GPL-3.0-or-later
//
// What each options menu holds (the menu itself is ui::OptionsMenu).
//
// Every menu has the same sections in the same order, from the focused item
// outwards:
//
//   (no heading)   the item: play from beginning, mark as watched
//   Favorites      the item in Favorites (AddFavoriteActions)
//   Find           save this search, clear the filter
//   Folder         play all, shuffle all, slideshow, load more
//   View           sort by, order, display as
//   Plugin         the settings of the plugin it is from
//
// Whole-screen actions are buttons on the bottom bar: search, filter, refresh,
// and set apart, back to playback and stop. Within a section the most used
// comes first and removal last. Nothing select already does (play, resume,
// open) gets a row.
#include <algorithm>

#include "app.h"
#include "app_internal.h"
#include "browse/js_source.h"
#include "icons.h"

using namespace appdetail;

// ---------------------------------------------------------------------------
// Options menu (the options button: gamepad::kKeyOptions)
// ---------------------------------------------------------------------------

// The actions for one entry, Kodi's context menu style: shared by the
// browse list and the home shelves.
void App::AddEntryActions(const browse::Entry& entry) {
  library::Ref ref;
  if (!Identify(entry, ref))
    return;
  if (!entry.IsFolder() && !entry.IsImage()) {
    library::Progress p;
    const bool known = library_.GetProgress(ref.source_key, ref.entry.id, p);
    // Resuming is select's; only starting over needs a row.
    if (known && !p.watched && p.position > 0)
      menu_.Add({"Play from beginning", nullptr,
        [this, entry](int) { Launch(entry, 0); }});
  }
  if (entry.IsVideo() || entry.IsAudio()) {
    library::Progress p;
    const bool known = library_.GetProgress(ref.source_key, ref.entry.id, p);
    const bool watched = known && p.watched;
    const bool music = entry.IsAudio();
    menu_.Add({watched ? (music ? "Mark as unplayed" : "Mark as unwatched")
                         : (music ? "Mark as played" : "Mark as watched"),
      nullptr, [this, entry, watched](int) { SetWatched(entry, !watched); }});
  }
}

// The Favorites section, the same everywhere. Its rows are verbs on the menu's
// subject, with "..." where a dialog asks first:
//
//   not a favorite        Add...
//   a favorite            Move...  Rename...  Remove
//   a folder of yours     Move...  Rename...  Delete
//
// On the Favorites tab, New folder... (in the folder on screen) comes before
// the removal.
void App::AddFavoriteActions(const browse::Entry* entry) {
  menu_.Section("Favorites");
  const bool organizing = InFavoritesTree() && !photos_.IsOpen();
  auto new_folder = [this, organizing] {
    if (organizing)
      menu_.Add({"New folder\u2026", nullptr, [this](int) { NewFavoritesFolder(); }});
  };
  std::string folder;
  library::Ref ref;
  if (entry && current_source_ == favorites_source_ &&
      library::FavoriteFolderFromEntryId(entry->id, folder)) {
    AddFavoriteFolderActions(*entry, new_folder);
  } else if (entry && Identify(*entry, ref)) {
    const browse::Entry e = *entry;
    if (library_.IsFavorite(ref.source_key, ref.entry.id)) {
      // Renames it in Favorites only.
      menu_.Add({"Move\u2026", nullptr, [this, ref, e](int) {
        PickFolderToSave(ref, DisplayName(e));
      }});
      menu_.Add({"Rename\u2026", nullptr, [this, ref, e](int) {
        OpenTextEntry("Rename favorite", DisplayName(e), kFolderNameMaxLength, false,
                      [this, ref](const std::string& name) {
          if (library_.RenameFavorite(ref.source_key, ref.entry.id, name))
            SaveLibrary();
        });
      }});
      new_folder();
      menu_.Add({"Remove", nullptr, [this, e](int) { ToggleFavorite(e); }});
    } else {
      menu_.Add({"Add\u2026", nullptr, [this, e](int) { ToggleFavorite(e); }});
      new_folder();
    }
  } else {
    new_folder(); // (an empty folder: nothing in focus)
  }
}

// The "< Options" hint by the list's count goes once left has opened the menu a
// few times.
void App::NoteMenuFromLeft() {
  if (options_hint_left_ <= 0)
    return;
  options_hint_left_--;
  Set("options_hint", bind_options_hint_, options_hint_left_ > 0);
  SaveSettings();
}

void App::OpenMenu() {
  SetListScroll(false);
  menu_.Start("Options");
  plugin_menu_open_ = false;

  // List or grid: a row of the View section.
  auto view_row = [this] {
    menu_.Add({"Display as",
      [this] { return std::string(view_mode_ == ViewMode::Grid ? "Grid" : "List"); },
      [this](int) {
        SetViewMode(view_mode_ == ViewMode::Grid ? ViewMode::List : ViewMode::Grid);
      }});
  };

  if (view_ == View::Browse && bind_browse_tabs_ && OnSourcesList()) {
    // On the Sources tab: what applies to all of them, and how they are shown.
    menu_.SetTitle("Sources");
    menu_.AddButton({icon::kSearch, "Search\u2026", [this] { OpenSearch(); }});
    menu_.AddButton({icon::kRefresh, "Refresh", [this] { RefreshContainer(); }});
    menu_.Section("View");
    view_row();
  } else if (view_ == View::Browse && bind_browse_tabs_ && OnFavoritesTab()) {
    // On the Favorites tab: likewise.
    menu_.SetTitle("Favorites");
    menu_.Section("Favorites");
    menu_.Add({"New folder\u2026", nullptr, [this](int) { NewFavoritesFolder(); }});
    menu_.Section("View");
    view_row();
  } else if (view_ == View::Browse) {
    // The focused item first: most likely what the menu is for, and its name is
    // the title.
    const browse::Entry* e = SelectedEntry();
    const ListedSource* listed = e ? ListedSourceOf(*e) : nullptr;
    if (listed) {
      // A source in the list: a found one can be a favorite, a missing one can
      // be forgotten.
      const ListedSource source = *listed;
      menu_.SetTitle(source.name);
      if (source.source) {
        const bool fav = library_.IsFavorite(source.key, source.source->RootId());
        menu_.Section("Favorites");
        menu_.Add({fav ? "Remove" : "Add\u2026", nullptr,
          [this, s = source.source](int) {
            ToggleSourceFavorite(s);
            RebuildEntryRows();
          }});
      } else {
        menu_.Add({"Forget this source", nullptr, [this, key = source.key](int) {
          library_.ForgetSource(key);
          SaveLibrary();
          RefreshSourcesList();
        }});
      }
    } else {
      if (e) {
        menu_.SetTitle(DisplayName(*e));
        AddEntryActions(*e);
      }
      AddFavoriteActions(e);
    }

    // Search and filter are bar buttons (they act on the screen); their follow-
    // ups stay rows: saving the results, clearing a filter.
    const bool everything = current_source_ == sources_source_ && SearchScope() == 0;
    const BrowseLevel* shown = CurrentLevel();
    const bool filtered = shown && !shown->filter.empty();
    menu_.Section("Find");
    // Results: saving them is what is likely wanted now.
    if (library::Ref search; SavedSearchRef(search) &&
                             !library_.IsFavorite(search.source_key, search.entry.id))
      menu_.Add({"Save search\u2026", nullptr, [this, search](int) {
        PickFolderToSave(search, search.entry.name);
      }});
    if (filtered)
      menu_.Add({"Clear filter", nullptr, [this](int) { ClearFilter(); }});
    // Also where it cannot search, if the source can say why: better than a
    // missing button.
    if (current_source_ && !path_.empty() &&
        (current_source_->CanSearch(path_[SearchScope()].id) ||
         !current_source_->SearchHint(path_[SearchScope()].id).empty()))
      menu_.AddButton({icon::kSearch, everything ? "Search all sources\u2026" : "Search\u2026",
                     [this] { OpenSearch(); }});
    menu_.AddButton({icon::kFilter, filtered ? "Filter (on)\u2026" : "Filter\u2026",
                   [this] { OpenFilter(); }, filtered});

    // The folder on screen as a whole (on the sources list, all of them).
    // Fetching again comes last: rarely wanted.
    menu_.Section(everything ? "Sources" : "Folder");
    // A folder of music or episodes plays as a whole, in order or shuffled.
    if (FolderPlayableCount() > 1) {
      menu_.Add({"Play all", nullptr, [this](int) { PlayFolder(false); }});
      menu_.Add({"Shuffle all", nullptr, [this](int) { PlayFolder(true); }});
    }
    // Its pictures as a slideshow: from the one in focus, or the first.
    if (const BrowseLevel* level = CurrentLevel()) {
      browse::Listing photos;
      int start = 0;
      for (const browse::Entry& item : level->entries) {
        if (!item.IsImage())
          continue;
        if (e && item.id == e->id)
          start = (int)photos.size();
        photos.push_back(item);
      }
      if (photos.size() > 1)
        menu_.Add({"Slideshow", nullptr,
                   [this, photos, start](int) { OpenPhotos(photos, start, true); }});
    }
    if (HasMore())
      menu_.Add({"Load more", nullptr, [this](int) { LoadMore(); }});
    if (!InFavoritesTree())
      menu_.AddButton({icon::kRefresh, "Refresh", [this] { RefreshContainer(); }});

    // How it is shown: sort changes far more often than list/grid, which is set
    // once per folder.
    menu_.Section("View");
    menu_.Add({"Sort by",
      [this] { return std::string(SortModeName((int)sort_mode_)); },
      [this](int d) { CycleSortMode(d == 0 ? +1 : d); }});
    menu_.Add({"Order",
      [this] { return SortOrderLabel(); },
      [this](int) { SetSort(sort_mode_, !sort_desc_); }});
    view_row();

    // The plugin it comes from: the source's, or in Favorites and Continue
    // watching, the focused item's.
    library::Ref ref;
    if (listed)
      AddPluginSettingsEntry(listed->key);
    else if (e && Identify(*e, ref))
      AddPluginSettingsEntry(ref.source_key);
    else if (current_source_)
      AddPluginSettingsEntry(current_source_->Key());
  } else if (bind_home_shelves_ && NowPlayingShelf(sel_shelf_)) {
    menu_.SetTitle(bind_watch_name_); // back to it, or stop
  } else if (bind_home_shelves_ && SelectedCard()) {
    const browse::Entry card = *SelectedCard();
    menu_.SetTitle(DisplayName(card));
    AddEntryActions(card);
    AddFavoriteActions(&card);
    // Removing comes last.
    if (shelves_[sel_shelf_].source == continue_source_) {
      menu_.Section("Continue watching");
      menu_.Add({"Remove", nullptr, [this, card](int) { SetWatched(card, false); }});
    }
    library::Ref ref;
    if (Identify(card, ref))
      AddPluginSettingsEntry(ref.source_key);
  } else if (view_ == View::Home && !settings_.Shown() && !bind_home_shelves_) {
    menu_.AddButton({icon::kRefresh, "Refresh sources", [this] { SearchAllSources(); }});
  } else if (bind_watching_) {
    // On Home's tabs: only what plays.
    menu_.SetTitle(bind_watch_name_);
  }

  // Something plays behind the menus: back to it, or stop it. Last on the bar,
  // set apart, one step further from the first row.
  if (bind_watching_) {
    menu_.AddButton({icon::kFullscreen, bind_watch_audio_ ? "Show player" : "Back to full screen",
                   [this] { SetFullscreen(true); }}, true);
    menu_.AddButton({icon::kStop, "Stop playback", [this] { StopPlayback(); }});
  }

  if (menu_.Empty())
    return; // nothing to offer on the tabs
  menu_.Show();
}

// ---------------------------------------------------------------------------
// A plugin's settings, from the options menu
// ---------------------------------------------------------------------------

std::shared_ptr<browse::JsPlugin> App::PluginOf(const std::string& source_key) const {
  if (!js_provider_)
    return nullptr;
  const std::string id = browse::PluginIdOfKey(source_key);
  if (id.empty())
    return nullptr;
  for (const browse::JsPluginPtr& plugin : js_provider_->Plugins())
    if (plugin->Id() == id)
      return plugin;
  return nullptr;
}

void App::AddPluginSettingsEntry(const std::string& source_key) {
  const browse::JsPluginPtr plugin = PluginOf(source_key);
  if (!plugin || plugin->Settings().empty())
    return;
  menu_.Section("Plugin");
  // Select on a row without a value closes the menu first; this opens the next
  // one in its place.
  menu_.Add({plugin->ProviderName() + " settings", nullptr, [this, plugin](int) {
    plugin_menu_open_ = true;
    plugin_menu_revision_ = plugin_settings_->Revision();
    OpenPluginMenu(plugin);
  }});
}

// The plugin's Settings page rows as a menu: left/right change the focused one,
// select steps it, lists its choices or asks for its text. A list of choices
// replaces the menu and gives it back.
void App::OpenPluginMenu(const std::shared_ptr<browse::JsPlugin>& plugin, int selection) {
  menu_.Start(plugin->ProviderName() + " settings");
  std::vector<ui::SettingsPage::Item> settings;
  AddPluginSettings(plugin, settings,
                    [this, plugin] { OpenPluginMenu(plugin, sel_plugin_setting_); });
  for (size_t i = 0; i < settings.size(); i++) {
    menu_.Add({settings[i].label, settings[i].value,
      [this, change = settings[i].change, i](int d) {
        sel_plugin_setting_ = (int)i; // where to come back to
        change(d);
      }});
  }
  menu_.Show(selection);
}

// Done with the plugin menu. A folder listed with the old settings is listed
// again if they changed.
void App::ClosePluginMenu() {
  if (!plugin_menu_open_)
    return;
  plugin_menu_open_ = false;
  if (plugin_settings_->Revision() != plugin_menu_revision_ && view_ == View::Browse &&
      !path_.empty() && !photos_.IsOpen() && !FullscreenPlayback())
    RefreshContainer();
}
