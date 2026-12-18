add_library(k5000_kc1 STATIC
    Multi.cpp)
add_library(k5000::kc1 ALIAS k5000_kc1)

target_include_directories(k5000_kc1 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_kc1 PUBLIC k5000::core)
