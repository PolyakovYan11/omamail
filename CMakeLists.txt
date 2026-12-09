cmake_minimum_required(VERSION 3.21)
project(omamail LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omamail_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omamail_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omamail_core STATIC ${omamail_sources})
target_include_directories(omamail_core PUBLIC src)
target_link_libraries(omamail_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2)
target_compile_options(omamail_core PUBLIC -Wall -Wextra)

add_executable(omamail src/main.cpp src/resources.qrc)
target_link_libraries(omamail PRIVATE omamail_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME mail_protocol_tests COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_SOURCE_DIR}/tests -p test_*.py)
add_executable(omamail_tests tests/omamail_tests.cpp src/resources.qrc)
target_link_libraries(omamail_tests PRIVATE omamail_core Qt6::Test)
add_test(NAME omamail_tests COMMAND omamail_tests)
set_tests_properties(omamail_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# Standalone UI regression tests over the real Main.qml; they resolve the
# source tree from the working directory.
add_executable(ui_regressions tests/ui_regressions.cpp)
target_link_libraries(ui_regressions PRIVATE Qt6::Quick Qt6::QuickControls2 Qt6::Qml Qt6::Test)
add_test(NAME ui_regressions COMMAND ui_regressions WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(ui_regressions PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omamail RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS bin/omamail-monitor DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omamail.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omamail.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omamail)
