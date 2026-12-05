#include "xbp/service.hpp"

#include <cstring>

namespace xbp {

const char *to_string(ServiceState s) {
  switch (s) {
    case ServiceState::Created: return "created";
    case ServiceState::Initialized: return "initialized";
    case ServiceState::Running: return "running";
    case ServiceState::Suspended: return "suspended";
    case ServiceState::Stopped: return "stopped";
    case ServiceState::Failed: return "failed";
  }
  return "?";
}

bool Service::init() {
  if (state_ != ServiceState::Created && state_ != ServiceState::Failed) return false;
  state_ = on_init() ? ServiceState::Initialized : ServiceState::Failed;
  return state_ == ServiceState::Initialized;
}

bool Service::start() {
  if (state_ != ServiceState::Initialized && state_ != ServiceState::Stopped) return false;
  state_ = on_start() ? ServiceState::Running : ServiceState::Failed;
  return state_ == ServiceState::Running;
}

bool Service::suspend() {
  if (state_ != ServiceState::Running) return false;
  if (!on_suspend()) {
    state_ = ServiceState::Failed;
    return false;
  }
  state_ = ServiceState::Suspended;
  return true;
}

bool Service::resume() {
  if (state_ != ServiceState::Suspended) return false;
  state_ = on_resume() ? ServiceState::Running : ServiceState::Failed;
  return state_ == ServiceState::Running;
}

void Service::stop() {
  if (state_ != ServiceState::Running && state_ != ServiceState::Suspended) return;
  on_stop();
  state_ = ServiceState::Stopped;
}

bool ServiceRegistry::add(Service *s) {
  if (!s || n_ == kMax || find(s->name())) return false;
  list_[n_++] = s;
  return true;
}

bool ServiceRegistry::start_all() {
  bool ok = true;
  for (size_t i = 0; i < n_; ++i) {
    Service *s = list_[i];
    const bool up = (s->state() == ServiceState::Created ? s->init() : true) && s->start();
    if (!up && s->essential()) ok = false;
  }
  return ok;
}

void ServiceRegistry::stop_all() {
  for (size_t i = n_; i-- > 0;) list_[i]->stop();
}

size_t ServiceRegistry::failed() const {
  size_t k = 0;
  for (size_t i = 0; i < n_; ++i) k += list_[i]->state() == ServiceState::Failed;
  return k;
}

Service *ServiceRegistry::find(const char *name) const {
  for (size_t i = 0; i < n_; ++i)
    if (!std::strcmp(list_[i]->name(), name)) return list_[i];
  return nullptr;
}

}  // namespace xbp
