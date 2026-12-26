giraffa_add_module(wm_core
    SOURCES
        src/animation.cxx
        src/layout.cxx
        src/workspace.cxx
        src/window_manager.cxx
        src/wm_thread.cxx
        src/project_snapshot.cxx
        src/session_manager.cxx
        src/wallpaper_backend.cxx
        src/wallpaper_source.cxx
        src/url_fetcher.cxx
        src/grouping_policy.cxx
        src/widget_registry.cxx
    DEPENDS
        Giraffa::raster
        Giraffa::input
        Giraffa::config
        Giraffa::vfs
)

giraffa_add_module(window_manager EXECUTABLE
    SOURCES
        src/main.cxx
    DEPENDS
        Giraffa::wm_core
        Giraffa::backend
        Giraffa::libdisplay
        Giraffa::config
        Giraffa::vfs
        Giraffa::apps
)

# Where the program finds config, themes, fonts and pictures when it runs.
if(NOMAD)
    set(GIRAFFA_RUNTIME_ROOT "/system/giraffa" CACHE STRING "Directory of the installed desktop")
    set(_apps_dir "${GIRAFFA_RUNTIME_ROOT}/apps")
    set(_datatypes_dir "${GIRAFFA_RUNTIME_ROOT}/datatypes")
    # nomad-clang links these by itself, so CMake has to be told of them.
    foreach(_lib crt1.o libc.a libmalloc.a libc++.a)
        set_property(TARGET window_manager APPEND PROPERTY LINK_DEPENDS "${NOMAD_SDK}/lib/${_lib}")
    endforeach()
else()
    set(GIRAFFA_RUNTIME_ROOT "${CMAKE_SOURCE_DIR}")
    set(_apps_dir "${GIRAFFA_APPS_DIR}")
    set(_datatypes_dir "${CMAKE_BINARY_DIR}/datatypes")
endif()
target_compile_definitions(window_manager PRIVATE
    GIRAFFA_PROJECT_ROOT="${GIRAFFA_RUNTIME_ROOT}"
    GIRAFFA_DEFAULT_APPS_DIR="${_apps_dir}"
    GIRAFFA_DEFAULT_DATATYPES_DIR="${_datatypes_dir}"
)

if(TARGET wayland_frontend)
    target_link_libraries(window_manager PRIVATE Giraffa::wayland_frontend)
endif()
