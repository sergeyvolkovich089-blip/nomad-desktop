giraffa_add_module(giraffa_build
    EXECUTABLE
    SOURCES
        main.cxx
    DEPENDS
        Giraffa::libdisplay
        Giraffa::config
)

target_compile_definitions(giraffa_build PRIVATE
    GIRAFFA_PROJECT_ROOT="${CMAKE_SOURCE_DIR}"
)

giraffa_add_app_manifest(giraffa_build
    ID giraffa-build
    NAME "Build"
    ICON build
    CATEGORY "Development"
    ACCEPTS text/plain
    STATE_PERSISTENCE
)
