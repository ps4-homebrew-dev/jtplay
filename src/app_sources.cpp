// SPDX-License-Identifier: GPL-3.0-or-later
//
// Finding sources (discovery) and the list of them under the Sources tab.
#include <algorithm>
#include "app.h"
#include "app_internal.h"
#include "browse/dlna_source.h"
#include "browse/js_source.h"
#include "gamepad.h"
#include "icons.h"

using namespace appdetail;

// ---------------------------------------------------------------------------
// Discovery
// ---------------------------------------------------------------------------


void App::StartDiscovery(browse::Source::Group group,
                         std::function<void()> done) {
  GroupScan& scan = scans_[(int)group];
  if (done)
    scan.waiting.push_back(std::move(done));
  if (scan.running)
    return;
  scan.running = true;

  // The providers stay put for the app's lifetime, so the worker can take
  // plain pointers to the ones it needs.
  std::vector<browse::Provider*> providers;
  for (const std::unique_ptr<browse::Provider>& p : providers_)
    if (p->SourceGroup() == group)
      providers.push_back(p.get());

  PostTask(Lane::Discovery, [this, group, providers] {
    std::vector<browse::SourcePtr> sources;
    std::string errors;
    for (browse::Provider* p : providers) {
      std::string error;
      if (!p->Discover(sources, error) && !error.empty()) {
        if (!errors.empty())
          errors += "; ";
        errors += *p->Name() ? std::string(p->Name()) + ": " + error : error;
      }
    }

    // What was kept under another key of a source found now goes over to
    // it: a key made the way it was once, or a drive's in another port.
    // Here, as it may look at the disk.
    for (const browse::SourcePtr& s : sources)
      for (const std::string& former : s->FormerKeys())
        library_.RenameSource(former, s->Key());
    for (const library::KnownSource& known : library_.KnownSources()) {
      if (browse::GroupOfKey(known.key) != group)
        continue;
      const bool found = std::any_of(sources.begin(), sources.end(),
        [&](const browse::SourcePtr& s) { return s->Key() == known.key; });
      if (found)
        continue;
      const std::vector<std::string> ids = library_.SampleIds(known.key, 8);
      for (const browse::SourcePtr& s : sources) {
        if (!s->Adopts(known.key, ids))
          continue;
        const std::string old_key = known.key;
        library_.RenameSource(old_key, s->Key(), [s, old_key](const std::string& id) {
          return s->AdoptedId(old_key, id);
        });
        break;
      }
    }

    Reply([this, group, sources = std::move(sources), errors]() mutable {
      // This group's sources make way for what was found now.
      discovered_.erase(std::remove_if(discovered_.begin(), discovered_.end(),
        [group](const browse::SourcePtr& s) { return s->SourceGroup() == group; }),
        discovered_.end());
      for (browse::SourcePtr& s : sources)
        if (s->SourceGroup() == group)
          discovered_.push_back(std::move(s));
      registry_.Set(discovered_);

      // Remembered, for the list of sources the next time round (and the
      // name a library item's source goes by while it is not found).
      for (const browse::SourcePtr& s : discovered_) {
        if (s->SourceGroup() != group)
          continue;
        library::KnownSource known;
        known.key = s->Key();
        known.name = s->Name();
        known.detail = s->Detail();
        known.icon = s->Icon();
        known.logo = s->Image();
        library_.RememberSource(known);
      }
      SaveLibrary();

      // The plugins may have been loaded (or loaded afresh) by this: what
      // they want on the Settings page is known only now.
      if (group == browse::Source::Group::Plugin) {
        settings_.Reload();
        // A plugins' settings.ini may have brought new values.
        if (plugin_settings_->Revision() != saved_plugin_settings_) {
          saved_plugin_settings_ = plugin_settings_->Revision();
          SaveSettings();
        }
      }

      GroupScan& finished = scans_[(int)group];
      finished.errors = errors;
      finished.scanned = true;
      finished.running = false;
      std::vector<std::function<void()>> waiting;
      waiting.swap(finished.waiting);

      // (The cards say where they are from once their source is found.)
      if (view_ == View::Home)
        RebuildHome(); // keeps the focus where it was
      else if (OnSourcesList()) {
        RefreshSourcesList();
        if (!errors.empty())
          ShowToast(errors, icon::kWarning);
      }
      for (const std::function<void()>& then : waiting)
        then();
    });
  }, false); // not busy in itself: see DiscoveryShown()
}

// Sources are looked for at start, behind whatever is on screen: that is
// only worth the busy dots where it is waited on, the list of sources (a
// network server takes seconds to answer), or something that is to open
// once its source is found.
bool App::DiscoveryShown() const {
  for (const GroupScan& scan : scans_)
    if (scan.running && (OnSourcesList() || !scan.waiting.empty()))
      return true;
  return false;
}

bool App::SourceKnown(const std::string& key) const {
  return registry_.Find(key) != nullptr;
}

// Local drives and plugins come first: both are found at once (a plugin's
// discover() only describes its sources). Network servers take seconds of
// listening for answers, and share the lane: queued first, they would hold
// the others up.
void App::SearchAllSources() {
  for (Group group : kGroups)
    StartDiscovery(group);
}

void App::OpenKnownSource(const std::string& key, const std::string& name) {
  if (const browse::SourcePtr source = registry_.Find(key)) {
    OpenSource(source);
    return;
  }
  // Not found (yet): looked for, and opened when it is, unless the user
  // has moved on meanwhile.
  const Group group = browse::GroupOfKey(key);
  ShowToast("Looking for " + name + "...", GroupIcon(group));
  StartDiscovery(group, [this, key, name] {
    if (!OnSourcesList() || FullscreenPlayback() || menu_.IsOpen())
      return;
    if (const browse::SourcePtr source = registry_.Find(key))
      OpenSource(source);
    else
      ShowToast(name + " is not available right now", icon::kWarning);
  });
}

// ---------------------------------------------------------------------------
// The list of sources
// ---------------------------------------------------------------------------

// Every source remembered, most used first, as folders: one that is found
// under its root's id as a favorite of it would have (so it shows as one,
// and its preview is what is in it); one that is not under a stand-in.
browse::Listing App::SourcesListing() {
  listed_sources_.clear();
  browse::Listing out;
  for (const library::KnownSource& known : library_.KnownSources()) {
    const browse::SourcePtr s = registry_.Find(known.key);
    const GroupScan& scan = scans_[(int)browse::GroupOfKey(known.key)];
    browse::Entry e;
    e.type = browse::Entry::Type::Folder;
    e.id = s ? library::EncodeId(known.key, s->RootId()) : "source:" + known.key;
    e.name = s ? s->Name() : known.name;
    e.description = s ? s->Detail()
      : scan.scanned && !scan.running ? std::string("Not found right now") : known.detail;
    // Its own picture (as it said the last time it was found, until it is
    // found again), else what was seen in it.
    const std::string logo = s ? s->Image() : known.logo;
    e.image = !logo.empty() ? logo : known.image;
    ListedSource listed;
    listed.logo = !logo.empty();
    listed.key = known.key;
    listed.name = e.name;
    listed.icon = s ? s->Icon() : !known.icon.empty() ? known.icon : icon::kFolder;
    listed.source = s;
    listed_sources_[e.id] = std::move(listed);
    out.push_back(std::move(e));
  }
  return out;
}

const App::ListedSource* App::ListedSourceOf(const browse::Entry& e) const {
  if (!OnSourcesList())
    return nullptr;
  const auto it = listed_sources_.find(e.id);
  return it == listed_sources_.end() ? nullptr : &it->second;
}

bool App::ShowsLogo(const browse::Entry& e) const {
  if (const ListedSource* listed = ListedSourceOf(e))
    return listed->logo;
  // A source pinned to Favorites: its logo, whole, as on the list of them.
  bool logo = false;
  const std::string art = SourceFavoriteArt(e, &logo);
  return logo && (e.image.empty() || e.image == art);
}

const char* App::EntryIcon(const browse::Entry& e) const {
  if (const ListedSource* listed = ListedSourceOf(e))
    return listed->icon.c_str();
  // A folder made for favorites, not one of a source's; a saved search.
  std::string folder;
  if (current_source_ == favorites_source_ && library::FavoriteFolderFromEntryId(e.id, folder))
    return icon::kFavoriteFolder;
  std::string key, inner, query;
  if (library::DecodeId(e.id, key, inner) && library::ParseSavedSearchId(inner, folder, query))
    return icon::kSearch;
  return IconFor(e);
}

void App::OpenSourcesList(const std::string& select_key) {
  if (FullscreenPlayback() || photos_.IsOpen())
    return;
  CancelForegroundLaunch();
  AbandonBrowse();
  RememberPlace(); // the source on screen, if any
  SaveLibrary();
  const std::string want = !select_key.empty() ? select_key : sources_list_key_;
  current_source_ = sources_source_;
  path_.clear();
  view_root_ = default_view_;
  SetBrowseTabs(false);
  // (Under its tab.)
  if (tabs_.empty())
    RebuildHome("sources");
  for (size_t i = 0; i < tabs_.size(); i++) {
    if (tabs_[i].kind == TabKind::Sources && sel_tab_ != (int)i) {
      sel_tab_ = (int)i;
      model_.DirtyVariable("sel_tab");
    }
  }
  BrowseLevel top;
  top.id = sources_source_->RootId();
  top.name = sources_source_->Name();
  top.raw = SourcesListing();
  SortLevel(top);
  for (size_t i = 0; i < top.entries.size(); i++) {
    const auto it = listed_sources_.find(top.entries[i].id);
    if (it != listed_sources_.end() && it->second.key == want) {
      top.selection = (int)i;
      break;
    }
  }
  sel_entry_ = top.selection;
  path_.push_back(std::move(top));
  view_ = View::Browse;
  Set("view", bind_view_, Rml::String("browse"));
  Set("source_name", bind_source_name_, sources_source_->Name());
  RebuildEntryRows();
  RebuildCrumb();
  RebuildDetail();
  scroll_entries_pending_ = true;
  // Nothing remembered yet (the first run): looked for now.
  if (path_.front().raw.empty())
    SearchAllSources();
}

void App::RefreshSourcesList() {
  if (!OnSourcesList())
    return;
  // On the same one, by its key: one found since is listed under another id.
  std::string key;
  if (const browse::Entry* e = SelectedEntry())
    if (const ListedSource* listed = ListedSourceOf(*e))
      key = listed->key;
  BrowseLevel& top = path_.front();
  top.raw = SourcesListing();
  top.selection = -1;
  SortLevel(top);
  for (size_t i = 0; i < top.entries.size(); i++)
    if (listed_sources_[top.entries[i].id].key == key)
      top.selection = (int)i;
  sel_entry_ = std::max(0, top.selection);
  top.selection = sel_entry_;
  RebuildEntryRows();
  RebuildDetail();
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
