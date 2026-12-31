// thebigs2 - in-game settings menu (F4, hold Back + Y on a controller, or
// its section's button on the game's OPTIONS menu: main_menu_entry.cpp).
//
// Edits thebigs2.toml, the same file as by hand: shows the values the file
// sets (or the defaults), and Save writes the changed ones into their lines,
// keeping the comments. A few settings apply at once (frame rate, letterbox);
// the rest on the next start - "Save and quit" closes the
// game cleanly for that. Settings given on the command line still win. While
// the menu is open the game sees a neutral controller.

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace tb2 {

// The menu edits config_path. It reaches the UI and input through app_services.h.
void InitSettingsMenu(std::filesystem::path config_path);

// Opens the menu, or closes it (discarding unsaved changes). Any thread.
void ToggleSettingsMenu();
// Opens the menu on the tab of that name, if it isn't open (the buttons on the
// game's OPTIONS menu). Any thread. section must be a literal.
void OpenSettingsMenu(std::string_view section);
// The same settings as rows of the game's own Settings screens (native_options.cpp).
struct GameRow {
  std::string label;
  std::vector<std::string> values, literals;  // as shown / as written in thebigs2.toml
  size_t selected = 0;
};
// Empty values when key isn't a setting with fixed choices.
GameRow ReadSettingForGame(std::string_view key);
// Writes one setting to thebigs2.toml and applies it, as the menu's Save does.
void SaveSettingFromGame(std::string_view key, std::string_view literal);

}  // namespace tb2
