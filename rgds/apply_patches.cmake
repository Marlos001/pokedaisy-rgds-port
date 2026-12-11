# The RG DS port's changes to upstream PokeDaisy, kept as patches over the `upstream` submodule (rgds/patches/*.patch,
# in name order) so a later sync is a submodule bump and a re-check of these. Each is applied once: one that already is
# (it applies in reverse) is left alone; one that applies neither way stops the configure.
find_package(Git REQUIRED)
file(GLOB RGDS_PATCHES "${CMAKE_CURRENT_LIST_DIR}/patches/*.patch")
list(SORT RGDS_PATCHES)
foreach(p ${RGDS_PATCHES})
    get_filename_component(name "${p}" NAME)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${UPSTREAM}" apply --reverse --check "${p}"
                    RESULT_VARIABLE applied OUTPUT_QUIET ERROR_QUIET)
    if(applied EQUAL 0)
        continue()
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${UPSTREAM}" apply "${p}" RESULT_VARIABLE rc ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "rgds/patches/${name} doesn't apply to upstream/: ${err}")
    endif()
    message(STATUS "upstream: applied rgds/patches/${name}")
endforeach()
