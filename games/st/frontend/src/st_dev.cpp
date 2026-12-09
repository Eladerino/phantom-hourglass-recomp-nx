// Spirit Tracks's side of the shared developer menu (dev_menu.hpp). For now the menu's test states and debug rows
// only: no warps yet (the Dev category shows no warp rows) and no game lines on the debug overlay. Where Link is
// (scene, room, on foot or on the train) and the warps come once their addresses are checked in the running game
// (plan: the read-only inspector first, then warps through the game's own transition).
#include "dev_menu.hpp"
#include "game.hpp"

namespace st {
namespace {

class DevAdapter final : public ntr::dev::Adapter {
public:
    void frame(const std::function<uint32_t(uint32_t)>&) override {}
    ntr::dev::Where where() const override { return {}; }
    void overlay_lines(std::vector<std::string>&) const override {}
};

}  // namespace
}  // namespace st

namespace ntr::game {

ntr::dev::Adapter* dev_tools() {
    static st::DevAdapter adapter;
    return &adapter;
}

}  // namespace ntr::game
