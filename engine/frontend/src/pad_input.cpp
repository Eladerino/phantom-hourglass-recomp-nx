// The on-screen pad's shared state (pad_input.hpp): the Android app writes it, the frontend reads it.
#include "pad_input.hpp"

namespace ntr::pad {
std::atomic<uint32_t> held{0};
std::atomic<uint32_t> pressed{0};
std::atomic<bool> blow{false};
std::atomic<bool> blow_sample{false};
std::atomic<bool> lid{false};
std::atomic<int> show{-1};
std::atomic<int> smooth{-1};
std::atomic<bool> fps{false};
std::atomic<int> fps_corner{1};
std::atomic<int> game_fps10{0};
std::atomic<int> state_save{0};
std::atomic<int> state_load{0};
std::atomic<int> video{-1};
std::atomic<bool> gpu_failed{false};
std::atomic<bool> resume_request{false};
std::atomic<int> stick_x{0}, stick_y{0};
std::atomic<int> stick_mode{-1};
std::atomic<int> textures{-1};
std::atomic<int> fixes{-1};
std::atomic<int> interpolate{-1};
std::atomic<int> compute{-1};
std::atomic<bool> compute_failed{false};
std::atomic<bool> resume_done{false};
std::atomic<int> wide_mode{-1};
std::atomic<int> hd_text{-1};
std::atomic<int> subtitles{-1};
std::atomic<int> pad_play{-1};
std::atomic<int> train_opts{-1};
std::atomic<int> vehicle_mode{0};
std::atomic<int> vehicle_scale{100};
std::atomic<int> vehicle_opacity{60};
std::atomic<int> vehicle_flags{1};
std::atomic<int> pad_mode{-1};
std::atomic<int> aim_mode{-1};
std::atomic<int> aim_speed{-1};
std::atomic<int> pointer_speed{-1};
std::atomic<int> choice_select{-1};
std::atomic<bool> menu_hold{false};
std::atomic<int> item_hold{-1};
std::mutex pad_map_mutex;
std::string pad_map_text;
std::atomic<bool> pad_map_new{false};
std::string vehicle_map_text[2];
std::atomic<bool> vehicle_map_new[2] = {false, false};
std::atomic<bool> unpaced{false};  // developer option (testing only): no frame limit
std::atomic<int> map_x{0}, map_y{0}, map_w{0}, map_h{0};
std::atomic<bool> map_hidden{false};
std::atomic<int> map_dy{0};
std::atomic<int> map_hot{0};
std::atomic<bool> flute_active{false};
std::atomic<int> flute_pipe{-1};
std::atomic<int> flute_song{-1};
std::atomic<int> flute_single{1};
std::atomic<bool> flute_auto_duet{false};

std::mutex key_map_mutex;
std::string key_map_text;
std::atomic<bool> key_map_new{false};

std::atomic<bool> dev_enabled{false};
std::atomic<bool> debug_overlay_state{false};
std::atomic<int> debug_overlay_req{-1};
std::atomic<int> debug_speed_state{0};
std::atomic<int> debug_speed_req{-1};
std::atomic<bool> debug_hold_state{false};
std::atomic<int> debug_hold_req{-1};
std::atomic<int> debug_step_req{0};
std::atomic<bool> debug_save_req{false};
std::atomic<bool> debug_load_req{false};
std::atomic<bool> sandbox_state{false};
std::atomic<bool> sandbox_available{false};
std::atomic<int> sandbox_req{0};
std::atomic<int> dev_states_count{0};
std::atomic<int> dev_state_req{0};

std::mutex dev_data_mutex;
std::vector<std::string> test_states_list;
std::string load_test_state_req;
std::vector<std::string> sandbox_saves_list;
int load_sandbox_save_req = -1;
std::vector<std::string> warp_courses_list;
std::string warp_where_text;
std::string warp_armed_text;
std::atomic<int> warp_arm_course_req{-1};
std::atomic<int> warp_arm_exit_req{-1};
std::atomic<bool> warp_cancel_req{false};
}  // namespace ntr::pad
