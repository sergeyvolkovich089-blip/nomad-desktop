option(GIRAFFA_ENABLE_POSIX_IPC "Build POSIX AF_UNIX/memfd IPC backend" ${UNIX})

set(IPC_SOURCES
    src/in_memory_transport.cxx
)

if(GIRAFFA_ENABLE_POSIX_IPC)
    list(APPEND IPC_SOURCES src/posix_transport.cxx)
endif()

giraffa_add_module(ipc
    SOURCES
        ${IPC_SOURCES}
    DEPENDS
        Giraffa::protocol
)

if(GIRAFFA_ENABLE_POSIX_IPC)
    target_compile_definitions(ipc PUBLIC GIRAFFA_HAS_POSIX_IPC=1)
endif()
