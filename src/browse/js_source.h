// SPDX-License-Identifier: GPL-3.0-or-later
//
// browse::Source / browse::Provider backed by JavaScript plugins (see
// js_plugin.h for the scripts' side of it, docs/plugins.md for authors).
#ifndef BROWSE_JS_SOURCE_H
#define BROWSE_JS_SOURCE_H

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <quickjs.h>

#include "browse/js_plugin.h"
#include "browse/source.h"

namespace browse {

// One source object out of a plugin's discover().
class JsSource : public Source {
public:
  // Takes ownership of 'source' (a reference to the source object).
  JsSource(JsPluginPtr plugin, JSValue source, std::string name, std::string id,
           std::string detail, std::string icon, std::string image, std::string root,
           bool can_search);
  ~JsSource() override;

  const std::string& Name() const override { return name_; }
  const std::string& Detail() const override { return detail_; }
  const char* Icon() const override { return icon_.c_str(); }
  const std::string& Image() const override { return image_; }
  std::string RootId() const override { return root_; }
  std::string Key() const override;
  std::vector<std::string> FormerKeys() const override;

  bool Browse(const std::string& id, Listing& out, std::string& error) override;
  // browse(id, next): a script listing in pages returns { entries: [...], next:
  // cursor } and is called again with the cursor (the first call has no second
  // argument).
  bool BrowsePage(const std::string& id, const std::string& cursor, Listing& out,
                  std::string& next, std::string& error) override;

  // When the script has search(query, folderId), returning entries like
  // browse(). Looked up once when the source is made, so this never enters the
  // script.
  bool CanSearch(const std::string&) const override { return can_search_; }
  bool Search(const std::string& folder_id, const std::string& query, Listing& out,
              std::string& error) override;
  // search(query, folderId, next), in pages as browse() is.
  bool SearchPage(const std::string& folder_id, const std::string& query,
                  const std::string& cursor, Listing& out, std::string& next,
                  std::string& error) override;

  // Calls the script's resolve(id, entry) if it has one, so a plugin with
  // signed URIs can mint a fresh one per playback, with headers and subtitles.
  // Otherwise Source::Resolve().
  bool Resolve(const Entry& entry, Playable& out, std::string& error) override;

private:
  JsPluginPtr plugin_;
  JSValue source_;
  std::string name_;
  std::string id_; // the source's "id", else its name: part of Key()
  std::string detail_;
  std::string icon_;
  std::string image_;
  std::string root_;
  bool can_search_;
};

// The plugin id in a plugin source's key ("js:<plugin id>/<source id>");
// "" for the key of another kind of source.
std::string PluginIdOfKey(const std::string& key);

// Every plugin script in the plugin directories, as one provider.
//
// Discover() first syncs the loaded scripts with the disk: new files are
// loaded, changed ones reloaded, deleted ones dropped, so plugins can be edited
// while the app runs. An unchanged script keeps its runtime and its caches. A
// script that fails to load doesn't hold up the others: its message goes into
// 'error'.
//
// A 'settings.ini' in a plugin directory sets plugin settings, one
// "<plugin>.<key>=<value>" per line (e.g. a sign-in token put there over FTP
// rather than typed with a controller). Read with the scripts when new or
// changed; its values replace the current ones.
class JsProvider : public Provider {
public:
  // 'dirs' are searched in order; a later directory's file replaces an earlier
  // one's (a user's copy overrides the bundled one).
  JsProvider(std::vector<std::string> dirs, std::shared_ptr<const JsEnvironment> env);

  // Errors name their plugin; "" means no prefix.
  const char* Name() const override { return ""; }
  bool Discover(std::vector<SourcePtr>& out, std::string& error) override;

  // Any thread: the plugins as of the last Discover(), by name.
  std::vector<JsPluginPtr> Plugins() const;

private:
  struct Loaded {
    std::string path;
    int64_t mtime = 0;
    int64_t size = 0;
    JsPluginPtr plugin;
  };
  void Reload();
  void ReadSettingsFile(const std::string& path);

  std::vector<std::string> dirs_;
  std::shared_ptr<const JsEnvironment> env_;
  mutable std::mutex mutex_; // guards loaded_
  std::vector<Loaded> loaded_;
  // Settings files as last read: path -> (mtime, size). Discovery lane only.
  std::map<std::string, std::pair<int64_t, int64_t>> settings_files_;
};

// The sources of one plugin, as its discover() describes them. False with
// 'error' when loading or discover() failed.
bool DiscoverJsSources(const JsPluginPtr& plugin, std::vector<SourcePtr>& out,
                       std::string& error);

} // namespace browse

#endif
