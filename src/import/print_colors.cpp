#include "print_colors.h"

#include <algorithm>
#include <cmath>

namespace pp {
Color fromCmyk(float c, float m, float y, float k) {
  // Ink on paper, by mixing what the 16 full-strength overprints look like.
  static const unsigned char ink[16][3] = {{255, 255, 255}, {0, 174, 239}, {236, 0, 140}, {46, 49, 146}, {255, 242, 0}, {0, 166, 81}, {237, 28, 36}, {54, 54, 57},
                                           {35, 31, 32}, {0, 18, 25}, {32, 0, 11}, {8, 6, 18}, {28, 26, 0}, {0, 19, 7}, {27, 2, 0}, {0, 0, 0}};
  c = clamp01(c), m = clamp01(m), y = clamp01(y), k = clamp01(k);
  float out[3] = {};
  for (int i = 0; i < 16; i++) {
    const float w = (i & 1 ? c : 1 - c) * (i & 2 ? m : 1 - m) * (i & 4 ? y : 1 - y) * (i & 8 ? k : 1 - k);
    for (int j = 0; j < 3; j++) out[j] += w * ink[i][j] / 255;
  }
  return {out[0], out[1], out[2], 1};
}
Color fromLab(float l, float a, float b) {
  const float fy = (l + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
  auto f = [](float t) { return t > 6.f / 29 ? t * t * t : 3 * 36.f / 841 * (t - 4.f / 29); };
  const float x = 0.9643f * f(fx), y = f(fy), z = 0.8251f * f(fz);  // D50
  auto g = [](float v) { v = clamp01(v); return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; };
  return {g(3.1339f * x - 1.6169f * y - 0.4906f * z), g(-0.9788f * x + 1.9161f * y + 0.0335f * z), g(0.0719f * x - 0.2290f * y + 1.4052f * z), 1};
}

std::shared_ptr<const Stops> sampleStops(const std::function<Color(float)>& color, const std::vector<float>& edges, bool before, bool after) {
  std::vector<float> at;
  for (int i = 0; i <= 32; i++) at.push_back(i / 32.f);
  for (float e : edges)
    if (e > 0 && e < 1 && at.size() < 300) at.push_back(std::max(0.f, e - 1e-5f)), at.push_back(std::min(1.f, e + 1e-5f));
  std::sort(at.begin(), at.end());
  std::vector<Stops::Stop> all;
  for (float t : at) all.push_back({t, color(t)});
  auto out = std::make_shared<Stops>();
  auto& keep = out->list;
  size_t from = 0;
  keep.push_back(all[0]);
  while (from + 1 < all.size()) {
    size_t to = from + 1;  // as far as a straight line still gives the same colors
    for (size_t k = from + 2; k < all.size(); k++) {
      bool straight = true;
      for (size_t i = from + 1; i < k && straight; i++) {
        const float w = (all[i].at - all[from].at) / std::max(1e-9f, all[k].at - all[from].at);
        const Color c = lerp(all[from].color, all[k].color, w), d = all[i].color;
        straight = std::max({std::fabs(c.r - d.r), std::fabs(c.g - d.g), std::fabs(c.b - d.b)}) < 0.012f;
      }
      if (!straight) break;
      to = k;
    }
    keep.push_back(all[to]), from = to;
  }
  // Where the gradient doesn't carry on past its end there is nothing.
  auto clear = [](Stops::Stop s) { return s.color.a = 0, s; };
  if (!before) keep.insert(keep.begin(), clear(keep.front()));
  if (!after) keep.push_back(clear(keep.back()));
  return out;
}
static Paint withStops(Paint::Kind kind, std::shared_ptr<const Stops> s, const Mat& place) {
  Paint p;
  p.kind = kind, p.a = s->list.front().color, p.b = s->list.back().color;
  p.stops = std::move(s), p.place = place;
  return p;
}
Paint straightGradient(const Mat& m, Vec2 a, Vec2 b, const std::function<Color(float)>& color, const std::vector<float>& edges, bool before, bool after) {
  const Vec2 d = b - a;
  if (length(d) < 1e-9f) return {Paint::Solid, color(1), color(1)};
  return withStops(Paint::Linear, sampleStops(color, edges, before, after), m * Mat{d.x, d.y, -d.y, d.x, a.x, a.y});
}
Paint roundGradient(const Mat& m, Vec2 c0, float r0, Vec2 c1, float r1, const std::function<Color(float)>& color, std::vector<float> edges, bool before, bool after, ArtBuilder& b) {
  auto shade = color;
  if (r0 > r1) {  // inside out
    std::swap(r0, r1), std::swap(c0, c1), std::swap(before, after);
    shade = [color](float t) { return color(1 - t); };
    for (float& e : edges) e = 1 - e;
  }
  if (!(r1 > 1e-9f)) return {Paint::Solid, color(1), color(1)};
  if (length(c1 - c0) > r1 * 0.05f) b.note("Off-center round gradients are centered.");
  const float in = clamp01(r0 / r1);
  auto s = std::make_shared<Stops>(*sampleStops(shade, edges, before || in < 1e-4f, after));
  for (auto& k : s->list) k.at = in + (1 - in) * k.at;
  return withStops(Paint::Radial, s, m * Mat{r1, 0, 0, r1, c1.x, c1.y});
}

// --- unpacking --------------------------------------------------------------------
namespace {
struct Bits {
  const std::string& s;
  size_t at;
  uint32_t hold = 0;
  int have = 0;
  bool end = false;
  int get(int n) {
    while (have < n) {
      if (at >= s.size()) return end = true, 0;
      hold |= (uint32_t)(unsigned char)s[at++] << have, have += 8;
    }
    const int v = hold & ((1u << n) - 1);
    return hold >>= n, have -= n, v;
  }
};
struct Huffman {
  uint16_t count[16] = {}, symbol[320] = {};
  void build(const unsigned char* len, int n) {
    std::fill(count, count + 16, 0);
    for (int i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    uint16_t at[16] = {};
    for (int i = 1; i < 16; i++) at[i] = at[i - 1] + count[i - 1];
    for (int i = 0; i < n; i++)
      if (len[i]) symbol[at[len[i]]++] = (uint16_t)i;
  }
  int read(Bits& b) const {
    int code = 0, first = 0, index = 0;
    for (int i = 1; i < 16; i++) {
      code |= b.get(1);
      if (b.end) return -1;
      if (code - first < count[i]) return symbol[index + code - first];
      index += count[i], first = (first + count[i]) << 1, code <<= 1;
    }
    return -1;
  }
};
}  // namespace
std::string inflate(const std::string& in, size_t most, bool header, size_t* used) {
  static const uint16_t base[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258}, extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t dist[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577}, distExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  std::string out;
  Bits b{in, header ? size_t(2) : size_t(0)};
  struct Tell {
    Bits& b;
    size_t* to;
    size_t check;
    ~Tell() { if (to) *to = std::min(b.s.size(), b.at - b.have / 8 + check); }
  } tell{b, used, header ? size_t(4) : size_t(0)};  // a checksum follows
  for (bool last = false; !last && !b.end;) {
    last = b.get(1);
    const int type = b.get(2);
    if (b.end || type == 3) break;
    if (type == 0) {
      b.hold = 0, b.have = 0;
      if (b.at + 4 > in.size()) break;
      const size_t n = (unsigned char)in[b.at] | (unsigned char)in[b.at + 1] << 8;
      b.at += 4;
      out.append(in, b.at, std::min(n, most - out.size()));
      b.at += n;
      if (b.at > in.size() || out.size() >= most) break;
      continue;
    }
    Huffman codes, far;
    unsigned char len[320] = {};
    if (type == 1) {
      for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
      codes.build(len, 288);
      std::fill(len, len + 30, 5), far.build(len, 30);
    } else {
      const int n = b.get(5) + 257, d = b.get(5) + 1, c = b.get(4) + 4;
      static const unsigned char order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      for (int i = 0; i < c; i++) len[order[i]] = (unsigned char)b.get(3);
      Huffman lengths;
      lengths.build(len, 19);
      std::fill(len, len + 320, 0);
      for (int i = 0; i < n + d;) {
        const int s = lengths.read(b);
        if (s < 0) return out;
        if (s < 16) { len[i++] = (unsigned char)s; continue; }
        if (s == 16 && !i) return out;
        const unsigned char v = s == 16 ? len[i - 1] : 0;
        int k = s == 16 ? 3 + b.get(2) : s == 17 ? 3 + b.get(3) : 11 + b.get(7);
        if (i + k > n + d) return out;
        while (k--) len[i++] = v;
      }
      codes.build(len, n), far.build(len + n, d);
    }
    for (;;) {
      const int s = codes.read(b);
      if (s < 0 || s > 285) return out;
      if (s == 256) break;
      if (out.size() >= most) return out;
      if (s < 256) { out += (char)s; continue; }
      int n = base[s - 257] + b.get(extra[s - 257]);
      const int d = far.read(b);
      if (d < 0 || d > 29) return out;
      const size_t back = dist[d] + b.get(distExtra[d]);
      if (back > out.size() || b.end) return out;
      while (n-- && out.size() < most) out += out[out.size() - back];
    }
  }
  return out;
}
std::string unpackLzw(const std::string& in, size_t most, bool early, size_t* used) {
  std::string out;
  std::vector<std::pair<size_t, int>> table;  // where each string is in the output, and how long
  uint32_t hold = 0;
  int have = 0, bits = 9, before = -1;
  size_t beforeAt = 0;
  int beforeLen = 0;
  size_t i = 0;
  while (i < in.size() || have >= bits) {
    while (have < bits && i < in.size()) hold = hold << 8 | (unsigned char)in[i++], have += 8;
    if (have < bits) break;
    const int code = hold >> (have - bits) & ((1 << bits) - 1);
    have -= bits;
    if (code == 257 || out.size() > most) break;
    if (code == 256) { table.clear(), bits = 9, before = -1; continue; }
    const size_t at = out.size();
    int len = 1;
    if (code < 256) out += (char)code;
    else if (code - 258 < (int)table.size()) {
      auto [from, n] = table[code - 258];
      for (int k = 0; k < n; k++) out += out[from + k];
      len = n;
    } else if (code - 258 == (int)table.size() && before >= 0) {
      for (int k = 0; k < beforeLen; k++) out += out[beforeAt + k];
      out += out[beforeAt], len = beforeLen + 1;
    } else break;
    if (before >= 0 && table.size() < 4096 - 258) table.push_back({beforeAt, beforeLen + 1});
    before = code, beforeAt = at, beforeLen = len;
    const int next = (int)table.size() + 258 + (early ? 1 : 0) + (before >= 0 ? 1 : 0) - 1;
    bits = next + 1 > 2048 ? 12 : next + 1 > 1024 ? 11 : next + 1 > 512 ? 10 : 9;
  }
  if (used) *used = i;
  return out;
}
std::string unpackAscii85(const std::string& in) {
  std::string out;
  uint32_t v = 0;
  int n = 0;
  for (char c : in) {
    if (c == '~') break;
    if (c == 'z' && !n) { out.append(4, '\0'); continue; }
    if (c < '!' || c > 'u') continue;
    v = v * 85 + (c - '!');
    if (++n == 5) {
      for (int i = 3; i >= 0; i--) out += (char)(v >> i * 8);
      v = 0, n = 0;
    }
  }
  if (n > 1) {
    for (int i = n; i < 5; i++) v = v * 85 + 84;
    for (int i = 0; i < n - 1; i++) out += (char)(v >> (3 - i) * 8);
  }
  return out;
}
std::string unpackHex(const std::string& in) {
  std::string out;
  int hold = -1;
  for (char c : in) {
    if (c == '>') break;
    const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) continue;
    if (hold < 0) hold = v;
    else out += (char)(hold << 4 | v), hold = -1;
  }
  if (hold >= 0) out += (char)(hold << 4);
  return out;
}
std::string unpackRuns(const std::string& in, size_t most) {
  std::string out;
  for (size_t i = 0; i < in.size() && out.size() < most;) {
    const int n = (unsigned char)in[i++];
    if (n == 128) break;
    if (n < 128) out.append(in, std::min(i, in.size()), n + 1), i += n + 1;
    else if (i < in.size()) out.append(257 - n, in[i++]);
  }
  return out;
}
}  // namespace pp
