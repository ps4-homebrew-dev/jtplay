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
