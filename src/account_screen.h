// thebigs2 - the "Switch user" screen: pick a remembered OpenJam account, add
// a new one, or forget one, without leaving the game (see account_screen.cpp).

#pragma once

#include <filesystem>

namespace tb2 {

// dir: the settings folder (where openjam_online.ini and openjam_accounts.ini live).
// Does nothing if the screen is already open.
void OpenAccountScreen(const std::filesystem::path& dir);

}  // namespace tb2
