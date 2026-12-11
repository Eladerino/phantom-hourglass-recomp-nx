add_executable(test_game_registry ${NTR_ENGINE_DIR}/tests/test_game_registry.cpp)
target_link_libraries(test_game_registry PRIVATE ntr_common)
add_test(NAME game_registry COMMAND test_game_registry)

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
# The one-tap DS lid (runtime/src/lid_pulse.hpp): a pulse's length, repeated taps, the held lid alongside.
add_executable(test_lid_pulse ${NTR_ENGINE_DIR}/tests/test_lid_pulse.cpp)
target_include_directories(test_lid_pulse PRIVATE ${NTR_ENGINE_DIR}/runtime/src)
find_package(Threads REQUIRED)
target_link_libraries(test_lid_pulse PRIVATE Threads::Threads)
add_test(NAME lid_pulse COMMAND test_lid_pulse)

add_executable(test_suite_launcher
  ${NTR_ENGINE_DIR}/tests/test_suite_launcher.cpp
  ${NTR_ENGINE_DIR}/frontend/src/pc_updater.cpp
)
target_include_directories(test_suite_launcher PRIVATE ${NTR_ENGINE_DIR}/frontend/src)
target_link_libraries(test_suite_launcher PRIVATE SDL3::SDL3-static)
if(WIN32)
  target_link_libraries(test_suite_launcher PRIVATE winhttp)
endif()
add_test(NAME suite_launcher COMMAND test_suite_launcher)
