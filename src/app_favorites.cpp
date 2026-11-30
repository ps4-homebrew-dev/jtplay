// SPDX-License-Identifier: GPL-3.0-or-later
//
// Adding to and moving within Favorites. Triangle removes a favorite, and
// saves anything else into a folder picked in the folder picker
// (ui/folder_picker.h). It opens where the last favorite went, on OK, so
// saving another there is one press.
#include <algorithm>

#include "app.h"
#include "app_internal.h"
#include "icons.h"

using namespace appdetail;

// Triangle, and Add to / Remove from favorites: a favorite already is
// removed; anything else is saved, into the folder the picker is left in.
void App::ToggleFavorite(const browse::Entry& entry) {
  // A folder of favorites: deleted, as removing it from them is (it asks
  // first when there is something in it).
  std::string folder;
  if (current_source_ == favorites_source_ &&
      library::FavoriteFolderFromEntryId(entry.id, folder)) {
    ConfirmDeleteFavoriteFolder(folder);
    return;
  }
  library::Ref ref;
  if (!Identify(entry, ref))
    return;
  // Under a source that is offline, the name is whatever the library knew.
  if (ref.source_name.empty())
    ref.source_name = current_source_ ? current_source_->Name() : std::string();
  if (library_.IsFavorite(ref.source_key, ref.entry.id)) {
    library_.ToggleFavorite(ref);
    SaveLibrary();
    ShowToast("Removed from favorites", icon::kStar);
    return;
  }
  PickFolderToSave(ref, DisplayName(entry));
}

void App::ToggleSourceFavorite(const browse::SourcePtr& source) {
  const library::Ref ref = SourceRef(source);
  if (library_.IsFavorite(ref.source_key, ref.entry.id)) {
    library_.ToggleFavorite(ref);
    SaveLibrary();
    ShowToast("Removed from favorites", icon::kStar);
    return;
  }
  PickFolderToSave(ref, source->Name());
}

void App::PickFolderToSave(const library::Ref& ref, const std::string& name) {
  const bool favorite = library_.IsFavorite(ref.source_key, ref.entry.id);
  const std::string current =
    favorite ? library_.FavoriteFolderOf(ref.source_key, ref.entry.id) : std::string();
  const std::vector<std::string> recent = library_.RecentFavoriteFolders();
  ui::FolderPicker::Request request;
  request.title = favorite ? "Move “" + name + "” to" : "Save “" + name + "” to favorites";
  request.start = favorite ? current : !recent.empty() ? recent.front() : std::string();
  request.current = current;
  folder_picker_.Open(library_, request, [this, ref, favorite, current](const std::string& folder) {
    if (favorite && folder == current)
      return; // where it is already
    if (favorite) {
      library_.MoveFavorite(ref.source_key, ref.entry.id, folder);
      ShowToast("Moved to " + FavoriteFolderName(folder), icon::kFavoriteFolder);
    } else {
      library_.AddFavorite(ref, folder);
      ShowToast("Saved to " + FavoriteFolderName(folder), icon::kStar);
    }
    library_.NoteFavoriteFolderUsed(folder);
    SaveLibrary();
  }, [this](const std::string& parent) { NewFolderInPicker(parent); });
}

void App::PickFolderToMove(const std::string& folder) {
  library::FavoriteFolder f;
  if (!library_.FindFavoriteFolder(folder, f))
    return;
  ui::FolderPicker::Request request;
  request.title = "Move “" + f.name + "” to";
  request.start = f.parent;
  request.current = f.parent;
  request.moving = folder;
  folder_picker_.Open(library_, request, [this, folder, from = f.parent](const std::string& to) {
    if (to == from || !library_.MoveFavoriteFolder(folder, to))
      return;
    ShowToast("Moved to " + FavoriteFolderName(to), icon::kFavoriteFolder);
    library_.NoteFavoriteFolderUsed(to);
    SaveLibrary();
  }, [this](const std::string& parent) { NewFolderInPicker(parent); });
}

// New folder, from the picker: named over it, made in the folder on screen,
// and shown there, ready for OK.
void App::NewFolderInPicker(const std::string& parent) {
  OpenTextEntry("New folder", std::string(), kFolderNameMaxLength, false,
                [this, parent](const std::string& name) {
    const std::string id = library_.AddFavoriteFolder(parent, name);
    if (id.empty())
      return;
    SaveLibrary();
    folder_picker_.ShowNewFolder(id);
  });
}

std::string App::FavoriteFolderName(const std::string& folder) const {
  library::FavoriteFolder f;
  return folder.empty() ? std::string("Favorites")
                        : library_.FindFavoriteFolder(folder, f) ? f.name : std::string();
}

// ---------------------------------------------------------------------------
// Folders of favorites (the Favorites tab)
// ---------------------------------------------------------------------------

bool App::SavedSearchRef(library::Ref& ref) const {
  const BrowseLevel* level = path_.empty() ? nullptr : &path_.back();
  if (!level || level->query.empty() || !current_source_)
    return false;
  std::string key = current_source_->Key(), folder = level->folder;
  if (current_source_ == favorites_source_) {
    // Searched from below a favorite: against the source it is from.
    std::string inner, query;
    if (!library::DecodeId(level->folder, key, inner))
      return false;
    folder = library::ParseSavedSearchId(inner, folder, query) ? folder : inner;
  } else if (current_source_ == sources_source_ || current_source_ == continue_source_) {
    return false;
  }
  const browse::SourcePtr source = registry_.Find(key);
  if (!source)
    return false;
  // Where it was searched from, by the name it has on screen.
  std::string scope = source->Name();
  for (const BrowseLevel& l : path_)
    if (l.id == level->folder && &l != level && !l.id.empty() && l.id != source->RootId())
      scope = l.name;
  ref = library::Ref();
  ref.source_key = key;
  ref.source_name = source->Name();
  ref.entry.id = library::SavedSearchId(folder, level->query);
  ref.entry.type = browse::Entry::Type::Folder;
  ref.entry.name = level->query;
  ref.entry.description = "Search in " + scope;
  return true;
}

bool App::InFavoritesTree() const {
  if (view_ != View::Browse || current_source_ != favorites_source_ || path_.empty())
    return false;
  const BrowseLevel& level = path_.back();
  std::string folder;
  return level.query.empty() && level.error.empty() &&
         (level.id.empty() || library::FavoriteFolderFromEntryId(level.id, folder));
}

std::string App::CurrentFavoritesFolder() const {
  std::string folder;
  if (InFavoritesTree())
    library::FavoriteFolderFromEntryId(path_.back().id, folder);
  return folder;
}

void App::RefreshFavoritesLevel(const std::string& select) {
  if (!InFavoritesTree())
    return;
  // Listed here and now: it is the library, and quick.
  browse::Listing listing;
  std::string error;
  while (!favorites_source_->Browse(path_.back().id, listing, error)) {
    // Deleted (from inside it, or one above it): the one above it, then.
    if (path_.size() <= 1)
      return;
    path_.pop_back();
    listing.clear();
  }
  BrowseLevel& level = *CurrentLevel();
  // The same as listed (the library changed elsewhere: progress, every few
  // seconds while something plays): the rows say so, and nothing moves.
  auto same = [&listing](const browse::Listing& was) {
    if (was.size() != listing.size())
      return false;
    for (size_t i = 0; i < was.size(); i++)
      if (was[i].id != listing[i].id || was[i].name != listing[i].name ||
          was[i].description != listing[i].description || was[i].image != listing[i].image)
        return false;
    return true;
  };
  // (A folder renamed is named anew in the path, too.)
  std::string folder;
  library::FavoriteFolder f;
  if (library::FavoriteFolderFromEntryId(level.id, folder) &&
      library_.FindFavoriteFolder(folder, f) && level.name != f.name) {
    level.name = f.name;
    RebuildCrumb();
  }
  if (select.empty() && same(level.raw)) {
    RebuildEntryRows();
    RebuildDetail();
    scroll_entries_pending_ = true;
    return;
  }
  std::string keep = select;
  if (keep.empty())
    if (const browse::Entry* e = SelectedEntry())
      keep = e->id;
  const int was = sel_entry_;
  level.raw = std::move(listing);
  level.selection = -1;
  SortLevel(level);
  level.selection = std::clamp(was, 0, std::max(0, (int)level.entries.size() - 1));
  for (size_t i = 0; i < level.entries.size() && !keep.empty(); i++) {
    if (level.entries[i].id == keep) {
      level.selection = (int)i;
      break;
    }
  }
  sel_entry_ = level.selection;
  RebuildEntryRows();
  RebuildCrumb();
  RebuildDetail();
  scroll_entries_pending_ = true;
}

void App::NewFavoritesFolder() {
  const std::string parent = CurrentFavoritesFolder();
  OpenTextEntry("New folder", std::string(), kFolderNameMaxLength, false,
                [this, parent](const std::string& name) {
    const std::string id = library_.AddFavoriteFolder(parent, name);
    if (id.empty())
      return;
    SaveLibrary();
    if (CurrentFavoritesFolder() == parent)
      RefreshFavoritesLevel(library::FavoriteFolderEntryId(id));
  });
}

void App::AddFavoriteFolderActions(const browse::Entry& entry,
                                   const std::function<void()>& before_delete) {
  std::string folder;
  library::FavoriteFolder f;
  if (!library::FavoriteFolderFromEntryId(entry.id, folder) ||
      !library_.FindFavoriteFolder(folder, f))
    return;
  menu_.Add({"Move\u2026", nullptr, [this, f](int) { PickFolderToMove(f.id); }});
  menu_.Add({"Rename\u2026", nullptr, [this, f](int) {
    OpenTextEntry("Rename folder", f.name, kFolderNameMaxLength, false,
                  [this, f](const std::string& name) {
      if (library_.RenameFavoriteFolder(f.id, name))
        SaveLibrary();
    });
  }});
  if (before_delete)
    before_delete();
  menu_.Add({"Delete", nullptr,
               [this, id = f.id](int) { ConfirmDeleteFavoriteFolder(id); }});
}

void App::ConfirmDeleteFavoriteFolder(const std::string& folder) {
  library::FavoriteFolder f;
  if (!library_.FindFavoriteFolder(folder, f))
    return;
  size_t favorites = 0, folders = 0;
  library_.FavoriteFolderContents(folder, favorites, folders);
  auto remove = [this, f] {
    library_.DeleteFavoriteFolder(f.id);
    SaveLibrary();
    ShowToast("Deleted \u201c" + f.name + "\u201d", icon::kFavoriteFolder);
  };
  if (favorites == 0 && folders == 0) {
    remove();
    return;
  }
  // What goes with it, in words: "3 favorites and 1 folder".
  auto count = [](size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
  };
  std::string what;
  if (favorites > 0)
    what = count(favorites, "favorite", "favorites");
  if (folders > 0)
    what += (what.empty() ? "" : " and ") + count(folders, "folder", "folders");
  menu_.Start("Delete \u201c" + f.name + "\u201d?");
  menu_.Add({"Delete", nullptr, [remove](int) { remove(); }});
  menu_.Add({"Cancel", nullptr, [](int) {}});
  // On Cancel: a stray press of select changes nothing.
  menu_.ShowDialog(1, "The " + what + " in it will be removed from your favorites too.");
}
