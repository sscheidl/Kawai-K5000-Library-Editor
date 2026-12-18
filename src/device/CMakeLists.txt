# K5000 device protocol over an abstract transport (stage E4). No real MIDI
# port adapter exists in this tree; see docs/ARCHITECTURE.md.
add_library(k5000_device STATIC
    K5000Session.cpp
    Transport.cpp)
add_library(k5000::device ALIAS k5000_device)

target_include_directories(k5000_device PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_device PUBLIC k5000::core k5000::sysex)
