add_executable(biome_editor
        main.cpp
        editor_ui.h
        editor_ui.cpp
        editor_app.h
        editor_app.cpp
)

target_link_libraries(biome_editor PRIVATE vox_engine)
add_dependencies(biome_editor compile_shaders)

set_target_properties(biome_editor PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
)

add_custom_command(TARGET biome_editor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:biome_editor>/assets"
        COMMENT "Copying assets for biome_editor"
        VERBATIM
)

if(CMAKE_CONFIGURATION_TYPES)
    add_custom_command(TARGET biome_editor POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${PROJECT_BINARY_DIR}/shaders"
            "$<TARGET_FILE_DIR:biome_editor>/shaders"
            COMMENT "Copying shaders for biome_editor"
            VERBATIM
    )
endif()

if(WIN32)
    set_target_properties(biome_editor PROPERTIES
            VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:biome_editor>"
    )
endif()
