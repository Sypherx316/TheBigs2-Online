// thebigs2 - Edit Player as rows of the game's screens (native_players.cpp). The rows are
// keys starting with '@' among native_options.cpp's; player_db.h reads and writes.

#pragma once

#include <cstddef>
#include <string_view>

#include "settings_menu.h"

namespace tb2::native_players {

// (Re)reads the game's player files; false if they can't be used.
bool Open();

// The row's label, values and selected index. No values if Open failed.
GameRow Row(std::string_view key);

// A value picked on screen. True if the screen must be opened again (another team has
// another player list); else the caller re-reads Row() of the others.
bool Pick(std::string_view key, size_t index);

// Writes the changed players, if any (players.bcd, keeping players.bcd.orig).
void Commit();

}  // namespace tb2::native_players
