/**
 * @file    platform/ps5_libc.cpp
 * @brief   libc functions the PS5's modules do not export to a title and the
 *          PS5 platform layer does not supply, but that linked code names
 *          (adapted from rebluePS5 (BSD-3, ps5/LICENSE.rebluePS5)). ps5/link-title.sh
 *          keeps these names local.
 * @license BSD 3-Clause License
 */
#include <rex/platform.h>

#if REX_PLATFORM_PS5

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

extern "C" {

int ffs(int value) {
  return __builtin_ffs(value);
}

// FFmpeg's avpriv_tempfile without mkstemp; the XMA decoder never asks for a
// temporary file, and a failure here is reported, not fatal.
char *tempnam(const char *, const char *) {
  errno = ENOSYS;
  return nullptr;
}

// Only libkernel_sys exports pathconf, which a title does not load (its import
// would be null). libc++'s filesystem asks it for name and path lengths; the
// console's filesystems take FreeBSD's limits.
// The SDK's STFS/SVOD reader (Xbox content packages) converts their UTC
// timestamps with it.
time_t timegm(struct tm *tm) {
  // Normalise the month into the year, then count days from 1970-01-01
  // (Howard Hinnant's days_from_civil).
  long long year = 1900LL + tm->tm_year + tm->tm_mon / 12;
  int month = tm->tm_mon % 12;
  if (month < 0) {
    month += 12;
    --year;
  }
  const unsigned m = unsigned(month) + 1;
  year -= m <= 2;
  const long long era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = unsigned(year - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const long long days = era * 146097 + doe - 719468 + (tm->tm_mday - 1);
  return time_t(days * 86400 + tm->tm_hour * 3600LL + tm->tm_min * 60LL + tm->tm_sec);
}

// The SDK's crash handler names its backtrace frames. The console has no
// symbol table to offer, so each frame is its address (the log's base address
// turns them into offsets). One malloc'd block, as glibc's: free() it whole.
char **backtrace_symbols(void *const *frames, int count) {
  if (count <= 0)
    return nullptr;
  constexpr size_t kLine = 2 + 16 + 1;
  auto *block = static_cast<char *>(std::malloc(size_t(count) * (sizeof(char *) + kLine)));
  if (!block)
    return nullptr;
  auto **lines = reinterpret_cast<char **>(block);
  char *text = block + size_t(count) * sizeof(char *);
  for (int i = 0; i < count; ++i) {
    lines[i] = text + size_t(i) * kLine;
    std::snprintf(lines[i], kLine, "0x%016llx", (unsigned long long)uintptr_t(frames[i]));
  }
  return lines;
}

// A title cannot start processes or own a terminal. SDL's process API asks and handles
// the failure. isatty only decides whether the log is coloured.
pid_t fork(void) {
  errno = ENOSYS;
  return -1;
}

pid_t setsid(void) {
  errno = EPERM;
  return -1;
}

int isatty(int) {
  errno = ENOTTY;
  return 0;
}

long pathconf(const char *, int name) {
  switch (name) {
  case _PC_NAME_MAX:
    return 255;
  case _PC_PATH_MAX:
    return 1024;
  case _PC_LINK_MAX:
    return 32767;
  default:
    errno = EINVAL;
    return -1;
  }
}

// getaddrinfo/freeaddrinfo: both the stock libc one and the SDK's own
// ps5_getaddrinfo are routed to a system module a title cannot load, so they
// always return EAI_FAIL, even for a numeric address (measured on console:
// code 4 for "203.0.113.5"). Every caller in this game only ever resolves
// a literal IPv4 address or "localhost" (never a real hostname), so this
// parses that itself instead of going through that module. ai_family must be
// unset or AF_INET; a real hostname still fails, as before this replaced it.
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **result) {
  if (hints && hints->ai_family != AF_INET && hints->ai_family != AF_UNSPEC)
    return EAI_FAMILY;
  if (!node)
    return EAI_NONAME;
  unsigned a = 0, b = 0, c = 0, d = 0;
  char extra = 0;
  if (std::strcmp(node, "localhost") == 0) {
    a = 127;
    d = 1;
  } else if (std::sscanf(node, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 ||
             c > 255 || d > 255) {
    return EAI_NONAME;
  }
  long port = 0;
  if (service && *service) {
    char *end = nullptr;
    port = std::strtol(service, &end, 10);
    if (!end || *end || port < 0 || port > 65535)
      return EAI_SERVICE;
  }
  auto *storage = static_cast<unsigned char *>(std::malloc(sizeof(addrinfo) + sizeof(sockaddr_in)));
  if (!storage)
    return EAI_MEMORY;
  auto *info = reinterpret_cast<addrinfo *>(storage);
  auto *addr = reinterpret_cast<sockaddr_in *>(storage + sizeof(addrinfo));
  std::memset(info, 0, sizeof(*info));
  std::memset(addr, 0, sizeof(*addr));
  addr->sin_family = AF_INET;
  addr->sin_port = htons(uint16_t(port));
  addr->sin_addr.s_addr = htonl((a << 24) | (b << 16) | (c << 8) | d);
  info->ai_family = AF_INET;
  info->ai_socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM;
  info->ai_protocol = hints && hints->ai_protocol
                           ? hints->ai_protocol
                           : (info->ai_socktype == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP);
  info->ai_addrlen = sizeof(*addr);
  info->ai_addr = reinterpret_cast<sockaddr *>(addr);
  *result = info;
  return 0;
}

void freeaddrinfo(addrinfo *result) {
  std::free(result);
}
}

#endif // REX_PLATFORM_PS5
