# SPDX-License-Identifier: MIT
# Exercise camera eligibility and the production variant generator without a device.
cmake_minimum_required(VERSION 3.28)
project(TransportBindings NONE)
if(RaySynapse_DEVICE_BACKEND STREQUAL "WebGPU")
    set(EMSCRIPTEN TRUE)
endif()
get_filename_component(device "${CMAKE_CURRENT_LIST_DIR}/../../../raysynapse/device" ABSOLUTE)
include("${device}/compile.cmake")
include("${device}/stage.cmake")
# The test changes local copies of the camera entry and two includes. Use
# the unmodified stock sources for all other includes.
set(source "${CMAKE_BINARY_DIR}/transport.slang")
set(dir "${CMAKE_BINARY_DIR}/base")
set(flags -I "${device}/shaders" -DPHOTOMETRIC=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
raysynapse_shader(plain "${dir}" physical-center-pages-ps "${source}" psScene fragment ${flags})
raysynapse_shader(shaded "${dir}" physical-occlusion-center-pages-ps "${source}" psScene fragment ${flags} -DOCCLUSION=1)
# A D3D12 bare companion has a different layout. Compile the two full programs only.
list(GET plain 0 a)
list(GET shaded 0 b)
_raysynapse_camera_variants(GRID cameras "${a}" "${b}")
get_target_property(files cameras FILES)
list(FILTER files EXCLUDE REGEX "/bare-")
add_custom_target(compare DEPENDS ${files})
