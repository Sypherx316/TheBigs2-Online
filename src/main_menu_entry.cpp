// thebigs2 - our entries on the game's main and OPTIONS menus (main_menu_entry.h).
//
// The main menu is the screen file title.txt in data/frontend/mainmenu.big:
// text ("cFEScreen TitleScreen { ... }") with one cFEButton per entry, each
// with its navigation (onUp="FOC:StartButton9") and action (onSelect=
// "FWD:MMOptionsMenu" opens a screen, "ACT:LMMission" goes to the screen's
// command handler).
//
// - sub_8240BD00 inflates a file of a .big into a new buffer. Once title.txt
//   is inflated we add a copy of the OPTIONS button below STRATEGY GUIDE
//   (onSelect="ACT:ExitGame"), linked into the up /
//   down order, and XBOX LIVE's "ACT:OnlineMenu" becomes "ACT:RecompOnline"
//   (the entry reads ONLINE: the string renames below):
//   it first asks Host or Join (online_menu.cpp), then the game's own
//   OnlineMenu action runs. The
//   file has to keep its length (the loader keeps the size from elsewhere: a
//   longer file got cut off), so the buttons lose their "textback_all"
//   widgets: hidden (Visible="false", A=0) and never named by the code.
// - The label is a string ID (Text="103 IDS_MM_OPTIONS"); sub_824A35D0, the
//   string table lookup, answers our unused IDs.
// - sub_82326E48 is the title screen's command handler (returns 1 if it
//   handled the command); our actions are answered there.
// - The OPTIONS menu (Rosters, Settings, ...) is "cFEScreen Settings" in the
//   same .big, its command handler sub_822BD428. We add one button per section
//   of the settings menu (settings_menu.h) below VIDEOS.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "app_services.h"
#include "avatar.h"
#include "button_icons.h"
#include "day_lighting.h"
#include "guest_memory.h"
#include "main_menu_entry.h"
#include "native_options.h"
#include "online.h"
#include "online_menu.h"
#include "settings.h"
#include "settings_menu.h"

namespace {

// title.txt inflated (the XEX and game data are fixed: the build checks the
// XEX MD5); other files are left alone after one comparison.
constexpr uint32_t kTitleSize = 83980;
constexpr std::string_view kTitleStart = "cFEScreen TitleScreen";
// Labels: string IDs globstr.bcs doesn't have (it ends at 98009 and 99999,
// "Yeap, its always missing.").
struct Label {
  uint32_t id;
  std::string_view text;
};
constexpr Label kLabels[] = {{99001, "EXIT GAME"},    {99010, "GRAPHICS"},
                             {99011, "CONTROLS"},     {99012, "CONTROLLER"},
                             {99013, "KEYBOARD"},     {99014, "EDIT PLAYER"},
                             {99015, "CONTROLLER 1/2"}, {99016, "CONTROLLER 2/2"},
                             {99017, "KEYBOARD 1/3"},   {99018, "KEYBOARD 2/3"},
                             {99019, "KEYBOARD 3/3"},   {99020, "PAGE"},          {99021, "L"},
                             {99022, "R"},
                             {99023, "EDIT PLAYER 1/2"}, {99024, "EDIT PLAYER 2/2"}};
constexpr uint32_t kCommandAction = 7;  // an onSelect="ACT:..." as the handler gets it
constexpr std::string_view kExitGame = "ExitGame";
constexpr std::string_view kRecompOnline = "RecompOnline";
constexpr std::string_view kOnlineMenu = "OnlineMenu";  // the game's own action

std::function<void()> g_quit;


// The game's name hash (sub_823FF9C8): h = h * 33 ^ c, chars sign-extended.
constexpr uint32_t NameHash(std::string_view s) {
  uint32_t h = 0;
  for (char c : s) h = h * 33 ^ uint32_t(int32_t(static_cast<signed char>(c)));
  return h;
}

uint32_t LoadBE32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void StoreBE32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (24 - 8 * i));
}

// The block "<head>\n{ ... }\n" starting at or after from, as [start, end).
bool FindBlock(std::string_view text, std::string_view head, size_t from, size_t& start,
               size_t& end) {
  start = text.find(head, from);
  if (start == std::string_view::npos) return false;
  int depth = 0;
  for (size_t i = start; i < text.size(); ++i) {
    if (text[i] == '{') {
      ++depth;
    } else if (text[i] == '}' && --depth == 0) {
      end = i + 1;
      if (end < text.size() && text[end] == '\n') ++end;
      return true;
    }
  }
  return false;
}

std::string Block(std::string_view text, std::string_view head) {
  size_t start, end;
  return FindBlock(text, head, 0, start, end) ? std::string(text.substr(start, end - start))
                                              : std::string();
}

bool ReplaceOnce(std::string& s, std::string_view from, std::string_view to) {
  const size_t at = s.find(from);
  if (at == std::string::npos) return false;
  s.replace(at, from.size(), to);
  return true;
}

// Sets the button's own Y (its first Y line).
bool SetY(std::string& button, std::string_view y) {
  const size_t at = button.find("\nY=");
  if (at == std::string::npos) return false;
  const size_t end = button.find('\n', at + 1);
  button.replace(at + 3, end - (at + 3), y);
  return true;
}

// A copy of OPTIONS (StartButton8) as another entry.
std::string NewButton(const std::string& options, std::string_view name, std::string_view up,
                      std::string_view down, std::string_view action, std::string_view y,
                      const Label& label) {
  std::string button = options;
  if (!ReplaceOnce(button, "cFEButton StartButton8\n", "cFEButton " + std::string(name) + "\n") ||
      !ReplaceOnce(button, "onUp=\"FOC:StartButton9\"", "onUp=\"FOC:" + std::string(up) + "\"") ||
      !ReplaceOnce(button, "onDown=\"FOC:StartButton10\"",
                   "onDown=\"FOC:" + std::string(down) + "\"") ||
      !ReplaceOnce(button, "onSelect=\"FWD:MMOptionsMenu\"",
                   "onSelect=\"ACT:" + std::string(action) + "\"") ||
      !SetY(button, y))
    return {};
  constexpr std::string_view kOptions = "Text=\"103 IDS_MM_OPTIONS\"";
  const std::string text = "Text=\"" + std::to_string(label.id) + " " + std::string(name) + "\"";
  size_t labels = 0;
  for (size_t at = 0; (at = button.find(kOptions, at)) != std::string::npos; ++labels)
    button.replace(at, kOptions.size(), text);
  return labels ? button : std::string();
}

// title.txt with our entries, as long as the original, or "" if the file
// isn't what we expect.
//   PLAY BALL! (StartButton1) ... EXTRA GAME MODES (11), ONLINE (9, was XBOX LIVE),
//   OPTIONS (8), STRATEGY GUIDE (10), EXIT GAME
std::string PatchMainMenu(std::string_view original, bool with_online) {
  std::string text;
  size_t from = 0, start, end;
  while (FindBlock(original, "cFEWidget textback_all\n{\n", from, start, end)) {
    text += original.substr(from, start - from);
    from = end;
  }
  text += original.substr(from);

  std::string first = Block(text, "cFEButton StartButton1\n{\n");
  std::string extra = Block(text, "cFEButton StartButton11\n{\n");
  std::string online = Block(text, "cFEButton StartButton9\n{\n");
  std::string options = Block(text, "cFEButton StartButton8\n{\n");
  std::string guide = Block(text, "cFEButton StartButton10\n{\n");
  if (first.empty() || extra.empty() || online.empty() || options.empty() || guide.empty())
    return {};
  // Rows 0.04861 apart; STRATEGY GUIDE (0.61806 on screen: its own Y is
  // off, its children move it a row down) is the last of the game's.
  const std::string exit = NewButton(options, "StartButtonExit", "StartButton10",
                                     "StartButton1", kExitGame, with_online ? "0.66667" : "0.61806", kLabels[0]);
  if (exit.empty()) return {};
  const std::string old_first = first, old_online = online, old_guide = guide;
  if (!with_online) {
    const std::string old_extra = extra, old_options = options;
    if (!ReplaceOnce(extra, "onDown=\"FOC:StartButton9\"", "onDown=\"FOC:StartButton8\"") ||
        !ReplaceOnce(options, "onUp=\"FOC:StartButton9\"", "onUp=\"FOC:StartButton11\"") ||
        !SetY(options, "0.52084") || !SetY(guide, "0.51389") ||
        !ReplaceOnce(text, old_extra, extra) || !ReplaceOnce(text, old_options, options) ||
        !ReplaceOnce(text, old_online, ""))
      return {};
  }
  if (!ReplaceOnce(first, "onUp=\"FOC:StartButton10\"", "onUp=\"FOC:StartButtonExit\"") ||
      (with_online && !ReplaceOnce(online, "onSelect=\"ACT:OnlineMenu\"",
                   "onSelect=\"ACT:" + std::string(kRecompOnline) + "\"")) ||
      // Its glow behind the label is a picture of the words XBOX LIVE. The
      // strategy guide (GlossarySelector) has an ONLINE heading with the
      // same text layout and its own glow picture in mainmenu.tex: that one,
      // placed as there (its parent box sits 0.03971 further right, its
      // label 0.00146 further right than ours).
      (with_online && !ReplaceOnce(online,
                   "File=\"m_xboxlive.bct\"\nX=0.56626\nY=-0.29418\nW=0.46314\nH=1.61786\n",
                   "File=\"m_online.bct\"\nX=0.44486\nY=-1.00003\nW=0.69205\nH=2.91193\n")) ||
      !ReplaceOnce(guide, "onDown=\"FOC:StartButton1\"", "onDown=\"FOC:StartButtonExit\""))
    return {};
  if (!ReplaceOnce(text, old_first, first) || (with_online && !ReplaceOnce(text, old_online, online)) ||
      !ReplaceOnce(text, old_guide, guide + exit))
    return {};
  if (text.size() > original.size()) return {};
  text.append(original.size() - text.size(), '\n');
  return text;
}

constexpr uint32_t kOptionsSize = 59465;
constexpr std::string_view kOptionsStart = "cFEScreen Settings";

struct Section {
  std::string_view button, tab;  // the action / name, and the settings menu's tab
  Label label;
  int page = -1;  // the game's own page (tb2::Page), or -1: only the port's window
};
constexpr Section kSections[] = {
    {"Tb2Graphics", "Graphics", kLabels[1], int(tb2::Page::kGraphics)},
    {"Tb2Controls", "Controls", kLabels[2], int(tb2::Page::kControls)},
    {"Tb2Controller", "Controller", kLabels[3], int(tb2::Page::kController)},
    {"Tb2Keyboard", "Keyboard", kLabels[4], int(tb2::Page::kKeyboard)},
    {"Tb2Players", "Edit Player", kLabels[5], int(tb2::Page::kPlayers)}};

// The menu flow file ("PressStart { ... }" in fecmn.big) says which screens each one
// can open. We let the OPTIONS menu open OptionsVisuals on its own (our pages).
constexpr uint32_t kFlowSize = 9196;
constexpr std::string_view kFlowStart = "PressStart\n{";
std::atomic<bool> g_pages{false};

std::string PatchFlow(std::string_view original) {
  std::string text;  // without the indentation, which makes the room
  for (size_t i = 0; i < original.size(); ++i)
    if ((original[i] != ' ' && original[i] != '\t') || (!text.empty() && text.back() != '\n' &&
                                                       text.back() != ' ' && text.back() != '\t'))
      text += original[i];
  if (!ReplaceOnce(text, "Videos=\">Normal\"\n}\n",
                   "Videos=\">Normal\"\nOptionsVisuals=\">Normal\"\n}\n") ||
      !ReplaceOnce(text, "Videos\n{\nFile=\"mm_videos.txt\"\nMMOptionsMenu=\"<Normal\"\n}\n",
                   "Videos\n{\nFile=\"mm_videos.txt\"\nMMOptionsMenu=\"<Normal\"\n}\n"
                   "OptionsVisuals\n{\nFile=\"optionsvisuals.txt\"\nMMOptionsMenu=\"<Normal\"\n"
                   "OptionsVisuals=\">Normal\"\n}\n") ||
      text.size() > original.size())
    return {};
  text.append(original.size() - text.size(), '\n');
  return text;
}

// Is this inflate for a screen shown inside another (the Settings tabs)? Looks for the
// sub screen manager's loader (0x824AF928) among the callers.
bool InSubScreen(uint8_t* base, uint32_t sp) {
  for (int i = 0; i < 9 && sp; ++i) {
    sp = LoadBE32(GuestPtr(base, sp));
    if (sp && LoadBE32(GuestPtr(base, sp - 8)) == 0x824AF928) return true;
  }
  return false;
}

void RemoveBlocks(std::string& text, std::string_view head) {
  size_t start, end;
  while (FindBlock(text, head, 0, start, end)) text.erase(start, end - start);
}

// The game's glow behind a label is a blurred picture of the word, which ours
// don't have: draw our label again in faint white, on it and just around it,
// fading out on focus as the game's glow does.
std::string LabelGlow(std::string_view label) {
  struct Copy {
    double x, y, alpha;  // offset from the label (parent units), 2 and 4 pixels
  };
  constexpr Copy kCopies[] = {{0, 0, 0.14},
                              {-0.0038, -0.058, 0.055},
                              {0.0038, -0.058, 0.055},
                              {-0.0038, 0.058, 0.055},
                              {0.0038, 0.058, 0.055},
                              {-0.0076, 0, 0.03},
                              {0.0076, 0, 0.03},
                              {0, -0.116, 0.03},
                              {0, 0.116, 0.03}};
  std::string glow = "cFELockBox text_glow_colour\n{\nARMode=\"WidescreenOnly\"\n";
  for (const Copy& c : kCopies) {
    char text[256];
    std::snprintf(text, sizeof(text),
                  "cFEText glow\n{\n%.*s\nFont=\"Bolt25\"\nJustify=\"right\"\n"
                  "X=%.5f\nY=%.5f\nW=0.54739\nH=1.27228\nA=%.3f\n}\n",
                  int(label.size()), label.data(), 0.45034 + c.x, -0.03365 + c.y, c.alpha);
    glow += text;
  }
  for (const char* state : {"focus", "normal"}) {
    const bool focus = state[0] == 'f';
    glow += std::string("cFEAnim ") + state + "\n{\nAnimateA=\"true\"\n" +
            (focus ? "StateFocus" : "StateNormal") + "=\"true\"\ncFEKeyFrame Frame0\n{\n" +
            (focus ? "" : "A=0.00000\n") + "}\ncFEKeyFrame Frame5\n{\nTime=5\n" +
            (focus ? "A=0.00000\n" : "") + "}\n}\n";
  }
  return glow + "}\n";
}

// The OPTIONS menu with our buttons below VIDEOS (StartButton5), as long as
// the original, or "" if the file isn't what we expect. Room comes from hidden
// widgets and the selection's lens flare.
std::string PatchOptionsMenu(std::string_view original) {
  std::string text(original);
  RemoveBlocks(text, "cFEWidget textback_all\n{\n");
  RemoveBlocks(text, "cFEWidget lensflare_main\n{\n");
  const std::string videos = Block(text, "cFEButton StartButton5\n{\n");
  std::string first = Block(text, "cFEButton StartButton0\n{\n");
  if (videos.empty() || first.empty()) return {};
  std::string model = videos;
  // Its glow is a picture of the word VIDEOS.
  RemoveBlocks(model, "cFELockBox text_glow_colour\n{\n");

  std::string added;
  for (size_t i = 0; i < std::size(kSections); ++i) {
    const Section& section = kSections[i];
    const std::string name(section.button);
    const std::string up = i ? std::string(kSections[i - 1].button) : "StartButton5";
    const std::string down = i + 1 < std::size(kSections) ? std::string(kSections[i + 1].button)
                                                          : "StartButton0";
    char y[16];
    std::snprintf(y, sizeof(y), "%.5f", 0.46528 + 0.04861 * double(i + 1));
    std::string button = model;
    if (!ReplaceOnce(button, "cFEButton StartButton5\n", "cFEButton " + name + "\n") ||
        !ReplaceOnce(button, "onUp=\"FOC:StartButton3\"", "onUp=\"FOC:" + up + "\"") ||
        !ReplaceOnce(button, "onDown=\"FOC:StartButton0\"", "onDown=\"FOC:" + down + "\"") ||
        !ReplaceOnce(button, "onSelect=\"FWD:Videos\"", "onSelect=\"ACT:" + name + "\"") ||
        !SetY(button, y))
      return {};
    constexpr std::string_view kVideos = "Text=\"95550 IDS_VIDEO_TITLE\"";
    const std::string label = "Text=\"" + std::to_string(section.label.id) + " " + name + "\"";
    if (button.find(kVideos) == std::string::npos) return {};
    while (ReplaceOnce(button, kVideos, label)) {
    }
    // Before the 4:3 label, where the game's glow sits.
    const size_t at = button.find("cFELockBox standard\n{\n");
    if (at != std::string::npos) button.insert(at, LabelGlow(label));
    added += button;
  }

  std::string last = videos;
  const std::string old_first = first;
  if (!ReplaceOnce(last, "onDown=\"FOC:StartButton0\"",
                   "onDown=\"FOC:" + std::string(kSections[0].button) + "\"") ||
      !ReplaceOnce(first, "onUp=\"FOC:StartButton5\"",
                   "onUp=\"FOC:" + std::string(std::end(kSections)[-1].button) + "\"") ||
      !ReplaceOnce(text, old_first, first) || !ReplaceOnce(text, videos, last + added))
    return {};
  if (text.size() > original.size()) {
    REXLOG_WARN("OPTIONS menu: {} bytes too long", text.size() - original.size());
    return {};
  }
  text.append(original.size() - text.size(), '\n');
  return text;
}

// Xbox Live is gone: the game's strings that name it say "online" instead.
// Whole phrases first, so the sentences still read; then the name alone.
constexpr std::pair<std::string_view, std::string_view> kLiveRenames[] = {
    {"connected to Xbox LIVE", "connected online"},
    {"signed out of Xbox LIVE", "signed out of online play"},
    {"signed out of Xbox Live", "signed out of online play"},
    {"disconnected from Xbox LIVE", "disconnected from online play"},
    {"lost connection with Xbox Live", "lost the online connection"},
    {"access Xbox LIVE", "play online"},
    {"Leaderboards in Xbox LIVE", "online Leaderboards"},
    {"every Xbox LIVE user", "every online player"},
    {"Xbox LIVE match", "online match"},
    {"Xbox LIVE Party", "Online Party"},
    {"XBOX LIVE", "ONLINE"},
    {"Xbox LIVE", "Online"},
    {"Xbox Live", "Online"},
};

// The renamed copy of a guest string (made once per string), or the string
// itself when it doesn't name Xbox Live.
uint32_t RenameXboxLive(uint8_t* base, uint32_t address) {
  const char* text = reinterpret_cast<const char*>(GuestPtr(base, address));
  const std::string_view view(text, strnlen(text, 4096));
  if (view.find("XBOX LIVE") == std::string_view::npos &&
      view.find("Xbox LIVE") == std::string_view::npos &&
      view.find("Xbox Live") == std::string_view::npos)
    return address;
  static std::mutex mutex;
  static std::unordered_map<uint32_t, uint32_t> renamed;
  std::lock_guard lock(mutex);
  if (const auto it = renamed.find(address); it != renamed.end()) return it->second;
  std::string out(view);
  for (const auto& [from, to] : kLiveRenames)
    for (size_t at; (at = out.find(from)) != std::string::npos;) out.replace(at, from.size(), to);
  const uint32_t copy = tb2::GuestHeapAlloc(uint32_t(out.size() + 1));
  if (!copy) return address;
  std::memcpy(GuestPtr(base, copy), out.c_str(), out.size() + 1);
  renamed.emplace(address, copy);
  return copy;
}

// The guest copy of our wording for a string ID (made once per ID), 0 without guest memory.
uint32_t PlayStationText(uint8_t* base, uint32_t id, const char* text) {
  static std::mutex mutex;
  static std::unordered_map<uint32_t, uint32_t> copies;
  std::lock_guard lock(mutex);
  if (const auto it = copies.find(id); it != copies.end()) return it->second;
  const uint32_t size = uint32_t(std::strlen(text) + 1);
  const uint32_t copy = tb2::GuestHeapAlloc(size);
  if (!copy) return 0;
  std::memcpy(GuestPtr(base, copy), text, size);
  copies.emplace(id, copy);
  return copy;
}

}  // namespace

// sub_8240BD00(src, src_size, out_size*, ...) returns the new buffer.
extern "C" REX_FUNC(__imp__sub_8240BD00);
extern "C" REX_FUNC(sub_8240BD00) {
  const uint32_t source = ctx.r3.u32, source_size = ctx.r4.u32, out_size_ptr = ctx.r5.u32;
  const uint32_t stack = ctx.r1.u32;
  // The packed data starts with its unpacked size.
  const uint32_t unpacked =
      source && source_size >= 4 ? LoadBE32(GuestPtr(base, source)) : 0;
  __imp__sub_8240BD00(ctx, base);
  const uint32_t buffer = ctx.r3.u32;
  tb2::RegradeDayLighting(base, source, source_size, buffer);
  tb2::ReplaceButtonIcons(base, source, source_size, buffer);
  // A 64x64 texture and its 48-byte header: maybe a player's "?". The game asks
  // for these without the size back, so it comes from the packed data.
  if (buffer && unpacked == 48 + 64 * 64 * 4) {
    tb2::ReplacePlayerPicture(reinterpret_cast<uint8_t*>(GuestPtr(base, buffer + 48)));
  }
  if (buffer && out_size_ptr)
    tb2::PatchOptionsScreen(base, buffer, LoadBE32(GuestPtr(base, out_size_ptr)),
                            !InSubScreen(base, stack));
  if (buffer && out_size_ptr && LoadBE32(GuestPtr(base, out_size_ptr)) == kFlowSize) {
    char* flow = reinterpret_cast<char*>(GuestPtr(base, buffer));
    if (std::string_view(flow, kFlowStart.size()) == kFlowStart) {
      const std::string patched = PatchFlow(std::string_view(flow, kFlowSize));
      if (patched.size() == kFlowSize) {
        std::memcpy(flow, patched.data(), patched.size());
        g_pages = true;
        REXLOG_INFO("Menu flow: our pages added");
      } else {
        REXLOG_WARN("Menu flow: not as expected, our buttons open the port's window");
      }
    }
  }
  if (buffer && out_size_ptr && LoadBE32(GuestPtr(base, out_size_ptr)) == kOptionsSize) {
    char* screen = reinterpret_cast<char*>(GuestPtr(base, buffer));
    const std::string_view view(screen, kOptionsSize);
    if (view.substr(0, kOptionsStart.size() + 1) == std::string(kOptionsStart) + "\n") {
      const std::string patched = PatchOptionsMenu(view);
      if (patched.size() == kOptionsSize) {
        std::memcpy(screen, patched.data(), patched.size());
        REXLOG_INFO("OPTIONS menu: the port's sections added");
      } else {
        REXLOG_WARN("OPTIONS menu: not as expected, left as it is");
      }
    }
  }
  if (!buffer || !out_size_ptr || LoadBE32(GuestPtr(base, out_size_ptr)) != kTitleSize) return;
  char* text = reinterpret_cast<char*>(GuestPtr(base, buffer));
  if (std::string_view(text, kTitleStart.size()) != kTitleStart) return;
  const std::string patched = PatchMainMenu(std::string_view(text, kTitleSize), tb2::OnlineAvailable());
  if (patched.size() != kTitleSize) {
    REXLOG_WARN("Main menu: title.txt not as expected, left as it is");
    return;
  }
  std::memcpy(text, patched.data(), patched.size());
  REXLOG_INFO("Main menu: EXIT GAME added, ONLINE goes to the game's online menu");
}

// Diagnostics: note which connection message the game asks for while online, so
// a match that drops says why. Each string at most once every 10 seconds.
void LogLinkMessage(uint8_t* base, uint32_t id, uint32_t address) {
  std::string text(reinterpret_cast<const char*>(GuestPtr(base, address)));
  std::string lower = text;
  for (char& c : lower) c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  bool link = false;
  for (const char* word : {"connect", "disconnect", "opponent", "synch", "session", "network"})
    link = link || lower.find(word) != std::string::npos;
  if (!link) return;
  tb2::online::LinkMessage(id);
  static std::mutex mutex;
  static std::unordered_map<uint32_t, std::chrono::steady_clock::time_point> seen;
  std::lock_guard lock(mutex);
  const auto now = std::chrono::steady_clock::now();
  const auto it = seen.find(id);
  if (it != seen.end() && now - it->second < std::chrono::seconds(10)) return;
  seen[id] = now;
  REXLOG_INFO("Online: game message {}: {}", id, text);
}

// sub_824A35D0(table, id): the string for an ID (a guest char*). Our labels,
// the game's own strings with "Xbox LIVE" renamed to online, and with PlayStation button icons
// the ones that name a button (button_icons.h).
extern "C" REX_FUNC(__imp__sub_824A35D0);
extern "C" REX_FUNC(sub_824A35D0) {
  // The rows in Settings > Visuals (native_options.cpp).
  if (const std::string option = tb2::OptionText(ctx.r4.u32); !option.empty()) {
    static std::mutex mutex;
    static std::unordered_map<std::string, uint32_t> made;
    std::lock_guard lock(mutex);
    uint32_t& address = made[option];
    if (!address) {
      address = tb2::GuestHeapAlloc(uint32_t(option.size() + 1));
      if (address) std::memcpy(GuestPtr(base, address), option.c_str(), option.size() + 1);
    }
    ctx.r3.u64 = address;
    return;
  }
  const uint32_t id = ctx.r4.u32;
  size_t index = 0;
  while (index < std::size(kLabels) && kLabels[index].id != id) ++index;
  if (index == std::size(kLabels)) {
    if (tb2::PlayStationIcons()) {
      const uint32_t id = ctx.r4.u32;
      if (const char* text = tb2::PlayStationString(id)) {
        if (const uint32_t copy = PlayStationText(base, id, text)) {
          ctx.r3.u64 = copy;
          return;
        }
      }
    }
    __imp__sub_824A35D0(ctx, base);
    if (ctx.r3.u32) ctx.r3.u64 = RenameXboxLive(base, ctx.r3.u32);
    if (ctx.r3.u32 && tb2::online::Active()) LogLinkMessage(base, id, ctx.r3.u32);
    return;
  }
  static std::atomic<uint32_t> strings[std::size(kLabels)] = {};
  const std::string_view text = kLabels[index].text;
  uint32_t address = strings[index].load();
  if (!address) {
    address = tb2::GuestHeapAlloc(uint32_t(text.size() + 1));
    if (!address) {  // guest address 0 is not ours to write
      REXLOG_WARN("Main menu: no guest memory for the label '{}'", text);
      ctx.r3.u64 = 0;
      return;
    }
    std::memcpy(GuestPtr(base, address), text.data(), text.size());
    *GuestPtr(base, address + uint32_t(text.size())) = 0;
    uint32_t expected = 0;
    if (!strings[index].compare_exchange_strong(expected, address)) {
      tb2::GuestHeapFree(address);
      address = expected;
    }
  }
  ctx.r3.u64 = address;
}

// The title screen's command handler (this, command {type, name hash, ...}).
extern "C" REX_FUNC(__imp__sub_82326E48);
extern "C" REX_FUNC(sub_82326E48) {
  uint8_t* command = GuestPtr(base, ctx.r4.u32);
  if (LoadBE32(command) == kCommandAction) {
    const uint32_t name = LoadBE32(command + 4);
    if (name == NameHash(kRecompOnline)) {
      // Sign in to the stand-in, then this same command goes on as the game's
      // own OnlineMenu action. (Replaying it later from elsewhere crashed: the
      // command points into this call's stack.)
      tb2::StartOnline();
      tb2::online::SignIn(ctx, base);
      StoreBE32(GuestPtr(base, ctx.r4.u32 + 4), NameHash(kOnlineMenu));
      REXLOG_INFO("Main menu: ONLINE -> the game's online menu");
      [[clang::musttail]] return __imp__sub_82326E48(ctx, base);
    }
    if (name == NameHash(kExitGame)) {
      if (g_quit) g_quit();
      ctx.r3.u64 = 1;
      return;
    }
  }
  [[clang::musttail]] return __imp__sub_82326E48(ctx, base);
}

// sub_824AF148(flow, screen name hash, 0): go forward to a screen of the menu flow.
extern "C" REX_FUNC(sub_824AF148);

// The OPTIONS menu's command handler (this, command).
extern "C" REX_FUNC(__imp__sub_822BD428);
extern "C" REX_FUNC(sub_822BD428) {
  const uint8_t* command = GuestPtr(base, ctx.r4.u32);
  if (LoadBE32(command) == kCommandAction) {
    const uint32_t name = LoadBE32(command + 4);
    for (const Section& section : kSections) {
      if (name != NameHash(section.button)) continue;
      if (section.page >= 0 && g_pages.load() && tb2::SetPage(tb2::Page(section.page))) {
        const uint32_t self = ctx.r3.u32;
        ctx.r3.u64 = LoadBE32(GuestPtr(base, self + 4));
        ctx.r4.u64 = NameHash("OptionsVisuals");
        ctx.r5.u64 = 0;
        sub_824AF148(ctx, base);
      } else {
        tb2::OpenSettingsMenu(section.tab);
      }
      ctx.r3.u64 = 1;
      return;
    }
  }
  [[clang::musttail]] return __imp__sub_822BD428(ctx, base);
}

namespace tb2 {

void InitMainMenuEntries(std::function<void()> quit) { g_quit = std::move(quit); }

}  // namespace tb2
