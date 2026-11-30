// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's side of the photo viewer (ui::PhotoViewer): which pictures it
// opens on, what happens around it, and its options menu.
#include "app.h"
#include "app_internal.h"

using namespace appdetail;

browse::Listing App::FolderPhotos(const browse::Entry& entry, int& index) const {
  browse::Listing photos;
  index = 0;
  if (view_ == View::Browse && !path_.empty()) {
    for (const browse::Entry& e : path_.back().entries) {
      if (!e.IsImage())
        continue;
      if (e.id == entry.id)
        index = (int)photos.size();
      photos.push_back(e);
    }
  }
  if (photos.empty())
    photos.push_back(entry);
  return photos;
}

void App::OpenPhotos(const browse::Listing& photos, int index, bool slideshow) {
  if (photos.empty())
    return;
  // Pictures cover the screen: a video behind the menus would play on
  // unseen, so it stops; music plays on under the slideshow.
  if (bind_watching_ && !bind_watch_audio_)
    StopPlayback();
  else
    CancelForegroundLaunch();
  photos_.Open(photos, index, slideshow);
}

void App::OnPhotosClosed(const std::string& id) {
  if (bind_menu_open_)
    CloseMenu();
  // Back in the folder, on the picture that was showing.
  if (view_ != View::Browse || path_.empty())
    return;
  const browse::Listing& entries = path_.back().entries;
  for (size_t i = 0; i < entries.size(); i++) {
    if (entries[i].id == id) {
      sel_entry_ = (int)i;
      path_.back().selection = sel_entry_;
      model_.DirtyVariable("sel_entry");
      RebuildDetail();
      scroll_entries_pending_ = true;
      break;
    }
  }
}

void App::OpenPhotoMenu() {
  menu_items_.clear();
  ClearMenuButtons();
  menu_section_.clear();
  menu_parent_ = nullptr;
  const browse::Entry* current = photos_.Current();
  Set("menu_title", bind_menu_title_,
      current ? Rml::String(DisplayName(*current)) : Rml::String("Photos"));
  Set("menu_dialog", bind_menu_dialog_, false);

  // In the order of every menu (see App::OpenMenu): the picture on
  // screen, it in Favorites, the slideshow it is part of; closing last.
  MenuSection("Picture");
  AddMenuItem({"Rotate", nullptr, [this](int) { photos_.Rotate(); }});
  if (current) {
    const browse::Entry entry = *current;
    AddFavoriteActions(&entry);
  }
  if (photos_.Count() > 1) {
    using Viewer = ui::PhotoViewer;
    MenuSection("Slideshow");
    AddMenuItem({"Slideshow",
      [this] { return std::string(photos_.Playing() ? "Playing" : "Paused"); },
      [this](int) { photos_.SetSlideshow(!photos_.Playing()); }});
    AddMenuItem({"Seconds per picture",
      [this] { return std::to_string(photos_.settings().interval) + " s"; },
      [this](int d) { photos_.StepInterval(d); SaveSettings(); }});
    AddMenuItem({"Transition",
      [this] { return std::string(Viewer::EffectName(photos_.settings().effect)); },
      [this](int d) { photos_.StepEffect(d); SaveSettings(); }});
    AddMenuItem({"Shuffle",
      [this] { return std::string(photos_.settings().shuffle ? "On" : "Off"); },
      [this](int) {
        photos_.settings().shuffle = !photos_.settings().shuffle;
        SaveSettings();
      }});
  }
  MenuSection("Photos");
  AddMenuItem({"Close", nullptr, [this](int) { photos_.Close(); }});
  ShowMenu();
}
