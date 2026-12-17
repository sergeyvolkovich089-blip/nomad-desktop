giraffa_add_module(wm_core
    SOURCES
        src/animation.cxx
        src/layout.cxx
        src/workspace.cxx
        src/window_manager.cxx
        src/wm_thread.cxx
        src/project_snapshot.cxx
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
)
