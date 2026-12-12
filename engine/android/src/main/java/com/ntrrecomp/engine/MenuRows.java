package com.ntrrecomp.engine;

import java.util.ArrayList;
import java.util.List;

/**
 * The phone menu's rows: the same keys, tabs, sections, labels and order as the PC menu's
 * (engine/frontend/src/menu_model.cpp, listed in engine/tests/menu_manifest.txt), and the phone's own rows. GameMenu
 * builds its panel from these; MenuRowsTest checks them against the manifest, so a row added on one side only shows
 * up there (with the reason, when it is meant to be one side's).
 *
 * Plain Java (no Android classes): the test runs on the computer.
 */
final class MenuRows {
    private MenuRows() { }

    // The tabs, in the order shown (L / R), as on PC. DEV only for a developer.
    static final String[] TABS = {"GAME", "DISPLAY", "GRAPHICS", "CONTROLS", "STATES", "TROPHIES", "DEV", "INFO"};
    static final int GAME = 0, DISPLAY = 1, GRAPHICS = 2, CONTROLS = 3, STATES = 4, TROPHIES = 5, DEV = 6, INFO = 7;
    /** Each tab's line at the foot of the help (as on PC). */
    static final String[] TAB_INTROS = {
            "Play, language and this session.",
            "How the two screens fill your display.",
            "How the game is drawn.",
            "Buttons, sticks and the pointer.",
            "Twelve states of your own, apart from the game's saves.",
            "The game's achievements, kept on this device.",
            "For testing only: gameplay bugs may happen.",
            "This build, and the buttons outside this menu.",
    };

    // A tab's pages: the Controls tab's lists open from rows on it.
    static final String MAIN = "main", PAD = "pad", TOUCH = "touch";

    // Which games have a row.
    static final int BOTH_GAMES = 0, PH = 1, ST = 2;

    // The kinds, as on PC.
    static final String TOGGLE = "toggle", CHOICE = "choice", ACTION = "action", BUTTONS = "buttons",
            STEPPER = "stepper", CAPTURE = "capture", PAGE = "page", INFO_ROW = "info";

    static final class Row {
        final String key;       // the PC's key (the manifest's), or the phone's own
        final int tab;
        final String page;
        final String section;   // the section head it starts ("": under the one before)
        final String label;
        final String kind;
        final String help;      // what it does, on the phone
        final boolean phoneOnly;
        final int game;
        final String badge;     // "RESTART", "TEST", "SESSION", "PHONE" ("": none)

        Row(String key, int tab, String page, String section, String label, String kind, String help, boolean phoneOnly,
            int game, String badge) {
            this.key = key;
            this.tab = tab;
            this.page = page;
            this.section = section;
            this.label = label;
            this.kind = kind;
            this.help = help;
            this.phoneOnly = phoneOnly;
            this.game = game;
            this.badge = badge;
        }

        boolean inGame(boolean ph, boolean st) { return game == BOTH_GAMES || (game == PH && ph) || (game == ST && st); }
    }

    private static final List<Row> ROWS = new ArrayList<>();

    private static void add(String key, int tab, String section, String label, String kind, String help) {
        ROWS.add(new Row(key, tab, MAIN, section, label, kind, help, false, BOTH_GAMES, ""));
    }

    private static void add(String key, int tab, String page, String section, String label, String kind, String help,
                            boolean phoneOnly, int game, String badge) {
        ROWS.add(new Row(key, tab, page, section, label, kind, help, phoneOnly, game, badge));
    }

    static {
        // ---- GAME
        add("game.resume", GAME, "PLAY", "Resume", ACTION, "Back to the game. Nothing is changed.");
        add("game.report", GAME, "", "Report a bug", ACTION,
                "Writes a report with the log and shares it, so you can say what went wrong.");
        add("game.quit", GAME, "", "Quit the game", ACTION,
                "Closes the game (asking first). Where you are is kept: Continue on the start screen brings you back.");
        add("game.language", GAME, MAIN, "GAME", "Language", CHOICE,
                "The language the game speaks. Auto follows your phone. The game reads it as it starts, so it applies "
                        + "the next time you start from the title screen (not Continue).", false, BOTH_GAMES, "RESTART");
        add("game.lid", GAME, "", "Close and open the DS lid", ACTION,
                "Back to the game with the DS shut for a moment and opened again, which puts it to sleep and wakes "
                        + "it. The Lid button on the touch screen does the same.");
        add("game.menu_pause", GAME, MAIN, "", "Pause in this menu", TOGGLE,
                "The game waits while this menu is open. Off: it keeps running behind the menu, so a change shows "
                        + "live (the game still gets no buttons).", false, BOTH_GAMES, "");
        add("ship.controls", GAME, MAIN, "SHIP", "Ship controller controls", TOGGLE,
                "At sea the buttons under Ship buttons (Controls, Gamepad buttons) go and stop, jump, fire the cannon "
                        + "and open the sea chart; the triggers go and stop too, the right stick looks around. On the "
                        + "touch screen the ship is the game's own. On foot nothing changes.", false, PH, "");
        add("train.controls", GAME, MAIN, "TRAIN", "Train button controls", TOGGLE,
                "On the train the buttons under Train buttons (Controls, Gamepad buttons) move the lever, slide the "
                        + "rail switch and pull the whistle; the triggers change gear too, the right stick looks around.",
                false, ST, "");
        add("train.detent", GAME, MAIN, "", "Stop before reverse", TOGGLE,
                "Pulling the lever back stops the train at Stop first; one more press a moment later goes into "
                        + "reverse, so braking never slips into it.", false, ST, "");
        add("train.queue", GAME, MAIN, "", "Choose switch ahead", TOGGLE,
                "Left or Right before a fork picks its branch: the switch is slid when it comes up (USA release; "
                        + "elsewhere at once).", false, ST, "");
        add("train.touch", GAME, MAIN, "", "Train touch controls", TOGGLE,
                "On the train a throttle rail, a whistle and the switch's arrows are drawn over the picture; tap the "
                        + "view to tap the game (the cannon), drag it to look around. Every finger works at once. Off: "
                        + "the on-screen pad as everywhere else.", true, ST, "PHONE");
        add("train.classic_stylus", GAME, MAIN, "", "Classic stylus", TOGGLE,
                "With the touch controls, the touch screen is the stylus as on the DS (the lever and the cord by "
                        + "hand); the drawn controls still work beside it.", true, ST, "PHONE");
        add("train.throttle_left", GAME, MAIN, "", "Throttle on the left", TOGGLE,
                "The throttle rail on the left side, the whistle and the switch on the right.", true, ST, "PHONE");
        add("flute.duet", GAME, MAIN, "SPIRIT FLUTE", "Auto Duet", TOGGLE,
                "In a duet with a Lokomo, the Spirit Flute plays your part by itself. The flute's song drawer has "
                        + "the same switch.", false, ST, "");
        add("flute.song", GAME, MAIN, "", "Play a song", STEPPER,
                "Left and Right pick a song; A plays it and closes the menu. Only while the flute is out.", false, ST,
                "");

        // ---- DISPLAY
        add("display.screen", DISPLAY, "SCREENS", "Screen", CHOICE,
                "Which DS screen fills the display: the touch screen, the top screen, or both, one over the other. "
                        + "L3 swaps them while you play.");
        add("display.portrait", DISPLAY, MAIN, "", "Portrait", TOGGLE,
                "Hold the phone upright: both screens stacked, like a DS held open, the controls under them (also the "
                        + "⟳ button).", true, BOTH_GAMES, "PHONE");
        add("display.dual", DISPLAY, MAIN, "", "Dual screen", TOGGLE,
                "One DS screen on each display. Off leaves the second display to other apps.", true, BOTH_GAMES,
                "PHONE");
        add("display.second_shows", DISPLAY, MAIN, "", "Second display shows", CHOICE,
                "AYN Thor: Touch screen (its lower screen is Android's second display; touching it works). Devices "
                        + "whose lower screen is the main one, or a TV: Top screen.", true, BOTH_GAMES, "PHONE");
        add("display.picture", DISPLAY, "PICTURE", "Picture", CHOICE,
                "Sharp keeps the DS's pixels square; Smooth blends them as they are scaled up.");
        add("display.hd_text", DISPLAY, "", "HD text", TOGGLE,
                "The game's dialogue drawn as sharp, smooth text at your screen's resolution.");
        add("display.subtitles", DISPLAY, "", "Top text on touch", TOGGLE,
                "While the top screen is hidden, its dialogue is shown on the touch screen as subtitles.");
        add("display.minimap", DISPLAY, "MINIMAP", "Minimap", TOGGLE,
                "The screen not shown, small in a corner; tap it to swap the screens. Move it with Move and resize "
                        + "controls (Controls, Touch controls).");
        add("display.fps", DISPLAY, "COUNTER", "FPS counter", TOGGLE,
                "The game's frames a second. Drag it anywhere on the screen.");

        // ---- GRAPHICS
        add("graphics.renderer", GRAPHICS, "RENDERER", "Renderer", CHOICE,
                "Software draws the 3D as the DS does. OpenGL and Compute draw it on the phone's graphics chip, larger "
                        + "and wider. A GPU renderer starts the game again where you are.");
        add("graphics.resolution", GRAPHICS, "", "Resolution", CHOICE,
                "How sharp the 3D is drawn inside, before it is fitted to the screen: up to 4x on a phone. 1x is the "
                        + "DS's own size (the Software renderer).");
        add("graphics.textures", GRAPHICS, "", "3D textures", CHOICE,
                "How the 3D's textures are filtered when they are drawn larger (the OpenGL renderer). Pixels keeps "
                        + "the DS's texels; xBR redraws their edges as smooth lines and is more work.");
        add("graphics.fixes", GRAPHICS, "3D", "3D fixes", CHOICE,
                "Seams: fewer gaps between the 3D's polygons (GPU renderers). Warp: steadier textures on surfaces the "
                        + "camera looks along.");
        add("graphics.frame_rate", GRAPHICS, MAIN, "", "3D frame rate", CHOICE,
                "60 fps blends each new 3D scene with the one before, so the game's 30 fps 3D moves at 60. One frame "
                        + "more lag, and more work: on phones already below 60 fps it can slow the game.", false,
                BOTH_GAMES, "TEST");
        add("graphics.wide", GRAPHICS, "", "Widescreen", CHOICE,
                "Shows more of the world at the sides (OpenGL or Compute). A change starts the game again where you "
                        + "are.");

        // ---- CONTROLS
        add("controls.mode", CONTROLS, "PLAY", "Controls", CHOICE,
                "Auto: a controller in use brings the pointer for menus and hides the on-screen buttons; a touch "
                        + "brings them back. Controller and Touch keep one way.");
        add("controls.pad_play", CONTROLS, "", "Button actions", TOGGLE, "");
        add("controls.stick", CONTROLS, "", "Left stick", CHOICE,
                "Analog: Link walks the way you push it, running at the rim (the on-screen pad too, like the 3DS's "
                        + "circle pad). D-pad: the stick is the D-pad.");
        add("controls.pointer_speed", CONTROLS, "", "Pointer speed", CHOICE,
                "How fast the right stick and the D-pad move the controller's pointer.");
        add("controls.choice_select", CONTROLS, "", "Choices with D-pad", TOGGLE,
                "In a conversation, pick the answer with the D-pad or the stick and A, instead of tapping it.");
        add("controls.aim_mode", CONTROLS, "ITEMS", "Item aiming", CHOICE,
                "Item-aware: an item held ready (L or R) is aimed its own way: the right stick aims, RT or A uses it, "
                        + "LT is its quick action, B cancels. Classic pointer: the pointer, as on the game's screens.");
        add("controls.aim_speed", CONTROLS, "", "Aim speed", CHOICE,
                "How fast the stick draws a path or moves the reticle while aiming an item.");
        add("controls.item_hold", CONTROLS, "", "Item hold", CHOICE,
                "Hold: the item is ready while L or R is held. Toggle: a press makes it ready until the next.");
        add("controls.pad_layout", CONTROLS, "BUTTONS", "Gamepad layout", CHOICE,
                "Nintendo: the right face button is the DS's A (by position). Xbox: the button labeled A is the DS's "
                        + "A. Custom: your own, from Gamepad buttons.");
        add("controls.pad_page", CONTROLS, "", "Gamepad buttons", PAGE,
                "Change which controller button is each DS button, and the vehicle's own buttons. A button already "
                        + "in use swaps places.");
        add("controls.reset", CONTROLS, "", "Reset all buttons and keys", ACTION,
                "Puts every controller button and key back as it was at first.");
        add("controls.touch_page", CONTROLS, MAIN, "TOUCH", "Touch controls", PAGE,
                "The on-screen controls: which are shown, how solid and how large, and where they are.", true,
                BOTH_GAMES, "PHONE");

        // The Gamepad buttons page.
        final String[] ds = {"A", "B", "X", "Y", "L", "R", "Start", "Select", "Up", "Down", "Left", "Right"};
        for (int i = 0; i < ds.length; i++)
            add("bind.pad." + ds[i].toLowerCase(java.util.Locale.US), CONTROLS, PAD,
                    i == 0 ? "DS BUTTONS ON YOUR GAMEPAD" : "", "DS " + ds[i], CAPTURE,
                    "Press A, then the controller button for the DS's " + ds[i] + ". B cancels. L3, R3 and Home keep "
                            + "their own uses.", false, BOTH_GAMES, "");
        add("bind.pad_reset", CONTROLS, PAD, "", "Reset all buttons and keys", ACTION,
                "Puts every controller button and key back as it was at first.", false, BOTH_GAMES, "");
        add("bind.vehicle", CONTROLS, PAD, "VEHICLE BUTTONS", "Vehicle buttons", CAPTURE,
                "While the train runs (or the ship sails) these buttons are its own, whatever they are on foot; the "
                        + "rest work as on foot.", true, BOTH_GAMES, "PHONE");
        add("bind.vehicle_reset", CONTROLS, PAD, "", "Reset vehicle buttons", ACTION,
                "Puts the vehicle's buttons back as they were at first.", true, BOTH_GAMES, "PHONE");

        // The Touch controls page.
        add("touch.edit", CONTROLS, TOUCH, "TOUCH CONTROLS", "Move and resize controls", ACTION,
                "Closes this menu: drag a control to move it, pinch to size it, then tap Done.", true, BOTH_GAMES,
                "PHONE");
        add("touch.group", CONTROLS, TOUCH, "", "Shown controls", TOGGLE,
                "Each group of on-screen controls on or off.", true, BOTH_GAMES, "PHONE");
        add("touch.opacity", CONTROLS, TOUCH, "LOOK", "Opacity", CHOICE,
                "How solid the on-screen controls are.", true, BOTH_GAMES, "PHONE");
        add("touch.size", CONTROLS, TOUCH, "", "Size", CHOICE, "How large the on-screen controls are.", true,
                BOTH_GAMES, "PHONE");

        // ---- STATES and TROPHIES: their own layouts. TROPHIES on the phone: the game's own trophy list.
        add("trophies.open", TROPHIES, MAIN, "TROPHIES", "Trophies", ACTION,
                "The game's achievements, kept on this device: what is unlocked, and what is left.", true, BOTH_GAMES,
                "");

        // ---- DEV (the shared developer rows' keys, dev_menu.hpp; their labels follow the moment)
        add("dev.sandbox", DEV, MAIN, "DEVELOPER (TESTING ONLY)", "Dev sandbox", BUTTONS,
                "Start the game again on a 100% save. Your own save is not touched.", false, BOTH_GAMES, "");
        add("dev.sandbox_saves", DEV, MAIN, "", "Story saves", STEPPER,
                "A save at each point of the game (dev/saves/); Load starts the game again on it in the dev sandbox.",
                false, BOTH_GAMES, "");
        add("dev.states", DEV, MAIN, "", "Dev states", BUTTONS,
                "A save state of this moment kept apart from your slots, and the newest one back.", false, BOTH_GAMES,
                "");
        add("dev.jump", DEV, MAIN, "TEST STATES", "Jump to (test states)", STEPPER,
                "Left and Right pick a test state; A loads it.", false, BOTH_GAMES, "");
        add("dev.overlay", DEV, MAIN, "DEBUG", "Debug overlay", TOGGLE,
                "Shows the renderer, the timing and where Link is.", false, BOTH_GAMES, "");
        add("dev.speed", DEV, MAIN, "", "Game speed", CHOICE, "Run the game at 1x, 2x, 4x, or as fast as it can.",
                false, BOTH_GAMES, "");
        add("dev.hold", DEV, MAIN, "", "Pause / Hold", TOGGLE, "Pause the game to look, or step it a frame at a time.",
                true, BOTH_GAMES, "PHONE");
        add("dev.step", DEV, MAIN, "", "Frame step", ACTION, "One frame forward, while held.", true, BOTH_GAMES,
                "PHONE");
        add("dev.actions", DEV, MAIN, "", "Debug", BUTTONS,
                "Debug save keeps this moment as the debug state; Debug load goes back to it (asking first).", false,
                BOTH_GAMES, "");
        add("dev.warp", DEV, MAIN, "WARP", "Warp to (at the next exit)", STEPPER,
                "Left and Right pick a place; A arms the warp, taken at the next exit.", false, BOTH_GAMES, "");
        add("dev.warp_place", DEV, MAIN, "", "Warp: map and entrance", BUTTONS, "The map in that place.", false,
                BOTH_GAMES, "");

        // ---- INFO
        add("info.build", INFO, "THIS GAME", "Version", INFO_ROW, "");
        add("info.rom", INFO, "", "Game", INFO_ROW, "");
        add("info.fps", INFO, "", "Frames a second", INFO_ROW, "");
        add("info.buttons", INFO, "CONTROLS", "Buttons outside this menu", INFO_ROW, "");
        add("info.menu", INFO, "", "In this menu", INFO_ROW, "");
        add("info.unpaced", INFO, MAIN, "TESTING", "Unpaced (testing only)", TOGGLE,
                "No 60 fps limit and no sound: the game runs as fast as this device can. Gameplay bugs may happen. "
                        + "Not kept: every start is paced again.", false, BOTH_GAMES, "SESSION");
        add("info.dev", INFO, MAIN, "", "Developer tab", TOGGLE,
                "Shows the DEV tab: the dev sandbox, story saves, test states, warps and the debug overlay. For "
                        + "testing only: gameplay bugs may happen there. Kept until you turn it off.", false,
                BOTH_GAMES, "");
    }

    /**
     * The PC's rows the phone leaves out, and why (MenuRowsTest: every other PC row must be here too). The dev rows
     * not here that the PC has: the phone's developer section is its own (dev_menu.hpp's rows that need a file
     * browser or a keyboard).
     */
    static final String[][] PC_ONLY = {
            {"game.continue", "the phone continues from its start screen (Continue there)"},
            {"display.fullscreen", "a phone game is always full screen"},
            {"display.minimap_edit", "the phone moves the minimap with Move and resize controls (Touch controls)"},
            {"controls.key_layout", "keyboard keys: the PC launcher sets them for the phone"},
            {"controls.key_page", "keyboard keys: the PC launcher sets them for the phone"},
            {"bind.key.", "keyboard keys: the PC launcher sets them for the phone"},
            {"bind.blow", "the phone has its microphone and the Blow button on the touch screen"},
            {"bind.lid", "the phone has the Lid button on the touch screen"},
            {"bind.key_reset", "keyboard keys: the PC launcher sets them for the phone"},
            {"dev.sandbox_file1", "the story save's files: the PC's file paths"},
            {"dev.sandbox_file2", "the story save's files: the PC's file paths"},
            {"dev.state_list", "the dev state list: keep and delete are the PC's (its files)"},
            {"dev.flag_diff", "the flag diff writes to the PC's log"},
    };

    /** A PC row's reason for not being on the phone, or null. */
    static String pcOnlyReason(String key) {
        for (String[] p : PC_ONLY)
            if (key.equals(p[0]) || (p[0].endsWith(".") && key.startsWith(p[0]))) return p[1];
        return null;
    }

    /** The row with this key (the phone builds its rows by key: a key not here is a mistake). */
    static Row get(String key) {
        for (Row r : ROWS)
            if (r.key.equals(key)) return r;
        throw new IllegalArgumentException("no menu row " + key);
    }

    /** Every row, in order. */
    static List<Row> all() { return new ArrayList<>(ROWS); }

    /** A tab's rows (a page of it) for this game, in order. */
    static List<Row> rows(int tab, String page, boolean ph, boolean st) {
        final List<Row> out = new ArrayList<>();
        for (Row r : ROWS)
            if (r.tab == tab && r.page.equals(page) && r.inGame(ph, st)) out.add(r);
        return out;
    }
}
