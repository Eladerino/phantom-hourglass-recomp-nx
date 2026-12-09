#include "st_warp.hpp"

namespace st::warp {

const char* course_name(int) { return nullptr; }
const char* course_label(int) { return nullptr; }
int parse_course(const std::string&) { return -1; }

void frame(const std::function<uint32_t(uint32_t)>&) {}
int current_course() { return -1; }
int current_map() { return -1; }
std::string where_text() { return ""; }

void arm(int, int, int) {}
void disarm() {}
bool armed() { return false; }
std::string armed_text() { return ""; }
bool take(NtrCpu*, uint32_t) { return false; }

}  // namespace st::warp
