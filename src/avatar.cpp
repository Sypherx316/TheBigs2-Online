// thebigs2 - the player picture in the online screens (see avatar.h).
//
// data/frontend/photos.big holds phot<player id>.bct: a 256x256 tiled DXT5
// texture, stored as u32 size (big endian) + zlib.

#include "avatar.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging/log_category.h>

#include "game_settings.h"

namespace tb2 {
namespace {

constexpr uint32_t kSide = 64, kPhotoSide = 256, kHeader = 48;
constexpr size_t kBytes = kSide * kSide * 4;

std::mutex g_mutex;
std::filesystem::path g_root;
std::map<int, std::vector<uint8_t>> g_pictures;  // player id -> A R G B rows (empty: none)

uint32_t Read32(const uint8_t* p) {  // little endian, the .big's table
  return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24;
}

// Where the 360 keeps element (x, y) of a tiled texture `width` elements wide,
// 1 << log2 bytes each (texels, or 4x4 blocks).
uint32_t Tiled(uint32_t x, uint32_t y, uint32_t width, uint32_t log2) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * ((width + 31) >> 5)) << (log2 + 7);
  const uint32_t micro = ((x & 7) + ((y & 0xE) << 2)) << log2;
  const uint32_t o = macro + ((micro & ~0xFu) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return (((o & ~0x1FFu) << 3) + ((y & 16) << 7) + ((o & 0x1C0) << 2) +
          ((((y & 8) >> 2) + (x >> 3)) & 3) * 64 + (o & 0x3F)) >>
         log2;
}

// One DXT5 block into 16 RGBA texels.
void DecodeBlock(const uint8_t* in, uint8_t out[16][4]) {
  int a[8] = {in[0], in[1]};
  for (int i = 1; i < 7; ++i)
    a[i + 1] = a[0] > a[1] ? ((7 - i) * a[0] + i * a[1]) / 7
               : i < 5     ? ((5 - i) * a[0] + i * a[1]) / 5
                           : (i == 5 ? 0 : 255);
  uint64_t alpha = 0;
  for (int i = 0; i < 6; ++i) alpha |= uint64_t(in[2 + i]) << (8 * i);
  int c[4][3];
  for (int k = 0; k < 2; ++k) {
    const int v = in[8 + k * 2] | in[9 + k * 2] << 8;
    c[k][0] = (v >> 11) * 255 / 31;
    c[k][1] = ((v >> 5) & 63) * 255 / 63;
    c[k][2] = (v & 31) * 255 / 31;
  }
  for (int i = 0; i < 3; ++i) {
    c[2][i] = (2 * c[0][i] + c[1][i]) / 3;
    c[3][i] = (c[0][i] + 2 * c[1][i]) / 3;
  }
  const uint32_t bits = Read32(in + 12);
  for (int i = 0; i < 16; ++i) {
    const int* rgb = c[(bits >> (2 * i)) & 3];
    for (int k = 0; k < 3; ++k) out[i][k] = uint8_t(rgb[k]);
    out[i][3] = uint8_t(a[(alpha >> (3 * i)) & 7]);
  }
}

// The photo's compressed entry (size prefix included) in photos.big.
std::vector<uint8_t> ReadPhotoEntry(int id) {
  std::ifstream file(g_root / "data" / "frontend" / "photos.big", std::ios::binary);
  uint8_t head[24];
  if (!file.read(reinterpret_cast<char*>(head), sizeof(head))) return {};
  const uint32_t count = Read32(head + 12);
  if (count > 4096) return {};
  std::vector<uint8_t> table(size_t(count) * 20);
  if (!file.read(reinterpret_cast<char*>(table.data()), table.size())) return {};
  char wanted[24];
  std::snprintf(wanted, sizeof(wanted), "phot%04d.bct", id);
  for (uint32_t i = 0; i < count; ++i) {
    char name[24] = {};
    file.clear();
    file.seekg(Read32(&table[i * 20]));
    file.read(name, sizeof(name) - 1);
    if (std::strcmp(name, wanted) != 0) continue;
    const uint32_t size = Read32(&table[i * 20 + 4]);
    if (size > 0x100000) return {};
    std::vector<uint8_t> data(size + 4);
    file.clear();
    file.seekg(Read32(&table[i * 20 + 8]));
    file.read(reinterpret_cast<char*>(data.data()), data.size());
    data.resize(size_t(file.gcount()));
    return data;
  }
  return {};
}

// DEFLATE (RFC 1951). Small and host-side on purpose: unpacking through the
// game's own functions from inside one of them crashed it.
struct Bits {
  const uint8_t* in;
  size_t size, pos = 0;
  uint32_t held = 0, count = 0;
  bool bad = false;
  uint32_t Get(uint32_t n) {
    while (count < n) {
      if (pos >= size) {
        bad = true;
        return 0;
      }
      held |= uint32_t(in[pos++]) << count;
      count += 8;
    }
    const uint32_t out = held & ((1u << n) - 1);
    held >>= n;
    count -= n;
    return out;
  }
};

// A canonical Huffman code, from the code length of each symbol.
struct Code {
  uint16_t used[16] = {}, symbol[288] = {};
  Code(const uint8_t* lengths, int n) {
    for (int i = 0; i < n; ++i) ++used[lengths[i]];
    used[0] = 0;
    uint16_t at[16] = {};
    for (int i = 1; i < 16; ++i) at[i] = uint16_t(at[i - 1] + used[i - 1]);
    for (int i = 0; i < n; ++i)
      if (lengths[i]) symbol[at[lengths[i]]++] = uint16_t(i);
  }
  int Next(Bits& bits) const {
    int code = 0, first = 0, index = 0;
    for (int length = 1; length < 16; ++length) {
      code |= int(bits.Get(1));
      if (code - first < used[length]) return symbol[index + code - first];
      index += used[length];
      first = (first + used[length]) << 1;
      code <<= 1;
    }
    bits.bad = true;
    return -1;
  }
};

// Exactly `size` bytes, or empty.
std::vector<uint8_t> Inflate(const uint8_t* in, size_t in_size, size_t size) {
  constexpr uint16_t kLength[] = {3,  4,  5,  6,  7,  8,  9,  10,  11,  13,  15,  17,  19,  23, 27,
                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  constexpr uint8_t kLengthBits[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                     2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  constexpr uint16_t kBack[] = {1,    2,    3,    4,    5,    7,     9,     13,    17,   25,
                                33,   49,   65,   97,   129,  193,   257,   385,   513,  769,
                                1025, 1537, 2049, 3073, 4097, 6145,  8193,  12289, 16385, 24577};
  constexpr uint8_t kBackBits[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                   6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  constexpr uint8_t kOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  Bits bits{in, in_size};
  std::vector<uint8_t> out;
  out.reserve(size);
  bool last = false;
  while (!last && !bits.bad) {
    last = bits.Get(1);
    const uint32_t type = bits.Get(2);
    if (type == 0) {  // stored
      bits.held = bits.count = 0;
      const uint32_t n = bits.Get(16);
      bits.Get(16);
      for (uint32_t i = 0; i < n && !bits.bad && out.size() < size; ++i)
        out.push_back(uint8_t(bits.Get(8)));
      continue;
    }
    uint8_t lengths[320] = {};
    int literals = 288, distances = 32;
    if (type == 1) {  // the fixed codes
      for (int i = 0; i < 288; ++i) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
      std::fill(lengths + 288, lengths + 320, uint8_t(5));
    } else if (type == 2) {
      literals = int(bits.Get(5)) + 257;
      distances = int(bits.Get(5)) + 1;
      const int meta = int(bits.Get(4)) + 4;
      uint8_t meta_lengths[19] = {};
      for (int i = 0; i < meta; ++i) meta_lengths[kOrder[i]] = uint8_t(bits.Get(3));
      const Code code(meta_lengths, 19);
      for (int i = 0; i < literals + distances && !bits.bad;) {
        const int s = code.Next(bits);
        if (s < 0) break;
        if (s < 16) {
          lengths[i++] = uint8_t(s);
          continue;
        }
        const uint8_t value = s == 16 && i ? lengths[i - 1] : 0;
        int n = s == 16 ? 3 + int(bits.Get(2)) : s == 17 ? 3 + int(bits.Get(3)) : 11 + int(bits.Get(7));
        while (n-- && i < literals + distances) lengths[i++] = value;
      }
    } else {
      return {};
    }
    const Code literal(lengths, literals), distance(lengths + literals, distances);
    while (!bits.bad) {
      const int s = literal.Next(bits);
      if (s < 0 || s == 256) break;
      if (s < 256) {
        if (out.size() >= size) return {};
        out.push_back(uint8_t(s));
        continue;
      }
      if (s > 285) return {};
      const size_t n = kLength[s - 257] + bits.Get(kLengthBits[s - 257]);
      const int d = distance.Next(bits);
      if (d < 0 || d > 29) return {};
      const size_t back = kBack[d] + bits.Get(kBackBits[d]);
      if (back > out.size() || out.size() + n > size) return {};
      for (size_t i = 0; i < n; ++i) out.push_back(out[out.size() - back]);
    }
  }
  if (bits.bad || out.size() != size) return {};
  return out;
}

// The 64x64 picture of player `id`: head and cap, over the menus' dark blue.
std::vector<uint8_t> MakePicture(int id) {
  const std::vector<uint8_t> entry = ReadPhotoEntry(id);
  if (entry.size() < 8) return {};
  // Past the size and zlib's two header bytes.
  const std::vector<uint8_t> raw =
      Inflate(entry.data() + 6, entry.size() - 6, kHeader + kPhotoSide * kPhotoSide);
  if (raw.empty()) return {};
  constexpr uint32_t kBlocks = kPhotoSide / 4;
  const uint8_t* texture = raw.data() + kHeader;
  std::vector<uint8_t> photo(size_t(kPhotoSide) * kPhotoSide * 4);
  for (uint32_t by = 0; by < kBlocks; ++by)
    for (uint32_t bx = 0; bx < kBlocks; ++bx) {
      const uint8_t* in = texture + Tiled(bx, by, kBlocks, 4) * 16;
      uint8_t block[16], texels[16][4];
      for (int i = 0; i < 16; ++i) block[i] = in[i ^ 1];  // big-endian words
      DecodeBlock(block, texels);
      for (int i = 0; i < 16; ++i)
        std::memcpy(&photo[((by * 4 + i / 4) * kPhotoSide + bx * 4 + i % 4) * 4], texels[i], 4);
    }

  constexpr uint32_t kLeft = 48, kTop = 30, kCrop = 190;
  std::vector<uint8_t> picture(kBytes);
  for (uint32_t y = 0; y < kSide; ++y)
    for (uint32_t x = 0; x < kSide; ++x) {
      uint32_t sum[3] = {}, n = 0;
      for (uint32_t sy = kTop + y * kCrop / kSide; sy < kTop + (y + 1) * kCrop / kSide; ++sy)
        for (uint32_t sx = kLeft + x * kCrop / kSide; sx < kLeft + (x + 1) * kCrop / kSide; ++sx) {
          const uint8_t* p = &photo[(sy * kPhotoSide + sx) * 4];
          const uint32_t back[3] = {38 - 20 * sy / 255, 52 - 28 * sy / 255, 92 - 48 * sy / 255};
          for (int k = 0; k < 3; ++k) sum[k] += (p[k] * p[3] + back[k] * (255 - p[3])) / 255;
          ++n;
        }
      uint8_t* out = &picture[(y * kSide + x) * 4];
      out[0] = 255;
      for (int k = 0; k < 3; ++k) out[1 + k] = uint8_t(sum[k] / std::max(n, 1u));
    }
  return picture;
}

}  // namespace

void SetAvatarGameRoot(const std::filesystem::path& game_root) {
  std::lock_guard lock(g_mutex);
  g_root = game_root;
}

bool DrawPlayerPicture(uint8_t* pixels, int id) {
  if (id <= 0 || id > 9999) return false;
  std::lock_guard lock(g_mutex);
  auto found = g_pictures.find(id);
  if (found == g_pictures.end()) {
    found = g_pictures.emplace(id, MakePicture(id)).first;
    if (found->second.empty()) REXLOG_WARN("Player picture: no photo for player {}", id);
  }
  if (found->second.empty()) return false;
  std::memcpy(pixels, found->second.data(), kBytes);
  return true;
}

int OwnPictureId() { return std::atoi(Settings().avatar_player.Get().c_str()); }

void ReplacePlayerPicture(uint8_t* pixels) {
  uint64_t hash = 0xcbf29ce484222325ull;  // FNV-1a
  for (size_t i = 0; i < kBytes; ++i) hash = (hash ^ pixels[i]) * 0x100000001b3ull;
  // The player slots' "?" (lobby_avatar_none, another texture, stays: it is
  // what a card shows for a player without a picture).
  if (hash != 0x1d6294881071ef34ull) return;
  if (DrawPlayerPicture(pixels, OwnPictureId()))
    REXLOG_INFO("Player picture: player {}", OwnPictureId());
}

}  // namespace tb2
