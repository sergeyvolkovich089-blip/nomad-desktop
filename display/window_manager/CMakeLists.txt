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

target_compile_definitions(window_manager PRIVATE
    GIRAFFA_PROJECT_ROOT="${CMAKE_SOURCE_DIR}"
    GIRAFFA_DEFAULT_APPS_DIR="${GIRAFFA_APPS_DIR}"
    GIRAFFA_DEFAULT_DATATYPES_DIR="${CMAKE_BINARY_DIR}/datatypes"
)

if(TARGET wayland_frontend)
    target_link_libraries(window_manager PRIVATE Giraffa::wayland_frontend)
endif()
