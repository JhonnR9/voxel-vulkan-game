cmake_minimum_required(VERSION 3.20)
project(vulkan_voxel_game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
find_package(PNG REQUIRED)
set(STREAMLINE_ROOT "" CACHE PATH "Optional NVIDIA Streamline SDK root for DLSS/DLAA support")
if(WIN32 AND STREAMLINE_ROOT STREQUAL "")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dlss/include/sl.h")
        set(STREAMLINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dlss" CACHE PATH "Optional NVIDIA Streamline SDK root for DLSS/DLAA support" FORCE)
        message(STATUS "Using Streamline DLSS headers: ${STREAMLINE_ROOT}")
    else()
        file(GLOB STREAMLINE_HEADER_CANDIDATES LIST_DIRECTORIES false
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/streamline-sdk-*/include/sl.h"
        )
        list(LENGTH STREAMLINE_HEADER_CANDIDATES STREAMLINE_HEADER_COUNT)
        if(STREAMLINE_HEADER_COUNT EQUAL 1)
            list(GET STREAMLINE_HEADER_CANDIDATES 0 STREAMLINE_HEADER)
            get_filename_component(STREAMLINE_INCLUDE_DIR "${STREAMLINE_HEADER}" DIRECTORY)
            get_filename_component(STREAMLINE_ROOT "${STREAMLINE_INCLUDE_DIR}" DIRECTORY)
            set(STREAMLINE_ROOT "${STREAMLINE_ROOT}" CACHE PATH "Optional NVIDIA Streamline SDK root for DLSS/DLAA support" FORCE)
            message(STATUS "Using Streamline SDK: ${STREAMLINE_ROOT}")
        endif()
    endif()
endif()
find_package(glm CONFIG QUIET)
find_package(nlohmann_json CONFIG QUIET)

# Prefer CMake config packages (vcpkg / Windows / modern distros), fall back to PkgConfig on Linux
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

find_program(GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)

# Compile GLSL shaders to SPIR-V
file(GLOB SHADER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.comp"
)

set(SHADER_SPV_OUTPUTS)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders")
foreach(SHADER_SRC ${SHADER_SOURCES})
    get_filename_component(SHADER_NAME ${SHADER_SRC} NAME)
    set(SHADER_SPV "${CMAKE_CURRENT_BINARY_DIR}/shaders/${SHADER_NAME}.spv")
    add_custom_command(
        OUTPUT ${SHADER_SPV}
        COMMAND ${GLSLC} --target-env=vulkan1.2 "${SHADER_SRC}" -o "${SHADER_SPV}"
        DEPENDS "${SHADER_SRC}"
        COMMENT "Compiling shader ${SHADER_NAME}"
    )
    list(APPEND SHADER_SPV_OUTPUTS ${SHADER_SPV})
endforeach()
add_custom_target(compile_shaders ALL DEPENDS ${SHADER_SPV_OUTPUTS})

if(WIN32)
    set(FSR4_LIB_NAME "amd_fidelityfx_upscaler_vk.dll")
else()
    set(FSR4_LIB_NAME "amd_fidelityfx_upscaler_vk.so")
endif()
set(FSR4_LIB_SRC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr4/lib/${FSR4_LIB_NAME}")

file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

add_executable(vulkan_voxel_game ${GAME_SOURCES})
add_dependencies(vulkan_voxel_game compile_shaders)

# Copy runtime assets, compiled shaders, and FSR4 library next to the executable
# (works for both single-config Ninja/Makefiles and multi-config Visual Studio)
add_custom_command(TARGET vulkan_voxel_game POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:vulkan_voxel_game>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        "$<TARGET_FILE_DIR:vulkan_voxel_game>/shaders"
        # FSR4 é opcional: só copia a biblioteca se ela existir.
        COMMAND ${CMAKE_COMMAND} -E echo "Checking FSR4 library"
    COMMENT "Copying assets, shaders, and FSR4 library (${FSR4_LIB_NAME}) to output directory"
)

target_include_directories(vulkan_voxel_game PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr4/include"
    ${Vulkan_INCLUDE_DIRS}
    ${PNG_INCLUDE_DIRS}
)

target_compile_definitions(vulkan_voxel_game PRIVATE
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GAME_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
    GAME_SHADERS_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
    GAME_FSR4_LIB="${FSR4_LIB_SRC}"
)

if(WIN32 AND STREAMLINE_ROOT)
    if(NOT EXISTS "${STREAMLINE_ROOT}/include/sl.h")
        message(FATAL_ERROR "STREAMLINE_ROOT must point to a Streamline SDK directory containing include/sl.h")
    endif()
    target_include_directories(vulkan_voxel_game PRIVATE "${STREAMLINE_ROOT}/include")
    target_compile_definitions(vulkan_voxel_game PRIVATE GAME_HAS_STREAMLINE_DLSS)

    if(CMAKE_GENERATOR_PLATFORM MATCHES "[Aa][Rr][Mm]64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "(ARM64|aarch64)")
        set(STREAMLINE_TARGET_ARCH arm64)
    else()
        set(STREAMLINE_TARGET_ARCH x64)
    endif()
    set(STREAMLINE_RUNTIME_DIR "${STREAMLINE_ROOT}/bin/${STREAMLINE_TARGET_ARCH}")
    if(EXISTS "${STREAMLINE_RUNTIME_DIR}/sl.interposer.dll" AND
       EXISTS "${STREAMLINE_RUNTIME_DIR}/sl.common.dll" AND
       EXISTS "${STREAMLINE_RUNTIME_DIR}/sl.dlss.dll" AND
       EXISTS "${STREAMLINE_RUNTIME_DIR}/nvngx_dlss.dll")
        add_custom_command(TARGET vulkan_voxel_game POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.interposer.dll" "$<TARGET_FILE_DIR:vulkan_voxel_game>/sl.interposer.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.common.dll" "$<TARGET_FILE_DIR:vulkan_voxel_game>/sl.common.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.common.dll" "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins/sl.common.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/nvngx_dlss.dll" "$<TARGET_FILE_DIR:vulkan_voxel_game>/nvngx_dlss.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${STREAMLINE_RUNTIME_DIR}/sl.dlss.dll" "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins/sl.dlss.dll"
            COMMENT "Copying matching-architecture Streamline DLSS runtime"
            VERBATIM
        )
        if(EXISTS "${STREAMLINE_RUNTIME_DIR}/NvLowLatencyVk.dll")
            add_custom_command(TARGET vulkan_voxel_game POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${STREAMLINE_RUNTIME_DIR}/NvLowLatencyVk.dll" "$<TARGET_FILE_DIR:vulkan_voxel_game>/plugins/NvLowLatencyVk.dll"
                COMMENT "Copying optional Streamline Vulkan low-latency runtime"
                VERBATIM
            )
        endif()
    elseif(EXISTS "${STREAMLINE_ROOT}/bin/arm64/sl.interposer.dll" AND NOT STREAMLINE_TARGET_ARCH STREQUAL "arm64")
        target_compile_definitions(vulkan_voxel_game PRIVATE GAME_STREAMLINE_ARCH_MISMATCH)
        message(STATUS "Streamline SDK contains ARM64 runtime DLLs; they will not be copied to this ${STREAMLINE_TARGET_ARCH} build")
    else()
        message(STATUS "Matching Streamline runtime DLLs not found; DLAA will remain optional and can be enabled by placing the runtime beside the executable")
    endif()
endif()

if(MSVC)
    target_compile_options(vulkan_voxel_game PRIVATE
        /W3 /permissive- /EHsc /utf-8
    )
    target_compile_definitions(vulkan_voxel_game PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
else()
    target_compile_options(vulkan_voxel_game PRIVATE
        -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -O2
    )
endif()

target_link_libraries(vulkan_voxel_game PRIVATE
    Vulkan::Vulkan
    ${SDL3_TARGET}
    ${SDL3_TTF_TARGET}
    PNG::PNG
    Threads::Threads
    ${CMAKE_DL_LIBS}
)

if(TARGET glm::glm)
    target_link_libraries(vulkan_voxel_game PRIVATE glm::glm)
endif()
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(vulkan_voxel_game PRIVATE nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT vulkan_voxel_game)
    set_target_properties(vulkan_voxel_game PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:vulkan_voxel_game>"
    )
endif()
