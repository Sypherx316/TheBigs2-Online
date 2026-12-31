// thebigs2 - remembered OpenJam accounts (see accounts.cpp).
//
// So switching accounts from the Friends window doesn't ask for the password
// every time. Plain text, next to openjam_online.ini, in
// openjam_accounts.ini: a local file, never meant to leave this machine.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tb2::accounts {

struct Saved {
  std::string user, password;
};

std::vector<Saved> List(const std::filesystem::path& dir);
// Adds it, or updates the password if the name (case-insensitive) is already there.
void Remember(const std::filesystem::path& dir, const std::string& user, const std::string& password);
void Forget(const std::filesystem::path& dir, const std::string& user);

}  // namespace tb2::accounts
