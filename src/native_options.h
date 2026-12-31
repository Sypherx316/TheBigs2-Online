// thebigs2 - port settings as rows of the game's own Settings screens (native_options.cpp).

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace tb2 {

// The pages OptionsVisuals becomes when opened on its own. SetPage before opening it.
enum class Page {
  kGraphics, kControls, kController, kController2, kKeyboard, kKeyboard2, kKeyboard3,
  kPlayers, kPlayers2
};
// False (and nothing changed) for Edit Player if the player files can't be used.
bool SetPage(Page page);

// Adds our rows to a screen file just inflated from a .big (any other file is left
// alone). buffer is the guest address, size the file's length, which does not change.
// OptionsVisuals is patched one of two ways: as the Visuals tab of Settings, or, opened
// on its own (standalone: from the OPTIONS menu), as one of our pages (SetPage).
void PatchOptionsScreen(uint8_t* base, uint32_t buffer, uint32_t size, bool standalone);

// The text of a string ID our rows use, or "".
std::string OptionText(uint32_t id);

}  // namespace tb2
