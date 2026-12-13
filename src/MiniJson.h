// Parser JSON minimo (somente leitura) para port.json do PortMaster. Tolerante: devolve null em erro.
#pragma once
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace rt {

struct Json {
  enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;

  const Json* get(const std::string& k) const {
    if (type != Obj) return nullptr;
    for (const auto& kv : o)
      if (kv.first == k) return &kv.second;
    return nullptr;
  }
  bool isStr() const { return type == Str; }
  bool isArr() const { return type == Arr; }
  // Lista de strings: aceita array de strings ou uma unica string.
  std::vector<std::string> strings() const {
    std::vector<std::string> r;
    if (type == Str) r.push_back(s);
    else if (type == Arr)
      for (const auto& e : a)
        if (e.type == Str) r.push_back(e.s);
    return r;
  }
};

class JsonParser {
 public:
  static bool parse(const std::string& text, Json& out) {
    JsonParser p(text);
    p.ws();
    if (!p.value(out, 0)) return false;
    p.ws();
    return true;
  }

 private:
  explicit JsonParser(const std::string& t) : t_(t) {}
  const std::string& t_;
  size_t i_ = 0;

  void ws() {
    while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\t' || t_[i_] == '\n' || t_[i_] == '\r')) ++i_;
    if (i_ + 2 < t_.size() && (unsigned char)t_[i_] == 0xEF && (unsigned char)t_[i_ + 1] == 0xBB && (unsigned char)t_[i_ + 2] == 0xBF) {
      i_ += 3;
      ws();
    }
  }
  static void putUtf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
  }
  bool hex4(unsigned& v) {
    if (i_ + 4 > t_.size()) return false;
    v = 0;
    for (int k = 0; k < 4; ++k) {
      char c = t_[i_++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
      else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
      else return false;
    }
    return true;
  }
  bool str(std::string& o) {
    if (i_ >= t_.size() || t_[i_] != '"') return false;
    ++i_;
    while (i_ < t_.size()) {
      char c = t_[i_++];
      if (c == '"') return true;
      if (c != '\\') { o += c; continue; }
      if (i_ >= t_.size()) return false;
      char e = t_[i_++];
      switch (e) {
        case 'n': o += '\n'; break;
        case 't': o += '\t'; break;
        case 'r': o += '\r'; break;
        case 'b': o += '\b'; break;
        case 'f': o += '\f'; break;
        case 'u': {
          unsigned cp;
          if (!hex4(cp)) return false;
          if (cp >= 0xD800 && cp < 0xDC00 && i_ + 1 < t_.size() && t_[i_] == '\\' && t_[i_ + 1] == 'u') {
            i_ += 2;
            unsigned lo;
            if (!hex4(lo)) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          }
          putUtf8(o, cp);
          break;
        }
        default: o += e; break;
      }
    }
    return false;
  }
  bool value(Json& v, int depth) {
    if (depth > 24 || i_ >= t_.size()) return false;
    char c = t_[i_];
    if (c == '{') {
      v.type = Json::Obj;
      ++i_;
      ws();
      if (i_ < t_.size() && t_[i_] == '}') { ++i_; return true; }
      for (;;) {
        ws();
        std::string k;
        if (!str(k)) return false;
        ws();
        if (i_ >= t_.size() || t_[i_++] != ':') return false;
        ws();
        Json x;
        if (!value(x, depth + 1)) return false;
        v.o.emplace_back(std::move(k), std::move(x));
        ws();
        if (i_ >= t_.size()) return false;
        char d = t_[i_++];
        if (d == '}') return true;
        if (d != ',') return false;
      }
    }
    if (c == '[') {
      v.type = Json::Arr;
      ++i_;
      ws();
      if (i_ < t_.size() && t_[i_] == ']') { ++i_; return true; }
      for (;;) {
        ws();
        Json x;
        if (!value(x, depth + 1)) return false;
        v.a.push_back(std::move(x));
        ws();
        if (i_ >= t_.size()) return false;
        char d = t_[i_++];
        if (d == ']') return true;
        if (d != ',') return false;
      }
    }
    if (c == '"') { v.type = Json::Str; return str(v.s); }
    if (t_.compare(i_, 4, "true") == 0) { v.type = Json::Bool; v.b = true; i_ += 4; return true; }
    if (t_.compare(i_, 5, "false") == 0) { v.type = Json::Bool; v.b = false; i_ += 5; return true; }
    if (t_.compare(i_, 4, "null") == 0) { v.type = Json::Null; i_ += 4; return true; }
    char* end = nullptr;
    double d = strtod(t_.c_str() + i_, &end);
    if (end == t_.c_str() + i_) return false;
    v.type = Json::Num;
    v.n = d;
    i_ = (size_t)(end - t_.c_str());
    return true;
  }
};

}  // namespace rt
