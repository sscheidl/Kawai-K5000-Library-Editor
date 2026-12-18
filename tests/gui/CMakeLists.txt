# GUI tests run the real widgets on Qt's offscreen platform, so they need no
# display. Qt Test ships with Qt itself; it adds no dependency beyond Qt.
add_executable(k5000_gui_tests
    test_gui.cpp
    ../unit/Fixtures.cpp
    ../unit/ImageFixtures.cpp
    ../unit/TempDir.cpp)

target_include_directories(k5000_gui_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../unit")
target_link_libraries(k5000_gui_tests PRIVATE k5000::gui k5000::project_options Qt6::Test)
set_target_properties(k5000_gui_tests PROPERTIES AUTOMOC ON)

add_test(NAME gui_tests COMMAND k5000_gui_tests)
set_tests_properties(gui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
