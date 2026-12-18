add_executable(k5000_golden_tests
    test_corpus.cpp
    test_formats_corpus.cpp
    test_image_corpus.cpp
    test_library_corpus.cpp
    test_rename_corpus.cpp
    test_sysex_corpus.cpp
    ../unit/Fixtures.cpp
    ../unit/TempDir.cpp)

target_include_directories(k5000_golden_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../unit")
target_link_libraries(k5000_golden_tests PRIVATE
    k5000_test_support
    k5000::core
    k5000::ka1
    k5000::kaa
    k5000::library
    k5000::sysex
    k5000::kc1)

catch_discover_tests(k5000_golden_tests)
