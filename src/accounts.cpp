// thebigs2 - remembered OpenJam accounts (see accounts.h).

#include "accounts.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>
#include <utility>

namespace tb2::accounts {
namespace {

std::filesystem::path FilePath(const std::filesystem::path& dir) { return dir / "openjam_accounts.ini"; }

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool Same(const std::string& a, const std::string& b) { return Lower(a) == Lower(b); }

// Temp file + rename, so a crash mid-write never leaves a half-written list.
void WriteAll(const std::filesystem::path& dir, const std::vector<Saved>& list) {
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const auto path = FilePath(dir);
  auto temp = path;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::trunc);
    for (const Saved& a : list) out << a.user << '\t' << a.password << '\n';
    if (!out) return;
  }
  std::filesystem::rename(temp, path, ec);
}

}  // namespace

std::vector<Saved> List(const std::filesystem::path& dir) {
  std::vector<Saved> list;
  std::ifstream in(FilePath(dir));
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto tab = line.find('\t');
    if (tab == std::string::npos) continue;
    Saved a{line.substr(0, tab), line.substr(tab + 1)};
    if (!a.user.empty()) list.push_back(std::move(a));
  }
  return list;
}

void Remember(const std::filesystem::path& dir, const std::string& user, const std::string& password) {
  if (user.empty()) return;
  std::vector<Saved> list = List(dir);
  bool found = false;
  for (Saved& a : list) {
    if (Same(a.user, user)) {
      a.user = user;
      a.password = password;
      found = true;
    }
  }
  if (!found) list.push_back({user, password});
  WriteAll(dir, list);
}

void Forget(const std::filesystem::path& dir, const std::string& user) {
  std::vector<Saved> list = List(dir);
  std::erase_if(list, [&](const Saved& a) { return Same(a.user, user); });
  WriteAll(dir, list);
}

}  // namespace tb2::accounts
