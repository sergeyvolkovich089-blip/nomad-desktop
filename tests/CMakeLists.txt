giraffa_add_module(protocol_ipc_test EXECUTABLE
    SOURCES
        protocol_ipc_test.cxx
    DEPENDS
        Giraffa::libdisplay
)

add_test(NAME protocol_ipc_test COMMAND protocol_ipc_test)

giraffa_add_module(raster_engine_test EXECUTABLE
    SOURCES
        raster_engine_test.cxx
    DEPENDS
        Giraffa::raster
        Giraffa::libdisplay
)

target_compile_definitions(raster_engine_test PRIVATE
    GIRAFFA_TEST_FONT_PATH="${CMAKE_SOURCE_DIR}/extern/nanovg/example/Roboto-Regular.ttf"
)

add_test(NAME raster_engine_test COMMAND raster_engine_test)

giraffa_add_module(i18n_presentations_test EXECUTABLE
    SOURCES
        i18n_presentations_test.cxx
    DEPENDS
        Giraffa::raster
        Giraffa::libdisplay
)

target_compile_definitions(i18n_presentations_test PRIVATE
    GIRAFFA_TEST_FONT_PATH="${CMAKE_SOURCE_DIR}/extern/nanovg/example/Roboto-Regular.ttf"
)

add_test(NAME i18n_presentations_test COMMAND i18n_presentations_test)

giraffa_add_module(input_pipeline_test EXECUTABLE
    SOURCES
        input_pipeline_test.cxx
    DEPENDS
        Giraffa::raster
        Giraffa::input
)

target_compile_definitions(input_pipeline_test PRIVATE
    GIRAFFA_TEST_FONT_PATH="${CMAKE_SOURCE_DIR}/extern/nanovg/example/Roboto-Regular.ttf"
)

add_test(NAME input_pipeline_test COMMAND input_pipeline_test)

giraffa_add_module(window_manager_test EXECUTABLE
    SOURCES
        window_manager_test.cxx
    DEPENDS
        Giraffa::wm_core
)

target_compile_definitions(window_manager_test PRIVATE
    GIRAFFA_TEST_FONT_PATH="${CMAKE_SOURCE_DIR}/extern/nanovg/example/Roboto-Regular.ttf"
)

add_test(NAME window_manager_test COMMAND window_manager_test)

giraffa_add_module(backend_input_test EXECUTABLE
    SOURCES
        backend_input_test.cxx
    DEPENDS
        Giraffa::backend
)

add_test(NAME backend_input_test COMMAND backend_input_test)

giraffa_add_module(config_vfs_test EXECUTABLE
    SOURCES
        config_vfs_test.cxx
    DEPENDS
        Giraffa::config
        Giraffa::vfs
        Giraffa::raster
        Giraffa::wm_core
)

target_compile_definitions(config_vfs_test PRIVATE
    GIRAFFA_PROJECT_ROOT="${CMAKE_SOURCE_DIR}"
)

add_test(NAME config_vfs_test COMMAND config_vfs_test)

giraffa_add_module(project_snapshot_test EXECUTABLE
    SOURCES
        project_snapshot_test.cxx
    DEPENDS
        Giraffa::wm_core
        Giraffa::libdisplay
        Giraffa::vfs
)

add_test(NAME project_snapshot_test COMMAND project_snapshot_test)

giraffa_add_module(client_isolation_test EXECUTABLE
    SOURCES
        client_isolation_test.cxx
    DEPENDS
        Giraffa::raster
        Giraffa::libdisplay
)

add_test(NAME client_isolation_test COMMAND client_isolation_test)

giraffa_add_module(apps_test EXECUTABLE
    SOURCES
        apps_test.cxx
    DEPENDS
        Giraffa::apps
)

add_test(NAME apps_test COMMAND apps_test)
