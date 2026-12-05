// B4 (N5b): the xBloom account. Portable C++ (host-tested): the network, the RSA step and where the session is kept
// come in through small interfaces, so the same code runs on the panel and in tests.
// Protocol facts from Rev 3 and xbloom-py (MIT). Rules (Rev 3's D33-D35, D38, D42):
//   - the password is used once to sign in and never kept or logged; an expired session asks for a new sign-in;
//   - sync is three-way by content hash (the account has no revision): a change on both sides is a conflict that
//     keeps both copies and sends nothing; shared recipes are never written or deleted in the account; favourites
//     stay on the panel; names travel whole;
//   - nothing secret is logged: no password, no token, no member id;
//   - recipes marked as test data are never sent (Native).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "xbp/recipe.hpp"

namespace xbp::acct {

struct Session {
  std::string email;
  long long member = 0;
  std::string token;
  bool valid() const { return member != 0 && !token.empty(); }
};
struct HttpResult {
  bool sent = false;  // false: no answer at all (no network, timeout, TLS)
  int status = 0;
  std::string body;
  std::string err;    // short; never the request
};
class Http {
 public:
  virtual ~Http() = default;
  virtual HttpResult post(const std::string &endpoint, const std::string &body) = 0;
};
// The tu* bodies are encrypted (RSA PKCS#1 v1.5, 117-byte pieces, base64) by the platform; tests pass base64 only.
using Encrypt = std::function<bool(const std::string &plain, std::string &b64)>;
class Keeper {  // where the session lives between restarts (NVS xbpn_acct on the panel). Never the password.
 public:
  virtual ~Keeper() = default;
  virtual bool load(Session &s) = 0;
  virtual bool save(const Session &s) = 0;
  virtual void clear() = 0;
};
class Library {  // the panel's recipe library, as the sync sees it
 public:
  virtual ~Library() = default;
  virtual bool all(std::vector<lib::Recipe> &out) = 0;  // every recipe, deletion markers included
  virtual bool put(lib::Recipe &r) = 0;
  virtual bool remove(const lib::Id &id) = 0;
  virtual lib::Id new_id() = 0;
  // Which account the library's links belong to ("" none yet). Kept with the library, not with the session.
  virtual std::string link_key() = 0;
  virtual bool set_link_key(const std::string &key) = 0;
};
using Log = std::function<void(const std::string &line)>;

// ---- the codec (pure)
constexpr int kPage = 100, kMaxPages = 25;  // pages of 100; past 2500 the list is treated as incomplete
std::string json_str(const std::string &s);  // a JSON string literal, escaped
std::string envelope(const Session *s, int lang, const std::string &extra = "");  // extra: `,"k":v` pairs
std::string login_body(const std::string &email, const std::string &password, int lang);
bool parse_login(const std::string &resp, Session &s, std::string &err);
// success, or the error with the expired-session codes (10001, 20003); table_id: the new recipe's id, if any
bool reply_ok(const std::string &resp, std::string &err, bool &expired, std::string *table_id = nullptr);
bool parse_list(const std::string &resp, lib::Origin origin, std::vector<lib::Recipe> &out, std::string &err,
                bool &expired, int &count);
std::string recipe_body(const lib::Recipe &r, const Session &s, int lang, bool with_id);
uint32_t content_hash(const lib::Recipe &r);  // what the account holds of a recipe (no panel-only fields)
std::string base64(const std::string &bytes);
bool unbase64(const std::string &b64, std::string &out);

// ---- the merge (pure)
struct Op {
  enum Kind : uint8_t { Create, Update, Delete } kind;
  lib::Id local;
  std::string account_id;  // Delete
};
struct Report {
  int pulled = 0, added = 0, updated_local = 0, removed_local = 0, created_remote = 0, updated_remote = 0,
      deleted_remote = 0, conflicts = 0, failed = 0, skipped_test = 0, unlinked = 0, marked_test = 0;
};
struct Plan {
  std::vector<lib::Recipe> put;  // local recipes to write (new, updated, flagged)
  std::vector<lib::Id> remove;   // local recipes to remove
  std::vector<Op> ops;           // what to send
};
// mark_test: new local copies are flagged test data (a test build: its recipes never reach a real account).
void merge(const std::vector<lib::Recipe> &local, const std::vector<lib::Recipe> &remote, Plan &plan, Report &rep,
           bool mark_test = false);
// The library was linked to another account (or server): nothing of the library is lost. Its recipes stay as the
// panel's own (unlinked; the owner's are sent as new, shared ones stay on the panel), deletion markers go. Test data
// is left alone. mark_test (a test build): every recipe that touched the test server becomes test data instead.
void unlink(const std::vector<lib::Recipe> &local, Plan &plan, Report &rep, bool mark_test = false);

// ---- the account
enum class State : uint8_t { SignedOut, SignedIn, Expired };
enum class Res : uint8_t { Ok, Offline, Expired, Refused, BadReply, Incomplete, Storage };
const char *res_name(Res r);

class Account {
 public:
  Account(Http &http, Encrypt enc, Keeper *keeper, Log log = nullptr);
  void begin();  // a kept session, if any
  State state() const { return state_; }
  const std::string &email() const { return s_.email; }
  void set_language(int l) { lang_ = l; }
  void set_server(const std::string &s) { server_ = s; }
  void set_mark_test(bool on) { mark_test_ = on; }
  std::string link_key() const;  // the server and a hash of the member id (the id itself is never stored in files)
  Res sign_in(const std::string &email, std::string password, std::string &err);  // the password is wiped here
  void sign_out();
  Res fetch(std::vector<lib::Recipe> &out, std::string &err, int &created, int &shared);
  Res create(lib::Recipe &r, std::string &err);  // sets r.account_id
  Res update(const lib::Recipe &r, std::string &err);
  Res remove(const std::string &account_id, std::string &err);
  // One sync: fetch, merge, write the merge to the library, then send the panel's changes (each saved as it lands).
  Res sync(Library &lib, Report &rep, std::string &err);
  // B02: what the first sync with this account would do, nothing written or sent. A library linked to another
  // account (or to none) is a first sync: the panel shows these counts and waits for the owner's go-ahead.
  struct Preview {
    int received = 0;  // new on the panel (from the account)
    int updated_local = 0, removed_local = 0;
    int send_new = 0, send_changed = 0, send_deleted = 0;
    int conflicts = 0, unlinked = 0, marked_test = 0, test_kept = 0;
  };
  Res preview(Library &lib, Preview &p, std::string &err);
  bool first_sync(Library &lib) { return lib.link_key() != link_key(); }
  int created_count() const { return n_created_; }
  int shared_count() const { return n_shared_; }

 private:
  Res call(const char *endpoint, const std::string &plain, std::string &resp, std::string &err);
  Res list(const char *endpoint, lib::Origin origin, std::vector<lib::Recipe> &out, std::string &err, int &n);
  void expire();
  void log(const std::string &l) {
    if (log_) log_(l);
  }
  Http &http_;
  Encrypt enc_;
  Keeper *keeper_;
  Log log_;
  Session s_;
  State state_ = State::SignedOut;
  int lang_ = 0, n_created_ = 0, n_shared_ = 0;
  std::string server_;
  bool mark_test_ = false;
};

}  // namespace xbp::acct
