// Process-wide downloader and store of the local translation engine's files (TRN-002, TRN-009; catalog and rules
// in core/model_catalog.h, bridge docs/bridge/translate.md "Models"). One instance serves every profile: each
// profile's translate feature registers as a listener and forwards translate.models events to its pages.
//
//  - Files: <user data root>/Veyra/translation/<file>, shared by the profiles (stored once per install). A download
//    is written to "<file>.part" and renamed only after its size and SHA-256 match the catalog compiled into this
//    build; an interrupted ".part" is resumed with an HTTP Range request. At the first use per run the folder is
//    cleaned (core StaleModelFiles: files no longer listed, wrong sizes).
//  - Source: <feed>/translation/<file> on the owner's update feed (UpdateClient::FeedUrl; test builds:
//    --veyra-translate-base-test and --veyra-translate-catalog-test). Never Mozilla's or anyone else's server.
//    Through Chromium's network stack on the global context like the update client: no cookies or stored
//    credentials, no HTTP cache, redirects refused. Nothing is fetched until the user asks (Settings -> Translation
//    or the first translation, which offers the download).
//  - A language pair is "ready" when its files and the engine (the Bergamot WebAssembly binary, downloaded with
//    the first pair) are verified. Deleting a pair removes its files; deleting the last pair removes the engine too.
//  - One transfer at a time; a network error is retried twice (2 s, 8 s, resuming), then reported as failed until
//    asked again. A hash mismatch deletes the file.
//  - The engine page (translate_engine.h) reads only files this class verified (ServablePath, any thread).
// UI thread unless noted.
//
// Covers: TRN-002 (local engine files), TRN-009 (model downloads: size, progress, verified, deletable)

#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "app/features/translate/core/model_catalog.h"
#include "include/cef_values.h"

namespace veyra {

class TranslationModels {
 public:
  class Listener {
   public:
    virtual ~Listener() = default;
    // Something about the models changed (progress included, at most every 250 ms).
    virtual void OnModelsChanged() = 0;
  };

  static TranslationModels& Get();

  void AddListener(Listener* listener);
  void RemoveListener(Listener* listener);

  // {available, engine: {bytes, state, received}, pairs: [Pair]} (docs/bridge/translate.md).
  CefRefPtr<CefDictionaryValue> List();
  // Queues the files of pair |id| ("aren") and the engine. False (and |why|) if unknown or no feed is configured.
  bool Download(const std::string& id, std::string* why);
  // Cancels and deletes the files of pair |id| (the engine too when no other pair stays).
  bool Remove(const std::string& id, std::string* why);
  // The pair's files and the engine are verified on disk.
  bool PairReady(const std::string& id) const;
  // Downloading (queued, transferring or verifying).
  bool PairBusy(const std::string& id) const;
  const translate::ModelCatalog& Catalog();

  // Any thread: the absolute path of |file| if it is a verified catalog file on disk, else "".
  std::string ServablePath(const std::string& file);

 private:
  enum class State { kNone, kQueued, kDownloading, kVerifying, kReady, kFailed };
  struct FileState {
    State state = State::kNone;
    uint64_t received = 0;
    std::string error;
    int retries = 0;
  };
  class Fetch;

  TranslationModels() = default;
  void Init();
  void RefreshBase();
  void OnScanned(std::set<std::string> ready, std::map<std::string, uint64_t> parts);
  bool Enqueue(const std::string& file);
  void Pump();
  void StartFetch(const std::string& file);
  void OnData(const void* data, size_t size, int status);
  void OnFetchDone(int status, const std::string& error, bool network);
  void OnVerified(const std::string& file, bool ok, const std::string& error);
  void Fail(const std::string& file, const std::string& error, bool retry);
  void Notify(bool progress);
  void Cancel(const std::string& file);
  void DropFile(const std::string& file);
  std::string PathOf(const std::string& file) const;
  const FileState* StateOf(const std::string& file) const;
  // The combined state of some files: "ready", "downloading", "verifying", "queued", "failed", "none".
  std::string StateName(const std::vector<std::string>& files, uint64_t* received, std::string* error) const;

  bool initialized_ = false;
  bool scanned_ = false;
  std::set<Listener*> listeners_;
  translate::ModelCatalog catalog_;
  std::string base_;
  std::string base_override_;
  std::string folder_;
  std::map<std::string, FileState> files_;
  std::deque<std::string> queue_;
  std::string active_;
  CefRefPtr<Fetch> fetch_;
  std::FILE* out_ = nullptr;
  bool out_checked_ = false;
  uint64_t resume_from_ = 0;
  int64_t last_progress_ = 0;
  int generation_ = 0;

  std::mutex ready_lock_;
  std::map<std::string, std::string> ready_paths_;
};

}  // namespace veyra
