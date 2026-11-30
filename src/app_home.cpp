// SPDX-License-Identifier: GPL-3.0-or-later
//
// The home screen: tabs across the top, the page of the one in focus below.
//
//   Home        rows of cards: Now playing, Continue watching
//   Favorites   the favorites, in the browse view (OpenFavoritesTab)
//   Sources     every source, in the browse view (app_sources.cpp)
//   Settings    a list of what can be set (app_settings.cpp)
//
// Down from a tab enters its page, up from the page's first row returns.
// The banner shows the card in focus, large, as streaming apps do.
#include <algorithm>

#include "app.h"
#include "app_internal.h"
#include "browse/js_source.h"
#include "gamepad.h"
#include "icons.h"

using namespace appdetail;

void App::GoHome() {
  SetListScroll(false);
  CancelForegroundLaunch();
  AbandonBrowse(); // any browse that is still in flight
  RememberPlace(); // to open the source there the next time
  SaveLibrary();
  path_.clear();
  current_source_.reset();
  view_ = View::Home;
  Set("view", bind_view_, Rml::String("home"));
  SetBrowseTabs(false);
  // Back on Home: on its rows, on the card it was left from.
  home_rows_wanted_ = true;
  RebuildHome("home");
  if (!home_return_id_.empty()) {
    FocusHomeCard(home_return_id_);
    home_return_id_.clear();
  }
}

// ---------------------------------------------------------------------------
// Favorites
// ---------------------------------------------------------------------------

void App::OpenFavoritesTab() {
  if (FullscreenPlayback() || photos_.IsOpen())
    return;
  CancelForegroundLaunch();
  AbandonBrowse();
  RememberPlace(); // the source on screen, if any
  SaveLibrary();
  current_source_ = favorites_source_;
  from_sources_list_ = false;
  path_.clear();
  view_root_ = default_view_;
  SetBrowseTabs(false);
  if (tabs_.empty())
    RebuildHome("favorites");
  for (size_t i = 0; i < tabs_.size(); i++) {
    if (tabs_[i].kind == TabKind::Favorites && sel_tab_ != (int)i) {
      sel_tab_ = (int)i;
      model_.DirtyVariable("sel_tab");
    }
  }
  BrowseLevel top;
  top.id = favorites_source_->RootId();
  top.name = favorites_source_->Name();
  path_.push_back(std::move(top));
  view_ = View::Browse;
  Set("view", bind_view_, Rml::String("browse"));
  Set("source_name", bind_source_name_, favorites_source_->Name());
  sel_entry_ = 0;
  RefreshFavoritesLevel();
  RebuildCrumb();
}

// ---------------------------------------------------------------------------
// Tabs
// ---------------------------------------------------------------------------

std::string App::TabKey(const TabItem& item) {
  switch (item.kind) {
  case TabKind::Favorites: return "favorites";
  case TabKind::Sources:  return "sources";
  case TabKind::Settings: return "settings";
  default:                 return "home";
  }
}

void App::RebuildHome(const std::string& select) {
  const std::string selected = !select.empty() ? select
    : sel_tab_ < (int)tabs_.size() ? TabKey(tabs_[sel_tab_])
    : std::string("home");

  tabs_.clear();
  tab_rows_.clear();
  tabs_.push_back({TabKind::Home});
  tab_rows_.push_back({icon::kHome, "Home"});
  tabs_.push_back({TabKind::Favorites});
  tab_rows_.push_back({icon::kStar, "Favorites"});
  tabs_.push_back({TabKind::Sources});
  tab_rows_.push_back({icon::kDrive, "Sources"});
  tabs_.push_back({TabKind::Settings});
  tab_rows_.push_back({icon::kSettings, "Settings"});

  sel_tab_ = 0;
  for (size_t i = 0; i < tabs_.size(); i++) {
    if (TabKey(tabs_[i]) == selected) {
      sel_tab_ = (int)i;
      break;
    }
  }
  model_.DirtyVariable("tabs");
  model_.DirtyVariable("sel_tab");
  RebuildShelves();
  scroll_rows_pending_ = true;
}

void App::MoveTab(int delta) {
  const int n = (int)tabs_.size();
  if (n == 0)
    return;
  // Tabs stop at either end, rather than wrap round behind the screen edge.
  const int to = std::clamp(sel_tab_ + delta, 0, n - 1);
  if (to == sel_tab_)
    return;
  sel_tab_ = to;
  model_.DirtyVariable("sel_tab");
  home_rows_wanted_ = false; // along the tabs: the focus stays on them
  // Favorites: its page is in the browse view, at once.
  if (tabs_[to].kind == TabKind::Favorites) {
    OpenFavoritesTab();
    SetBrowseTabs(true);
    return;
  }
  // Sources: its page is the list of them, in the browse view, at once.
  if (tabs_[to].kind == TabKind::Sources) {
    OpenSourcesList();
    SetBrowseTabs(true);
    // What went wrong looking for them (a plugin that failed to load).
    std::string errors;
    for (Group group : kGroups)
      if (!scans_[(int)group].errors.empty())
        errors += (errors.empty() ? "" : "; ") + scans_[(int)group].errors;
    if (!errors.empty())
      ShowToast(errors, icon::kWarning);
    return;
  }
  RebuildShelves();
  scroll_rows_pending_ = true;
}

void App::SetBrowseTabs(bool on) {
  SetListScroll(false);
  Set("browse_tabs", bind_browse_tabs_, on);
  RefreshImageBindings();
}

void App::LeaveSourcesTab(const std::string& tab, bool rows) {
  GoHome();
  if (rows)
    return;
  home_rows_wanted_ = false;
  RebuildHome(tab);
  Set("home_shelves", bind_home_shelves_, false);
  UpdateBackdrop();
}

void App::GoToTab(int index) {
  index = std::clamp(index, 0, std::max(0, (int)tabs_.size() - 1));
  if (tabs_.empty() || index == sel_tab_)
    return;
  switch (tabs_[index].kind) {
  case TabKind::Favorites:
    OpenFavoritesTab();
    SetBrowseTabs(true);
    break;
  case TabKind::Sources:
    OpenSourcesList();
    SetBrowseTabs(true);
    break;
  default:
    LeaveSourcesTab(TabKey(tabs_[index]), false);
    break;
  }
}

// The tabs over a tab page (the list of sources, the favorites): along
// them to the other tabs, down (or select) into the page; back, as from
// any tab, to Home's rows (or to what plays behind the menus). Options:
// what is done to all of the page.
void App::HandleKeySourcesTabs(Rml::Event& event, int key) {
  switch (key) {
  case Rml::Input::KI_LEFT:
    GoToTab(sel_tab_ - 1);
    break;
  case Rml::Input::KI_HOME:
    GoToTab(0);
    break;
  case Rml::Input::KI_RIGHT:
    GoToTab(sel_tab_ + 1);
    break;
  case Rml::Input::KI_END:
    GoToTab((int)tabs_.size() - 1);
    break;
  case Rml::Input::KI_DOWN:
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    SetBrowseTabs(false);
    scroll_entries_pending_ = true;
    break;
  case Rml::Input::KI_UP:
    break;
  case Rml::Input::KI_SPACE:
    RefreshContainer();
    break;
  case gamepad::kKeyOptions:
    OpenMenu();
    break;
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
    if (bind_watching_)
      SetFullscreen(true);
    else
      LeaveSourcesTab("home", true);
    break;
  default:
    return;
  }
  event.StopPropagation();
}

void App::ActivateTab() {
  if (sel_tab_ >= (int)tabs_.size())
    return;
  if (tabs_[sel_tab_].kind == TabKind::Settings) {
    settings_.Enter();
    return;
  }
  home_rows_wanted_ = true;
  if (!shelves_.empty())
    Set("home_shelves", bind_home_shelves_, true);
  RefreshImageBindings();
}

// ---------------------------------------------------------------------------
// Rows
// ---------------------------------------------------------------------------

void App::RebuildShelves() {
  const TabKind place = sel_tab_ < (int)tabs_.size() ? tabs_[sel_tab_].kind : TabKind::Home;
  const bool settings = place == TabKind::Settings;

  // What the rows were, to keep the focus on the same row when the one of
  // what is playing comes or goes above it.
  const bool had_now_playing = NowPlayingShelf(0);
  shelves_.clear();
  Set("home_compact", bind_home_compact_, settings);
  settings_.Show(settings);

  if (place == TabKind::Home) {
    if (bind_watching_) {
      Shelf now{"Now playing", nullptr, {playing_}};
      now.now_playing = true;
      shelves_.push_back(std::move(now));
    }

    Shelf resume{"Continue watching", continue_source_, {}};
    for (const auto& item : library_.InProgress()) {
      browse::Entry e = item.first.entry;
      e.id = library::EncodeId(item.first.source_key, item.first.entry.id);
      resume.entries.push_back(std::move(e));
    }
    if (!resume.entries.empty())
      shelves_.push_back(std::move(resume));
  }

  // Nothing to show: Home before anything was played (or with all of it
  // finished).
  const bool empty = place == TabKind::Home && shelves_.empty();
  Set("hero_icon", bind_hero_icon_, Rml::String(empty ? icon::kHome : ""));
  Set("hero_title", bind_hero_title_, Rml::String(empty ? "Welcome" : ""));
  Set("hero_detail", bind_hero_detail_,
      Rml::String(empty ? "Your drives, servers and plugins are under Sources." : ""));
  Set("hero_note", bind_hero_note_, Rml::String(empty
    ? "What you leave unfinished will gather here; what you add to Favorites, under its tab."
    : ""));

  if (NowPlayingShelf(0) != had_now_playing && !shelf_card_sel_.empty()) {
    if (had_now_playing) {
      shelf_card_sel_.erase(shelf_card_sel_.begin());
      sel_shelf_--;
    } else {
      shelf_card_sel_.insert(shelf_card_sel_.begin(), 0);
      sel_shelf_++;
    }
  }
  shelf_card_sel_.resize(shelves_.size(), 0);
  sel_shelf_ = std::clamp(sel_shelf_, 0, std::max(0, (int)shelves_.size() - 1));
  // The focus on the rows, if there are any and it is not up on the tabs
  // (as at the start).
  if (shelves_.empty())
    Set("home_shelves", bind_home_shelves_, false);
  else if (home_rows_wanted_ && !settings && view_ == View::Home)
    Set("home_shelves", bind_home_shelves_, true);
  RebuildCards();
}

void App::RebuildCards() {
  shelf_rows_.clear();
  for (const Shelf& shelf : shelves_) {
    ShelfRow row;
    row.title = shelf.title;
    if (shelf.now_playing) {
      // Its time and progress are the player's, live (main.rml).
      CardRow card;
      card.title = DisplayName(playing_);
      card.glyph = IconFor(playing_);
      card.kind = "playing";
      row.cards.push_back(std::move(card));
      shelf_rows_.push_back(std::move(row));
      continue;
    }
    row.count = (int)shelf.entries.size();
    for (const browse::Entry& e : shelf.entries) {
      CardRow card;
      card.title = DisplayName(e);
      card.glyph = IconFor(e);
      card.kind = browse::TypeName(e.type);
      library::Ref ref;
      std::string where;
      if (Identify(e, ref)) {
        where = ref.source_name;
        library::Progress p;
        if (library_.GetProgress(ref.source_key, ref.entry.id, p)) {
          card.watched = p.watched;
          if (!p.watched)
            card.progress = ProgressWidth(p.position, p.duration);
          if (!p.watched && p.position > 0 && p.duration > p.position)
            card.subtitle = FormatTime((p.duration - p.position) * 1000000) + " left";
        }
      }
      // Time left, and where it is from; what kind of entry it is only
      // when there is nothing else to say.
      if (!where.empty())
        card.subtitle += (card.subtitle.empty() ? "" : "  ·  ") + where;
      if (card.subtitle.empty())
        card.subtitle = TypeLabel(e);
      row.cards.push_back(std::move(card));
    }
    shelf_rows_.push_back(std::move(row));
  }
  // Keep each shelf's column, within its new length.
  for (size_t i = 0; i < shelves_.size(); i++)
    shelf_card_sel_[i] = std::clamp(shelf_card_sel_[i], 0,
                                    std::max(0, (int)shelves_[i].entries.size() - 1));
  sel_card_ = shelves_.empty() ? 0 : shelf_card_sel_[sel_shelf_];

  model_.DirtyVariable("shelves");
  model_.DirtyVariable("sel_shelf");
  model_.DirtyVariable("sel_card");
  art_scan_pending_ = true;
  UpdateBackdrop();
}

void App::FocusHomeCard(const std::string& id) {
  for (size_t i = 0; i < shelves_.size(); i++) {
    for (size_t j = 0; j < shelves_[i].entries.size(); j++) {
      if (shelves_[i].entries[j].id != id)
        continue;
      sel_shelf_ = (int)i;
      sel_card_ = (int)j;
      shelf_card_sel_[i] = (int)j;
      model_.DirtyVariable("sel_shelf");
      model_.DirtyVariable("sel_card");
      scroll_rows_pending_ = true;
      UpdateBackdrop();
      return;
    }
  }
}

bool App::FeaturedIndex(int& shelf, int& card) const {
  if (view_ != View::Home || shelves_.empty())
    return false;
  // (Only Home has the banner.)
  if (sel_tab_ >= (int)tabs_.size() || tabs_[sel_tab_].kind != TabKind::Home)
    return false;
  if (bind_home_shelves_) {
    shelf = sel_shelf_;
    card = sel_card_;
  } else {
    // On the tabs: Home shows what it has first.
    shelf = 0;
    card = shelf_card_sel_.empty() ? 0 : shelf_card_sel_[0];
  }
  return shelf >= 0 && shelf < (int)shelves_.size() && card >= 0 &&
         card < (int)shelves_[shelf].entries.size() && shelf < (int)shelf_rows_.size() &&
         card < (int)shelf_rows_[shelf].cards.size();
}

const browse::Entry* App::FeaturedCard() const {
  int shelf = 0, card = 0;
  return FeaturedIndex(shelf, card) ? &shelves_[shelf].entries[card] : nullptr;
}

void App::UpdateFeature() {
  int shelf = 0, card = 0;
  Rml::String title, eyebrow, meta, desc, progress = "0%";
  if (FeaturedIndex(shelf, card)) {
    const CardRow& row = shelf_rows_[shelf].cards[card];
    title = row.title;
    eyebrow = shelf_rows_[shelf].title;
    meta = row.subtitle;
    desc = shelves_[shelf].entries[card].description;
    progress = row.progress;
  }
  // What is playing: its time and progress are the player's, live.
  Set("feat_live", bind_feat_live_, NowPlayingShelf(shelf) && !title.empty());
  Set("feat_title", bind_feat_title_, title);
  Set("feat_eyebrow", bind_feat_eyebrow_, eyebrow);
  Set("feat_meta", bind_feat_meta_, meta);
  Set("feat_desc", bind_feat_desc_, desc);
  Set("feat_progress", bind_feat_progress_, progress);
}

const browse::Entry* App::SelectedCard() const {
  if (sel_shelf_ < 0 || sel_shelf_ >= (int)shelves_.size())
    return nullptr;
  const browse::Listing& cards = shelves_[sel_shelf_].entries;
  if (sel_card_ < 0 || sel_card_ >= (int)cards.size())
    return nullptr;
  return &cards[sel_card_];
}

void App::ActivateCard() {
  const browse::Entry* card = SelectedCard();
  if (!card)
    return;
  if (NowPlayingShelf(sel_shelf_)) {
    SetFullscreen(true); // back to it
    return;
  }
  const browse::Entry entry = *card;
  const browse::SourcePtr shelf_source = shelves_[sel_shelf_].source;

  // The source a card came from may not have been found yet; look for it
  // first. A plugin's source may well be needed to play at all (resolve()
  // hands out fresh URIs).
  std::string key, id;
  if (library::DecodeId(entry.id, key, id) && !SourceKnown(key)) {
    const Group group = browse::GroupOfKey(key);
    if (!scans_[(int)group].scanned) {
      const std::string name = library_.SourceName(key);
      ShowToast("Looking for " + (name.empty() ? std::string("its source") : name) + "...",
                GroupIcon(group));
      StartDiscovery(group, [this, entry, shelf_source] {
        if (view_ == View::Home && !FullscreenPlayback())
          OpenCard(entry, shelf_source);
      });
      return;
    }
  }
  OpenCard(entry, shelf_source);
}

void App::OpenCard(const browse::Entry& entry,
                   const browse::SourcePtr& shelf_source) {
  // The card's own library source resolves and browses through the source
  // the entry came from.
  current_source_ = shelf_source;
  if (entry.IsFolder()) {
    home_return_id_ = entry.id; // back from it: to this card
    path_.clear();
    view_root_ = default_view_;
    sel_entry_ = 0;
    view_ = View::Browse;
    Set("view", bind_view_, Rml::String("browse"));
    // Named after the source it is from, not the library row it was on.
    library::Ref ref;
    Set("source_name", bind_source_name_,
        Identify(entry, ref) && !ref.source_name.empty() ? Rml::String(ref.source_name)
                                                         : current_source_->Name());
    RebuildEntryRows();
    RebuildCrumb();
    RebuildDetail();
    RequestBrowse(entry.id, entry.name, false);
  } else {
    // Continue watching: from where it was left, without asking (the
    // options menu has "Play from beginning"), in the folder it was played
    // from when that is known: the next item, and back, as they were then.
    if (shelf_source == continue_source_ && ResumeInPlace(entry))
      return;
    PlayEntry(entry, shelf_source == continue_source_);
  }
}

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------

void App::HandleKeyHome(Rml::Event& event, int key) {
  if (settings_.Shown() && settings_.Focused()) {
    settings_.HandleKey(event, key);
    return;
  }
  const bool on_shelves = bind_home_shelves_ && !shelves_.empty();

  if (!on_shelves) {
    switch (key) {
    case Rml::Input::KI_LEFT:  MoveTab(-1); break;
    case Rml::Input::KI_RIGHT: MoveTab(+1); break;
    case Rml::Input::KI_HOME:  MoveTab(-sel_tab_); break;
    case Rml::Input::KI_END:   MoveTab((int)tabs_.size() - 1 - sel_tab_); break;
    case Rml::Input::KI_DOWN:  // into the page under the tab
      if (settings_.Shown()) {
        settings_.Enter();
      } else {
        home_rows_wanted_ = true;
        if (!shelves_.empty())
          Set("home_shelves", bind_home_shelves_, true);
        RefreshImageBindings();
      }
      break;
    case Rml::Input::KI_UP:
      break; // nothing above the tabs
    case Rml::Input::KI_SPACE:
      SearchAllSources();
      break;
    case gamepad::kKeyOptions: OpenMenu(); break;
    case Rml::Input::KI_RETURN:
    case Rml::Input::KI_NUMPADENTER:
      ActivateTab();
      break;
    case Rml::Input::KI_BACK:
    case Rml::Input::KI_ESCAPE:
      // What plays behind the menus, as on Kodi's home screen; otherwise
      // back down to the rows.
      if (bind_watching_) {
        SetFullscreen(true);
      } else {
        MoveTab(-sel_tab_);
        ActivateTab();
      }
      break;
    default:
      return;
    }
    event.StopPropagation();
    return;
  }

  const int cards = (int)shelves_[sel_shelf_].entries.size();
  auto select = [this](int shelf, int card) {
    sel_shelf_ = shelf;
    sel_card_ = card;
    shelf_card_sel_[shelf] = card;
    model_.DirtyVariable("sel_shelf");
    model_.DirtyVariable("sel_card");
    scroll_rows_pending_ = true;
    UpdateBackdrop();
  };

  switch (key) {
  case Rml::Input::KI_LEFT:
    if (sel_card_ > 0)
      select(sel_shelf_, sel_card_ - 1);
    break;
  case Rml::Input::KI_RIGHT:
    if (sel_card_ + 1 < cards)
      select(sel_shelf_, sel_card_ + 1);
    break;
  case Rml::Input::KI_UP:
    if (sel_shelf_ > 0) {
      select(sel_shelf_ - 1, shelf_card_sel_[sel_shelf_ - 1]);
    } else { // up out of the first row: the tabs
      home_rows_wanted_ = false;
      Set("home_shelves", bind_home_shelves_, false);
      scroll_rows_pending_ = true;
      UpdateBackdrop();
    }
    break;
  case Rml::Input::KI_DOWN:
    if (sel_shelf_ + 1 < (int)shelves_.size())
      select(sel_shelf_ + 1, shelf_card_sel_[sel_shelf_ + 1]);
    break;
  case Rml::Input::KI_SPACE:
    SearchAllSources();
    break;
  // Triangle: adds the card in focus to Favorites, or removes it.
  case Rml::Input::KI_T:
  case Rml::Input::KI_TAB:
    if (!NowPlayingShelf(sel_shelf_)) {
      if (const browse::Entry* card = SelectedCard()) {
        const browse::Entry entry = *card; // the rows are made again
        ToggleFavorite(entry);
      }
    }
    break;
  case Rml::Input::KI_HOME:  select(sel_shelf_, 0); break;
  case Rml::Input::KI_END:   select(sel_shelf_, cards - 1); break;
  case Rml::Input::KI_PRIOR:
  case Rml::Input::KI_NEXT: {
    const int to = std::clamp(sel_shelf_ + (key == Rml::Input::KI_PRIOR ? -kPageShelves : +kPageShelves),
                              0, (int)shelves_.size() - 1);
    if (to != sel_shelf_)
      select(to, shelf_card_sel_[to]);
    break;
  }
  case gamepad::kKeyOptions: OpenMenu(); break;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    ActivateCard();
    break;
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
    // What plays behind the menus; otherwise the start of the page.
    if (bind_watching_)
      SetFullscreen(true);
    else
      select(0, 0);
    break;
  default:
    return;
  }
  event.StopPropagation();
}
