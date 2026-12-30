# Test suite (OPEN_QUESTIONS Q6: Catch2 v3, pinned).
#
# Subdirectories are added as they gain content, so a clean checkout with no
# tests yet still configures and runs `ctest` successfully.

k5000_provide_catch2(K5000_CATCH2_AVAILABLE)

if(NOT K5000_CATCH2_AVAILABLE)
    message(STATUS "Tests: skipped (Catch2 unavailable)")
    return()
endif()

include(Catch)

# Golden tests need the private reference corpus (OPEN_QUESTIONS Q2). It is
# read-only and never committed. Tests that require it skip with an explanatory
# message when it is absent, so a clean public checkout passes.
add_library(k5000_test_support INTERFACE)
target_link_libraries(k5000_test_support INTERFACE
    Catch2::Catch2WithMain
    k5000::project_options)
target_compile_definitions(k5000_test_support INTERFACE
    K5000_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../testdata/fixtures"
    K5000_REFERENCE_CORPUS_DIR="${K5000_REFERENCE_CORPUS}")

foreach(dir unit integration golden)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/CMakeLists.txt")
        add_subdirectory("${dir}")
    endif()
endforeach()

# Offscreen GUI tests: only where the GUI itself is built and Qt Test exists.
if(TARGET k5000_gui AND TARGET Qt6::Test)
    add_subdirectory(gui)
    add_subdirectory(hardware)
else()
    message(STATUS "Tests: GUI tests skipped (no Qt 6 GUI build or no Qt Test)")
endif()

# The CLI refuses to write a disk image without --experimental (decision Q4).
if(TARGET k5000cli)
    add_test(NAME cli_img_create_requires_experimental
             COMMAND k5000cli img-create "${CMAKE_CURRENT_BINARY_DIR}/never.img" "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt")
    set_tests_properties(cli_img_create_requires_experimental PROPERTIES
        PASS_REGULAR_EXPRESSION "--experimental"
        FAIL_REGULAR_EXPRESSION "wrote ")
    # The same for renaming a KA1.
    add_test(NAME cli_ka1_rename_requires_experimental
             COMMAND k5000cli ka1-rename "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt" "${CMAKE_CURRENT_BINARY_DIR}/never.KA1" "Name")
    set_tests_properties(cli_ka1_rename_requires_experimental PROPERTIES
        PASS_REGULAR_EXPRESSION "--experimental"
        FAIL_REGULAR_EXPRESSION "wrote ")
    # And for every other command that writes below GoldenTested.
    foreach(command kaa-build to-syx kca-extract)
        add_test(NAME cli_${command}_requires_experimental
                 COMMAND k5000cli ${command} "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt" "${CMAKE_CURRENT_BINARY_DIR}/never.out" A)
        set_tests_properties(cli_${command}_requires_experimental PROPERTIES
            PASS_REGULAR_EXPRESSION "--experimental"
            FAIL_REGULAR_EXPRESSION "wrote |written")
    endforeach()
endif()
