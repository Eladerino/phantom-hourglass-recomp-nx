// Developer warp scaffold for Spirit Tracks (--dev only).
// Keeps the same interface as ph_warp.hpp; kCourseCount is 0 until ST MapManager / FindExit addresses are verified.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

struct NtrCpu;

namespace st::warp {

constexpr int kCourseCount = 0;

const char* course_name(int course);
const char* course_label(int course);
int parse_course(const std::string& text);

void frame(const std::function<uint32_t(uint32_t)>& peek32);
int current_course();
int current_map();
std::string where_text();

void arm(int course, int map, int entrance);
void disarm();
bool armed();
std::string armed_text();
bool take(NtrCpu* c, uint32_t out);

}  // namespace st::warp
