# The real SysEx page against a real K5000. Every case skips itself unless
# K5000_HW_MIDI_IN and K5000_HW_MIDI_OUT name the ports, so this is safe to
# run anywhere; see docs/HARDWARE_ACCEPTANCE.md.
add_executable(k5000_gui_hardware_tests test_gui_hardware.cpp)
target_link_libraries(k5000_gui_hardware_tests PRIVATE k5000::gui k5000::project_options Qt6::Test)
set_target_properties(k5000_gui_hardware_tests PROPERTIES AUTOMOC ON)

add_test(NAME gui_hardware_tests COMMAND k5000_gui_hardware_tests)
set_tests_properties(gui_hardware_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")