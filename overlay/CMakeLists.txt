cmake_minimum_required(VERSION 3.24)
project(sladar_overlay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The desktop runtime libraries are present on Linux Mint even when the -dev
# packages are not installed, so resolve the versioned shared objects directly.
find_library(GTK3_LIBRARY NAMES gtk-3 libgtk-3.so.0 REQUIRED)
find_library(GDK3_LIBRARY NAMES gdk-3 libgdk-3.so.0 REQUIRED)
find_library(WEBKIT_LIBRARY NAMES webkit2gtk-4.1 libwebkit2gtk-4.1.so.0 REQUIRED)
find_library(GOBJECT_LIBRARY NAMES gobject-2.0 libgobject-2.0.so.0 REQUIRED)
find_library(X11_LIBRARY NAMES X11 libX11.so.6 REQUIRED)
find_library(XEXT_LIBRARY NAMES Xext libXext.so.6 REQUIRED)

add_executable(sladar-overlay overlay.cpp)
target_compile_options(sladar-overlay PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(sladar-overlay PRIVATE
    "${GTK3_LIBRARY}" "${GDK3_LIBRARY}" "${WEBKIT_LIBRARY}" "${GOBJECT_LIBRARY}"
    "${X11_LIBRARY}" "${XEXT_LIBRARY}")
