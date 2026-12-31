// thebigs2 - a virtual gamepad for testing (see test_pad.h).

#include "test_pad.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>

#include <SDL3/SDL.h>

#include <rex/logging/log_category.h>

namespace tb2 {
namespace {

struct Name {
  const char* name;
  SDL_GamepadButton button;
};
constexpr Name kButtons[] = {
    {"a", SDL_GAMEPAD_BUTTON_SOUTH},        {"b", SDL_GAMEPAD_BUTTON_EAST},
    {"x", SDL_GAMEPAD_BUTTON_WEST},         {"y", SDL_GAMEPAD_BUTTON_NORTH},
    {"start", SDL_GAMEPAD_BUTTON_START},    {"back", SDL_GAMEPAD_BUTTON_BACK},
    {"up", SDL_GAMEPAD_BUTTON_DPAD_UP},     {"down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {"left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {"r3", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
};

void Run(std::filesystem::path commands) {
  while (!SDL_WasInit(SDL_INIT_GAMEPAD)) SDL_Delay(200);
  SDL_Delay(1000);
  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  desc.name = "TB2 test pad";
  const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
  SDL_Joystick* pad = id ? SDL_OpenJoystick(id) : nullptr;
  if (!pad) {
    REXLOG_WARN("Test pad: {}", SDL_GetError());
    return;
  }
  REXLOG_INFO("Test pad: reading {}", commands.string());
  for (;; SDL_Delay(100)) {
    std::string text;
    {
      std::ifstream in(commands);
      if (!in) continue;
      std::getline(in, text, '\0');
    }
    std::error_code ec;
    std::filesystem::remove(commands, ec);
    REXLOG_INFO("Test pad: {}", text);
    size_t start = 0;
    while ((start = text.find_first_not_of(" \r\n", start)) != std::string::npos) {
      const size_t end = text.find_first_of(" \r\n", start);
      const std::string word = text.substr(start, end == std::string::npos ? end : end - start);
      start = end == std::string::npos ? text.size() : end;
      if (word.starts_with("wait")) {
        SDL_Delay(std::atoi(word.c_str() + 4));
        continue;
      }
      // su / sd: the left stick up / down (the menus don't take the D-pad).
      if (word == "su" || word == "sd") {
        SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_LEFTY, word == "su" ? -32767 : 32767);
        SDL_Delay(150);
        SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_LEFTY, 0);
        SDL_Delay(500);
        continue;
      }
      if (word == "lt" || word == "rt") {
        const auto axis = word == "lt" ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
        SDL_SetJoystickVirtualAxis(pad, axis, 32767);
        SDL_Delay(150);
        // A virtual trigger's released position is the axis minimum.
        SDL_SetJoystickVirtualAxis(pad, axis, -32768);
        SDL_Delay(500);
        continue;
      }
      // "back+x" presses them together.
      const std::string parts = "+" + word + "+";
      auto set = [&](bool down) {
        for (const Name& n : kButtons) {
          if (parts.find("+" + std::string(n.name) + "+") != std::string::npos)
            SDL_SetJoystickVirtualButton(pad, n.button, down);
        }
      };
      set(true);
      SDL_Delay(150);
      set(false);
      SDL_Delay(500);
    }
  }
}

}  // namespace

void StartTestPad() {
  const char* file = std::getenv("TB2_PADFILE");
  if (file && *file) std::thread(Run, std::filesystem::path(file)).detach();
}

}  // namespace tb2
