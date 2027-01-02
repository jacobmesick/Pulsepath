// Reads PDF, which is also what Illustrator writes into an .ai file: the shapes of the first page,
// their colors, and the layers they are on. Text, pictures and soft masks are left out, and named.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>

#include "core/skia_path.h"
#include "print_colors.h"

namespace pp {
namespace {
using std::string;
int whole(double v) { return std::isfinite(v) ? (int)std::clamp(v, -1e9, 1e9) : 0; }
struct Obj;
using Arr = std::vector<Obj>;
using Dict = std::map<string, Obj>;
struct Obj {
  enum Kind { Null, Bool, Num, Str, Name, Array, Dictionary, Ref, Op } kind = Null;
  double n = 0;
  string s;
  std::shared_ptr<Arr> a;
  std::shared_ptr<Dict> d;
  size_t from = 0, size = 0;  // the data of a stream, in the file
  bool stream = false;
  bool isName(const char* v) const { return kind == Name && s == v; }
};

struct Lexer {
  const string& t;
  size_t at = 0;
  static bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
  static bool breaks(char c) { return space(c) || strchr("()<>[]{}/%", c); }
  void skip() {
    while (at < t.size()) {
      if (t[at] == '%') while (at < t.size() && t[at] != '\n' && t[at] != '\r') at++;
      else if (space(t[at])) at++;
      else break;
    }
  }
  bool end() { return skip(), at >= t.size(); }
  string word() {
    const size_t from = at;
    while (at < t.size() && !breaks(t[at])) at++;
    return t.substr(from, at - from);
  }
  Obj read(bool refs, int depth = 0) {  // one object, or the name of an operator
    Obj o;
    if (end()) return o;
    const char c = t[at];
    if (c == '/') {
      at++, o.kind = Obj::Name;
      const string w = word();
      for (size_t i = 0; i < w.size(); i++)
        if (w[i] == '#' && i + 2 < w.size() && isxdigit((unsigned char)w[i + 1]) && isxdigit((unsigned char)w[i + 2])) o.s += (char)strtol(w.substr(i + 1, 2).c_str(), nullptr, 16), i += 2;
        else o.s += w[i];
      return o;
    }
    if (c == '(') return text();
    if (c == '<' && at + 1 < t.size() && t[at + 1] == '<') {
      at += 2, o.kind = Obj::Dictionary, o.d = std::make_shared<Dict>();
      if (depth > 60) return at = t.size(), o;
      while (!end()) {
        if (t[at] == '>') { at = std::min(t.size(), at + 2); break; }
        Obj k = read(refs, depth + 1);
        if (k.kind != Obj::Name) {
          if (k.kind == Obj::Op) break;  // damaged
          continue;
        }
        if (!end() && t[at] != '>') (*o.d)[k.s] = read(refs, depth + 1);
      }
      return o;
    }
    if (c == '<') {
      size_t to = t.find('>', at);
      if (to == string::npos) to = t.size();
      o.kind = Obj::Str, o.s = unpackHex(t.substr(at + 1, to - at - 1));
      return at = std::min(t.size(), to + 1), o;
    }
    if (c == '[') {
      at++, o.kind = Obj::Array, o.a = std::make_shared<Arr>();
      if (depth > 60) return at = t.size(), o;
      while (!end()) {
        if (t[at] == ']') { at++; break; }
        const size_t was = at;
        o.a->push_back(read(refs, depth + 1));
        if (at == was) at++;
      }
      return o;
    }
    if (strchr(")>]{}", c)) return at++, o.kind = Obj::Op, o.s = string(1, c), o;
    const string w = word();
    if (w.empty()) return at++, o;
    if (isdigit((unsigned char)w[0]) || strchr("+-.", w[0])) {
      o.kind = Obj::Num, o.n = strtod(w.c_str(), nullptr);
      if (w.find_first_not_of("+-.0123456789") != string::npos || !std::isfinite(o.n)) o.n = std::isfinite(o.n) ? std::atof(w.substr(0, w.find_first_not_of("+-.0123456789")).c_str()) : 0;
      if (refs && isdigit((unsigned char)w[0]) && w.find('.') == string::npos) {  // "12 0 R"
        const size_t back = at;
        skip();
        const string g = word();
        skip();
        if (!g.empty() && g.find_first_not_of("0123456789") == string::npos && at < t.size() && t[at] == 'R' && (at + 1 >= t.size() || breaks(t[at + 1]))) return at++, o.kind = Obj::Ref, o;
        at = back;
      }
      return o;
    }
    if (w == "true" || w == "false") return o.kind = Obj::Bool, o.n = w == "true", o;
    if (w == "null") return o;
    return o.kind = Obj::Op, o.s = w, o;
  }
  Obj text() {
    Obj o;
    o.kind = Obj::Str;
    int depth = 0;
    for (; at < t.size(); at++) {
      char c = t[at];
      if (c == '(' && depth++ == 0) continue;
      if (c == ')' && --depth == 0) return at++, o;
      if (c == '\\' && at + 1 < t.size()) {
        c = t[++at];
        if (c >= '0' && c <= '7') {
          int v = 0;
          for (int i = 0; i < 3 && at < t.size() && t[at] >= '0' && t[at] <= '7'; i++) v = v * 8 + t[at++] - '0';
          at--, c = (char)v;
        } else if (c == '\n' || c == '\r') continue;
        else if (const char* p = strchr("nrtbf", c)) c = "\n\r\t\b\f"[p - "nrtbf"];
      }
      o.s += c;
    }
    return o;
  }
};

string readable(const string& s) {  // names of layers come in two alphabets
  string o;
  auto put = [&](unsigned c) {
    if (c < 32) return;
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) o += (char)(0xC0 | c >> 6), o += (char)(0x80 | (c & 63));
    else o += (char)(0xE0 | c >> 12), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
  };
  if (s.size() > 1 && (unsigned char)s[0] == 0xFE && (unsigned char)s[1] == 0xFF)
    for (size_t i = 2; i + 1 < s.size(); i += 2) put((unsigned char)s[i] << 8 | (unsigned char)s[i + 1]);
  else
    for (unsigned char c : s) put(c);
  return o;
}

class File {
 public:
  explicit File(const string& b) : t(b) { scan(); }
  Obj root;
  bool locked = false;
  const string& t;

  Obj get(const Obj& o) const {
    const Obj* p = &o;
    for (int i = 0; i < 20 && p->kind == Obj::Ref; i++) {
      auto it = all_.find((int)p->n);
      if (it == all_.end()) return {};
      p = &it->second;
    }
    return p->kind == Obj::Ref ? Obj{} : *p;
  }
  Obj get(const Obj& dict, const char* key) const {
    if (!dict.d) return {};
    auto it = dict.d->find(key);
    return it == dict.d->end() ? Obj{} : get(it->second);
  }
  Obj raw(const Obj& dict, const char* key) const {
    if (!dict.d) return {};
    auto it = dict.d->find(key);
    return it == dict.d->end() ? Obj{} : it->second;
  }
  double num(const Obj& dict, const char* key, double d) const {
    Obj o = get(dict, key);
    return o.kind == Obj::Num || o.kind == Obj::Bool ? o.n : d;
  }
  std::vector<float> nums(const Obj& o) const {
    std::vector<float> v;
    if (o.a)
      for (auto& k : *o.a) v.push_back((float)get(k).n);
    return v;
  }
  string data(const Obj& o) const {
    if (!o.stream) return "";
    string s = t.substr(o.from, o.size);
    Obj f = get(o, "Filter"), p = get(o, "DecodeParms");
    Arr filters, parms;
    if (f.kind == Obj::Name) filters = {f}, parms = {p};
    else if (f.a) filters = *f.a, parms = p.a ? *p.a : Arr{};
    for (size_t i = 0; i < filters.size() && i < 8; i++) {
      const string n = get(filters[i]).s;
      const Obj q = i < parms.size() ? get(parms[i]) : Obj{};
      constexpr size_t most = 200 << 20;
      if (n == "FlateDecode" || n == "Fl") s = predicted(inflate(s, most), q);
      else if (n == "LZWDecode" || n == "LZW") s = predicted(unpackLzw(s, most, num(q, "EarlyChange", 1) != 0), q);
      else if (n == "ASCII85Decode" || n == "A85") s = unpackAscii85(s);
      else if (n == "ASCIIHexDecode" || n == "AHx") s = unpackHex(s);
      else if (n == "RunLengthDecode" || n == "RL") s = unpackRuns(s, most);
      else return "";
    }
    return s;
  }
  int count() const { return (int)all_.size(); }
  const std::map<int, Obj>& all() const { return all_; }

 private:
  std::map<int, Obj> all_;

  string predicted(const string& s, const Obj& p) const {
    const int kind = whole(num(p, "Predictor", 1));
    if (kind < 10) return s;  // TIFF's kind is only used for pictures
    const size_t bytes = (size_t)std::clamp(num(p, "Colors", 1) * num(p, "BitsPerComponent", 8) / 8, 1., 64.), row = (size_t)std::clamp(std::ceil(num(p, "Columns", 1) * num(p, "Colors", 1) * num(p, "BitsPerComponent", 8) / 8), 1., 1e6);
    string out;
    std::vector<unsigned char> up(row), now(row);
    for (size_t at = 0; at + 1 < s.size(); at += row + 1) {
      const int f = s[at];
      for (size_t i = 0; i < row; i++) {
        const int x = at + 1 + i < s.size() ? (unsigned char)s[at + 1 + i] : 0, l = i >= bytes ? now[i - bytes] : 0, u = up[i], c = i >= bytes ? up[i - bytes] : 0;
        int add = 0;
        if (f == 1) add = l;
        if (f == 2) add = u;
        if (f == 3) add = (l + u) / 2;
        if (f == 4) {
          const int q = l + u - c, a = std::abs(q - l), b = std::abs(q - u), d = std::abs(q - c);
          add = a <= b && a <= d ? l : b <= d ? u : c;
        }
        now[i] = (unsigned char)(x + add);
      }
      out.append((char*)now.data(), row), up = now;
    }
    return out;
  }
  // Goes through the whole file instead of trusting its table of contents, which editors often damage.
  void scan() {
    Obj trailer;
    auto take = [&](const Obj& d) {
      if (raw(d, "Encrypt").kind != Obj::Null) locked = true;
      if (raw(d, "Root").kind == Obj::Ref) trailer = d;
    };
    size_t at = 0;
    while (at < t.size()) {
      const size_t o = t.find("obj", at), r = t.find("trailer", at);
      if (r != string::npos && (o == string::npos || r < o)) {
        Lexer x{t, r + 7};
        take(x.read(true));
        at = std::max(r + 7, std::min(x.at, t.size()));
        continue;
      }
      if (o == string::npos) break;
      at = o + 3;
      // "12 0 obj"
      size_t p = o;
      auto back = [&](string& w) {
        while (p > 0 && Lexer::space(t[p - 1])) p--;
        const size_t to = p;
        while (p > 0 && isdigit((unsigned char)t[p - 1]) && to - p < 10) p--;
        return w = t.substr(p, to - p), !w.empty();
      };
      string gen, id;
      if (!back(gen) || !back(id) || all_.size() > 500000) continue;
      Lexer x{t, o + 3};
      Obj v = x.read(true);
      x.skip();
      if (v.d && t.compare(x.at, 6, "stream") == 0) {
        size_t from = x.at + 6;
        if (from < t.size() && t[from] == '\r') from++;
        if (from < t.size() && t[from] == '\n') from++;
        const double said = num(v, "Length", -1);
        size_t size = said >= 0 && said < t.size() ? (size_t)said : string::npos;
        if (size != string::npos) {
          Lexer e{t, std::min(t.size(), from + size)};
          while (e.at < t.size() && Lexer::space(t[e.at])) e.at++;
          if (t.compare(e.at, 9, "endstream") != 0) size = string::npos;
        }
        if (size == string::npos) {
          const size_t e = t.find("endstream", from);
          size = (e == string::npos ? t.size() : e) - std::min(from, t.size());
        }
        v.stream = true, v.from = std::min(from, t.size()), v.size = size;
        x.at = v.from + size;
      }
      at = std::max(at, std::min(x.at, t.size()));
      const int number = atoi(id.c_str());
      all_[number] = v;
      if (!v.stream) continue;
      const string type = get(v, "Type").s;
      if (type == "XRef") take(v);
      if (type == "ObjStm" && !locked) unpack(v);
    }
    root = get(trailer, "Root");
    if (!root.d)
      for (auto& [id, o] : all_)
        if (get(o, "Type").isName("Catalog")) root = o;
  }
  void unpack(const Obj& v) {
    const string s = data(v);
    const int n = (int)std::clamp(num(v, "N", 0), 0., 100000.);
    const size_t first = (size_t)std::max(0., num(v, "First", 0));
    Lexer x{s};
    for (int i = 0; i < n && !x.end(); i++) {
      const int id = (int)x.read(false).n;
      const double at = x.read(false).n;
      if (at < 0 || first + at >= s.size()) continue;
      Lexer y{s, first + (size_t)at};
      all_[id] = y.read(true);
    }
  }
};

// --- functions ------------------------------------------------------------------
class Function {
 public:
  Function(const File& f, const Obj& o, int depth = 0) : f_(f) {
    if (o.a) {  // one for each color
      for (auto& k : *o.a)
        if (parts_.size() < 32) parts_.push_back(Function(f, f.get(k), depth + 1));
      type_ = -2;
      return;
    }
    if (!o.d || depth > 8) return;
    type_ = whole(f.num(o, "FunctionType", -1));
    domain_ = f.nums(f.get(o, "Domain")), range_ = f.nums(f.get(o, "Range"));
    if (type_ == 2) {
      c0_ = f.nums(f.get(o, "C0")), c1_ = f.nums(f.get(o, "C1")), power_ = (float)f.num(o, "N", 1);
      if (c0_.empty()) c0_ = {0};
      if (c1_.empty()) c1_ = {1};
      c1_.resize(c0_.size());
    } else if (type_ == 3) {
      bounds_ = f.nums(f.get(o, "Bounds")), encode_ = f.nums(f.get(o, "Encode"));
      if (Obj k = f.get(o, "Functions"); k.a)
        for (auto& p : *k.a)
          if (parts_.size() < 200) parts_.push_back(Function(f, f.get(p), depth + 1));
      if (parts_.empty() || bounds_.size() + 1 < parts_.size()) type_ = -1;
      encode_.resize(parts_.size() * 2, 1);
    } else if (type_ == 0) {
      data_ = f.data(o), size_ = f.nums(f.get(o, "Size")), bits_ = whole(f.num(o, "BitsPerSample", 8));
      encode_ = f.nums(f.get(o, "Encode")), decode_ = f.nums(f.get(o, "Decode"));
      if (decode_.size() < range_.size()) decode_ = range_;
      if (size_.empty() || range_.size() < 2 || domain_.size() < size_.size() * 2 || (bits_ != 8 && bits_ != 16)) type_ = -1;
      if (encode_.size() < size_.size() * 2) {
        encode_.clear();
        for (float s : size_) encode_.push_back(0), encode_.push_back(s - 1);
      }
    } else if (type_ == 4) {
      const string s = f.data(o);
      Lexer x{s};
      if (!x.end() && x.read(false).s == "{") program_ = block(x, 0);
    }
  }
  bool ok() const { return type_ != -1; }
  std::vector<float> operator()(std::vector<float> in) const {
    std::vector<float> out;
    if (type_ == -2) {
      for (auto& p : parts_) {
        auto v = p(in);
        out.push_back(v.empty() ? 0 : v[0]);
      }
      return out;
    }
    for (size_t i = 0; i < in.size() && i * 2 + 1 < domain_.size(); i++) in[i] = std::max(domain_[i * 2], std::min(domain_[i * 2 + 1], in[i]));
    const float x = in.empty() ? 0 : in[0];
    if (type_ == 2) {
      const float k = power_ == 1 ? x : std::pow(std::max(x, 0.f), power_);
      for (size_t i = 0; i < c0_.size(); i++) out.push_back(c0_[i] + k * (c1_[i] - c0_[i]));
    } else if (type_ == 3) {
      size_t i = 0;
      while (i + 1 < parts_.size() && x >= bounds_[i]) i++;
      const float lo = i ? bounds_[i - 1] : domain_.size() > 1 ? domain_[0] : 0, hi = i + 1 < parts_.size() ? bounds_[i] : domain_.size() > 1 ? domain_[1] : 1;
      const float w = hi > lo ? (x - lo) / (hi - lo) : 0;
      out = parts_[i]({encode_[i * 2] + w * (encode_[i * 2 + 1] - encode_[i * 2])});
    } else if (type_ == 0) {
      const size_t n = range_.size() / 2, dims = std::min<size_t>(size_.size(), 8);
      std::vector<float> at(dims);
      for (size_t i = 0; i < dims; i++) {
        const float a = domain_[i * 2], b = domain_[i * 2 + 1], v = i < in.size() ? in[i] : 0;
        at[i] = std::clamp(encode_[i * 2] + (b > a ? (v - a) / (b - a) : 0) * (encode_[i * 2 + 1] - encode_[i * 2]), 0.f, std::max(0.f, size_[i] - 1));
      }
      out.assign(n, 0);
      for (int corner = 0; corner < 1 << dims; corner++) {
        float w = 1;
        double index = 0, step = 1;
        for (size_t i = 0; i < dims; i++) {
          const float lo = std::floor(at[i]), part = at[i] - lo;
          w *= corner >> i & 1 ? part : 1 - part;
          index += step * std::min(lo + (corner >> i & 1), std::max(0.f, size_[i] - 1)), step *= std::max(1.f, size_[i]);
        }
        if (w <= 0) continue;
        for (size_t k = 0; k < n; k++) {
          const size_t b = (size_t)(index * n + k) * (bits_ / 8);
          if (b + bits_ / 8 > data_.size()) continue;
          const float v = bits_ == 8 ? (unsigned char)data_[b] / 255.f : ((unsigned char)data_[b] << 8 | (unsigned char)data_[b + 1]) / 65535.f;
          out[k] += w * (decode_[k * 2] + v * (decode_[k * 2 + 1] - decode_[k * 2]));
        }
      }
    } else if (type_ == 4) {
      int budget = 20000;
      out = in;
      run(program_, out, budget, 0);
      if (out.size() > range_.size() / 2) out.erase(out.begin(), out.end() - range_.size() / 2);
    }
    for (size_t i = 0; i < out.size(); i++) {
      if (!std::isfinite(out[i])) out[i] = 0;
      if (i * 2 + 1 < range_.size()) out[i] = std::max(range_[i * 2], std::min(range_[i * 2 + 1], out[i]));
    }
    return out;
  }
  void edges(std::vector<float>& out) const {  // where it may jump, from 0 to 1
    const float a = domain_.size() > 1 ? domain_[0] : 0, b = domain_.size() > 1 ? domain_[1] : 1;
    for (float v : bounds_)
      if (b > a) out.push_back((v - a) / (b - a));
    if (type_ == -2)
      for (auto& p : parts_) p.edges(out);
  }

 private:
  struct Step {
    float n = 0;
    string op;
    std::vector<Step> block;
  };
  static std::vector<Step> block(Lexer& x, int depth) {
    std::vector<Step> v;
    while (!x.end() && v.size() < 5000) {
      Obj o = x.read(false);
      if (o.kind == Obj::Num) v.push_back({(float)o.n, "", {}});
      else if (o.kind == Obj::Bool) v.push_back({(float)o.n, "", {}});
      else if (o.s == "{" && depth < 20) v.push_back({0, "{", block(x, depth + 1)});
      else if (o.s == "}") break;
      else v.push_back({0, o.s, {}});
    }
    return v;
  }
  static void run(const std::vector<Step>& p, std::vector<float>& s, int& budget, int depth) {
    auto pop = [&] { float v = s.empty() ? 0 : s.back(); if (!s.empty()) s.pop_back(); return v; };
    for (size_t i = 0; i < p.size(); i++) {
      if (--budget < 0 || s.size() > 200 || depth > 20) return;
      const string& o = p[i].op;
      if (o.empty()) { s.push_back(p[i].n); continue; }
      if (o == "{") {
        if (i + 1 < p.size() && p[i + 1].op == "if") {
          if (pop() != 0) run(p[i].block, s, budget, depth + 1);
          i++;
        } else if (i + 2 < p.size() && p[i + 1].op == "{" && p[i + 2].op == "ifelse") {
          run(pop() != 0 ? p[i].block : p[i + 1].block, s, budget, depth + 1);
          i += 2;
        }
        continue;
      }
      if (o == "dup") { const float a = pop(); s.push_back(a), s.push_back(a); }
      else if (o == "pop") pop();
      else if (o == "exch") { const float b = pop(), a = pop(); s.push_back(b), s.push_back(a); }
      else if (o == "index") { const int n = whole(pop()); s.push_back(n >= 0 && n < (int)s.size() ? s[s.size() - 1 - n] : 0); }
      else if (o == "copy") { const int n = whole(pop()); if (n > 0 && n <= (int)s.size() && n < 50) { const size_t a = s.size() - n; for (int k = 0; k < n; k++) s.push_back(s[a + k]); } }
      else if (o == "roll") {
        int j = whole(pop());
        const int n = whole(pop());
        if (n > 0 && n <= (int)s.size()) j = ((j % n) + n) % n, std::rotate(s.end() - n, s.end() - j, s.end());
      }
      else if (o == "neg") s.push_back(-pop());
      else if (o == "abs") s.push_back(std::fabs(pop()));
      else if (o == "sqrt") s.push_back(std::sqrt(std::max(0.f, pop())));
      else if (o == "sin") s.push_back(std::sin(pop() * kPi / 180));
      else if (o == "cos") s.push_back(std::cos(pop() * kPi / 180));
      else if (o == "ln") s.push_back(std::log(pop()));
      else if (o == "log") s.push_back(std::log10(pop()));
      else if (o == "ceiling") s.push_back(std::ceil(pop()));
      else if (o == "floor") s.push_back(std::floor(pop()));
      else if (o == "round") s.push_back(std::floor(pop() + 0.5f));
      else if (o == "truncate" || o == "cvi") s.push_back(std::trunc(pop()));
      else if (o == "cvr") {}
      else if (o == "not") s.push_back(pop() == 0);
      else {
        const float b = pop(), a = pop();
        s.push_back(o == "add" ? a + b : o == "sub" ? a - b : o == "mul" ? a * b : o == "div" ? a / b : o == "idiv" ? std::trunc(a / b) : o == "mod" ? std::fmod(a, b) : o == "exp" ? std::pow(a, b) : o == "atan" ? std::fmod(std::atan2(a, b) * 180 / kPi + 360, 360.f)
          : o == "eq" ? a == b : o == "ne" ? a != b : o == "gt" ? a > b : o == "ge" ? a >= b : o == "lt" ? a < b : o == "le" ? a <= b : o == "and" ? float((int)a & (int)b) : o == "or" ? float((int)a | (int)b) : o == "xor" ? float((int)a ^ (int)b) : 0);
      }
    }
  }
  const File& f_;
  int type_ = -1, bits_ = 8;
  float power_ = 1;
  std::vector<float> domain_, range_, c0_, c1_, bounds_, encode_, decode_, size_;
  string data_;
  std::vector<Function> parts_;
  std::vector<Step> program_;
};

struct Space {
  enum Kind { Gray, Rgb, Cmyk, Lab, Tint, Indexed, Pattern } kind = Gray;
  int n = 1;
  std::shared_ptr<Space> base;
  std::shared_ptr<Function> tint;
  string table;
  Color color(const std::vector<float>& v) const {
    auto at = [&](size_t i) { return i < v.size() ? v[i] : 0.f; };
    switch (kind) {
      case Gray: return {clamp01(at(0)), clamp01(at(0)), clamp01(at(0)), 1};
      case Rgb: return {clamp01(at(0)), clamp01(at(1)), clamp01(at(2)), 1};
      case Cmyk: return fromCmyk(at(0), at(1), at(2), at(3));
      case Lab: return fromLab(at(0), at(1), at(2));
      case Tint: {
        if (base && tint && tint->ok()) return base->color((*tint)(v));
        const float g = 1 - clamp01(at(0));
        return {g, g, g, 1};
      }
      case Indexed: {
        std::vector<float> c;
        const int i = std::max(0, whole(at(0)));
        for (int k = 0; base && k < base->n; k++) c.push_back((size_t)(i * base->n + k) < table.size() ? (unsigned char)table[i * base->n + k] / 255.f : 0);
        if (base && base->kind == Lab && c.size() > 2) c[0] *= 100, c[1] = c[1] * 255 - 128, c[2] = c[2] * 255 - 128;
        return base ? base->color(c) : Color{0, 0, 0, 1};
      }
      case Pattern: break;
    }
    return {0.5f, 0.5f, 0.5f, 1};
  }
  std::vector<float> first() const {
    if (kind == Cmyk) return {0, 0, 0, 1};
    return std::vector<float>(n, kind == Tint ? 1.f : 0.f);
  }
};
using SpacePtr = std::shared_ptr<Space>;

struct Ink {
  SpacePtr space = std::make_shared<Space>();
  Color color{0, 0, 0, 1};
  Obj pattern;
};
// How see-through a soft mask makes things, along a gradient.
struct Fade {
  Paint::Kind kind = Paint::Solid;
  Mat place;
  std::vector<std::pair<float, float>> list;  // position and opacity
  bool picture = false;                       // made from pixels, which can't be followed
  float at(float t) const {
    if (list.empty()) return 1;
    for (size_t i = 1; i < list.size(); i++)
      if (t <= list[i].first) return lerp(list[i - 1].second, list[i].second, list[i].first > list[i - 1].first ? clamp01((t - list[i - 1].first) / (list[i].first - list[i - 1].first)) : 1);
    return list.back().second;
  }
};
struct State {
  float groupAlpha = 1;
  Blend groupBlend = Blend::Normal;
  std::shared_ptr<const Fade> fade;
  Mat m;
  Ink fill, stroke;
  float width = 1, miter = 10, offset = 0, fillAlpha = 1, strokeAlpha = 1;
  int cap = 0, join = 0;
  std::vector<float> dash;
  Blend blend = Blend::Normal;
  std::shared_ptr<const Path> clip;
};

class Reader {
 public:
  explicit Reader(const File& f) : f_(f) {}
  ImportResult run() {
    ImportResult r;
    Obj page;
    int pages = 0;
    std::set<double> seen;
    Obj box, inherited, turn;
    auto walk = [&](auto& self, const Obj& o, Obj box, Obj crop, Obj res, Obj turn, int depth) -> void {
      if (!o.d || depth > 40 || pages > 2000) return;
      if (Obj k = f_.get(o, "MediaBox"); k.a) box = k;
      if (Obj k = f_.get(o, "CropBox"); k.a) crop = k;
      if (Obj k = f_.get(o, "Resources"); k.d) res = k;
      if (Obj k = f_.get(o, "Rotate"); k.kind == Obj::Num) turn = k;
      if (Obj kids = f_.get(o, "Kids"); kids.a) {
        for (auto& k : *kids.a)
          if (k.kind != Obj::Ref || seen.insert(k.n).second) self(self, f_.get(k), box, crop, res, turn, depth + 1);
      } else if (!pages++) page = o, box_ = f_.nums(crop.a ? crop : box), inherited = res, turn_ = whole(turn.n);
    };
    walk(walk, f_.get(f_.root, "Pages"), {}, {}, {}, {}, 0);
    if (!page.d) {  // a damaged tree: any page will do
      for (auto& [id, o] : f_.all())
        if (f_.get(o, "Type").isName("Page")) { walk(walk, o, {}, {}, {}, {}, 0); break; }
    }
    if (!page.d) return r.error = "There is no page in this file that PulsePath can read.", r;
    if (box_.size() < 4) box_ = {0, 0, 612, 792};
    if (box_[0] > box_[2]) std::swap(box_[0], box_[2]);
    if (box_[1] > box_[3]) std::swap(box_[1], box_[3]);
    const float w = box_[2] - box_[0], h = box_[3] - box_[1];
    if (!(w > 0) || !(h > 0)) return r.error = "The page in this file has no size.", r;
    layers();
    hair_ = std::max(w, h) / 1500;

    State s;
    s.m = Mat{1, 0, 0, -1, -box_[0], box_[3]};
    const int turned = ((turn_ % 360) + 360) % 360;
    if (turned == 90) s.m = Mat{0, 1, -1, 0, h, 0} * s.m;
    if (turned == 180) s.m = Mat{-1, 0, 0, -1, w, h} * s.m;
    if (turned == 270) s.m = Mat{0, -1, 1, 0, 0, w} * s.m;
    page_ = turned % 180 ? makeRect({h / 2, w / 2}, h, w, 0) : makeRect({w / 2, h / 2}, w, h, 0);
    s.clip = std::make_shared<const Path>(page_);
    Obj res = f_.get(page, "Resources");
    if (!res.d) res = inherited;
    string content;
    if (Obj c = f_.get(page, "Contents"); c.stream) content = f_.data(c);
    else if (c.a)
      for (auto& k : *c.a) content += f_.data(f_.get(k)) + "\n";
    if (f_.get(page, "Group").d) {}
    play(content, res, s, 0);
    if (pages > 1) b_.note("Only the first of " + std::to_string(pages) + " pages is used.");
    r = b_.finish("There is nothing in this file that PulsePath can draw.");
    // Illustrator can save without the PDF half. What is left is a page that says so.
    Obj inside = f_.get(f_.get(f_.get(page, "PieceInfo"), "Illustrator"), "Private");
    if (inside.d && (!r.error.empty() || (r.art.items.size() < 3 && texts_ > 2 && content.size() < 20000 && missing_)))
      r.art = {}, r.error = "This Illustrator file was saved without its PDF part. In Illustrator, save it again with \"Create PDF Compatible File\" ticked, or as SVG.";
    return r;
  }

 private:
  const File& f_;
  ArtBuilder b_;
  std::vector<float> box_;
  int turn_ = 0, ops_ = 0, texts_ = 0;
  bool missing_ = false, inMask_ = false;
  int pictures_ = 0;
  Path page_;
  float hair_ = 0.25f;  // the thinnest line that still shows
  std::set<double> hidden_;
  std::vector<std::pair<bool, double>> marked_;  // for each open mark: does it hide, and which layer it is
  int hiding_ = 0;
  double layer_ = -1;
  std::map<string, SpacePtr> spaces_;

  void layers() {
    const Obj props = f_.get(f_.root, "OCProperties"), d = f_.get(props, "D");
    if (f_.get(d, "BaseState").isName("OFF"))
      if (Obj all = f_.get(props, "OCGs"); all.a)
        for (auto& k : *all.a) hidden_.insert(k.n);
    if (Obj on = f_.get(d, "ON"); on.a)
      for (auto& k : *on.a) hidden_.erase(k.n);
    if (Obj off = f_.get(d, "OFF"); off.a)
      for (auto& k : *off.a) hidden_.insert(k.n);
  }
  bool isHidden(const Obj& ref) const {  // a layer, or a rule about several
    if (ref.kind == Obj::Ref && hidden_.count(ref.n)) return true;
    const Obj o = f_.get(ref), g = f_.raw(o, "OCGs");
    if (!f_.get(o, "Type").isName("OCMD")) return false;
    if (g.kind == Obj::Ref && !f_.get(g).a) return hidden_.count(g.n);
    const Obj list = f_.get(g);
    if (!list.a || list.a->empty()) return false;
    size_t off = 0;
    for (auto& k : *list.a) off += hidden_.count(k.n);
    const string p = f_.get(o, "P").s;
    return p == "AllOn" ? off > 0 : p == "AnyOff" ? off == 0 : p == "AllOff" ? off < list.a->size() : off == list.a->size();
  }
  void beginMark(const Obj& tag, const Obj& what, const Obj& res) {
    bool hides = false;
    double layer = -1;
    if (tag.isName("OC")) {
      const Obj ref = what.kind == Obj::Name ? f_.raw(f_.get(res, "Properties"), what.s.c_str()) : what;
      hides = isHidden(ref);
      if (ref.kind == Obj::Ref && layer_ < 0) {
        layer = layer_ = ref.n;
        if (!hides && !hiding_) b_.part(readable(f_.get(f_.get(ref), "Name").s));
      }
    }
    hiding_ += hides;
    marked_.push_back({hides, layer});
  }
  void endMark() {
    if (marked_.empty()) return;
    hiding_ -= marked_.back().first;
    if (marked_.back().second >= 0) layer_ = -1;
    marked_.pop_back();
  }

  SpacePtr space(const Obj& o, const Obj& res, int depth = 0) {
    auto s = std::make_shared<Space>();
    if (depth > 8) return s;
    auto plain = [&](Space::Kind k, int n) { return s->kind = k, s->n = n, s; };
    string name = o.s;
    if (o.kind == Obj::Name) {
      if (name == "DeviceGray" || name == "G" || name == "CalGray") return plain(Space::Gray, 1);
      if (name == "DeviceRGB" || name == "RGB" || name == "CalRGB") return plain(Space::Rgb, 3);
      if (name == "DeviceCMYK" || name == "CMYK") return plain(Space::Cmyk, 4);
      if (name == "Pattern") return plain(Space::Pattern, 0);
      const Obj found = f_.get(f_.get(res, "ColorSpace"), name.c_str());
      return found.kind == Obj::Null || found.isName(name.c_str()) ? s : space(found, res, depth + 1);
    }
    if (!o.a || o.a->empty()) return s;
    auto at = [&](size_t i) { return i < o.a->size() ? f_.get((*o.a)[i]) : Obj{}; };
    name = at(0).s;
    if (name == "CalGray" || name == "CalRGB" || name == "DeviceGray" || name == "DeviceRGB" || name == "DeviceCMYK") return space(at(0), res, depth + 1);
    if (name == "Lab") return plain(Space::Lab, 3);
    if (name == "ICCBased") {
      const int n = whole(f_.num(at(1), "N", 3));
      if (n == 3) {  // Illustrator describes spot colors in Lab this way
        const Obj other = f_.get(at(1), "Alternate");
        if ((other.a && !other.a->empty() && f_.get((*other.a)[0]).isName("Lab")) || (at(1).size < 4000000 && f_.data(at(1)).substr(0, 20).find("Lab ") == 16)) return plain(Space::Lab, 3);
      }
      return plain(n == 1 ? Space::Gray : n == 4 ? Space::Cmyk : Space::Rgb, n == 1 || n == 4 ? n : 3);
    }
    if (name == "Pattern") {
      plain(Space::Pattern, 0);
      if (o.a->size() > 1) s->base = space(at(1), res, depth + 1);
      return s;
    }
    if (name == "Separation" || name == "DeviceN") {
      plain(Space::Tint, 1);
      if (Obj k = at(1); k.a) s->n = (int)k.a->size();
      s->base = space(at(2), res, depth + 1), s->tint = std::make_shared<Function>(f_, at(3));
      return s;
    }
    if (name == "Indexed" || name == "I") {
      plain(Space::Indexed, 1);
      s->base = space(at(1), res, depth + 1);
      const Obj t = at(3);
      s->table = t.stream ? f_.data(t) : t.s;
    }
    return s;
  }
  SpacePtr named(const Obj& o, const Obj& res) { return space(o, res); }

  Paint shading(const Obj& sh, const Mat& m, const Obj& res, float alpha) {
    const int type = whole(f_.num(sh, "ShadingType", 0));
    const auto cs = space(f_.get(sh, "ColorSpace"), res);
    const auto at = f_.nums(f_.get(sh, "Coords"));
    const Function fn(f_, f_.get(sh, "Function"));
    if ((type != 2 && type != 3) || at.size() < (type == 2 ? 4u : 6u) || !fn.ok()) {
      b_.leave(type >= 4 ? "a mesh gradient" : "a gradient it doesn't know", type >= 4 ? "mesh gradients" : "gradients it doesn't know");
      return {};
    }
    auto d = f_.nums(f_.get(sh, "Domain"));
    if (d.size() < 2) d = {0, 1};
    auto color = [&](float t) {
      Color c = cs->color(fn({d[0] + t * (d[1] - d[0])}));
      return c.a = alpha, c;
    };
    std::vector<float> edges;
    fn.edges(edges);
    bool before = false, after = false;
    if (Obj e = f_.get(sh, "Extend"); e.a && e.a->size() > 1) before = f_.get((*e.a)[0]).n != 0, after = f_.get((*e.a)[1]).n != 0;
    if (type == 2) return straightGradient(m, {at[0], at[1]}, {at[2], at[3]}, color, edges, before, after);
    return roundGradient(m, {at[0], at[1]}, at[2], {at[3], at[4]}, at[5], color, edges, before, after, b_);
  }
  Paint paint(const Ink& k, float alpha, const Mat& start, const Obj& res) {
    if (k.space->kind != Space::Pattern) {
      Color c = k.color;
      c.a = alpha;
      return {Paint::Solid, c, c};
    }
    if (!k.pattern.d) return {};
    if (f_.num(k.pattern, "PatternType", 1) != 2) return pictures_++, b_.leave("a pattern", "patterns"), Paint{Paint::Solid, {0.5f, 0.5f, 0.5f, alpha}, {}};
    return shading(f_.get(k.pattern, "Shading"), start * matrix(f_.get(k.pattern, "Matrix")), res, alpha);
  }
  Mat matrix(const Obj& o) const {
    auto v = f_.nums(o);
    return v.size() < 6 ? Mat{} : Mat{v[0], v[1], v[2], v[3], v[4], v[5]};
  }

  // Reads a soft mask by drawing it somewhere else and looking at what came out.
  std::shared_ptr<const Fade> mask(const Obj& o, const State& s) {
    const Obj form = f_.get(o, "G");
    auto fade = std::make_shared<Fade>();
    const bool light = f_.get(o, "S").isName("Luminosity");
    ArtBuilder mine;
    std::swap(mine, b_);
    const int pictures = std::exchange(pictures_, 0);
    State in;
    in.m = s.m * matrix(f_.get(form, "Matrix"));
    in.clip = std::make_shared<const Path>(page_);
    play(f_.data(form), f_.get(form, "Resources"), in, 6);
    std::swap(mine, b_);
    fade->picture = std::exchange(pictures_, pictures) > 0;
    auto made = mine.pieces();
    if (made.empty() && !fade->picture && light) return fade->list = {{0, 0.f}}, fade;  // all black: hidden
    if (made.size() != 1 || fade->picture) return fade;
    const Paint& p = made[0].item.fill;
    auto strength = [&](Color c) { return (light ? 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b : 1) * c.a * made[0].item.opacity; };
    fade->kind = p.stops ? p.kind : Paint::Solid, fade->place = p.place;
    if (p.stops)
      for (auto& k : p.stops->list) fade->list.push_back({k.at, strength(k.color)});
    else fade->list = {{0, strength(p.a)}};
    return fade;
  }
  // Gives a color or gradient the fade of the mask. False when the two can't be put into one gradient.
  static bool apply(const Fade& f, Paint& p) {
    if (f.list.empty()) return false;
    if (f.kind == Paint::Solid || p.kind == Paint::None) {
      const float k = f.list[0].second;
      p.a.a *= k, p.b.a *= k;
      if (p.stops) {
        auto s = std::make_shared<Stops>(*p.stops);
        for (auto& q : s->list) q.color.a *= k;
        p.stops = s;
      }
      return true;
    }
    auto s = std::make_shared<Stops>();
    if (!p.stops) {
      for (auto [at, k] : f.list) s->list.push_back({at, {p.a.r, p.a.g, p.a.b, p.a.a * k}});
      if (s->list.size() < 2) return false;
      p.kind = f.kind, p.place = f.place;
    } else {
      const Mat d = f.place.inverse() * p.place;  // both have to run the same way
      if (f.kind != p.kind || std::fabs(d.a - 1) + std::fabs(d.b) + std::fabs(d.e) + (p.kind == Paint::Radial ? std::fabs(d.c) + std::fabs(d.d - 1) + std::fabs(d.f) : 0) > 0.05f) return false;
      std::vector<float> at;
      for (auto& q : p.stops->list) at.push_back(q.at);
      for (auto& q : f.list) at.push_back(q.first);
      std::sort(at.begin(), at.end()), at.erase(std::unique(at.begin(), at.end()), at.end());
      auto& c = p.stops->list;
      for (float t : at) {
        size_t i = 1;
        while (i + 1 < c.size() && t > c[i].at) i++;
        Color k = lerp(c[i - 1].color, c[i].color, c[i].at > c[i - 1].at ? clamp01((t - c[i - 1].at) / (c[i].at - c[i - 1].at)) : 1);
        k.a *= f.at(t), s->list.push_back({t, k});
      }
    }
    p.a = s->list.front().color, p.b = s->list.back().color, p.stops = s;
    return true;
  }
  void put(ArtBuilder::Draw& d, const State& s) {
    d.opacity *= s.groupAlpha;
    if (d.blend == Blend::Normal) d.blend = s.groupBlend;
    if (s.fade) {
      if (s.fade->picture) return b_.leave("a soft shadow or glow", "soft shadows or glows");  // without its mask it would be a solid block
      if (!apply(*s.fade, d.fill) || !apply(*s.fade, d.stroke)) b_.leave("a soft mask", "soft masks");
    }
    b_.add(d);
  }

  void looks(const Obj& g, State& s) {
    if (!g.d) return;
    for (auto& [key, v] : *g.d) {
      const Obj o = f_.get(v);
      if (key == "LW") s.width = (float)o.n;
      else if (key == "LC") s.cap = std::clamp(whole(o.n), 0, 2);
      else if (key == "LJ") s.join = std::clamp(whole(o.n), 0, 2);
      else if (key == "ML") s.miter = (float)o.n;
      else if (key == "D" && o.a && o.a->size() > 1) s.dash = f_.nums(f_.get((*o.a)[0])), s.offset = (float)f_.get((*o.a)[1]).n;
      else if (key == "ca") s.fillAlpha = clamp01((float)o.n);
      else if (key == "CA") s.strokeAlpha = clamp01((float)o.n);
      else if (key == "SMask") s.fade = o.d && !inMask_ ? (inMask_ = true, mask(o, s)) : nullptr, inMask_ = false;
      else if (key == "BM") {
        static const std::pair<const char*, Blend> modes[] = {{"Normal", Blend::Normal}, {"Compatible", Blend::Normal}, {"Screen", Blend::Screen}, {"Multiply", Blend::Multiply}, {"Overlay", Blend::Overlay},
          {"Difference", Blend::Difference}, {"Exclusion", Blend::Exclusion}, {"ColorDodge", Blend::ColorDodge}};
        const string n = o.a && !o.a->empty() ? f_.get((*o.a)[0]).s : o.s;
        bool found = false;
        for (auto& [name, b] : modes)
          if (n == name) s.blend = b, found = true;
        if (!found) s.blend = Blend::Normal, b_.leave("the \"" + n.substr(0, 30) + "\" blend");
      }
    }
  }

  void play(const string& content, const Obj& res, State s, int depth) {
    if (depth > 12) return;
    const Mat start = s.m;
    std::vector<State> saved;
    std::vector<Obj> v;
    Path path;  // on the page
    Vec2 at;    // as written
    int clip = 0;
    bool open = false;
    const size_t marks = marked_.size();
    auto n = [&](size_t i) { return i < v.size() ? (float)v[i].n : 0.f; };
    auto begin = [&](Vec2 p) { path.push_back({{{s.m.apply(p), {}, {}}}, false}), at = p, open = true; };
    auto curve = [&](Vec2 a, Vec2 b, Vec2 p) {
      if (!open) {
        if (path.empty()) return;
        path.push_back({{{path.back().pts[0].p, {}, {}}}, false}), open = true;  // carries on from where the last one closed
      }
      auto& pts = path.back().pts;
      const Vec2 from = pts.back().p, c = s.m.apply(a), d = s.m.apply(b), e = s.m.apply(p);
      pts.back().out = c - from, pts.push_back({e, d - e, {}}), at = p;
    };
    auto line = [&](Vec2 p) {
      if (!open && path.empty()) return;
      curve(at, p, p);
      auto& pts = path.back().pts;
      if (pts.size() > 1) pts[pts.size() - 2].out = {}, pts.back().in = {};
    };
    Vec2 first;
    auto close = [&] {
      if (path.empty() || !open) return;
      auto& c = path.back();
      if (c.pts.size() > 2 && length(c.pts.back().p - c.pts[0].p) < 1e-4f * (1 + length(c.pts[0].p))) c.pts[0].in = c.pts.back().in, c.pts.pop_back();
      c.closed = true, open = false, at = first;
    };
    auto draw = [&](bool fill, bool stroke, bool evenOdd) {
      std::erase_if(path, [](auto& c) { return c.pts.size() < 2; });
      if (!path.empty() && !hiding_ && s.m.invertible()) {
        ArtBuilder::Draw d;
        if (fill) d.fill = paint(s.fill, s.fillAlpha, start, res);
        if (stroke) d.stroke = paint(s.stroke, s.strokeAlpha, start, res);
        if (fill && !stroke) {
          for (auto& c : path) c.closed = true;
        }
        d.path = path, d.place = s.m;
        transform(d.path, s.m.inverse());
        d.evenOdd = evenOdd, d.blend = s.blend, d.clip = s.clip;
        d.width = std::max(s.width, hair_ / std::max(1e-6f, s.m.scale())), d.miter = std::max(1.f, s.miter), d.cap = s.cap, d.join = s.join;
        d.dash = s.dash, d.dashOffset = s.offset;
        put(d, s);
      }
    };
    auto done = [&] {  // the clip takes effect after the path has been used
      if (clip) {
        std::erase_if(path, [](auto& c) { return c.pts.size() < 2; });
        for (auto& c : path) c.closed = true;
        s.clip = b_.intersect(s.clip, clip == 2 ? b_.evenOdd(path) : path);
      }
      clip = 0, path.clear(), open = false;
    };
    auto setInk = [&](Ink& k, SpacePtr cs) {
      k.space = cs, k.pattern = {};
      k.color = cs->color(cs->first());
    };
    auto fixed = [&](Ink& k, const char* name) {
      Obj o;
      o.kind = Obj::Name, o.s = name;
      k.space = space(o, {}), k.pattern = {};
      std::vector<float> c;
      for (size_t i = 0; i < v.size(); i++) c.push_back(n(i));
      k.color = k.space->color(c);
    };
    auto change = [&](Ink& k) {
      if (k.space->kind == Space::Pattern) {
        if (!v.empty() && v.back().kind == Obj::Name) k.pattern = f_.get(f_.get(res, "Pattern"), v.back().s.c_str());
        return;
      }
      std::vector<float> c;
      for (size_t i = 0; i < v.size(); i++) c.push_back(n(i));
      k.color = k.space->color(c);
    };

    Lexer x{content};
    bool said = false;  // text has been noted
    int mode = 0;
    while (!x.end() && !b_.full()) {
      const size_t was = x.at;
      Obj o = x.read(false);
      if (x.at == was) x.at++;
      if (o.kind != Obj::Op) {
        if (v.size() < 64) v.push_back(std::move(o));
        continue;
      }
      if (++ops_ > 6000000) {
        b_.note("Only the beginning of this very long drawing is used.");
        break;
      }
      const string& k = o.s;
      if (k == "m") begin({n(0), n(1)}), first = at;
      else if (k == "l") line({n(0), n(1)});
      else if (k == "c") curve({n(0), n(1)}, {n(2), n(3)}, {n(4), n(5)});
      else if (k == "v") curve(at, {n(0), n(1)}, {n(2), n(3)});
      else if (k == "y") curve({n(0), n(1)}, {n(2), n(3)}, {n(2), n(3)});
      else if (k == "h") close();
      else if (k == "re") {
        const Vec2 p{n(0), n(1)}, e{n(2), n(3)};
        begin(p), first = p, line({p.x + e.x, p.y}), line(p + e), line({p.x, p.y + e.y}), close();
      }
      else if (k == "q") { if (saved.size() < 500) saved.push_back(s); }
      else if (k == "Q") { if (!saved.empty()) s = std::move(saved.back()), saved.pop_back(); }
      else if (k == "cm") s.m = s.m * Mat{n(0), n(1), n(2), n(3), n(4), n(5)};
      else if (k == "f" || k == "F") draw(true, false, false), done();
      else if (k == "f*") draw(true, false, true), done();
      else if (k == "S") draw(false, true, false), done();
      else if (k == "s") close(), draw(false, true, false), done();
      else if (k == "B") draw(true, true, false), done();
      else if (k == "B*") draw(true, true, true), done();
      else if (k == "b") close(), draw(true, true, false), done();
      else if (k == "b*") close(), draw(true, true, true), done();
      else if (k == "n") done();
      else if (k == "W") clip = 1;
      else if (k == "W*") clip = 2;
      else if (k == "w") s.width = std::fabs(n(0));
      else if (k == "J") s.cap = std::clamp(whole(n(0)), 0, 2);
      else if (k == "j") s.join = std::clamp(whole(n(0)), 0, 2);
      else if (k == "M") s.miter = n(0);
      else if (k == "d") s.dash = v.empty() ? std::vector<float>{} : f_.nums(v[0]), s.offset = n(1);
      else if (k == "gs") { if (!v.empty()) looks(f_.get(f_.get(res, "ExtGState"), v[0].s.c_str()), s); }
      else if (k == "g") fixed(s.fill, "DeviceGray");
      else if (k == "G") fixed(s.stroke, "DeviceGray");
      else if (k == "rg") fixed(s.fill, "DeviceRGB");
      else if (k == "RG") fixed(s.stroke, "DeviceRGB");
      else if (k == "k") fixed(s.fill, "DeviceCMYK");
      else if (k == "K") fixed(s.stroke, "DeviceCMYK");
      else if (k == "cs") { if (!v.empty()) setInk(s.fill, named(v[0], res)); }
      else if (k == "CS") { if (!v.empty()) setInk(s.stroke, named(v[0], res)); }
      else if (k == "sc" || k == "scn") change(s.fill);
      else if (k == "SC" || k == "SCN") change(s.stroke);
      else if (k == "sh") {
        if (!v.empty() && !hiding_) {
          ArtBuilder::Draw d;
          d.fill = shading(f_.get(f_.get(res, "Shading"), v[0].s.c_str()), s.m, res, s.fillAlpha);
          d.path = s.clip ? *s.clip : page_, d.blend = s.blend;
          put(d, s);
        }
      }
      else if (k == "Do") {
        const Obj form = v.empty() ? Obj{} : f_.get(f_.get(res, "XObject"), v[0].s.c_str());
        const string kind = f_.get(form, "Subtype").s;
        const Obj oc = f_.raw(form, "OC");
        if (hiding_ || (oc.kind != Obj::Null && isHidden(oc))) {}
        else if (kind == "Image") pictures_++, b_.leave("a picture", "pictures");
        else if (kind == "Form") {
          State in = s;
          in.m = s.m * matrix(f_.get(form, "Matrix"));
          if (f_.get(form, "Group").d) {  // fades and blends as a whole
            in.groupAlpha *= s.fillAlpha, in.fillAlpha = in.strokeAlpha = 1;
            if (s.blend != Blend::Normal) in.groupBlend = s.blend, in.blend = Blend::Normal;
          }
          auto q = f_.nums(f_.get(form, "BBox"));
          if (q.size() > 3) {
            Path edge = makeRect({(q[0] + q[2]) / 2, (q[1] + q[3]) / 2}, std::fabs(q[2] - q[0]), std::fabs(q[3] - q[1]), 0);
            transform(edge, in.m);
            in.clip = b_.intersect(s.clip, edge);
          }
          Obj own = f_.get(form, "Resources");
          const size_t first = b_.pieces().size();
          play(f_.data(form), own.d ? own : res, in, depth + 1);
          if (f_.get(f_.get(form, "Group"), "K").n) b_.knockOut(first);
        }
      }
      else if (k == "BMC") beginMark(v.empty() ? Obj{} : v[0], {}, res);
      else if (k == "BDC") beginMark(v.empty() ? Obj{} : v[0], v.size() > 1 ? v[1] : Obj{}, res);
      else if (k == "EMC") { if (marked_.size() > marks) endMark(); }
      else if (k == "Tr") mode = whole(n(0));
      else if (k == "Tj" || k == "TJ" || k == "'" || k == "\"") {
        texts_++;
        if (!v.empty() && v.back().s.find("PDF Content") != string::npos) missing_ = true;
        if (mode != 3 && mode != 7 && !hiding_ && !std::exchange(said, true)) b_.leave("text (turn it into outlines first)");
      }
      else if (k == "BI") {  // a picture written into the page
        size_t to = x.at;
        for (;;) {
          to = content.find("EI", to + 1);
          if (to == string::npos) { to = content.size(); break; }
          if (Lexer::space(content[to - 1]) && (to + 2 >= content.size() || Lexer::space(content[to + 2]))) { to += 2; break; }
        }
        x.at = to;
        if (!hiding_) pictures_++, b_.leave("a picture", "pictures");
      }
      v.clear();
    }
    while (marked_.size() > marks) endMark();
  }
};
}  // namespace

ImportResult importPdf(const string& bytes) {
  ImportResult r;
  File f(bytes);
  if (f.locked) return r.error = "This file is locked with a password or has copying turned off. Save an unlocked copy first.", r;
  if (!f.count()) return r.error = "This file is damaged, and nothing in it can be read.", r;
  return Reader(f).run();
}
}  // namespace pp
