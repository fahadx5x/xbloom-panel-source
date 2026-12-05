// A small pull reader for JSON (RFC 8259), enough to migrate Rev 3 files without a JSON library.
// Reads tokens from a buffer one at a time; never builds a document, so memory stays bounded.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace xbp::lib {

class JsonReader {
 public:
  enum class Tok : uint8_t { ObjBegin, ObjEnd, ArrBegin, ArrEnd, Key, String, Number, True, False, Null, End, Error };
  JsonReader(const char *p, size_t n) : p_(p), n_(n) {}

  Tok next();
  bool skip_value();               // skips the value that comes next (a whole object or array too)
  const std::string &str() const { return s_; }  // Key and String, decoded UTF-8
  double num() const { return num_; }
  bool failed() const { return err_; }
  size_t offset() const { return i_; }

 private:
  enum class Want : uint8_t { Value, ValueOrEnd, Key, KeyOrEnd, CommaOrEnd, Done };
  static constexpr int kMaxDepth = 16;
  void ws();
  Tok fail() { return err_ = true, Tok::Error; }
  Tok value();
  bool string();
  bool number();
  bool literal(const char *w);
  void after_value() { want_ = depth_ ? Want::CommaOrEnd : Want::Done; }

  const char *p_;
  size_t n_, i_ = 0;
  bool err_ = false;
  Want want_ = Want::Value;
  int depth_ = 0;
  char stack_[kMaxDepth] = {};  // '{' or '['
  std::string s_;
  double num_ = 0;
};

}  // namespace xbp::lib
