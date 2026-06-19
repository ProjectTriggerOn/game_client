#pragma once

// UI hot reload (Debug only; Release gets empty stubs). A worker thread watches
// ui_src with ReadDirectoryChangesW. A .css change re-fetches that stylesheet;
// an .html or .js change reloads the whole View, and router.js lands back on
// game.getBootPage().

namespace UI {
namespace HotReload {

// Start watching `watchDir` (the resolved ui_src root). No-op if already running
// or in Release.
void Start(const char* watchDir);

// Stop the watcher thread and release the directory handle. Safe to call when
// not running.
void Stop();

// Main thread, once per frame at the top of UI::Render.
void Poll();

}  // namespace HotReload
}  // namespace UI
