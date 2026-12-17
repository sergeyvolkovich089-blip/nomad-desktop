# ---------------------------------------------------------------------------
# Boost.Locale
#
# extern/boost — урезанный официальный CMake-дистрибутив Boost 1.93.0
# (boost-1.93.0-cmake.tar.xz): только Boost.Locale и его зависимости.
# Бэкенды: ICU — если найден в системе, иначе iconv + std + posix.
# ---------------------------------------------------------------------------
set(BOOST_INCLUDE_LIBRARIES locale CACHE STRING "Boost libraries to build")
set(BOOST_ENABLE_CMAKE ON CACHE BOOL "")
set(BUILD_TESTING OFF)  # только для Boost, в области видимости extern/

add_subdirectory(boost EXCLUDE_FROM_ALL SYSTEM)
# Использование: target_link_libraries(<target> PRIVATE Boost::locale)

# ---------------------------------------------------------------------------
# nanovg (extern/nanovg) — своя CMake-обёртка, premake не используется.
#
#   nanovg::nanovg  — ядро (nanovg.c + fontstash + stb_image/stb_truetype)
#   nanovg::gl      — OpenGL-бэкенд из nanovg_gl.h (только если найден OpenGL).
#                     Реализацию подключайте в одном .cpp:
#                       #define NANOVG_GL3_IMPLEMENTATION
#                       #include <nanovg_gl.h>
#                     Перед этим должен быть подключён загрузчик GL (glad/GLEW) или GL/gl.h.
# ---------------------------------------------------------------------------
add_library(nanovg STATIC nanovg/src/nanovg.c)
add_library(nanovg::nanovg ALIAS nanovg)
target_include_directories(nanovg SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/nanovg/src")
set_target_properties(nanovg PROPERTIES
    C_STANDARD 99
    POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_compile_options(nanovg PRIVATE -w)   # чужой код: без предупреждений
    target_link_libraries(nanovg PUBLIC m)
endif()

set(OpenGL_GL_PREFERENCE GLVND)
find_package(OpenGL QUIET)
if(OpenGL_FOUND)
    add_library(nanovg_gl INTERFACE)
    add_library(nanovg::gl ALIAS nanovg_gl)
    target_link_libraries(nanovg_gl INTERFACE nanovg::nanovg OpenGL::GL)
    message(STATUS "nanovg: OpenGL backend available (nanovg::gl)")
else()
    message(STATUS "nanovg: OpenGL not found — only nanovg::nanovg (install mesa-libGL-devel for nanovg::gl)")
endif()

# ---------------------------------------------------------------------------
# Vulkan-бэкенд nanovg (extern/nanovg_vulkan)
#
# nanovg_vk.h и шейдеры (уже скомпилированные в SPIR-V) взяты из
# https://github.com/danilw/nanovg_vulkan, коммит df7c7a8.
# Ядро nanovg берётся из extern/nanovg.
#
#   nanovg::vk — реализация уже скомпилирована; в коде достаточно
#                  #include <vulkan/vulkan.h>
#                  #include <nanovg_vk.h>
#                Нельзя подключать в одном файле с nanovg_gl.h.
# ---------------------------------------------------------------------------
find_package(Vulkan QUIET)
if(Vulkan_FOUND)
    add_library(nanovg_vk STATIC nanovg_vulkan/src/nanovg_vk.cpp)
    add_library(nanovg::vk ALIAS nanovg_vk)
    target_include_directories(nanovg_vk SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/nanovg_vulkan/src")
    target_link_libraries(nanovg_vk PUBLIC nanovg::nanovg Vulkan::Vulkan)
    set_target_properties(nanovg_vk PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(NOT MSVC)
        target_compile_options(nanovg_vk PRIVATE -w)
    endif()
    message(STATUS "nanovg: Vulkan backend available (nanovg::vk)")
else()
    message(STATUS "nanovg: Vulkan not found — no nanovg::vk (install vulkan-headers vulkan-loader-devel)")
endif()

# ---------------------------------------------------------------------------
# LunaSVG (extern/lunasvg) — растеризация SVG.
# https://github.com/sammycage/lunasvg, тег v3.5.0; plutovg идёт в комплекте.
#
#   lunasvg::lunasvg  — #include <lunasvg.h>
# ---------------------------------------------------------------------------
set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "Build LunaSVG examples")
add_subdirectory(lunasvg EXCLUDE_FROM_ALL SYSTEM)

# ---------------------------------------------------------------------------
# FlatBuffers (extern/flatbuffers) — сериализация IPC-протокола и кодогенератор.
#
#   flatbuffers::flatbuffers — рантайм-библиотека (#include <flatbuffers/flatbuffers.h>)
#   flatc                    — компилятор .fbs схем (используется в giraffa_add_flatbuffers)
# ---------------------------------------------------------------------------
set(FLATBUFFERS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FLATBUFFERS_INSTALL OFF CACHE BOOL "" FORCE)
set(FLATBUFFERS_BUILD_FLATLIB ON CACHE BOOL "" FORCE)
set(FLATBUFFERS_BUILD_FLATC ON CACHE BOOL "" FORCE)
set(FLATBUFFERS_BUILD_SHAREDLIB OFF CACHE BOOL "" FORCE)
set(FLATBUFFERS_BUILD_FLATHASH OFF CACHE BOOL "" FORCE)
set(FLATBUFFERS_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)

add_subdirectory(flatbuffers EXCLUDE_FROM_ALL SYSTEM)
if(TARGET flatbuffers AND NOT TARGET flatbuffers::flatbuffers)
    add_library(flatbuffers::flatbuffers ALIAS flatbuffers)
endif()
if(NOT MSVC)
    if(TARGET flatbuffers)
        target_compile_options(flatbuffers PRIVATE -w)
    endif()
    if(TARGET flatc)
        target_compile_options(flatc PRIVATE -w)
    endif()
endif()

# ---------------------------------------------------------------------------
# litehtml (extern/litehtml) — HTML5/CSS layout & style engine (Mode 2).
#
#   litehtml::litehtml — #include <litehtml.h>
# ---------------------------------------------------------------------------
set(LITEHTML_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(LITEHTML_ENABLE_LINT OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_RENDER_BENCHMARK OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_CONTAINER_CAIRO OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_CONTAINER_PANGO OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_RENDER2PNG OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_DRAW_BUFFER OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_WEBPAGE OFF CACHE BOOL "" FORCE)
set(LITEHTML_BUILD_GTKMM4 OFF CACHE BOOL "" FORCE)
set(EXTERNAL_GUMBO OFF CACHE BOOL "" FORCE)

add_subdirectory(litehtml EXCLUDE_FROM_ALL SYSTEM)
if(TARGET litehtml AND NOT TARGET litehtml::litehtml)
    add_library(litehtml::litehtml ALIAS litehtml)
endif()
if(NOT MSVC)
    if(TARGET litehtml)
        target_compile_options(litehtml PRIVATE -w)
    endif()
    if(TARGET gumbo)
        target_compile_options(gumbo PRIVATE -w)
    endif()
endif()

# ---------------------------------------------------------------------------
# HarfBuzz (extern/harfbuzz) — OS-agnostic OpenType text shaping & metrics.
#
#   harfbuzz::harfbuzz — #include <hb.h>, #include <hb-ot.h>
# ---------------------------------------------------------------------------
set(HB_CMAKE_SHOW_NOTICE OFF CACHE BOOL "" FORCE)
set(HB_HAVE_CAIRO OFF CACHE BOOL "" FORCE)
set(HB_HAVE_FREETYPE OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GRAPHITE2 OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GLIB OFF CACHE BOOL "" FORCE)
set(HB_HAVE_ICU OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GOBJECT OFF CACHE BOOL "" FORCE)
set(HB_HAVE_INTROSPECTION OFF CACHE BOOL "" FORCE)
set(HB_BUILD_UTILS OFF CACHE BOOL "" FORCE)
set(HB_BUILD_SUBSET OFF CACHE BOOL "" FORCE)
set(HB_BUILD_RASTER OFF CACHE BOOL "" FORCE)
set(HB_BUILD_VECTOR OFF CACHE BOOL "" FORCE)
set(HB_BUILD_GPU OFF CACHE BOOL "" FORCE)
set(HB_BUILD_TESTS OFF CACHE BOOL "" FORCE)

add_subdirectory(harfbuzz EXCLUDE_FROM_ALL SYSTEM)
if(TARGET harfbuzz AND NOT TARGET harfbuzz::harfbuzz)
    add_library(harfbuzz::harfbuzz ALIAS harfbuzz)
endif()
if(NOT MSVC AND TARGET harfbuzz)
    target_compile_options(harfbuzz PRIVATE -w)
endif()
