
cmake_minimum_required(VERSION 3.20)
project(vulkan_voxel_game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
find_package(PNG REQUIRED)

# ============================================================
# NVIDIA STREAMLINE - WINDOWS ONLY
# ============================================================

if(WIN32)
    include(FetchContent)

    FetchContent_Declare(
            streamline_sdk
            GIT_REPOSITORY https://github.com/NVIDIA-RTX/Streamline.git
            GIT_TAG v2.14.16
            GIT_SHALLOW TRUE
            GIT_PROGRESS TRUE
    )

    FetchContent_GetProperties(streamline_sdk)

    if(NOT streamline_sdk_POPULATED)
        FetchContent_Populate(streamline_sdk)
    endif()

    set(STREAMLINE_ROOT "${streamline_sdk_SOURCE_DIR}")

    message(STATUS "Streamline SDK: ${STREAMLINE_ROOT}")
endif()

find_package(glm CONFIG QUIET)
find_package(nlohmann_json CONFIG QUIET)

# ============================================================
# SDL3
# ============================================================

find_package(SDL3 CONFIG QUIET)

if(TARGET SDL3::SDL3)
    set(SDL3_TARGET SDL3::SDL3)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
    set(SDL3_TARGET PkgConfig::SDL3)
endif()

find_package(SDL3_ttf CONFIG QUIET)

if(TARGET SDL3_ttf::SDL3_ttf)
    set(SDL3_TTF_TARGET SDL3_ttf::SDL3_ttf)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL3_TTF REQUIRED IMPORTED_TARGET sdl3-ttf)
    set(SDL3_TTF_TARGET PkgConfig::SDL3_TTF)
endif()

# ============================================================
# GLSLC
# ============================================================

find_program(GLSLC
        glslc
        HINTS
        "$ENV{VULKAN_SDK}/Bin"
        "$ENV{VULKAN_SDK}/bin"
        REQUIRED
)

# ============================================================
# SHADERS
# ============================================================

file(GLOB SHADER_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.comp"
)

set(SHADER_SPV_OUTPUTS)

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders")

foreach(SHADER_SRC ${SHADER_SOURCES})

    get_filename_component(SHADER_NAME "${SHADER_SRC}" NAME)

    set(SHADER_SPV
            "${CMAKE_CURRENT_BINARY_DIR}/shaders/${SHADER_NAME}.spv"
    )

    add_custom_command(
            OUTPUT "${SHADER_SPV}"
            COMMAND "${GLSLC}" --target-env=vulkan1.2
            "${SHADER_SRC}" -o "${SHADER_SPV}"
            DEPENDS "${SHADER_SRC}"
            COMMENT "Compiling shader ${SHADER_NAME}"
            VERBATIM
    )

    list(APPEND SHADER_SPV_OUTPUTS "${SHADER_SPV}")

endforeach()

add_custom_target(compile_shaders ALL DEPENDS ${SHADER_SPV_OUTPUTS})

# ============================================================
# AMD FSR4
# ============================================================

if(WIN32)
    set(FSR4_LIB_NAME "amd_fidelityfx_upscaler_vk.dll")
else()
    set(FSR4_LIB_NAME "amd_fidelityfx_upscaler_vk.so")
endif()

set(FSR4_LIB_SRC
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr4/lib/${FSR4_LIB_NAME}"
)

# ============================================================
# ENGINE LIBRARY & GAME EXECUTABLE
# ============================================================

file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)
list(REMOVE_ITEM ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")

add_library(vox_engine STATIC ${ENGINE_SOURCES})
add_dependencies(vox_engine compile_shaders)

target_include_directories(vox_engine PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr4/include"
        ${Vulkan_INCLUDE_DIRS}
        ${PNG_INCLUDE_DIRS}
)

target_compile_definitions(vox_engine PUBLIC
        GLM_FORCE_RADIANS
        GLM_FORCE_DEPTH_ZERO_TO_ONE
        GAME_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
        GAME_SHADERS_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
        GAME_FSR4_LIB="${FSR4_LIB_SRC}"
)

if(WIN32)
    if(NOT EXISTS "${STREAMLINE_ROOT}/include/sl.h")
        message(FATAL_ERROR
                "Streamline SDK headers not found: ${STREAMLINE_ROOT}/include/sl.h"
        )
    endif()

    target_include_directories(vox_engine PUBLIC
            "${STREAMLINE_ROOT}/include"
    )

    target_compile_definitions(vox_engine PUBLIC
            GAME_HAS_STREAMLINE_DLSS
    )
endif()

if(MSVC)
    target_compile_options(vox_engine PUBLIC
            /W3
            /permissive-
            /EHsc
            /utf-8
    )

    target_compile_definitions(vox_engine PUBLIC
            _CRT_SECURE_NO_WARNINGS
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
else()
    target_compile_options(vox_engine PUBLIC
            -Wall
            -Wextra
            -Wno-unused-parameter
            -Wno-missing-field-initializers
            -O2
    )
endif()

target_link_libraries(vox_engine PUBLIC
        Vulkan::Vulkan
        ${SDL3_TARGET}
        ${SDL3_TTF_TARGET}
        PNG::PNG
        Threads::Threads
        ${CMAKE_DL_LIBS}
)

if(WIN32)
    target_link_libraries(vox_engine PUBLIC ws2_32)
endif()

if(TARGET glm::glm)
    target_link_libraries(vox_engine PUBLIC
            glm::glm
    )
endif()

if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(vox_engine PUBLIC
            nlohmann_json::nlohmann_json
    )
endif()

add_executable(vulkan_voxel_game "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
target_link_libraries(vulkan_voxel_game PRIVATE vox_engine)
add_dependencies(vulkan_voxel_game compile_shaders)

# ============================================================
# COPY ASSETS AND SHADERS
# ============================================================

add_custom_command(TARGET vulkan_voxel_game POST_BUILD

        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:vulkan_voxel_game>/assets"

        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        "$<TARGET_FILE_DIR:vulkan_voxel_game>/shaders"

        COMMENT "Copying assets and shaders"
        VERBATIM
)

# ============================================================
# STREAMLINE RUNTIME COPY - WINDOWS ONLY
# ============================================================

if(WIN32)

    # Detect architecture
    if(CMAKE_GENERATOR_PLATFORM MATCHES "[Aa][Rr][Mm]64"
            OR CMAKE_SYSTEM_PROCESSOR MATCHES "(ARM64|aarch64)")

        set(STREAMLINE_TARGET_ARCH arm64)

    else()

        set(STREAMLINE_TARGET_ARCH x64)

    endif()

    set(STREAMLINE_RUNTIME_DIR
            "${STREAMLINE_ROOT}/bin/${STREAMLINE_TARGET_ARCH}"
    )

    # Check required DLLs
    if(EXISTS "${STREAMLINE_RUNTIME_DIR}/sl.interposer.dll"
            AND EXISTS "${STREAMLINE_RUNTIME_DIR}/sl.common.dll"
            AND EXISTS "${STREAMLINE_RUNTIME_DIR}/sl.dlss.dll"
            AND EXISTS "${STREAMLINE_RUNTIME_DIR}/nvngx_dlss.dll")

        add_custom_command(TARGET vulkan_voxel_game POST_BUILD

                COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins"

                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.interposer.dll"
                "$<TARGET_FILE_DIR:vulkan_voxel_game>/sl.interposer.dll"

                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.common.dll"
                "$<TARGET_FILE_DIR:vulkan_voxel_game>/sl.common.dll"

                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.common.dll"
                "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins/sl.common.dll"

                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/nvngx_dlss.dll"
                "$<TARGET_FILE_DIR:vulkan_voxel_game>/nvngx_dlss.dll"

                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.dlss.dll"
                "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins/sl.dlss.dll"

                COMMENT "Copying Streamline DLSS runtime"
                VERBATIM
        )

        # Optional Vulkan low latency runtime
        if(EXISTS "${STREAMLINE_RUNTIME_DIR}/NvLowLatencyVk.dll")

            add_custom_command(TARGET vulkan_voxel_game POST_BUILD

                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${STREAMLINE_RUNTIME_DIR}/NvLowLatencyVk.dll"
                    "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins/NvLowLatencyVk.dll"

                    COMMENT "Copying Streamline Vulkan low latency runtime"
                    VERBATIM
            )

        endif()

    else()

        message(WARNING
                "Matching Streamline runtime DLLs not found. "
                "DLSS runtime will not be copied."
        )

    endif()

endif()

# ============================================================
# TOOLS (SEPARATE CMAKE MODULES)
# ============================================================

add_subdirectory(tools/biome_editor)
add_subdirectory(tools/voxel_engine_studio)

# ============================================================
# VISUAL STUDIO
# ============================================================

if(WIN32)

    set_property(
            DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            PROPERTY VS_STARTUP_PROJECT vulkan_voxel_game
    )

    set_target_properties(vulkan_voxel_game PROPERTIES
            VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:vulkan_voxel_game>"
    )

endif()
