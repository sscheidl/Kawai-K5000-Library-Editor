# Qt 6 Widgets user interface. No binary parsing or serialization lives here
# (docs/ARCHITECTURE.md): this library only presents k5000::library state and
# forwards user actions to it.
add_library(k5000_gui STATIC
    AppController.cpp
    AppController.h
    BankView.cpp
    BankView.h
    Convert.h
    DeviceController.cpp
    DeviceController.h
    DevicePanel.cpp
    DevicePanel.h
    MainWindow.cpp
    MainWindow.h
    Models.cpp
    Models.h
    Panels.cpp
    Panels.h
    Theme.cpp
    Theme.h)
add_library(k5000::gui ALIAS k5000_gui)

target_include_directories(k5000_gui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(k5000_gui PUBLIC k5000::library k5000::device k5000::midi Qt6::Widgets)

# `signals`, `slots` and `emit` stay ordinary identifiers: the Qt-free core
# uses "slots" as a plain name, and its headers are included here.
target_compile_definitions(k5000_gui PUBLIC QT_NO_KEYWORDS)
