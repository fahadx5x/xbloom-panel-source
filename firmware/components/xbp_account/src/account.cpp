#include <cstdio>
#include <map>

#include "xbp/account.hpp"

namespace xbp::acct {

const char *res_name(Res r) {
  static const char *n[] = {"ok", "offline", "expired", "refused", "bad reply", "incomplete", "storage"};
  return (size_t)r < sizeof n / sizeof *n ? n[(int)r] : "?";
}

// ---- the merge (D34): three-way against the copy both sides last agreed on (base_hash)
namespace {
bool sendable(const lib::Recipe &r) {  // what the panel may write to the account: the owner's own, never test data
  return !(r.flags & lib::kTestData) && r.origin != lib::Origin::Shared && r.origin != lib::Origin::Starter;
}
void take_remote(lib::Recipe &l, const lib::Recipe &r) {  // the account's content; the panel's own fields stay
  const lib::Id id = l.id;
  const uint32_t rev = l.revision, last = l.last_used;
  const uint16_t uses = l.use_count;
  const uint8_t keep = l.flags & (lib::kFavorite | lib::kTestData);
  const lib::Origin origin = l.origin;
  l = r;
  l.id = id, l.revision = rev + 1, l.last_used = last, l.use_count = uses, l.origin = origin;
  l.flags = (uint8_t)((r.flags & ~(lib::kFavorite | lib::kTestData | lib::kConflict | lib::kDirty | lib::kDeleted)) | keep);
  l.base_hash = content_hash(r);
}
}  // namespace

void unlink(const std::vector<lib::Recipe> &local, Plan &plan, Report &rep, bool mark_test) {
  for (const lib::Recipe &l : local) {
    if (l.account_id.empty() || (l.flags & lib::kTestData)) continue;
    if (l.flags & lib::kDeleted) {
      plan.remove.push_back(l.id);  // removed on the panel already: only the marker goes
    } else if (mark_test) {
      lib::Recipe u = l;
      u.flags |= lib::kTestData;
      plan.put.push_back(std::move(u));
      ++rep.marked_test;
    } else {
      lib::Recipe u = l;  // kept as the panel's own
      u.account_id.clear();
      u.base_hash = 0;
      if (u.origin == lib::Origin::Account) u.origin = lib::Origin::Created;
      u.flags = (uint8_t)(u.flags & ~(lib::kConflict | lib::kDirty));
      plan.put.push_back(std::move(u));
    }
    ++rep.unlinked;
  }
}

void merge(const std::vector<lib::Recipe> &local, const std::vector<lib::Recipe> &remote, Plan &plan, Report &rep,
           bool mark_test) {
  std::map<std::string, size_t> by_account;  // account id -> local index
  for (size_t i = 0; i < local.size(); ++i)
    if (!local[i].account_id.empty()) by_account[local[i].account_id] = i;
  std::vector<bool> seen(local.size(), false);
  rep.pulled += (int)remote.size();
  for (const lib::Recipe &r : remote) {
    auto it = by_account.find(r.account_id);
    const uint32_t hr = content_hash(r);
    if (it == by_account.end()) {  // new in the account: a new local copy
      lib::Recipe n = r;
      n.base_hash = hr;
      if (mark_test) n.flags |= lib::kTestData;
      plan.put.push_back(std::move(n));  // its id is given when it is written
      ++rep.added;
      continue;
    }
    const size_t i = it->second;
    seen[i] = true;
    const lib::Recipe &l = local[i];
    if (l.flags & lib::kTestData) {
      ++rep.skipped_test;
      continue;
    }
    const uint32_t b = l.base_hash;
    if (l.flags & lib::kDeleted) {  // removed on the panel
      if (!sendable(l)) continue;   // shared: the marker stays, the account is never touched
      if (b && hr != b) {           // changed in the account since: keep the account's copy
        lib::Recipe u = l;
        take_remote(u, r);
        plan.put.push_back(std::move(u));
        ++rep.updated_local;
      } else {
        plan.ops.push_back({Op::Delete, l.id, l.account_id});
      }
      continue;
    }
    const uint32_t hl = content_hash(l);
    const bool local_changed = !b || hl != b, remote_changed = !b || hr != b;
    if (hl == hr) {  // the same content: agree on it
      if (b != hr || (l.flags & lib::kConflict)) {
        lib::Recipe u = l;
        u.base_hash = hr;
        u.flags = (uint8_t)(u.flags & ~(lib::kConflict | lib::kDirty));
        plan.put.push_back(std::move(u));
      }
    } else if (!local_changed && remote_changed) {
      lib::Recipe u = l;
      take_remote(u, r);
      plan.put.push_back(std::move(u));
      ++rep.updated_local;
    } else if (local_changed && !remote_changed) {
      if (sendable(l)) plan.ops.push_back({Op::Update, l.id, l.account_id});  // shared changes stay on the panel
    } else {  // both changed: a conflict keeps both and sends nothing
      if (!(l.flags & lib::kConflict)) {
        lib::Recipe u = l;
        u.set(lib::kConflict, true);
        plan.put.push_back(std::move(u));
      }
      ++rep.conflicts;
    }
  }
  for (size_t i = 0; i < local.size(); ++i) {
    const lib::Recipe &l = local[i];
    if (seen[i]) continue;
    if (l.flags & lib::kTestData) {
      ++rep.skipped_test;
      continue;
    }
    if (!l.account_id.empty()) {  // gone from the account
      if (l.flags & lib::kDeleted) {
        plan.remove.push_back(l.id);  // gone on both sides
      } else if (l.base_hash && content_hash(l) == l.base_hash) {
        plan.remove.push_back(l.id);  // deleted in the app, unchanged here
        ++rep.removed_local;
      } else if (!(l.flags & lib::kConflict)) {  // deleted there, changed here: keep it, flagged
        lib::Recipe u = l;
        u.set(lib::kConflict, true);
        plan.put.push_back(std::move(u));
        ++rep.conflicts;
      } else {
        ++rep.conflicts;
      }
      continue;
    }
    if (l.flags & lib::kDeleted) {  // never reached the account
      plan.remove.push_back(l.id);
      continue;
    }
    if (sendable(l)) plan.ops.push_back({Op::Create, l.id, ""});
  }
}

// ---- the account
std::string Account::link_key() const {
  uint32_t h = 2166136261u;
  for (char c : server_ + "#" + std::to_string(s_.member)) h = (h ^ (uint8_t)c) * 16777619u;
  char b[12];
  snprintf(b, sizeof b, "%08x", (unsigned)h);
  return b;
}

Account::Account(Http &http, Encrypt enc, Keeper *keeper, Log log)
    : http_(http), enc_(std::move(enc)), keeper_(keeper), log_(std::move(log)) {}

void Account::begin() {
  Session s;
  if (keeper_ && keeper_->load(s)) {
    if (s.valid()) {
      s_ = s;
      state_ = State::SignedIn;
    } else {
      s_.email = s.email;  // signed in once; the session is gone
      state_ = s.email.empty() ? State::SignedOut : State::Expired;
    }
  }
}
Res Account::sign_in(const std::string &email, std::string password, std::string &err) {
  std::string body = login_body(email, password, lang_);
  for (char &c : password) c = 0;  // the password leaves memory once the request is made
  password.clear();
  const HttpResult r = http_.post("tMemberLogin.thtml", body);
  for (char &c : body) c = 0;
  body.clear();
  if (!r.sent) return err = r.err.empty() ? "No connection to xBloom" : r.err, log("[acct] sign in: no connection"), Res::Offline;
  if (r.status != 200) return err = "xBloom said " + std::to_string(r.status), log("[acct] sign in: http"), Res::BadReply;
  Session s;
  if (!parse_login(r.body, s, err)) return log("[acct] sign in refused"), Res::Refused;
  s.email = email;
  s_ = s;
  state_ = State::SignedIn;
  if (keeper_) keeper_->save(s_);
  log("[acct] signed in");  // no email, no id, no token in the log
  return Res::Ok;
}
void Account::sign_out() {
  for (char &c : s_.token) c = 0;
  s_ = Session();
  state_ = State::SignedOut;
  n_created_ = n_shared_ = 0;
  if (keeper_) keeper_->clear();
  log("[acct] signed out");
}
void Account::expire() {
  for (char &c : s_.token) c = 0;
  s_.token.clear();
  s_.member = 0;
  state_ = State::Expired;
  if (keeper_) {
    Session keep;
    keep.email = s_.email;  // the email stays to show; the session goes
    keeper_->save(keep);
  }
  log("[acct] session expired");
}
Res Account::call(const char *endpoint, const std::string &plain, std::string &resp, std::string &err) {
  if (state_ != State::SignedIn) return err = "Not signed in", state_ == State::Expired ? Res::Expired : Res::Refused;
  std::string body;
  if (!enc_ || !enc_(plain, body)) return err = "encryption failed", Res::BadReply;
  const HttpResult r = http_.post(endpoint, "\"" + body + "\"");
  if (!r.sent) return err = r.err.empty() ? "No connection to xBloom" : r.err, log(std::string("[acct] ") + endpoint + ": no connection"), Res::Offline;
  if (r.status != 200 || r.body.empty()) return err = "xBloom said " + std::to_string(r.status), Res::BadReply;
  resp = r.body;
  return Res::Ok;
}
Res Account::list(const char *endpoint, lib::Origin origin, std::vector<lib::Recipe> &out, std::string &err, int &n) {
  n = 0;
  for (int page = 1; page <= kMaxPages; ++page) {
    char extra[96];
    snprintf(extra, sizeof extra, ",\"pageNumber\":%d,\"countPerPage\":%d,\"adaptedModel\":1", page, kPage);
    std::string resp;
    const Res r = call(endpoint, envelope(&s_, lang_, extra), resp, err);
    if (r != Res::Ok) return r;
    bool expired = false;
    int count = 0;
    if (!parse_list(resp, origin, out, err, expired, count)) {
      if (expired) return expire(), Res::Expired;
      return Res::Refused;
    }
    n += count;
    if (count < kPage) return Res::Ok;  // a short page is the last (the API gives no total)
  }
  err = "More recipes than the panel reads";
  return Res::Incomplete;
}
Res Account::fetch(std::vector<lib::Recipe> &out, std::string &err, int &created, int &shared) {
  std::vector<lib::Recipe> got;
  Res r = list("tuMyTeaRecipeCreated.tuhtml", lib::Origin::Account, got, err, created);
  if (r != Res::Ok) return r;
  r = list("tuMyRecipeShared.tuhtml", lib::Origin::Shared, got, err, shared);
  if (r != Res::Ok) return r;
  std::map<std::string, bool> seen;  // the same id twice (created and shared): kept once
  for (lib::Recipe &x : got)
    if (!seen[x.account_id]) seen[x.account_id] = true, out.push_back(std::move(x));
  n_created_ = created, n_shared_ = shared;
  return Res::Ok;
}
static Res answer(const std::string &resp, std::string &err, std::string *id, bool &expired) {
  if (reply_ok(resp, err, expired, id)) return Res::Ok;
  return expired ? Res::Expired : Res::Refused;
}
Res Account::create(lib::Recipe &r, std::string &err) {
  std::string resp, id;
  Res x = call("tuRecipeAdd.tuhtml", recipe_body(r, s_, lang_, false), resp, err);
  bool expired = false;
  if (x == Res::Ok) x = answer(resp, err, &id, expired);
  if (expired) expire();
  if (x == Res::Ok && (id.empty() || id.size() > lib::kAccountIdMax)) return err = "xBloom returned no id", Res::BadReply;
  if (x == Res::Ok) r.account_id = id;
  return x;
}
Res Account::update(const lib::Recipe &r, std::string &err) {
  std::string resp;
  Res x = call("tuRecipeUpdate.tuhtml", recipe_body(r, s_, lang_, true), resp, err);
  bool expired = false;
  if (x == Res::Ok) x = answer(resp, err, nullptr, expired);
  if (expired) expire();
  return x;
}
Res Account::remove(const std::string &account_id, std::string &err) {
  std::string resp;
  Res x = call("tuRecipeDelete.tuhtml", envelope(&s_, lang_, ",\"tableId\":" + json_str(account_id)), resp, err);
  bool expired = false;
  if (x == Res::Ok) x = answer(resp, err, nullptr, expired);
  if (expired) expire();
  return x;
}

Res Account::preview(Library &lib, Preview &p, std::string &err) {
  p = Preview();
  std::vector<lib::Recipe> remote, local;
  int created = 0, shared = 0;
  Res r = fetch(remote, err, created, shared);
  if (r != Res::Ok) return r;
  if (!lib.all(local)) return err = "library not readable", Res::Storage;
  Report rep;
  if (lib.link_key() != link_key()) {  // the unlink, applied to a copy
    Plan u;
    unlink(local, u, rep, mark_test_);
    for (const lib::Id &id : u.remove)
      for (auto it = local.begin(); it != local.end(); ++it)
        if (it->id == id) {
          local.erase(it);
          break;
        }
    for (const lib::Recipe &x : u.put)
      for (lib::Recipe &l : local)
        if (l.id == x.id) l = x;
  }
  Plan plan;
  merge(local, remote, plan, rep, mark_test_);
  p.received = rep.added, p.updated_local = rep.updated_local, p.removed_local = rep.removed_local;
  p.conflicts = rep.conflicts, p.unlinked = rep.unlinked, p.marked_test = rep.marked_test, p.test_kept = rep.skipped_test;
  for (const Op &op : plan.ops)
    (op.kind == Op::Create ? p.send_new : op.kind == Op::Update ? p.send_changed : p.send_deleted)++;
  return Res::Ok;
}

Res Account::sync(Library &lib, Report &rep, std::string &err) {
  rep = Report();
  std::vector<lib::Recipe> remote, local;
  int created = 0, shared = 0;
  Res r = fetch(remote, err, created, shared);
  if (r != Res::Ok) return r;
  if (!lib.all(local)) return err = "library not readable", Res::Storage;
  if (lib.link_key() != link_key()) {
    Plan u;
    unlink(local, u, rep, mark_test_);
    for (lib::Recipe &p : u.put)
      if (!lib.put(p)) return err = "library not written", Res::Storage;
    for (const lib::Id &id : u.remove)
      if (!lib.remove(id)) return err = "library not written", Res::Storage;
    if (!lib.set_link_key(link_key())) return err = "library not written", Res::Storage;
    local.clear();
    if (!lib.all(local)) return err = "library not readable", Res::Storage;
    log("[acct] library linked to this account");
  }
  Plan plan;
  merge(local, remote, plan, rep, mark_test_);
  // the merge reaches the library before anything is sent
  for (lib::Recipe &p : plan.put) {
    if (p.id.empty()) p.id = lib.new_id();
    if (!lib.put(p)) return err = "library not written", Res::Storage;
  }
  for (const lib::Id &id : plan.remove)
    if (!lib.remove(id)) return err = "library not written", Res::Storage;
  std::map<std::string, size_t> idx;  // local id (as bytes) -> recipe, for the sends
  auto key = [](const lib::Id &id) { return std::string((const char *)id.b.data(), id.b.size()); };
  for (size_t i = 0; i < local.size(); ++i) idx[key(local[i].id)] = i;
  for (const Op &op : plan.ops) {
    auto it = idx.find(key(op.local));
    if (it == idx.end()) continue;
    lib::Recipe l = local[it->second];
    std::string e;
    Res x;
    if (op.kind == Op::Create) {
      x = create(l, e);
      if (x == Res::Ok) {
        l.origin = lib::Origin::Account;
        l.base_hash = content_hash(l);
        l.flags = (uint8_t)(l.flags & ~lib::kDirty);
        if (!lib.put(l)) return err = "library not written", Res::Storage;
        ++rep.created_remote;
      }
    } else if (op.kind == Op::Update) {
      x = update(l, e);
      if (x == Res::Ok) {
        l.base_hash = content_hash(l);
        l.flags = (uint8_t)(l.flags & ~lib::kDirty);
        if (!lib.put(l)) return err = "library not written", Res::Storage;
        ++rep.updated_remote;
      }
    } else {
      x = remove(op.account_id, e);
      if (x == Res::Ok) {
        if (!lib.remove(l.id)) return err = "library not written", Res::Storage;
        ++rep.deleted_remote;
      }
    }
    if (x == Res::Expired || x == Res::Offline) return err = e, x;  // stop: the rest waits for the next sync
    if (x != Res::Ok) ++rep.failed, err = e;
  }
  return Res::Ok;
}

}  // namespace xbp::acct
