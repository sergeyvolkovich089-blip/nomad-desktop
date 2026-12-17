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
