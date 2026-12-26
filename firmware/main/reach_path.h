// Reach: the address of one lookup on a CoreScope server, built from checked values only. The dashboard names a
// lookup and gives a hash, key, list of path codes or name; nothing it gives is copied into the address unless it is
// hex, or a name with every other byte percent-encoded. The same as hoptics-mc's hoptics/net/hx_reachpath.h.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace hxreach
{
inline int hexVal(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

constexpr size_t kReachPath = 480;   // 60 path codes of 3 bytes, with the commas and the address before them
constexpr int kReachHops = 60;

inline bool hexN(const char* s, size_t n) {
  if (!s || strnlen(s, n + 1) != n) return false;
  for (size_t i = 0; i < n; i++) if (hexVal(s[i]) < 0) return false;
  return true;
}

// packet, traces (hash, 16 hex) | hops (codes of 1-3 bytes, commas between) | find (name) | links (key, days 1-7) |
// adverts (key, 64 hex) | observers. False, and out empty, for anything else.
inline bool reachPath(const char* kind, const char* arg, int days, char* out, size_t cap) {
  if (!out || !cap) return false;
  out[0] = 0;
  if (!kind || !arg || cap < kReachPath) return false;
  size_t o = 0;
  const auto put = [&](const char* s) { const size_t n = strlen(s); if (o + n + 1 > cap) return false; memcpy(out + o, s, n + 1); o += n; return true; };
  const auto fail = [&]() { out[0] = 0; return false; };
  if (!strcmp(kind, "packet")) return (hexN(arg, 16) && put("/api/packets?hash=") && put(arg) && put("&limit=1")) || fail();
  if (!strcmp(kind, "traces")) return (hexN(arg, 16) && put("/api/traces/") && put(arg)) || fail();
  if (!strcmp(kind, "adverts")) return (hexN(arg, 64) && put("/api/packets?node=") && put(arg) && put("&type=4&limit=25")) || fail();
  if (!strcmp(kind, "observers")) return (!arg[0] && put("/api/observers")) || fail();
  if (!strcmp(kind, "links")) {
    const char d[2] = {(char)('0' + days), 0};
    return (days >= 1 && days <= 7 && hexN(arg, 64) && put("/api/nodes/") && put(arg) && put("/reach?days=") && put(d)) || fail();
  }
  if (!strcmp(kind, "hops")) {
    if (!put("/api/resolve-hops?hops=")) return fail();
    int codes = 0;
    for (const char* p = arg;;) {
      size_t n = 0;
      while (n < 7 && hexVal(p[n]) >= 0) n++;
      if ((n != 2 && n != 4 && n != 6) || ++codes > kReachHops) return fail();
      char c[8];
      memcpy(c, p, n);
      c[n] = 0;
      if ((codes > 1 && !put(",")) || !put(c)) return fail();
      p += n;
      if (!*p) return true;
      if (*p++ != ',') return fail();
    }
  }
  if (!strcmp(kind, "find")) {
    const size_t n = strnlen(arg, 65);
    if (n < 2 || n > 64 || !put("/api/nodes/search?q=")) return fail();
    for (size_t i = 0; i < n; i++) {
      const uint8_t c = (uint8_t)arg[i];
      if (c < 0x20 || c == 0x7f) return fail();
      const bool plain = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
      const char e[4] = {plain ? (char)c : '%', plain ? '\0' : "0123456789ABCDEF"[c >> 4], "0123456789ABCDEF"[c & 15], 0};
      if (!put(e)) return fail();
    }
    return true;
  }
  return fail();
}
} // namespace hxreach
