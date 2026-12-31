// thebigs2 - the "Switch user" screen (see account_screen.h).
//
// One screen, three steps: the list of remembered accounts ("Who's playing?"),
// typing a new one's name and password, and a short wait while the server
// signs in. Switching itself is one call (openjam::SignIn): there is no save
// data of its own to move between accounts here, and no process to relaunch -
// openjam.cpp already resets its whole session state for the new account.
//
// Ported from OpenJam's own account_screen.cpp / accounts.cpp (NBA JAM), cut
// down to what The Bigs 2 actually needs: no save-folder separation, no save
// sync, no per-mod ini files, no Gamertag env var to clear.

#include "account_screen.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "accounts.h"
#include "app_services.h"
#include "imgui_gamepad.h"
#include "openjam.h"
#include "settings.h"
#include "ui_theme.h"

namespace tb2 {
namespace {

namespace th = theme;

bool g_open = false;

// The look of OpenJam's own account screen: a near-black shade, dark cards and
// a green edge on the chosen one.
const ImU32 kShade = IM_COL32(8, 8, 8, 250);
const ImU32 kCard = IM_COL32(28, 28, 28, 255);
const ImU32 kCardChosen = IM_COL32(30, 50, 37, 255);
const ImU32 kEdge = IM_COL32(68, 68, 68, 255);
const ImU32 kAccent = IM_COL32(95, 208, 122, 255);
const ImU32 kName = IM_COL32(232, 232, 232, 255);
const ImU32 kQuiet = IM_COL32(154, 154, 154, 255);
const ImU32 kBad = IM_COL32(240, 149, 149, 255);

enum class Step { kList, kName, kPassword, kSwitching, kElsewhere };

// On-screen keyboard rows. The username keeps the online-name convention
// (letters, digits, - and _); the password allows common symbols too, since
// it is the same account used on PC and Batocera, not something typed once.
constexpr const char* kNameRows[4] = {"1234567890", "qwertyuiop", "asdfghjkl_", "zxcvbnm.-"};
constexpr const char* kPassRows[6] = {"1234567890", "qwertyuiop", "asdfghjkl@", "zxcvbnm_.-",
                                      "!#$%&*+=?^", "()[]{}:;,/"};

class AccountScreen final : public Dialog {
 public:
  explicit AccountScreen(std::filesystem::path dir) : dir_(std::move(dir)) {
    list_ = accounts::List(dir_);
    const std::string current = openjam::Saved().user;
    if (list_.empty() && !current.empty()) {
      accounts::Remember(dir_, current, openjam::Saved().password);
      list_ = accounts::List(dir_);
    }
    chosen_ = 0;
    for (size_t i = 0; i < list_.size(); ++i) {
      if (Same(list_[i].user, current)) chosen_ = int(i);
    }
    if (openjam::Get().elsewhere) {
      target_ = {current, openjam::Saved().password};
      step_ = Step::kElsewhere;
    } else if (const openjam::Status now = openjam::Get(); now.state == openjam::State::kSignedOut &&
                                                          !now.error.empty()) {
      message_ = current + ": " + now.error + " Use Add account to type it again.";
    }
  }

  ~AccountScreen() override { g_open = false; }

 protected:
  void OnDraw(ImGuiIO& io) override {
    gamepads_.Feed(io);
    const bool enter =ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                       ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false);
    const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                      ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow, false) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, false);
    const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow, false) ||
                      ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, false);
    const bool left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) ||
                      ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, false);
    const bool right = ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) ||
                       ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false);
    const bool activate = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false);
    const bool erase_key = ImGui::IsKeyPressed(ImGuiKey_Backspace, false) ||
                           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false);

    PollSwitch();

    switch (step_) {
      case Step::kList: DrawList(io, up || left, down || right, enter || activate, back, erase_key); break;
      case Step::kName:
      case Step::kPassword: DrawTyping(io, up, down, left, right, enter, back, erase_key); break;
      case Step::kSwitching: DrawSwitching(io); break;
      case Step::kElsewhere: DrawElsewhere(io, left || up, right || down, enter || activate, back); break;
    }
  }

 private:
  static bool Same(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
             return std::tolower(x) == std::tolower(y);
           });
  }

  void Reload(const std::string& highlight) {
    list_ = accounts::List(dir_);
    chosen_ = 0;
    for (size_t i = 0; i < list_.size(); ++i) {
      if (Same(list_[i].user, highlight)) chosen_ = int(i);
    }
  }

  // ---------------------------------------------------------------- Switching

  void StartSwitch(const accounts::Saved& account) {
    target_ = account;
    openjam::Account next = openjam::Saved();
    next.user = account.user;
    next.password = account.password;
    openjam::SignIn(next);
    message_.clear();
    step_ = Step::kSwitching;
  }

  void PollSwitch() {
    if (step_ != Step::kSwitching) return;
    const openjam::Status status = openjam::Get();
    if (status.state == openjam::State::kSignedIn && Same(status.name, target_.user)) {
      accounts::Remember(dir_, target_.user, target_.password);
      Reload(target_.user);
      message_.clear();
      if (from_elsewhere_) return Close();
      step_ = Step::kList;
    } else if (status.elsewhere) {
      message_.clear();
      option_ = 0;
      step_ = Step::kElsewhere;
    } else if (status.state == openjam::State::kSignedOut && !status.error.empty()) {
      message_ = status.error;
      step_ = came_from_add_ ? Step::kPassword : Step::kList;
    }
  }

  // ---------------------------------------------------------------- List

  void DrawList(ImGuiIO& io, bool up, bool down, bool select, bool back, bool erase_key) {
    const int cards = int(list_.size()) + 1;  // + "Add account"
    if (up) chosen_ = (chosen_ + cards - 1) % cards;
    if (down) chosen_ = (chosen_ + 1) % cards;
    if (select) {
      if (chosen_ >= int(list_.size())) {
        typed_.clear();
        osk_r_ = 1, osk_c_ = 0;
        message_.clear();
        step_ = Step::kName;
      } else {
        const accounts::Saved& account = list_[size_t(chosen_)];
        if (Same(account.user, openjam::Saved().user) && openjam::Get().state == openjam::State::kSignedIn) {
          Close();  // already this one
        } else {
          came_from_add_ = false;
          StartSwitch(account);
        }
      }
    } else if (erase_key && chosen_ < int(list_.size())) {
      const std::string& who = list_[size_t(chosen_)].user;
      if (Same(who, openjam::Saved().user)) {
        message_ = "You are playing with this account.";
      } else if (forget_ == who && ImGui::GetTime() < forget_until_) {
        accounts::Forget(dir_, who);
        Reload(openjam::Saved().user);
        message_.clear();
        forget_.clear();
      } else {
        forget_ = who;
        forget_until_ = ImGui::GetTime() + 4.0;
        message_ = std::string(Ps5Profile() ? "Press Square again to forget " : "Press Delete again to forget ") + who +
                   ". It stays on the server.";
      }
    } else if (back) {
      Close();
    }

    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = Background(io);
    Text(dl, fit, th::Face::kDisplay, 40, 640, 110, kName, "WHO'S PLAYING?");
    constexpr float kW = 200, kGap = 24;
    constexpr int kShown = 5;
    const int total = int(list_.size()) + 1;  // the list may just have changed
    const int shown = (std::min)(total, kShown);
    const int first = std::clamp(chosen_ - kShown / 2, 0, total - shown);
    float x = 640.0f - (float(shown) * (kW + kGap) - kGap) * 0.5f;
    for (int i = first; i < first + shown; ++i, x += kW + kGap) {
      const bool here = i == chosen_, add = i >= int(list_.size());
      Box(dl, fit, x, 230, x + kW, 500, here);
      dl->AddCircleFilled(fit.at(x + kW * 0.5f, 325), 58.0f * fit.s, add ? kEdge : kAccent, 48);
      const std::string letter =
          add ? "+" : std::string(1, char(std::toupper(static_cast<unsigned char>(list_[size_t(i)].user[0]))));
      Text(dl, fit, th::Face::kDisplay, 58, x + kW * 0.5f, 296, add ? kName : kShade, letter);
      Text(dl, fit, th::Face::kDisplay, 20, x + kW * 0.5f, 412, here ? kName : kQuiet,
           add ? "Add account" : list_[size_t(i)].user);
      if (!add && Same(list_[size_t(i)].user, openjam::Saved().user)) {
        Text(dl, fit, th::Face::kText, 16, x + kW * 0.5f, 452, kAccent, "Playing now");
      }
    }
    if (first > 0) Text(dl, fit, th::Face::kDisplay, 34, 60, 345, kQuiet, "<");
    if (first + shown < total) Text(dl, fit, th::Face::kDisplay, 34, 1220, 345, kQuiet, ">");
    Text(dl, fit, th::Face::kText, 18, 640, 560, kBad, message_);
    Text(dl, fit, th::Face::kText, 16, 640, 640, kQuiet, Ps5Profile() ? "Cross: choose     Square: forget     Circle: close"
                      : "A / Enter: choose     X / Del: forget     B / Esc: close");
  }

  // ---------------------------------------------------------------- Typing

  int Rows() const { return step_ == Step::kName ? 4 : 6; }
  const char* RowText(int r) const { return step_ == Step::kName ? kNameRows[r] : kPassRows[r]; }

  void Type(char c) {
    message_.clear();
    const size_t cap = step_ == Step::kName ? 15 : 64;
    if (typed_.size() < cap) typed_ += c;
  }

  void Submit() {
    if (step_ == Step::kName) {
      if (typed_.size() < 3) {
        message_ = "At least 3 characters.";
        return;
      }
      name_ = typed_;
      typed_.clear();
      message_.clear();
      step_ = Step::kPassword;
    } else if (!typed_.empty()) {
      came_from_add_ = true;
      StartSwitch({name_, typed_});
    }
  }

  void Leave() {
    message_.clear();
    if (step_ == Step::kPassword) {
      typed_ = name_;
      step_ = Step::kName;
    } else {
      step_ = Step::kList;
    }
  }

  void DrawTyping(ImGuiIO& io, bool up, bool down, bool left, bool right, bool enter, bool back,
                  bool erase_key) {
    const int rows = Rows();
    osk_r_ = (std::min)(osk_r_, rows - 1);
    if (up) osk_r_ = (osk_r_ + rows - 1) % rows;
    if (down) osk_r_ = (osk_r_ + 1) % rows;
    if (left) osk_c_ = (osk_c_ + 9) % 10;
    if (right) osk_c_ = (osk_c_ + 1) % 10;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false)) {
      // A row may hold fewer than 10 keys.
      osk_c_ = (std::min)(osk_c_, int(std::strlen(RowText(osk_r_))) - 1);
      char ch = RowText(osk_r_)[osk_c_];
      if (caps_ && std::isalpha(static_cast<unsigned char>(ch))) ch = char(std::toupper(ch));
      Type(ch);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) caps_ = !caps_;  // Y: caps
    if (erase_key && !typed_.empty()) typed_.pop_back();
    if (enter) return Submit();
    if (back) return Leave();

    // The physical keyboard types directly, same convention as the Gamertag screen.
    const ImGuiIO& nav = ImGui::GetIO();
    const bool shift = nav.KeyShift;
    for (int i = 0; i < 26; ++i) {
      if (ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_A + i), false)) {
        const bool upper = step_ == Step::kPassword ? shift : (shift != caps_);
        Type(char((upper ? 'A' : 'a') + i));
      }
    }
    for (int i = 0; i < 10; ++i) {
      if (ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_0 + i), false) ||
          ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_Keypad0 + i), false)) {
        Type(step_ == Step::kPassword && shift ? ")!@#$%^&*("[i] : char('0' + i));
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Minus, false)) Type(shift ? '_' : '-');
    if (step_ == Step::kPassword) {
      struct Mark {
        ImGuiKey key;
        char plain, shifted;
      };
      static constexpr Mark kMarks[] = {
          {ImGuiKey_Equal, '=', '+'},      {ImGuiKey_Period, '.', '>'},      {ImGuiKey_Comma, ',', '<'},
          {ImGuiKey_Slash, '/', '?'},      {ImGuiKey_Semicolon, ';', ':'},   {ImGuiKey_Apostrophe, '\'', '"'},
          {ImGuiKey_LeftBracket, '[', '{'}, {ImGuiKey_RightBracket, ']', '}'}, {ImGuiKey_Space, ' ', ' '}};
      for (const Mark& m : kMarks) {
        if (ImGui::IsKeyPressed(m.key, false)) Type(shift ? m.shifted : m.plain);
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && !typed_.empty()) typed_.pop_back();

    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = Background(io);
    const bool name = step_ == Step::kName;
    Text(dl, fit, th::Face::kDisplay, 34, 640, 60, kName, "ADD ACCOUNT");
    Text(dl, fit, th::Face::kText, 18, 640, 110, kQuiet, name ? "Username" : "Password for " + name_);
    Box(dl, fit, 340, 140, 940, 190, true);
    const bool blink = static_cast<int>(ImGui::GetTime() * 2) % 2 == 0;
    Text(dl, fit, th::Face::kText, 26, 640, 152, kName,
         (name ? typed_ : std::string(typed_.size(), '*')) + (blink ? "_" : " "));
    for (int r = 0; r < rows; ++r) {
      for (int c = 0; c < 10 && RowText(r)[c]; ++c) {
        char ch = RowText(r)[c];
        if (caps_ && std::isalpha(static_cast<unsigned char>(ch))) ch = char(std::toupper(ch));
        const float x = 345.0f + float(c) * 60.0f, y = 210.0f + float(r) * 52.0f;
        Box(dl, fit, x, y, x + 52, y + 44, r == osk_r_ && c == osk_c_);
        Text(dl, fit, th::Face::kText, 22, x + 26, y + 10, kName, std::string(1, ch));
      }
    }
    Text(dl, fit, th::Face::kText, 18, 640, 590, kBad, message_);
    Text(dl, fit, th::Face::kText, 16, 640, 640, kQuiet,
         Ps5Profile() ? (name ? "Cross: type   Square: delete   Triangle: caps   Options: next   Circle: back"
                             : "Cross: type   Square: delete   Triangle: caps   Options: sign in   Circle: back")
                      : (name ? "A: type   X: delete   Y: caps   Start: next   B: back"
                              : "A: type   X: delete   Y: caps   Start: sign in   B: back"));
    if (!Ps5Profile())
      Text(dl, fit, th::Face::kText, 16, 640, 664, kQuiet, "Keyboard: type, Enter goes on, Esc goes back");
  }

  // ---------------------------------------------------------------- In use on another device

  void DrawElsewhere(ImGuiIO& io, bool prev, bool next, bool select, bool back) {
    const bool in_match = openjam::Get().elsewhere_in_match;
    // In a match it can't be taken: only try again (once it ends) or stay offline.
    const int options = in_match ? 2 : 3;
    option_ = (std::min)(option_, options - 1);
    if (prev) option_ = (option_ + options - 1) % options;
    if (next) option_ = (option_ + 1) % options;
    if (back) return Close();  // offline
    if (select) {
      const int action = in_match ? option_ + 1 : option_;  // 0 here, 1 again, 2 offline
      if (action == 2) return Close();
      from_elsewhere_ = true;
      step_ = Step::kSwitching;
      if (action == 0)
        openjam::PlayHere();
      else
        openjam::SignIn(Target());
      return;
    }

    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = Background(io);
    Text(dl, fit, th::Face::kDisplay, 34, 640, 150, kName, "THIS ACCOUNT IS ALREADY PLAYING");
    Text(dl, fit, th::Face::kText, 20, 640, 220, kQuiet,
         target_.user + (in_match ? " is in a match on another device." : " is in use on another device."));
    const char* const labels[3] = {"Play here", "Try again", "Play offline"};
    constexpr float kW = 260, kGap = 30;
    float x = 640.0f - (float(options) * (kW + kGap) - kGap) * 0.5f;
    for (int i = 0; i < options; ++i, x += kW + kGap) {
      const bool here = i == option_;
      Box(dl, fit, x, 320, x + kW, 400, here);
      Text(dl, fit, th::Face::kDisplay, 24, x + kW * 0.5f, 345, here ? kName : kQuiet,
           labels[in_match ? i + 1 : i]);
    }
    Text(dl, fit, th::Face::kText, 16, 640, 640, kQuiet,
         Ps5Profile() ? "Cross: choose     Circle: play offline" : "A / Enter: choose     B / Esc: play offline");
  }

  openjam::Account Target() const {
    openjam::Account account = openjam::Saved();
    account.user = target_.user;
    account.password = target_.password;
    return account;
  }

  // ---------------------------------------------------------------- Switching wait

  void DrawSwitching(ImGuiIO& io) {
    const Fit fit = StageFit(io.DisplaySize);
    Text(Background(io), fit, th::Face::kDisplay, 30, 640, 340, kName, "Signing in as " + target_.user + "...");
  }

  // The game's 1280x720 stage, fitted to the window (same idiom as social.cpp / the Gamertag screen).
  struct Fit {
    float s, x, y;
    ImVec2 at(float sx, float sy) const { return ImVec2(x + sx * s, y + sy * s); }
  };
  static Fit StageFit(const ImVec2& display) {
    const float s = (std::min)(display.x / 1280.0f, display.y / 720.0f);
    return {s, (display.x - 1280.0f * s) * 0.5f, (display.y - 720.0f * s) * 0.5f};
  }

  static ImDrawList* Background(const ImGuiIO& io) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, kShade);
    return dl;
  }

  // Text centred on x, sized with the stage.
  static void Text(ImDrawList* dl, const Fit& fit, th::Face face, float size, float x, float y, ImU32 color,
                   const std::string& text) {
    th::DrawLabel(dl, face, size * 1.25f * fit.s, fit.at(x, y), color, text, 0.5f);
  }

  // A card or a key.
  static void Box(ImDrawList* dl, const Fit& fit, float x0, float y0, float x1, float y1, bool here) {
    dl->AddRectFilled(fit.at(x0, y0), fit.at(x1, y1), here ? kCardChosen : kCard, 8.0f * fit.s);
    dl->AddRect(fit.at(x0, y0), fit.at(x1, y1), here ? kAccent : kEdge, 8.0f * fit.s, 0, (here ? 3.0f : 1.0f) * fit.s);
  }

  std::filesystem::path dir_;
  std::vector<accounts::Saved> list_;
  accounts::Saved target_;
  Step step_ = Step::kList;
  int chosen_ = 0, osk_r_ = 1, osk_c_ = 0;
  bool caps_ = false, came_from_add_ = false, from_elsewhere_ = false;
  int option_ = 0;
  std::string typed_, name_, message_, forget_;
  double forget_until_ = 0.0;
  ImGuiGamepads gamepads_;
};

}  // namespace

void OpenAccountScreen(const std::filesystem::path& dir) {
  if (g_open) return;
  g_open = true;
  ShowDialog(new AccountScreen(dir));
}

}  // namespace tb2
