add_library(k5000_library STATIC
    BankExport.cpp
    DiskImage.cpp
    Exporter.cpp
    FileWrite.cpp
    FileWrite.h
    Importer.cpp
    Library.cpp
    LibraryCommands.cpp
    Project.cpp
    Workspace.cpp)
add_library(k5000::library ALIAS k5000_library)

target_include_directories(k5000_library PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(k5000_library
    PUBLIC k5000::core k5000::ka1 k5000::kaa k5000::kc1 k5000::sysex k5000::fat12
    PRIVATE nlohmann_json::nlohmann_json)
