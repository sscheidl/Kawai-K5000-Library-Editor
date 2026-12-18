add_library(k5000_fat12 STATIC
    Image.cpp
    Writer.cpp)
add_library(k5000::fat12 ALIAS k5000_fat12)

target_include_directories(k5000_fat12 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_fat12 PUBLIC k5000::core)
