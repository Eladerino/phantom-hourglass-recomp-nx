// Spirit Tracks's scenes (courses) by index: the game's internal names, from zeldaret/st include/Course/Course.hpp
// (SceneIndex_). The same in every release. For the developer inspector (st_dev.cpp); the curated warp list with
// player-facing names comes later.
#include "st_scenes.hpp"

namespace st {
namespace {
const char* const kSceneNames[kSceneCount] = {
    "test_trn", "test_trn2", "test_pre", "test_iwa", "t_area0", "t_area1", "t_area2", "t_area3", "t_tutorial",
    "t_forest", "t_smarine", "t_smount", "t_smount2", "t_smount3", "t_minigame", "t_dark", "t_eviltrain",
    "t_eviltrain2", "t_eviltrain3", "d_main", "d_main_f", "d_main_s", "d_main_a", "d_main_w", "d_tutorial",
    "d_forest", "d_snow26", "d_water27", "d_flame", "d_sand", "b_forest", "b_snow", "b_water", "b_flame", "b_sand",
    "b_deago", "b_last1", "b_last2", "b_last22", "b_last23", "f_hyral", "f_htown", "f_forest1", "f_snow", "f_water",
    "f_flame", "f_flame5", "f_first", "f_forest2", "f_snow2", "f_water2", "f_flame2", "f_sand", "f_tetsuo",
    "f_bridge", "f_bridge2", "f_forest3", "f_water3", "f_ajito", "f_ajito2", "f_flame3", "f_flame4", "f_rabbit",
    "f_kakushi1", "f_kakushi2", "f_kakushi3", "f_kakushi4", "f_pirate", "f_passenger", "f_trnnpc", "tekiya00",
    "tekiya01", "tekiya02", "tekiya03", "tekiya04", "tekiya05", "tekiya06", "tekiya07", "tekiya08", "tekiya09",
    "demo_train", "e3_train", "e3_dungeon", "e3_boss", "e3_bossm", "e3_smount", "test_hiratsu", "test_sik",
    "test_fuj", "test_nit", "test_mri", "test_morita", "test_yamaz", "test_sako", "test_kita", "test_take",
    "test_suzuki", "test_okane", "test_dera", "test_hosaka", "test_hosaka_f", "test_kato", "test_okane_f",
    "test_yamaz_f", "test_sako_f", "test_take_f", "test_kiuchi", "test_dera_f", "test_slope", "battle01", "battle02",
    "battle03", "battle04", "battle05", "battle06", "battle07", "battle08", "battle09", "battle10", "battle11",
    "battle12",
};
}  // namespace

const char* scene_name(int scene) { return scene >= 0 && scene < kSceneCount ? kSceneNames[scene] : "?"; }

}  // namespace st
