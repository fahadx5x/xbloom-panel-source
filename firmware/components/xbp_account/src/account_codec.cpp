// The account's JSON, read with the library's pull reader (no document is built) and written by hand.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "xbp/account.hpp"
#include "xbp/json_reader.hpp"

namespace xbp::acct {
namespace {
using lib::JsonReader;
using Tok = JsonReader::Tok;

// The value that comes next as a number (numbers may arrive as strings); objects and arrays are skipped.
bool skip_open(JsonReader &j, Tok t) {
  if (t != Tok::ObjBegin && t != Tok::ArrBegin) return t != Tok::Error && t != Tok::End;
  int depth = 1;
  while (depth) {
    const Tok u = j.next();
    if (u == Tok::ObjBegin || u == Tok::ArrBegin) ++depth;
    else if (u == Tok::ObjEnd || u == Tok::ArrEnd) --depth;
    else if (u == Tok::Error || u == Tok::End) return false;
  }
  return true;
}
bool num(JsonReader &j, double &out, double def) {
  const Tok t = j.next();
  out = def;
  if (t == Tok::Number) out = j.num();
  else if (t == Tok::String) {
    char *e = nullptr;
    const double v = strtod(j.str().c_str(), &e);
    if (e != j.str().c_str()) out = v;
  } else if (t == Tok::True) out = 1;
  else if (t == Tok::False) out = 0;
  return skip_open(j, t);
}
bool str(JsonReader &j, std::string &out) {
  const Tok t = j.next();
  out.clear();
  if (t == Tok::String) out = j.str();
  else if (t == Tok::Number) {
    char b[32];
    const double v = j.num();
    if (v == std::floor(v) && std::fabs(v) < 9e15) snprintf(b, sizeof b, "%lld", (long long)v);
    else snprintf(b, sizeof b, "%g", v);
    out = b;
  }
  return skip_open(j, t);
}
int fixed(double v, double scale, int lo, int hi) {
  const long long x = std::llround(v * scale);
  return (int)(x < lo ? lo : x > hi ? hi : x);
}
// Names: the app's mangled no-break space ("Ã‚ " or "Ã‚ ") becomes one space; ends trimmed (the app trims too).
std::string repair_name(const std::string &raw) {
  std::string s;
  for (size_t i = 0; i < raw.size(); ++i) {
    if ((unsigned char)raw[i] == 0xC3 && i + 1 < raw.size() && (unsigned char)raw[i + 1] == 0x82) {
      if (i + 2 < raw.size() && raw[i + 2] == ' ') {
        s += ' ', i += 2;
        continue;
      }
      if (i + 3 < raw.size() && (unsigned char)raw[i + 2] == 0xC2 && (unsigned char)raw[i + 3] == 0xA0) {
        s += ' ', i += 3;
        continue;
      }
    }
    s += raw[i];
  }
  size_t a = 0, b = s.size();
  while (a < b && s[a] == ' ') ++a;
  while (b > a && s[b - 1] == ' ') --b;
  return s.substr(a, b - a);
}
uint32_t parse_color(const std::string &s) {
  const char *p = s.c_str();
  if (*p == '#') ++p;
  return (uint32_t)strtoul(p, nullptr, 16) & 0xFFFFFF;
}
bool parse_pour(JsonReader &j, lib::Pour &o) {  // after its ObjBegin
  for (;;) {
    const Tok t = j.next();
    if (t == Tok::ObjEnd) return true;
    if (t != Tok::Key) return false;
    const std::string k = j.str();
    double v;
    bool ok = true;
    if (k == "volume") ok = num(j, v, 0), o.volume_dml = (uint16_t)fixed(v, 10, 0, 2400);
    else if (k == "temperature") ok = num(j, v, 92), o.temp_dc = (uint16_t)fixed(v, 10, 0, 1000);
    else if (k == "flowRate") ok = num(j, v, 3.0), o.flow_d = (uint8_t)fixed(v, 10, 0, 255);
    else if (k == "pattern") ok = num(j, v, 2), o.pattern = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "pausing") ok = num(j, v, 0), o.pause_s = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "isEnableVibrationBefore") ok = num(j, v, 2), o.flags = (uint8_t)(v == 1 ? (o.flags | lib::kAgitateBefore) : (o.flags & ~lib::kAgitateBefore));
    else if (k == "isEnableVibrationAfter") ok = num(j, v, 2), o.flags = (uint8_t)(v == 1 ? (o.flags | lib::kAgitateAfter) : (o.flags & ~lib::kAgitateAfter));
    else if (k == "theName") ok = str(j, o.name);
    else ok = j.skip_value();
    if (!ok) return false;
  }
}
bool parse_recipe(JsonReader &j, lib::Origin origin, lib::Recipe &r, bool &usable) {  // after its ObjBegin
  r = lib::Recipe();
  r.origin = origin;
  r.flags = 0;
  bool grinder = true, have_id = false, have_name = false;
  std::string name;
  for (;;) {
    const Tok t = j.next();
    if (t == Tok::ObjEnd) break;
    if (t != Tok::Key) return false;
    const std::string k = j.str();
    double v;
    bool ok = true;
    if (k == "tableId") ok = str(j, r.account_id), have_id = !r.account_id.empty();
    else if (k == "theName") ok = str(j, name), have_name = true;
    else if (k == "dose") ok = num(j, v, 0), r.dose_dg = (uint16_t)fixed(v, 10, 0, 65535);
    else if (k == "grinderSize") ok = num(j, v, 40), r.grind = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "isSetGrinderSize") ok = num(j, v, 1), grinder = v == 1;
    else if (k == "rpm") ok = num(j, v, 90), r.rpm = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "cupType") ok = num(j, v, 3), r.cup = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "isEnableBypassWater") ok = num(j, v, 2), r.set(lib::kBypass, v == 1);
    else if (k == "bypassTemp") ok = num(j, v, 85), r.bypass_temp_dc = (uint16_t)fixed(v, 10, 0, 65535);
    else if (k == "bypassVolume") ok = num(j, v, 5), r.bypass_volume_dml = (uint16_t)fixed(v, 10, 0, 65535);
    else if (k == "theColor") ok = str(j, r.color_src), r.color = r.color_src.empty() ? 0xC9D5B8 : parse_color(r.color_src);
    else if (k == "adaptedModel") ok = num(j, v, 1), r.adapted_model = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "createTimeStamp") ok = num(j, v, 0), r.created_ms = (int64_t)v;
    else if (k == "isShortcuts") ok = num(j, v, 0), r.is_shortcut = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "subSetType") ok = num(j, v, 0), r.subset_type = (uint8_t)fixed(v, 1, 0, 255);
    else if (k == "theSubsetId") ok = num(j, v, 0), r.subset_id = (int32_t)v;
    else if (k == "pourList") {
      Tok a = j.next();
      if (a == Tok::Null) continue;
      if (a != Tok::ArrBegin) return false;
      for (;;) {
        const Tok e = j.next();
        if (e == Tok::ArrEnd) break;
        if (e != Tok::ObjBegin) return false;
        lib::Pour p;
        if (!parse_pour(j, p)) return false;
        if (r.pours.size() < (size_t)lib::kMaxPours) r.pours.push_back(std::move(p));
      }
    } else {
      ok = j.skip_value();
    }
    if (!ok) return false;
  }
  r.name = repair_name(name);
  if (r.color_src.size() > lib::kColorSrcMax) r.color_src.resize(lib::kColorSrcMax);
  r.set(lib::kGrinderOn, grinder);
  r.kind = grinder ? lib::Kind::Grind : (r.dose_dg > 0 ? lib::Kind::NoGrind : lib::Kind::WaterOnly);
  usable = have_id && have_name && r.account_id.size() <= lib::kAccountIdMax;
  return true;
}
// The reply's top level: result, error code and message, and whatever `on_key` wants (it must consume the value).
template <class F>
bool reply(const std::string &resp, bool &success, int &code, std::string &msg, F on_key) {
  JsonReader j(resp.data(), resp.size());
  success = false, code = -1, msg.clear();
  if (j.next() != Tok::ObjBegin) return false;
  for (;;) {
    const Tok t = j.next();
    if (t == Tok::ObjEnd) return true;
    if (t != Tok::Key) return false;
    const std::string k = j.str();
    bool ok = true;
    if (k == "result") {
      std::string v;
      ok = str(j, v);
      success = v == "success";
      if (!success && code < 0) {
        char *e = nullptr;
        const long c = strtol(v.c_str(), &e, 10);
        if (e != v.c_str() && !*e) code = (int)c;
      }
    } else if (k == "code" || k == "errorCode" || k == "resultCode" || k == "status") {
      double v;
      ok = num(j, v, -1);
      if (v == 10001 || v == 20003 || code < 0) code = (int)v;
    } else if (k == "msg" || k == "message" || k == "errorMsg" || k == "errorMessage" || k == "error" || k == "reason" ||
               k == "tips" || k == "info") {
      std::string v;
      ok = str(j, v);
      if (msg.empty()) msg = v;
    } else {
      ok = on_key(k, j);
    }
    if (!ok) return false;
  }
}
void put_num(std::string &o, const char *k, double v) {
  char b[48];
  if (v == std::floor(v) && std::fabs(v) < 1e15) snprintf(b, sizeof b, ",\"%s\":%lld", k, (long long)v);
  else snprintf(b, sizeof b, ",\"%s\":%.6g", k, v);
  o += b;
}
const char *const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
}  // namespace

std::string json_str(const std::string &s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"') o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\r') o += "\\r";
    else if (c == '\t') o += "\\t";
    else if (c < 0x20) {
      char b[8];
      snprintf(b, sizeof b, "\\u%04x", c);
      o += b;
    } else {
      o += (char)c;
    }
  }
  return o + "\"";
}

std::string envelope(const Session *s, int lang, const std::string &extra) {
  std::string o = "{\"interfaceVersion\":20240918,\"skey\":\"testskey\",\"clientType\":2,\"phoneType\":\"Android\"";
  put_num(o, "languageType", lang);
  if (s) {
    put_num(o, "memberId", (double)s->member);
    o += ",\"token\":" + json_str(s->token);
  }
  return o + extra + "}";
}
std::string login_body(const std::string &email, const std::string &password, int lang) {
  return envelope(nullptr, lang, ",\"email\":" + json_str(email) + ",\"password\":" + json_str(password));
}
bool parse_login(const std::string &resp, Session &s, std::string &err) {
  bool success;
  int code;
  std::string msg, token;
  long long member = 0;
  const bool ok = reply(resp, success, code, msg, [&](const std::string &k, JsonReader &j) {
    if (k == "token") return str(j, token);
    if (k != "member") return j.skip_value();
    if (j.next() != Tok::ObjBegin) return false;
    for (;;) {
      const Tok t = j.next();
      if (t == Tok::ObjEnd) return true;
      if (t != Tok::Key) return false;
      if (j.str() == "tableId") {
        std::string v;
        if (!str(j, v)) return false;
        member = atoll(v.c_str());
      } else if (!j.skip_value()) {
        return false;
      }
    }
  });
  if (!ok) return err = "bad reply from xBloom", false;
  if (!success || !member || token.empty()) return err = msg.empty() ? "Wrong email or password" : msg, false;
  s.member = member;
  s.token = token;
  return true;
}
bool reply_ok(const std::string &resp, std::string &err, bool &expired, std::string *table_id) {
  bool success;
  int code;
  std::string msg, id;
  expired = false;
  const bool ok = reply(resp, success, code, msg, [&](const std::string &k, JsonReader &j) {
    if (k == "tableId") return str(j, id);
    return j.skip_value();
  });
  if (!ok) return err = "bad reply from xBloom", false;
  if (success) {
    if (table_id) *table_id = id;
    return true;
  }
  expired = code == 10001 || code == 20003;
  err = msg.empty() ? "request failed" : msg;
  return false;
}
bool parse_list(const std::string &resp, lib::Origin origin, std::vector<lib::Recipe> &out, std::string &err,
                bool &expired, int &count) {
  bool success;
  int code;
  std::string msg;
  count = 0;
  expired = false;
  const bool ok = reply(resp, success, code, msg, [&](const std::string &k, JsonReader &j) {
    if (k != "list") return j.skip_value();
    const Tok a = j.next();
    if (a == Tok::Null) return true;
    if (a != Tok::ArrBegin) return false;
    for (;;) {
      const Tok e = j.next();
      if (e == Tok::ArrEnd) return true;
      if (e != Tok::ObjBegin) return false;
      lib::Recipe r;
      bool usable = false;
      if (!parse_recipe(j, origin, r, usable)) return false;
      ++count;  // a page counts every entry, usable or not (a short page is the last)
      if (usable) out.push_back(std::move(r));
    }
  });
  if (!ok) return err = "bad reply from xBloom", false;
  if (!success) {
    expired = code == 10001 || code == 20003;
    err = msg.empty() ? "request failed" : msg;
    return false;
  }
  return true;
}

std::string recipe_body(const lib::Recipe &r, const Session &s, int lang, bool with_id) {
  std::string x;
  if (with_id) x += ",\"tableId\":" + json_str(r.account_id);
  x += ",\"theName\":" + json_str(r.name);  // whole, as written (D35)
  put_num(x, "dose", r.dose_dg / 10.0);
  const uint32_t water = r.water_dml();
  put_num(x, "grandWater", r.dose_dg ? std::round((double)water / r.dose_dg * 10) / 10 : 16.0);
  put_num(x, "grinderSize", r.grind);
  put_num(x, "rpm", r.rpm);
  put_num(x, "cupType", r.cup);
  put_num(x, "adaptedModel", r.adapted_model);
  put_num(x, "isEnableBypassWater", r.has(lib::kBypass) ? 1 : 2);
  put_num(x, "isSetGrinderSize", r.has(lib::kGrinderOn) ? 1 : 2);
  char col[8];
  snprintf(col, sizeof col, "#%06X", (unsigned)(r.color & 0xFFFFFF));
  const bool same = !r.color_src.empty() && parse_color(r.color_src) == (r.color & 0xFFFFFF);
  x += ",\"theColor\":" + json_str(same ? r.color_src : std::string(col));
  put_num(x, "theSubsetId", r.subset_id);
  put_num(x, "subSetType", r.subset_type ? r.subset_type : 2);
  x += ",\"appPlace\":[4]";
  put_num(x, "createTimeStamp", (double)r.created_ms);
  put_num(x, "isShortcuts", r.is_shortcut ? r.is_shortcut : 2);
  if (r.has(lib::kBypass)) {
    put_num(x, "bypassTemp", r.bypass_temp_dc / 10.0);
    put_num(x, "bypassVolume", r.bypass_volume_dml / 10.0);
  }
  std::string pours = "[";  // the pours travel as one JSON string inside the body
  for (size_t i = 0; i < r.pours.size(); ++i) {
    const lib::Pour &p = r.pours[i];
    std::string name = p.name;
    if (name.empty()) name = i == 0 ? "Bloom" : "Pour " + std::to_string(i + 1);
    std::string o = "{\"theName\":" + json_str(name);
    put_num(o, "volume", p.volume_dml / 10.0);
    put_num(o, "temperature", p.temp_dc / 10.0);
    put_num(o, "flowRate", p.flow_d / 10.0);
    put_num(o, "pattern", p.pattern);
    put_num(o, "pausing", p.pause_s);
    put_num(o, "isEnableVibrationBefore", (p.flags & lib::kAgitateBefore) ? 1 : 2);
    put_num(o, "isEnableVibrationAfter", (p.flags & lib::kAgitateAfter) ? 1 : 2);
    pours += (i ? "," : "") + o + "}";
  }
  pours += "]";
  x += ",\"pourDataJSONStr\":" + json_str(pours);
  return envelope(&s, lang, x);
}

uint32_t content_hash(const lib::Recipe &r) {
  uint32_t h = 2166136261u;
  auto mix = [&](const void *p, size_t n) {
    for (size_t i = 0; i < n; ++i) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
  };
  auto mixv = [&](uint32_t v) { mix(&v, sizeof v); };
  mix(r.name.data(), r.name.size());
  mixv(r.dose_dg), mixv(r.grind), mixv(r.rpm), mixv(r.cup), mixv(r.has(lib::kGrinderOn)), mixv(r.has(lib::kBypass));
  if (r.has(lib::kBypass)) mixv(r.bypass_temp_dc), mixv(r.bypass_volume_dml);
  mixv(r.color & 0xFFFFFF), mixv((uint32_t)r.pours.size());
  for (size_t i = 0; i < r.pours.size(); ++i) {
    const lib::Pour &p = r.pours[i];
    mixv(p.volume_dml), mixv(p.temp_dc), mixv(p.flow_d), mixv(p.pattern), mixv(p.pause_s), mixv(p.flags);
    // an unnamed pour travels as its default name (recipe_body), so both read the same
    const std::string name = !p.name.empty() ? p.name : i == 0 ? std::string("Bloom") : "Pour " + std::to_string(i + 1);
    mix(name.data(), name.size());
  }
  return h ? h : 1;  // 0 means "never matched"
}

std::string base64(const std::string &in) {
  std::string o;
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) | (uint8_t)in[i + 2];
    o += B64[v >> 18], o += B64[(v >> 12) & 63], o += B64[(v >> 6) & 63], o += B64[v & 63];
  }
  if (i + 1 == in.size()) {
    const uint32_t v = (uint8_t)in[i] << 16;
    o += B64[v >> 18], o += B64[(v >> 12) & 63], o += "==";
  } else if (i + 2 == in.size()) {
    const uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8);
    o += B64[v >> 18], o += B64[(v >> 12) & 63], o += B64[(v >> 6) & 63], o += '=';
  }
  return o;
}
bool unbase64(const std::string &in, std::string &out) {
  out.clear();
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=') break;
    const char *p = strchr(B64, c);
    if (!p || !c) return false;
    acc = (acc << 6) | (uint32_t)(p - B64);
    bits += 6;
    if (bits >= 8) bits -= 8, out += (char)((acc >> bits) & 0xFF);
  }
  return true;
}

}  // namespace xbp::acct
