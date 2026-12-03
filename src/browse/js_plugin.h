// SPDX-License-Identifier: GPL-3.0-or-later
//
// One JavaScript plugin: a script evaluated in its own QuickJS runtime, and
// what the host gives it (described in docs/plugins.md):
//
//   console    log / info / debug / warn / error
//   http       get / post / request / json / all      (js_http.cpp)
//   storage    get / set / remove / keys: a small JSON file per plugin
//   settings   get: what the user chose on the Settings page
//   util       query, uuid, memo, text, decodeEntities, resolveUrl, ...
//   xml        parse and a few accessors
//   atob, btoa
//   jtplay     { api, version, platform }
//
// Natives are in js_plugin.cpp and js_http.cpp; the rest is JavaScript in the
// prelude (js_prelude.h), run before every plugin's script.
#ifndef BROWSE_JS_PLUGIN_H
#define BROWSE_JS_PLUGIN_H

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <quickjs.h>

#include "browse/plugin_settings.h"
#include "net/http_client.h"

namespace browse {

// The plugin interface version, as 'jtplay.api'. Additions only:
//   1  http, console; discover / browse / search / resolve
//   2  http.all and http.json, storage, settings, util, xml, atob / btoa;
//      resolve() may return headers and subtitles; functions may be async
//   3  browse() and search() may list in pages: { entries, next }
inline constexpr int kJsApiVersion = 3;

enum class JsLogLevel { Info, Warning, Error };

// What the app provides to every plugin. Shared, and not changed once
// plugins have been made with it.
struct JsEnvironment {
  // Where storage is kept, one file per plugin; "" = forgotten at exit.
  std::string data_dir;
  std::string app_version;
  std::string platform; // "ps4", "linux", ...
  std::shared_ptr<PluginSettings> settings = std::make_shared<PluginSettings>();
  // For tests: a request URL starting with 'first' goes to 'second' plus the
  // rest instead, to run a plugin against a stand-in service. The app sets
  // none.
  std::vector<std::pair<std::string, std::string>> url_rewrites;
  // console.*, and the host's own remarks about a plugin. Called from
  // whatever thread the plugin runs on. Unset: standard error.
  std::function<void(JsLogLevel, const std::string& plugin, const std::string& text)> log;
};

// One loaded plugin script: owns the QuickJS runtime and the provider object
// the script returned. Shared by the provider and its sources, so an in-flight
// browse keeps the runtime alive across a rescan.
//
// A runtime is single-threaded: whoever uses 'ctx' or 'provider', or calls a
// member marked "runtime", holds 'mutex'. Calls come from several threads, so
// each entry point also resets QuickJS' stack base (Call() does).
class JsPlugin {
public:
  JsPlugin(const std::string& path, std::shared_ptr<const JsEnvironment> env);
  ~JsPlugin();

  JsPlugin(const JsPlugin&) = delete;
  JsPlugin& operator=(const JsPlugin&) = delete;

  // "" once the script loaded and returned a well-formed provider object.
  const std::string& LoadError() const { return load_error_; }
  // Falls back to the file name.
  const std::string& ProviderName() const { return name_; }
  // The file name without ".js": names the plugin's storage and settings.
  const std::string& Id() const { return id_; }
  const std::string& Path() const { return path_; }
  // The settings the script declared. Fixed once loaded.
  const std::vector<PluginSetting>& Settings() const { return settings_; }
  const JsEnvironment& Environment() const { return *env_; }

  // Any thread: the value of a declared setting (its fallback until the
  // user has picked one; "" for one that was never declared).
  std::string SettingValue(const std::string& key) const;

  // Runtime. Calls object.function(args...) under a watchdog and the calling
  // thread's cancel token, awaiting a returned promise. On success the caller
  // frees 'result'; otherwise 'error' says why (net::kCancelledError when
  // cancelled).
  //
  // 'missing', if given, is set when there is no such function; that is not an
  // error: 'result' is undefined and the call returns true.
  bool Call(JSValue object, const char* function, int argc, JSValue* argv, JSValue& result,
            std::string& error, bool* missing = nullptr);

  // Runtime. Pushes the watchdog deadline back by 'by': blocking native calls
  // (HTTP) are not script time.
  void ExtendDeadline(std::chrono::steady_clock::duration by);

  // Runtime. The plugin's HTTP client; null if libcurl could not be set up.
  net::HttpClient* Http() const { return http_.get(); }

  // The script's own heap limit. http.json() parses up to 8 MiB, and a parsed
  // document takes several times its text: at 32 MiB, Pluto TV's whole-series
  // answers failed with "out of memory".
  static constexpr size_t kMemoryLimitBytes = 64u << 20;

  void Log(JsLogLevel level, const std::string& text) const;

  // Any thread, no lock: lets go of a reference into the runtime. Only queued
  // here and freed on the next entry, so dropping a source on the main thread
  // never waits for a busy script.
  void Release(JSValue value);

  std::mutex mutex;         // serializes all runtime access

  // Any thread: takes 'mutex', waiting only as long as the calling thread's
  // cancel token allows (unowned if cancelled), so a play pressed while the
  // plugin lists a slow folder can be backed out of.
  std::unique_lock<std::mutex> Enter();

  // Wall-clock limit for a whole call, HTTP included. The watchdog
  // (kCallTimeoutMs) counts only script time, so without this a script fetching
  // page after page could hold the runtime indefinitely.
  static constexpr int kCallWallMs = 60000;
  // Runtime. What is left of that for the current call, in ms (at least 1); 0
  // when no call runs.
  long WallRemainingMs() const;
  JSRuntime* rt = nullptr;
  JSContext* ctx = nullptr; // null if the runtime could not be created
  JSValue provider;         // provider object; JS_UNDEFINED if none

  // Natives (js_plugin.cpp) reach these through JS_GetContextOpaque().
  std::string StoragePath() const;

private:
  static int InterruptHandler(JSRuntime* rt, void* opaque);
  bool Evaluate(const std::string& code, const char* name, JSValue& result, std::string& error);
  // Waits for the promise 'value' and replaces it with what it resolved to.
  bool Settle(JSValue& value, const char* function, std::string& error);
  // The pending exception as an error message, told apart from a watchdog
  // or a cancel.
  std::string CallError();
  void ReadSettings();
  void FreeReleased(); // runtime

  std::shared_ptr<const JsEnvironment> env_;
  std::unique_ptr<net::HttpClient> http_;
  std::chrono::steady_clock::time_point deadline_;
  std::chrono::steady_clock::time_point wall_deadline_; // see kCallWallMs
  bool armed_ = false;
  bool timed_out_ = false;
  bool wall_timed_out_ = false;
  JSValue settle_;          // the prelude's promise helper
  std::mutex released_mutex_;
  std::vector<JSValue> released_; // see Release()
  std::string path_;
  std::string id_;
  std::string name_;
  std::string load_error_;
  std::vector<PluginSetting> settings_;
};

using JsPluginPtr = std::shared_ptr<JsPlugin>;

// Installs 'http' on the context's global object (js_http.cpp). The client
// comes from the JsPlugin behind JS_GetContextOpaque().
void InstallHttp(JSContext* ctx);

} // namespace browse

#endif
