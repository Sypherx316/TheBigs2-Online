// thebigs2 - Edit Player as rows of the game's screens (native_players.h).

#include "native_players.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>

#include "app_services.h"
#include "player_db.h"

namespace tb2::native_players {
namespace {

using players::Stats;

// A list of players on the Player row: a team, or part of one too long for a row.
struct List {
  std::string name;
  std::vector<int> players;
};
constexpr size_t kListMax = 40;

players::Database g_db;
std::vector<List> g_lists;
size_t g_list = 0, g_player = 0;  // picked
std::map<int, Stats> g_pending;

int Current() { return g_lists[g_list].players[g_player]; }

Stats CurrentStats() {
  const auto it = g_pending.find(Current());
  return it != g_pending.end() ? it->second : g_db.Saved(Current());
}

// "@pitch3" -> 2, "@stars1" -> 0; -1 if key isn't prefix and a slot number.
int Slot(std::string_view key, std::string_view prefix) {
  if (key.size() != prefix.size() + 1 || !key.starts_with(prefix)) return -1;
  const int slot = key.back() - '1';
  return slot >= 0 && slot < players::kPitchSlots ? slot : -1;
}

int RatingOf(std::string_view key) {
  constexpr std::string_view kKeys[players::kRatingCount] = {"@power", "@contact", "@arm",
                                                             "@glove", "@speed"};
  for (int i = 0; i < players::kRatingCount; ++i)
    if (key == kKeys[i]) return i;
  return -1;
}

void Add(GameRow& row, std::string value) {
  row.literals.push_back(value);
  row.values.push_back(std::move(value));
}

// Stars 1 to 5, then legendary.
void AddRatings(GameRow& row) {
  for (int i = 1; i < players::kMaxRating; ++i)
    Add(row, std::to_string(i) + (i == 1 ? " star" : " stars"));
  Add(row, "Legendary");
}

}  // namespace

bool Open() {
  rex::kernel::TitleRuntime* title = Title();
  if (!title) return false;
  std::string error;
  g_lists.clear();
  if (!g_db.Load(title->GetTitlePaths().game_root.Get(), &error)) {
    REXLOG_WARN("Edit Player: {}", error);
    g_pending.clear();
    return false;
  }
  for (const players::Team& team : g_db.teams()) {
    const size_t parts = (team.players.size() + kListMax - 1) / kListMax;
    for (size_t part = 0; part < parts; ++part) {
      List list{team.name, {}};
      if (parts > 1) list.name += " " + std::to_string(part + 1);
      const size_t first = part * kListMax;
      list.players.assign(team.players.begin() + first,
                          team.players.begin() + std::min(first + kListMax, team.players.size()));
      g_lists.push_back(std::move(list));
    }
  }
  if (g_lists.empty()) return false;
  if (g_list >= g_lists.size()) g_list = 0;
  if (g_player >= g_lists[g_list].players.size()) g_player = 0;
  return true;
}

GameRow Row(std::string_view key) {
  GameRow row;
  if (g_lists.empty()) return row;
  if (key == "@team") {
    row.label = "Team";
    for (const List& list : g_lists) Add(row, list.name);
    row.selected = g_list;
    return row;
  }
  if (key == "@player") {
    row.label = "Player";
    for (int index : g_lists[g_list].players) {
      const players::Player& p = g_db.players()[index];
      Add(row, p.Name() + " - " + p.Position());
    }
    row.selected = g_player;
    return row;
  }
  const Stats st = CurrentStats();
  if (const int k = RatingOf(key); k >= 0) {
    row.label = players::kRatingNames[k];
    AddRatings(row);
    row.selected = size_t(std::clamp(int(st.rating[k]), 1, players::kMaxRating) - 1);
  } else if (key == "@ability") {
    row.label = "Ability";
    const int count = std::max(1, g_db.ability_count());
    for (int code = 0; code < count; ++code) Add(row, g_db.AbilityName(code));
    if (st.ability >= count) Add(row, g_db.AbilityName(st.ability));
    row.selected = std::min<size_t>(st.ability, row.values.size() - 1);
  } else if (const int k = Slot(key, "@pitch"); k >= 0) {
    row.label = "Pitch " + std::to_string(k + 1);
    for (const char* name : players::kPitchNames) Add(row, name);
    if (st.pitch_type[k] >= players::kPitchTypeCount)
      Add(row, "Pitch " + std::to_string(st.pitch_type[k]));
    row.selected = std::min<size_t>(st.pitch_type[k], row.values.size() - 1);
  } else if (const int k = Slot(key, "@stars"); k >= 0) {
    row.label = "Pitch " + std::to_string(k + 1) + " stars";
    Add(row, "-");
    AddRatings(row);
    row.selected = std::min<size_t>(st.pitch_rating[k], players::kMaxRating);
  }
  return row;
}

bool Pick(std::string_view key, size_t index) {
  if (g_lists.empty()) return false;
  if (key == "@team") {
    if (index >= g_lists.size() || index == g_list) return false;
    g_list = index;
    g_player = 0;
    return true;
  }
  if (key == "@player") {
    if (index < g_lists[g_list].players.size()) g_player = index;
    return false;
  }
  Stats st = CurrentStats();
  if (const int k = RatingOf(key); k >= 0) {
    st.rating[k] = uint8_t(std::clamp(int(index) + 1, 1, players::kMaxRating));
  } else if (key == "@ability") {
    if (int(index) < g_db.ability_count()) st.ability = uint8_t(index);
  } else if (const int k = Slot(key, "@pitch"); k >= 0) {
    if (index >= size_t(players::kPitchTypeCount)) return false;
    st.pitch_type[k] = uint8_t(index);
    if (!index) st.pitch_rating[k] = 0;  // no pitch, no rating
    else if (!st.pitch_rating[k]) st.pitch_rating[k] = 3;
  } else if (const int k = Slot(key, "@stars"); k >= 0) {
    if (st.pitch_type[k])
      st.pitch_rating[k] = uint8_t(std::clamp(int(index), 1, players::kMaxRating));
  } else {
    return false;
  }
  if (st == g_db.Saved(Current())) g_pending.erase(Current());
  else g_pending[Current()] = st;
  return false;
}

void Commit() {
  if (g_pending.empty() || !g_db.loaded()) return;
  const std::vector<std::pair<int, Stats>> changes(g_pending.begin(), g_pending.end());
  std::string message;
  if (g_db.Save(changes, &message)) g_pending.clear();
  REXLOG_INFO("Edit Player: {}", message);
}

}  // namespace tb2::native_players
