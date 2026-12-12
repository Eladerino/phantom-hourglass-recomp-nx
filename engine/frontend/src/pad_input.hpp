// Input from an on-screen pad (the Android app's controls, frontend/android): set from any thread, read by the frontend.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace ntr::pad {

extern std::atomic<uint32_t> held;  // DS buttons held on the pad (ntr::Key bits)
extern std::atomic<uint32_t> pressed;  // DS buttons pressed on the pad since the frontend last took them
extern std::atomic<bool> blow;      // the Mic button: the microphone hears a shout
extern std::atomic<bool> blow_sample; // the Blow button: the microphone hears the bundled blow sample
extern std::atomic<bool> lid;       // the Lid button: the DS is closed
extern std::atomic<int> show;       // a screen layout asked for (0 touch screen, 1 top screen, 2 both); -1: none
extern std::atomic<int> smooth;     // the picture filter asked for (0 sharp pixels, 1 smooth); -1: none
extern std::atomic<bool> fps;       // the FPS counter is shown
extern std::atomic<int> fps_corner; // where, on the picture: 0 top left, 1 top right, 2 bottom left, 3 bottom right
extern std::atomic<int> game_fps10; // the game's frames per second over the last second, x10 (for the menu)
extern std::atomic<int> state_save;  // save a state to this slot (1-12; 0: none)
extern std::atomic<int> state_load;  // load the state in this slot
extern std::atomic<int> video;       // a renderer asked for: (GPU ? 1 : 0) << 8 | internal resolution; -1: none
extern std::atomic<bool> gpu_failed; // the GPU renderer could not start (software only)
extern std::atomic<bool> resume_request;  // write the resume state now (the app is about to quit)
extern std::atomic<bool> resume_done;     // the resume state asked for is written (or could not be)
extern std::atomic<int> stick_x, stick_y;  // the on-screen analog stick, -1000..1000 (y down); 0, 0 at rest
extern std::atomic<int> stick_mode;        // the analog stick moves Link (1) or the D-pad does (0); -1: no change
extern std::atomic<int> textures;          // the 3D textures asked for (0 pixels, 1 smooth, 2 sharp, 3 xBR); -1: no change
extern std::atomic<int> compute;           // the compute renderer asked for (1) or the OpenGL one (0); -1: no change
extern std::atomic<bool> compute_failed;   // the compute renderer cannot run on this phone (the OpenGL one does)
extern std::atomic<int> interpolate;       // the 3D at 60 fps asked for (1 on, 0 off); -1: no change
extern std::atomic<int> fixes;             // the 3D fixes asked for (bits: 1 fewer seams, 2 stable textures); -1: no change
extern std::atomic<int> wide_mode;         // widescreen asked for (0 off, 1 16:9, 2 21:9, 3 16:10); -1: no change
extern std::atomic<int> hd_text;           // HD vector dialogue text (0 off, 1 on); -1: no change
extern std::atomic<int> subtitles;         // top text on touch (0 off, 1 on); -1: no change
extern std::atomic<int> pad_mode;          // the controls (0 Auto, 1 Controller, 2 Touch); -1: no change
extern std::atomic<int> train_opts;        // Spirit Tracks' Train controls (bits: 1 on, 2 reverse detent, 4 queued switches), or Phantom Hourglass's Ship controls (bit 1 on); -1: no change
extern std::atomic<int> pad_play;          // Button actions (0 off, 1 on); -1: no change
// The vehicle controls on the touch screen (touch_zones.hpp). The game sets the mode (ntr::VehicleMode, 0 none) every
// frame; DsPad.java asks for it (nativeVehicleMode) and steps aside while it is set, so every finger is the game's.
extern std::atomic<int> vehicle_mode;
extern std::atomic<int> vehicle_scale;    // the drawn controls' size, percent (100 normal)
extern std::atomic<int> vehicle_opacity;  // and how solid, percent
extern std::atomic<int> vehicle_flags;    // bits: 1 the touch zones on, 2 classic stylus, 4 the throttle on the left
extern std::atomic<int> aim_mode;  // Item aiming (0 Item-aware, 1 Classic pointer); -1: no change
extern std::atomic<int> aim_speed;  // Aim speed (0..4); -1: no change
extern std::atomic<int> item_hold;  // Item hold (0 Hold, 1 Toggle); -1: no change
extern std::atomic<int> pointer_speed;  // Pointer speed (0 Slow, 1 Normal, 2 Fast); -1: no change
extern std::atomic<int> choice_select;  // Choices with D-pad (0 off, 1 on); -1: no change
// The game waits between frames while this is set: the menu is open with Pause in this menu on (the phone's menu sets
// it through android_bridge.cpp; the PC's, the game's main thread).
extern std::atomic<bool> menu_hold;
// The phone's pad editor: its gamepad map ("pad_map" as in settings.ini), new when pad_map_new is set.
extern std::mutex pad_map_mutex;
extern std::string pad_map_text;
extern std::atomic<bool> pad_map_new;
// The vehicles' buttons from the phone's menu ("train_map", "boat_map" as in settings.ini; index: ntr::VehicleSet),
// new when vehicle_map_new is set (under pad_map_mutex too).
extern std::string vehicle_map_text[2];
extern std::atomic<bool> vehicle_map_new[2];
extern std::atomic<bool> unpaced;          // developer option (testing only): no 60 fps limit, no sound; not saved
// The minimap (Android, landscape): the screen not shown, drawn small in this rectangle of the window (pixels; w 0: off).
// DsPad.java places it (the bottom-left corner by default) and swaps the screens when it is tapped.
extern std::atomic<int> map_x, map_y, map_w, map_h;
extern std::atomic<int> map_dy;      // the minimap is drawn this far up from its place (pixels): a text box is under it
extern std::atomic<bool> map_hidden;  // the game shows no HUD now (a cutscene): the minimap is not drawn
extern std::atomic<int> map_hot;      // PC: its frame lit (0 idle, 1 the mouse over it or dragging, 2 the edit mode)

// Spirit Flute accessibility & single-screen duet layout.
extern std::atomic<bool> flute_active;  // the game is on the Spirit Flute / Duet screen
extern std::atomic<int> flute_pipe;     // held pipe button 0..5 (-1: none)
extern std::atomic<int> flute_song;     // one-shot song auto-play request 0..4 (-1: none)
extern std::atomic<int> flute_single;   // 1: single-screen flute/duet layout on, 0: off
extern std::atomic<bool> flute_auto_duet;  // optional Lokomo duet auto-pass (default off)

// Physical keyboard map ("key_map" as in settings.ini), new when key_map_new is set.
extern std::mutex key_map_mutex;
extern std::string key_map_text;
extern std::atomic<bool> key_map_new;

// In-game Dev Menu bridge (Android JNI -> PH / ST frontend).
extern std::atomic<bool> dev_enabled;
extern std::atomic<bool> debug_overlay_state;
extern std::atomic<int> debug_overlay_req;   // -1: none, 0: off, 1: on
extern std::atomic<int> debug_speed_state;   // 0..3 (1x, 2x, 4x, 8x or 0=1x)
extern std::atomic<int> debug_speed_req;     // -1: none, >=0: speed index
extern std::atomic<bool> debug_hold_state;
extern std::atomic<int> debug_hold_req;      // -1: none, 0: run, 1: hold/pause
extern std::atomic<int> debug_step_req;      // >0: step N frames
extern std::atomic<bool> debug_save_req;
extern std::atomic<bool> debug_load_req;
// The dev sandbox (save_sink.hpp): on or not, whether there is a dev save to start it on, and what the menu asks for.
extern std::atomic<bool> sandbox_state;
extern std::atomic<bool> sandbox_available;
extern std::atomic<int> sandbox_req;         // 0: none, 1: on (the dev save afresh), 2: off (the player's save)
// Dev states (dev_states.hpp): how many are kept, and what the menu asks for.
extern std::atomic<int> dev_states_count;
extern std::atomic<int> dev_state_req;       // 0: none, 1: quick save, 2: quick load

extern std::mutex dev_data_mutex;
extern std::vector<std::string> test_states_list;
extern std::string load_test_state_req;
extern std::vector<std::string> sandbox_saves_list;  // the story saves (dev/saves/, dev_save.hpp): their labels
extern int load_sandbox_save_req;                     // -1: none; else the story save to start the dev sandbox on
extern std::vector<std::string> warp_courses_list;
extern std::string warp_where_text;
extern std::string warp_armed_text;
extern std::atomic<int> warp_arm_course_req;  // -1: none
extern std::atomic<int> warp_arm_exit_req;    // -1: none
extern std::atomic<bool> warp_cancel_req;

}  // namespace ntr::pad
