// thebigs2 - the first start's Gamertag screen: shown once, before the game
// launches, while online_name is not set. The name is saved as online_name in
// thebigs2.toml and is the profile's gamertag from then on (main.cpp).

#pragma once

#include <filesystem>

namespace tb2 {

// Shows the screen; it saves the name to config_path. Call on the UI thread.
void ShowGamertagPrompt(std::filesystem::path config_path);

// True until the name has been picked. The caller runs frames meanwhile.
bool GamertagPromptOpen();

}  // namespace tb2
