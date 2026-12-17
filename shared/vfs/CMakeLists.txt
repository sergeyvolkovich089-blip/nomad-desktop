giraffa_add_module(vfs
    SOURCES
        src/vfs_backend.cxx
        src/trash_policy.cxx
        src/launch_memory.cxx
    DEPENDS
        Giraffa::config
)
