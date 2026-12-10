cmake_minimum_required(VERSION 3.20)
project(vulkan_voxel_game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
find_package(PNG REQUIRED)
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
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${FSR4_LIB_SRC}"
        "$<TARGET_FILE_DIR:vulkan_voxel_game>/${FSR4_LIB_NAME}"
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
