cmake_minimum_required(VERSION 3.24)
project(CodexCliMcpConsole VERSION 1.2.0 LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Svg)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
if(MSVC)
  add_compile_options(/utf-8)
endif()

add_library(monitor_ui STATIC
  client.cpp clientfilter.h clientfilter.cpp
  archive.h archive.cpp importer.h importer.cpp historypage.h historypage.cpp rangebuttons.h
  quotaseries.h quotaseries.cpp usage.h usage.cpp
  hub.h hub.cpp settings.cpp quota.h quota.cpp art.h art.cpp panel.h panel.cpp limits.h limits.cpp details.h details.cpp)
target_link_libraries(monitor_ui PUBLIC Qt6::Widgets Qt6::Network Qt6::Svg)
target_precompile_headers(monitor_ui PRIVATE <QtWidgets> <QtNetwork>)

add_executable(icon_builder icon_builder.cpp)
target_link_libraries(icon_builder PRIVATE monitor_ui)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/monitor.ico"
  COMMAND icon_builder "${CMAKE_CURRENT_BINARY_DIR}/monitor.ico"
  DEPENDS icon_builder VERBATIM)
configure_file(monitor.rc.in monitor.rc @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/monitor.rc" PROPERTIES
  OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/monitor.ico")
add_executable(CodexCliMcpConsole WIN32 main.cpp "${CMAKE_CURRENT_BINARY_DIR}/monitor.rc")
target_link_libraries(CodexCliMcpConsole PRIVATE monitor_ui)
include(CTest)
if(BUILD_TESTING)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  add_executable(monitor_tests tests.cpp)
  target_link_libraries(monitor_tests PRIVATE monitor_ui Qt6::Test)
  add_dependencies(monitor_tests CodexCliMcpConsole)
  add_test(NAME monitor_integration COMMAND monitor_tests -o "${CMAKE_CURRENT_BINARY_DIR}/test-results.txt,txt")
  set_tests_properties(monitor_integration PROPERTIES TIMEOUT 80 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()
