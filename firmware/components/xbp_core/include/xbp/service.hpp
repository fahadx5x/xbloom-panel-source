// Service lifecycle (ARCHITECTURE.md §3, ADR-005).
//
// Every service goes through the same states. Only the transitions below are allowed; anything else is refused and
// leaves the state unchanged, so a confused caller cannot, say, resume a service that never started.
//
//   Created --init--> Initialized --start--> Running <--suspend/resume--> Suspended
//   Running/Suspended --stop--> Stopped --start--> Running
//   any hook returning false --> Failed (terminal until init() again)
//
// A service that is not essential may fail without stopping the panel: the registry marks it Failed and carries on
// (rule 8: a secondary service must never take the UI down). Services never call LVGL; they talk to the UI through
// events (rule 3).
#pragma once
#include <cstddef>
#include <cstdint>

namespace xbp {

enum class ServiceState : uint8_t { Created, Initialized, Running, Suspended, Stopped, Failed };

const char *to_string(ServiceState s);

class Service {
 public:
  explicit Service(const char *name, bool essential = false) : name_(name), essential_(essential) {}
  virtual ~Service() = default;
  Service(const Service &) = delete;
  Service &operator=(const Service &) = delete;

  const char *name() const { return name_; }
  bool essential() const { return essential_; }
  ServiceState state() const { return state_; }

  bool init();
  bool start();
  bool suspend();
  bool resume();
  void stop();

 protected:
  virtual bool on_init() { return true; }
  virtual bool on_start() { return true; }
  virtual bool on_suspend() { return true; }
  virtual bool on_resume() { return true; }
  virtual void on_stop() {}

 private:
  const char *name_;
  bool essential_;
  ServiceState state_ = ServiceState::Created;
};

// Fixed-size list, started in the order added and stopped in reverse. No allocation.
class ServiceRegistry {
 public:
  static constexpr size_t kMax = 24;
  bool add(Service *s);
  // Initializes and starts every service. Returns false only if an essential one failed; non-essential failures are
  // counted in failed().
  bool start_all();
  void stop_all();
  size_t size() const { return n_; }
  size_t failed() const;
  Service *at(size_t i) const { return i < n_ ? list_[i] : nullptr; }
  Service *find(const char *name) const;

 private:
  Service *list_[kMax] = {};
  size_t n_ = 0;
};

}  // namespace xbp
