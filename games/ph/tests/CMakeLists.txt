# The game's tests (this folder) and the engine's (engine/tests), built for this game.
add_executable(test_common test_common.cpp)
target_link_libraries(test_common PRIVATE ntr_common)
add_test(NAME common COMMAND test_common)

# Frame interpolation's stream matching and blending (no melonDS or game data needed).
add_executable(test_gx ${NTR_ENGINE_DIR}/tests/test_gx.cpp ${NTR_ENGINE_DIR}/runtime/src/gx_match.cpp)
target_include_directories(test_gx PRIVATE ${NTR_ENGINE_DIR}/runtime/src)
add_test(NAME gx COMMAND test_gx)

# What the DS sees of the host's buttons (taps, mashing) against a game that reads them every second frame.
add_executable(test_input ${NTR_ENGINE_DIR}/tests/test_input.cpp)
target_include_directories(test_input PRIVATE ${NTR_ENGINE_DIR}/runtime/src)
add_test(NAME input COMMAND test_input)

# The one-tap lid (runtime/src/lid_pulse.hpp): a pulse's length, repeated taps, the held lid alongside.
add_executable(test_lid_pulse ${NTR_ENGINE_DIR}/tests/test_lid_pulse.cpp)
target_include_directories(test_lid_pulse PRIVATE ${NTR_ENGINE_DIR}/runtime/src)
find_package(Threads REQUIRED)
target_link_libraries(test_lid_pulse PRIVATE Threads::Threads)
add_test(NAME lid_pulse COMMAND test_lid_pulse)

# The temple's crest door: the lid closed for the player when a sea chart is opened there (frontend/src/ph_crest.hpp).
add_executable(test_crest test_crest.cpp)
target_include_directories(test_crest PRIVATE ${NTR_GAME_DIR}/frontend/src)
add_test(NAME crest COMMAND test_crest)

# Local offline achievements evaluator & persistence (RetroAchievements set #14323).
if(TARGET SDL3::Headers)
add_executable(test_achievements test_achievements.cpp ${NTR_GAME_DIR}/frontend/src/achievements.cpp)
target_include_directories(test_achievements PRIVATE ${NTR_GAME_DIR}/frontend/src ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
target_link_libraries(test_achievements PRIVATE SDL3::Headers)
add_test(NAME achievements COMMAND test_achievements)
endif()

# The pad editor's button map: defaults, presets, rebinding with swaps, the settings file (no SDL needed).
add_executable(test_button_map ${NTR_ENGINE_DIR}/tests/test_button_map.cpp ${NTR_ENGINE_DIR}/frontend/src/button_map.cpp)
target_include_directories(test_button_map PRIVATE ${NTR_GAME_DIR}/frontend/src ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME button_map COMMAND test_button_map)

# The PC minimap's place and mouse (frontend/src/minimap.hpp, header only): placement, clamp, settings text, drag/resize.
add_executable(test_minimap ${NTR_ENGINE_DIR}/tests/test_minimap.cpp)
target_include_directories(test_minimap PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME minimap COMMAND test_minimap)

# Button actions: what the game still sees of the buttons, and the pointer on the game's screens (no game needed).
add_executable(test_actions test_actions.cpp ${NTR_GAME_DIR}/frontend/src/ph_actions.cpp)
target_include_directories(test_actions PRIVATE ${NTR_GAME_DIR}/frontend/src ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME actions COMMAND test_actions)
# The controller's pointer (frontend/src/pointer.hpp): on demand with the right stick, its speed (no game needed).
add_executable(test_pointer ${NTR_ENGINE_DIR}/tests/test_pointer.cpp)
target_include_directories(test_pointer PRIVATE ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME pointer COMMAND test_pointer)

# The dialogue choice selector (frontend/src/choice_select.hpp): the answers among the text boxes, Up / Down, A's tap.
add_executable(test_choice_select ${NTR_ENGINE_DIR}/tests/test_choice_select.cpp)
target_include_directories(test_choice_select PRIVATE ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME choice_select COMMAND test_choice_select)
add_executable(test_shop_select ${NTR_ENGINE_DIR}/tests/test_shop_select.cpp)
target_include_directories(test_shop_select PRIVATE ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME shop_select COMMAND test_shop_select)

# The touch menus' selector (frontend/src/menu_select.hpp): OAM boxes, panels by their pieces, the input contract.
add_executable(test_menu_select ${NTR_ENGINE_DIR}/tests/test_menu_select.cpp)
target_include_directories(test_menu_select PRIVATE ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME menu_select COMMAND test_menu_select)

# Phantom Hourglass's menu bars (frontend/src/ph_menus.hpp) against the measured sprites of each bar and other screens.
add_executable(test_menus test_menus.cpp)
target_include_directories(test_menus PRIVATE ${NTR_GAME_DIR}/frontend/src ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME menus COMMAND test_menus)

# The developer menu both games share (frontend/src/dev_menu.cpp): its rows, the test state library, the debug
# overlay's layout at every window shape (no SDL needed).
add_executable(test_dev_menu ${NTR_ENGINE_DIR}/tests/test_dev_menu.cpp ${NTR_ENGINE_DIR}/frontend/src/dev_menu.cpp)
target_include_directories(test_dev_menu PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME dev_menu COMMAND test_dev_menu)

# The PC menu both games share (frontend/src/menu.hpp, menu_model.hpp): its rows against tests/menu_manifest.txt,
# every row of the menu before its tabs, the choices, and the keys, gamepad buttons and mouse (no window needed).
if(TARGET SDL3::Headers)
add_executable(test_menu ${NTR_ENGINE_DIR}/tests/test_menu.cpp ${NTR_ENGINE_DIR}/frontend/src/menu.cpp
               ${NTR_ENGINE_DIR}/frontend/src/menu_model.cpp ${NTR_ENGINE_DIR}/frontend/src/ui_text.cpp
               ${NTR_ENGINE_DIR}/frontend/src/dev_menu.cpp ${NTR_ENGINE_DIR}/frontend/src/button_map.cpp)
target_include_directories(test_menu PRIVATE ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include
                           ${NTR_ENGINE_DIR}/third_party/stb)
target_compile_definitions(test_menu PRIVATE "MENU_MANIFEST=\"${NTR_ENGINE_DIR}/tests/menu_manifest.txt\""
                           "MENU_TEST_FONT=\"${NTR_ENGINE_DIR}/frontend/res/fonts/Inter-Bold.ttf\"")
target_link_libraries(test_menu PRIVATE SDL3::Headers)
add_test(NAME menu COMMAND test_menu)
endif()

# Where the game's saves are written (frontend/src/save_sink.cpp): the player's file or the dev sandbox's; the
# sandbox never writes the player's file (no SDL needed).
add_executable(test_save_sink ${NTR_ENGINE_DIR}/tests/test_save_sink.cpp ${NTR_ENGINE_DIR}/frontend/src/save_sink.cpp)
target_include_directories(test_save_sink PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME save_sink COMMAND test_save_sink)

# The dev sandbox's save (frontend/src/dev_save.cpp): unpacking what tools/embed_dev_save.py packs (no SDL needed).
add_executable(test_dev_save ${NTR_ENGINE_DIR}/tests/test_dev_save.cpp ${NTR_ENGINE_DIR}/frontend/src/dev_save.cpp)
target_include_directories(test_dev_save PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME dev_save COMMAND test_dev_save)
# The dev sandbox's save pack (frontend/src/save_pack.cpp): inflate, the zip reader, the readme and the import.
add_executable(test_save_pack ${NTR_ENGINE_DIR}/tests/test_save_pack.cpp ${NTR_ENGINE_DIR}/frontend/src/save_pack.cpp ${NTR_ENGINE_DIR}/frontend/src/dev_save.cpp)
target_include_directories(test_save_pack PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME save_pack COMMAND test_save_pack)

# Developer save states (frontend/src/dev_states.cpp): file names, descriptions, the list, the quick saves kept.
add_executable(test_dev_states ${NTR_ENGINE_DIR}/tests/test_dev_states.cpp ${NTR_ENGINE_DIR}/frontend/src/dev_states.cpp)
target_include_directories(test_dev_states PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME dev_states COMMAND test_dev_states)

# The CPU model in bug reports and the log (frontend/src/cpu_info.cpp): /proc/cpuinfo parsing, name tidying.
add_executable(test_cpu_info ${NTR_ENGINE_DIR}/tests/test_cpu_info.cpp ${NTR_ENGINE_DIR}/frontend/src/cpu_info.cpp)
target_include_directories(test_cpu_info PRIVATE ${NTR_GAME_DIR}/frontend/src ${NTR_ENGINE_DIR}/frontend/src)
if(WIN32)
  target_link_libraries(test_cpu_info PRIVATE advapi32)
endif()
add_test(NAME cpu_info COMMAND test_cpu_info)

# Vehicle controls (frontend/src/touch_seq.hpp, vehicle_input.hpp, touch_zones.hpp): touch sequences, the input blend,
# the touch zones (no SDL needed).
add_executable(test_touch_seq ${NTR_ENGINE_DIR}/tests/test_touch_seq.cpp ${NTR_ENGINE_DIR}/frontend/src/touch_seq.cpp)
target_include_directories(test_touch_seq PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME touch_seq COMMAND test_touch_seq)
add_executable(test_vehicle_input ${NTR_ENGINE_DIR}/tests/test_vehicle_input.cpp ${NTR_ENGINE_DIR}/frontend/src/vehicle_input.cpp)
target_include_directories(test_vehicle_input PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME vehicle_input COMMAND test_vehicle_input)
add_executable(test_touch_zones ${NTR_ENGINE_DIR}/tests/test_touch_zones.cpp ${NTR_ENGINE_DIR}/frontend/src/touch_zones.cpp ${NTR_ENGINE_DIR}/frontend/src/vehicle_input.cpp)
target_include_directories(test_touch_zones PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME touch_zones COMMAND test_touch_zones)
add_executable(test_vehicle_binds ${NTR_ENGINE_DIR}/tests/test_vehicle_binds.cpp ${NTR_ENGINE_DIR}/frontend/src/vehicle_binds.cpp ${NTR_ENGINE_DIR}/frontend/src/button_map.cpp)
target_include_directories(test_vehicle_binds PRIVATE ${NTR_ENGINE_DIR}/frontend/src ${NTR_ENGINE_DIR}/runtime/include)
add_test(NAME vehicle_binds COMMAND test_vehicle_binds)
# Item-aware aiming (frontend/src/stroke.hpp, item_aim.hpp): the pen's timing rules and each profile (no SDL needed).
add_executable(test_stroke ${NTR_ENGINE_DIR}/tests/test_stroke.cpp ${NTR_ENGINE_DIR}/frontend/src/stroke.cpp ${NTR_ENGINE_DIR}/frontend/src/touch_seq.cpp)
target_include_directories(test_stroke PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME stroke COMMAND test_stroke)
add_executable(test_item_aim ${NTR_ENGINE_DIR}/tests/test_item_aim.cpp ${NTR_ENGINE_DIR}/frontend/src/item_aim.cpp ${NTR_ENGINE_DIR}/frontend/src/stroke.cpp ${NTR_ENGINE_DIR}/frontend/src/touch_seq.cpp)
target_include_directories(test_item_aim PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME item_aim COMMAND test_item_aim)
# The ship's controls (frontend/src/ph_boat.cpp): the lever read back and flipped, the jump, the cannon, the view.
add_executable(test_boat test_boat.cpp ${NTR_GAME_DIR}/frontend/src/ph_boat.cpp ${NTR_ENGINE_DIR}/frontend/src/touch_seq.cpp
                         ${NTR_ENGINE_DIR}/frontend/src/vehicle_input.cpp)
target_include_directories(test_boat PRIVATE ${NTR_GAME_DIR}/frontend/src ${NTR_ENGINE_DIR}/frontend/src)
add_test(NAME boat COMMAND test_boat)
