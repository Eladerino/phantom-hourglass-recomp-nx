// Phantom Hourglass's side of the shared developer menu (dev_menu.hpp): where Link is and the armed warp, both from
// ph_warp.hpp (unchanged: its FindExit hook in ph_temple.cpp rewrites the next exit Link takes).
#include <vector>

#include "dev_menu.hpp"
#include "game.hpp"
#include "ph_warp.hpp"

namespace ph {
namespace {

namespace pw = ph::warp;

class DevAdapter final : public ntr::dev::Adapter {
public:
    DevAdapter() {
        for (int c = 0; c < pw::kCourseCount; c++) warps_.push_back({c, pw::course_name(c), pw::course_label(c)});
    }

    void frame(const std::function<uint32_t(uint32_t)>& peek32) override { pw::frame(peek32); }
    ntr::dev::Where where() const override { return {pw::current_course(), pw::current_map()}; }
    void overlay_lines(std::vector<std::string>& out) const override {
        out.push_back(pw::where_text());  // (the game's course and map)
        if (std::string armed = pw::armed_text(); !armed.empty()) out.push_back(std::move(armed));
    }

    // The 71 courses (zeldaret/ph docs/courses.md): index = course id.
    std::span<const ntr::dev::WarpEntry> warps() const override { return warps_; }
    int find_warp(const std::string& text) const override { return pw::parse_course(text); }
    bool warp(int index, int room, int entrance, ntr::dev::WarpMode, std::string& why_not) override {
        if (index < 0 || index >= int(warps_.size())) {
            why_not = "no such course";
            return false;
        }
        pw::arm(warps_[size_t(index)].scene, room, entrance);  // (armed: the next exit Link takes)
        return true;
    }
    void cancel_warp() override { pw::disarm(); }
    bool warp_armed() const override { return pw::armed(); }

private:
    std::vector<ntr::dev::WarpEntry> warps_;
};

}  // namespace
}  // namespace ph

namespace ntr::game {

ntr::dev::Adapter* dev_tools() {
    static ph::DevAdapter adapter;
    return &adapter;
}

}  // namespace ntr::game
