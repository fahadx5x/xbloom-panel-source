#include "xbp/json_reader.hpp"

#include <cstdlib>
#include <cstring>

#include "xbp/arabic_shape.hpp"

namespace xbp::lib {

void JsonReader::ws() {
  while (i_ < n_ && (p_[i_] == ' ' || p_[i_] == '\t' || p_[i_] == '\n' || p_[i_] == '\r')) ++i_;
}

bool JsonReader::literal(const char *w) {
  const size_t k = std::strlen(w);
  if (n_ - i_ < k || std::memcmp(p_ + i_, w, k) != 0) return false;
  i_ += k;
  return true;
}

static int hex4(const char *p) {
  int v = 0;
  for (int k = 0; k < 4; ++k) {
    const char c = p[k];
    v <<= 4;
    if (c >= '0' && c <= '9') v |= c - '0';
    else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
    else return -1;
  }
  return v;
}

bool JsonReader::string() {  // at the opening quote
  ++i_;
  s_.clear();
  char buf[4];
  while (i_ < n_) {
    const unsigned char c = (unsigned char)p_[i_++];
    if (c == '"') return true;
    if (c < 0x20) return false;
    if (c != '\\') {
      s_ += (char)c;
      continue;
    }
    if (i_ >= n_) return false;
    const char e = p_[i_++];
    switch (e) {
      case '"': s_ += '"'; break;
      case '\\': s_ += '\\'; break;
      case '/': s_ += '/'; break;
      case 'b': s_ += '\b'; break;
      case 'f': s_ += '\f'; break;
      case 'n': s_ += '\n'; break;
      case 'r': s_ += '\r'; break;
      case 't': s_ += '\t'; break;
      case 'u': {
        if (n_ - i_ < 4) return false;
        int u = hex4(p_ + i_);
        i_ += 4;
        if (u < 0) return false;
        uint32_t cp = (uint32_t)u;
        if (cp >= 0xD800 && cp <= 0xDBFF) {  // a surrogate pair
          if (n_ - i_ < 6 || p_[i_] != '\\' || p_[i_ + 1] != 'u') return false;
          const int lo = hex4(p_ + i_ + 2);
          if (lo < 0xDC00 || lo > 0xDFFF) return false;
          i_ += 6;
          cp = 0x10000 + ((cp - 0xD800) << 10) + ((uint32_t)lo - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
          return false;
        }
        s_.append(buf, xbp::text::utf8_put(cp, buf));
        break;
      }
      default: return false;
    }
  }
  return false;
}

bool JsonReader::number() {
  const size_t a = i_;
  if (i_ < n_ && p_[i_] == '-') ++i_;
  while (i_ < n_ && ((p_[i_] >= '0' && p_[i_] <= '9') || p_[i_] == '.' || p_[i_] == 'e' || p_[i_] == 'E' ||
                     p_[i_] == '+' || p_[i_] == '-'))
    ++i_;
  char b[40];
  const size_t k = i_ - a;
  if (k == 0 || k >= sizeof b) return false;
  std::memcpy(b, p_ + a, k);
  b[k] = 0;
  char *end = nullptr;
  num_ = std::strtod(b, &end);
  return end == b + k;
}

JsonReader::Tok JsonReader::value() {
  if (i_ >= n_) return fail();
  const char c = p_[i_];
  if (c == '{' || c == '[') {
    if (depth_ >= kMaxDepth) return fail();
    stack_[depth_++] = c;
    ++i_;
    want_ = c == '{' ? Want::KeyOrEnd : Want::ValueOrEnd;
    return c == '{' ? Tok::ObjBegin : Tok::ArrBegin;
  }
  Tok t;
  if (c == '"') {
    if (!string()) return fail();
    t = Tok::String;
  } else if (c == 't' && literal("true")) t = Tok::True;
  else if (c == 'f' && literal("false")) t = Tok::False;
  else if (c == 'n' && literal("null")) t = Tok::Null;
  else if ((c == '-' || (c >= '0' && c <= '9')) && number()) t = Tok::Number;
  else return fail();
  after_value();
  return t;
}

JsonReader::Tok JsonReader::next() {
  if (err_) return Tok::Error;
  ws();
  switch (want_) {
    case Want::Done:
      return i_ == n_ ? Tok::End : fail();
    case Want::Value:
      return value();
    case Want::ValueOrEnd:
    case Want::KeyOrEnd:
    case Want::CommaOrEnd: {
      if (i_ >= n_) return fail();
      const char close = stack_[depth_ - 1] == '{' ? '}' : ']';
      if (p_[i_] == close && want_ != Want::Key) {
        ++i_, --depth_;
        after_value();
        return close == '}' ? Tok::ObjEnd : Tok::ArrEnd;
      }
      if (want_ == Want::CommaOrEnd) {
        if (p_[i_] != ',') return fail();
        ++i_;
        want_ = close == '}' ? Want::Key : Want::Value;
        return next();
      }
      if (want_ == Want::ValueOrEnd) return value();
      [[fallthrough]];
    }
    case Want::Key: {
      if (i_ >= n_ || p_[i_] != '"' || !string()) return fail();
      ws();
      if (i_ >= n_ || p_[i_] != ':') return fail();
      ++i_;
      want_ = Want::Value;
      return Tok::Key;
    }
  }
  return fail();
}

bool JsonReader::skip_value() {
  int depth = 0;
  do {
    const Tok t = next();
    if (t == Tok::Error || t == Tok::End) return false;
    if (t == Tok::ObjBegin || t == Tok::ArrBegin) ++depth;
    else if (t == Tok::ObjEnd || t == Tok::ArrEnd) --depth;
    else if (t == Tok::Key && depth == 0) return false;  // a value was expected
  } while (depth > 0);
  return !err_;
}

}  // namespace xbp::lib
