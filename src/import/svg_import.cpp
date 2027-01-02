// Reads SVG: the shapes, their looks, and how they are grouped. What has no place in a PulsePath
// scene (text, pictures, effects) is named in the message, never dropped silently.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "import.h"
#include "print_colors.h"

namespace pp {
namespace {
using std::string;

// --- XML -------------------------------------------------------------------
struct Element {
  string tag, text;  // without "svg:"
  std::vector<std::pair<string, string>> attrs;
  std::vector<int> kids;
  int parent = -1;
  const string* attr(const char* name) const {
    for (auto& a : attrs)
      if (a.first == name) return &a.second;
    return nullptr;
  }
};
constexpr int kDepth = 200, kElements = 400000;

struct Xml {
  std::vector<Element> all;
  string error;
  std::unordered_map<string, string> entities;  // Illustrator shortens its namespaces with these

  string decode(const char* s, const char* end, bool nested = false) {
    string o;
    while (s < end) {
      if (*s != '&') {
        o += *s++;
        continue;
      }
      const char* semi = (const char*)memchr(s, ';', std::min<size_t>(end - s, 64));
      if (!semi) {
        o += *s++;
        continue;
      }
      string n(s + 1, semi);
      if (n == "amp") o += '&';
      else if (n == "lt") o += '<';
      else if (n == "gt") o += '>';
      else if (n == "quot") o += '"';
      else if (n == "apos") o += '\'';
      else if (n.size() > 1 && n[0] == '#') {
        unsigned long c = n[1] == 'x' || n[1] == 'X' ? strtoul(n.c_str() + 2, nullptr, 16) : strtoul(n.c_str() + 1, nullptr, 10);
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) o += (char)(0xC0 | c >> 6), o += (char)(0x80 | (c & 63));
        else if (c < 0x10000) o += (char)(0xE0 | c >> 12), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
        else if (c < 0x110000) o += (char)(0xF0 | c >> 18), o += (char)(0x80 | (c >> 12 & 63)), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
      } else if (auto e = entities.find(n); e != entities.end() && !nested) o += e->second;  // never inside each other, which is how a tiny file explodes
      s = semi + 1;
    }
    return o;
  }
  static string local(const string& n) {
    size_t c = n.find(':');
    return c == string::npos ? n : n.substr(c + 1);
  }
  static bool white(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

  bool parse(const string& t) {
    const char *s = t.data(), *end = s + t.size();
    std::vector<int> open;
    int skip = 0;  // how deep inside something too deeply nested
    auto find = [&](const char* what) {
      const char* p = std::search(s, end, what, what + strlen(what));
      return p == end ? nullptr : p;
    };
    while (s < end) {
      const char* lt = (const char*)memchr(s, '<', end - s);
      if (!lt) lt = end;
      if (lt > s && !open.empty() && !skip && all[open.back()].tag == "style") all[open.back()].text += decode(s, lt);
      s = lt;
      if (s >= end) break;
      if (end - s >= 4 && !memcmp(s, "<!--", 4)) {
        const char* e = find("-->");
        if (!e) break;
        s = e + 3;
      } else if (end - s >= 9 && !memcmp(s, "<![CDATA[", 9)) {
        const char* e = find("]]>");
        if (!e) break;
        if (!open.empty() && !skip && all[open.back()].tag == "style") all[open.back()].text.append(s + 9, e);
        s = e + 3;
      } else if (s[1] == '?') {
        const char* e = find("?>");
        if (!e) break;
        s = e + 2;
      } else if (s[1] == '!') {  // DOCTYPE, maybe with entities between [ and ]
        int square = 0;
        for (s += 2; s < end; s++) {
          if (*s == '"' || *s == '\'') {
            const char* q = (const char*)memchr(s + 1, *s, end - s - 1);
            if (!q) return true;
            s = q;
          } else if (*s == '[') square++;
          else if (*s == ']') square--;
          else if (*s == '<' && end - s > 9 && !memcmp(s, "<!ENTITY", 8)) {
            const char* p = s + 8;
            while (p < end && white(*p)) p++;
            const char* n = p;
            while (p < end && !white(*p)) p++;
            string name(n, p);
            while (p < end && white(*p)) p++;
            if (p < end && (*p == '"' || *p == '\''))
              if (const char* q = (const char*)memchr(p + 1, *p, end - p - 1)) {
                if (entities.size() < 200 && q - p < 1000) entities[name] = decode(p + 1, q, true);
                s = q;
              }
          } else if (*s == '>' && square <= 0) {
            s++;
            break;
          }
        }
      } else if (s[1] == '/') {
        const char* e = (const char*)memchr(s, '>', end - s);
        if (!e) break;
        if (skip) skip--;
        else if (!open.empty()) open.pop_back();
        s = e + 1;
      } else {
        const char* p = s + 1;
        const char* n = p;
        while (p < end && !white(*p) && *p != '>' && *p != '/') p++;
        Element el;
        el.tag = local(string(n, p));
        bool closed = false;
        while (p < end && *p != '>') {
          if (white(*p)) {
            p++;
            continue;
          }
          if (*p == '/') {
            closed = true, p++;
            continue;
          }
          closed = false;
          n = p;
          while (p < end && !white(*p) && *p != '=' && *p != '>' && *p != '/') p++;
          string name(n, p);
          while (p < end && white(*p)) p++;
          if (p >= end || *p != '=') {
            if (p == n) p++;
            continue;
          }
          p++;
          while (p < end && white(*p)) p++;
          if (p >= end) break;
          if (*p != '"' && *p != '\'') {  // broken, but the rest may still be fine
            while (p < end && !white(*p) && *p != '>') p++;
            continue;
          }
          const char* q = (const char*)memchr(p + 1, *p, end - p - 1);
          if (!q) return true;
          if (name.compare(0, 5, "xmlns")) el.attrs.push_back({name == "xlink:href" ? "href" : name, decode(p + 1, q)});
          p = q + 1;
        }
        s = p < end ? p + 1 : end;
        if (skip || (int)open.size() >= kDepth) {
          if (!closed) skip++;
          continue;
        }
        if ((int)all.size() >= kElements) return error = "This SVG has too many parts to read.", false;
        el.parent = open.empty() ? -1 : open.back();
        if (el.parent < 0 && !all.empty()) continue;  // a second root
        all.push_back(std::move(el));
        const int id = (int)all.size() - 1;
        if (all[id].parent >= 0) all[all[id].parent].kids.push_back(id);
        if (!closed) open.push_back(id);
      }
    }
    return true;
  }
};

// --- text helpers ------------------------------------------------------------
string trimmed(const string& s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == string::npos ? "" : s.substr(a, b - a + 1);
}
string lower(string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}
std::vector<string> split(const string& s, const char* at) {
  std::vector<string> o;
  size_t i = 0;
  while (i < s.size()) {
    size_t a = s.find_first_not_of(at, i);
    if (a == string::npos) break;
    size_t b = s.find_first_of(at, a);
    o.push_back(s.substr(a, b == string::npos ? b : b - a));
    i = b == string::npos ? s.size() : b;
  }
  return o;
}
std::vector<float> numbers(const string& s, size_t most = 1000000) {
  std::vector<float> o;
  const char* p = s.c_str();
  while (*p && o.size() < most) {
    if (!strchr("+-.0123456789", *p)) {
      p++;
      continue;
    }
    char* e;
    float v = strtof(p, &e);
    if (e == p) {
      p++;
      continue;
    }
    o.push_back(std::isfinite(v) ? v : 0);
    p = e;
  }
  return o;
}
// "url(#a) red" -> "a"
string urlOf(const string& v) {
  size_t a = v.find("url("), b = v.find(')');
  if (a == string::npos || b == string::npos || b < a) return "";
  string u = v.substr(a + 4, b - a - 4);
  std::erase_if(u, [](char c) { return c == '"' || c == '\'' || c == ' '; });
  return !u.empty() && u[0] == '#' ? u.substr(1) : "";
}

bool parseColor(const string& text, Color& c) {
  static const std::unordered_map<string, unsigned> names{
      {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff}, {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc},
      {"bisque", 0xffe4c4}, {"black", 0}, {"blanchedalmond", 0xffebcd}, {"blue", 0x0000ff}, {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a},
      {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00}, {"chocolate", 0xd2691e}, {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed},
      {"cornsilk", 0xfff8dc}, {"crimson", 0xdc143c}, {"cyan", 0x00ffff}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
      {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkgrey", 0xa9a9a9}, {"darkkhaki", 0xbdb76b}, {"darkmagenta", 0x8b008b}, {"darkolivegreen", 0x556b2f},
      {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc}, {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f}, {"darkslateblue", 0x483d8b},
      {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f}, {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493}, {"deepskyblue", 0x00bfff},
      {"dimgray", 0x696969}, {"dimgrey", 0x696969}, {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0}, {"forestgreen", 0x228b22},
      {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc}, {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520}, {"gray", 0x808080}, {"grey", 0x808080},
      {"green", 0x008000}, {"greenyellow", 0xadff2f}, {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4}, {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0},
      {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5}, {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6},
      {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff}, {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3}, {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3},
      {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa}, {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
      {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0}, {"lime", 0x00ff00}, {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6}, {"magenta", 0xff00ff}, {"maroon", 0x800000},
      {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd}, {"mediumorchid", 0xba55d3}, {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371},
      {"mediumslateblue", 0x7b68ee}, {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc}, {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970},
      {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead}, {"navy", 0x000080}, {"oldlace", 0xfdf5e6}, {"olive", 0x808000},
      {"olivedrab", 0x6b8e23}, {"orange", 0xffa500}, {"orangered", 0xff4500}, {"orchid", 0xda70d6}, {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98},
      {"paleturquoise", 0xafeeee}, {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9}, {"peru", 0xcd853f}, {"pink", 0xffc0cb}, {"plum", 0xdda0dd},
      {"powderblue", 0xb0e0e6}, {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000}, {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1},
      {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072}, {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57}, {"seashell", 0xfff5ee}, {"sienna", 0xa0522d}, {"silver", 0xc0c0c0},
      {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd}, {"slategray", 0x708090}, {"slategrey", 0x708090}, {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4},
      {"tan", 0xd2b48c}, {"teal", 0x008080}, {"thistle", 0xd8bfd8}, {"tomato", 0xff6347}, {"turquoise", 0x40e0d0}, {"violet", 0xee82ee}, {"wheat", 0xf5deb3},
      {"white", 0xffffff}, {"whitesmoke", 0xf5f5f5}, {"yellow", 0xffff00}, {"yellowgreen", 0x9acd32}};
  string s = lower(trimmed(text));
  auto rgb = [](unsigned v) { return Color{(v >> 16 & 255) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f, 1}; };
  if (s.empty()) return false;
  if (s[0] == '#') {
    string h;
    for (size_t i = 1; i < s.size() && isxdigit((unsigned char)s[i]); i++) h += s[i];
    if (h.size() == 3 || h.size() == 4) {
      string d;
      for (char k : h) d += k, d += k;
      h = d;
    }
    if (h.size() != 6 && h.size() != 8) return false;
    c = rgb((unsigned)strtoul(h.substr(0, 6).c_str(), nullptr, 16));
    if (h.size() == 8) c.a = strtoul(h.substr(6).c_str(), nullptr, 16) / 255.f;
    return true;
  }
  if (s.compare(0, 3, "rgb") == 0 || s.compare(0, 3, "hsl") == 0) {
    size_t a = s.find('('), b = s.find(')');
    if (a == string::npos) return false;
    auto part = split(s.substr(a + 1, b == string::npos ? b : b - a - 1), " ,/\t");
    if (part.size() < 3) return false;
    float v[4] = {0, 0, 0, 1};
    for (size_t i = 0; i < std::min<size_t>(4, part.size()); i++) {
      v[i] = strtof(part[i].c_str(), nullptr);
      if (!std::isfinite(v[i])) v[i] = 0;
      if (part[i].back() == '%') v[i] *= i < 3 && s[0] == 'r' ? 2.55f : 0.01f;
      else if (i == 1 || i == 2) v[i] *= s[0] == 'h' ? 0.01f : 1;
    }
    if (s[0] == 'r') c = {clamp01(v[0] / 255), clamp01(v[1] / 255), clamp01(v[2] / 255), clamp01(v[3])};
    else {
      const float S = clamp01(v[1]), L = clamp01(v[2]), V = L + S * std::min(L, 1 - L);
      c = hsv(v[0] / 360, V > 0 ? 2 * (1 - L / V) : 0, V, clamp01(v[3]));
    }
    return true;
  }
  auto n = names.find(s.substr(0, s.find_first_of(" \t")));  // "red icc-color(...)"
  if (n == names.end()) return false;
  c = rgb(n->second);
  return true;
}

Mat parseTransform(const string& s) {
  Mat m;
  for (size_t i = 0; (i = s.find('(', i)) != string::npos;) {
    size_t a = i;
    while (a > 0 && (isalpha((unsigned char)s[a - 1]) || s[a - 1] == ' ')) a--;
    string name = lower(trimmed(s.substr(a, i - a)));
    size_t e = s.find(')', i);
    if (e == string::npos) break;
    auto v = numbers(s.substr(i + 1, e - i - 1), 6);
    i = e;
    auto at = [&](size_t k, float d = 0) { return k < v.size() ? v[k] : d; };
    if (name == "matrix" && v.size() == 6) m = m * Mat{v[0], v[1], v[2], v[3], v[4], v[5]};
    else if (name == "translate" || name == "translatex") m = m * Mat::translate(at(0), at(1));
    else if (name == "translatey") m = m * Mat::translate(0, at(0));
    else if (name == "scale") m = m * Mat::scaling(at(0, 1), at(1, at(0, 1)));
    else if (name == "scalex") m = m * Mat::scaling(at(0, 1), 1);
    else if (name == "scaley") m = m * Mat::scaling(1, at(0, 1));
    else if (name == "rotate") m = m * Mat::translate(at(1), at(2)) * Mat::rotate(at(0) * kPi / 180) * Mat::translate(-at(1), -at(2));
    else if (name == "skewx") m = m * Mat{1, 0, std::tan(at(0) * kPi / 180), 1, 0, 0};
    else if (name == "skewy") m = m * Mat{1, std::tan(at(0) * kPi / 180), 0, 1, 0, 0};
  }
  return m;
}

// --- style sheets ---------------------------------------------------------------
struct Rule {
  struct Simple {
    string tag, id;
    std::vector<string> classes;
    bool child = false;  // directly inside the one before
  };
  std::vector<Simple> chain;
  int weight = 0;
  std::vector<std::pair<string, string>> set;
};
void declarations(const string& s, std::vector<std::pair<string, string>>& out) {
  size_t i = 0;
  while (i < s.size()) {
    size_t c = s.find(':', i), e = s.find(';', i);
    if (e == string::npos) e = s.size();
    if (c != string::npos && c < e) {
      string v = trimmed(s.substr(c + 1, e - c - 1));
      if (size_t b = v.find('!'); b != string::npos) v = trimmed(v.substr(0, b));
      out.push_back({lower(trimmed(s.substr(i, c - i))), v});
    }
    i = e + 1;
  }
}
std::vector<Rule> parseCss(string s) {
  for (size_t a; (a = s.find("/*")) != string::npos;) {
    size_t b = s.find("*/", a + 2);
    s.erase(a, b == string::npos ? b : b + 2 - a);
  }
  std::vector<Rule> out;
  size_t i = 0;
  while (i < s.size()) {
    size_t a = s.find('{', i);
    if (a == string::npos) break;
    string head = trimmed(s.substr(i, a - i));
    while (!head.empty() && head[0] == '@' && head.find(';') != string::npos) head = trimmed(head.substr(head.find(';') + 1));  // @import, @charset
    size_t e = a + 1;
    for (int depth = 1; e < s.size() && depth; e++) depth += s[e] == '{' ? 1 : s[e] == '}' ? -1 : 0;
    i = e;
    if (!head.empty() && head[0] == '@') continue;  // rules for paper or for phones
    Rule r;
    declarations(s.substr(a + 1, e - a - 2), r.set);
    for (auto& one : split(head, ",")) {
      Rule q = r;
      bool ok = true, child = false;
      string spaced;
      for (char c : one) c == '>' ? spaced += " > " : spaced += c;
      for (auto& w : split(spaced, " \t\r\n")) {
        if (w == ">") {
          child = true;
          continue;
        }
        Rule::Simple m;
        m.child = child, child = false;
        for (size_t k = 0; k < w.size() && ok;) {
          size_t n = w.find_first_of(".#:[+~", k + 1);
          string word = w.substr(k, n == string::npos ? n : n - k);
          if (word[0] == '.') m.classes.push_back(word.substr(1)), q.weight += 100;
          else if (word[0] == '#') m.id = word.substr(1), q.weight += 10000;
          else if (strchr(":[+~", word[0])) ok = false;
          else if (word != "*") m.tag = word, q.weight++;
          k = n == string::npos ? w.size() : n;
        }
        q.chain.push_back(m);
      }
      if (ok && !q.chain.empty() && q.chain.size() < 12 && out.size() < 20000) out.push_back(std::move(q));
    }
  }
  std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.weight < b.weight; });
  return out;
}

// --- the drawing ------------------------------------------------------------------
struct Look {  // what children inherit
  string fill, stroke;  // as written; empty fill means nobody chose one
  float fillOpacity = 1, strokeOpacity = 1, width = 1, miter = 4, dashOffset = 0, font = 16;
  int cap = 0, join = 0;
  std::vector<float> dash;
  bool evenOdd = false, clipEvenOdd = false, visible = true;
  Color color{0, 0, 0, 1};
  bool hasColor = false;
  // not inherited by the rules, but carried down because groups are flattened
  float opacity = 1;
  Blend blend = Blend::Normal;
  std::shared_ptr<const Path> clip;
  float w = 100, h = 100;  // of the viewport, for percentages
};

class Reader {
 public:
  explicit Reader(Xml& x) : x_(x) {
    string css;
    for (int i = 0; i < (int)x.all.size(); i++) {
      if (auto* id = x.all[i].attr("id")) ids_.emplace(*id, i);
      if (x.all[i].tag == "style") css += x.all[i].text + "\n";
    }
    rules_ = parseCss(css);
  }
  ImportResult run() {
    Look l;
    const Element& root = x_.all[0];
    auto box = root.attr("viewBox") ? numbers(*root.attr("viewBox"), 4) : std::vector<float>{};
    if (box.size() == 4 && box[2] > 0 && box[3] > 0) l.w = box[2], l.h = box[3];
    else l.w = measure(root.attr("width"), l, 'x', 300), l.h = measure(root.attr("height"), l, 'y', 150);
    findParts();
    Mat m;
    string pa = root.attr("preserveAspectRatio") ? *root.attr("preserveAspectRatio") : "";
    visit(0, m, l, 0);
    return b_.finish("There is nothing in this SVG that PulsePath can draw.");
  }

 private:
  Xml& x_;
  ArtBuilder b_;
  std::unordered_map<string, int> ids_;
  std::vector<Rule> rules_;
  std::unordered_set<int> partRoots_;
  std::unordered_set<int> using_;  // what is being copied right now, so nothing contains itself
  int visited_ = 0;

  static bool draws(const Element& e) {
    static const std::unordered_set<string> t{"g", "a", "svg", "switch", "use", "path", "rect", "circle", "ellipse", "line", "polyline", "polygon", "text", "image"};
    return t.count(e.tag) > 0;
  }
  // Parts are the first level that has more than one thing in it, so a file wrapped in one group still splits.
  void findParts() {
    int at = 0;
    for (;;) {
      std::vector<int> k;
      for (int i : x_.all[at].kids)
        if (draws(x_.all[i])) k.push_back(i);
      if (k.size() == 1 && (x_.all[k[0]].tag == "g" || x_.all[k[0]].tag == "switch" || x_.all[k[0]].tag == "svg")) at = k[0];
      else return partRoots_.insert(k.begin(), k.end()), void();
    }
  }
  static string nameOf(const Element& e) {
    for (const char* a : {"inkscape:label", "data-name", "id"})
      if (auto* s = e.attr(a); s && !s->empty()) {
        string o;  // Illustrator writes a space as _x20_
        for (size_t i = 0; i < s->size(); i++) {
          if (i + 5 < s->size() && (*s)[i] == '_' && (*s)[i + 1] == 'x' && (*s)[i + 4] == '_' && isxdigit((unsigned char)(*s)[i + 2]) && isxdigit((unsigned char)(*s)[i + 3]))
            o += (char)strtol(s->substr(i + 2, 2).c_str(), nullptr, 16), i += 4;
          else o += (*s)[i];
        }
        return o;
      }
    return e.tag == "g" ? "group" : e.tag;
  }

  float measure(const string& s, const Look& l, char along, float fallback = 0) const {
    char* end;
    float v = strtof(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return fallback;
    string u = lower(trimmed(end));
    if (u == "%") return v / 100 * (along == 'x' ? l.w : along == 'y' ? l.h : std::sqrt((l.w * l.w + l.h * l.h) / 2));
    static const std::pair<const char*, float> units[] = {{"mm", 96 / 25.4f}, {"cm", 96 / 2.54f}, {"in", 96}, {"pt", 96 / 72.f}, {"pc", 16}, {"q", 96 / 101.6f}, {"rem", 16}};
    for (auto& [n, k] : units)
      if (u == n) return v * k;
    if (u == "em") return v * l.font;
    if (u == "ex") return v * l.font / 2;
    return v;
  }
  float measure(const string* s, const Look& l, char along, float fallback = 0) const { return s ? measure(*s, l, along, fallback) : fallback; }

  bool matches(const Rule& r, int at) const {
    auto one = [&](const Rule::Simple& m, const Element& e) {
      if (!m.tag.empty() && m.tag != e.tag) return false;
      if (!m.id.empty() && (!e.attr("id") || *e.attr("id") != m.id)) return false;
      if (m.classes.empty()) return true;
      auto* c = e.attr("class");
      if (!c) return false;
      auto has = split(*c, " \t\r\n");
      for (auto& k : m.classes)
        if (std::find(has.begin(), has.end(), k) == has.end()) return false;
      return true;
    };
    int i = (int)r.chain.size() - 1;
    if (!one(r.chain[i], x_.all[at])) return false;
    while (i > 0) {
      const bool direct = r.chain[i].child;
      i--;
      do at = x_.all[at].parent;
      while (at >= 0 && !direct && !one(r.chain[i], x_.all[at]));
      if (at < 0 || !one(r.chain[i], x_.all[at])) return false;
    }
    return true;
  }
  std::vector<std::pair<string, string>> properties(int i) const {
    std::vector<std::pair<string, string>> p;
    const Element& e = x_.all[i];
    for (auto& a : e.attrs) p.push_back({a.first, trimmed(a.second)});
    for (auto& r : rules_)
      if (matches(r, i)) p.insert(p.end(), r.set.begin(), r.set.end());
    if (auto* s = e.attr("style")) declarations(*s, p);
    return p;
  }

  struct Own {
    float opacity = 1;
    bool shown = true;
    string clip, mask, filter, transform;
  };
  void apply(const std::vector<std::pair<string, string>>& props, Look& l, Own& o) {
    for (auto& [k, v] : props)
      if (k == "font-size") l.font = measure(v, l, 'y', l.font);
      else if (k == "color" && v != "inherit" && parseColor(v, l.color)) l.hasColor = true;
    for (auto& [k, v] : props) {
      if (v == "inherit" || v.empty()) continue;
      auto share = [&] { return clamp01(strtof(v.c_str(), nullptr) * (v.back() == '%' ? 0.01f : 1)); };
      if (k == "fill") l.fill = v;
      else if (k == "stroke") l.stroke = v;
      else if (k == "fill-opacity") l.fillOpacity = share();
      else if (k == "stroke-opacity") l.strokeOpacity = share();
      else if (k == "stroke-width") l.width = std::max(0.f, measure(v, l, 'd', 1));
      else if (k == "stroke-miterlimit") l.miter = std::max(1.f, strtof(v.c_str(), nullptr));
      else if (k == "stroke-linecap") l.cap = v == "round" ? 1 : v == "square" ? 2 : 0;
      else if (k == "stroke-linejoin") l.join = v == "round" ? 1 : v == "bevel" ? 2 : 0;
      else if (k == "stroke-dashoffset") l.dashOffset = measure(v, l, 'd');
      else if (k == "stroke-dasharray") {
        l.dash.clear();
        if (v != "none")
          for (auto& d : split(v, " ,\t"))
            if (l.dash.size() < 100) l.dash.push_back(measure(d, l, 'd'));
      } else if (k == "fill-rule") l.evenOdd = v == "evenodd";
      else if (k == "clip-rule") l.clipEvenOdd = v == "evenodd";
      else if (k == "visibility") l.visible = v == "visible";
      else if (k == "display") o.shown = v != "none";
      else if (k == "opacity") o.opacity = share();
      else if (k == "clip-path") o.clip = v;
      else if (k == "mask") o.mask = v == "none" ? "" : v;
      else if (k == "filter") o.filter = v == "none" ? "" : v;
      else if (k == "transform") o.transform = v;
      else if (k == "mix-blend-mode") {
        static const std::pair<const char*, Blend> modes[] = {{"normal", Blend::Normal}, {"screen", Blend::Screen}, {"multiply", Blend::Multiply}, {"overlay", Blend::Overlay},
          {"difference", Blend::Difference}, {"exclusion", Blend::Exclusion}, {"color-dodge", Blend::ColorDodge}, {"plus-lighter", Blend::Add}};
        auto m = std::find_if(std::begin(modes), std::end(modes), [&](auto& q) { return v == q.first; });
        if (m != std::end(modes)) l.blend = m->second;
        else b_.leave("the \"" + v.substr(0, 30) + "\" blend");
      } else if ((k == "marker-start" || k == "marker-end" || k == "marker-mid" || k == "marker") && v != "none") b_.leave("an arrowhead", "arrowheads");
    }
  }

  // The outline of a basic shape in its own units.
  bool outline(const Element& e, const Look& l, Path& p) const {
    auto at = [&](const char* n, char along, float d = 0) { return measure(e.attr(n), l, along, d); };
    if (e.tag == "path") {
      string css;
      const string* d = e.attr("d");
      if (d) p = parsePathData(*d, ImportLimits::kPoints);
    } else if (e.tag == "rect") {
      float w = at("width", 'x'), h = at("height", 'y'), rx = at("rx", 'x', -1), ry = at("ry", 'y', -1);
      if (!(w > 0 && h > 0)) return true;
      if (rx < 0) rx = ry;
      if (ry < 0) ry = rx;
      rx = std::clamp(rx, 0.f, w / 2), ry = std::clamp(ry, 0.f, h / 2);
      const Vec2 o{at("x", 'x'), at("y", 'y')};
      if (rx > 0 && ry > 0) {  // drawn with round corners, then squeezed
        p = makeRect({w / 2, h / 2 * rx / ry}, w, h * rx / ry, rx);
        transform(p, Mat::translate(o.x, o.y) * Mat::scaling(1, ry / rx));
      } else p = makeRect(o + Vec2{w / 2, h / 2}, w, h, 0);
    } else if (e.tag == "circle") {
      float r = at("r", 'd');
      if (r > 0) p = makeEllipse({at("cx", 'x'), at("cy", 'y')}, r * 2, r * 2);
    } else if (e.tag == "ellipse") {
      float rx = at("rx", 'x', -1), ry = at("ry", 'y', -1);
      if (rx < 0) rx = ry;
      if (ry < 0) ry = rx;
      if (rx > 0 && ry > 0) p = makeEllipse({at("cx", 'x'), at("cy", 'y')}, rx * 2, ry * 2);
    } else if (e.tag == "line") {
      Contour c;
      c.pts = {{{at("x1", 'x'), at("y1", 'y')}, {}, {}}, {{at("x2", 'x'), at("y2", 'y')}, {}, {}}};
      p = {c};
    } else if (e.tag == "polyline" || e.tag == "polygon") {
      Contour c;
      auto v = e.attr("points") ? numbers(*e.attr("points"), ImportLimits::kPoints) : std::vector<float>{};
      for (size_t i = 0; i + 1 < v.size(); i += 2) c.pts.push_back({{v[i], v[i + 1]}, {}, {}});
      c.closed = e.tag == "polygon";
      if (c.pts.size() > 1) p = {c};
    } else return false;
    return true;
  }

  const Element* byUrl(const string& v) const {
    auto i = ids_.find(urlOf(v));
    return i == ids_.end() ? nullptr : &x_.all[i->second];
  }

  Paint paint(const string& written, const Look& l, float opacity, const Rect& box, const Mat& m, bool stroke) {
    Paint p;
    string v = written;
    if (string u = v; u.find("url(") == 0) {
      const Element* e = byUrl(v);
      string rest = v.find(')') == string::npos ? "" : trimmed(v.substr(v.find(')') + 1));
      if (e && (e->tag == "linearGradient" || e->tag == "radialGradient")) return gradient(*e, l, opacity, box, m);
      if (e && e->tag == "pattern") b_.leave("a pattern", "patterns"), rest = rest.empty() || rest == "none" ? "#808080" : rest;
      v = rest.empty() ? "none" : rest;
    }
    if (lower(v) == "none" || lower(v) == "transparent") return p;
    Color c{0, 0, 0, 1};
    if (lower(v) == "currentcolor") c = l.hasColor ? l.color : stroke ? Color{0.9f, 0.9f, 0.92f, 1} : l.color;
    else if (!parseColor(v, c)) {
      if (v.find("context-") == 0) return p;
      b_.leave("a color it doesn't know", "colors it doesn't know");
      c = {0.5f, 0.5f, 0.5f, 1};
    }
    c.a *= opacity;
    p.kind = Paint::Solid, p.a = p.b = c;
    return p;
  }

  Paint gradient(const Element& first, const Look& l, float opacity, const Rect& box, const Mat& m) {
    // Settings and colors that are missing come from the one it refers to.
    std::vector<const Element*> chain{&first};
    for (int i = 0; i < 20; i++) {
      auto* h = chain.back()->attr("href");
      auto n = h && h->size() > 1 ? ids_.find(h->substr(1)) : ids_.end();
      if (n == ids_.end()) break;
      const Element* e = &x_.all[n->second];
      if (std::find(chain.begin(), chain.end(), e) != chain.end()) break;
      chain.push_back(e);
    }
    auto find = [&](const char* name) -> const string* {
      for (auto* e : chain)
        if (auto* s = e->attr(name)) return s;
      return nullptr;
    };
    auto stops = std::make_shared<Stops>();
    for (auto* e : chain) {
      for (int k : e->kids) {
        if (x_.all[k].tag != "stop" || stops->list.size() >= 200) continue;
        Color c{0, 0, 0, 1};
        float at = 0, a = 1;
        string color = "black";
        for (auto& [n, v] : properties(k)) {
          if (n == "offset") at = strtof(v.c_str(), nullptr) * (!v.empty() && v.back() == '%' ? 0.01f : 1);
          else if (n == "stop-color") color = v;
          else if (n == "stop-opacity") a = clamp01(strtof(v.c_str(), nullptr));
        }
        if (lower(color) == "currentcolor") c = l.color;
        else parseColor(color, c);
        c.a *= a * opacity;
        at = std::isfinite(at) ? clamp01(at) : 0;
        if (!stops->list.empty()) at = std::max(at, stops->list.back().at);
        stops->list.push_back({at, c});
      }
      if (!stops->list.empty()) break;
    }
    Paint p;
    if (stops->list.empty()) return p;
    p.kind = Paint::Solid, p.a = p.b = stops->list.back().color;
    if (stops->list.size() == 1) return p;
    const bool byBox = !find("gradientUnits") || *find("gradientUnits") != "userSpaceOnUse";
    if (byBox && (box.size().x < 1e-6f || box.size().y < 1e-6f)) return p;
    Look units = l;
    if (byBox) units.w = units.h = 1;
    auto num = [&](const char* n, char along, float d) {
      auto* s = find(n);
      return s ? measure(*s, units, along, d) : byBox ? d : d * (along == 'x' ? l.w : along == 'y' ? l.h : std::sqrt((l.w * l.w + l.h * l.h) / 2));
    };
    Mat place = m;
    if (byBox) place = place * Mat::translate(box.min.x, box.min.y) * Mat::scaling(box.size().x, box.size().y);
    if (auto* t = find("gradientTransform")) place = place * parseTransform(*t);
    if (auto* s = find("spreadMethod"); s && *s != "pad") b_.note("Repeating gradients show once.");
    p.a = stops->list.front().color;
    if (first.tag == "linearGradient") {
      const Vec2 a{num("x1", 'x', 0), num("y1", 'y', 0)}, b{num("x2", 'x', 1), num("y2", 'y', 0)}, d = b - a;
      if (length(d) < 1e-9f) return p.a = p.b, p;
      p.kind = Paint::Linear, p.place = place * Mat{d.x, d.y, -d.y, d.x, a.x, a.y};
    } else {
      const float r = num("r", 'd', 0.5f), cx = num("cx", 'x', 0.5f), cy = num("cy", 'y', 0.5f);
      if (!(r > 1e-9f)) return p.a = p.b, p;
      if (Vec2 f{num("fx", 'x', byBox ? cx : cx / l.w) - cx, num("fy", 'y', byBox ? cy : cy / l.h) - cy}; length(f) > r * 0.05f) b_.note("Off-center round gradients are centered.");
      p.kind = Paint::Radial, p.place = place * Mat{r, 0, 0, r, cx, cy};
    }
    p.stops = stops;
    return p;
  }

  // The area a clipPath lets through, on the page.
  Path clipArea(const Element& c, const Look& outer, const Rect& box, const Mat& m, int depth) {
    Mat at = m;
    if (auto* u = c.attr("clipPathUnits"); u && *u == "objectBoundingBox") at = at * Mat::translate(box.min.x, box.min.y) * Mat::scaling(box.size().x, box.size().y);
    if (auto* t = c.attr("transform")) at = at * parseTransform(*t);
    Path all;
    int n = 0;
    auto take = [&](auto& self, int i, Mat k, Look l, int d) -> void {
      if (d > 20 || ++visited_ > kElements) return;
      const Element& e = x_.all[i];
      Own o;
      apply(properties(i), l, o);
      if (!o.shown || !l.visible) return;
      k = k * parseTransform(o.transform);
      if (e.tag == "use") {
        k = k * Mat::translate(measure(e.attr("x"), l, 'x'), measure(e.attr("y"), l, 'y'));
        auto* h = e.attr("href");
        if (auto t = h && h->size() > 1 ? ids_.find(h->substr(1)) : ids_.end(); t != ids_.end()) self(self, t->second, k, l, d + 1);
        return;
      }
      Path p;
      if (e.tag == "text") return b_.leave("text (turn it into outlines first)");
      if (!outline(e, l, p) || p.empty()) return;
      transform(p, k);
      if (l.clipEvenOdd)
        p = b_.evenOdd(p);
      all = n++ ? b_.combine(all, p, BoolOp::Union) : p;
    };
    for (int i : c.kids) take(take, i, at, outer, depth);
    return all;
  }

  // A mask of plain white and black shapes, which many programs write, is the same as clipping.
  bool maskArea(int mask, const Rect& box, const Mat& m, const Look& outer, Path& all) {
    Mat at = m;
    if (auto* u = x_.all[mask].attr("maskContentUnits"); u && *u == "objectBoundingBox") at = at * Mat::translate(box.min.x, box.min.y) * Mat::scaling(box.size().x, box.size().y);
    auto take = [&](auto& self, int i, Mat k, Look l, int d) -> bool {
      if (d > 20 || ++visited_ > kElements) return false;
      const Element& e = x_.all[i];
      Own o;
      const auto props = properties(i);
      if (i == mask)
        for (auto& [n, v] : props)
          if (n == "mask-type" && v == "alpha") alphaMask_ = true;
      apply(props, l, o);
      if (!o.shown || !l.visible) return true;
      if (o.opacity < 0.99f || (!o.clip.empty() && o.clip != "none") || !o.mask.empty() || !o.filter.empty()) return false;
      if (i != mask) k = k * parseTransform(o.transform);
      if (i == mask || e.tag == "g") {
        for (int c : e.kids)
          if (draws(x_.all[c]) && !self(self, c, k, l, d + 1)) return false;
        return true;
      }
      if (e.tag == "use" && e.attr("href") && e.attr("href")->size() > 1) {
        auto t = ids_.find(e.attr("href")->substr(1));
        k = k * Mat::translate(measure(e.attr("x"), l, 'x'), measure(e.attr("y"), l, 'y'));
        return t != ids_.end() && self(self, t->second, k, l, d + 1);
      }
      Path p;
      if (!outline(e, l, p)) return false;
      if (!l.stroke.empty() && lower(l.stroke) != "none" && l.width > 0) return false;
      Color c{0, 0, 0, 1};
      if (lower(l.fill) == "none" || p.empty()) return true;
      if (!l.fill.empty() && !parseColor(l.fill, c)) return false;
      const float light = (alphaMask_ ? 1 : 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b), a = c.a * l.fillOpacity;
      if (a < 0.02f) return true;
      if (a < 0.98f || (light > 0.02f && light < 0.98f)) return false;
      transform(p, k);
      if (l.evenOdd)
        p = b_.evenOdd(p);
      if (light > 0.5f) all = all.empty() ? p : b_.combine(all, p, BoolOp::Union);
      else if (!all.empty()) all = b_.combine(all, p, BoolOp::Subtract);
      return true;
    };
    alphaMask_ = false;
    return take(take, mask, at, Look{.w = outer.w, .h = outer.h}, 0);
  }
  bool alphaMask_ = false;

  void visit(int i, Mat m, Look l, int depth) {
    const Element& e = x_.all[i];
    if (b_.full() || depth > kDepth * 2 || ++visited_ > kElements) return;
    if (e.tag == "symbol" && depth == 0) return;
    Own o;
    apply(properties(i), l, o);
    if (!o.shown) return;
    if (partRoots_.count(i) && using_.empty()) b_.part(nameOf(e));
    if (i) m = m * parseTransform(o.transform);
    l.opacity *= o.opacity;

    Path shape;
    const bool isShape = outline(e, l, shape);
    if (isShape && shape.empty()) return;
    if (!o.clip.empty() && o.clip != "none") {
      const Element* c = byUrl(o.clip);
      if (c && c->tag == "clipPath") {
        const int at = (int)(c - x_.all.data());
        if (using_.insert(at).second) {
          Path area = clipArea(*c, Look{.w = l.w, .h = l.h}, isShape ? bounds(shape) : Rect{{0, 0}, {l.w, l.h}}, m, 0);
          if (auto* again = c->attr("clip-path"))
            if (const Element* q = byUrl(*again); q && q->tag == "clipPath" && q != c) area = *b_.intersect(std::make_shared<const Path>(area), clipArea(*q, Look{.w = l.w, .h = l.h}, Rect{{0, 0}, {l.w, l.h}}, m, 0));
          l.clip = b_.intersect(l.clip, std::move(area));
          using_.erase(at);
        }
      }
    }
    if (!o.mask.empty()) {
      const Element* c = byUrl(o.mask);
      const int at = c ? (int)(c - x_.all.data()) : -1;
      Path area;
      if (c && c->tag == "mask" && using_.insert(at).second) {
        const bool simple = maskArea(at, isShape ? bounds(shape) : Rect{{0, 0}, {l.w, l.h}}, m, l, area);
        using_.erase(at);
        if (simple) l.clip = b_.intersect(l.clip, std::move(area));
        else b_.leave("a soft mask", "soft masks");
      } else if (c) b_.leave("a soft mask", "soft masks");
    }
    if (!o.filter.empty()) b_.leave("a filter effect", "filter effects");

    if (isShape) {
      if (!l.visible) return;
      ArtBuilder::Draw d;
      const Rect box = bounds(shape);
      if (e.tag != "line") {
        d.bare = l.fill.empty() && !l.hasColor;
        d.fill = paint(l.fill.empty() ? "black" : l.fill, l, l.fillOpacity, box, m, false);
      }
      if (!l.stroke.empty()) d.stroke = paint(l.stroke, l, l.strokeOpacity, box, m, true);
      d.path = std::move(shape), d.place = m;
      d.evenOdd = l.evenOdd, d.width = l.width, d.miter = l.miter, d.cap = l.cap, d.join = l.join;
      d.dash = l.dash, d.dashOffset = l.dashOffset, d.opacity = l.opacity, d.blend = l.blend, d.clip = l.clip;
      return b_.add(d);
    }
    if (e.tag == "use") {
      auto* h = e.attr("href");
      if (!h || h->size() < 2) return;
      if ((*h)[0] != '#') return b_.leave("a part kept in another file", "parts kept in other files");
      auto t = ids_.find(h->substr(1));
      if (t == ids_.end() || !using_.insert(t->second).second) return;
      m = m * Mat::translate(measure(e.attr("x"), l, 'x'), measure(e.attr("y"), l, 'y'));
      const Element& q = x_.all[t->second];
      if (q.tag == "symbol" || q.tag == "svg") {
        Look in = l;
        Mat k = m * viewport(q, e, in);
        Own own;
        apply(properties(t->second), in, own);
        in.opacity *= own.opacity;
        for (int c : q.kids) visit(c, k, in, depth + 1);
      } else visit(t->second, m, l, depth + 1);
      using_.erase(t->second);
      return;
    }
    if (e.tag == "svg" && i) m = m * Mat::translate(measure(e.attr("x"), l, 'x'), measure(e.attr("y"), l, 'y')) * viewport(e, e, l);
    if (e.tag == "switch") {  // the first one meant for us; Illustrator puts its own data before it
      for (int c : e.kids)
        if (const Element& q = x_.all[c]; draws(q) && !q.attr("requiredExtensions")) return visit(c, m, l, depth + 1);
      return;
    }
    if (e.tag == "text" || e.tag == "flowRoot") return b_.leave("text (turn it into outlines first)");
    if (e.tag == "image") return b_.leave("a picture", "pictures");
    if (e.tag == "foreignObject") return b_.leave("a piece of web page", "pieces of web page");
    if (e.tag == "g" || e.tag == "a" || e.tag == "svg")
      for (int c : e.kids) visit(c, m, l, depth + 1);
  }

  // Fits the viewBox of `box` into the size that `size` gives it.
  Mat viewport(const Element& box, const Element& size, Look& l) const {
    auto v = box.attr("viewBox") ? numbers(*box.attr("viewBox"), 4) : std::vector<float>{};
    auto side = [&](const char* n, char along) {
      const string* s = size.attr(n) ? size.attr(n) : box.attr(n);
      return s && *s != "auto" ? measure(*s, l, along, 0) : along == 'x' ? l.w : l.h;
    };
    const float w = side("width", 'x'), h = side("height", 'y');
    if (v.size() != 4 || !(v[2] > 0 && v[3] > 0) || !(w > 0 && h > 0)) return {};
    float sx = w / v[2], sy = h / v[3], dx = 0, dy = 0;
    const string how = box.attr("preserveAspectRatio") ? *box.attr("preserveAspectRatio") : "";
    if (how.find("none") == string::npos) {
      sx = sy = how.find("slice") != string::npos ? std::max(sx, sy) : std::min(sx, sy);
      const float fx = how.find("xMin") != string::npos ? 0 : how.find("xMax") != string::npos ? 1 : 0.5f;
      const float fy = how.find("YMin") != string::npos ? 0 : how.find("YMax") != string::npos ? 1 : 0.5f;
      dx = (w - v[2] * sx) * fx, dy = (h - v[3] * sy) * fy;
    }
    l.w = v[2], l.h = v[3];
    return Mat::translate(dx, dy) * Mat::scaling(sx, sy) * Mat::translate(-v[0], -v[1]);
  }
};
}  // namespace
}  // namespace pp

#include "core/skia_path.h"
namespace pp {

static string toUtf8(const string& s) {  // CorelDRAW can write UTF-16
  if (s.size() < 2) return s;
  const unsigned char a = s[0], b = s[1];
  const bool little = (a == 0xFF && b == 0xFE) || (a == '<' && b == 0), big = (a == 0xFE && b == 0xFF) || (a == 0 && b == '<');
  if (!little && !big) return s;
  string o;
  for (size_t i = a >= 0xFE ? 2 : 0; i + 1 < s.size(); i += 2) {
    unsigned c = little ? (unsigned char)s[i] | (unsigned char)s[i + 1] << 8 : (unsigned char)s[i] << 8 | (unsigned char)s[i + 1];
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) o += (char)(0xC0 | c >> 6), o += (char)(0x80 | (c & 63));
    else o += (char)(0xE0 | c >> 12), o += (char)(0x80 | (c >> 6 & 63)), o += (char)(0x80 | (c & 63));
  }
  return o;
}
ImportResult importSvg(const string& bytes) {
  ImportResult r;
  Xml x;
  if (!x.parse(toUtf8(bytes))) return r.error = x.error, r;
  if (x.all.empty() || x.all[0].tag != "svg") return r.error = "PulsePath cannot read a drawing in this file.", r;
  return Reader(x).run();
}

const char* const kImportExtensions[] = {"svg", "ai", "eps", "pdf", "cdr", "ps", nullptr};
ImportResult importFile(const string& name, const string& bytes) {
  ImportResult r;
  if (bytes.empty()) return r.error = "That file is empty or can't be read.", r;
  if (bytes.size() > ImportLimits::kBytes) return r.error = "That file is too large to import (over 50 MB).", r;
  if (bytes.size() > 18 && (unsigned char)bytes[0] == 0x1f && (unsigned char)bytes[1] == 0x8b) {  // packed, as in .svgz
    size_t at = 10;
    if (bytes[3] & 4) at += 2 + (unsigned char)bytes[10] + 256 * (unsigned char)bytes[11];
    for (int bit : {8, 16})
      if (bytes[3] & bit) at = std::min(bytes.size(), bytes.find('\0', std::min(at, bytes.size()))) + 1;
    if (bytes[3] & 2) at += 2;
    const string plain = at < bytes.size() ? inflate(bytes.substr(at), ImportLimits::kBytes, false) : "";
    if (plain.empty() || (unsigned char)plain[0] == 0x1f) return r.error = "That file is damaged and can't be unpacked.", r;
    return importFile(name, plain);
  }
  const string head = bytes.substr(0, 2000);
  const bool riff = head.compare(0, 4, "RIFF") == 0, zip = head.compare(0, 4, "PK\3\4") == 0;
  if (riff || zip || head.compare(0, 2, "WL") == 0) return r = importCdr(bytes), r.art.name = name, r;
  const size_t pdf = head.find("%PDF-"), ps = head.find("%!");
  r = pdf < 1024 ? importPdf(bytes) : head.compare(0, 4, "\xC5\xD0\xD3\xC6") == 0 || ps < (head.find('<') == string::npos ? 2000 : 30) ? importPs(bytes) : importSvg(bytes);
  r.art.name = name;
  return r;
}
}  // namespace pp
