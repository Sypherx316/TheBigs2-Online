// thebigs2 - the first start's Gamertag screen (see gamertag_prompt.h).
//
// Its own on-screen keyboard instead of a text field: a controller can type
// with it, and a keyboard types straight away without selecting anything.

#include "gamertag_prompt.h"

#include <algorithm>
#include <string>
#include <utility>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <rex/logging/log_category.h>

#include "app_services.h"
#include "button_icons.h"
#include "game_settings.h"
#include "imgui_gamepad.h"
#include "online.h"
#include "settings.h"
#include "ui_theme.h"

namespace tb2 {
namespace {

namespace th = theme;

bool g_open = false;

class GamertagPrompt final : public Dialog {
 public:
  explicit GamertagPrompt(std::filesystem::path config_path)
      : config_path_(std::move(config_path)) {}

  ~GamertagPrompt() override { g_open = false; }

 protected:
  void OnDraw(ImGuiIO& io) override {
    gamepads_.Feed(io);
    // Enter, from SDL: the SDK's ImGui doesn't get it here.
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const bool enter = keys && (keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER]);
    const bool enter_pressed = enter && !enter_down_;
    enter_down_ = enter;

    const float s = std::clamp(io.DisplaySize.y / 720.0f, 0.75f, 4.0f);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    if (first_frame_) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##tb2_gamertag", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(4, 8, 22, 255));

    const float key_w = 64 * s, key_h = 48 * s, gap = 6 * s;
    const float keys_w = 10 * key_w + 9 * gap;
    const float width = keys_w + 48 * s, height = 500 * s;
    const float x0 = (io.DisplaySize.x - width) * 0.5f, x1 = x0 + width;
    const float top = (io.DisplaySize.y - height) * 0.5f;

    th::DrawTitleBand(dl, ImVec2(x0 - 14 * s, top), ImVec2(x0 + 520 * s, top + 56 * s), s);
    th::DrawLabel(dl, th::Face::kDisplay, 46 * s, ImVec2(x0 + 28 * s, top + 2 * s), th::kGold,
                  "ENTER YOUR GAMERTAG");
    const float panel_top = top + 66 * s, panel_bottom = top + height - 44 * s;
    th::DrawSilverPanel(dl, ImVec2(x0, panel_top), ImVec2(x1, panel_bottom), s);

    // The name so far.
    const ImVec2 n0(x0 + 24 * s, panel_top + 16 * s), n1(x1 - 24 * s, panel_top + 72 * s);
    dl->AddRectFilled(n0, n1, IM_COL32(12, 18, 38, 238), 3 * s);
    const bool blink = static_cast<int>(ImGui::GetTime() * 2) % 2 == 0;
    const std::string shown =
        name_ + (name_.size() < online::kMaxNameLength && blink ? "_" : "");
    th::DrawLabel(dl, th::Face::kText, 36 * s, ImVec2(n0.x + 14 * s, n0.y + 8 * s), th::kWhite,
                  shown);
    const std::string help =
        message_.empty() ? "Up to 8 letters or digits. You can change it later from ONLINE."
                         : message_;
    th::DrawLabel(dl, th::Face::kText, 20 * s, ImVec2(n0.x, n1.y + 8 * s), th::kInk, help);

    // Physical keyboard: letters, digits, - and _ type at once.
    const SDL_Keymod mod = SDL_GetModState();
    const bool shift = (mod & SDL_KMOD_SHIFT) != 0;
    const bool upper = shift != ((mod & SDL_KMOD_CAPS) != 0);
    for (int i = 0; i < 26; ++i)
      if (ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_A + i), false))
        Type(char((upper ? 'A' : 'a') + i));
    for (int i = 0; i < 10; ++i)
      if (ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_0 + i), false) ||
          ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_Keypad0 + i), false))
        Type(char('0' + i));
    if (ImGui::IsKeyPressed(ImGuiKey_Minus, false)) Type(shift ? '_' : '-');
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
      Erase();

    // On-screen keyboard.
    static constexpr const char* kRows[] = {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ0123", "456789-_"};
    const float ky = panel_top + 108 * s;
    int id = 0;
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; kRows[r][c]; ++c) {
        char ch = kRows[r][c];
        if (!caps_ && ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
        const char label[2] = {ch, 0};
        const ImVec2 p(x0 + 24 * s + c * (key_w + gap), ky + r * (key_h + gap));
        if (Key(id++, p, ImVec2(key_w, key_h), label, s)) Type(ch);
      }
    }
    const float by = ky + 4 * (key_h + gap) + 8 * s;
    const float wide = (keys_w - 3 * gap) / 4;
    auto bottom_key = [&](int column, const char* label) {
      return Key(id++, ImVec2(x0 + 24 * s + column * (wide + gap), by), ImVec2(wide, key_h), label,
                 s);
    };
    if (bottom_key(0, caps_ ? "abc" : "ABC")) caps_ = !caps_;
    if (bottom_key(1, "DELETE")) Erase();
    bool skip = bottom_key(2, "SKIP");
    bool ok = bottom_key(3, "OK");

    ok |= enter_pressed || ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false);
    skip |= ImGui::IsKeyPressed(ImGuiKey_Escape, false);

    // Controller hints.
    th::DrawLabel(dl, th::Face::kDisplay, 21 * s, ImVec2((x0 + x1) * 0.5f, panel_bottom + 14 * s),
                  th::kWhite, PlayStationIcons() ? "CROSS  SELECT      CIRCLE  DELETE      OPTIONS  OK" : "A  SELECT      B  DELETE      START  OK", 0.5f);

    ImGui::PopStyleColor();
    ImGui::End();
    first_frame_ = false;

    if (ok) {
      const std::string error = online::CheckName(name_);
      if (error.empty()) {
        Save(name_);
      } else {
        message_ = error;
      }
    } else if (skip) {
      Save(online::DefaultName());
    }
  }

 private:
  // One key: true on a click, or A / Space while it is focused.
  bool Key(int id, ImVec2 pos, ImVec2 size, const char* label, float s) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushID(id);
    if (first_frame_ && id == 0) ImGui::SetKeyboardFocusHere();
    // Mouse clicks only here: ImGui's own nav activation would press twice.
    bool pressed = ImGui::InvisibleButton("##key", size, ImGuiButtonFlags_EnableNav) &&
                   ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool focused = ImGui::IsItemFocused();
    pressed = pressed || (focused && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) ||
                                      ImGui::IsKeyPressed(ImGuiKey_Space, false)));
    ImGui::PopID();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    if (focused)
      th::DrawGoldBand(dl, pos, end);
    else
      dl->AddRectFilled(pos, end,
                        ImGui::IsItemHovered() ? IM_COL32(0, 0, 0, 60) : IM_COL32(0, 0, 0, 26),
                        3 * s);
    const float px = 28 * s;
    th::DrawLabel(dl, th::Face::kText, px,
                  ImVec2(pos.x + size.x * 0.5f,
                         pos.y + (size.y - th::TextSize(th::Face::kText, px, label).y) * 0.5f),
                  th::kInk, label, 0.5f);
    return pressed;
  }

  void Type(char c) {
    message_.clear();
    if (name_.size() < online::kMaxNameLength) name_ += c;
  }

  void Erase() {
    message_.clear();
    if (!name_.empty()) name_.pop_back();
  }

  void Save(const std::string& name) {
    ApplySettingText("tb2.online_name", name);
    SaveConfigString(config_path_, "online_name", name);
    REXLOG_INFO("Gamertag: '{}'", name);
    Close();
  }

  std::filesystem::path config_path_;
  std::string name_, message_;
  bool caps_ = true;
  bool first_frame_ = true;
  bool enter_down_ = true;  // a held Enter counts once released
  ImGuiGamepads gamepads_;
};

}  // namespace

void ShowGamertagPrompt(std::filesystem::path config_path) {
  g_open = true;
  ShowDialog(new GamertagPrompt(std::move(config_path)));  // the UI system deletes it
}

bool GamertagPromptOpen() { return g_open; }

}  // namespace tb2
