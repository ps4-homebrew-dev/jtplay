// SPDX-License-Identifier: GPL-3.0-or-later
//
// The browse view: the content tree of a source, as a list with an info
// panel or as a wall of artwork tiles. Everything here is protocol-
// agnostic; the per-protocol work lives behind browse::Source.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_set>

#include "app.h"
#include "app_internal.h"
#include "gamepad.h"
#include "browse/natural_sort.h"
#include "icons.h"

using namespace appdetail;

// ---------------------------------------------------------------------------
// Browse view
// ---------------------------------------------------------------------------

App::BrowseLevel* App::CurrentLevel() {
  return path_.empty() ? nullptr : &path_.back();
}

const browse::Entry* App::SelectedEntry() const {
  if (path_.empty())
    return nullptr;
  const BrowseLevel& level = path_.back();
  if (sel_entry_ < 0 || sel_entry_ >= (int)level.entries.size())
    return nullptr;
  return &level.entries[sel_entry_];
}

void App::OpenSource(const browse::SourcePtr& source) {
  if (!source)
    return;
  CancelForegroundLaunch();
  RememberPlace(); // the one on screen, if any
  // From the list of sources: back from its top returns there, on it.
  from_sources_list_ = current_source_ && current_source_ == sources_source_;
  if (from_sources_list_)
    sources_list_key_ = source->Key();
  // Its top, without a view of its own, is shown as the list of sources.
  view_root_ = SourcesListView();
  current_source_ = source;
  path_.clear();
  sel_entry_ = 0;
  // Counted, for the order of the list of sources.
  library_.SourceUsed(source->Key());
  SaveLibrary();

  Set("source_name", bind_source_name_, current_source_->Name());
  view_ = View::Browse;
  Set("view", bind_view_, Rml::String("browse"));

  // Where it was left: the folders above it are named in the path at
  // once, and listed when back reaches them; the one it was left in is
  // listed now, on the entry it was left on. A place that is not there
  // any more says so, and back leads out of it as from any folder.
  std::vector<library::PlaceLevel> place = library_.Place(source->Key());
  if (place.empty() || place.front().id != source->RootId())
    place = {{source->RootId(), source->Name(), std::string()}};
  for (size_t i = 0; i + 1 < place.size(); i++) {
    BrowseLevel level;
    level.id = place[i].id;
    level.name = place[i].name;
    level.keep = place[i].selected;
    level.stale = true;
    path_.push_back(std::move(level));
  }

  RebuildEntryRows();
  RebuildCrumb();
  RebuildDetail();
  RequestBrowse(place.back().id, place.back().name, false, place.back().selected);
}

bool App::ResumeInPlace(const browse::Entry& card) {
  library::Ref ref;
  if (!IdentifyIn(card, continue_source_, ref))
    return false;
  std::string key;
  std::vector<library::PlaceLevel> place;
  if (!library_.ResumePlace(ref.source_key, ref.entry.id, key, place) || place.empty())
    return false;
  // Played from a folder of a source (opened from the list of sources),
  // or from one under the Favorites tab.
  browse::SourcePtr source = key == favorites_source_->Key() ? favorites_source_
                                                             : registry_.Find(key);
  if (!source)
    return false;
  const bool library = LibraryView(source);
  if (!library && place.front().id != source->RootId())
    return false;

  CancelForegroundLaunch();
  AbandonBrowse();
  RememberPlace();
  // Back from its top leads where it led then: to the list of sources,
  // on this one; or home, to the favorite.
  from_sources_list_ = !library;
  if (!library) {
    sources_list_key_ = key;
    library_.SourceUsed(key);
  }
  home_return_id_ = library ? place.front().id : std::string();
  view_root_ = library ? default_view_ : SourcesListView();
  current_source_ = source;
  // Under the Favorites tab: that tab is the one its top is the page of.
  if (source == favorites_source_ && place.front().id.empty()) {
    if (tabs_.empty())
      RebuildHome("favorites");
    for (size_t i = 0; i < tabs_.size(); i++) {
      if (tabs_[i].kind == TabKind::Favorites && sel_tab_ != (int)i) {
        sel_tab_ = (int)i;
        model_.DirtyVariable("sel_tab");
      }
    }
  }
  path_.clear();
  for (size_t i = 0; i + 1 < place.size(); i++) {
    BrowseLevel level;
    level.id = place[i].id;
    level.name = place[i].name;
    level.keep = place[i].selected;
    level.stale = true;
    path_.push_back(std::move(level));
  }
  sel_entry_ = 0;
  view_ = View::Browse;
  Set("view", bind_view_, Rml::String("browse"));
  Set("source_name", bind_source_name_,
      library ? (ref.source_name.empty() ? source->Name() : ref.source_name)
              : source->Name());
  RebuildEntryRows();
  RebuildCrumb();
  RebuildDetail();
  const library::PlaceLevel& last = place.back();
  RequestBrowse(last.id, last.name, false, last.selected);
  pending_resume_request_ = browse_request_;
  pending_resume_id_ = last.selected;
  pending_resume_card_ = card;
  return true;
}

void App::NoteSourceArt(const browse::SourcePtr& source, const browse::Listing& entries) {
  if (!source || LibraryView(source) || !source->Image().empty())
    return;
  // The first picture listed: a show's poster, an album's cover, a folder's
  // artwork. Taken once; the list of sources keeps it.
  for (const browse::Entry& e : entries) {
    if (e.image.empty())
      continue;
    if (library_.SetSourceImage(source->Key(), e.image))
      SaveLibrary();
    return;
  }
}

bool App::LibraryView(const browse::SourcePtr& source) const {
  return source && (source == favorites_source_ || source == continue_source_ ||
                    source == sources_source_);
}

std::vector<library::PlaceLevel> App::CurrentPlace() const {
  // The folders, not search results; down to the last one that was listed.
  std::vector<library::PlaceLevel> levels;
  for (size_t i = 0; i < path_.size(); i++) {
    const BrowseLevel& level = path_[i];
    if (!level.query.empty() || !level.error.empty())
      break;
    library::PlaceLevel place{level.id, level.name, level.keep};
    // (The one on top: where the cursor is now.)
    const int at = i + 1 == path_.size() ? sel_entry_ : level.selection;
    if (!level.stale && at >= 0 && at < (int)level.entries.size())
      place.selected = level.entries[at].id;
    levels.push_back(std::move(place));
  }
  return levels;
}

void App::RememberPlace() {
  if (view_ != View::Browse || !current_source_ || LibraryView(current_source_))
    return;
  std::vector<library::PlaceLevel> levels = CurrentPlace();
  // The top of it, on its first entry: nothing worth remembering.
  if (levels.size() == 1 && levels[0].selected.empty())
    levels.clear();
  library_.SetPlace(current_source_->Key(), levels);
}

// Lists 'id' on the worker. The result is pushed as a new level, or with
// 'replace' takes the place of the current one (a refresh), keeping the
// cursor on the same entry if it is still there.
void App::RequestBrowse(const std::string& id, const std::string& name,
                        bool replace, const std::string& keep_id) {
  if (!current_source_)
    return;
  more_seek_id_.clear();

  const BrowseTicket ticket = NewBrowseRequest();
  const uint32_t request = ticket.id;
  const browse::SourcePtr source = current_source_;

  PostTask(Lane::Browse, [this, ticket, request, source, id, name, replace, keep_id] {
    browse::Listing result;
    std::string next, error;
    {
      net::CancelScope scope(ticket.cancel);
      if (!net::Cancelled()) // given up on while it waited its turn
        source->BrowsePage(id, std::string(), result, next, error);
    }

    Reply([this, request, id, name, replace, keep_id, result = std::move(result), next,
           error]() mutable {
      if (request != browse_request_)
        return; // superseded while it was in flight
      BrowseArrived();
      // Continue watching, back in its folder (ResumeInPlace): the item
      // resumes from there once it is listed, or as it is if it is not.
      std::string resume_id;
      browse::Entry resume_card;
      if (request == pending_resume_request_) {
        resume_id = std::move(pending_resume_id_);
        resume_card = std::move(pending_resume_card_);
        pending_resume_request_ = 0;
      }
      auto resume_anyway = [this, resume_id, resume_card] {
        if (resume_id.empty())
          return;
        const browse::SourcePtr here = current_source_;
        current_source_ = continue_source_; // what the card is listed under
        PlayEntry(resume_card, true);
        current_source_ = here;
      };
      if (!error.empty()) {
        resume_anyway();
        // Turned away for want of a sign-in: asked for at once, over the
        // folder that failed (Cancel leaves it there; select asks again).
        const bool sign_in = SmbSignInError(error);
        // A refresh that failed leaves the listing there was, and says so
        // (unless a sign-in is what it wants: then it is gone).
        if (replace && !path_.empty() && path_.back().error.empty() && !sign_in) {
          ShowToast(error, icon::kWarning);
          return;
        }
        // Anything else becomes the folder on screen: where it is, what
        // went wrong, and select to try again (see ActivateSelection). The
        // way back is the usual one.
        if (replace && !path_.empty())
          path_.pop_back();
        BrowseLevel failed;
        failed.id = id;
        failed.name = name;
        failed.error = error;
        sel_entry_ = 0;
        path_.push_back(std::move(failed));
        RebuildEntryRows();
        RebuildCrumb();
        RebuildDetail();
        if (sign_in && !sign_in_.IsOpen())
          PromptSmbSignIn(current_source_, [this] { RefreshContainer(); });
        return;
      }

      std::string keep = keep_id, filter;
      // Listed now for the first time since the source was reopened below
      // it (see OpenSource).
      const bool was_stale = replace && !path_.empty() && path_.back().stale;
      if (replace) {
        if (const browse::Entry* e = SelectedEntry())
          keep = e->id;
        if (!path_.empty()) {
          filter = path_.back().filter; // a refresh keeps the list narrowed
          path_.pop_back();
        }
      }

      NoteSourceArt(current_source_, result);
      BrowseLevel level;
      level.id = id;
      level.name = name;
      level.filter = filter;
      level.raw = std::move(result);
      SortLevel(level);
      level.next = next; // (after the sort: the cursor goes on an entry)
      bool kept = false;
      for (size_t i = 0; i < level.entries.size() && !keep.empty(); i++) {
        if (level.entries[i].id == keep) {
          level.selection = (int)i;
          kept = true;
          break;
        }
      }
      // Left (or refreshed) on an entry further down than the first page:
      // the pages after it are loaded until it is there (see LoadMore).
      const bool seek = !kept && !keep.empty() && !level.next.empty() && resume_id.empty();
      // A folder that holds one folder and nothing else (a server's
      // "Video" holding only "All video"): that one is opened in its place,
      // and back passes over it. Not while coming back up to it.
      // (Not a folder made for favorites: holding one folder is what it
      // was made for, and it is where favorites are moved about.)
      std::string fav_folder, key, inner, query;
      const bool favorites_tree = current_source_ == favorites_source_ &&
        (id.empty() || library::FavoriteFolderFromEntryId(id, fav_folder) ||
         // (nor a saved search: its results are the point)
         (library::DecodeId(id, key, inner) &&
          library::ParseSavedSearchId(inner, fav_folder, query)));
      const bool through = !replace && keep_id.empty() && level.raw.size() == 1 &&
                           level.raw[0].IsFolder() && level.filter.empty() &&
                           level.next.empty() && !favorites_tree;
      const browse::Entry only = through ? level.raw[0] : browse::Entry();
      level.passthrough = through;
      // Back reached a folder above a reopened one, and it holds nothing
      // but that one: passed over, as it was on the way down.
      if (was_stale && level.raw.size() == 1 && level.raw[0].IsFolder() && level.next.empty() &&
          !favorites_tree) {
        level.passthrough = true;
        path_.push_back(std::move(level));
        LeaveContainer();
        return;
      }
      sel_entry_ = level.selection;
      path_.push_back(std::move(level));

      RebuildEntryRows();
      RebuildCrumb();
      RebuildDetail();
      scroll_entries_pending_ = true;
      if (!resume_id.empty()) {
        const browse::Entry* e = SelectedEntry();
        if (e && e->id == resume_id) {
          const browse::Entry item = *e;
          PlayEntry(item, true);
        } else {
          resume_anyway();
        }
        return;
      }
      if (through)
        RequestBrowse(only.id, only.name, false);
      if (seek) {
        more_seek_id_ = keep;
        more_seek_left_ = kSeekPages;
        LoadMore();
      }
    });
  });
}

void App::EnterContainer(const browse::Entry& entry) {
  CancelForegroundLaunch(); // the row it was started from is about to go away
  if (BrowseLevel* level = CurrentLevel())
    level->selection = sel_entry_;
  RequestBrowse(entry.id, entry.name, false);
}

void App::RefreshContainer() {
  const BrowseLevel* level = CurrentLevel();
  if (!level)
    return;
  CancelForegroundLaunch();
  if (OnSourcesList()) {
    // The list of sources: every group looked for again (and the list
    // made again as each is done).
    SearchAllSources();
    RefreshSourcesList();
    return;
  }
  if (!level->query.empty()) {
    // A list of results: search again rather than list a folder.
    const std::string query = level->query;
    RequestSearch(query);
    return;
  }
  RequestBrowse(level->id, level->name, true);
}

void App::LeaveContainer() {
  CancelForegroundLaunch(); // ... otherwise playback pops up over another folder
  AbandonBrowse(); // any browse that is still in flight
  // Past the folders that were only passed through.
  size_t depth = path_.empty() ? 0 : path_.size() - 1;
  while (depth > 0 && path_[depth - 1].passthrough)
    depth--;
  if (depth == 0) {
    // At the top of a source opened from the list of sources: back to
    // the list, on it. (Left as it is until then, so that it is
    // remembered as it was left.)
    if (from_sources_list_ && current_source_ != sources_source_) {
      OpenSourcesList(current_source_->Key());
      return;
    }
    // The list itself: up to its tab. Anything else: home, to the card
    // it was opened from.
    if (current_source_ == sources_source_ || OnFavoritesTab()) {
      SetBrowseTabs(true);
      return;
    }
    GoHome();
    return;
  }
  path_.resize(depth);
  BrowseLevel& level = path_.back();
  if (level.stale) {
    // Named only (the source was reopened below it): listed now.
    RebuildEntryRows();
    RebuildCrumb();
    RebuildDetail();
    RequestBrowse(level.id, level.name, true, level.keep);
    return;
  }
  sel_entry_ = level.selection;
  // A folder of favorites says what is in it as it is now: what was moved
  // or deleted below it is.
  if (InFavoritesTree()) {
    RefreshFavoritesLevel();
    RebuildCrumb();
    return;
  }
  RebuildEntryRows();
  RebuildCrumb();
  RebuildDetail();
  scroll_entries_pending_ = true;
}

void App::RebuildEntryRows() {
  // The folder on screen is shown as it was set to be (or inherits).
  if (!path_.empty())
    ShowViewMode(LevelView(path_.size() - 1));
  entry_rows_.clear();
  if (const BrowseLevel* level = CurrentLevel()) {
    for (const browse::Entry& e : level->entries) {
      EntryRow row;
      row.icon = EntryIcon(e);
      row.kind = browse::TypeName(e.type);
      row.logo = ShowsLogo(e);
      row.name = DisplayName(e);
      row.meta = EntryMeta(e);
      row.folder = e.IsFolder();
      library::Ref ref;
      if (Identify(e, ref)) {
        row.playing = bind_watching_ && playing_identified_ &&
                      ref.source_key == playing_ref_.source_key &&
                      ref.entry.id == playing_ref_.entry.id;
        row.favorite = library_.IsFavorite(ref.source_key, ref.entry.id);
        library::Progress p;
        if (library_.GetProgress(ref.source_key, ref.entry.id, p)) {
          row.watched = p.watched;
          if (!p.watched)
            row.progress = ProgressWidth(p.position, p.duration);
        }
      }
      entry_rows_.push_back(std::move(row));
    }
  }
  item_count_ = (int)entry_rows_.size();
  Set("has_more", bind_has_more_, HasMore());
  // Favorites, and their folders, say how they fill up.
  Set("empty_text", bind_empty_text_, Rml::String(
    // (No button names: they differ from one device to the next. The
    // options menu is reached the same way everywhere.)
    OnFavoritesTab() ? "No favorites yet. Add... in the options menu of any folder or item saves it here."
    : InFavoritesTree() ? "Nothing in this folder yet. Add... in an options menu saves "
                          "things here, Move... moves a favorite here."
    : "This folder is empty."));
  if (bind_has_more_) {
    EntryRow row;
    row.icon = icon::kMore;
    row.kind = "more";
    row.more = true;
    entry_rows_.push_back(std::move(row));
    UpdateMoreRow();
  }
  entry_count_ = (int)entry_rows_.size();
  const BrowseLevel* shown = CurrentLevel();
  entry_total_ = shown ? (int)shown->raw.size() : 0;
  Set("filter_text", bind_filter_text_, shown ? shown->filter : std::string());
  Set("browse_error", bind_browse_error_, shown ? shown->error : std::string());
  Set("browse_signin", bind_browse_signin_, SmbSignInWanted());
  sel_entry_ = std::clamp(sel_entry_, 0, std::max(0, entry_count_ - 1));
  entry_rows_dirty_ = true;
  SyncEntryWindow();
  model_.DirtyVariable("entry_count");
  model_.DirtyVariable("entry_total");
  model_.DirtyVariable("item_count");
  model_.DirtyVariable("sel_entry");
  Set("sort_label", bind_sort_label_, SortLabel());
  art_scan_pending_ = true; // artwork for the new rows, this frame
}

bool App::ListScrolls() const {
  Rml::Element* list = document_ ? document_->GetElementById("entry-list") : nullptr;
  return list && list->GetScrollHeight() > list->GetClientHeight() + 1.0f;
}

void App::SetListScroll(bool on) {
  Set("list_scroll", bind_list_scroll_, on);
}

void App::RebuildCrumb() {
  // Another folder (or the same, listed anew): the focus back on its list.
  SetListScroll(false);
  // The source is the pane title already; the crumb is the path below it
  // (all of it when the browse started at a favorite folder, not the root).
  std::string crumb;
  const size_t first =
    !path_.empty() && current_source_ && path_[0].id == current_source_->RootId() ? 1 : 0;
  for (size_t i = first; i < path_.size(); i++) {
    if (!crumb.empty())
      crumb += "  ›  ";
    crumb += path_[i].name;
  }
  Set("crumb", bind_crumb_, crumb);
  // The list of sources is the Sources tab's page, the favorites (their
  // top) the Favorites tab's: the tabs over them.
  Set("tab_page", bind_tab_page_, OnTabPage());
  if (!bind_tab_page_ && bind_browse_tabs_)
    SetBrowseTabs(false);
}

void App::RebuildDetail() {
  const browse::Entry* e = SelectedEntry();

  Set("detail_name", bind_detail_name_, e ? DisplayName(*e) : std::string());
  Set("detail_icon", bind_detail_icon_, Rml::String(e ? EntryIcon(*e) : ""));
  Set("detail_kind", bind_detail_kind_, Rml::String(e ? browse::TypeName(e->type) : ""));
  Set("detail_description", bind_detail_description_,
      e ? e->description : std::string());

  std::vector<PropRow> props;
  bool favorite = false;
  if (e) {
    auto add = [&props](const char* label, const std::string& value) {
      if (!value.empty())
        props.push_back({label, value});
    };
    // What it is goes without saying (its icon or artwork says it).
    add("Duration", e->duration > 0 ? FormatTime(e->duration * 1000000) : "");
    add("Size", FormatSize(e->size));
    add("Date", FormatDate(e->date, HasTimeOfDay(e->date)));

    library::Ref ref;
    if (Identify(*e, ref)) {
      library::Progress p;
      // The one in the player (behind the menus, or the music): what it
      // was left at is out of date while it plays on.
      if (bind_watching_ && playing_identified_ && ref.source_key == playing_ref_.source_key &&
          ref.entry.id == playing_ref_.entry.id) {
        add("Status", "Now playing");
      } else if (library_.GetProgress(ref.source_key, ref.entry.id, p)) {
        if (p.watched)
          add("Status", "Watched");
        else if (p.position > 0)
          add("Status", "Resume at " + FormatTime(p.position * 1000000));
      }
      // Under Favorites / Continue watching, where it actually lives.
      if (ref.source_key != (current_source_ ? current_source_->Key() : "") &&
          !ListedSourceOf(*e))
        add("Source", ref.source_name.empty() ? "Not available" : ref.source_name);
      favorite = library_.IsFavorite(ref.source_key, ref.entry.id);
    }
  }
  Set("detail_favorite", bind_detail_favorite_, favorite);
  bool same = props.size() == detail_props_.size();
  for (size_t i = 0; same && i < props.size(); i++)
    same = props[i].label == detail_props_[i].label &&
           props[i].value == detail_props_[i].value;
  if (!same) {
    detail_props_ = std::move(props);
    model_.DirtyVariable("detail_props");
  }

  // A folder: what is in it, once the focus has rested on it a moment,
  // where its source lists quickly (Source::QuickToList).
  preview_key_.clear();
  preview_at_ = 0.0;
  if (e && e->IsFolder() && current_source_ && view_ == View::Browse) {
    std::string key, id;
    if (!library::DecodeId(e->id, key, id))
      key = current_source_->Key();
    const browse::SourcePtr source = registry_.Find(key);
    if (source && source->QuickToList()) {
      preview_key_ = current_source_->Key() + '\n' + e->id;
      if (!previews_.count(preview_key_))
        preview_at_ = Now() + kPreviewDelaySec;
    }
  }
  ShowPreview();

  RefreshImageBindings();
}

void App::ShowPreview() {
  std::vector<ChildRow> children;
  Rml::String more;
  auto it = preview_key_.empty() ? previews_.end() : previews_.find(preview_key_);
  if (it != previews_.end() && it->second.count != size_t(-1)) {
    children = it->second.children;
    if (it->second.count == 0)
      more = "Empty";
    else if (it->second.count > children.size())
      more = "and " + std::to_string(it->second.count - children.size()) + " more";
  }
  bool same = children.size() == detail_children_.size();
  for (size_t i = 0; same && i < children.size(); i++)
    same = children[i].name == detail_children_[i].name;
  if (!same) {
    detail_children_ = std::move(children);
    model_.DirtyVariable("detail_children");
  }
  Set("detail_more", bind_detail_more_, more);
  Set("detail_preview", bind_detail_preview_, !detail_children_.empty() || !more.empty());
}

void App::RequestPreview() {
  preview_at_ = 0.0;
  const browse::Entry* e = SelectedEntry();
  if (!e || !e->IsFolder() || !current_source_ || preview_key_.empty() ||
      previews_.count(preview_key_))
    return;
  preview_running_ = true;
  const std::string key = preview_key_;
  const std::string id = e->id;
  const browse::SourcePtr source = current_source_;
  PostTask(Lane::Preview, [this, key, id, source] {
    browse::Listing out;
    std::string error;
    const bool ok = source->Browse(id, out, error);
    Reply([this, key, ok, out = std::move(out)] {
      preview_running_ = false;
      // What it holds, folders first as the list shows them; a folder that
      // cannot be listed shows nothing, and is not asked again.
      Preview preview;
      if (ok) {
        preview.count = out.size();
        for (int pass = 0; pass < 2; pass++)
          for (const browse::Entry& child : out)
            if (child.IsFolder() == (pass == 0) && preview.children.size() < kPreviewEntries)
              preview.children.push_back({IconFor(child), DisplayName(child)});
      }
      if (previews_.size() > kPreviewsKept)
        previews_.clear();
      if (ok)
        previews_[key] = std::move(preview);
      else
        previews_[key] = Preview{{}, size_t(-1)};
      if (key == preview_key_)
        ShowPreview();
      else if (!preview_key_.empty() && !previews_.count(preview_key_))
        preview_at_ = Now(); // the focus moved on meanwhile: that one next
    });
  }, false);
}

void App::MoveSelection(int delta) {
  if (entry_count_ == 0)
    return;
  const bool was_on_more = OnMoreRow();
  // On down from "Load more" there is more to come, not the top again: the
  // list wraps round only once it is all there.
  if (delta > 0 && was_on_more) {
    LoadMore(); // (unless it already is loading)
    return;
  }
  more_seek_id_.clear(); // (moved: the cursor is where it is wanted now)
  sel_entry_ = StepIndex(sel_entry_, delta, entry_count_);
  if (BrowseLevel* level = CurrentLevel())
    level->selection = sel_entry_;
  model_.DirtyVariable("sel_entry");
  RebuildDetail();
  scroll_entries_pending_ = true;
  // Down onto "Load more" loads more, so going down the list goes on into
  // the next page by itself. (Not up onto it, round from the top.)
  if (delta > 0 && !was_on_more && OnMoreRow())
    LoadMore();
}

bool App::HasMore() const {
  return !path_.empty() && !path_.back().next.empty() && path_.back().error.empty() &&
         !OnSourcesList();
}

bool App::OnMoreRow() const {
  return HasMore() && sel_entry_ >= (int)path_.back().entries.size();
}

void App::UpdateMoreRow() {
  if (!bind_has_more_ || entry_rows_.empty() || !entry_rows_.back().more)
    return;
  const bool loading = more_request_ != 0 && more_request_ == browse_request_ && browse_pending_;
  // How much is listed so far: a long folder (or one whose server broke
  // off part-way) must not pass for one that is all there.
  const BrowseLevel* level = CurrentLevel();
  const size_t shown = level ? level->raw.size() : 0;
  const Rml::String count = shown ? " \u00b7 " + std::to_string(shown) + " shown" : "";
  const Rml::String name = (loading ? "Loading more\u2026" : "Load more") + count;
  if (entry_rows_.back().name != name) {
    entry_rows_.back().name = name;
    entry_rows_dirty_ = true;
  }
}

void App::LoadMore() {
  BrowseLevel* level = CurrentLevel();
  if (!level || !HasMore() || !current_source_)
    return;
  if (more_request_ != 0 && more_request_ == browse_request_ && browse_pending_)
    return; // already on its way
  level->selection = sel_entry_;

  const BrowseTicket ticket = NewBrowseRequest();
  const uint32_t request = ticket.id;
  more_request_ = request;
  const browse::SourcePtr source = current_source_;
  const size_t depth = path_.size();
  const std::string id = level->id, cursor = level->next;
  const std::string query = level->query, folder = level->folder;
  UpdateMoreRow();

  PostTask(Lane::Browse, [this, ticket, request, source, depth, id, cursor, query, folder] {
    browse::Listing result;
    std::string next, error;
    {
      net::CancelScope scope(ticket.cancel);
      if (!net::Cancelled()) { // given up on while it waited its turn
        if (query.empty())
          source->BrowsePage(id, cursor, result, next, error);
        else if (!source->SearchPage(folder, query, cursor, result, next, error) &&
                 error.empty())
          error = "the search failed";
      }
    }

    Reply([this, request, depth, id, cursor, result = std::move(result), next,
           error]() mutable {
      if (request != browse_request_)
        return; // superseded while it was in flight
      BrowseArrived();
      more_request_ = 0;
      // Still the folder it was asked for, as it was then.
      if (path_.size() != depth || path_.back().id != id || path_.back().next != cursor) {
        UpdateMoreRow();
        return;
      }
      BrowseLevel& here = path_.back();
      if (!error.empty()) {
        // What there is stays, and "Load more" tries again.
        more_seek_id_.clear();
        ShowToast(error, icon::kWarning);
        UpdateMoreRow();
        return;
      }

      // Where the cursor goes: from "Load more", it stays where that row
      // was, which in the folder's own order is the first of the new
      // entries; sorted any other way, the new entries join the rest all
      // through the list, and following the first of them would throw the
      // cursor back up (paging down the scroll bar, a jump the wrong way).
      // Otherwise it stays on the entry it is on.
      const bool was_on_more = sel_entry_ >= (int)here.entries.size();
      const int more_row = (int)here.entries.size();
      std::string keep;
      if (!was_on_more && sel_entry_ >= 0)
        keep = here.entries[sel_entry_].id;

      // A page that overlaps the one before (a listing that shifted while
      // it was paged through) adds only what is new.
      std::unordered_set<std::string> seen;
      for (const browse::Entry& e : here.raw)
        seen.insert(e.id);
      size_t added = 0;
      for (browse::Entry& e : result) {
        if (!seen.insert(e.id).second)
          continue;
        here.raw.push_back(std::move(e));
        added++;
      }
      // A source that keeps handing back the same page has no more.
      here.next = added == 0 && next == cursor ? std::string() : next;
      NoteSourceArt(current_source_, here.raw);

      here.selection = -1;
      SortLevel(here);
      // (Nothing new to go to, or all of it filtered out: "Load more"
      // again, or the last entry when that has gone.)
      here.selection = was_on_more ? more_row : 0;
      for (size_t i = 0; i < here.entries.size() && !keep.empty(); i++) {
        if (here.entries[i].id == keep) {
          here.selection = (int)i;
          break;
        }
      }
      if (here.next.empty())
        here.selection = std::min(here.selection, std::max(0, (int)here.entries.size() - 1));
      // Looking for where the folder was left: on it once it is here; the
      // next page if not, while there is one and pages to go.
      bool seek_on = false;
      if (!more_seek_id_.empty()) {
        for (size_t i = 0; i < here.entries.size(); i++) {
          if (here.entries[i].id == more_seek_id_) {
            here.selection = (int)i;
            more_seek_id_.clear();
            break;
          }
        }
        seek_on = !more_seek_id_.empty() && !here.next.empty() && --more_seek_left_ > 0;
        if (!seek_on)
          more_seek_id_.clear();
      }
      sel_entry_ = here.selection;
      RebuildEntryRows();
      RebuildDetail();
      scroll_entries_pending_ = true;
      if (seek_on)
        LoadMore();
      else if (added == 0 && here.next.empty())
        ShowToast("That was all", icon::kMore);
    });
  });
}

void App::ActivateSelection() {
  const browse::Entry* e = SelectedEntry();
  if (!e && OnMoreRow()) {
    LoadMore();
    return;
  }
  if (!e) {
    // Nothing listed because listing failed: select tries again, after
    // asking for a sign-in where that is what it failed for.
    if (SmbSignInWanted())
      PromptSmbSignIn(current_source_, [this] { RefreshContainer(); });
    else if (const BrowseLevel* level = CurrentLevel(); level && !level->error.empty())
      RefreshContainer();
    return;
  }
  if (const ListedSource* listed = ListedSourceOf(*e)) {
    // A source: opened as itself, where it was left (see OpenSource).
    path_.front().selection = sel_entry_;
    const ListedSource open = *listed; // the list may be made again
    sources_list_key_ = open.key;
    OpenKnownSource(open.key, open.name);
    return;
  }
  if (e->IsFolder())
    EnterContainer(*e);
  else
    PlayEntry(*e);
}

void App::HandleKeyBrowse(Rml::Event& event, int key) {
  if (bind_browse_tabs_ && OnTabPage()) {
    HandleKeySourcesTabs(event, key);
    return;
  }
  const bool grid = view_mode_ == ViewMode::Grid;
  // The scroll bar in focus: up / down page (or go by initial, sorted by
  // name); left, select or back return to the list; anything else returns
  // to it and does what it does there.
  if (bind_list_scroll_) {
    switch (key) {
    case Rml::Input::KI_UP:
    case Rml::Input::KI_DOWN: {
      const int direction = key == Rml::Input::KI_UP ? -1 : +1;
      MoveSelection(direction * (grid ? 3 * kGridColumns : kPageRows));
      event.StopPropagation();
      return;
    }
    case Rml::Input::KI_RIGHT:
      event.StopPropagation();
      return;
    case Rml::Input::KI_LEFT:
    case Rml::Input::KI_RETURN:
    case Rml::Input::KI_NUMPADENTER:
    case Rml::Input::KI_ESCAPE:
    case Rml::Input::KI_BACK:
      SetListScroll(false);
      event.StopPropagation();
      return;
    default:
      SetListScroll(false);
      break;
    }
  }
  // A tab page: up from its first row reaches the tabs over it.
  if (key == Rml::Input::KI_UP && OnTabPage() &&
      sel_entry_ < (grid ? kGridColumns : 1)) {
    SetBrowseTabs(true);
    event.StopPropagation();
    return;
  }
  // Grid: up/down move a row, staying in the column, and wrap from the
  // last row to the first (and back) like the list does; but while there
  // is more to load, down past the last row is "Load more" (the last tile).
  auto grid_row = [this](int direction) {
    const int n = entry_count_;
    if (n == 0)
      return;
    const int col = sel_entry_ % kGridColumns;
    int target = sel_entry_ + direction * kGridColumns;
    if (target >= n && OnMoreRow()) {
      MoveSelection(+1); // loads more
      return;
    }
    if (target >= n)
      target = HasMore() ? n - 1 : col;      // past the bottom: top row
    else if (target < 0) {
      target = ((n - 1) / kGridColumns) * kGridColumns + col; // bottom row
      if (target >= n)
        target = n - 1;
    }
    MoveSelection(target - sel_entry_);
  };

  switch (key) {
  case Rml::Input::KI_UP:
    if (grid) grid_row(-1); else MoveSelection(-1);
    break;
  case Rml::Input::KI_DOWN:
    if (grid) grid_row(+1); else MoveSelection(+1);
    break;
  // Left is the options menu (which comes in from the left), right the
  // scroll bar (on the right); in a grid once at the end of the row.
  case Rml::Input::KI_LEFT:
    if (grid && sel_entry_ % kGridColumns != 0) {
      MoveSelection(-1);
    } else {
      OpenMenu();
      NoteMenuFromLeft();
    }
    break;
  case Rml::Input::KI_RIGHT:
    if (grid && sel_entry_ % kGridColumns != kGridColumns - 1 &&
        sel_entry_ + 1 < entry_count_)
      MoveSelection(+1);
    else if (ListScrolls())
      SetListScroll(true);
    break;
  case Rml::Input::KI_PRIOR:
    MoveSelection(grid ? -3 * kGridColumns : -kPageRows);
    break;
  case Rml::Input::KI_NEXT:
    MoveSelection(grid ? +3 * kGridColumns : +kPageRows);
    break;
  case Rml::Input::KI_HOME:  MoveSelection(-entry_count_); break;
  case Rml::Input::KI_END:   MoveSelection(+entry_count_); break;
  case Rml::Input::KI_SPACE: CycleSortMode(+1); break;
  // Triangle: adds the item (or folder) in focus to Favorites, into the
  // folder picked, or removes it from them. (Reversing the order is in the
  // options menu.)
  case Rml::Input::KI_T:
  case Rml::Input::KI_TAB:
    if (const browse::Entry* e = SelectedEntry()) {
      if (const ListedSource* listed = ListedSourceOf(*e)) {
        if (const browse::SourcePtr source = listed->source)
          ToggleSourceFavorite(source);
        else
          ShowToast("Not found right now", icon::kWarning);
      } else {
        ToggleFavorite(*e);
      }
    }
    break;
  case gamepad::kKeyOptions: OpenMenu(); break;
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    ActivateSelection();
    break;
  case Rml::Input::KI_BACK:
  case Rml::Input::KI_ESCAPE:
    // While something is opening, back cancels that rather than the folder
    // (not the next item of what plays behind the menus).
    if (launch_request_ && !launch_behind_) {
      CancelLaunch();
    } else if (browse_pending_ && !path_.empty()) {
      // Likewise a folder that is still being opened (or listed again):
      // back gives up on that, and stays where it was asked from.
      AbandonBrowse();
      UpdateMoreRow();
    } else if (const BrowseLevel* level = CurrentLevel();
               level && !level->filter.empty()) {
      ClearFilter(); // back out of the filter before the folder
    } else {
      LeaveContainer();
    }
    break;
  default:
    return;
  }
  event.StopPropagation();
}
