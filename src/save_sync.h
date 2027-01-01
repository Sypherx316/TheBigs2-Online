// thebigs2 - the saved progress follows the OpenJam account (see save_sync.cpp).

#pragma once

#include <filesystem>

namespace tb2 {

// Before the title launches, on the UI thread, after openjam::Init. Does nothing
// without an account. user_root: where the game's saves are.
void SaveSyncStart(const std::filesystem::path& user_root);

// True while the account's save is being checked (or the player is being asked
// which one to keep). The caller runs frames meanwhile.
bool SaveSyncBusy();

// At shutdown: uploads what was saved last and stops. Safe to call twice.
void SaveSyncStop();

}  // namespace tb2
