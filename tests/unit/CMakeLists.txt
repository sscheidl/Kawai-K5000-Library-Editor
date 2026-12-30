add_executable(k5000_unit_tests
    test_bank_export.cpp
    test_command_stack.cpp
    test_device_k5000.cpp
    test_device_transport.cpp
    test_export.cpp
    test_fat12.cpp
    test_fat12_writer.cpp
    test_ka1_parser.cpp
    test_ka1_writer.cpp
    test_kc1.cpp
    test_kaa_bank.cpp
    test_kaa_writer.cpp
    test_library_import.cpp
    test_project.cpp
    test_sha256.cpp
    test_sysex_frames.cpp
    test_sysex_k5000.cpp
    test_verification.cpp
    test_workspace.cpp
    Fixtures.cpp
    ImageFixtures.cpp
    TempDir.cpp)

target_include_directories(k5000_unit_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(k5000_unit_tests PRIVATE
    k5000_test_support
    k5000::core
    k5000::ka1
    k5000::kaa
    k5000::library
    k5000::fat12
    k5000::kc1
    k5000::sysex
    k5000::device)

# The adapter over the TAUREON MIDI Engine exists only in a build with MIDI.
if(K5000_ENABLE_MIDI)
    target_sources(k5000_unit_tests PRIVATE test_device_midi_port.cpp)
    target_link_libraries(k5000_unit_tests PRIVATE k5000::midi)
endif()

catch_discover_tests(k5000_unit_tests)
