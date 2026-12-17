add_executable(K5000Librarian WIN32 main.cpp)
target_link_libraries(K5000Librarian PRIVATE k5000::gui)
target_compile_definitions(K5000Librarian PRIVATE K5000_VERSION="${PROJECT_VERSION}")
