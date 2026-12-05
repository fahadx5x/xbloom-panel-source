#include "demo.hpp"


namespace xbp::ui::demo {
namespace {
const Recipe kNone{"", 0, Other, 0, 0, 0, 0, false, false};
const Schedule kNoSched{0, 0, -1, nullptr, "", "", false, false, "", ""};
}  // namespace
int recipe_count() { return 0; }
const Recipe &recipe(int) { return kNone; }
int schedule_count() { return 0; }
const Schedule &schedule(int) { return kNoSched; }
const char *cup_name(Cup c) { return c == Omni ? "Omni" : c == XPod ? "xPod" : "Other"; }

}  // namespace xbp::ui::demo
