# SPDX-License-Identifier: MIT
# Builds against a copy of the engine with the recording code. Regular builds and the SDK do not contain that code.
find_program(KIT_CHECK_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(local "${CMAKE_CURRENT_LIST_DIR}")
set(recordRoot "${CMAKE_CURRENT_BINARY_DIR}/record-inputs")
file(GLOB_RECURSE recordSources CONFIGURE_DEPENDS "${kitEngine}/*")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${local}/prepare.mjs" "${local}/observe.slang" ${recordSources})
set(observation opaque)
set(layer OFF)
if(KIT_CHECK_RECORD_FOREGROUND)
    set(layer ON)
endif()
if(KIT_CHECK_RECORD_IDENTITIES)
    set(observation identity)
elseif(KIT_CHECK_THIN_GEOMETRY)
    set(observation colour)
endif()
execute_process(COMMAND "${KIT_CHECK_NODE}" "${local}/prepare.mjs" "${kitEngine}" "${recordRoot}" "${observation}"
                "${layer}" COMMAND_ERROR_IS_FATAL ANY)
set(kitEngine "${recordRoot}/raysynapse")
