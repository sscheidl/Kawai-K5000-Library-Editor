add_executable(k5000cli main.cpp)
target_link_libraries(k5000cli PRIVATE k5000::core k5000::ka1 k5000::kaa k5000::library k5000::sysex k5000::kc1 k5000::midi)
set_target_properties(k5000cli PROPERTIES OUTPUT_NAME k5000cli)
