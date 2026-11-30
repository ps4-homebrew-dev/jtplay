// SPDX-License-Identifier: GPL-3.0-or-later
//
// Filter (narrows the list on screen) and search (asks the source).
#include <algorithm>

#include <RmlUi/Core/Elements/ElementFormControl.h>

#include "app.h"
#include "app_internal.h"
#include "browse/js_source.h"
#include "gamepad.h"
#include "icons.h"
#include "ui/text.h"

using namespace appdetail;

// ---------------------------------------------------------------------------
// Filter
// ---------------------------------------------------------------------------

namespace {

// What was typed into a field: without the newline a Return also arrives as
// (see RmlUi_Platform_SDL.cpp), and without spaces at either end.

} // namespace

void App::OpenFilter() {
  if (view_ != View::Browse || path_.empty() || FullscreenPlayback() || photos_.IsOpen())
    return;
  CancelForegroundLaunch(); // the list is about to change under it
  // The bar is only hidden between uses (data-if), so the field still holds
  // whatever it held last: put this folder's filter back in, to be edited.
  if (Rml::Element* input = document_->GetElementById("filter-input"))
    static_cast<Rml::ElementFormControl*>(input)->SetValue(path_.back().filter);
  filter_focus_pending_ = true;
  Set("filter_open", bind_filter_open_, true);
}

void App::CloseFilter() {
  filter_focus_pending_ = false;
  // Losing the focus is what takes the system keyboard down again.
  if (Rml::Element* input = document_->GetElementById("filter-input"))
    input->Blur();
  Set("filter_open", bind_filter_open_, false);
}

void App::ClearFilter() {
  if (Rml::Element* input = document_->GetElementById("filter-input"))
    static_cast<Rml::ElementFormControl*>(input)->SetValue("");
  ApplyFilter(std::string());
}

// Narrows (or widens) the list on screen to 'text', keeping the selection on
// the same entry when it is still there.
void App::ApplyFilter(const std::string& text) {
  BrowseLevel* level = CurrentLevel();
  if (!level || level->filter == text)
    return;
  CancelForegroundLaunch(); // the entry it was started from may be about to go
  level->selection = sel_entry_;
  level->filter = text;
  SortLevel(*level);
  sel_entry_ = level->selection;
  RebuildEntryRows();
  RebuildDetail();
  scroll_entries_pending_ = true;
}

std::string App::FilterFieldText() const {
  Rml::Element* element = document_ ? document_->GetElementById("filter-input") : nullptr;
  if (!element)
    return {};
  // The field is an <input>, which is a form control.
  return ui::Trimmed(static_cast<Rml::ElementFormControl*>(element)->GetValue());
}

void App::HandleKeyFilter(Rml::Event& event, int key) {
  switch (key) {
  case Rml::Input::KI_RETURN:
  case Rml::Input::KI_NUMPADENTER:
    event.StopPropagation();
    if (FilterFieldText().empty()) {
      // Nothing typed, or the system keyboard was dismissed: ask for it again.
      if (Rml::Element* input = document_->GetElementById("filter-input")) {
        input->Blur();
        input->Focus();
      }
    } else {
      CloseFilter(); // the list stays narrowed
    }
    return;
  case Rml::Input::KI_ESCAPE:
    event.StopPropagation();
    ClearFilter();
    CloseFilter();
    return;
  case Rml::Input::KI_BACK:
    // Backspace belongs to the field. With nothing in it, back (a
    // controller's circle button too) closes the bar.
    if (FilterFieldText().empty()) {
      event.StopPropagation();
      CloseFilter();
    }
    return;
  // The list stays in reach while typing; left, right, home and end are
  // the field's.
  case Rml::Input::KI_UP:
    event.StopPropagation();
    MoveSelection(view_mode_ == ViewMode::Grid ? -kGridColumns : -1);
    return;
  case Rml::Input::KI_DOWN:
    event.StopPropagation();
    MoveSelection(view_mode_ == ViewMode::Grid ? +kGridColumns : +1);
    return;
  case Rml::Input::KI_PRIOR:
    event.StopPropagation();
    MoveSelection(-kPageRows);
    return;
  case Rml::Input::KI_NEXT:
    event.StopPropagation();
    MoveSelection(+kPageRows);
    return;
  default:
    if (HandleTransportKey(key))
      event.StopPropagation();
    return; // typing and moving the caret: the field's business
  }
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

size_t App::SearchScope() const {
  if (path_.empty())
    return 0;
  const size_t top = path_.size() - 1;
  return (top > 0 && !path_[top].query.empty()) ? top - 1 : top;
}

void App::OpenSearch() {
  if (view_ != View::Browse || !current_source_ || path_.empty() ||
      FullscreenPlayback() || photos_.IsOpen())
    return;
  if (!current_source_->CanSearch(path_[SearchScope()].id)) {
    const std::string hint = current_source_->SearchHint(path_[SearchScope()].id);
    ShowToast(hint.empty() ? "This source cannot search" : hint, icon::kSearch);
    return;
  }
  // "Search Podcasts"; under Favorites it is the favorite's own source that
  // is asked, whose name is not at hand. A folder of favorites (or the
  // top of them) is searched as what is in it: "Search Movies".
  const bool library = LibraryView(current_source_);
  const bool everything = current_source_ == sources_source_ && SearchScope() == 0;
  const BrowseLevel& from = path_[SearchScope()];
  std::string fav_folder;
  const bool favorites = current_source_ == favorites_source_ &&
    (from.id.empty() || library::FavoriteFolderFromEntryId(from.id, fav_folder));
  const std::string title = everything ? std::string("Search all sources")
                            : favorites ? "Search " + from.name
                            : library   ? std::string("Search")
                                        : "Search " + current_source_->Name();
  text_.Open(title, std::string(), kSearchMaxLength, false,
             [this](const std::string& query) { RequestSearch(query); });
}

void App::OpenTextEntry(const std::string& title, const std::string& initial,
                        size_t max_length, bool secret,
                        std::function<void(const std::string&)> done) {
  text_.Open(title, initial, max_length, secret, std::move(done));
}

// Asks the source's backend for 'query' (Source::Search, from the folder on
// screen). The hits become a level of their own above the folder, or replace
// the one on top when that is a list of hits, so back always returns to the
// folder.
void App::RequestSearch(const std::string& query) {
  if (!current_source_ || path_.empty())
    return;
  more_seek_id_.clear();
  CancelForegroundLaunch();

  const size_t scope = SearchScope();
  const bool replace = scope + 1 < path_.size();
  if (!replace)
    path_[scope].selection = sel_entry_; // where back returns to
  const std::string folder = path_[scope].id;

  const BrowseTicket ticket = NewBrowseRequest();
  const uint32_t request = ticket.id;
  const browse::SourcePtr source = current_source_;

  PostTask(Lane::Browse, [this, ticket, request, source, folder, query, scope, replace] {
    browse::Listing result;
    std::string next, error;
    {
      net::CancelScope cancel(ticket.cancel);
      if (!net::Cancelled() &&
          !source->SearchPage(folder, query, std::string(), result, next, error) &&
          error.empty())
        error = "the search failed";
    }

    Reply([this, request, folder, query, scope, replace,
           result = std::move(result), next, error]() mutable {
      if (request != browse_request_ || scope >= path_.size())
        return; // superseded while it was in flight
      BrowseArrived();
      if (!error.empty()) {
        ShowToast(error, icon::kWarning);
        return;
      }
      if (result.empty()) {
        ShowToast("Nothing found for \"" + query + "\"", icon::kSearch);
        return;
      }

      if (replace)
        path_.pop_back();
      BrowseLevel level;
      // Never the id of a folder: the play order and the like are keyed on it.
      level.id = "search:" + folder + "\n" + query;
      level.name = "Search: " + query;
      level.query = query;
      level.folder = folder;
      level.raw = std::move(result);
      SortLevel(level);
      level.next = next;
      sel_entry_ = level.selection;
      path_.push_back(std::move(level));

      RebuildEntryRows();
      RebuildCrumb();
      RebuildDetail();
      scroll_entries_pending_ = true;
    });
  });
}
