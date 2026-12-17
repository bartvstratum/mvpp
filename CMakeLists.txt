cmake_minimum_required(VERSION 3.16)
project(mvpp VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(MVPP_FETCH_SDL3 "Download and build SDL3 (static) if no system SDL3 is found" ON)

find_package(Threads REQUIRED)

# ---------------------------------------------------------------- SDL3
find_package(SDL3 CONFIG QUIET)
if(SDL3_FOUND)
  message(STATUS "mvpp: using system SDL3 ${SDL3_VERSION}")
  set(MVPP_SDL SDL3::SDL3)
elseif(MVPP_FETCH_SDL3)
  message(STATUS "mvpp: SDL3 not found, building it from source")
  include(FetchContent)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  # SDL3 fails to configure when an X11 extension is enabled but its headers are
  # missing, which is common on HPC login nodes: switch off the missing ones.
  if(UNIX AND NOT APPLE)
    include(CheckIncludeFiles)
    set(_x11_exts
      XCURSOR X11/Xcursor/Xcursor.h
      XDBE X11/extensions/Xdbe.h
      XINPUT X11/extensions/XInput2.h
      XFIXES X11/extensions/Xfixes.h
      XRANDR X11/extensions/Xrandr.h
      XSCRNSAVER X11/extensions/scrnsaver.h
      XSHAPE X11/extensions/shape.h
      XSYNC X11/extensions/sync.h
      XTEST X11/extensions/XTest.h)
    list(LENGTH _x11_exts _n)
    math(EXPR _last "${_n} - 1")
    foreach(_i RANGE 0 ${_last} 2)
      math(EXPR _j "${_i} + 1")
      list(GET _x11_exts ${_i} _ext)
      list(GET _x11_exts ${_j} _hdr)
      check_include_files("X11/Xlib.h;${_hdr}" MVPP_HAVE_${_ext})
      if(NOT MVPP_HAVE_${_ext})
        set(SDL_X11_${_ext} OFF CACHE BOOL "" FORCE)
      endif()
    endforeach()
  endif()
  # Offline: -DFETCHCONTENT_SOURCE_DIR_SDL3=/path/to/SDL-release-3.x.y
  FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.20.tar.gz)
  FetchContent_MakeAvailable(SDL3)
  set(MVPP_SDL SDL3::SDL3-static)
else()
  message(FATAL_ERROR "SDL3 not found; set SDL3_DIR or enable MVPP_FETCH_SDL3")
endif()

# ---------------------------------------------------------------- netCDF-C
# CMake package, then pkg-config, then nc-config (what most HPC modules provide).
find_package(netCDF CONFIG QUIET)
if(netCDF_FOUND AND TARGET netCDF::netcdf)
  set(MVPP_NETCDF netCDF::netcdf)
else()
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(NETCDF QUIET IMPORTED_TARGET netcdf)
  endif()
  if(NETCDF_FOUND)
    set(MVPP_NETCDF PkgConfig::NETCDF)
  else()
    find_program(NC_CONFIG nc-config)
    if(NOT NC_CONFIG)
      message(FATAL_ERROR "netCDF-C not found (no CMake package, pkg-config or nc-config)")
    endif()
    execute_process(COMMAND ${NC_CONFIG} --includedir OUTPUT_VARIABLE _nc_inc OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${NC_CONFIG} --libs OUTPUT_VARIABLE _nc_libs OUTPUT_STRIP_TRAILING_WHITESPACE)
    separate_arguments(_nc_libs UNIX_COMMAND "${_nc_libs}")
    add_library(mvpp_netcdf INTERFACE)
    target_include_directories(mvpp_netcdf INTERFACE ${_nc_inc})
    target_link_libraries(mvpp_netcdf INTERFACE ${_nc_libs})
    set(MVPP_NETCDF mvpp_netcdf)
  endif()
endif()

# ---------------------------------------------------------------- Dear ImGui + ImPlot (vendored)
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
set(IMPLOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/implot)
add_library(imgui STATIC
  ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp
  ${IMPLOT_DIR}/implot.cpp ${IMPLOT_DIR}/implot_items.cpp)
target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends ${IMPLOT_DIR})
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_link_libraries(imgui PUBLIC ${MVPP_SDL})

# ---------------------------------------------------------------- core (no GUI)
add_library(mvpp_core STATIC
  src/dataset.cpp src/loader.cpp src/colormaps.cpp src/config.cpp src/util.cpp)
target_include_directories(mvpp_core PUBLIC src)
target_link_libraries(mvpp_core PUBLIC ${MVPP_NETCDF} Threads::Threads)

# ---------------------------------------------------------------- app
add_executable(mvpp src/main.cpp src/app.cpp src/file_dialog.cpp)
target_link_libraries(mvpp PRIVATE mvpp_core imgui)
target_compile_definitions(mvpp PRIVATE MVPP_VERSION="${PROJECT_VERSION}")
install(TARGETS mvpp RUNTIME DESTINATION bin)

# ---------------------------------------------------------------- test
enable_testing()
add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE mvpp_core)
add_test(NAME core COMMAND test_core)
