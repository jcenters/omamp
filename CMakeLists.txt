cmake_minimum_required(VERSION 3.21)
project(omamp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SQLITE3 REQUIRED sqlite3)
pkg_check_modules(ALSA REQUIRED alsa)

find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{HOME}/.cargo/bin")
if(NOT CARGO_EXECUTABLE)
  message(FATAL_ERROR "cargo not found. Install Rust via rustup or pacman -S rust.")
endif()

set(RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/cargo-target")
set(RUST_LIB "${RUST_TARGET_DIR}/release/libomamp_core.a")

file(GLOB_RECURSE RUST_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/rust/Cargo.toml"
  "${CMAKE_SOURCE_DIR}/rust/Cargo.lock"
  "${CMAKE_SOURCE_DIR}/rust/src/*.rs"
  "${CMAKE_SOURCE_DIR}/rust/src/*.py")

add_custom_command(
  OUTPUT "${RUST_LIB}"
  COMMAND "${CMAKE_COMMAND}" -E env "PATH=$ENV{HOME}/.cargo/bin:$ENV{PATH}"
          "${CARGO_EXECUTABLE}" build --release --locked
          --manifest-path "${CMAKE_SOURCE_DIR}/rust/Cargo.toml"
          --target-dir "${RUST_TARGET_DIR}"
  DEPENDS ${RUST_SOURCES}
  COMMENT "Building Rust omamp-core static library"
  VERBATIM)

add_custom_target(omamp_rust_build DEPENDS "${RUST_LIB}")
add_library(omamp_rust STATIC IMPORTED GLOBAL)
set_target_properties(omamp_rust PROPERTIES IMPORTED_LOCATION "${RUST_LIB}")
add_dependencies(omamp_rust omamp_rust_build)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omamp_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omamp_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omamp_core STATIC ${omamp_sources})
target_include_directories(omamp_core PUBLIC src)
target_link_libraries(omamp_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  omamp_rust
  ${SQLITE3_LIBRARIES}
  ${ALSA_LIBRARIES}
  pthread dl m)
target_compile_options(omamp_core PUBLIC -Wall -Wextra)

add_executable(omamp src/main.cpp src/resources.qrc)
target_link_libraries(omamp PRIVATE omamp_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omamp_tests tests/omamp_tests.cpp src/resources.qrc)
target_link_libraries(omamp_tests PRIVATE omamp_core Qt6::Test)
add_test(NAME omamp_tests COMMAND omamp_tests)
set_tests_properties(omamp_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omamp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omamp.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omamp.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omamp)
