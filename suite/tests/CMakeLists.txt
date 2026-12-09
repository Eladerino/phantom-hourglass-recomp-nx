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
