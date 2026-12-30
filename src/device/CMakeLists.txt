# K5000 device protocol over an abstract transport (stage E4), and the real
# MIDI port behind it (see docs/ARCHITECTURE.md).
add_library(k5000_device STATIC
    K5000Session.cpp
    Transport.cpp)
add_library(k5000::device ALIAS k5000_device)

target_include_directories(k5000_device PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_device PUBLIC k5000::core k5000::sysex)

# k5000::midi always exists and always provides makeSystemMidiPort(). With the
# TAUREON MIDI Engine it opens a WinMM port; without it there is none.
if(K5000_ENABLE_MIDI)
    string(SUBSTRING "${K5000_MIDI_ENGINE_REVISION}" 0 7 engine_short_revision)
    add_library(k5000_midi STATIC
        midi/EngineMidiPort.cpp
        midi/SystemMidiPort.cpp)
    target_include_directories(k5000_midi PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/midi/include")
    target_link_libraries(k5000_midi
        PUBLIC k5000::device TaureonMidiEngine::MidiEngine
        PRIVATE TaureonMidiEngine::WinmmTransport k5000::project_options)
    target_compile_definitions(k5000_midi
        PUBLIC K5000_HAS_MIDI_ENGINE
        PRIVATE K5000_MIDI_ENGINE_REVISION="${engine_short_revision}")
else()
    add_library(k5000_midi STATIC midi/NoMidiPort.cpp)
    target_link_libraries(k5000_midi PUBLIC k5000::device PRIVATE k5000::project_options)
endif()
add_library(k5000::midi ALIAS k5000_midi)