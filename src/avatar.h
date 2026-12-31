// thebigs2 - the player picture in the online screens. The game drew a Live
// gamer picture there; without one it shows a "?". The setting avatar_player
// puts a player's photo from the game's own files in its place.

#pragma once

#include <cstdint>
#include <filesystem>

namespace tb2 {

void SetAvatarGameRoot(const std::filesystem::path& game_root);

// Player `id`'s photo as 64x64 ARGB rows into pixels. False if there is none.
bool DrawPlayerPicture(uint8_t* pixels, int id);
// The setting avatar_player as a number (0 = none).
int OwnPictureId();

// pixels: the 64x64 ARGB texels of a texture just unpacked. Replaced if it is
// one of the "?" pictures. Takes effect when the game next loads the menus.
void ReplacePlayerPicture(uint8_t* pixels);

}  // namespace tb2
