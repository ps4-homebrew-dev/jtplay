// SPDX-License-Identifier: GPL-3.0-or-later
//
// How a folder is shown: sorted how, as a list or a grid, and the artwork
// of the rows on screen.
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

namespace {

// ASCII lower-casing; the bytes of other characters are left alone, so those
// match in the case they were typed in.
std::string Lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
  }
  return s;
}

// The words of a filter, lower-cased.
std::vector<std::string> FilterWords(const std::string& filter) {
  std::vector<std::string> words;
  const std::string q = Lower(filter);
  for (size_t i = 0; i < q.size();) {
    while (i < q.size() && std::isspace((unsigned char)q[i]))
      i++;
    const size_t start = i;
    while (i < q.size() && !std::isspace((unsigned char)q[i]))
      i++;
    if (i > start)
      words.push_back(q.substr(start, i - start));
  }
  return words;
}

// Whether the name or the description of 'e' holds every one of 'words'
// (no words: everything matches).
bool MatchesFilter(const browse::Entry& e, const std::vector<std::string>& words) {
  if (words.empty())
    return true;
  const std::string text = Lower(e.name + "\n" + e.description);
  for (const std::string& word : words) {
    if (text.find(word) == std::string::npos)
      return false;
  }
  return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Sorting
// ---------------------------------------------------------------------------

// Rebuilds level.entries from level.raw in the current order, keeping the
// selection on the same entry. Folders stay on top (in Favorites, the
// folders made for them above favorite folders); entries that do not
// know the sort key (no size, no date) go last in either direction, and
// ties fall back to the name.
void App::SortLevel(BrowseLevel& level) const {
  std::string selected;
  if (level.selection >= 0 && level.selection < (int)level.entries.size())
    selected = level.entries[level.selection].id;
  // On "Load more", which stays at the end.
  const bool on_more = !level.next.empty() && level.selection >= (int)level.entries.size();

  // Sort indices into raw (so Default can use the source order as its key),
  // of the entries that pass the filter.
  const std::vector<std::string> words = FilterWords(level.filter);
  std::vector<size_t> order;
  order.reserve(level.raw.size());
  for (size_t i = 0; i < level.raw.size(); i++) {
    if (MatchesFilter(level.raw[i], words))
      order.push_back(i);
  }

  const browse::Listing& raw = level.raw;
  const SortMode mode = sort_mode_;
  const bool desc = sort_desc_;
  auto key_less = [&](size_t ia, size_t ib) -> int { // -1, 0, 1
    const browse::Entry& a = raw[ia];
    const browse::Entry& b = raw[ib];
    switch (mode) {
    case SortMode::Name: return browse::NaturalCompare(a.name, b.name);
    case SortMode::Date: return a.date == b.date ? 0 : a.date < b.date ? -1 : 1;
    case SortMode::Size: return a.size == b.size ? 0 : a.size < b.size ? -1 : 1;
    default:             return ia == ib ? 0 : ia < ib ? -1 : 1;
    }
  };
  auto unknown = [mode](const browse::Entry& e) {
    return (mode == SortMode::Date && e.date <= 0) ||
           (mode == SortMode::Size && e.size < 0);
  };
  // A folder of favorites (only Favorites lists them), any other folder,
  // anything else.
  // (Their ids: see library::FavoriteFolderEntryId.)
  auto rank = [](const browse::Entry& e) {
    return e.id.compare(0, 4, "fav:") == 0 ? 0 : e.IsFolder() ? 1 : 2;
  };

  std::stable_sort(order.begin(), order.end(), [&](size_t ia, size_t ib) {
    const browse::Entry& a = raw[ia];
    const browse::Entry& b = raw[ib];
    if (rank(a) != rank(b))
      return rank(a) < rank(b);
    if (unknown(a) != unknown(b))
      return unknown(b);
    int c = key_less(ia, ib);
    if (desc)
      c = -c;
    if (c == 0 && mode != SortMode::Default && mode != SortMode::Name)
      c = browse::NaturalCompare(a.name, b.name);
    return c < 0;
  });

  level.entries.clear();
  level.entries.reserve(order.size());
  for (size_t i : order)
    level.entries.push_back(raw[i]);

  level.selection = on_more ? (int)level.entries.size() : 0;
  for (size_t i = 0; i < level.entries.size() && !selected.empty(); i++) {
    if (level.entries[i].id == selected) {
      level.selection = (int)i;
      break;
    }
  }
}

void App::SetSort(SortMode mode, bool descending) {
  if (mode == sort_mode_ && descending == sort_desc_)
    return;
  sort_mode_ = mode;
  sort_desc_ = descending;
  SaveSettings();

  if (BrowseLevel* level = CurrentLevel())
    level->selection = sel_entry_;
  for (BrowseLevel& level : path_)
    SortLevel(level);
  if (BrowseLevel* level = CurrentLevel())
    sel_entry_ = level->selection;

  RebuildEntryRows();
  RebuildDetail();
  scroll_entries_pending_ = true;
}

// Each key starts in the direction people usually want it: names A-Z,
// newest and largest first.
void App::CycleSortMode(int direction) {
  const int count = (int)SortMode::Count;
  const SortMode next =
    (SortMode)(((int)sort_mode_ + direction + count) % count);
  SetSort(next, next == SortMode::Date || next == SortMode::Size);
}

// The order in words, for the list header: neither font has arrows, and
// "Date ▼" leaves the reader to work out which end is new.
// The order in the words of what it is sorted by ("Newest first"): by
// the list's count, and as the options menu's Order.
std::string App::SortOrderLabel() const {
  switch (sort_mode_) {
  case SortMode::Name: return sort_desc_ ? "Z–A" : "A–Z";
  case SortMode::Date: return sort_desc_ ? "Newest first" : "Oldest first";
  case SortMode::Size: return sort_desc_ ? "Largest first" : "Smallest first";
  default:             return sort_desc_ ? "Reversed" : "As listed";
  }
}

std::string App::SortLabel() const {
  switch (sort_mode_) {
  case SortMode::Name: return "Name, " + SortOrderLabel();
  case SortMode::Date:
  case SortMode::Size: return SortOrderLabel();
  default:             return sort_desc_ ? "Reversed" : "Default order";
  }
}

// The right-hand column of a row, Kodi style: whatever the list is sorted
// by, so the order explains itself; otherwise duration, then size.
std::string App::EntryMeta(const browse::Entry& e) const {
  switch (sort_mode_) {
  case SortMode::Date:
    return FormatDate(e.date, false);
  case SortMode::Size:
    return FormatSize(e.size);
  default:
    if (e.IsFolder())
      return {};
    if (e.duration > 0)
      return FormatTime(e.duration * 1000000);
    return FormatSize(e.size);
  }
}

// ---------------------------------------------------------------------------
// View modes and artwork
// ---------------------------------------------------------------------------

void App::SetViewMode(ViewMode mode) {
  SetListScroll(false);
  BrowseLevel* level = CurrentLevel();
  if (!level || !current_source_)
    return;
  level->view = (int)mode;
  // Remembered for a folder, not for results of a search (nor a folder
  // that failed to list, whose id may be anything).
  if (level->query.empty() && level->error.empty()) {
    library_.SetView(current_source_->Key(), level->id, mode == ViewMode::Grid);
    SaveLibrary();
  }
  ShowViewMode(mode);
}

App::ViewMode App::LevelView(size_t index) {
  if (index >= path_.size())
    return view_root_;
  BrowseLevel& level = path_[index];
  if (level.view < 0) {
    bool grid = false;
    if (current_source_ && level.query.empty() &&
        library_.GetView(current_source_->Key(), level.id, grid))
      return (ViewMode)(level.view = (int)(grid ? ViewMode::Grid : ViewMode::List));
    const ViewMode inherited = index == 0 ? view_root_ : LevelView(index - 1);
    // Not set for this folder: as the one it is in, but a folder of
    // pictures is thumbnails. (Worked out once it is listed.)
    if (level.entries.empty())
      return inherited;
    size_t pictures = 0;
    for (const browse::Entry& e : level.entries)
      pictures += e.IsImage() ? 1 : 0;
    level.view = (int)(pictures * 10 >= level.entries.size() * 8 ? ViewMode::Grid : inherited);
  }
  return (ViewMode)level.view;
}

void App::ShowViewMode(ViewMode mode) {
  if (mode == view_mode_)
    return;
  view_mode_ = mode;
  Set("view_mode", bind_view_mode_, Rml::String(mode == ViewMode::Grid ? "grid" : "list"));
  scroll_entries_pending_ = true;
  art_scan_pending_ = true;
}

App::ViewMode App::SourcesListView() const {
  bool grid = false;
  if (library_.GetView(sources_source_->Key(), sources_source_->RootId(), grid))
    return grid ? ViewMode::Grid : ViewMode::List;
  return default_view_;
}

// Brings the rows the document has (window_rows_) in line with entry_rows_
// and the selection. Cheap when nothing moved: the window follows the
// selection only when it comes near the window's edge, and then jumps so
// that the selection is in its middle.
void App::SyncEntryWindow() {
  const int n = (int)entry_rows_.size();
  const bool grid = view_mode_ == ViewMode::Grid;
  const int unit = grid ? kGridColumns : 1;
  const int span = grid ? kWindowGridRows * kGridColumns : kWindowRows;
  const int margin = grid ? kWindowGridMargin * kGridColumns : kWindowMargin;
  const int sel = std::clamp(sel_entry_, 0, std::max(0, n - 1));

  const int last_now = std::min(n, window_first_ + span);
  const bool near_edge = (window_first_ > 0 && sel < window_first_ + margin) ||
                         (last_now < n && sel >= last_now - margin);
  if (entry_rows_dirty_ || near_edge || window_mode_ != (int)view_mode_ ||
      (int)window_rows_.size() != last_now - window_first_ || window_first_ >= std::max(n, 1)) {
    int first = 0;
    if (n > span) {
      first = (sel - span / 2) / unit * unit;
      const int last_start = (n - span + unit - 1) / unit * unit;
      first = std::clamp(first, 0, last_start);
    }
    const int last = std::min(n, first + span);
    window_first_ = first;
    window_mode_ = (int)view_mode_;
    entry_rows_dirty_ = false;
    window_rows_.assign(entry_rows_.begin() + first, entry_rows_.begin() + last);
    model_.DirtyVariable("entries");

    // What the rows outside take up. Grid rows are flex lines with a gap
    // between them, a spacer's line among them.
    auto height = [&](int rows) -> std::string {
      if (rows <= 0)
        return "0px"; // never empty: the style binding is applied even while hidden
      const float px = grid ? rows * kGridRowPitch - kGridGap : rows * kEntryRowPitch;
      return std::to_string((int)px) + "px";
    };
    const int rows_before = first / unit;
    const int rows_after = (n + unit - 1) / unit - (last + unit - 1) / unit;
    Set("spacer_top", bind_spacer_top_, Rml::String(height(rows_before)));
    Set("spacer_bottom", bind_spacer_bottom_, Rml::String(height(rows_after)));
  }
  Set("sel_window", bind_sel_window_, sel - window_first_);
}

void App::UpdateVisibleArt() {
  if (view_ == View::Browse) {
    const BrowseLevel* level = CurrentLevel();
    if (!level || item_count_ != (int)level->entries.size() ||
        entry_rows_.size() < level->entries.size())
      return;
    // What is on screen and a screenful either side, so scrolling finds
    // the next rows ready. The art thread takes the newest request first,
    // so the selection's neighbourhood always wins.
    int first, last;
    if (view_mode_ == ViewMode::Grid) {
      const int row = sel_entry_ / kGridColumns;
      first = (row - 4) * kGridColumns;
      last = (row + 5) * kGridColumns;
    } else {
      first = sel_entry_ - 16;
      last = sel_entry_ + 17;
    }
    first = std::max(0, first);
    last = std::min((int)level->entries.size(), last);
    bool changed = false;
    // Rows well away from the selection give their artwork back, so a long
    // scroll through a big library does not keep every cover it passed as
    // a texture. Coming back finds them in the cache on disk.
    const int keep = view_mode_ == ViewMode::Grid ? 4 * kGridColumns : 16;
    for (int i = 0; i < (int)entry_rows_.size(); i++) {
      if ((i < first - keep || i >= last + keep) && entry_rows_[i].art != "none") {
        entry_rows_[i].art = "none";
        changed = true;
      }
    }
    // Outwards from the selection, so it is asked for last (= fetched first).
    for (int i = last - 1; i >= first; i--) {
      EntryRow& row = entry_rows_[i];
      if (row.art != "none")
        continue;
      const std::string uri = ArtUri(level->entries[i]);
      if (uri.empty())
        continue;
      const std::string path = ImagePathFor(uri, true);
      if (!path.empty()) {
        row.art = row.logo ? LogoDecorator(path) : CoverDecorator(path);
        if (row.logo)
          if (const std::string edge = EdgeColorOf(path); !edge.empty())
            row.bg = edge;
        changed = true;
      }
    }
    if (changed)
      entry_rows_dirty_ = true;
    return;
  }

  // Home: every card of every shelf; there are only a few.
  bool changed = false;
  for (size_t s = 0; s < shelves_.size() && s < shelf_rows_.size(); s++) {
    for (size_t c = 0; c < shelves_[s].entries.size() && c < shelf_rows_[s].cards.size(); c++) {
      CardRow& card = shelf_rows_[s].cards[c];
      const std::string& uri = shelves_[s].entries[c].image;
      if (uri.empty() || card.art != "none")
        continue;
      const std::string path = ImagePathFor(uri, true);
      if (!path.empty()) {
        card.art = CoverDecorator(path);
        changed = true;
      }
    }
  }
  if (changed)
    model_.DirtyVariable("shelves");
}
