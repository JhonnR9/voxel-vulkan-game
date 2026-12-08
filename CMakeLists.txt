cmake_minimum_required(VERSION 3.20)
project(vulkan_voxel_game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
find_package(PNG REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
pkg_check_modules(SDL3_TTF REQUIRED IMPORTED_TARGET sdl3-ttf)

find_program(GLSLC glslc REQUIRED)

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

# Copy assets and FSR4 shared library to build directory
add_custom_target(copy_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "${CMAKE_CURRENT_BINARY_DIR}/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr4/lib/amd_fidelityfx_upscaler_vk.so"
        "${CMAKE_CURRENT_BINARY_DIR}/amd_fidelityfx_upscaler_vk.so"
    COMMENT "Copying assets and FSR4 library to build directory"
)

file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

add_executable(vulkan_voxel_game ${GAME_SOURCES})
add_dependencies(vulkan_voxel_game compile_shaders copy_assets)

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
    GAME_FSR4_SO="${CMAKE_CURRENT_BINARY_DIR}/amd_fidelityfx_upscaler_vk.so"
)

target_compile_options(vulkan_voxel_game PRIVATE
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -O2
)

target_link_libraries(vulkan_voxel_game PRIVATE
    Vulkan::Vulkan
    PkgConfig::SDL3
    PkgConfig::SDL3_TTF
    PNG::PNG
    Threads::Threads
    ${CMAKE_DL_LIBS}
)
