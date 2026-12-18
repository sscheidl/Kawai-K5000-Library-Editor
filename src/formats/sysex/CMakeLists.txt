add_library(k5000_sysex STATIC
    Frames.cpp
    K5000.cpp)
add_library(k5000::sysex ALIAS k5000_sysex)

target_include_directories(k5000_sysex PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_sysex PUBLIC k5000::core k5000::ka1 k5000::kc1)
