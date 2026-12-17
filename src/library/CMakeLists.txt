add_library(k5000_library STATIC
    Exporter.cpp
    Importer.cpp
    Library.cpp
    Workspace.cpp)
add_library(k5000::library ALIAS k5000_library)

target_include_directories(k5000_library PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_library PUBLIC k5000::core k5000::ka1 k5000::kaa)
