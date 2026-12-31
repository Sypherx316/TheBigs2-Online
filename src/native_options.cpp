// thebigs2 - port settings as rows of the game's own Settings screens (native_options.h).
//
// Settings > Visuals is the screen file OptionsVisuals in data/frontend/fecmn.big:
// cFESpinGroup rows (label + list of values), each inside its own cFEWidget. From the main
// menu only the first two are shown; the other eight are Visible="false".
//
// - We clone the FIELDING AID row for each of ours, place it under the visible two, link
//   it into the up / down order and make the panel behind taller. The file has to keep its
//   length: its numbers are rounded to 3 decimals and the hidden rows lose decorations.
// - sub_822FAB80 is the screen's onEnter: it finds each row by the hash of its name, sends
//   selects the profile's value; we select the port's in ours. (It sends message 8, vtable
//   +80, to the rows it hides: not to be sent to ours.)
// - sub_822FAF50 is the screen's command handler: on "SaveOptions" (its onExit) we read
//   our rows back and save the changed ones to thebigs2.toml.
// - Opened on its own the same screen is one of our pages (Graphics, Controls, Controller
//   1-2, Keyboard 1-3, Edit Player 1-2): the game's two rows hidden, ours instead, a background, a title and
//   B to go back. The OPTIONS menu button says which page before opening it (SetPage).
// - Edit Player's rows (keys starting with '@', native_players.cpp) are polled: another team
//   opens the screen again, another player selects his values in the other rows. Saved on
//   leaving the section.
// - LT / RT on a page go to the previous / next section (as the game's tabs), LB / RB turn the pages within one. Saves and opens the screen again.
//   Read
//   from the game's pad reader (sub_824DA080): the screen's onL1 / onR1 did nothing, and its
//   keystroke reader only asks for the keyboard's.
// - A row's widget keeps its value list at +924; the list's +4 is the selected index,
//   set with sub_824AD228(row, index, 0).

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "guest_memory.h"
#include "online.h"
#include "native_options.h"
#include "native_players.h"
#include "settings_menu.h"

namespace {

constexpr uint32_t kVisualsSize = 105295;
constexpr std::string_view kVisualsStart = "cFEScreen OptionsVisuals";

// Our rows, top to bottom: thebigs2.toml keys, shown as the settings menu (F4) has them.
// The first kVisualsRows go on the Visuals tab, the rest on the pages (kPages).
constexpr std::string_view kRows[] = {
    "fullscreen",   "fullscreen_exclusive", "display_resolution", "display_refresh_rate",
    "monitor",      "cursor_timeout",       "aspect_ratio",       "day_lighting",
    "frame_rate",
    "avatar_player",
    "gpu_backend",  "resolution_scale",     "render_target_path_vulkan",
    "anisotropic_override", "scene_msaa",
    "mnk_mode",     "bind_quit",     "bind_settings_menu",
    "padbind_a",    "padbind_b",     "padbind_x",    "padbind_y",
    "padbind_lb",   "padbind_rb",    "padbind_lt",   "padbind_rt",
    "padbind_back", "padbind_start", "padbind_ls",   "padbind_rs",
    "padbind_up",   "padbind_down",  "padbind_left", "padbind_right",
    "keybind_a", "keybind_b", "keybind_x", "keybind_y",
    "keybind_left_shoulder", "keybind_right_shoulder", "keybind_left_trigger", "keybind_right_trigger",
    "keybind_back", "keybind_start", "keybind_lstick_up", "keybind_lstick_down",
    "keybind_lstick_left", "keybind_lstick_right", "keybind_lstick_press", "keybind_rstick_up",
    "keybind_rstick_down", "keybind_rstick_left", "keybind_rstick_right", "keybind_rstick_press",
    "keybind_dpad_up", "keybind_dpad_down", "keybind_dpad_left", "keybind_dpad_right",
    // Edit Player (native_players.h): two pages, each with its own Player row.
    "@team", "@player", "@power", "@contact", "@arm", "@glove", "@speed", "@ability",
    "@player", "@pitch1", "@stars1", "@pitch2", "@stars2", "@pitch3", "@stars3", "@pitch4",
    "@stars4"};
constexpr size_t kVisualsRows = 9;

struct PageRows {
  size_t first, count;
  uint32_t title;  // string ID (main_menu_entry.cpp)
};
// In the order of tb2::Page.
constexpr PageRows kPages[] = {{9, 6, 99010},  {15, 3, 99011}, {18, 8, 99015}, {26, 8, 99016},
                               {34, 8, 99017}, {42, 8, 99018}, {50, 8, 99019},
                               {58, 8, 99023}, {66, 9, 99024}};
static_assert(kPages[8].first + kPages[8].count == std::size(kRows));
// The sections LT / RT go through: their pages in kPages.
struct Group {
  int first, count;
};
constexpr Group kGroups[] = {
    {0, 1}, {1, 1}, {2, 2}, {4, 3}, {7, 2}};

int GroupOf(int page) {
  int g = 0;
  while (page >= kGroups[g].first + kGroups[g].count) ++g;
  return g;
}
std::atomic<int> g_page{0};
std::atomic<uint32_t> g_page_screen{0};  // the open page's screen object, or 0
std::atomic<int> g_turn{0};  // not made yet: LB -1, RB +1, LT -kTab, RT +kTab
constexpr int kTab = 16;

// String IDs globstr.bcs doesn't have: row i's label at kFirstId + kStride i, its values
// after (the longest list, the abilities, has about 80).
constexpr uint32_t kFirstId = 100100;
constexpr uint32_t kStride = 128;

struct Shown {
  std::vector<std::string> literals;
  size_t selected = 0;
};
std::mutex g_mutex;
std::map<uint32_t, std::string> g_texts;
Shown g_rows[std::size(kRows)];

std::string Upper(std::string text) {
  for (char& c : text)
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  return text;
}

std::string RowName(size_t i) { return "tb2row" + std::to_string(i); }

// The game's name hash (sub_823FF9C8).
constexpr uint32_t NameHash(std::string_view s) {
  uint32_t h = 0;
  for (char c : s) h = h * 33 ^ uint32_t(int32_t(static_cast<signed char>(c)));
  return h;
}

uint32_t Load32(uint8_t* base, uint32_t address) {
  const uint8_t* p = GuestPtr(base, address);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// The block "<head>\n{ ... }\n" inside text, as [start, end).
bool FindBlock(std::string_view text, std::string_view head, size_t& start, size_t& end) {
  start = text.find(head);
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

void RemoveBlock(std::string& text, std::string_view head) {
  size_t start, end;
  if (FindBlock(text, head, start, end)) text.erase(start, end - start);
}

bool ReplaceAll(std::string& s, std::string_view from, std::string_view to) {
  size_t count = 0;
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size(), ++count)
    s.replace(at, from.size(), to);
  return count != 0;
}

// Replaces the value of the first "<key>=" line at or after from.
bool SetValue(std::string& s, size_t from, char key, double v) {
  const size_t at = s.find(std::string{'\n', key, '='}, from);
  if (at == std::string::npos) return false;
  const size_t end = s.find('\n', at + 1);
  char value[16];
  std::snprintf(value, sizeof(value), "%.3f", v);
  s.replace(at + 3, end - (at + 3), value);
  return true;
}

// "key=-0.12345" -> "key=-0.123", "key=1.00000" -> "key=1".
std::string Compact(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    size_t end = text.find('\n', i);
    if (end == std::string_view::npos) end = text.size();
    const std::string line(text.substr(i, end - i));
    const size_t eq = line.find('=');
    char* stop = nullptr;
    const double number = eq == std::string::npos ? 0 : std::strtod(line.c_str() + eq + 1, &stop);
    if (stop && !*stop && line.find('.', eq) != std::string::npos) {
      char value[32];
      std::snprintf(value, sizeof(value), "%.3f", number);
      std::string v = value;
      while (v.back() == '0') v.pop_back();
      if (v.back() == '.') v.pop_back();
      if (v == "-0") v = "0";
      out.append(line, 0, eq + 1).append(v);
    } else {
      out += line;
    }
    if (end < text.size()) out += '\n';
    i = end + 1;
  }
  return out;
}

// Moves a row to y (if y >= 0) and sets where up and down lead from it.
bool PlaceRow(std::string& text, const std::string& name, const std::string& up,
              const std::string& down, double y) {
  size_t start, end;
  if (!FindBlock(text, "cFEWidget " + name + "\n{\n", start, end)) return false;
  std::string block = text.substr(start, end - start);
  const size_t spin = block.find("cFESpinGroup " + name + "_spin\n");
  if (spin == std::string::npos) return false;
  for (const auto& [key, target] : {std::pair{"\nonUp=\"", &up}, std::pair{"\nonDown=\"", &down}}) {
    if (target->empty()) continue;
    const size_t at = block.find(key, spin);
    if (at == std::string::npos) return false;
    const size_t value = at + std::strlen(key);
    block.replace(value, block.find('"', value) - value, "FOC:" + *target + "_spin");
  }
  if (y >= 0 && (!SetValue(block, 0, 'Y', 0.0) ||
                 !SetValue(block, block.find("cFESpinGroup "), 'Y', y)))
    return false;
  text.replace(start, end - start, block);
  return true;
}

// The panel behind the rows, made taller.
bool GrowPanel(std::string& text, double extra) {
  for (std::string_view head : {"cFEShape dropshadow\n{\n", "cFEShape backing\n{\n",
                                "cFEBitmap backing2\n{\n"}) {
    size_t start, end;
    if (!FindBlock(text, "cFEWidget card\n{\n", start, end)) return false;
    const size_t at = text.find(head, start);
    const size_t h = at == std::string::npos ? at : text.find("\nH=", at);
    if (h == std::string::npos || h >= end) return false;
    SetValue(text, h, 'H', std::strtod(text.c_str() + h + 3, nullptr) + extra);
  }
  return true;
}

void RemoveDecorations(std::string& text, std::string_view widget) {
  size_t start, end;
  if (!FindBlock(text, "cFEWidget " + std::string(widget) + "\n{\n", start, end)) return;
  std::string block = text.substr(start, end - start);
  RemoveBlock(block, "cFEWidget button_art\n{\n");
  RemoveBlock(block, "cFEWidget lensflare_main\n{\n");
  text.replace(start, end - start, block);
}

// Turns a copy of the FIELDING AID row into our row i (kRows).
bool MakeRow(std::string& copy, size_t i, const tb2::GameRow& row) {
  const uint32_t id = kFirstId + kStride * uint32_t(i);
  std::string values = "Size=" + std::to_string(row.values.size()) + "\n";
  for (size_t k = 0; k < row.values.size(); ++k)
    values += "Text=\"" + std::to_string(id + 1 + k) + " TB2\"\n";
  return ReplaceAll(copy, "cFEWidget fieldingaid\n", "cFEWidget " + RowName(i) + "\n") &&
         ReplaceAll(copy, "cFESpinGroup fieldingaid_spin\n",
                    "cFESpinGroup " + RowName(i) + "_spin\n") &&
         ReplaceAll(copy, "235 IDS_GAMEINFO_FIELDINGAID", std::to_string(id) + " TB2") &&
         ReplaceAll(copy, "Size=2\nText=\"261 IDS_GAMEINFO_ON\"\nText=\"262 IDS_GAMEINFO_OFF\"\n",
                    values);
}

// The game's rows the main menu never shows.
constexpr std::string_view kHiddenRows[] = {"hotcoldzone",    "vectorline", "playernames",
                                            "autoreplayfreq", "overlays",   "battingview",
                                            "fieldingview",   "strikezone"};

// The Graphics page's own background, "SETTINGS" title, silver header and BACK, copied from
// the game's Options screen (mainmenu.big), where the tabs get them from.
constexpr std::string_view kPageChrome = R"tb2(cFEWidget tb2back
{
cFEScreen back
{
Ref="background_flag.txt"
X=0.059
}
}
cFEWidget darkening
{
Y=0.036
cFEBitmap cFEBitmap
{
File="glow_reverse.bct"
R=0
G=0.02
B=0.157
A=0.784
ScaleX=1.5
ScaleY=1.5
}
cFEBitmap cFEBitmap1
{
File="glow_reverse.bct"
R=0
G=0
B=0
A=0.251
ScaleX=1.5
ScaleY=1.5
}
}
cFEWidget title_group
{
X=0.065
Y=0.014
cFEBitmap Bigs2
{
File="thebigs_small.bct"
X=0.141
W=0.156
H=0.139
}
cFEWidget screentitle
{
R=0.745
G=0.784
A=0.588
cFEText title
{
Text="10709 IDS_OPTIONS_SETTINGS"
Font="Bolt20"
X=0.312
Y=0.024
}
cFEBitmap titleline
{
File="bluefade.bct"
X=0.288
Y=0.065
W=0.469
H=0.003
ScaleX=-1
}
}
}
cFEWidget header
{
X=-0.001
Y=0.071
cFEWidget Main_simpleangle
{
X=0.002
Y=-0.05
cFEWidget card
{
X=0.066
Y=0.144
W=0.87
H=0.688
cFEShape backing
{
X=0.159
Y=-0.025
W=0.677
H=0.082
R=0.667
G=0.667
B=0.667
A=0.251
}
cFEBitmap glow
{
File="blueglw0.bct"
TopMask=0.3
BottomMask=0.1
LeftMask=0.3
RightMask=0.1
X=0.047
Y=-0.038
W=0.675
H=0.081
ScaleX=1.67
ScaleY=1.67
}
cFEBitmap whiteline1
{
File="gradientsides.bct"
LeftMask=0.5
RightMask=0.06
X=-0.611
Y=-0.025
W=1.54
H=0.082
A=0.502
}
}
}
}
cFEWidget OptionsMode
{
X=0.244
Y=0.136
W=0.511
H=0.079
cFEText tb2title
{
Text="99010 TB2"
Font="Agency50"
Justify="center"
X=0.353
Y=0.018
W=0.306
H=0.702
R=0
G=0
B=0
ScaleX=0.7
ScaleY=0.7
}
}
cFEWidget Help_Bar
{
Y=0.878
H=0.044
cFEWidget Normal
{
X=0.029
Y=-19.752
H=22.502
cFEWidget leftside
{
X=0.348
Y=0.861
W=0.09
H=0.089
cFEText Back
{
Text="105 IDS_BACK"
Font="Bolt14"
X=0.365
Y=0.344
W=0.504
H=0.359
R=0.745
G=0.784
A=0.588
}
cFEBitmap B_button
{
File="b_button.bct"
X=0.052
Y=0.266
W=0.278
H=0.5
WIISKU="false"
}
}
}
}
)tb2";
// Opened on its own, the game ignores the screen's box (X=0.35 Y=0.23958 W=0.3 H=0.52083)
// and stretches it to the whole screen: so ours is full screen and the box goes inside, placed
// so that the rows fall where the Gameplay tab's do.
constexpr std::string_view kPageBox = "cFEWidget tb2box\n{\nX=0.3535\nY=0.149\nW=0.3\nH=0.52083\n";

// The game's button pictures, placed on the whole screen over the panel.
std::string Picture(const std::string& name, std::string_view file, double x, double y,
                    double w = 0.024, double h = 0.040) {
  char box[64];
  std::snprintf(box, sizeof(box), "X=%.3f\nY=%.3f\nW=%.3f\nH=%.3f\n", x, y, w, h);
  return "cFEBitmap " + name + "\n{\nFile=\"" + std::string(file) + "\"\n" + box + "}\n";
}

// The game's stick and D-pad pictures are plain dark discs: what tells them apart goes on
// top. L / R for the sticks, the rows' small arrow turned for the D-pad.
std::string Marks() {
  std::string out;
  constexpr double kX = 0.482, kFirstY = 0.305, kStep = 0.0406;
  char box[96];
  for (int i = 0; i < 2; ++i) {  // rows 3 and 4
    std::snprintf(box, sizeof(box), "X=%.3f\nY=%.3f\nW=0.024\nH=0.030\n", kX - 0.012,
                  kFirstY + kStep * (2 + i) - 0.015);
    out += "cFEText tb2stick" + std::to_string(i) + "\n{\nText=\"" + std::to_string(99021 + i) +
           " TB2\"\nFont=\"Bolt14\"\nJustify=\"center\"\n" + box + "}\n";
  }
  struct Arrow {
    double dx, dy;
    const char* turn;
  };
  constexpr Arrow kArrows[] = {{0, -0.006, ""},  // up, down, left, right: rows 5 to 8
                               {0, 0.006, "ScaleY=-1\n"},
                               {-0.0035, 0, "RotZ=-1.571\n"},
                               {0.0035, 0, "RotZ=1.571\n"}};
  for (int i = 0; i < 4; ++i) {
    const Arrow& a = kArrows[i];
    std::snprintf(box, sizeof(box), "X=%.3f\nY=%.3f\nW=0.018\nH=0.032\n", kX - 0.009 + a.dx,
                  kFirstY + kStep * (4 + i) - 0.016 + a.dy);
    out += "cFEBitmap tb2arrow" + std::to_string(i) + "\n{\nFile=\"sliderarrow2.bct\"\n" + box +
           a.turn + "}\n";
  }
  return out;
}

// LT and RT at the sides of the title, as on the game's own Settings tabs.
std::string Tabs() {
  return Picture("tb2lt", "LTbutton.bct", 0.293, 0.154, 0.025, 0.048) +
         Picture("tb2rt", "RTbutton.bct", 0.688, 0.154, 0.025, 0.048);
}

// LT / RT, LB / RB "PAGE" next to BACK where a section has pages, and, on the two Controller pages, each row's button. Both
// sticks share a picture, and so do the four D-pad directions: the game has one of each.
std::string Pictures(const PageRows& page) {
  const int group = GroupOf(int(&page - kPages));
  std::string out = "cFEWidget tb2pictures\n{\n" + Tabs();
  if (kGroups[group].count > 1)
    out += Picture("tb2lb", "LBbutton.bct", 0.520, 0.884) +
           Picture("tb2rb", "RBbutton.bct", 0.548, 0.884) +
                    "cFEText tb2pages\n{\nText=\"99020 TB2\"\nFont=\"Bolt14\"\nX=0.578\nY=0.888\n"
                    "W=0.100\nH=0.032\nR=0.745\nG=0.784\nA=0.588\n}\n";
  // In the order of the padbind_* rows.
  constexpr std::string_view kFiles[] = {
      "a_button.bct", "b_button.bct", "x_button.bct", "y_button.bct",
      "LBbutton.bct", "RBbutton.bct", "LTbutton.bct", "RTbutton.bct",
      "butback.bct",  "butstart.bct", "analog.bct",   "analog.bct",
      "dpad.bct",     "dpad.bct",     "dpad.bct",     "dpad.bct"};
  const bool first = page.title == kPages[int(tb2::Page::kController)].title;
  if (first || page.title == kPages[int(tb2::Page::kController2)].title) {
    for (size_t i = 0; i < page.count; ++i)
      out += Picture("tb2pad" + std::to_string(i), kFiles[(first ? 0 : 8) + i], 0.470,
                     0.285 + 0.0406 * double(i));
    if (!first) out += Marks();
  }
  // Each pitch row's button when that player pitches.
  if (page.title == kPages[int(tb2::Page::kPlayers2)].title) {
    for (size_t i = 0; i < 4; ++i)
      out += Picture("tb2pitch" + std::to_string(i), kFiles[i], 0.470,
                     0.285 + 0.0406 * double(1 + 2 * i));
  }
  return out + "}\n";
}

// OptionsVisuals as one of our pages (rows[0] is kRows[page.first]), or "".
std::string PatchPage(std::string_view original, const std::vector<tb2::GameRow>& rows,
                      const PageRows& page) {
  std::string text = Compact(original);
  for (std::string_view name : kHiddenRows) RemoveDecorations(text, name);
  size_t start, end;
  if (!FindBlock(text, "cFEWidget fieldingaid\n{\n", start, end)) return {};
  std::string model = text.substr(start, end - start);
  RemoveBlock(model, "cFEWidget lensflare_main\n{\n");

  std::string added;
  for (size_t i = 0; i < rows.size(); ++i) {
    std::string copy = model;
    if (!MakeRow(copy, page.first + i, rows[i])) return {};
    // Names are longer than the other values: narrower, to stay between the arrows.
    const std::string_view key = kRows[page.first + i];
    if (key == "@team" || key == "@player" || key == "@ability")
      ReplaceAll(copy, "cFETextList options\n{\n", "cFETextList options\n{\nScaleX=0.75\n");
    added += copy;
  }
  // Ours first, so the screen starts on one of them.
  const size_t at = text.find("cFEWidget pitchcursor\n{\n");
  if (at == std::string::npos) return {};
  text.insert(at, added);

  const double kTop = 0.03, kStep = rows.size() > 6 ? 0.078 : 0.098;
  for (size_t i = 0; i < rows.size(); ++i)
    if (!PlaceRow(text, RowName(page.first + i),
                  RowName(page.first + (i + rows.size() - 1) % rows.size()),
                  RowName(page.first + (i + 1) % rows.size()), kTop + kStep * double(i)))
      return {};
  for (std::string_view name : {"pitchcursor", "fieldingaid"}) {
    RemoveDecorations(text, name);
    const std::string head = "cFEWidget " + std::string(name) + "\n{\n";
    const size_t row = text.find(head);
    if (row == std::string::npos) return {};
    text.insert(row + head.size(), "Visible=\"false\"\n");
  }
  if (!GrowPanel(text, 0.66)) return {};

  if (!SetValue(text, 0, 'X', 0) || !SetValue(text, 0, 'Y', 0) || !SetValue(text, 0, 'W', 1) ||
      !SetValue(text, 0, 'H', 1))
    return {};
  if (!FindBlock(text, "cFEWidget main\n{\n", start, end)) return {};
  text.insert(end, "}\n" + Pictures(page));  // closes tb2box; the pictures go over it
  std::string chrome(kPageChrome);
  if (!ReplaceAll(chrome, "99010 TB2", std::to_string(page.title) + " TB2")) return {};
  text.insert(start,
              "onBack=\"BAK:MMOptionsMenu\"\n" + chrome + std::string(kPageBox));

  if (text.size() > original.size()) {
    REXLOG_WARN("Options: the page is {} bytes too long", text.size() - original.size());
    return {};
  }
  text.append(original.size() - text.size(), '\n');
  return text;
}

// OptionsVisuals with our rows, as long as the original, or "" if it isn't as expected.
std::string PatchVisuals(std::string_view original, const std::vector<tb2::GameRow>& rows) {
  std::string text = Compact(original);
  for (std::string_view name : kHiddenRows) RemoveDecorations(text, name);
  size_t start, end;
  if (!FindBlock(text, "cFEWidget fieldingaid\n{\n", start, end)) return {};
  std::string model = text.substr(start, end - start);
  RemoveBlock(model, "cFEWidget lensflare_main\n{\n");

  // With the selection's baseball if it fits, else without it.
  for (bool baseball : {true, false}) {
    if (!baseball) RemoveBlock(model, "cFEWidget button_art\n{\n");
    std::string out = text, added;
    for (size_t i = 0; i < rows.size(); ++i) {
      std::string copy = model;
      if (!MakeRow(copy, i, rows[i])) return {};
      added += copy;
    }
    // After the last of the game's rows, inside the same menu widget.
    if (!FindBlock(out, "cFEWidget strikezone\n{\n", start, end)) return {};
    out.insert(end, added);

    constexpr double kTop = 0.03, kStep = 0.078;
    if (!PlaceRow(out, "pitchcursor", RowName(rows.size() - 1), "", kTop) ||
        !PlaceRow(out, "fieldingaid", "", RowName(0), kTop + kStep))
      return {};
    for (size_t i = 0; i < rows.size(); ++i)
      if (!PlaceRow(out, RowName(i), i ? RowName(i - 1) : "fieldingaid",
                    i + 1 < rows.size() ? RowName(i + 1) : "pitchcursor",
                    kTop + kStep * double(i + 2)))
        return {};
    if (!GrowPanel(out, 0.75)) return {};

    if (out.size() > original.size()) continue;
    out.append(original.size() - out.size(), '\n');
    return out;
  }
  REXLOG_WARN("Options: no room for our rows in Visuals");
  return {};
}

// The screen's row by name (sub_824A17F0 and the cast after it), or 0.
uint32_t FindRow(uint8_t* base, uint32_t screen_object, size_t i) {
  const uint32_t hash = NameHash(RowName(i) + "_spin");
  uint32_t child = Load32(base, Load32(base, screen_object + 4) + 260);
  while (child && Load32(base, child + 32) != hash) child = Load32(base, child + 24);
  return child ? child - 240 : 0;
}

// Saves the rows of the screen that changed.
void SaveRows(uint8_t* base, uint32_t screen_object) {
  for (size_t i = 0; i < std::size(kRows); ++i) {
    if (kRows[i].starts_with('@')) continue;  // PollPlayers
    const uint32_t widget = FindRow(base, screen_object, i);
    const uint32_t list = widget ? Load32(base, widget + 924) : 0;
    if (!list) continue;
    const uint32_t index = Load32(base, list + 4);
    std::string literal;
    {
      std::lock_guard lock(g_mutex);
      if (index >= g_rows[i].literals.size() || index == g_rows[i].selected) continue;
      g_rows[i].selected = index;
      literal = g_rows[i].literals[index];
    }
    tb2::SaveSettingFromGame(kRows[i], literal);
  }
}

}  // namespace

// sub_824AF148(screen, screen name hash, 0): go to a screen of the menu flow.
extern "C" REX_FUNC(sub_824AF148);
// sub_824AD228(row widget, index, 0): select a value of a row.
extern "C" REX_FUNC(sub_824AD228);

// The game's pad reader (user, XINPUT_STATE*), where the menus' buttons come from: notes a
// new press of LB / RB / LT / RT while a page of ours is open.
extern "C" REX_FUNC(__imp__sub_824DA080);
extern "C" REX_FUNC(sub_824DA080) {
  const uint32_t user = ctx.r3.u32, state = ctx.r4.u32;
  __imp__sub_824DA080(ctx, base);
  if (ctx.r3.u32 || !state || user >= 4) return;
  const uint8_t* p = GuestPtr(base, state + 4);  // wButtons
  uint32_t buttons = (uint32_t(p[0]) << 8 | p[1]) & 0x0300;  // LB 0x100, RB 0x200
  if (p[2] > 128) buttons |= 0x10000;                        // bLeftTrigger
  if (p[3] > 128) buttons |= 0x20000;                        // bRightTrigger
  static std::atomic<uint32_t> held[4] = {};
  const uint32_t pressed = buttons & ~held[user].exchange(buttons);
  if (!pressed || !g_page_screen.load()) return;
  g_turn = pressed & 0x20000 ? kTab : pressed & 0x10000 ? -kTab : pressed & 0x0200 ? 1 : -1;
  REXLOG_INFO("Options: turn {} pressed", g_turn.load());
}

namespace {

// Takes what changed in the open Edit Player page's rows. True if the screen has to be
// opened again.
bool PollPlayers(PPCContext& ctx, uint8_t* base, uint32_t screen_object) {
  const int page = g_page.load();
  if (page < int(tb2::Page::kPlayers)) return false;
  const PageRows& rows = kPages[page];
  bool changed = false;
  for (size_t i = rows.first; i < rows.first + rows.count; ++i) {
    const uint32_t widget = FindRow(base, screen_object, i);
    const uint32_t list = widget ? Load32(base, widget + 924) : 0;
    if (!list) continue;
    const uint32_t index = Load32(base, list + 4);
    {
      std::lock_guard lock(g_mutex);
      if (index >= g_rows[i].literals.size() || index == g_rows[i].selected) continue;
      g_rows[i].selected = index;
    }
    changed = true;
    REXLOG_INFO("Edit Player: {} = {}", kRows[i], index);
    if (tb2::native_players::Pick(kRows[i], index)) return true;
  }
  if (!changed) return false;
  // The other rows follow: another player's values, or a pitch's stars.
  const PPCContext saved = ctx;
  for (size_t i = rows.first; i < rows.first + rows.count; ++i) {
    const uint32_t widget = FindRow(base, screen_object, i);
    const size_t selected = tb2::native_players::Row(kRows[i]).selected;
    {
      std::lock_guard lock(g_mutex);
      if (!widget || selected == g_rows[i].selected) continue;
      g_rows[i].selected = selected;
    }
    ctx.r3.u64 = widget;
    ctx.r4.u64 = selected;
    ctx.r5.u64 = 0;
    sub_824AD228(ctx, base);
  }
  ctx = saved;
  return false;
}

// Opens our screen again over itself, as page.
void Reopen(PPCContext& ctx, uint8_t* base, uint32_t self, int page) {
  g_page = page;
  REXLOG_INFO("Options: page {}", page);
  const PPCContext saved = ctx;
  ctx.r3.u64 = Load32(base, self + 4);
  ctx.r4.u64 = NameHash("OptionsVisuals");
  ctx.r5.u64 = 0;
  sub_824AF148(ctx, base);
  ctx = saved;
}

// Makes the page turn noted above, if any, and follows the Edit Player rows.
void TurnPage(PPCContext& ctx, uint8_t* base) {
  const int turn = g_turn.exchange(0);
  if (!g_page_screen.load()) return;
  int page = g_page.load();
  if (PollPlayers(ctx, base, g_page_screen.load())) {
    if (const uint32_t self = g_page_screen.exchange(0)) Reopen(ctx, base, self, page);
    return;
  }
  if (!turn) return;
  int group = GroupOf(page);
  if (turn == kTab || turn == -kTab) {
    constexpr int kCount = int(std::size(kGroups));
    group = (group + (turn > 0 ? 1 : kCount - 1)) % kCount;
    page = kGroups[group].first;
    if (page == int(tb2::Page::kPlayers) && !tb2::native_players::Open()) {
      tb2::OpenSettingsMenu("Edit Player");  // the port's window says why
      return;
    }
  } else {
    const Group& g = kGroups[group];
    if (g.count < 2) return;
    page = g.first + (page - g.first + turn + g.count) % g.count;
  }
  const uint32_t self = g_page_screen.exchange(0);  // one turn per screen
  if (!self) return;
  const PPCContext saved = ctx;
  SaveRows(base, self);
  if (page < int(tb2::Page::kPlayers)) tb2::native_players::Commit();
  ctx = saved;
  Reopen(ctx, base, self, page);
}

}  // namespace

// Where the game drops the pad samples it has dealt with, and its keystroke reader: the
// turn is made from whichever runs.
extern "C" REX_FUNC(__imp__sub_824BAB30);
extern "C" REX_FUNC(sub_824BAB30) {
  __imp__sub_824BAB30(ctx, base);
  TurnPage(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_824DA158);
extern "C" REX_FUNC(sub_824DA158) {
  __imp__sub_824DA158(ctx, base);
  TurnPage(ctx, base);
}

namespace tb2 {

bool SetPage(Page page) {
  if (page >= Page::kPlayers && !native_players::Open()) return false;
  g_page = int(page);
  return true;
}

void PatchOptionsScreen(uint8_t* base, uint32_t buffer, uint32_t size, bool standalone) {
  if (size != kVisualsSize) return;
  char* text = reinterpret_cast<char*>(GuestPtr(base, buffer));
  if (std::string_view(text, kVisualsStart.size()) != kVisualsStart) return;

  const PageRows& page = kPages[g_page.load()];
  std::vector<GameRow> rows;
  {
    std::lock_guard lock(g_mutex);
    const size_t first = standalone ? page.first : 0;
    const size_t last = standalone ? page.first + page.count : kVisualsRows;
    for (size_t i = first; i < last; ++i) {
      GameRow row = kRows[i].starts_with('@') ? native_players::Row(kRows[i])
                                              : ReadSettingForGame(kRows[i]);
      // Linux has no Direct3D 12, so no setting to pick: the row still shows what runs.
      if (row.values.empty() && kRows[i] == "gpu_backend")
        row = {.label = "Graphics API", .values = {"Vulkan"}, .literals = {"\"vulkan\""}};
      if (row.values.empty()) {
        REXLOG_WARN("Options: no setting for {}, the screen is left as it was", kRows[i]);
        return;
      }
      const uint32_t id = kFirstId + kStride * uint32_t(i);
      if (row.values.size() >= kStride) return;
      g_texts[id] = Upper(row.label);
      for (size_t k = 0; k < row.values.size(); ++k) g_texts[id + 1 + uint32_t(k)] = Upper(row.values[k]);
      g_rows[i] = {row.literals, row.selected};
      rows.push_back(std::move(row));
    }
  }
  const std::string_view original(text, size);
  const std::string patched =
      standalone ? PatchPage(original, rows, page) : PatchVisuals(original, rows);
  if (patched.size() != size) {
    REXLOG_WARN("Options: the Visuals screen (standalone {}) is not as expected", standalone);
    return;
  }
  std::memcpy(text, patched.data(), patched.size());
  REXLOG_INFO("Options: {} port rows added to {}", rows.size(),
              standalone ? "a page" : "Settings > Visuals");
}

std::string OptionText(uint32_t id) {
  if (id < kFirstId || id >= kFirstId + kStride * std::size(kRows)) return {};
  std::lock_guard lock(g_mutex);
  const auto it = g_texts.find(id);
  return it == g_texts.end() ? std::string() : it->second;
}

}  // namespace tb2

// onEnter of Settings > Visuals: select the port's values in our rows.
extern "C" REX_FUNC(__imp__sub_822FAB80);
extern "C" REX_FUNC(sub_822FAB80) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_822FAB80(ctx, base);
  const auto result = ctx.r3;
  const PPCContext saved = ctx;
  for (size_t i = 0; i < std::size(kRows); ++i) {
    const uint32_t widget = FindRow(base, self, i);
    if (!widget) continue;
    if (i >= kVisualsRows) {
      g_page_screen = self;
      g_turn = 0;
    }
    size_t selected;
    {
      std::lock_guard lock(g_mutex);
      selected = g_rows[i].selected;
    }
    ctx.r3.u64 = widget;
    ctx.r4.u64 = selected;
    ctx.r5.u64 = 0;
    sub_824AD228(ctx, base);
  }
  ctx = saved;
  ctx.r3 = result;
}

// Command handler of Settings > Visuals and of our pages: save our rows with the game's own.
extern "C" REX_FUNC(__imp__sub_822FAF50);
extern "C" REX_FUNC(sub_822FAF50) {
  if (Load32(base, ctx.r4.u32 + 4) == NameHash("SaveOptions")) {
    uint32_t self = ctx.r3.u32;
    const PPCContext saved = ctx;
    // Still the open page (not a turn, which did this itself): it is being left.
    if (g_page_screen.compare_exchange_strong(self, 0)) {
      PollPlayers(ctx, base, ctx.r3.u32);
      tb2::native_players::Commit();
      ctx = saved;
    }
    SaveRows(base, ctx.r3.u32);
    ctx = saved;
  }
  [[clang::musttail]] return __imp__sub_822FAF50(ctx, base);
}
