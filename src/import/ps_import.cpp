// Reads PostScript: .eps, .ps and Illustrator files from before version 9. Such a file is a program that
// draws, so this runs it, in a small interpreter of its own with no access to files or the computer, and
// limits on time, steps and memory. Text and pictures are left out, and named.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>

#include "print_colors.h"

namespace pp {
namespace {
using std::string;

struct Error { const char* name; };  // a PostScript error, which the program itself may catch
struct TooMuch {};                   // out of time, steps or memory: keep what has been drawn
enum class Go { On, Exit, Stop, Quit };

struct Arr;
struct Dict;
struct Str;
struct File;
struct Look;
struct Obj {
  enum Type : uint8_t { Null, Mark, Bool, Int, Real, Name, Op, String, Array, Dictionary, FileObj, Save, Saved } type = Null;
  bool run = false;  // executable
  uint32_t off = 0, len = 0;
  union {
    int64_t i;
    double d;
    Arr* a;
    Dict* dict;
    Str* s;
    File* f;
    Look* look;
  };
  Obj() : i(0) {}
  static Obj of(Type t, int64_t v = 0, bool run = false) { Obj o; o.type = t, o.i = v, o.run = run; return o; }
  static Obj real(double v) { Obj o; o.type = Real, o.d = v; return o; }
  bool number() const { return type == Int || type == Real; }
  double num() const { return type == Int ? (double)i : d; }
  bool proc() const { return type == Array && run; }
};
struct Arr { std::vector<Obj> v; };
struct Str { string s; };
struct Dict {
  std::unordered_map<uint64_t, std::pair<Obj, Obj>> v;
  int64_t most = 0;
};
struct File {
  string own;
  const string* text = nullptr;
  size_t at = 0;
  bool closed = false;
  File* under = nullptr;                 // for encrypted parts: where in the file below its end is
  std::function<size_t(size_t)> below;
  std::function<void()> fill;  // unpacks, when something is first read: what comes before that isn't data yet
  void open() {
    if (auto f = std::exchange(fill, nullptr)) f();
  }
  size_t left() const { return text->size() - std::min(at, text->size()); }
};
struct M6 {
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
  void map(double& x, double& y, bool move = true) const {
    const double u = a * x + c * y + (move ? e : 0), v = b * x + d * y + (move ? f : 0);
    x = u, y = v;
  }
  M6 after(const M6& n) const {  // n first, then this
    return {a * n.a + c * n.b, b * n.a + d * n.b, a * n.c + c * n.d, b * n.c + d * n.d, a * n.e + c * n.f + e, b * n.e + d * n.f + f};
  }
  double det() const { return a * d - b * c; }
  M6 inverse() const {
    const double k = det();
    if (!(std::fabs(k) > 1e-18) || !std::isfinite(k)) throw Error{"undefinedresult"};
    return {d / k, -b / k, -c / k, a / k, (c * f - d * e) / k, (b * e - a * f) / k};
  }
};
struct Seg {
  char kind;  // m l c h
  double v[6];
};
struct Space {
  enum Kind { Gray, Rgb, Cmyk, Cie, Tint, Indexed, Pattern } kind = Gray;
  int n = 1;
  std::shared_ptr<const Space> base;
  Obj tint, table, given;
  std::vector<double> ranges;  // of a measured color: lowest and highest of each part
};
using SpacePtr = std::shared_ptr<const Space>;
struct Look {  // the graphics state
  M6 m;
  std::vector<Seg> path;
  double sx = 0, sy = 0, px = 0, py = 0;
  bool open = false;  // there is a current point
  std::shared_ptr<const Path> clip;
  SpacePtr space = std::make_shared<Space>();
  std::vector<double> comps{0};
  Obj pattern, font, screen, transfer;
  double width = 1, miter = 10, offset = 0, flat = 1;
  int cap = 0, join = 0;
  bool adjust = false, over = false;
  std::vector<float> dash;
  Obj dashes;
  bool outlined = false;  // the path now stands for its stroke
};

constexpr double kFine = 40;  // what the program takes for the printer's dots: a fortieth of a point
constexpr double kToDeg = 57.295779513082320876, kToRad = 1 / kToDeg;

class Machine {
 public:
  explicit Machine(const string& text) : start_(std::chrono::steady_clock::now()) {
    main_ = newFile();
    main_->own = text;
    main_->text = &main_->own;
    builtins();
  }
  ImportResult run() {
    box();
    now_.m = {kFine, 0, 0, kFine, 0, 0};
    first_ = now_;
    prelude();
    try {
      Obj f = Obj::of(Obj::FileObj, 0, true);
      f.f = main_;
      const Go g = exec(f);
      if (g == Go::Stop) broke_ = true;
    } catch (const TooMuch&) {
      b_.note("It took too long, so only the first part was drawn.");
    }
    flush();
    ImportResult r = b_.finish(broke_ ? "This file could not be read. Save it again as SVG or PDF." : "There is nothing in this file that PulsePath can draw.");
    if (broke_ && r.error.empty()) r.art.left += (r.art.left.empty() ? "" : " ") + string("The file stops with an error, so something may be missing.");
    return r;
  }

 private:
  using Fn = std::function<Go()>;
  struct Builtin { string name; Fn fn; };

  // --- memory: everything lives until the end ---
  std::deque<Arr> arrs_;
  std::deque<Str> strs_;
  std::deque<Dict> dicts_;
  std::deque<File> files_;
  std::deque<Look> looks_;
  size_t used_ = 0;
  void use(size_t n) {
    used_ += n;
    if (used_ > (size_t)500 << 20) throw TooMuch{};
  }
  Obj newArray(size_t n, bool run = false) {
    if (n > 1 << 24) throw Error{"limitcheck"};
    use(n * sizeof(Obj) + 64);
    arrs_.push_back({std::vector<Obj>(n)});
    Obj o = Obj::of(Obj::Array, 0, run);
    o.a = &arrs_.back(), o.len = (uint32_t)n;
    return o;
  }
  Obj newString(string s) {
    use(s.size() + 64);
    Obj o = Obj::of(Obj::String);
    o.len = (uint32_t)s.size();
    strs_.push_back({std::move(s)});
    return o.s = &strs_.back(), o;
  }
  Obj newDict(int64_t most = 0) {
    use(120);
    dicts_.push_back({});
    Obj o = Obj::of(Obj::Dictionary);
    o.dict = &dicts_.back(), o.dict->most = most;
    return o;
  }
  File* newFile() { return use(200), files_.push_back({}), &files_.back(); }

  // --- names and keys ---
  std::unordered_map<string, int> ids_;
  std::deque<string> names_;
  int id(const string& s) {
    auto [it, made] = ids_.insert({s, (int)names_.size()});
    if (made) names_.push_back(s), use(s.size() + 80);
    return it->second;
  }
  Obj name(const string& s, bool run = false) { return Obj::of(Obj::Name, id(s), run); }
  string text(const Obj& o) const {
    if (o.type == Obj::Name) return names_[o.i];
    if (o.type == Obj::String) return o.s->s.substr(o.off, o.len);
    return "";
  }
  uint64_t key(const Obj& o) {
    auto pack = [](uint64_t t, uint64_t v) { return t << 60 | (v & ((uint64_t(1) << 60) - 1)); };
    switch (o.type) {
      case Obj::String: return pack(1, id(text(o)));
      case Obj::Name: return pack(1, o.i);
      case Obj::Real:
        if (o.d == std::floor(o.d) && std::fabs(o.d) < 1e15) return pack(2, (int64_t)o.d);
        return pack(3, std::hash<double>()(o.d));
      case Obj::Int: return pack(2, o.i);
      case Obj::Bool: return pack(4, o.i);
      case Obj::Null: case Obj::Mark: throw Error{"typecheck"};
      default: return pack(5, (uint64_t)o.i);
    }
  }
  void put(const Obj& d, const Obj& k, const Obj& v) {
    use(48);
    d.dict->v[key(k)] = {k, v};
  }
  void put(const Obj& d, const char* k, const Obj& v) { put(d, name(k), v); }
  const Obj* find(const Obj& d, uint64_t k) const {
    auto it = d.dict->v.find(k);
    return it == d.dict->v.end() ? nullptr : &it->second.second;
  }
  const Obj* find(const Obj& d, const char* k) { return d.type == Obj::Dictionary ? find(d, key(name(k))) : nullptr; }
  const Obj* lookup(const Obj& k) {
    const uint64_t h = key(k);
    for (size_t i = scopes_.size(); i-- > 0;)
      if (auto* v = find(scopes_[i], h)) return v;
    return nullptr;
  }

  // --- the stacks ---
  std::vector<Obj> st_, scopes_;
  Obj system_, user_, global_, errors_, errorInfo_, status_;
  std::unordered_map<string, Obj> kinds_;  // resources, by category
  void push(const Obj& o) {
    if (st_.size() > 400000) throw Error{"stackoverflow"};
    st_.push_back(o);
  }
  void push(double v) { push(Obj::real(v)); }
  void pushInt(int64_t v) { push(Obj::of(Obj::Int, v)); }
  void pushBool(bool v) { push(Obj::of(Obj::Bool, v)); }
  const Obj& top(size_t i = 0) const {
    if (i >= st_.size()) throw Error{"stackunderflow"};
    return st_[st_.size() - 1 - i];
  }
  const Obj& top(size_t i, Obj::Type t) const {
    const Obj& o = top(i);
    if (o.type != t) throw Error{"typecheck"};
    return o;
  }
  double num(size_t i) const {
    const Obj& o = top(i);
    if (!o.number()) throw Error{"typecheck"};
    return o.num();
  }
  int64_t whole(size_t i) const {
    const Obj& o = top(i);
    if (o.type == Obj::Real && o.d == std::floor(o.d) && std::fabs(o.d) < 1e15) return (int64_t)o.d;
    if (o.type != Obj::Int) throw Error{"typecheck"};
    return o.i;
  }
  void drop(size_t n) { st_.resize(st_.size() - n); }
  size_t toMark() const {
    for (size_t i = st_.size(); i-- > 0;)
      if (st_[i].type == Obj::Mark) return st_.size() - 1 - i;
    throw Error{"unmatchedmark"};
  }
  std::vector<double> numbers(const Obj& o, size_t atLeast = 0) const {
    std::vector<double> v;
    if (o.type == Obj::Array)
      for (uint32_t i = 0; i < o.len; i++) {
        const Obj& k = o.a->v[o.off + i];
        if (!k.number()) throw Error{"typecheck"};
        v.push_back(k.num());
      }
    if (v.size() < atLeast) throw Error{"rangecheck"};
    return v;
  }
  Obj numbersToArray(const std::vector<double>& v) {
    Obj o = newArray(v.size());
    for (size_t i = 0; i < v.size(); i++) o.a->v[i] = Obj::real(v[i]);
    return o;
  }

  // --- running ---
  std::vector<Builtin> ops_;
  std::chrono::steady_clock::time_point start_;
  int64_t steps_ = 0;
  int depth_ = 0;
  bool broke_ = false;
  File* main_;
  std::vector<File*> reading_;

  void tick() {
    if (!(++steps_ & 1023) && std::chrono::steady_clock::now() - start_ > std::chrono::seconds(8)) throw TooMuch{};
  }
  struct Deeper {
    int& d;
    explicit Deeper(int& x) : d(x) {
      if (++d > 400) { d--; throw Error{"execstackoverflow"}; }
    }
    ~Deeper() { d--; }
  };
  Go fail(const char* what, const Obj& by) {
    put(errorInfo_, "newerror", Obj::of(Obj::Bool, 1)), put(errorInfo_, "errorname", name(what)), put(errorInfo_, "command", by);
    if (const Obj* h = find(errors_, what); h && h->proc()) {
      push(by);
      return call(*h);
    }
    return Go::Stop;
  }
  // Runs one thing the way the interpreter meets it: procedures inside a procedure are only pushed.
  Go step(const Obj& o) {
    tick();
    if (!o.run || o.type == Obj::Array) return push(o), Go::On;
    return exec(o);
  }
  Go exec(const Obj& given) {
    Obj o = given;
    for (;;) {
      if (!o.run) return push(o), Go::On;
      switch (o.type) {
        case Obj::Name: {
          const Obj* v = lookup(o);
          if (!v) return fail("undefined", o);
          if (!v->run) return push(*v), Go::On;
          if (v->type == Obj::Op || v->type == Obj::Array) { o = *v; continue; }
          tick();
          o = *v;
          continue;
        }
        case Obj::Op:
          try {
            return ops_[o.i].fn();
          } catch (const Error& e) {
            return fail(e.name, o);
          }
        case Obj::Array: return call(o);
        case Obj::String: {
          File* f = newFile();
          f->own = text(o), f->text = &f->own;
          return read(f);
        }
        case Obj::FileObj: return read(o.f);
        case Obj::Null: return Go::On;
        default: return push(o), Go::On;
      }
    }
  }
  Go call(const Obj& p) {
    try {
      Deeper d(depth_);
      const Arr* a = p.a;  // arrays never shrink
      for (uint32_t i = 0; i < p.len; i++)
        if (Go g = step(Obj(a->v[p.off + i])); g != Go::On) return g;
      return Go::On;
    } catch (const Error& e) {
      return fail(e.name, name("call"));
    }
  }
  Go read(File* f) {
    try {
      Deeper d(depth_);
      f->open();
      reading_.push_back(f);
      Go g = Go::On;
      Obj o;
      while (g == Go::On && !f->closed && token(*f, o)) g = step(o);
      reading_.pop_back();
      end(f);
      return g;
    } catch (const Error& e) {
      reading_.pop_back();
      return fail(e.name, name("token"));
    }
  }
  void end(File* f) {  // an encrypted part is over: carry on right behind it
    if (!f->under) return;
    f->under->at = std::max(f->under->at, std::min(f->under->text->size(), f->below(f->at)));
    f->under = nullptr;
  }

  // --- reading text ---
  static bool space(unsigned char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
  static bool cuts(unsigned char c) { return space(c) || strchr("()<>[]{}/%", c); }
  bool token(File& f, Obj& o, int depth = 0) {
    const string& t = *f.text;
    size_t& at = f.at;
    for (;;) {
      while (at < t.size() && space(t[at])) at++;
      if (at >= t.size()) return false;
      if (t[at] != '%') break;
      while (at < t.size() && t[at] != '\n' && t[at] != '\r') at++;
    }
    const char c = t[at];
    if (c == '(') {
      string s;
      int open = 1;
      for (at++; at < t.size(); at++) {
        char k = t[at];
        if (k == '(') open++;
        if (k == ')' && !--open) break;
        if (k == '\r') { k = '\n'; if (at + 1 < t.size() && t[at + 1] == '\n') at++; }
        if (k == '\\' && at + 1 < t.size()) {
          k = t[++at];
          if (k >= '0' && k <= '7') {
            int v = 0, n = 0;
            while (n < 3 && at < t.size() && t[at] >= '0' && t[at] <= '7') v = v * 8 + t[at++] - '0', n++;
            at--, k = (char)v;
          } else if (k == '\n') continue;
          else if (k == '\r') { if (at + 1 < t.size() && t[at + 1] == '\n') at++; continue; }
          else k = k == 'n' ? '\n' : k == 'r' ? '\r' : k == 't' ? '\t' : k == 'b' ? '\b' : k == 'f' ? '\f' : k;
        }
        s += k;
      }
      at++;
      if (at > t.size()) at = t.size();
      return o = newString(std::move(s)), true;
    }
    if (c == '<' && at + 1 < t.size() && t[at + 1] != '<') {
      const bool dense = t[at + 1] == '~';
      const size_t from = at + (dense ? 2 : 1);
      size_t to = t.find('>', from);
      if (to == string::npos) to = t.size();
      at = std::min(t.size(), to + 1);
      return o = newString(dense ? unpackAscii85(t.substr(from, to - from)) : unpackHex(t.substr(from, to - from))), true;
    }
    if (c == '<' || c == '>') {
      const bool two = at + 1 < t.size() && t[at + 1] == c;
      at += two ? 2 : 1;
      if (!two) throw Error{"syntaxerror"};
      return o = name(c == '<' ? "<<" : ">>", true), true;
    }
    if (c == '[' || c == ']') return at++, o = name(string(1, c), true), true;
    if (c == '{') {
      if (depth > 100) throw Error{"limitcheck"};
      at++;
      std::vector<Obj> v;
      Obj k;
      for (;;) {
        if (!token(f, k, depth + 1)) throw Error{"syntaxerror"};
        if (k.type == Obj::Null && k.i == 1) break;
        v.push_back(k);
      }
      o = newArray(0, true);
      use(v.size() * sizeof(Obj));
      o.len = (uint32_t)v.size(), o.a->v = std::move(v);
      return true;
    }
    if (c == '}') {
      at++;
      if (!depth) throw Error{"syntaxerror"};
      return o = Obj::of(Obj::Null, 1), true;
    }
    if (c == ')') { at++; throw Error{"syntaxerror"}; }
    const size_t slash = c == '/' ? (at + 1 < t.size() && t[at + 1] == '/' ? 2 : 1) : 0;
    at += slash;
    const size_t from = at;
    while (at < t.size() && !cuts(t[at])) at++;
    const string w = t.substr(from, at - from);
    if (!slash && at < t.size() && space(t[at])) {  // one space belongs to the word, which matters before data
      if (t[at] == '\r' && at + 1 < t.size() && t[at + 1] == '\n') at++;
      at++;
    }
    if (slash == 2) {
      const Obj* v = lookup(name(w));
      if (!v) throw Error{"undefined"};
      return o = *v, true;
    }
    if (slash) return o = name(w), true;
    if (number(w, o)) return true;
    if (w.empty()) { at++; return token(f, o, depth); }
    return o = name(w, true), true;
  }
  static bool number(const string& w, Obj& o) {
    if (w.empty() || !(isdigit((unsigned char)w[0]) || ((w[0] == '-' || w[0] == '+' || w[0] == '.') && w.size() > 1))) return false;
    if (const size_t h = w.find('#'); h != string::npos && h > 0 && h < 3) {
      const int base = atoi(w.c_str());
      if (base < 2 || base > 36 || h + 1 >= w.size()) return false;
      char* end;
      const unsigned long long v = strtoull(w.c_str() + h + 1, &end, base);
      return !*end && (o = Obj::of(Obj::Int, (int32_t)(uint32_t)v), true);
    }
    size_t digits = 0, dots = 0;
    for (size_t i = 0; i < w.size(); i++) {
      const char c = w[i];
      if (isdigit((unsigned char)c)) digits++;
      else if (c == '.') { if (dots++) return false; }
      else if ((c == 'e' || c == 'E') && digits) {
        size_t k = i + 1;
        if (k < w.size() && (w[k] == '-' || w[k] == '+')) k++;
        if (k >= w.size() || w.find_first_not_of("0123456789", k) != string::npos) return false;
        dots = 1;
        break;
      } else if (!(i == 0 && (c == '-' || c == '+'))) return false;
    }
    if (!digits) return false;
    const double v = atof(w.c_str());
    if (!std::isfinite(v)) throw Error{"limitcheck"};
    return o = dots || std::fabs(v) > 2147483648. ? Obj::real(v) : Obj::of(Obj::Int, (int64_t)v), true;
  }

  // --- drawing ---
  ArtBuilder b_;
  Look now_, first_;
  struct Kept { Look look; bool bySave; };
  std::vector<Kept> gs_;
  Vec2 corner_{0, 792};  // top left of the page, in points
  double hair_ = 0.25;
  std::optional<ArtBuilder::Draw> held_;  // a fill that may get a line around it
  std::shared_ptr<const Path> heldClip_;
  int texts_ = 0;

  void box() {
    const string& t = main_->own;
    for (const char* k : {"%%HiResBoundingBox:", "%%BoundingBox:"})
      for (size_t at = t.find(k); at != string::npos; at = t.find(k, at + 1)) {
        float v[4];
        if (sscanf(t.c_str() + at + strlen(k), "%f %f %f %f", v, v + 1, v + 2, v + 3) != 4 || !(v[2] > v[0]) || !(v[3] > v[1])) continue;
        corner_ = {v[0], v[3]};
        hair_ = std::max(v[2] - v[0], v[3] - v[1]) / 1500;
        // The page is cut to whole points.
        if (const size_t w = t.find("%%BoundingBox:"); w != string::npos && sscanf(t.c_str() + w + 14, "%f %f %f %f", v, v + 1, v + 2, v + 3) == 4 && v[2] > v[0]) corner_ = {v[0], v[3]};
        return;
      }
  }
  Mat page(const M6& m) const {
    const double k = 1 / kFine;
    return {(float)(m.a * k), (float)(-m.b * k), (float)(m.c * k), (float)(-m.d * k), (float)(m.e * k - corner_.x), (float)(corner_.y - m.f * k)};
  }
  Path toPage(const std::vector<Seg>& segs, bool areas) const {  // in points, from the top left
    Path p;
    auto at = [&](double x, double y) { return Vec2{(float)(x / kFine - corner_.x), (float)(corner_.y - y / kFine)}; };
    for (auto& s : segs) {
      if (s.kind == 'm') p.push_back({{{at(s.v[0], s.v[1]), {}, {}}}, false});
      else if (p.empty()) continue;
      else if (s.kind == 'h') {
        auto& q = p.back().pts;
        if (q.size() > 2 && length(q.back().p - q[0].p) < 1e-4f * (1 + length(q[0].p))) q[0].in = q.back().in, q.pop_back();
        p.back().closed = true;
      } else {
        if (p.back().closed) p.push_back({{{p.back().pts[0].p, {}, {}}}, false});
        auto& q = p.back().pts;
        if (s.kind == 'l') q.push_back({at(s.v[0], s.v[1]), {}, {}});
        else {
          const Vec2 e = at(s.v[4], s.v[5]);
          q.back().out = at(s.v[0], s.v[1]) - q.back().p;
          q.push_back({e, at(s.v[2], s.v[3]) - e, {}});
        }
      }
    }
    std::erase_if(p, [](auto& c) { return c.pts.size() < 2; });
    if (areas)
      for (auto& c : p) c.closed = true;
    return p;
  }
  void flush() {
    if (held_) b_.add(*held_);
    held_.reset();
  }
  static bool same(const Path& a, const Path& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
      if (a[i].pts.size() != b[i].pts.size()) return false;
      for (size_t k = 0; k < a[i].pts.size(); k++)
        if (length(a[i].pts[k].p - b[i].pts[k].p) > 1e-3f || length(a[i].pts[k].out - b[i].pts[k].out) > 1e-3f) return false;
    }
    return true;
  }
  void paint(const std::vector<Seg>& path, bool evenOdd, bool stroke) {
    Path p = toPage(path, !stroke);
    if (p.empty()) return;
    const Paint ink = color();
    if (ink.kind == Paint::None) return;
    if (!stroke) {
      flush();
      ArtBuilder::Draw d;
      d.fill = ink, d.path = std::move(p), d.evenOdd = evenOdd, d.clip = now_.clip;
      held_ = std::move(d);
      return;
    }
    const Mat m = page(now_.m);
    if (!m.invertible()) return;
    if (held_ && held_->clip == now_.clip && held_->stroke.kind == Paint::None && same(held_->path, p)) {
      for (size_t i = 0; i < p.size(); i++) held_->path[i].closed = p[i].closed;
      if (std::any_of(p.begin(), p.end(), [](auto& c) { return !c.closed; })) flush();  // a fill closes what the line leaves open
    } else flush();
    ArtBuilder::Draw d = held_ ? *held_ : ArtBuilder::Draw{};
    if (!held_) d.path = std::move(p), d.clip = now_.clip;
    held_.reset();
    d.stroke = ink, d.place = m;
    transform(d.path, m.inverse());
    d.width = (float)std::max(now_.width, hair_ / std::max(1e-6f, m.scale()));
    d.miter = (float)std::max(1., now_.miter), d.cap = now_.cap, d.join = now_.join, d.dash = now_.dash, d.dashOffset = (float)now_.offset;
    b_.add(d);
  }
  void clip(const std::vector<Seg>& path, bool evenOdd) {
    Path p = toPage(path, true);
    if (evenOdd) p = b_.evenOdd(p);
    now_.clip = b_.intersect(now_.clip, std::move(p));
  }
  Color color(const Space& s, std::vector<double> c, int deep = 0) {
    auto at = [&](size_t i) { return i < c.size() ? (float)c[i] : 0.f; };
    switch (s.kind) {
      case Space::Gray: return {clamp01(at(0)), clamp01(at(0)), clamp01(at(0)), 1};
      case Space::Rgb: return {clamp01(at(0)), clamp01(at(1)), clamp01(at(2)), 1};
      case Space::Cmyk: return fromCmyk(at(0), at(1), at(2), at(3));
      case Space::Cie: return measured(s, c);
      case Space::Indexed:
      case Space::Tint: {
        if (!s.base || deep > 4) return {0, 0, 0, 1};
        const size_t n = s.base->n;
        std::vector<double> v;
        if (s.kind == Space::Indexed && s.table.type == Obj::String) {
          const int64_t i = std::clamp<int64_t>((int64_t)at(0), 0, 4095);
          const string t = text(s.table);
          for (size_t k = 0; k < n; k++) {
            const double b = i * n + k < t.size() ? (unsigned char)t[i * n + k] / 255. : 0;
            v.push_back(s.base->ranges.size() > k * 2 + 1 ? s.base->ranges[k * 2] + b * (s.base->ranges[k * 2 + 1] - s.base->ranges[k * 2]) : b);
          }
        } else {
          const Obj& f = s.kind == Space::Indexed ? s.table : s.tint;
          const size_t was = st_.size();
          for (double k : c) s.kind == Space::Indexed ? pushInt((int64_t)k) : push(k);
          const Go g = exec(f);
          if (g == Go::On && st_.size() >= was + n)
            for (size_t k = 0; k < n; k++) v.push_back(num(n - 1 - k));
          if (st_.size() > was) st_.resize(was);
          if (v.empty()) return {1 - clamp01(at(0)), 1 - clamp01(at(0)), 1 - clamp01(at(0)), 1};
        }
        return color(*s.base, v, deep + 1);
      }
      default: return {0.5f, 0.5f, 0.5f, 1};
    }
  }
  // A color given by how it was measured (CIE), which needs the steps the PostScript manual lists.
  Color measured(const Space& s, std::vector<double> c) {
    const Obj& d = s.table;
    c.resize(s.n);
    auto list = [&](const char* k, std::vector<double> otherwise) {
      const Obj* o = find(d, k);
      auto v = o ? numbers(*o) : otherwise;
      return v.size() < otherwise.size() ? otherwise : v;
    };
    auto keep = [](std::vector<double>& v, const std::vector<double>& r) {
      for (size_t i = 0; i < v.size() && i * 2 + 1 < r.size(); i++) v[i] = std::max(r[i * 2], std::min(r[i * 2 + 1], v[i]));
    };
    auto through = [&](const Obj& p, double x) {
      const size_t was = st_.size();
      push(x);
      if (p.proc() && call(p) == Go::On && st_.size() > was && top().number()) x = top().num();
      if (st_.size() > was) st_.resize(was);
      return x;
    };
    auto decode = [&](const char* k, std::vector<double>& v) {
      const Obj* o = find(d, k);
      if (!o || o->type != Obj::Array) return;
      if (o->run) v[0] = through(*o, v[0]);
      else for (size_t i = 0; i < v.size() && i < o->len; i++) v[i] = through(o->a->v[o->off + i], v[i]);
    };
    auto times = [](const std::vector<double>& v, const std::vector<double>& m) {
      return std::vector<double>{v[0] * m[0] + v[1] * m[3] + v[2] * m[6], v[0] * m[1] + v[1] * m[4] + v[2] * m[7], v[0] * m[2] + v[1] * m[5] + v[2] * m[8]};
    };
    const std::vector<double> same{1, 0, 0, 0, 1, 0, 0, 0, 1}, unit{0, 1, 0, 1, 0, 1, 0, 1};
    keep(c, s.ranges);
    std::vector<double> abc = c;
    if (s.n > 1 && find(d, "Table")) {  // DEF and DEFG look up where they are in a table
      const Obj table = *find(d, "Table");
      decode(s.n == 3 ? "DecodeDEF" : "DecodeDEFG", c);
      const auto r = list(s.n == 3 ? "RangeHIJ" : "RangeHIJK", {unit.begin(), unit.begin() + s.n * 2}), to = list("RangeABC", {0, 1, 0, 1, 0, 1});
      keep(c, r);
      if (table.type != Obj::Array || table.len != (uint32_t)s.n + 1) throw Error{"rangecheck"};
      std::vector<int> size, at;
      std::vector<double> part;
      for (int i = 0; i < s.n; i++) {
        const Obj& k = table.a->v[table.off + i];
        size.push_back(k.type == Obj::Int ? (int)std::clamp<int64_t>(k.i, 1, 1024) : 1);
        const double x = r[i * 2 + 1] > r[i * 2] ? (c[i] - r[i * 2]) / (r[i * 2 + 1] - r[i * 2]) * (size[i] - 1) : 0;
        at.push_back(std::clamp((int)x, 0, std::max(0, size[i] - 2))), part.push_back(x - at[i]);
      }
      abc.assign(3, 0);
      for (int k = 0; k < 1 << s.n; k++) {
        double w = 1;
        int i[4];
        for (int q = 0; q < s.n; q++) i[q] = std::min(size[q] - 1, at[q] + (k >> q & 1)), w *= k >> q & 1 ? part[q] : 1 - part[q];
        if (w == 0) continue;
        Obj o = table.a->v[table.off + s.n];
        for (int q = 0; q + 2 < s.n; q++) {
          if (o.type != Obj::Array || (uint32_t)i[q] >= o.len) throw Error{"rangecheck"};
          o = Obj(o.a->v[o.off + i[q]]);
        }
        const size_t b = ((size_t)i[s.n - 2] * size[s.n - 1] + i[s.n - 1]) * 3;
        if (o.type != Obj::String || b + 3 > o.len) throw Error{"rangecheck"};
        for (int q = 0; q < 3; q++) abc[q] += w * (to[q * 2] + (unsigned char)o.s->s[o.off + b + q] / 255. * (to[q * 2 + 1] - to[q * 2]));
      }
    } else if (s.n == 4) return fromCmyk((float)c[0], (float)c[1], (float)c[2], (float)c[3]);
    std::vector<double> lmn;
    if (s.n == 1) {
      decode("DecodeA", abc);
      const auto m = list("MatrixA", {1, 1, 1});
      lmn = {abc[0] * m[0], abc[0] * m[1], abc[0] * m[2]};
    } else decode("DecodeABC", abc), lmn = times(abc, list("MatrixABC", same));
    keep(lmn, list("RangeLMN", {0, 1, 0, 1, 0, 1}));
    decode("DecodeLMN", lmn);
    const auto xyz = times(lmn, list("MatrixLMN", same)), white = list("WhitePoint", {0.9505, 1, 1.089});
    auto curve = [](double v) { return v > 216. / 24389 ? std::cbrt(v) : (24389. / 27 * v + 16) / 116; };
    const double x = curve(xyz[0] / std::max(1e-3, white[0])), y = curve(xyz[1] / std::max(1e-3, white[1])), z = curve(xyz[2] / std::max(1e-3, white[2]));
    return fromLab((float)(116 * y - 16), (float)(500 * (x - y)), (float)(200 * (y - z)));
  }
  Paint color() {
    if (now_.space->kind != Space::Pattern) {
      const Color c = color(*now_.space, now_.comps);
      return {Paint::Solid, c, c};
    }
    const Obj p = now_.pattern;
    if (p.type != Obj::Dictionary) return {};
    const Obj* kind = find(p, "PatternType");
    if (kind && kind->num() == 2)
      if (const Obj* sh = find(p, "Shading")) {
        M6 m = first_.m;
        if (const Obj* k = find(p, "Made")) m = matrix(*k);
        return shading(*sh, m);
      }
    b_.leave("a pattern", "patterns");
    return {Paint::Solid, {0.5f, 0.5f, 0.5f, 1}, {}};
  }
  Paint shading(const Obj& sh, const M6& m) {
    const Obj *type = find(sh, "ShadingType"), *cs = find(sh, "ColorSpace"), *at = find(sh, "Coords"), *fn = find(sh, "Function"), *dom = find(sh, "Domain"), *ext = find(sh, "Extend");
    const int t = type && type->number() ? (int)std::clamp(type->num(), 0., 9.) : 0;
    if ((t != 2 && t != 3) || !cs || !at || !fn) {
      b_.leave(t >= 4 ? "a mesh gradient" : "a gradient it doesn't know", t >= 4 ? "mesh gradients" : "gradients it doesn't know");
      return {};
    }
    const auto c = numbers(*at, t == 2 ? 4 : 6);
    const SpacePtr space = toSpace(*cs);
    std::vector<double> d = dom ? numbers(*dom, 2) : std::vector<double>{0, 1};
    auto color = [&](float x) { return this->color(*space, function(*fn, {d[0] + x * (d[1] - d[0])})); };
    std::vector<float> edges;
    if (const Obj* b = find(*fn, "Bounds"))
      for (double v : numbers(*b))
        if (d[1] > d[0]) edges.push_back((float)((v - d[0]) / (d[1] - d[0])));
    bool before = false, after = false;
    if (ext && ext->type == Obj::Array && ext->len > 1) before = ext->a->v[ext->off].i, after = ext->a->v[ext->off + 1].i;
    auto p = [&](int i) { return Vec2{(float)c[i], (float)c[i + 1]}; };
    const Mat k = page(m);
    if (t == 2) return straightGradient(k, p(0), p(2), color, edges, before, after);
    return roundGradient(k, p(0), (float)c[2], p(3), (float)c[5], color, edges, before, after, b_);
  }
  std::vector<double> function(const Obj& f, std::vector<double> in, int deep = 0) {
    std::vector<double> out;
    if (deep > 8) return out;
    if (f.type == Obj::Array && !f.run) {
      for (uint32_t i = 0; i < f.len && i < 32; i++) {
        auto v = function(f.a->v[f.off + i], in, deep + 1);
        out.push_back(v.empty() ? 0 : v[0]);
      }
      return out;
    }
    if (f.type != Obj::Dictionary) throw Error{"typecheck"};
    auto list = [&](const char* k, std::vector<double> otherwise) { const Obj* o = find(f, k); return o ? numbers(*o) : otherwise; };
    const Obj* type = find(f, "FunctionType");
    const int t = type && type->number() ? (int)std::clamp(type->num(), -1., 9.) : -1;
    const auto dom = list("Domain", {0, 1}), range = list("Range", {});
    for (size_t i = 0; i < in.size() && i * 2 + 1 < dom.size(); i++) in[i] = std::max(dom[i * 2], std::min(dom[i * 2 + 1], in[i]));
    const double x = in.empty() ? 0 : in[0];
    if (t == 2) {
      const auto a = list("C0", {0}), b = list("C1", {1});
      const Obj* n = find(f, "N");
      const double k = std::pow(std::max(0., x), n && n->number() ? n->num() : 1);
      for (size_t i = 0; i < a.size() && i < b.size(); i++) out.push_back(a[i] + k * (b[i] - a[i]));
    } else if (t == 3) {
      const auto bounds = list("Bounds", {}), code = list("Encode", {});
      const Obj* parts = find(f, "Functions");
      if (!parts || parts->type != Obj::Array || !parts->len || bounds.size() + 1 < parts->len || code.size() < parts->len * 2 || dom.size() < 2) throw Error{"rangecheck"};
      size_t i = 0;
      while (i + 1 < parts->len && x >= bounds[i]) i++;
      const double lo = i ? bounds[i - 1] : dom[0], hi = i + 1 < parts->len ? bounds[i] : dom[1];
      out = function(parts->a->v[parts->off + i], {code[i * 2] + (hi > lo ? (x - lo) / (hi - lo) : 0) * (code[i * 2 + 1] - code[i * 2])}, deep + 1);
    } else if (t == 0) {  // a table, along its first direction
      const Obj *data = find(f, "DataSource"), *bits = find(f, "BitsPerSample");
      const auto size = list("Size", {});
      const size_t n = range.size() / 2, w = bits && bits->number() ? (size_t)std::clamp(bits->num(), 0., 32.) / 8 : 1;
      if (!data || size.size() != 1 || !n || !w || dom.size() < 2) throw Error{"rangecheck"};
      if (data->type == Obj::FileObj) {  // read it once
        const size_t need = (size_t)std::clamp(size[0], 0., 1e5) * n * w;
        File& k = *data->f;
        k.open();
        const size_t have = k.text->size() > k.at ? std::min(need, k.text->size() - k.at) : 0;
        const Obj s = newString(k.text->substr(std::min(k.at, k.text->size()), have));
        k.at += have;
        put(f, "DataSource", s), data = find(f, "DataSource");
      }
      if (data->type != Obj::String) throw Error{"typecheck"};
      const auto code = list("Encode", {0, size[0] - 1}), decode = list("Decode", range);
      const double at = std::clamp(code[0] + (dom[1] > dom[0] ? (x - dom[0]) / (dom[1] - dom[0]) : 0) * (code[1] - code[0]), 0., std::max(0., size[0] - 1)), lo = std::floor(at);
      auto sample = [&](double i, size_t k) {
        const size_t b = (size_t)(std::min(i, size[0] - 1) * n + k) * w;
        if (b + w > data->len) return 0.;
        double v = 0, most = 0;
        for (size_t q = 0; q < w; q++) v = v * 256 + (unsigned char)data->s->s[data->off + b + q], most = most * 256 + 255;
        return v / most;
      };
      for (size_t k = 0; k < n; k++) {
        const double v = sample(lo, k) + (at - lo) * (sample(lo + 1, k) - sample(lo, k));
        out.push_back(decode[k * 2] + v * (decode[k * 2 + 1] - decode[k * 2]));
      }
    } else throw Error{"rangecheck"};
    for (size_t i = 0; i < out.size() && i * 2 + 1 < range.size(); i++) out[i] = std::max(range[i * 2], std::min(range[i * 2 + 1], out[i]));
    return out;
  }
  SpacePtr toSpace(const Obj& o, int deep = 0) {
    auto s = std::make_shared<Space>();
    s->given = o;
    if (deep > 6) throw Error{"limitcheck"};
    auto at = [&](size_t i) -> Obj { return i < o.len ? o.a->v[o.off + i] : Obj{}; };
    const string n = o.type == Obj::Array ? text(at(0)) : text(o);
    auto plain = [&](Space::Kind k, int c) { return s->kind = k, s->n = c, s; };
    if (n == "DeviceGray") return plain(Space::Gray, 1);
    if (n == "DeviceRGB") return plain(Space::Rgb, 3);
    if (n == "DeviceCMYK") return plain(Space::Cmyk, 4);
    if (n.compare(0, 8, "CIEBased") == 0 && at(1).type == Obj::Dictionary) {
      const string kind = n.substr(8);
      if (kind != "A" && kind != "ABC" && kind != "DEF" && kind != "DEFG") throw Error{"rangecheck"};
      plain(Space::Cie, (int)kind.size()), s->table = at(1);
      if (const Obj* r = find(at(1), ("Range" + kind).c_str())) s->ranges = numbers(*r);
      if (s->ranges.size() < kind.size() * 2) {
        s->ranges.clear();
        for (size_t i = 0; i < kind.size(); i++) s->ranges.insert(s->ranges.end(), {0, 1});
      }
      return s;
    }
    if (n == "Pattern") {
      plain(Space::Pattern, 0);
      if (o.type == Obj::Array && o.len > 1) s->base = toSpace(at(1), deep + 1);
      return s;
    }
    if (n == "Separation" || n == "DeviceN") {
      plain(Space::Tint, 1);
      if (at(1).type == Obj::Array) s->n = (int)at(1).len;
      s->base = toSpace(at(2), deep + 1), s->tint = at(3), s->tint.run = true;
      return s;
    }
    if (n == "Indexed") {
      plain(Space::Indexed, 1);
      s->base = toSpace(at(1), deep + 1), s->table = at(3);
      return s;
    }
    if (auto it = kinds_.find("ColorSpace"); it != kinds_.end() && o.type != Obj::Array && !n.empty())
      if (const Obj* r = find(it->second, n.c_str()); r && key(*r) != key(o)) return toSpace(*r, deep + 1);
    throw Error{"undefined"};
  }
  void plainColor(Space::Kind k, int n, std::vector<double> c) {
    static const std::shared_ptr<const Space> plain[] = {std::make_shared<Space>(Space{Space::Gray, 1, {}, {}, {}, {}}), std::make_shared<Space>(Space{Space::Rgb, 3, {}, {}, {}, {}}), std::make_shared<Space>(Space{Space::Cmyk, 4, {}, {}, {}, {}})};
    (void)n;
    now_.space = plain[k], now_.comps = std::move(c);
  }
  M6 matrix(const Obj& o) const {
    auto v = numbers(o, 6);
    return {v[0], v[1], v[2], v[3], v[4], v[5]};
  }
  void intoMatrix(const Obj& o, const M6& m) {
    if (o.type != Obj::Array || o.len < 6) throw Error{"rangecheck"};
    const double v[] = {m.a, m.b, m.c, m.d, m.e, m.f};
    for (int i = 0; i < 6; i++) o.a->v[o.off + i] = Obj::real(v[i]);
  }

  // --- paths ---
  void addSeg(char kind, std::initializer_list<double> v) {
    if (now_.path.size() > 2000000) throw Error{"limitcheck"};
    Seg s{kind, {}};
    std::copy(v.begin(), v.end(), s.v);
    for (double k : s.v)
      if (!std::isfinite(k) || std::fabs(k) > 1e12) throw Error{"limitcheck"};
    use(sizeof s);
    now_.path.push_back(s);
  }
  void moveTo(double x, double y) {  // on the page
    if (!now_.path.empty() && now_.path.back().kind == 'm') now_.path.pop_back();
    addSeg('m', {x, y}), now_.sx = now_.px = x, now_.sy = now_.py = y, now_.open = true, now_.outlined = false;
  }
  void lineTo(double x, double y) {
    if (!now_.open) throw Error{"nocurrentpoint"};
    if (now_.path.empty() || now_.path.back().kind == 'h') addSeg('m', {now_.px, now_.py});
    addSeg('l', {x, y}), now_.px = x, now_.py = y;
  }
  void curveTo(double a, double b, double c, double d, double x, double y) {
    if (!now_.open) throw Error{"nocurrentpoint"};
    if (now_.path.empty() || now_.path.back().kind == 'h') addSeg('m', {now_.px, now_.py});
    addSeg('c', {a, b, c, d, x, y}), now_.px = x, now_.py = y;
  }
  void close() {
    if (!now_.open || now_.path.empty() || now_.path.back().kind == 'h') return;
    addSeg('h', {}), now_.px = now_.sx, now_.py = now_.sy;
  }
  void forget() { now_.path.clear(), now_.open = false, now_.outlined = false; }
  void arc(double x, double y, double r, double from, double to, bool clockwise) {
    for (double v : {x, y, r, from, to})
      if (!std::isfinite(v)) throw Error{"undefinedresult"};
    if (!clockwise && to < from) to += std::ceil((from - to) / 360) * 360;
    if (clockwise && to > from) to -= std::ceil((to - from) / 360) * 360;
    if (std::fabs(to - from) > 36000) throw Error{"limitcheck"};
    const int n = std::max(1, (int)std::ceil(std::fabs(to - from) / 90 - 1e-9));
    const double turn = (to - from) * kToRad / n, k = 4. / 3 * std::tan(turn / 4);
    auto at = [&](double t, double in, double& u, double& v) {
      u = x + r * (std::cos(t) - in * std::sin(t)), v = y + r * (std::sin(t) + in * std::cos(t));
      now_.m.map(u, v);
    };
    double u, v;
    at(from * kToRad, 0, u, v);
    now_.open ? lineTo(u, v) : moveTo(u, v);
    for (int i = 0; i < n; i++) {
      const double t = from * kToRad + i * turn;
      double p[6];
      at(t, k, p[0], p[1]), at(t + turn, -k, p[2], p[3]), at(t + turn, 0, p[4], p[5]);
      curveTo(p[0], p[1], p[2], p[3], p[4], p[5]);
    }
  }
  std::vector<Seg> boxes(size_t& used) {  // the operands of rectfill and its relatives
    std::vector<double> v;
    if (top().type == Obj::Array) v = numbers(top()), used = 1;
    else if (top().type == Obj::String) throw Error{"typecheck"};
    else v = {num(3), num(2), num(1), num(0)}, used = 4;
    std::vector<Seg> out;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
      const double x = v[i], y = v[i + 1], w = v[i + 2], h = v[i + 3];
      const double c[4][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
      for (int k = 0; k < 4; k++) {
        double a = c[k][0], b = c[k][1];
        now_.m.map(a, b);
        out.push_back({k ? 'l' : 'm', {a, b}});
      }
      out.push_back({'h', {}});
    }
    return out;
  }
  void userPath(const Obj& o) {  // a path written as a procedure
    if (o.type != Obj::Array) throw Error{"typecheck"};
    if (!o.run && o.len == 2) throw Error{"typecheck"};  // the packed kind is hardly ever used
    if (call(o) != Go::On) throw Error{"typecheck"};
  }

  // --- pictures: their data has to be read past, even though they are left out ---
  Go picture(const Obj& source, size_t bytes, int planes) {
    b_.leave("a picture", "pictures");
    if (source.type == Obj::FileObj) {
      File& f = *source.f;
      f.open();
      f.at += std::min(f.left(), bytes * planes);
    } else if (source.type == Obj::Array) {
      for (size_t got = 0; got < bytes;) {
        if (Go g = call(source); g != Go::On) return g;
        const size_t n = top(0, Obj::String).len;
        drop(1);
        if (!n) break;
        got += n;
      }
    }
    return Go::On;
  }
  static size_t rowBytes(double w, double bits, int comps) {
    if (!(w >= 0) || w > 1e6 || !(bits > 0) || bits > 16) throw Error{"rangecheck"};
    return ((size_t)w * (size_t)bits * comps + 7) / 8;
  }
  // `dataDict` or the old way with five operands.
  Go image(bool mask) {
    if (top().type == Obj::Dictionary) {
      Obj d = top();
      drop(1);
      if (const Obj* k = find(d, "ImageType"); k && k->num() != 1) {
        if (const Obj* in = find(d, "DataDict")) d = *in;
      }
      const Obj *w = find(d, "Width"), *h = find(d, "Height"), *bits = find(d, "BitsPerComponent"), *src = find(d, "DataSource"), *many = find(d, "MultipleDataSources");
      if (!w || !h || !w->number() || !h->number() || !src) throw Error{"undefined"};
      const int n = mask ? 1 : std::max(1, now_.space->n);
      const bool split = many && many->i && src->type == Obj::Array && !src->run;
      const size_t size = rowBytes(w->num(), mask ? 1 : bits && bits->number() ? bits->num() : 8, split ? 1 : n) * (size_t)std::clamp(h->num(), 0., 1e6);
      if (!split) return picture(*src, size, 1);
      for (uint32_t i = 0; i < src->len; i++)
        if (src->a->v[src->off + i].type == Obj::FileObj)
          if (Go g = picture(src->a->v[src->off + i], size, 1); g != Go::On) return g;
      return Go::On;
    }
    const Obj src = top();
    const size_t size = rowBytes(num(4), mask ? 1 : num(2), 1) * (size_t)std::clamp(num(3), 0., 1e6);
    drop(5);
    return picture(src, size, 1);
  }

  // --- filters ---
  static size_t jpegEnd(const string& s) {  // where a JPEG picture is over
    size_t at = 2;
    while (at + 4 <= s.size() && (unsigned char)s[at] == 0xFF) {
      const int kind = (unsigned char)s[at + 1];
      if (kind == 0xFF) { at++; continue; }
      if (kind == 0xD9) return at + 2;
      at += 2 + 256 * (unsigned char)s[at + 2] + (unsigned char)s[at + 3];
      if (kind == 0xDA)
        while (at + 1 < s.size() && !((unsigned char)s[at] == 0xFF && s[at + 1] && ((unsigned char)s[at + 1] & 0xF8) != 0xD0)) at++;
    }
    const size_t e = s.find("\xFF\xD9", std::min(at, s.size()));
    return e == string::npos ? s.size() : e + 2;
  }
  Obj filter(const Obj& from, const string& kind, const Obj& params, int64_t count) {
    static const char* known[] = {"ASCII85Decode", "ASCIIHexDecode", "RunLengthDecode", "FlateDecode", "LZWDecode", "SubFileDecode", "DCTDecode", "CCITTFaxDecode", "JBIG2Decode", "ReusableStreamDecode"};
    if (kind.find("Encode") != string::npos) throw Error{"invalidaccess"};
    if (std::find(std::begin(known), std::end(known), kind) == std::end(known)) throw Error{"undefined"};
    if (from.type != Obj::String && from.type != Obj::FileObj && from.type != Obj::Array) throw Error{"typecheck"};
    File* f = newFile();
    f->text = &f->own;
    f->fill = [=, this] { unpack(*f, from, kind, params, count); };
    if (kind == "ReusableStreamDecode") f->open();
    Obj o = Obj::of(Obj::FileObj);
    return o.f = f, o;
  }
  void unpack(File& f, const Obj& from, const string& kind, const Obj& params, int64_t count) {
    Deeper d(depth_);
    string in;
    File* under = nullptr;
    if (from.type == Obj::String) in = text(from);
    else if (from.type == Obj::FileObj) under = from.f, under->open(), in = under->text->substr(std::min(under->at, under->text->size()));
    else
      while (in.size() < (size_t)64 << 20) {  // a procedure that gives a bit at a time
        if (call(from) != Go::On) throw Error{"ioerror"};
        const Obj s = top(0, Obj::String);
        drop(1);
        if (!s.len) break;
        in += text(s);
        use(s.len);
      }
    use(in.size());
    constexpr size_t most = (size_t)128 << 20;
    size_t used = in.size();
    auto upTo = [&](const char* mark) { const size_t e = in.find(mark); return e == string::npos ? in.size() : e + strlen(mark); };
    if (kind == "ASCII85Decode") used = upTo("~>"), f.own = unpackAscii85(in.substr(0, used));
    else if (kind == "ASCIIHexDecode") used = upTo(">"), f.own = unpackHex(in.substr(0, used));
    else if (kind == "RunLengthDecode") {
      used = 0;
      while (used < in.size() && (unsigned char)in[used] != 128) used += (unsigned char)in[used] < 128 ? (unsigned char)in[used] + 2 : 2;
      used = std::min(in.size(), used + 1), f.own = unpackRuns(in.substr(0, used), most);
    } else if (kind == "FlateDecode" || kind == "LZWDecode") {
      const Obj* early = find(params, "EarlyChange");
      f.own = kind[0] == 'F' ? inflate(in, most, true, &used) : unpackLzw(in, most, !early || !early->number() || early->num() != 0, &used);
    } else if (kind == "SubFileDecode") {
      const string mark = text(params);
      size_t at = in.size();
      if (mark.empty()) at = count > 0 ? (size_t)std::min<int64_t>(count, (int64_t)in.size()) : in.size(), used = at;
      else {
        size_t from = 0, e = in.find(mark);
        for (int64_t left = count; e != string::npos && left-- > 0;) e = in.find(mark, from = e + mark.size());
        at = count > 0 && e != string::npos ? from : std::min(e, in.size());
        used = count > 0 ? at : std::min(in.size(), at + mark.size());
      }
      f.own = in.substr(0, at);
    } else if (kind == "DCTDecode") used = jpegEnd(in);
    else if (kind == "ReusableStreamDecode") {
      Obj o = from;
      if (const Obj* more = find(params, "Filter"); more && more->type == Obj::Name) o = filter(from, text(*more), {}, 0);
      if (o.type == Obj::FileObj) o.f->open(), f.own = o.f->text->substr(std::min(o.f->at, o.f->text->size())), o.f->at = o.f->text->size();
      else f.own = in;
      used = 0;
    }
    use(f.own.size());
    if (under) under->at += used;
  }
  int64_t seed_ = 1;
  std::vector<std::shared_ptr<const Path>> clips_;

  Go encrypted(const Obj& from) {
    File* u = from.type == Obj::FileObj ? from.f : newFile();
    u->open();
    if (from.type == Obj::String) u->own = text(from), u->text = &u->own;
    const string& t = *u->text;
    size_t at = std::min(u->at, t.size());
    while (at < t.size() && space(t[at])) at++;
    bool hex = at + 4 <= t.size();
    for (size_t i = at; i < at + 4 && hex; i++) hex = isxdigit((unsigned char)t[i]);
    auto where = std::make_shared<std::vector<uint32_t>>();
    string out;
    uint16_t r = 55665;
    auto next = [&](unsigned char c) { out += (char)(c ^ (r >> 8)), r = (uint16_t)((c + r) * 52845u + 22719u); };
    if (hex) {
      int half = -1;
      for (size_t i = at; i < t.size(); i++) {
        const unsigned char c = t[i];
        if (space(c)) continue;
        if (!isxdigit(c)) break;
        const int v = isdigit(c) ? c - '0' : (c | 32) - 'a' + 10;
        if (half < 0) half = v;
        else next((unsigned char)(half * 16 + v)), half = -1, where->push_back((uint32_t)i + 1);
      }
    } else for (size_t i = at; i < t.size(); i++) next(t[i]);
    use(out.size());
    File* f = newFile();
    f->own = out.size() > 4 ? out.substr(4) : "", f->text = &f->own, f->under = u;
    f->below = [=](size_t n) -> size_t { return !hex ? at + 4 + n : n + 3 < where->size() ? (*where)[n + 3] : where->empty() ? at : where->back(); };
    scopes_.push_back(system_);
    const Go g = read(f);
    if (scopes_.size() > 3) scopes_.pop_back();
    return g;
  }

  // --- the operators ---
  void op(const string& n, Fn f) {
    put(system_, name(n), Obj::of(Obj::Op, (int64_t)ops_.size(), true));
    ops_.push_back({n, std::move(f)});
  }
  void simple(const string& n, std::function<void()> f) {
    op(n, [f] { return f(), Go::On; });
  }
  void ignore(const char* n, size_t args) {
    simple(n, [this, args] { if (args) (void)top(args - 1); drop(args); });
  }
  void builtins();
  void moreBuiltins();
  void prelude();
};

bool equal(const Obj& a, const Obj& b) {
  if (a.number() && b.number()) return a.num() == b.num();
  if (a.type != b.type) return false;
  if (a.type == Obj::Null || a.type == Obj::Mark) return true;
  if (a.type == Obj::Array) return a.a == b.a && a.off == b.off && a.len == b.len;
  return a.i == b.i;
}

void Machine::builtins() {
  system_ = newDict(), global_ = newDict(), user_ = newDict(), errors_ = newDict(), errorInfo_ = newDict(), status_ = newDict();
  scopes_ = {system_, global_, user_};
  for (auto [k, d] : {std::pair{"systemdict", system_}, {"globaldict", global_}, {"userdict", user_}, {"errordict", errors_}, {"$error", errorInfo_}, {"statusdict", status_}, {"shareddict", global_}, {"GlobalFontDirectory", newDict()}, {"SharedFontDirectory", newDict()}, {"FontDirectory", newDict()}}) put(system_, k, d);
  put(errorInfo_, "newerror", Obj::of(Obj::Bool, 0));
  put(system_, "true", Obj::of(Obj::Bool, 1)), put(system_, "false", Obj::of(Obj::Bool, 0)), put(system_, "null", Obj::of(Obj::Null));
  put(system_, "languagelevel", Obj::of(Obj::Int, 3)), put(system_, "version", newString("3010")), put(system_, "product", newString("PulsePath")), put(system_, "revision", Obj::of(Obj::Int, 1)), put(system_, "serialnumber", Obj::of(Obj::Int, 1));

  // Stack
  simple("pop", [this] { (void)top(), drop(1); });
  simple("exch", [this] { (void)top(1), std::swap(st_[st_.size() - 1], st_[st_.size() - 2]); });
  simple("dup", [this] { push(Obj(top())); });
  simple("copy", [this] {
    const Obj o = top();
    if (o.type == Obj::Int) {
      const int64_t n = o.i;
      if (n < 0) throw Error{"rangecheck"};
      if ((size_t)n + 1 > st_.size()) throw Error{"stackunderflow"};
      drop(1);
      for (int64_t i = 0; i < n; i++) push(Obj(st_[st_.size() - n]));
      return;
    }
    Obj a = top(1);
    if (o.type != a.type) throw Error{"typecheck"};
    if (o.type == Obj::Dictionary) { for (auto [k, v] : std::unordered_map(a.dict->v)) o.dict->v[k] = v; drop(2), push(o); return; }
    if (a.len > o.len) throw Error{"rangecheck"};
    if (o.type == Obj::Array) { const std::vector<Obj> v(a.a->v.begin() + a.off, a.a->v.begin() + a.off + a.len); std::copy(v.begin(), v.end(), o.a->v.begin() + o.off); }
    else if (o.type == Obj::String) o.s->s.replace(o.off, a.len, text(a));
    else if (o.type == Obj::Saved) { *o.look = *a.look; drop(2), push(o); return; }
    else throw Error{"typecheck"};
    Obj r = o;
    r.len = a.len, drop(2), push(r);
  });
  simple("index", [this] {
    const int64_t n = whole(0);
    if (n < 0) throw Error{"rangecheck"};
    const Obj o = top((size_t)n + 1);
    drop(1), push(o);
  });
  simple("roll", [this] {
    const int64_t j = whole(0), n = whole(1);
    if (n < 0) throw Error{"rangecheck"};
    if ((size_t)n + 2 > st_.size()) throw Error{"stackunderflow"};
    drop(2);
    if (n < 2) return;
    const int64_t k = ((j % n) + n) % n;
    std::rotate(st_.end() - n, st_.end() - k, st_.end());
  });
  simple("clear", [this] { st_.clear(); });
  simple("count", [this] { pushInt((int64_t)st_.size()); });
  simple("mark", [this] { push(Obj::of(Obj::Mark)); });
  simple("[", [this] { push(Obj::of(Obj::Mark)); });
  simple("<<", [this] { push(Obj::of(Obj::Mark)); });
  simple("cleartomark", [this] { drop(toMark() + 1); });
  simple("counttomark", [this] { pushInt((int64_t)toMark()); });
  simple("]", [this] {
    const size_t n = toMark();
    Obj a = newArray(n);
    std::copy(st_.end() - n, st_.end(), a.a->v.begin());
    drop(n + 1), push(a);
  });
  simple(">>", [this] {
    const size_t n = toMark();
    if (n % 2) throw Error{"rangecheck"};
    Obj d = newDict((int64_t)n / 2);
    for (size_t i = st_.size() - n; i < st_.size(); i += 2) put(d, st_[i], st_[i + 1]);
    drop(n + 1), push(d);
  });

  // Arithmetic
  auto two = [this](const char* n, auto f, bool keepsInt) {
    simple(n, [this, f, keepsInt] {
      const Obj b = top(), a = top(1);
      if (!a.number() || !b.number()) throw Error{"typecheck"};
      const double v = f(a.num(), b.num());
      if (!std::isfinite(v)) throw Error{"undefinedresult"};
      drop(2);
      keepsInt && a.type == Obj::Int && b.type == Obj::Int && std::fabs(v) < 2147483648. ? pushInt((int64_t)v) : push(v);
    });
  };
  two("add", [](double a, double b) { return a + b; }, true), two("sub", [](double a, double b) { return a - b; }, true), two("mul", [](double a, double b) { return a * b; }, true);
  two("div", [](double a, double b) { return a / b; }, false), two("exp", [](double a, double b) { return std::pow(a, b); }, false);
  two("atan", [](double a, double b) { const double d = a == 0 && b == 0 ? NAN : std::atan2(a, b) * kToDeg; return d < 0 ? d + 360 : d; }, false);
  auto one = [this](const char* n, auto f, bool keepsInt) {
    simple(n, [this, f, keepsInt] {
      const Obj a = top();
      if (!a.number()) throw Error{"typecheck"};
      const double v = f(a.num());
      if (!std::isfinite(v)) throw Error{"undefinedresult"};
      drop(1), keepsInt && a.type == Obj::Int ? pushInt((int64_t)v) : push(v);
    });
  };
  one("neg", [](double a) { return -a; }, true), one("abs", [](double a) { return std::fabs(a); }, true), one("ceiling", [](double a) { return std::ceil(a); }, true), one("floor", [](double a) { return std::floor(a); }, true);
  one("round", [](double a) { return std::floor(a + 0.5); }, true), one("truncate", [](double a) { return std::trunc(a); }, true), one("sqrt", [](double a) { return a < 0 ? NAN : std::sqrt(a); }, false);
  auto turn = [](double a, auto f) { const double r = std::fmod(a, 360); return std::fmod(r, 90) == 0 ? std::round(f(r * kToRad)) : f(r * kToRad); };
  one("sin", [turn](double a) { return turn(a, [](double x) { return std::sin(x); }); }, false), one("cos", [turn](double a) { return turn(a, [](double x) { return std::cos(x); }); }, false);
  one("ln", [](double a) { return a <= 0 ? NAN : std::log(a); }, false), one("log", [](double a) { return a <= 0 ? NAN : std::log10(a); }, false);
  for (bool mod : {false, true})
    simple(mod ? "mod" : "idiv", [this, mod] {
      const int64_t b = whole(0), a = whole(1);
      if (!b) throw Error{"undefinedresult"};
      drop(2), pushInt(mod ? a % b : a / b);
    });
  simple("rand", [this] { seed_ = seed_ * 16807 % 2147483647, pushInt(seed_); });
  simple("srand", [this] { seed_ = std::max<int64_t>(1, std::abs(whole(0)) % 2147483647), drop(1); });
  simple("rrand", [this] { pushInt(seed_); });

  // Comparing and bits
  for (bool no : {false, true})
    simple(no ? "ne" : "eq", [this, no] {
      const Obj a = top(1), b = top();
      const bool words = (a.type == Obj::Name || a.type == Obj::String) && (b.type == Obj::Name || b.type == Obj::String);
      const bool r = words ? text(a) == text(b) : equal(a, b);
      drop(2), pushBool(r != no);
    });
  for (auto [n, k] : {std::pair{"gt", 0}, {"ge", 1}, {"lt", 2}, {"le", 3}})
    simple(n, [this, k = k] {
      const Obj a = top(1), b = top();
      double c;
      if (a.type == Obj::String && b.type == Obj::String) c = text(a).compare(text(b));
      else c = num(1) < num(0) ? -1 : num(1) > num(0) ? 1 : 0;
      drop(2), pushBool(k == 0 ? c > 0 : k == 1 ? c >= 0 : k == 2 ? c < 0 : c <= 0);
    });
  for (auto [n, k] : {std::pair{"and", 0}, {"or", 1}, {"xor", 2}})
    simple(n, [this, k = k] {
      const Obj a = top(1), b = top();
      if (a.type != b.type || (a.type != Obj::Bool && a.type != Obj::Int)) throw Error{"typecheck"};
      drop(2), push(Obj::of(a.type, k == 0 ? a.i & b.i : k == 1 ? a.i | b.i : a.i ^ b.i));
    });
  simple("not", [this] {
    const Obj a = top();
    if (a.type != Obj::Bool && a.type != Obj::Int) throw Error{"typecheck"};
    drop(1), push(Obj::of(a.type, a.type == Obj::Bool ? !a.i : ~a.i));
  });
  simple("bitshift", [this] {
    const int64_t s = whole(0), a = whole(1);
    drop(2), pushInt(s <= -32 || s >= 32 ? 0 : (int32_t)(s < 0 ? (uint32_t)a >> -s : (uint32_t)a << s));
  });

  // Control
  op("exec", [this] { const Obj o = top(); drop(1); return o.run ? exec(o) : (push(o), Go::On); });
  op("if", [this] { const Obj p = top(0, Obj::Array); const bool y = top(1, Obj::Bool).i; drop(2); return y ? call(p) : Go::On; });
  op("ifelse", [this] { const Obj q = top(0, Obj::Array), p = top(1, Obj::Array); const bool y = top(2, Obj::Bool).i; drop(3); return call(y ? p : q); });
  op("for", [this] {
    const Obj p = top(0, Obj::Array);
    const double to = num(1), by = num(2), from = num(3);
    const bool ints = top(2).type == Obj::Int && top(3).type == Obj::Int;
    drop(4);
    if (by == 0) return Go::On;
    double v = from;
    for (int64_t i = 0; by > 0 ? v <= to : v >= to; i++) {
      tick();
      ints ? pushInt((int64_t)v) : push(v);
      if (Go g = call(p); g != Go::On) return g == Go::Exit ? Go::On : g;
      v += by;
    }
    return Go::On;
  });
  op("repeat", [this] {
    const Obj p = top(0, Obj::Array);
    const int64_t n = whole(1);
    if (n < 0) throw Error{"rangecheck"};
    drop(2);
    for (int64_t i = 0; i < n; i++) {
      tick();
      if (Go g = call(p); g != Go::On) return g == Go::Exit ? Go::On : g;
    }
    return Go::On;
  });
  op("loop", [this] {
    const Obj p = top(0, Obj::Array);
    drop(1);
    for (;;) {
      tick();
      if (Go g = call(p); g != Go::On) return g == Go::Exit ? Go::On : g;
    }
  });
  op("forall", [this] {
    const Obj p = top(0, Obj::Array), o = top(1);
    if (o.type == Obj::Dictionary) {
      drop(2);
      std::vector<std::pair<Obj, Obj>> v;
      for (auto& [k, e] : o.dict->v) v.push_back(e);
      for (auto& [k, e] : v) {
        tick(), push(k), push(e);
        if (Go g = call(p); g != Go::On) return g == Go::Exit ? Go::On : g;
      }
      return Go::On;
    }
    if (o.type != Obj::Array && o.type != Obj::String) throw Error{"typecheck"};
    drop(2);
    for (uint32_t i = 0; i < o.len; i++) {
      tick();
      o.type == Obj::Array ? push(Obj(o.a->v[o.off + i])) : pushInt((unsigned char)o.s->s[o.off + i]);
      if (Go g = call(p); g != Go::On) return g == Go::Exit ? Go::On : g;
    }
    return Go::On;
  });
  op("exit", [] { return Go::Exit; }), op("stop", [] { return Go::Stop; }), op("quit", [] { return Go::Quit; });
  op("stopped", [this] {
    const Obj o = top();
    drop(1);
    const Go g = o.run ? exec(o) : (push(o), Go::On);
    if (g == Go::Quit) return g;
    return pushBool(g == Go::Stop), Go::On;
  });
  simple("countexecstack", [this] { pushInt(depth_); });
  simple("execstack", [this] { Obj o = top(0, Obj::Array); o.len = 0, drop(1), push(o); });
  simple("handleerror", [] {});
  for (const char* n : {"configurationerror", "dictfull", "dictstackoverflow", "dictstackunderflow", "execstackoverflow", "handleerror", "interrupt", "invalidaccess", "invalidexit", "invalidfileaccess", "invalidfont", "invalidrestore", "ioerror", "limitcheck", "nocurrentpoint", "rangecheck", "stackoverflow", "stackunderflow", "syntaxerror", "timeout", "typecheck", "undefined", "undefinedfilename", "undefinedresource", "undefinedresult", "unmatchedmark", "unregistered", "VMerror"})
    put(errors_, n, *find(system_, strcmp(n, "handleerror") ? "stop" : "handleerror"));

  // Kinds of things
  simple("type", [this] {
    static const char* n[] = {"nulltype", "marktype", "booleantype", "integertype", "realtype", "nametype", "operatortype", "stringtype", "arraytype", "dicttype", "filetype", "savetype", "gstatetype"};
    const Obj t = name(n[top().type], true);
    drop(1), push(t);
  });
  simple("xcheck", [this] { const bool r = top().run; drop(1), pushBool(r); });
  for (bool x : {false, true}) simple(x ? "cvx" : "cvlit", [this, x] { (void)top(), st_.back().run = x; });
  for (const char* n : {"readonly", "executeonly", "noaccess"}) simple(n, [this] { (void)top(); });
  for (const char* n : {"rcheck", "wcheck", "gcheck"}) simple(n, [this] { (void)top(), drop(1), pushBool(true); });
  simple("cvn", [this] { const Obj o = top(0, Obj::String); drop(1), push(name(text(o), o.run)); });
  auto toNumber = [this] {
    Obj o = top();
    if (o.type == Obj::String) {
      string s = text(o);
      const size_t a = s.find_first_not_of(" \n\r\t");
      s = a == string::npos ? "" : s.substr(a, s.find_first_of(" \n\r\t", a) - a);
      if (!number(s, o)) throw Error{"syntaxerror"};
    }
    if (!o.number()) throw Error{"typecheck"};
    return o.num();
  };
  simple("cvi", [this, toNumber] { const double v = toNumber(); if (std::fabs(v) > 2147483648.) throw Error{"rangecheck"}; drop(1), pushInt((int64_t)v); });
  simple("cvr", [this, toNumber] { const double v = toNumber(); drop(1), push(v); });
  auto write = [this](const Obj& o) {
    char b[64];
    switch (o.type) {
      case Obj::Bool: return string(o.i ? "true" : "false");
      case Obj::Int: return snprintf(b, sizeof b, "%lld", (long long)o.i), string(b);
      case Obj::Real: snprintf(b, sizeof b, "%.6g", o.d); return string(b) + (strpbrk(b, ".en") ? "" : ".0");
      case Obj::Name: case Obj::String: return text(o);
      case Obj::Op: return ops_[o.i].name;
      default: return string("--nostringval--");
    }
  };
  simple("cvs", [this, write] {
    Obj s = top(0, Obj::String);
    const string t = write(top(1));
    if (t.size() > s.len) throw Error{"rangecheck"};
    s.s->s.replace(s.off, t.size(), t), s.len = (uint32_t)t.size(), drop(2), push(s);
  });
  simple("cvrs", [this] {
    Obj s = top(0, Obj::String);
    const int64_t base = whole(1);
    if (base < 2 || base > 36) throw Error{"rangecheck"};
    uint32_t v = (uint32_t)(int64_t)std::clamp(num(2), -2147483648., 4294967295.);
    string t;
    do t.insert(t.begin(), "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[v % base]), v /= (uint32_t)base;
    while (v);
    if (t.size() > s.len) throw Error{"rangecheck"};
    s.s->s.replace(s.off, t.size(), t), s.len = (uint32_t)t.size(), drop(3), push(s);
  });

  // Arrays, strings and dictionaries
  simple("array", [this] { const int64_t n = whole(0); if (n < 0) throw Error{"rangecheck"}; const Obj a = newArray((size_t)n); drop(1), push(a); });
  simple("string", [this] { const int64_t n = whole(0); if (n < 0 || n > 1 << 26) throw Error{"rangecheck"}; const Obj s = newString(string((size_t)n, '\0')); drop(1), push(s); });
  simple("dict", [this] { const int64_t n = whole(0); if (n < 0) throw Error{"rangecheck"}; drop(1), push(newDict(n)); });
  for (const char* n : {"packedarray"})
    simple(n, [this] {
      const int64_t n = whole(0);
      if (n < 0 || (size_t)n + 1 > st_.size()) throw Error{"stackunderflow"};
      Obj a = newArray((size_t)n);
      std::copy(st_.end() - 1 - n, st_.end() - 1, a.a->v.begin());
      drop((size_t)n + 1), push(a);
    });
  simple("setpacking", [this] { (void)top(), drop(1); }), simple("currentpacking", [this] { pushBool(false); });
  simple("length", [this] {
    const Obj o = top();
    const int64_t n = o.type == Obj::Dictionary ? (int64_t)o.dict->v.size() : o.type == Obj::Name ? (int64_t)text(o).size() : o.type == Obj::Array || o.type == Obj::String ? o.len : throw Error{"typecheck"};
    drop(1), pushInt(n);
  });
  simple("maxlength", [this] { const Obj o = top(0, Obj::Dictionary); drop(1), pushInt(std::max<int64_t>(o.dict->most, (int64_t)o.dict->v.size() + 1)); });
  simple("get", [this] {
    const Obj o = top(1);
    Obj r;
    if (o.type == Obj::Dictionary) {
      const Obj* v = find(o, key(top()));
      if (!v) throw Error{"undefined"};
      r = *v;
    } else {
      const int64_t i = whole(0);
      if (o.type != Obj::Array && o.type != Obj::String) throw Error{"typecheck"};
      if (i < 0 || i >= o.len) throw Error{"rangecheck"};
      r = o.type == Obj::Array ? o.a->v[o.off + i] : Obj::of(Obj::Int, (unsigned char)o.s->s[o.off + i]);
    }
    drop(2), push(r);
  });
  simple("put", [this] {
    const Obj o = top(2), v = top();
    if (o.type == Obj::Dictionary) put(o, top(1), v);
    else {
      const int64_t i = whole(1);
      if (o.type != Obj::Array && o.type != Obj::String) throw Error{"typecheck"};
      if (i < 0 || i >= o.len) throw Error{"rangecheck"};
      if (o.type == Obj::Array) o.a->v[o.off + i] = v;
      else o.s->s[o.off + i] = (char)whole(0);
    }
    drop(3);
  });
  simple("getinterval", [this] {
    const int64_t n = whole(0), i = whole(1);
    Obj o = top(2);
    if (o.type != Obj::Array && o.type != Obj::String) throw Error{"typecheck"};
    if (i < 0 || n < 0 || i + n > o.len) throw Error{"rangecheck"};
    o.off += (uint32_t)i, o.len = (uint32_t)n, drop(3), push(o);
  });
  simple("putinterval", [this] {
    const Obj v = top(), o = top(2);
    const int64_t i = whole(1);
    if (o.type != v.type || (o.type != Obj::Array && o.type != Obj::String)) throw Error{"typecheck"};
    if (i < 0 || i + v.len > o.len) throw Error{"rangecheck"};
    if (o.type == Obj::String) o.s->s.replace(o.off + i, v.len, text(v));
    else { const std::vector<Obj> k(v.a->v.begin() + v.off, v.a->v.begin() + v.off + v.len); std::copy(k.begin(), k.end(), o.a->v.begin() + o.off + i); }
    drop(3);
  });
  simple("aload", [this] {
    const Obj a = top(0, Obj::Array);
    drop(1);
    for (uint32_t i = 0; i < a.len; i++) push(Obj(a.a->v[a.off + i]));
    push(a);
  });
  simple("astore", [this] {
    const Obj a = top(0, Obj::Array);
    if (st_.size() < a.len + size_t(1)) throw Error{"stackunderflow"};
    for (uint32_t i = 0; i < a.len; i++) a.a->v[a.off + i] = st_[st_.size() - 1 - a.len + i];
    drop(a.len + size_t(1)), push(a);
  });
  for (bool anywhere : {false, true})
    simple(anywhere ? "search" : "anchorsearch", [this, anywhere] {
      const Obj what = top(0, Obj::String), in = top(1, Obj::String);
      const string t = text(in), w = text(what);
      const size_t at = anywhere ? t.find(w) : t.compare(0, w.size(), w) ? string::npos : 0;
      drop(2);
      if (at == string::npos) return push(in), pushBool(false);
      Obj k = in;
      k.off = in.off + (uint32_t)(at + w.size()), k.len = (uint32_t)(t.size() - at - w.size()), push(k);
      k.off = in.off + (uint32_t)at, k.len = (uint32_t)w.size(), push(k);
      if (anywhere) k.off = in.off, k.len = (uint32_t)at, push(k);
      pushBool(true);
    });
  simple("token", [this] {
    const Obj o = top();
    Obj r;
    if (o.type == Obj::String) {
      File f;
      f.own = text(o), f.text = &f.own;
      const bool got = token(f, r);
      drop(1);
      if (got) { Obj rest = o; rest.off += (uint32_t)f.at, rest.len -= (uint32_t)f.at, push(rest), push(r); }
      return pushBool(got);
    }
    File* f = top(0, Obj::FileObj).f;
    f->open();
    const bool got = token(*f, r);
    drop(1);
    if (got) push(r);
    pushBool(got);
  });
  simple("begin", [this] { const Obj d = top(0, Obj::Dictionary); if (scopes_.size() > 500) throw Error{"dictstackoverflow"}; scopes_.push_back(d), drop(1); });
  simple("end", [this] { if (scopes_.size() <= 3) throw Error{"dictstackunderflow"}; scopes_.pop_back(); });
  simple("def", [this] { put(scopes_.back(), top(1), top()), drop(2); });
  simple("store", [this] {
    const uint64_t k = key(top(1));
    Obj where = scopes_.back();
    for (size_t i = scopes_.size(); i-- > 0;)
      if (find(scopes_[i], k)) { where = scopes_[i]; break; }
    put(where, top(1), top()), drop(2);
  });
  simple("load", [this] { const Obj* v = lookup(top()); if (!v) throw Error{"undefined"}; const Obj o = *v; drop(1), push(o); });
  simple("undef", [this] { top(1, Obj::Dictionary).dict->v.erase(key(top())), drop(2); });
  simple("known", [this] { const bool r = find(top(1, Obj::Dictionary), key(top())); drop(2), pushBool(r); });
  simple("where", [this] {
    const uint64_t k = key(top());
    drop(1);
    for (size_t i = scopes_.size(); i-- > 0;)
      if (find(scopes_[i], k)) return push(Obj(scopes_[i])), pushBool(true);
    pushBool(false);
  });
  simple("currentdict", [this] { push(Obj(scopes_.back())); });
  simple("countdictstack", [this] { pushInt((int64_t)scopes_.size()); });
  simple("dictstack", [this] { Obj a = top(0, Obj::Array); if (a.len < scopes_.size()) throw Error{"rangecheck"}; std::copy(scopes_.begin(), scopes_.end(), a.a->v.begin() + a.off), a.len = (uint32_t)scopes_.size(), drop(1), push(a); });
  simple("cleardictstack", [this] { scopes_.resize(3); });
  simple("bind", [this] {
    std::function<void(const Obj&, int)> go = [&](const Obj& p, int deep) {
      if (deep > 60) return;
      for (uint32_t i = 0; i < p.len; i++) {
        Obj& k = p.a->v[p.off + i];
        if (k.type == Obj::Name && k.run) {
          if (const Obj* v = lookup(k); v && v->type == Obj::Op) k = *v;
        } else if (k.proc() && !(k.a == p.a)) go(k, deep + 1);
      }
    };
    go(top(0, Obj::Array), 0);
  });
  moreBuiltins();
}

void Machine::moreBuiltins() {
  // Files: only the one being read and what is unpacked from it.
  simple("currentfile", [this] { Obj o = Obj::of(Obj::FileObj); o.f = reading_.empty() ? main_ : reading_.back(), push(o); });
  simple("file", [this] {
    const string n = text(top(1, Obj::String));
    if (n != "%stdin" && n != "%stdout" && n != "%stderr") throw Error{"undefinedfilename"};
    Obj o = Obj::of(Obj::FileObj);
    o.f = n == "%stdin" ? main_ : newFile();
    if (o.f != main_) o.f->text = &o.f->own;
    drop(2), push(o);
  });
  for (const char* n : {"run", "deletefile"}) simple(n, [this] { (void)top(0, Obj::String); throw Error{"undefinedfilename"}; });
  simple("closefile", [this] { File* f = top(0, Obj::FileObj).f; drop(1); if (f != main_) { f->closed = true; end(f); } });
  simple("flushfile", [this] { File* f = top(0, Obj::FileObj).f; f->open(), drop(1), f->at = f == main_ ? f->at : f->text->size(); });
  simple("resetfile", [this] { (void)top(0, Obj::FileObj), drop(1); }), simple("flush", [] {});
  simple("status", [this] { const Obj o = top(); drop(1); pushBool(o.type == Obj::FileObj && !o.f->closed); });
  simple("bytesavailable", [this] { const Obj o = top(0, Obj::FileObj); o.f->open(), drop(1), pushInt((int64_t)o.f->left()); });
  simple("fileposition", [this] { const Obj o = top(0, Obj::FileObj); drop(1), pushInt((int64_t)o.f->at); });
  simple("setfileposition", [this] { File* f = top(1, Obj::FileObj).f; f->open(), f->at = (size_t)std::clamp<int64_t>(whole(0), 0, (int64_t)f->text->size()), drop(2); });
  simple("read", [this] {
    File* f = top(0, Obj::FileObj).f;
    f->open(), drop(1);
    if (f->at >= f->text->size()) return pushBool(false);
    pushInt((unsigned char)(*f->text)[f->at++]), pushBool(true);
  });
  simple("readstring", [this] {
    Obj s = top(0, Obj::String);
    File* f = top(1, Obj::FileObj).f;
    f->open();
    const size_t n = std::min<size_t>(s.len, f->left());
    if (n) s.s->s.replace(s.off, n, *f->text, f->at, n), f->at += n;
    const bool full = n == s.len;
    s.len = (uint32_t)n, drop(2), push(s), pushBool(full);
  });
  simple("readhexstring", [this] {
    Obj s = top(0, Obj::String);
    File* f = top(1, Obj::FileObj).f;
    f->open();
    uint32_t n = 0;
    int half = -1;
    while (n < s.len && f->at < f->text->size()) {
      const unsigned char c = (*f->text)[f->at++];
      if (!isxdigit(c)) continue;
      const int v = isdigit(c) ? c - '0' : (c | 32) - 'a' + 10;
      if (half < 0) half = v;
      else s.s->s[s.off + n++] = (char)(half * 16 + v), half = -1;
    }
    const bool full = n == s.len;
    s.len = n, drop(2), push(s), pushBool(full);
  });
  simple("readline", [this] {
    Obj s = top(0, Obj::String);
    File* f = top(1, Obj::FileObj).f;
    f->open();
    const string& t = *f->text;
    uint32_t n = 0;
    bool line = false;
    while (f->at < t.size()) {
      const char c = t[f->at++];
      if (c == '\r' || c == '\n') {
        if (c == '\r' && f->at < t.size() && t[f->at] == '\n') f->at++;
        line = true;
        break;
      }
      if (n >= s.len) throw Error{"rangecheck"};
      s.s->s[s.off + n++] = c;
    }
    s.len = n, drop(2), push(s), pushBool(line);
  });
  ignore("write", 2), ignore("writestring", 2), ignore("writehexstring", 2), ignore("print", 1), ignore("=", 1), ignore("==", 1), simple("stack", [] {}), simple("pstack", [] {}), simple("echo", [this] { drop(1); });
  ignore("printobject", 2), ignore("writeobject", 3);
  simple("filter", [this] {
    const string kind = text(top());
    size_t used = 1;
    Obj params;
    int64_t count = 0;
    if (top(1).type == Obj::Dictionary) params = top(1), used = 2;
    if (kind == "SubFileDecode") {
      if (used == 2) {
        const Obj d = params, *n = find(d, "EODCount"), *s = find(d, "EODString");
        params = s ? *s : Obj{}, count = n && n->type == Obj::Int ? n->i : 0;
      } else params = top(1, Obj::String), count = whole(2), used = 3;
    }
    const Obj f = filter(top(used), kind, params, count);
    drop(used + 1), push(f);
  });
  op("eexec", [this] { const Obj o = top(); if (o.type != Obj::FileObj && o.type != Obj::String) throw Error{"typecheck"}; drop(1); return encrypted(o); });

  // Memory and the machine
  simple("save", [this] { gs_.push_back({now_, true}), push(Obj::of(Obj::Save, (int64_t)gs_.size())); });
  simple("restore", [this] {
    const int64_t n = top(0, Obj::Save).i;
    drop(1);
    if (n < 1 || (size_t)n > gs_.size()) return;
    now_ = gs_[n - 1].look, gs_.resize(n - 1);
  });
  ignore("setglobal", 1), simple("currentglobal", [this] { pushBool(false); }), ignore("setshared", 1), simple("currentshared", [this] { pushBool(false); });
  simple("vmstatus", [this] { pushInt(1), pushInt(1000000), pushInt(100000000); });
  for (const char* n : {"vmreclaim", "setvmthreshold", "setuserparams", "setsystemparams", "setcachelimit", "setobjectformat", "setucacheparams0", "setcacheparams0", "setpagedevice", "setundercolorremoval", "setblackgeneration", "settransfer0", "setcolorrendering", "sethalftone0", "setsmoothness"}) ignore(n, 1);
  ignore("startjob", 2);
  simple("realtime", [this] { pushInt(steps_ / 1000); }), simple("usertime", [this] { pushInt(steps_ / 1000); });
  for (const char* n : {"currentuserparams", "currentsystemparams"})
    simple(n, [this] {
      Obj d = newDict();
      for (const char* k : {"MaxFontItem", "MinFontCompress", "MaxUPathItem", "MaxFormItem", "MaxPatternItem", "MaxScreenItem", "MaxSuperScreen", "MaxOpStack", "MaxDictStack", "MaxExecStack", "MaxLocalVM", "VMThreshold", "MaxFontCache", "MaxOutlineCache", "MaxUPathCache", "MaxFormCache", "MaxPatternCache", "MaxScreenStorage", "MaxDisplayList", "MaxSourceList", "MaxImageBuffer", "MaxStoredFontCache", "CurFontCache", "CurOutlineCache", "CurUPathCache", "CurFormCache", "CurPatternCache", "CurScreenStorage", "CurDisplayList"}) put(d, k, Obj::of(Obj::Int, 1000000));
      put(d, "VMReclaim", Obj::of(Obj::Int, 0)), put(d, "JobName", newString("")), put(d, "AccurateScreens", Obj::of(Obj::Bool, 0)), put(d, "IdiomRecognition", Obj::of(Obj::Bool, 0)), put(d, "BuildTime", Obj::of(Obj::Int, 0)), put(d, "ByteOrder", Obj::of(Obj::Bool, 1)), put(d, "RealFormat", newString("IEEE"));
      push(d);
    });
  simple("currentobjectformat", [this] { pushInt(0); });
  simple("currentpagedevice", [this] {
    Obj d = newDict();
    put(d, "HWResolution", numbersToArray({72 * kFine, 72 * kFine})), put(d, "PageSize", numbersToArray({612, 792})), put(d, "OutputDevice", name("PulsePath"));
    push(d);
  });
  simple("nulldevice", [] {});
  simple("waittimeout", [this] { pushInt(0); }), simple("defaulttimeouts", [this] { pushInt(0), pushInt(0), pushInt(0); });
  for (const char* n : {"showpage"}) op(n, [] { return Go::Quit; });
  simple("copypage", [] {}), simple("erasepage", [] {});
  simple("internaldict", [this] { (void)top(), drop(1), push(newDict()); });
  simple("systemnamelookup", [this] { throw Error{"undefined"}; });

  // Resources
  auto kind = [this](const string& k) -> Obj& {
    auto it = kinds_.find(k);
    if (it == kinds_.end()) it = kinds_.insert({k, newDict()}).first;
    return it->second;
  };
  for (const char* f : {"ASCII85Decode", "ASCIIHexDecode", "RunLengthDecode", "FlateDecode", "LZWDecode", "SubFileDecode", "DCTDecode", "CCITTFaxDecode"}) put(kind("Filter"), f, name(f));
  for (const char* f : {"DeviceGray", "DeviceRGB", "DeviceCMYK", "CIEBasedA", "CIEBasedABC", "CIEBasedDEF", "CIEBasedDEFG", "Separation", "DeviceN", "Indexed", "Pattern"}) put(kind("ColorSpaceFamily"), f, name(f));
  for (const char* f : {"Font", "CIDFont", "CMap", "Encoding", "Form", "Pattern", "ProcSet", "ColorSpace", "Halftone", "ColorRendering", "Filter", "ColorSpaceFamily", "Emulator", "IODevice", "ColorRenderingType", "FMapType", "FontType", "FormType", "HalftoneType", "ImageType", "PatternType", "Category", "Generic", "FunctionType", "ShadingType", "FontSet", "OutputDevice", "Localization", "TrapParams"}) put(kind("Category"), f, newDict());
  for (auto [c, n] : {std::pair{"PatternType", 2}, {"ShadingType", 7}, {"ImageType", 4}})
    for (int i = 1; i <= n; i++) put(kind(c), Obj::of(Obj::Int, i), Obj::of(Obj::Int, i));
  for (int i : {0, 2, 3}) put(kind("FunctionType"), Obj::of(Obj::Int, i), Obj::of(Obj::Int, i));
  {
    Obj std = newArray(256), iso = newArray(256);
    for (auto& k : std.a->v) k = name(".notdef");
    static const char* ascii = "space exclam quotedbl numbersign dollar percent ampersand quoteright parenleft parenright asterisk plus comma hyphen period slash zero one two three four five six seven eight nine colon semicolon less equal greater question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash bracketright asciicircum underscore quoteleft a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft bar braceright asciitilde";
    size_t i = 32;
    for (const char* p = ascii; *p; i++) {
      const char* e = strchr(p, ' ');
      std.a->v[i] = name(e ? string(p, e) : string(p));
      if (!e) break;
      p = e + 1;
    }
    iso.a->v = std.a->v;
    put(system_, "StandardEncoding", std), put(system_, "ISOLatin1Encoding", iso), put(kind("Encoding"), "StandardEncoding", std), put(kind("Encoding"), "ISOLatin1Encoding", iso);
  }
  {  // what fonts for Asian text use to describe themselves
    Obj cid = newDict();
    auto add = [&](const string& n, Fn f) { put(cid, name(n), Obj::of(Obj::Op, (int64_t)ops_.size(), true)), ops_.push_back({n, std::move(f)}); };
    for (const char* n : {"begincmap", "endcmap"}) add(n, [] { return Go::On; });
    for (const char* n : {"usecmap", "usefont", "beginusematrix"}) add(n, [this] { return (void)top(), drop(1), Go::On; });
    add("endusematrix", [this] { return (void)top(), drop(1), Go::On; });
    for (const char* n : {"codespacerange", "cidrange", "cidchar", "notdefrange", "notdefchar", "bfrange", "bfchar", "rearrangedfont"}) {
      add(string("begin") + n, [this] { (void)top(), drop(1), push(Obj::of(Obj::Mark)); return Go::On; });
      add(string("end") + n, [this] { drop(toMark() + 1); return Go::On; });
    }
    put(kind("ProcSet"), "CIDInit", cid);
  }
  simple("defineresource", [this, kind] {
    const Obj v = top(1);
    put(kind(text(top())), top(2), v), drop(3), push(v);
  });
  simple("undefineresource", [this, kind] { kind(text(top())).dict->v.erase(key(top(1))), drop(2); });
  auto stub = [this](const Obj& n) {  // text is left out, so any font will do
    Obj f = newDict(), chars = newDict();
    put(f, "FontName", n), put(f, "FontType", Obj::of(Obj::Int, 1)), put(f, "FontMatrix", numbersToArray({0.001, 0, 0, 0.001, 0, 0})), put(f, "FontBBox", numbersToArray({0, -200, 1000, 800})), put(f, "Encoding", *find(system_, "StandardEncoding"));
    put(chars, ".notdef", newString("")), put(f, "CharStrings", chars), put(f, "FontInfo", newDict()), put(f, "Private", newDict()), put(f, "PaintType", Obj::of(Obj::Int, 0)), put(f, "FID", Obj::of(Obj::Int, 1));
    return f;
  };
  auto font = [this, kind, stub](const Obj& n) {
    if (const Obj* f = find(kind("Font"), key(n))) return *f;
    const Obj f = stub(n);
    put(kind("Font"), n, f);
    return f;
  };
  simple("findresource", [this, kind, font] {
    const string c = text(top());
    const Obj* v = find(kind(c), key(top(1)));
    Obj r;
    if (v) r = *v;
    else if (c == "Font") r = font(top(1));
    else throw Error{"undefinedresource"};
    drop(2), push(r);
  });
  simple("resourcestatus", [this, kind] {
    const bool y = find(kind(text(top())), key(top(1)));
    drop(2);
    if (y) pushInt(0), pushInt(100);
    pushBool(y);
  });
  op("resourceforall", [this, kind] {
    const Obj c = top(), s = top(1), p = top(2, Obj::Array);
    const string like = text(top(3));
    drop(4);
    std::vector<Obj> keys;
    for (auto& [h, e] : kind(text(c)).dict->v) keys.push_back(e.first);
    for (auto& k : keys) {
      const string n = text(k);
      if (like != "*" && like != n) continue;
      if (s.type != Obj::String || n.size() > s.len) continue;
      Obj o = s;
      o.s->s.replace(o.off, n.size(), n), o.len = (uint32_t)n.size(), push(o);
      if (Go g = call(p); g != Go::On) return g == Go::Exit ? Go::On : g;
    }
    return Go::On;
  });

  // Fonts and text
  simple("findfont", [this, font] { const Obj f = font(top()); drop(1), push(f); });
  simple("definefont", [this, kind] {
    const Obj f = top(0, Obj::Dictionary);
    put(f, "FID", Obj::of(Obj::Int, 1)), put(kind("Font"), top(1), f), drop(2), push(f);
  });
  simple("undefinefont", [this, kind] { kind("Font").dict->v.erase(key(top())), drop(1); });
  ignore("composefont0", 3);
  simple("composefont", [this] { const Obj n = top(2); (void)n; Obj f = newDict(); put(f, "FontType", Obj::of(Obj::Int, 0)), put(f, "FontMatrix", numbersToArray({1, 0, 0, 1, 0, 0})); drop(3), push(f); });
  auto sized = [this](const Obj& f, const M6& m) {
    Obj c = newDict();
    c.dict->v = f.dict->v, use(c.dict->v.size() * 48);
    const Obj* k = find(f, "FontMatrix");
    const M6 was = k ? matrix(*k) : M6{0.001, 0, 0, 0.001, 0, 0};
    put(c, "FontMatrix", numbersToArray([&] { const M6 r = m.after(was); return std::vector<double>{r.a, r.b, r.c, r.d, r.e, r.f}; }()));
    return c;
  };
  simple("scalefont", [this, sized] { const Obj f = sized(top(1, Obj::Dictionary), {num(0), 0, 0, num(0), 0, 0}); drop(2), push(f); });
  simple("makefont", [this, sized] { const Obj f = sized(top(1, Obj::Dictionary), matrix(top())); drop(2), push(f); });
  simple("selectfont", [this, sized, font] { const Obj f = sized(font(top(1)), top().type == Obj::Array ? matrix(top()) : M6{num(0), 0, 0, num(0), 0, 0}); drop(2), now_.font = f; });
  simple("setfont", [this] { now_.font = top(0, Obj::Dictionary), drop(1); });
  for (const char* n : {"currentfont", "rootfont"}) simple(n, [this, font] { push(now_.font.type == Obj::Dictionary ? now_.font : font(name("Helvetica"))); });
  auto wide = [this](size_t letters) {  // a guess, so that what follows is not on top of it
    double size = 10;
    if (const Obj* k = find(now_.font, "FontMatrix"))
      if (k->type == Obj::Array && k->len == 6) size = numbers(*k)[0] * (std::fabs(numbers(*k)[0]) < 0.5 ? 1000 : 1);
    return 0.5 * size * (double)letters;
  };
  auto show = [this, wide](size_t letters, bool seen = true) {
    if (seen && letters) texts_++, now_.clip && now_.clip->empty() ? void() : texts_ == 1 ? b_.leave("text (turn it into outlines first)") : void();
    if (!now_.open) return;
    double x = wide(letters), y = 0;
    now_.m.map(x, y, false), moveTo(now_.px + x, now_.py + y);
  };
  for (auto [n, at, used] : {std::tuple{"show", 0, 1}, {"ashow", 0, 3}, {"widthshow", 0, 4}, {"awidthshow", 0, 6}, {"xshow", 1, 2}, {"yshow", 1, 2}, {"xyshow", 1, 2}, {"kshow", 0, 2}, {"cshow", 0, 2}})
    simple(n, [this, show, at = at, used = used] {
      const Obj s = top(at, Obj::String);
      (void)top(used - 1);
      string t = text(s);
      drop(used), show(std::count_if(t.begin(), t.end(), [](char c) { return c != ' ' && c != 0; }) ? t.size() : 0);
    });
  simple("glyphshow", [this, show] { (void)top(), drop(1), show(1); });
  simple("stringwidth", [this, wide] { const double w = wide(top(0, Obj::String).len); drop(1), push(w), push(0.); });
  simple("charpath", [this, show] { const size_t n = top(1, Obj::String).len; (void)top(), drop(2), show(n); });
  ignore("setcharwidth", 2), ignore("setcachedevice", 6), ignore("setcachedevice2", 10);
  simple("cachestatus", [this] { for (int i = 0; i < 7; i++) pushInt(0); }), simple("ucachestatus", [this] { push(Obj::of(Obj::Mark)); for (int i = 0; i < 5; i++) pushInt(0); });
  for (const char* n : {"setcacheparams", "setucacheparams"}) simple(n, [this] { drop(toMark() + 1); });
  simple("currentcacheparams", [this] { push(Obj::of(Obj::Mark)); });

  // Places
  auto target = [this](auto change) {  // x y op, or with a matrix that gets the result
    return [this, change] {
      if (top().type == Obj::Array) {
        const Obj a = top();
        const size_t n = change.second;
        (void)top(n);
        drop(1);
        const M6 m = change.first();
        intoMatrix(a, m), drop(n), push(a);
      } else {
        const M6 m = change.first();
        drop(change.second), now_.m = now_.m.after(m);
      }
    };
  };
  simple("translate", target(std::pair{[this] { return M6{1, 0, 0, 1, num(1), num(0)}; }, 2}));
  simple("scale", target(std::pair{[this] { return M6{num(1), 0, 0, num(0), 0, 0}; }, 2}));
  simple("rotate", target(std::pair{[this] { const double r = num(0) * kToRad, k = std::fmod(num(0), 90) == 0 ? 1 : 0; double c = std::cos(r), s = std::sin(r); if (k) c = std::round(c), s = std::round(s); return M6{c, s, -s, c, 0, 0}; }, 1}));
  simple("concat", [this] { const M6 m = matrix(top()); drop(1), now_.m = now_.m.after(m); });
  simple("matrix", [this] { push(numbersToArray({1, 0, 0, 1, 0, 0})); });
  simple("identmatrix", [this] { intoMatrix(top(), {}); });
  simple("currentmatrix", [this] { intoMatrix(top(), now_.m); }), simple("defaultmatrix", [this] { intoMatrix(top(), first_.m); });
  simple("setmatrix", [this] { now_.m = matrix(top()), drop(1); }), simple("initmatrix", [this] { now_.m = first_.m; });
  simple("concatmatrix", [this] { const Obj o = top(); intoMatrix(o, matrix(top(1)).after(matrix(top(2)))), drop(3), push(o); });
  simple("invertmatrix", [this] { const Obj o = top(); intoMatrix(o, matrix(top(1)).inverse()), drop(2), push(o); });
  for (auto [n, back, move] : {std::tuple{"transform", false, true}, {"dtransform", false, false}, {"itransform", true, true}, {"idtransform", true, false}})
    simple(n, [this, back = back, move = move] {
      const bool given = top().type == Obj::Array;
      M6 m = given ? matrix(top()) : now_.m;
      if (back) m = m.inverse();
      double y = num(given), x = num(given + 1);
      m.map(x, y, move), drop(2 + given), push(x), push(y);
    });

  // The graphics state
  simple("gsave", [this] { if (gs_.size() > 5000) throw Error{"limitcheck"}; use(sizeof(Look) + now_.path.size() * sizeof(Seg)), gs_.push_back({now_, false}); });
  simple("grestore", [this] { if (gs_.empty()) return; now_ = gs_.back().look; if (!gs_.back().bySave) gs_.pop_back(); });
  simple("grestoreall", [this] { while (!gs_.empty()) { now_ = gs_.back().look; if (gs_.back().bySave) break; gs_.pop_back(); } });
  simple("gstate", [this] { use(sizeof(Look)), looks_.push_back(now_); Obj o = Obj::of(Obj::Saved); o.look = &looks_.back(), push(o); });
  simple("currentgstate", [this] { *top(0, Obj::Saved).look = now_; }), simple("setgstate", [this] { now_ = *top(0, Obj::Saved).look, drop(1); });
  simple("initgraphics", [this] { const Obj f = now_.font; now_ = first_, now_.font = f; });
  simple("setlinewidth", [this] { now_.width = std::fabs(num(0)), drop(1); }), simple("currentlinewidth", [this] { push(now_.width); });
  simple("setlinecap", [this] { now_.cap = (int)std::clamp<int64_t>(whole(0), 0, 2), drop(1); }), simple("currentlinecap", [this] { pushInt(now_.cap); });
  simple("setlinejoin", [this] { now_.join = (int)std::clamp<int64_t>(whole(0), 0, 2), drop(1); }), simple("currentlinejoin", [this] { pushInt(now_.join); });
  simple("setmiterlimit", [this] { now_.miter = num(0), drop(1); }), simple("currentmiterlimit", [this] { push(now_.miter); });
  simple("setdash", [this] {
    const double o = num(0);
    const auto v = numbers(top(1, Obj::Array));
    now_.dashes = top(1), now_.offset = o, now_.dash.assign(v.begin(), v.end()), drop(2);
  });
  simple("currentdash", [this] { push(now_.dashes.type == Obj::Array ? now_.dashes : newArray(0)), push(now_.offset); });
  simple("setflat", [this] { now_.flat = num(0), drop(1); }), simple("currentflat", [this] { push(now_.flat); }), simple("currentsmoothness", [this] { push(0.02); });
  simple("setstrokeadjust", [this] { now_.adjust = top(0, Obj::Bool).i, drop(1); }), simple("currentstrokeadjust", [this] { pushBool(now_.adjust); });
  simple("setoverprint", [this] { now_.over = top(0, Obj::Bool).i, drop(1); }), simple("currentoverprint", [this] { pushBool(now_.over); });
  ignore("setscreen", 3), simple("currentscreen", [this] { push(60.), push(45.), push(newArray(0, true)); });
  ignore("setcolorscreen", 12), simple("currentcolorscreen", [this] { for (int i = 0; i < 4; i++) push(60.), push(45.), push(newArray(0, true)); });
  simple("sethalftone", [this] { now_.screen = top(0, Obj::Dictionary), drop(1); }), simple("currenthalftone", [this] { if (now_.screen.type != Obj::Dictionary) { now_.screen = newDict(); put(now_.screen, "HalftoneType", Obj::of(Obj::Int, 1)); } push(now_.screen); });
  simple("settransfer", [this] { now_.transfer = top(), drop(1); }), simple("currenttransfer", [this] { push(now_.transfer.type == Obj::Array ? now_.transfer : newArray(0, true)); });
  ignore("setcolortransfer", 4), simple("currentcolortransfer", [this] { for (int i = 0; i < 4; i++) push(newArray(0, true)); });
  for (const char* n : {"currentblackgeneration", "currentundercolorremoval"}) simple(n, [this] { push(newArray(0, true)); });
  simple("currentcolorrendering", [this] { push(newDict()); }), simple("findcolorrendering", [this] { (void)top(), drop(1), push(name("DefaultColorRendering")), pushBool(false); });

  // Colors
  simple("setgray", [this] { plainColor(Space::Gray, 1, {num(0)}), drop(1); });
  simple("setrgbcolor", [this] { plainColor(Space::Rgb, 3, {num(2), num(1), num(0)}), drop(3); });
  simple("setcmykcolor", [this] { plainColor(Space::Cmyk, 4, {num(3), num(2), num(1), num(0)}), drop(4); });
  simple("sethsbcolor", [this] {
    const double h = std::clamp(num(2), 0., 1.) * 6, s = std::clamp(num(1), 0., 1.), v = std::clamp(num(0), 0., 1.);
    auto at = [&](double k) { const double t = std::fmod(k + h, 6); return v - v * s * std::max(0., std::min({t, 4 - t, 1.})); };
    plainColor(Space::Rgb, 3, {at(5), at(3), at(1)}), drop(3);
  });
  simple("currentgray", [this] { const Color c = color(*now_.space, now_.comps); push(0.3 * c.r + 0.59 * c.g + 0.11 * c.b); });
  simple("currentrgbcolor", [this] { const Color c = color(*now_.space, now_.comps); push(c.r), push(c.g), push(c.b); });
  simple("currenthsbcolor", [this] {
    const Color c = color(*now_.space, now_.comps);
    const double hi = std::max({c.r, c.g, c.b}), lo = std::min({c.r, c.g, c.b}), d = hi - lo;
    const double h = d == 0 ? 0 : hi == c.r ? std::fmod((c.g - c.b) / d + 6, 6) : hi == c.g ? (c.b - c.r) / d + 2 : (c.r - c.g) / d + 4;
    push(h / 6), push(hi > 0 ? d / hi : 0), push(hi);
  });
  simple("currentcmykcolor", [this] {
    if (now_.space->kind == Space::Cmyk) { for (double v : now_.comps) push(v); return; }
    const Color c = color(*now_.space, now_.comps);
    const double k = 1 - std::max({c.r, c.g, c.b});
    push(1 - c.r - k), push(1 - c.g - k), push(1 - c.b - k), push(k);
  });
  simple("setcolorspace", [this] {
    auto s = toSpace(top());
    drop(1), now_.space = s, now_.comps.assign(std::max(1, s->n), s->kind == Space::Tint ? 1 : 0);
    if (s->kind == Space::Cmyk) now_.comps = {0, 0, 0, 1};
  });
  simple("currentcolorspace", [this] {
    if (now_.space->given.type == Obj::Array) return push(now_.space->given);
    Obj a = newArray(1);
    static const char* n[] = {"DeviceGray", "DeviceRGB", "DeviceCMYK"};
    a.a->v[0] = now_.space->given.type == Obj::Name ? now_.space->given : name(n[std::min<int>(now_.space->kind, 2)]);
    push(a);
  });
  for (const char* k : {"setcolor", "setpattern"})
    simple(k, [this, set = string(k)] {
      if (set == "setpattern" || now_.space->kind == Space::Pattern) {
        const Obj p = top();
        size_t used = 1;
        if (set == "setcolor" && now_.space->base) used += now_.space->base->n;
        (void)top(used - 1);
        if (now_.space->kind != Space::Pattern) { auto s = std::make_shared<Space>(); s->kind = Space::Pattern, s->n = 0, now_.space = s; }
        drop(used), now_.pattern = p;
        return;
      }
      const int n = now_.space->n;
      std::vector<double> v(n);
      for (int i = 0; i < n; i++) v[i] = num(n - 1 - i);
      drop(n), now_.comps = v;
    });
  simple("currentcolor", [this] { if (now_.space->kind == Space::Pattern) push(now_.pattern); else for (double v : now_.comps) push(v); });
  simple("makepattern", [this] {
    const M6 m = now_.m.after(matrix(top()));
    Obj d = newDict();
    d.dict->v = top(1, Obj::Dictionary).dict->v, use(d.dict->v.size() * 48);
    put(d, "Made", numbersToArray({m.a, m.b, m.c, m.d, m.e, m.f})), drop(2), push(d);
  });
  simple("shfill", [this] {
    const Obj sh = top(0, Obj::Dictionary);
    drop(1), flush();
    ArtBuilder::Draw d;
    d.fill = shading(sh, now_.m);
    if (d.fill.kind == Paint::None) return;
    d.clip = now_.clip;
    if (now_.clip) d.path = *now_.clip;
    else d.path = makeRect({306, 396}, 612, 792, 0);
    b_.add(d);
  });

  // Paths
  simple("newpath", [this] { forget(); });
  simple("currentpoint", [this] { if (!now_.open) throw Error{"nocurrentpoint"}; double x = now_.px, y = now_.py; now_.m.inverse().map(x, y), push(x), push(y); });
  for (bool rel : {false, true}) {
    auto get = [this, rel](size_t i, double& x, double& y) {
      y = num(i), x = num(i + 1);
      if (rel && !now_.open) throw Error{"nocurrentpoint"};
      now_.m.map(x, y, !rel);
      if (rel) x += now_.px, y += now_.py;
    };
    simple(rel ? "rmoveto" : "moveto", [this, get] { double x, y; get(0, x, y), drop(2), moveTo(x, y); });
    simple(rel ? "rlineto" : "lineto", [this, get] { double x, y; get(0, x, y), lineTo(x, y), drop(2); });
    simple(rel ? "rcurveto" : "curveto", [this, get] { double p[6]; for (int i = 0; i < 3; i++) get(4 - i * 2, p[i * 2], p[i * 2 + 1]); curveTo(p[0], p[1], p[2], p[3], p[4], p[5]), drop(6); });
  }
  for (bool back : {false, true}) simple(back ? "arcn" : "arc", [this, back] { arc(num(4), num(3), num(2), num(1), num(0), back), drop(5); });
  for (bool tells : {false, true})
    simple(tells ? "arcto" : "arct", [this, tells] {
      if (!now_.open) throw Error{"nocurrentpoint"};
      const double r = num(0), x2 = num(2), y2 = num(1), x1 = num(4), y1 = num(3);
      double x0 = now_.px, y0 = now_.py;
      now_.m.inverse().map(x0, y0);
      const double ax = x0 - x1, ay = y0 - y1, bx = x2 - x1, by = y2 - y1, la = std::hypot(ax, ay), lb = std::hypot(bx, by);
      const double cross = ax * by - ay * bx;
      double t[4] = {x1, y1, x1, y1};
      drop(5);
      if (la < 1e-9 || lb < 1e-9 || std::fabs(cross) < 1e-9 * la * lb) {
        double x = x1, y = y1;
        now_.m.map(x, y), lineTo(x, y);
      } else {
        const double angle = std::acos(std::clamp((ax * bx + ay * by) / (la * lb), -1., 1.)), d = r / std::tan(angle / 2), h = r / std::sin(angle / 2);
        t[0] = x1 + ax / la * d, t[1] = y1 + ay / la * d, t[2] = x1 + bx / lb * d, t[3] = y1 + by / lb * d;
        double mx = ax / la + bx / lb, my = ay / la + by / lb;
        const double lm = std::hypot(mx, my);
        const double cx = x1 + mx / lm * h, cy = y1 + my / lm * h;
        arc(cx, cy, r, std::atan2(t[1] - cy, t[0] - cx) * kToDeg, std::atan2(t[3] - cy, t[2] - cx) * kToDeg, cross > 0);
      }
      if (tells) for (double v : t) push(v);
    });
  simple("closepath", [this] { close(); });
  simple("flattenpath", [] {}), simple("reversepath", [] {});
  simple("strokepath", [this] { now_.outlined = true; });
  auto around = [this] {
    double b[4] = {1e30, 1e30, -1e30, -1e30};
    const M6 back = now_.m.inverse();
    for (auto& s : now_.path)
      for (int i = 0; i < (s.kind == 'c' ? 6 : s.kind == 'h' ? 0 : 2); i += 2) {
        double x = s.v[i], y = s.v[i + 1];
        back.map(x, y);
        b[0] = std::min(b[0], x), b[1] = std::min(b[1], y), b[2] = std::max(b[2], x), b[3] = std::max(b[3], y);
      }
    return std::array<double, 4>{b[0], b[1], b[2], b[3]};
  };
  simple("pathbbox", [this, around] { if (!now_.open) throw Error{"nocurrentpoint"}; for (double v : around()) push(v); });
  ignore("setbbox", 4);
  op("pathforall", [this] {
    const Obj h = top(0, Obj::Array), c = top(1, Obj::Array), l = top(2, Obj::Array), m = top(3, Obj::Array);
    drop(4);
    const auto path = now_.path;
    const M6 back = now_.m.inverse();
    for (auto& s : path) {
      tick();
      for (int i = 0; i < (s.kind == 'c' ? 6 : s.kind == 'h' ? 0 : 2); i += 2) { double x = s.v[i], y = s.v[i + 1]; back.map(x, y), push(x), push(y); }
      if (Go g = call(s.kind == 'm' ? m : s.kind == 'l' ? l : s.kind == 'c' ? c : h); g != Go::On) return g == Go::Exit ? Go::On : g;
    }
    return Go::On;
  });
  for (auto [n, eo] : {std::pair{"fill", false}, {"eofill", true}}) simple(n, [this, eo = eo] { paint(now_.path, eo, now_.outlined), forget(); });
  simple("stroke", [this] { paint(now_.path, false, true), forget(); });
  for (auto [n, eo] : {std::pair{"clip", false}, {"eoclip", true}})
    simple(n, [this, eo = eo] {
      if (now_.outlined) return b_.leave("a clip made from a line", "clips made from lines");
      if (now_.path.empty() && texts_) return b_.leave("something cut to the shape of text");
      clip(now_.path, eo);
    });
  simple("initclip", [this] { now_.clip = nullptr; });
  simple("clippath", [this] {
    forget();
    Path p = now_.clip ? *now_.clip : Path{};
    if (!now_.clip) p = makeRect({306, 396}, 2000, 2000, 0);
    auto x = [&](Vec2 v) { return (v.x + corner_.x) * kFine; };
    auto y = [&](Vec2 v) { return (corner_.y - v.y) * kFine; };
    for (auto& c : p) {
      if (c.pts.empty()) continue;
      moveTo(x(c.pts[0].p), y(c.pts[0].p));
      for (size_t i = 0; i < c.pts.size(); i++) {
        const Anchor &a = c.pts[i], &b = c.pts[(i + 1) % c.pts.size()];
        if (length(a.out) + length(b.in) < 1e-5f) { if (i + 1 < c.pts.size()) lineTo(x(b.p), y(b.p)); }
        else curveTo(x(a.p + a.out), y(a.p + a.out), x(b.p + b.in), y(b.p + b.in), x(b.p), y(b.p));
      }
      close();
    }
  });
  simple("clipsave", [this] { clips_.push_back(now_.clip); }), simple("cliprestore", [this] { if (!clips_.empty()) now_.clip = clips_.back(), clips_.pop_back(); });
  simple("rectfill", [this] { size_t n; auto b = boxes(n); drop(n), paint(b, false, false); });
  simple("rectclip", [this] { size_t n; auto b = boxes(n); drop(n), clip(b, false), forget(); });
  simple("rectstroke", [this] {
    M6 more;
    bool given = top().type == Obj::Array && top().len == 6 && st_.size() > 1 && (top(1).type == Obj::Array || st_.size() > 4) && top(1).type != Obj::Mark;
    if (given) more = matrix(top());
    const Obj was = top();
    if (given) drop(1);
    size_t n;
    std::vector<Seg> b;
    try { b = boxes(n); } catch (const Error&) { if (given) push(was); throw; }
    drop(n);
    const M6 m = now_.m;
    now_.m = m.after(more), paint(b, false, true), now_.m = m;
  });
  for (auto [n, k] : {std::pair{"ufill", 0}, {"ueofill", 1}, {"ustroke", 2}, {"uappend", 3}})
    simple(n, [this, k = k] {
      const Obj o = top();
      drop(1);
      const Look was = now_;
      if (k != 3) forget();
      userPath(o);
      if (k == 3) return;
      paint(now_.path, k == 1, k == 2), now_ = was;
    });
  ignore("ucache", 0), ignore("infill", 3), ignore("instroke", 3);
  op("image", [this] { return image(false); }), op("imagemask", [this] { return image(true); });
  op("colorimage", [this] {
    const int64_t n = whole(0);
    const bool split = top(1, Obj::Bool).i;
    if (n < 1 || n > 4) throw Error{"rangecheck"};
    const size_t k = split ? (size_t)n : 1;
    const Obj src = top(1 + k);
    std::vector<Obj> more;
    for (size_t i = 0; i < k; i++) more.push_back(top(1 + k - i));
    const size_t size = rowBytes(num(2 + k + 3), num(2 + k + 1), split ? 1 : (int)n) * (size_t)std::clamp(num(2 + k + 2), 0., 1e6);
    drop(2 + k + 4);
    if (!split) return picture(src, size, 1);
    for (size_t got = 0; got < size;) {  // the sources take turns, a bit each
      size_t n = 0;
      for (auto& s : more) {
        if (s.type != Obj::Array) return picture(s, size, 1);
        if (Go g = call(s); g != Go::On) return g;
        n = top(0, Obj::String).len, drop(1);
      }
      if (!n) break;
      got += n;
    }
    b_.leave("a picture", "pictures");
    return Go::On;
  });
  op("execform", [this] {
    const Obj f = top(0, Obj::Dictionary);
    drop(1);
    const Obj *p = find(f, "PaintProc"), *m = find(f, "Matrix");
    if (!p) throw Error{"undefined"};
    const Obj proc = *p;
    const Look was = now_;
    if (m) now_.m = now_.m.after(matrix(*m));
    push(f);
    const Go g = call(proc);
    now_ = was;
    return g;
  });
}

// Illustrator files from before version 9 are PostScript with words of their own, and leave it to the
// printer's side to know what those mean.
void Machine::prelude() {
  const string& s = main_->own;
  if (s.find("%AI3_") == string::npos && s.find("%AI5_FileFormat") == string::npos && s.find("%%Creator: Adobe Illustrator") == string::npos) return;
  if (s.find("/Adobe_Illustrator_AI5 ") != string::npos || s.find("Adobe_AGM_Core") != string::npos) return;  // it does say
  static const char* words = R"(
/.ai 60 dict def .ai begin
/fc [0] def /sc [0] def /eo false def /in false def /how null def /line 4096 string def
/ink { dup length dup 1 eq { pop aload pop setgray } { dup 3 eq { pop aload pop setrgbcolor } { 4 eq { aload pop setcmykcolor } { pop } ifelse } ifelse } ifelse } bind def
/paint { .ai begin in { /how exch def } { exec newpath } ifelse end } bind def
/dofill { fc null ne { gsave fc ink eo { eofill } { fill } ifelse grestore } if } bind def
/doline { sc null ne { gsave sc ink stroke grestore } if } bind def
/skipto { { currentfile line readline not { pop exit } if 1 index eq { exit } if } loop pop } bind def
/none { .ai begin 4 array astore /tone exch def end } bind def
end
.ai /tinted { /n exch def n 4 eq { 4 { 1 tone sub mul 4 1 roll } repeat 4 array astore } { 3 { 1 exch sub 1 tone sub mul 1 exch sub 3 1 roll } repeat 3 array astore } ifelse } bind put
/m { moveto } bind def
/l { lineto } bind def /L { lineto } bind def
/c { curveto } bind def /C { curveto } bind def
/v { currentpoint 6 2 roll curveto } bind def /V { v } bind def
/y { 2 copy curveto } bind def /Y { y } bind def
/N { { } .ai /paint get exec } bind def /n { N } bind def
/F { .ai /dofill get .ai /paint get exec } bind def /f { closepath F } bind def
/S { .ai /doline get .ai /paint get exec } bind def /s { closepath S } bind def
/B { { .ai /dofill get exec .ai /doline get exec } .ai /paint get exec } bind def /b { closepath B } bind def
/H { } def /h { closepath } bind def
/W { .ai /eo get { eoclip } { clip } ifelse } bind def
/*u { .ai /in true put .ai /how { } put } bind def
/*U { .ai /in false put .ai /how get .ai /paint get exec } bind def
/u { } def /U { } def
/q { gsave } bind def /Q { grestore } bind def
/g { 1 array astore .ai /fc 3 -1 roll put } bind def /G { 1 array astore .ai /sc 3 -1 roll put } bind def
/k { 4 array astore .ai /fc 3 -1 roll put } bind def /K { 4 array astore .ai /sc 3 -1 roll put } bind def
/Xa { 3 array astore .ai /fc 3 -1 roll put } bind def /XA { 3 array astore .ai /sc 3 -1 roll put } bind def
/.spot { exch .ai /tone 3 -1 roll put exch pop .ai begin tinted end } bind def
/x { 4 .spot .ai /fc 3 -1 roll put } bind def /X { 4 .spot .ai /sc 3 -1 roll put } bind def
/Xx { 0 eq { 4 } { 3 } ifelse .spot .ai /fc 3 -1 roll put } bind def /XX { 0 eq { 4 } { 3 } ifelse .spot .ai /sc 3 -1 roll put } bind def
/Xk { 0 eq { 4 } { 3 } ifelse .spot .ai /fc 3 -1 roll put } bind def /XK { 0 eq { 4 } { 3 } ifelse .spot .ai /sc 3 -1 roll put } bind def
/p { 11 { pop } repeat (a pattern) .leave .ai /fc [0.5] put } bind def /P { 11 { pop } repeat (a pattern) .leave .ai /sc [0.5] put } bind def
/d { setdash } bind def /i { pop } bind def /j { setlinejoin } bind def /J { setlinecap } bind def /M { setmiterlimit } bind def /w { setlinewidth } bind def
/D { pop } bind def /XR { 1 eq .ai /eo 3 -1 roll put } bind def
/O { pop } bind def /R { pop } bind def /A { pop } bind def /Ap { pop } bind def /* { pop } bind def /Ae { pop } bind def /As { pop } bind def /Ar { pop } bind def /Np { } def
/Lb { 10 { pop } repeat } bind def /Ln { pop } bind def /LB { } def
/To { pop (text \(turn it into outlines first\)) .leave (TO) .ai begin skipto end } bind def
/Bn { pop } bind def /Bd { pop pop pop (BD) .ai begin skipto end } bind def /Bb { .ai /held .ai /fc get put .ai /fc [0.5] put (a gradient) .leave } bind def /BB { pop .ai /fc .ai /held get put } bind def
/Bg { 11 { pop } repeat } bind def /Bm { 6 { pop } repeat } bind def /Bc { 6 { pop } repeat } bind def /Bh { 4 { pop } repeat } bind def /Xm { 6 { pop } repeat } bind def
/XI { 13 { pop } repeat (a picture) .leave } bind def /XG { pop pop } bind def /XF { } def /Xh { 10 { pop } repeat } bind def /XH { } def /XP { } def
/Ps { 8 { pop } repeat } bind def /PB { } def /PE { } def /Pb { 4 { pop } repeat } bind def /Pn { } def /Pc { pop } bind def /E { } def /I { pop } bind def
/%_ { } def
[ /Adobe_packedarray /Adobe_cmykcolor /Adobe_cshow /Adobe_customcolor /Adobe_typography_AI3 /Adobe_typography_AI5 /Adobe_pattern_AI3 /Adobe_pattern_AI5 /Adobe_Illustrator_AI3 /Adobe_Illustrator_AI5 /Adobe_level2_AI5 /Adobe_ColorImage_AI6 /Adobe_shading_AI8 /Adobe_gradient_AI5 /Adobe_Illustrator_AI5_vars /Adobe_Illustrator_AI3_vars /Adobe_screens_AI5 ]
{ 4 dict dup /initialize { } put dup /terminate { } put def } forall
/annotatepage { } def /_E { } def
)";
  simple(".leave", [this] { b_.leave(text(top(0, Obj::String))), drop(1); });
  File* f = newFile();
  f->own = words, f->text = &f->own;
  scopes_.push_back(system_);
  read(f);
  scopes_.resize(3), st_.clear();
}
}  // namespace

ImportResult importPs(const string& bytes) {
  string text = bytes;
  if (bytes.size() > 30 && bytes.compare(0, 4, "\xC5\xD0\xD3\xC6") == 0) {  // with a preview picture around it
    auto at = [&](size_t i) { return (size_t)(unsigned char)bytes[i] | (size_t)(unsigned char)bytes[i + 1] << 8 | (size_t)(unsigned char)bytes[i + 2] << 16 | (size_t)(unsigned char)bytes[i + 3] << 24; };
    if (at(4) < bytes.size()) text = bytes.substr(at(4), at(8));
  } else if (const size_t k = bytes.find("%!"); k != string::npos && k < 2000) text = bytes.substr(k);
  auto m = std::make_unique<Machine>(text);
  return m->run();
}
}  // namespace pp
