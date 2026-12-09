add_executable(test_game_registry ${NTR_ENGINE_DIR}/tests/test_game_registry.cpp)
target_link_libraries(test_game_registry PRIVATE ntr_common)
add_test(NAME game_registry COMMAND test_game_registry)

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
