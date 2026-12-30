cmake_minimum_required(VERSION 3.24)
project(sladar_overlay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
find_package(Threads REQUIRED)

# All desktop libraries (GTK3, GDK3, Cairo, GLib, WebKit2GTK 4.1/4.0, optional
# X11/Xext, and optional Wayland gtk-layer-shell) are resolved dynamically via
# dlopen at runtime so a single build requires no distro -dev packages and runs
# across Debian/Ubuntu/Mint, Arch, and Fedora on both Wayland and X11.
add_executable(sladar-overlay overlay.cpp)
target_compile_options(sladar-overlay PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(sladar-overlay PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)

if(BUILD_TESTING)
    add_executable(sladar_overlay_test overlay_test.cpp)
    target_compile_options(sladar_overlay_test PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(sladar_overlay_test PRIVATE Threads::Threads)
    add_test(NAME overlay_suite COMMAND sladar_overlay_test)
endif()
