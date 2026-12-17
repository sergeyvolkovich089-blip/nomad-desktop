giraffa_add_module(giraffa_filer
    EXECUTABLE
    SOURCES
        main.cxx
    DEPENDS
        Giraffa::libdisplay
        Giraffa::config
        Giraffa::vfs
)

target_compile_definitions(giraffa_filer PRIVATE
    GIRAFFA_PROJECT_ROOT="${CMAKE_SOURCE_DIR}"
)

giraffa_add_app_manifest(giraffa_filer
    ID giraffa-filer
    NAME "Filer"
    ICON folder
    ACCEPTS giraffa/fs.dir
    STATE_PERSISTENCE
)
