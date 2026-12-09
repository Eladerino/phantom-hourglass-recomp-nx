// The PC launcher: a window shown before the game starts (PC builds that build the game from the player's ROM,
// PH_PC_SETUP), laid out like the OpenGOAL launcher: a header with the version, an icon rail (the game, settings,
// quit), the game's page (a drawn background, the title, PLAY / CONTINUE) and a settings page with two tabs (Display:
// the main settings; Game files: Change ROM, Rebuild game, Open data folder, Report a bug). Mouse, keyboard (arrows, Enter, Esc) and
// gamepad (D-pad, A, B, shoulder buttons). Text: the embedded Inter font (stb_truetype).
// It only shows what main.cpp gives it (View) and says what was chosen (Action); main.cpp does the work.
#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "button_map.hpp"
#include "vehicle_binds.hpp"

namespace ntr::launcher {

enum class Action {
    None,
    Play,
    Continue,
    ChangeRom,
    Rebuild,
    OpenFolder,
    ReportBug,
    Migrate,
    Quit,
    Changed,
    ControlsChanged,
    SelectGame,
    Install,
    Uninstall,
    ImportLegacy
};

struct GameEntry {
    std::string id;
    std::string short_name;
    std::string series;
    std::string title;
    int art = 0;
    uint32_t accent = 0xF5A524;
    bool installed = false;
    bool can_play = false;
    std::string rom_line;
    std::string game_line;
    std::string resume_time;
    std::string migrate_line;
    bool can_migrate = false;
    std::string legacy_import_line;
    bool can_import_legacy = false;
};

// A setting: its label and a line of choices (a disabled choice is greyed out and cannot be chosen).
struct Option {
    std::string label;
    std::vector<std::string> choices;
    int chosen = 0;
    std::vector<bool> enabled;
};

struct View {
    std::string app_name;     // the header: "Phantom Hourglass Recomp"
    std::string short_name;   // the rail's game tile: "PH"
    std::string series;       // over the title: "The Legend of Zelda"
    std::string title;        // "Phantom Hourglass"
    std::string version;      // "v0.1.0 (abc1234)"
    int art = 0;              // the background: 0 the sea, 1 railway tracks
    uint32_t accent = 0xF5A524;
    std::string rom_line;     // "azee.nds (USA), 64 MB" ("" = none kept)
    std::string game_line;    // "Built for this version, 41 MB"
    std::string data_dir;
    std::string resume_time;  // when the resume state was written ("" = none: no Continue)
    bool can_play = false;    // the game is built (else the big button builds it)
    std::string migrate_line; // save states made with another ROM of this game ("" = none)
    bool can_migrate = false; // there are some: Migrate opens one with its ROM
    std::vector<Option> options;
    bool has_controls = false;
    ntr::ButtonMap buttons = ntr::default_button_map();
    // The Controls tab's second page beside On foot: the game's vehicle (0 the train, 1 the ship: ntr::VehicleSet; -1
    // none), its actions' DS buttons, and whether the game drives it yet (false: the page notes they are still to come).
    int vehicle_set = -1;
    ntr::VehicleBinds vehicle_binds;
    bool vehicle_live = true;
    // Universal suite mode: when non-empty, renders SafeHouse-style multi-game rail + per-game Install/Uninstall.
    std::vector<GameEntry> games;
    int selected_game = 0;
    std::string dropped_rom_path;
};

class Window {
public:
    Window(const char* title, const unsigned char* font, size_t font_size);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool ok() const { return renderer_ != nullptr; }
    // Shows `view` until the player picks something. Action::Changed: view.options[changed_option].chosen was changed.
    Action run(View& view);
    int changed_option = -1;
    void hide();
    void show();

private:
    struct Fonts;
    struct Stop {  // something the focus can be on
        SDL_FRect at{};
        Action action = Action::None;
        int rail_page = -1;  // a rail item: the page it shows
        int rail_game = -1;  // a rail item: game index when suite mode is active
        int tab = -1;        // a settings tab
        int option = -1;     // a setting's row
        int control_ds = -1;      // 0..11 (DsButton) for Controls tab callout rows
        int control_preset = -1;  // 0=Xbox, 1=Nintendo, 2=Reset, 3=the vehicle's defaults
        int control_mode = -1;    // the Controls tab's page chips: 0 On foot, 1 the vehicle
        int control_action = -1;  // a vehicle action's row (vehicle_binds.hpp)
        std::string text;
        bool enabled = true, primary = false, rail = false;
        std::vector<SDL_FRect> chips;
    };
    std::vector<Stop> layout(const View& view) const;
    // The Game files rows' card bounds: up to six rows between the tabs and the panel's note line.
    SDL_FRect files_card(int row, int rows) const;
    void draw(const View& view, const std::vector<Stop>& stops);
    void draw_background(const View& view);
    void draw_controller(const SDL_FRect& area, const View& view, int active_ds);
    void round_rect(const SDL_FRect& r, float radius, uint32_t rgb, int alpha = 255);
    void gradient(const SDL_FRect& r, uint32_t top, int top_alpha, uint32_t bottom, int bottom_alpha);
    void glow(float cx, float cy, float radius, uint32_t rgb, int alpha);
    float text(float x, float y, const std::string& s, int size, uint32_t rgb, int alpha = 255);
    float text_width(const std::string& s, int size) const;
    Action activate(View& view, const std::vector<Stop>& stops, int index);
    Action move(View& view, const std::vector<Stop>& stops, int dy, int dx);
    void focus_default(const std::vector<Stop>& stops);
    // `s` shortened with an ellipsis to fit `max_w` layout units.
    std::string fit(const std::string& s, int size, float max_w) const;
    // The layout's size follows the window's shape (no bars), and the font is packed again at the window's pixel scale
    // when that changes (sharp text after a resize or fullscreen).
    void fit_window();
    void pack_font(float scale);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* disc_ = nullptr;  // an anti-aliased white disc (round corners)
    SDL_Texture* soft_ = nullptr;  // a soft white spot (glows)
    std::unique_ptr<Fonts> fonts_;
    const unsigned char* font_ = nullptr;  // the embedded font (pack_font)
    size_t font_size_ = 0;
    float w_ = 960, h_ = 600;  // the layout's size: at least 960 x 600, the window's shape
    std::vector<SDL_Gamepad*> pads_;
    int page_ = 0, tab_ = 0, focus_ = -1, hover_ = -1, listening_ds_ = -1;
    int controls_mode_ = 0;        // the Controls tab's page: 0 On foot, 1 the vehicle
    int listening_action_ = -1;    // a vehicle action waiting for its button
    std::string listen_note_;      // why the last button pressed for it was not taken
    void stop_listening() { listening_ds_ = listening_action_ = -1, listen_note_.clear(); }
    // A vehicle action takes the DS button a pad button / key is; false (and a note) for one that is no DS button.
    bool bind_action_pad(View& v, int pad);
    bool bind_action_key(View& v, int scancode);
    int stick_dx_ = 0, stick_dy_ = 0;
    uint64_t stick_next_ms_ = 0;
    bool keys_ = false;  // the focus ring shows (keyboard or gamepad in use)
    uint64_t start_ = 0;
};

}  // namespace ntr::launcher
