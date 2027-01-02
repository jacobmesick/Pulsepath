// The few names libcdr takes from librevenge, written anew for PulsePath, so that library isn't needed.
#pragma once
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace librevenge {
class RVNGString {
 public:
  RVNGString() = default;
  RVNGString(const char* s) : s_(s ? s : "") {}
  const char* cstr() const { return s_.c_str(); }
  int len() const { return (int)s_.size(); }
  bool empty() const { return s_.empty(); }
  void clear() { s_.clear(); }
  void append(char c) { s_ += c; }
  void append(const char* s) { s_ += s; }
  void append(const RVNGString& s) { s_ += s.s_; }
  void sprintf(const char* format, ...) {
    char b[512];
    va_list a;
    va_start(a, format);
    vsnprintf(b, sizeof b, format, a);
    va_end(a);
    s_ = b;
  }
  bool operator==(const char* s) const { return s_ == s; }
  bool operator!=(const char* s) const { return s_ != s; }

 private:
  std::string s_;
};
class RVNGBinaryData {
 public:
  RVNGBinaryData() = default;
  RVNGBinaryData(const unsigned char* p, unsigned long n) : v_(p, p + n) {}
  void append(unsigned char c) { v_.push_back(c); }
  void append(const unsigned char* p, unsigned long n) { v_.insert(v_.end(), p, p + n); }
  void clear() { v_.clear(); }
  unsigned long size() const { return (unsigned long)v_.size(); }
  bool empty() const { return v_.empty(); }
  const unsigned char* getDataBuffer() const { return v_.data(); }

 private:
  std::vector<unsigned char> v_;
};
class RVNGProperty {
 public:
  double number = 0;
  RVNGString text;
  double getDouble() const { return number; }
  int getInt() const { return (int)number; }
  const RVNGString& getStr() const { return text; }
};
class RVNGPropertyList {
 public:
  void insert(const char* k, double v) { v_[k].number = v; }
  void insert(const char* k, int v) { v_[k].number = v; }
  void insert(const char* k, bool v) { v_[k].number = v; }
  void insert(const char* k, const char* v) { v_[k].text = v; }
  void insert(const char* k, const RVNGString& v) { v_[k].text = v; }
  const RVNGProperty* operator[](const char* k) const {
    auto it = v_.find(k);
    return it == v_.end() ? nullptr : &it->second;
  }
  void clear() { v_.clear(); }

 private:
  std::map<std::string, RVNGProperty> v_;
};
class RVNGPropertyListVector {
 public:
  void append(const RVNGPropertyList& p) { list.push_back(p); }
  std::vector<RVNGPropertyList> list;
  class Iter {
   public:
    explicit Iter(const RVNGPropertyListVector& v) : v_(v.list) {}
    void rewind() { at_ = -1; }
    bool next() { return ++at_ < (long)v_.size(); }
    const RVNGPropertyList& operator()() const { return v_[(size_t)at_]; }

   private:
    const std::vector<RVNGPropertyList>& v_;
    long at_ = -1;
  };
};
}  // namespace librevenge
