// thebigs2 - the saved progress follows the OpenJam account.
//
// The game keeps its saves in <user_root>/<profile>/54540830: the files under
// 00000001/<name>/ and their headers under Headers/00000001/. With an account in
// openjam_online.ini the OpenJam server keeps a copy per account (POST /partida,
// the same service the NBA JAM port uses), so a player can stop on the PC and go
// on with another computer or the console. All the files travel as one bundle.
//
// Before the game starts, whichever side changed since the last time wins,
// counted by server revision and not by any clock. When both did, or a device
// that never synced has progress of its own, the player is asked which one to
// keep. While playing, every new save is uploaded. Nothing local is replaced
// without a copy in <user_root>/sync_backup/, and the server keeps older ones.
//
// Ported from OpenJam's save_sync.cpp (NBA JAM).

#include "save_sync.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <imgui.h>

#include <rex/logging/log_category.h>

#include "app_services.h"
#include "imgui_gamepad.h"
#include "openjam.h"
#include "ui_theme.h"

namespace tb2 {
namespace {

namespace fs = std::filesystem;
namespace th = theme;

// The profile id is the SDK's fixed one, the same on every device.
constexpr const char* kProfile = "B13EBABEBABEBABE";
constexpr const char* kTitle = "54540830";
constexpr const char* kEdition = "the bigs 2";
// What the server asks of a save: this magic, this header size, this name.
constexpr const char* kMagic = "TXT_SAVELOAD";
constexpr const char* kBundle = "TB2SAVE1\n";
constexpr size_t kHeaderSize = 328, kMaxSave = 600000;

struct Local {
  std::string data, hash;  // the bundle; empty without saves
  long long mtime = 0;
  bool found() const { return !data.empty(); }
};

struct Reply {
  int code = 0, rev = 0;
  std::string hash, data;
  long long mtime = 0;
};

enum class Phase { kIdle, kChecking, kAsking, kDone };
enum class Keep { kNone, kAccount, kDevice };

struct Sync {
  fs::path root, title;
  openjam::Account account;
  std::string token;
  int rev = 0;       // server revision this device last agreed with
  std::string hash;  // and the saves it had then

  std::mutex lock;  // phase, answer, the times shown, stop
  std::condition_variable wake;
  Phase phase = Phase::kChecking;
  Keep answer = Keep::kNone;
  long long account_time = 0, device_time = 0;
  bool stop = false;
  std::thread worker;
};

Sync* g_sync = nullptr;  // never destroyed

// ---------------------------------------------------------------- Small tools

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string Hash(const std::string& data) {
  uint64_t h = 14695981039346656037ull;
  for (unsigned char c : data) h = (h ^ c) * 1099511628211ull;
  char text[17];
  std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h));
  return text;
}

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Encode64(const std::string& in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  for (size_t i = 0; i < in.size(); i += 3) {
    uint32_t v = static_cast<unsigned char>(in[i]) << 16;
    if (i + 1 < in.size()) v |= static_cast<unsigned char>(in[i + 1]) << 8;
    if (i + 2 < in.size()) v |= static_cast<unsigned char>(in[i + 2]);
    out += kAlphabet[v >> 18];
    out += kAlphabet[(v >> 12) & 63];
    out += i + 1 < in.size() ? kAlphabet[(v >> 6) & 63] : '=';
    out += i + 2 < in.size() ? kAlphabet[v & 63] : '=';
  }
  return out;
}

std::string Decode64(const std::string& in) {
  std::string out;
  uint32_t v = 0;
  int bits = 0;
  for (char c : in) {
    const char* at = c ? std::char_traits<char>::find(kAlphabet, 64, c) : nullptr;
    if (!at) continue;
    v = (v << 6) | static_cast<uint32_t>(at - kAlphabet);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += static_cast<char>((v >> bits) & 0xFF);
    }
  }
  return out;
}

std::string Quote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
  }
  return out + "\"";
}

bool ReadFile(const fs::path& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream all;
  all << in.rdbuf();
  *out = all.str();
  return !in.bad();
}

// Through a temporary file, so a half-written save never takes the place of a good one.
bool WriteFile(const fs::path& path, const std::string& data) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  fs::path temp = path;
  temp += ".sync";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out.flush()) return false;
  }
  fs::rename(temp, path, ec);
  if (ec) fs::remove(temp, ec);
  return !ec;
}

long long FileTime(const fs::path& path) {
  std::error_code ec;
  const auto when = fs::last_write_time(path, ec);
  if (ec) return 0;
  const auto system = std::chrono::system_clock::now() +
                      std::chrono::duration_cast<std::chrono::system_clock::duration>(
                          when - fs::file_time_type::clock::now());
  return std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count();
}

// ---------------------------------------------------------------- The bundle

// The save files of the title, by their path under it ("/" separated), sorted.
std::map<std::string, fs::path> SaveFiles(const Sync& s) {
  std::map<std::string, fs::path> files;
  for (const char* top : {"00000001", "Headers/00000001"}) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(s.title / top, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code other;
      if (!it->is_regular_file(other) || it->path().extension() == ".sync") continue;
      const std::string name = it->path().lexically_relative(s.title).generic_string();
      files[name] = it->path();
    }
  }
  return files;
}

// Only paths a bundle of ours can hold: nothing that leaves the title's folder.
bool SafeName(const std::string& name) {
  if (name.rfind("00000001/", 0) != 0 && name.rfind("Headers/00000001/", 0) != 0) return false;
  if (name.find_first_of("\\:") != std::string::npos || name.back() == '/') return false;
  return name.find("..") == std::string::npos && name.find("//") == std::string::npos;
}

Local ReadLocal(const Sync& s) {
  Local local;
  std::string data = std::string(kMagic) + kBundle;
  bool any = false;
  for (const auto& [name, path] : SaveFiles(s)) {
    std::string content;
    if (!ReadFile(path, &content)) return {};
    data += "F\t" + name + "\t" + std::to_string(content.size()) + "\n" + content;
    if (name.rfind("00000001/", 0) == 0) {
      any = true;
      local.mtime = (std::max)(local.mtime, FileTime(path));
    }
  }
  if (!any) return {};
  if (data.size() > kMaxSave) {
    static bool said = false;
    if (!said) REXLOG_WARN("sync: the saves are too big for the server ({} bytes)", data.size());
    said = true;
    return {};
  }
  local.hash = Hash(data);
  local.data = std::move(data);
  return local;
}

bool Unpack(const std::string& data, std::map<std::string, std::string>* files) {
  const std::string start = std::string(kMagic) + kBundle;
  if (data.rfind(start, 0) != 0 || data.size() > kMaxSave) return false;
  for (size_t at = start.size(); at < data.size();) {
    const size_t eol = data.find('\n', at);
    const size_t tab = data.find('\t', at + 2);
    if (data.compare(at, 2, "F\t") != 0 || eol == std::string::npos || tab == std::string::npos || tab > eol) {
      return false;
    }
    const std::string name = data.substr(at + 2, tab - at - 2);
    const size_t size = std::strtoul(data.c_str() + tab + 1, nullptr, 10);
    if (!SafeName(name) || size > data.size() - eol - 1) return false;
    (*files)[name] = data.substr(eol + 1, size);
    at = eol + 1 + size;
  }
  return !files->empty();
}

std::string Stamp(long long when, const char* format) {
  const std::time_t t = static_cast<std::time_t>(when);
  char text[32] = "";
  if (const std::tm* tm = std::localtime(&t)) std::strftime(text, sizeof(text), format, tm);
  return text;
}

fs::path BackupDir(const Sync& s, const char* suffix) {
  return s.root / "sync_backup" / (Stamp(std::time(nullptr), "%Y%m%d-%H%M%S") + suffix);
}

// Copies the saves aside. Nothing is replaced unless this worked.
bool Backup(const Sync& s) {
  const auto files = SaveFiles(s);
  if (files.empty()) return true;
  const fs::path to = BackupDir(s, "");
  std::error_code ec;
  for (const auto& [name, path] : files) {
    fs::create_directories((to / name).parent_path(), ec);
    if (!ec) fs::copy_file(path, to / name, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      REXLOG_WARN("sync: could not back up the local save ({}); nothing was replaced", ec.message());
      return false;
    }
  }
  REXLOG_INFO("sync: local save copied to {}", to.string());
  return true;
}

// ---------------------------------------------------------------- The server

bool SignIn(Sync& s) {
  std::string text;
  const int code = openjam::Request(s.account, "/amigos",
                                    "{\"accion\":\"entrar\",\"usuario\":" + Quote(s.account.user) +
                                        ",\"clave\":" + Quote(s.account.password) +
                                        ",\"aparato\":" + Quote(openjam::Device()) + "}",
                                    &text);
  if (code != 200 || text.rfind("T\t", 0) != 0) {
    REXLOG_INFO("sync: could not sign in (HTTP {})", code);
    return false;
  }
  s.token = text.substr(2, text.find('\n') - 2);
  return true;
}

Reply Call(Sync& s, const std::string& action, const std::string& extra = {}) {
  Reply r;
  std::string text;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (s.token.empty() && !SignIn(s)) return r;
    r.code = openjam::Request(s.account, "/partida",
                              "{\"accion\":" + Quote(action) + ",\"token\":" + Quote(s.token) +
                                  ",\"edicion\":" + Quote(kEdition) + extra + "}",
                              &text);
    if (r.code != 401) break;
    s.token.clear();  // the server restarted
  }
  std::istringstream lines(text);
  bool answered = false;
  for (std::string line; std::getline(lines, line);) {
    std::vector<std::string> f(1);
    for (char c : line) {
      if (c == '\t') {
        f.emplace_back();
      } else {
        f.back() += c;
      }
    }
    if (f[0] == "R" && f.size() > 3) {
      answered = true;
      r.rev = std::atoi(f[1].c_str());
      r.hash = f[2];
      r.mtime = std::atoll(f[3].c_str());
    } else if (f[0] == "D" && f.size() > 1) {
      r.data = Decode64(f[1]);
    }
  }
  if (!answered) r.code = 0;  // a server that does not keep saves
  return r;
}

fs::path StateFile(const Sync& s) { return s.root / "sync_state.txt"; }

void SaveState(const Sync& s) {
  WriteFile(StateFile(s), Lower(s.account.user) + "\n" + std::to_string(s.rev) + "\n" + s.hash + "\n");
}

Reply Upload(Sync& s, const Local& p) {
  const std::string name = "PROGRESS " + Stamp(p.mtime, "%Y%m%d%H%M%S");
  return Call(s, "subir",
              ",\"base\":" + std::to_string(s.rev) + ",\"nombre\":" + Quote(name) + ",\"hash\":" + Quote(p.hash) +
                  ",\"fecha\":" + std::to_string(p.mtime) + ",\"datos\":" + Quote(Encode64(p.data)) +
                  ",\"cabecera\":" + Quote(Encode64(std::string(kHeaderSize, '\0'))));
}

// While this device is the one being played, its save is the newest: if another
// one uploaded meanwhile, upload on top (the server keeps theirs too).
void UploadLive(Sync& s, const Local& p) {
  Reply r = Upload(s, p);
  if (r.code == 409) {
    s.rev = r.rev;
    r = Upload(s, p);
  }
  if (r.code != 200) return;
  s.rev = r.rev;
  s.hash = p.hash;
  SaveState(s);
  REXLOG_INFO("sync: progress uploaded (revision {})", r.rev);
}

bool Download(Sync& s) {
  const Reply r = Call(s, "bajar");
  std::map<std::string, std::string> files;
  if (r.code != 200 || !Unpack(r.data, &files)) {
    REXLOG_WARN("sync: could not download the progress (HTTP {})", r.code);
    return false;
  }
  if (!Backup(s)) return false;
  const auto old = SaveFiles(s);
  for (const auto& [name, content] : files) {
    if (!WriteFile(s.title / name, content)) {
      REXLOG_WARN("sync: could not write the downloaded progress");
      return false;
    }
  }
  // only now drop the rest, so the game finds just the account's saves
  for (const auto& [name, path] : old) {
    std::error_code ec;
    if (!files.count(name)) fs::remove(path, ec);
  }
  s.rev = r.rev;
  s.hash = Hash(r.data);
  SaveState(s);
  REXLOG_INFO("sync: progress downloaded (revision {})", r.rev);
  return true;
}

// Before this device's progress goes on top: the account's one, kept here too.
bool KeepAccountCopy(Sync& s) {
  const Reply r = Call(s, "bajar");
  std::map<std::string, std::string> files;
  if (r.code != 200 || !Unpack(r.data, &files)) return false;
  const fs::path to = BackupDir(s, "-account");
  for (const auto& [name, content] : files) {
    if (!WriteFile(to / name, content)) return false;
  }
  return true;
}

// ---------------------------------------------------------------- Start, watch, leave

Keep Ask(Sync& s, long long account_time, long long device_time) {
  std::unique_lock lock(s.lock);
  s.account_time = account_time;
  s.device_time = device_time;
  s.phase = Phase::kAsking;
  s.wake.wait(lock, [&] { return s.stop || s.answer != Keep::kNone; });
  s.phase = Phase::kChecking;
  return s.answer;
}

bool Begin(Sync& s) {
  std::string user, number, hash;
  {
    std::ifstream in(StateFile(s));
    std::getline(in, user);
    std::getline(in, number);
    std::getline(in, hash);
  }
  const bool same = user == Lower(s.account.user);
  if (same) {
    s.rev = std::atoi(number.c_str());
    s.hash = hash;
  }

  const Reply r = Call(s, "estado");
  if (r.code != 200) {
    REXLOG_WARN("sync: the server did not answer (HTTP {}); playing with what is here", r.code);
    return false;
  }

  const Local local = ReadLocal(s);
  const bool synced = same && s.rev > 0;  // this device agreed with the account before
  if (r.rev == 0) {                       // the account has nothing yet
    s.rev = 0;
    if (!user.empty() && !same) {
      REXLOG_INFO("sync: the progress here is another account's; not syncing");
      return false;
    }
    if (local.found()) UploadLive(s, local);
  } else if (!local.found()) {
    if (!SaveFiles(s).empty()) return false;  // saves we can't read or send: leave them
    if (!Download(s)) return false;
  } else if (local.hash == r.hash) {
    s.rev = r.rev;
    s.hash = local.hash;
  } else if (synced && (r.rev == s.rev || r.hash == s.hash)) {  // only this device changed
    s.rev = r.rev;
    UploadLive(s, local);
  } else if (synced && local.hash == s.hash) {  // only the account changed
    if (!Download(s)) return false;
  } else {
    const Keep keep = Ask(s, r.mtime, local.mtime);
    REXLOG_INFO("sync: two different saves; {}", keep == Keep::kAccount  ? "the account's one was chosen"
                                                 : keep == Keep::kDevice ? "this device's one was chosen"
                                                                         : "no answer");
    if (keep == Keep::kAccount) {
      if (!Download(s)) return false;  // uploading now could bury the account's progress
    } else if (keep == Keep::kDevice) {
      if (!KeepAccountCopy(s)) {
        REXLOG_WARN("sync: could not keep a copy of the account's progress; nothing was replaced");
        return false;
      }
      s.rev = r.rev;
      s.hash = r.hash;  // until the upload is through, this device counts as the changed one
      UploadLive(s, local);
    } else {
      return false;
    }
  }
  SaveState(s);
  return true;
}

void Work(Sync* s) {
  const bool ok = Begin(*s);
  std::unique_lock lock(s->lock);
  s->phase = Phase::kDone;
  if (!ok) return;  // next launch tries again
  std::string seen;  // two equal looks, so a file the game is still writing is left alone
  for (;;) {
    const bool leaving = s->wake.wait_for(lock, std::chrono::seconds(3), [s] { return s->stop; });
    lock.unlock();
    // Another account or another device took over: this one stops, and the next
    // launch asks again.
    if (Lower(openjam::Saved().user) != Lower(s->account.user)) {
      std::error_code ec;
      fs::remove(StateFile(*s), ec);
      return;
    }
    if (openjam::Get().elsewhere) return;
    const Local p = ReadLocal(*s);
    if (p.found() && p.hash != s->hash && (leaving || p.hash == seen)) UploadLive(*s, p);
    seen = p.hash;
    if (leaving) return;
    lock.lock();
  }
}

// ---------------------------------------------------------------- The question

class SaveDialog final : public Dialog {
 protected:
  void OnDraw(ImGuiIO& io) override {
    gamepads_.Feed(io);
    Sync& s = *g_sync;
    Phase phase;
    long long account_time, device_time;
    {
      std::lock_guard lock(s.lock);
      phase = s.phase;
      account_time = s.account_time;
      device_time = s.device_time;
    }
    if (phase == Phase::kDone) return Close();

    const float scale = (std::min)(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f);
    const float ox = (io.DisplaySize.x - 1280.0f * scale) * 0.5f, oy = (io.DisplaySize.y - 720.0f * scale) * 0.5f;
    const auto at = [&](float x, float y) { return ImVec2(ox + x * scale, oy + y * scale); };
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 8, 8, 250));
    const auto text = [&](th::Face face, float size, float x, float y, ImU32 color, const std::string& t) {
      th::DrawLabel(dl, face, size * 1.25f * scale, at(x, y), color, t, 0.5f);
    };
    constexpr ImU32 kName = IM_COL32(232, 232, 232, 255), kQuiet = IM_COL32(154, 154, 154, 255),
                    kAccent = IM_COL32(95, 208, 122, 255);
    if (phase != Phase::kAsking) {
      since_ = 0.0;
      text(th::Face::kDisplay, 26, 640, 340, kName, "Checking your saved progress...");
      return;
    }
    if (since_ == 0.0) since_ = ImGui::GetTime();

    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, false)) {
      chosen_ = 0;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false)) {
      chosen_ = 1;
    }
    // Not in the first moment: a button pressed on the screen before must not answer.
    const bool confirm = ImGui::GetTime() - since_ > 0.8 &&
                         (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                          ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                          ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false));

    text(th::Face::kDisplay, 34, 640, 110, kName, "WHICH PROGRESS DO YOU WANT TO KEEP?");
    text(th::Face::kText, 18, 640, 170, kQuiet, s.account.user + ", your account and this device have different saves.");
    text(th::Face::kText, 18, 640, 198, kQuiet, "The one you do not choose is kept as a backup.");
    for (int i = 0; i < 2; ++i) {
      const float x = i ? 665.0f : 255.0f;
      const bool here = chosen_ == i;
      dl->AddRectFilled(at(x, 260), at(x + 360, 500), here ? IM_COL32(30, 50, 37, 255) : IM_COL32(28, 28, 28, 255),
                        8.0f * scale);
      dl->AddRect(at(x, 260), at(x + 360, 500), here ? kAccent : IM_COL32(68, 68, 68, 255), 8.0f * scale, 0,
                  (here ? 3.0f : 1.0f) * scale);
      text(th::Face::kDisplay, 30, x + 180, 300, here ? kAccent : kName, i ? "THIS DEVICE" : "ACCOUNT");
      text(th::Face::kText, 17, x + 180, 372, kQuiet, i ? "Saved on this device" : "Saved on the OpenJam server");
      text(th::Face::kText, 20, x + 180, 412, kName, Stamp(i ? device_time : account_time, "%Y-%m-%d  %H:%M"));
    }
    text(th::Face::kText, 16, 640, 640, kQuiet, "Left / Right: pick one     A / Cross / Enter: confirm");

    if (confirm) {
      std::lock_guard lock(s.lock);
      s.answer = chosen_ ? Keep::kDevice : Keep::kAccount;
      s.phase = Phase::kChecking;
      s.wake.notify_all();
    }
  }

 private:
  int chosen_ = 0;
  double since_ = 0.0;
  ImGuiGamepads gamepads_;
};

}  // namespace

void SaveSyncStart(const fs::path& user_root) {
  if (g_sync || user_root.empty()) return;
  const openjam::Account account = openjam::Saved();
  if (account.user.empty() || account.password.empty() || account.server.empty()) return;
  if (!UI() || UI()->IsHeadless()) return;
  g_sync = new Sync;
  g_sync->account = account;
  g_sync->root = user_root;
  g_sync->title = user_root / kProfile / kTitle;
  g_sync->worker = std::thread(Work, g_sync);
  ShowDialog(new SaveDialog);
}

bool SaveSyncBusy() {
  if (!g_sync) return false;
  std::lock_guard lock(g_sync->lock);
  return g_sync->phase != Phase::kDone;
}

void SaveSyncStop() {
  Sync* s = g_sync;
  if (!s || !s->worker.joinable()) return;
  {
    std::lock_guard lock(s->lock);
    s->stop = true;
  }
  s->wake.notify_all();
  s->worker.join();
}

}  // namespace tb2
