add_executable(voxel_engine_studio
        main.cpp
        studio_app.h
        studio_app.cpp
        studio_data.h
        studio_data.cpp
        studio_pickers.h
        studio_pickers.cpp
        studio_items_editor.h
        studio_items_editor.cpp
        studio_recipes_editor.h
        studio_recipes_editor.cpp
        studio_blocks_editor.h
        studio_blocks_editor.cpp
        studio_mobs.h
        studio_mobs.cpp
        ../biome_editor/editor_ui.h
        ../biome_editor/editor_ui.cpp
        ../biome_editor/editor_app.h
        ../biome_editor/editor_app.cpp
)

target_link_libraries(voxel_engine_studio PRIVATE vox_engine)
add_dependencies(voxel_engine_studio compile_shaders)

set_target_properties(voxel_engine_studio PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
)

add_custom_command(TARGET voxel_engine_studio POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:voxel_engine_studio>/assets"
        COMMENT "Copying assets for voxel_engine_studio"
        VERBATIM
)

if(CMAKE_CONFIGURATION_TYPES)
    add_custom_command(TARGET voxel_engine_studio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_BINARY_DIR}/shaders"
            "$<TARGET_FILE_DIR:voxel_engine_studio>/shaders"
            COMMENT "Copying shaders for voxel_engine_studio"
            VERBATIM
    )
endif()

if(WIN32)
    set_target_properties(voxel_engine_studio PROPERTIES
            VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:voxel_engine_studio>"
    )
endif()

if(WIN32)
    target_link_libraries(voxel_engine_studio PRIVATE comdlg32)
endif()
