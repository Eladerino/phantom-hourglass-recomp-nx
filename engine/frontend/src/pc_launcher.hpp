// The PC launcher (Phantom Tracks & standalone PH/ST): SDL3 2D renderer + embedded Inter font (stb_truetype) +
// embedded PNG cover art (SDL_LoadPNG_IO). Sidebar rail + Hero view + Unified Settings + About view.
#pragma once

#include <SDL3/SDL.h>

#include <array>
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
    ImportLegacy,
    ChangeScope,
    RestoreDefaults,
    CheckUpdates,
    DownloadUpdate,
    ApplyUpdate,
    LaunchTestState,
    OpenGitHub,
    OpenControllerMap,
    CloseControllerMap,
};

enum class Category {
    Display = 0,
    Graphics = 1,
    Controls = 2,
    Game = 3,
    Launcher = 4,
    Games = 5,
    Advanced = 6,
    Count = 7,
};

struct GameEntry {
    std::string id;
    std::string short_name;
    std::string series;
    std::string title;
    std::string subtitle;
    int art = 0;
    uint32_t accent = 0x22B8CF;
    bool installed = false;
    bool can_play = false;
    std::string rom_line;
    std::string game_line;
    std::string resume_time;
    std::string migrate_line;
    bool can_migrate = false;
    std::string legacy_import_line;
    bool can_import_legacy = false;
    const unsigned char* cover_png = nullptr;
    size_t cover_png_size = 0;
};

struct Option {
    enum class Kind { Stepper, Toggle, Action };

    std::string label;
    std::vector<std::string> choices;
    int chosen = 0;
    std::vector<bool> enabled;
    Kind kind = Kind::Stepper;
    int category = 0;  // Category index (for unified Settings)
    std::string sublabel;
    std::string key;   // optional identifier for main.cpp
};

struct View {
    std::string app_name;     // "Phantom Tracks"
    std::string short_name;   // "PH" / "ST"
    std::string series;       // "The Legend of Zelda"
    std::string title;        // "Phantom Hourglass"
    std::string subtitle;     // hero description
    std::string version;      // "v0.1.0 (abc1234)"
    int art = 0;              // 0 = sea, 1 = railway
    uint32_t accent = 0x22B8CF;
    std::string rom_line;
    std::string game_line;
    std::string data_dir;
    std::string resume_time;
    bool can_play = false;
    std::string migrate_line;
    bool can_migrate = false;
    std::vector<Option> options;
    bool has_controls = false;
    ntr::ButtonMap buttons = ntr::default_button_map();
    // The Controller Mapping page's vehicle pages beside On foot (vehicle_binds.hpp): the train's and the ship's
    // buttons (index: ntr::VehicleSet), each kept in its own game's settings.ini. Shown when vehicle_pages is set.
    bool vehicle_pages = false;
    std::array<ntr::VehicleBinds, 2> vehicle_binds{ntr::default_vehicle_binds(ntr::VehicleSet::Train),
                                                   ntr::default_vehicle_binds(ntr::VehicleSet::Boat)};

    // Suite mode fields
    std::vector<GameEntry> games;
    int selected_game = 0;
    int settings_scope = 0;  // 0 = All games (shared), 1..N = games[i-1]
    bool suite_settings = false;  // true when using 7-category unified Settings
    const unsigned char* suite_icon_png = nullptr;
    size_t suite_icon_png_size = 0;
    std::string dropped_rom_path;

    // Updater UI state
    std::string update_banner;
    std::string launcher_update_status;
    bool update_available = false;
    bool update_downloading = false;
    bool update_ready = false;
    float update_progress = 0.0f;

    // Advanced dev test states (for active game when dev=1)
    bool dev_enabled = false;
    std::vector<std::string> test_states;
    int selected_test_state = -1;

    // Optional feedback toast
    std::string toast;
};

struct BuildProgress {
    std::string title;         // e.g. "Building Phantom Hourglass"
    std::string stage_label;   // e.g. "Recompiling ROM to C..."
    std::string compiler_tag;  // e.g. "Clang -O2" or "TinyCC"
    std::string footer_note;   // e.g. "Built once on this device. Saves and settings are preserved."
    int stage_index = 0;       // 0=Unpack, 1=Recompile, 2=Compile, 3=Link
    int percent = 0;           // 0..100
    uint64_t elapsed_sec = 0;
    uint32_t accent = 0x22B8CF;
    const unsigned char* cover_png = nullptr;
    size_t cover_png_size = 0;
};

class Window {
public:
    Window(const char* title, const unsigned char* font, size_t font_size);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool ok() const { return renderer_ != nullptr; }
    Action run(View& view);
    void render_build_progress(const View& view, const BuildProgress& bp);
    void on_resize_event() { fit_window(); }
    int changed_option = -1;
    int active_category() const { return category_; }
    void hide();
    void show();

private:
    struct Fonts;
    struct CoverTex {
        const unsigned char* ptr = nullptr;
        SDL_Texture* tex = nullptr;
        int w = 0, h = 0;
    };
    struct Stop {
        SDL_FRect at{};
        Action action = Action::None;
        int rail_page = -1;     // 0 = Hero, 1 = Settings, 2 = About
        int rail_game = -1;     // game index in sidebar
        int category = -1;      // settings category index
        int scope_delta = 0;    // -1 / +1 on Game scope stepper
        int option = -1;        // index into view.options
        int option_delta = 0;   // -1 / +1 for stepper or toggle
        int control_ds = -1;    // 0..11 DsButton
        int control_extra = -1; // 0 = blow_key, 1 = lid_key
        int control_preset = -1; // 0=Nintendo, 1=Xbox, 2=DefaultKeys, 3=WasdKeys, 4=the vehicle's defaults
        int test_state = -1;    // index into view.test_states
        std::string text;
        bool enabled = true;
        bool primary = false;
        // (after the rest: some stops are built with the fields in order)
        int control_mode = -1;   // the mapping page's chips: 0 On foot, 1 Train, 2 Boat
        int control_action = -1; // a vehicle action's row (vehicle_binds.hpp)
    };

    std::vector<Stop> layout(const View& view) const;
    void draw(const View& view, const std::vector<Stop>& stops);
    void draw_background(const View& view);
    void draw_sidebar(const View& view, const std::vector<Stop>& stops, uint32_t accent);
    void draw_hero(const View& view, const std::vector<Stop>& stops, uint32_t accent);
    void draw_settings(const View& view, const std::vector<Stop>& stops, uint32_t accent);
    void draw_about(const View& view, const std::vector<Stop>& stops, uint32_t accent);
    void draw_controller_map(const View& view, const std::vector<Stop>& stops, uint32_t accent);
    void draw_controls_extra(const View& view, const std::vector<Stop>& stops, const SDL_FRect& card,
                             float y, uint32_t accent);

    SDL_Texture* ensure_png_texture(const unsigned char* data, size_t size, int* w_out = nullptr, int* h_out = nullptr);
    void round_rect(const SDL_FRect& r, float radius, uint32_t rgb, int alpha = 255);
    void round_border(const SDL_FRect& r, float radius, uint32_t rgb, int alpha = 255);
    void gradient(const SDL_FRect& r, uint32_t top, int top_alpha, uint32_t bottom, int bottom_alpha);
    void glow(float cx, float cy, float radius, uint32_t rgb, int alpha);
    float text(float x, float y, const std::string& s, int size, uint32_t rgb, int alpha = 255);
    float text_width(const std::string& s, int size) const;
    std::string fit(const std::string& s, int size, float max_w) const;
    Action activate(View& view, const std::vector<Stop>& stops, int index);
    Action move(View& view, const std::vector<Stop>& stops, int dy, int dx);
    void focus_default(const std::vector<Stop>& stops);
    void fit_window();
    void pack_font(float scale);
    uint32_t active_accent(const View& view) const;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* disc_ = nullptr;
    SDL_Texture* soft_ = nullptr;
    std::vector<CoverTex> png_cache_;
    std::unique_ptr<Fonts> fonts_;
    const unsigned char* font_ = nullptr;
    size_t font_size_ = 0;
    float w_ = 960, h_ = 600;
    std::vector<SDL_Gamepad*> pads_;
    int page_ = 0;       // 0 = Hero, 1 = Settings, 2 = About, 3 = Controller Mapping
    int category_ = 0;   // Category 0..6
    float scroll_y_ = 0; // Settings card scroll offset
    float max_scroll_ = 0;
    int focus_ = -1, hover_ = -1;
    int listening_ds_ = -1;
    int listening_extra_ = -1;  // 0 = blow_key, 1 = lid_key
    bool listening_key_ = false;
    int controls_mode_ = 0;      // the mapping page shown: 0 On foot, 1 Train, 2 Boat (vehicle set + 1)
    int listening_action_ = -1;  // a vehicle action waiting for its button
    std::string listen_note_;    // why the last button pressed for it was not taken
    // A vehicle action takes the DS button a pad button / key is; false (and a note) for one that is no DS button.
    bool bind_action_pad(View& view, int pad);
    bool bind_action_key(View& view, int scancode);
    int stick_dx_ = 0, stick_dy_ = 0;
    uint64_t stick_next_ms_ = 0;
    bool keys_ = false;
    uint64_t start_ = 0;
    float smooth_build_pct_ = 0.0f;
};

}  // namespace ntr::launcher
