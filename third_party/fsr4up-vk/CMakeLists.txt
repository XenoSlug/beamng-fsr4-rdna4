# FP8-only native Linux Vulkan backend derived from auz466/fsr4up-vk (MIT).
# Extracts AMD's FP8 SPIR-V shaders and initializer weights at build time from
# amd_fidelityfx_upscaler_vk.dll (FidelityFX SDK 2.4.0, SHA-256 4a7e895a...dab7).
cmake_minimum_required(VERSION 3.20)
project(fsr4up-vk-fp8 LANGUAGES CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

set(FSR4UP_AMD_DLL "$ENV{FSR4UP_AMD_DLL}" CACHE FILEPATH
    "AMD's amd_fidelityfx_upscaler_vk.dll from FSR SDK 2.4.0 (SHA-256 4a7e895a...dab7)")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(VULKAN_HEADERS_DIR)
    if(NOT EXISTS "${VULKAN_HEADERS_DIR}/vulkan/vulkan_core.h")
        message(FATAL_ERROR "VULKAN_HEADERS_DIR (${VULKAN_HEADERS_DIR}) does not contain vulkan/vulkan_core.h")
    endif()
else()
    find_path(VULKAN_HEADERS_DIR vulkan/vulkan_core.h REQUIRED)
endif()

set(FFX_API_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../amd-fidelityfx-api)

set(GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(ASSETS ${GEN}/assets.bin ${GEN}/assets_gen.h)
if(FSR4UP_AMD_DLL)
    get_filename_component(dll "${FSR4UP_AMD_DLL}" ABSOLUTE)
    if(NOT EXISTS "${dll}")
        message(FATAL_ERROR "FSR4UP_AMD_DLL: ${dll} does not exist")
    endif()
    file(CONFIGURE OUTPUT ${GEN}/dll_path.txt CONTENT "${dll}\n")
    file(GLOB setup_scripts CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/setup.py
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/carve.py
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/reflect.py)
    add_custom_command(OUTPUT ${ASSETS}
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/setup.py --dll ${dll} --out ${GEN}
        DEPENDS ${dll} ${GEN}/dll_path.txt ${CMAKE_CURRENT_SOURCE_DIR}/data/model.json ${setup_scripts}
        COMMENT "Extracting AMD FP8 shaders and initializer data from ${dll}"
        VERBATIM)
elseif(NOT EXISTS ${GEN}/assets.bin)
    message(FATAL_ERROR "FSR4UP_AMD_DLL must point to amd_fidelityfx_upscaler_vk.dll (FidelityFX SDK 2.4.0)")
endif()
add_custom_target(fsr4up_assets_gen DEPENDS ${ASSETS})

add_library(fsr4up SHARED src/fsr4up.cpp src/assets.S)
add_dependencies(fsr4up fsr4up_assets_gen)
set_target_properties(fsr4up PROPERTIES
    OUTPUT_NAME amd_fidelityfx_upscaler_vk
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_source_files_properties(src/assets.S PROPERTIES OBJECT_DEPENDS ${GEN}/assets.bin)
set_source_files_properties(src/fsr4up.cpp PROPERTIES OBJECT_DEPENDS ${GEN}/assets_gen.h)
target_include_directories(fsr4up PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${FFX_API_DIR}
    ${GEN}
    ${VULKAN_HEADERS_DIR})
target_compile_options(fsr4up PRIVATE
    $<$<COMPILE_LANGUAGE:ASM>:-Wa,-I${GEN}>
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Werror -ffp-contract=off>)
target_link_options(fsr4up PRIVATE -Wl,--no-undefined -Wl,-z,defs)
target_link_libraries(fsr4up PRIVATE ${CMAKE_DL_LIBS} m)
