cmake_minimum_required(VERSION 3.16)
project(pokedaisy-linux C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# pokedaisy: upstream PokeDaisy (the `upstream` submodule, gitlab.com/pokedaisy/pokedaisy) - its portable companion core
# and the 3DS app's session, driven by rgds/main.c on the RG DS's two panels.
# pokedaisy-legacy: the port as it was before the upstream sync (core/ + linux/host.c, the October 2026 core), kept as
# a fallback while the new one is tried on the handheld. -DPD_LEGACY=OFF leaves it out.
option(PD_LEGACY "also build pokedaisy-legacy, the pre-sync port" ON)

set(UPSTREAM "${CMAKE_SOURCE_DIR}/upstream")
foreach(sub third_party/mgba/CMakeLists.txt third_party/armgba/src/gba.c third_party/gpsp/gba_memory.c third_party/zlib/CMakeLists.txt)
    if(NOT EXISTS "${UPSTREAM}/${sub}")
        message(FATAL_ERROR "upstream/${sub} is missing. Run:\n"
            "  git submodule update --init upstream\n"
            "  git -C upstream submodule update --init third_party/mgba third_party/armgba third_party/gpsp third_party/zlib")
    endif()
endforeach()

# The RG DS port's own patches to upstream (rgds/patches): applied to the submodule's files once, checked each configure.
include("${CMAKE_SOURCE_DIR}/rgds/apply_patches.cmake")

# --- mGBA 0.10.5 (upstream's submodule), with the Game Boy core upstream's session links ---
foreach(off BUILD_SHARED BUILD_GL BUILD_GLES2 BUILD_GLES3 BUILD_PERF BUILD_TEST BUILD_SUITE BUILD_LIBRETRO BUILD_PYTHON
            USE_DEBUGGERS USE_GDB_STUB USE_EDITLINE USE_FFMPEG USE_DISCORD_RPC USE_LZMA USE_LUA USE_ELF USE_SQLITE3
            USE_LIBZIP USE_MINIZIP USE_PNG USE_ZLIB BUILD_LTO)
    set(${off} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(on BUILD_STATIC DISABLE_FRONTENDS DISABLE_DEPS M_CORE_GBA M_CORE_GB SKIP_INSTALL_ALL USE_PTHREADS)
    set(${on} ON CACHE BOOL "" FORCE)
endforeach()
set(SKIP_LIBRARY OFF CACHE BOOL "" FORCE)
add_subdirectory("${UPSTREAM}/third_party/mgba" mgba EXCLUDE_FROM_ALL)

# --- zlib (armGBA's archive readers; a cross toolchain has none) ---
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${UPSTREAM}/third_party/zlib" zlib EXCLUDE_FROM_ALL)
set(PD_ZLIB_INC "${UPSTREAM}/third_party/zlib" "${CMAKE_CURRENT_BINARY_DIR}/zlib")

# --- SDL2: the firmware's own (find_package; rgds-build/ points it at the handheld's copy), else a static 2.30 ---
find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    include(FetchContent)
    set(SDL2_SRC "${CMAKE_SOURCE_DIR}/third_party/SDL2")
    if(NOT EXISTS "${SDL2_SRC}/CMakeLists.txt")
        FetchContent_Declare(sdl2
            URL https://github.com/libsdl-org/SDL/releases/download/release-2.30.11/SDL2-2.30.11.tar.gz
            URL_HASH SHA256=8b8d4aef2038533da814965220f88f77d60dfa0f32685f80ead65e501337da7f)
        FetchContent_GetProperties(sdl2)
        if(NOT sdl2_POPULATED)
            FetchContent_Populate(sdl2)
            set(SDL2_SRC "${sdl2_SOURCE_DIR}")
        endif()
    endif()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    add_subdirectory("${SDL2_SRC}" "${CMAKE_CURRENT_BINARY_DIR}/sdl2" EXCLUDE_FROM_ALL)
    set(PD_SDL_TARGET SDL2-static)
    set(PD_SDL_INCLUDES "${SDL2_SRC}/include")
elseif(TARGET SDL2::SDL2)
    set(PD_SDL_TARGET SDL2::SDL2)
else()
    set(PD_SDL_TARGET ${SDL2_LIBRARIES})
    set(PD_SDL_INCLUDES ${SDL2_INCLUDE_DIRS})
endif()

# --- armGBA and gpSP (upstream's other GBA cores: --core armgba; gpSP only links, its recompiler is the 3DS's) ---
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(ARMGBA_BACKEND a64)
    set(ARMGBA_RENDER_SIMD render-neon.c)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(ARMGBA_RENDER_SIMD render-x86.c)
endif()
include("${UPSTREAM}/3ds/emu/armgba.cmake")
target_include_directories(pd_armgba PRIVATE ${PD_ZLIB_INC})
target_include_directories(pd_armgba_archive PRIVATE ${PD_ZLIB_INC})
target_link_libraries(pd_armgba PUBLIC zlibstatic)
target_link_libraries(pd_armgba_archive PUBLIC zlibstatic)
include("${UPSTREAM}/3ds/emu/gpsp.cmake")
find_package(Threads REQUIRED)

# --- pokedaisy ---
find_package(Git QUIET)
set(RGDS_VERSION "unknown")
if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_SOURCE_DIR}" describe --always --dirty
                    OUTPUT_VARIABLE PORT_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${UPSTREAM}" describe --tags --always
                    OUTPUT_VARIABLE UP_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    set(RGDS_VERSION "port ${PORT_REV}, upstream ${UP_REV}")
endif()
configure_file("${CMAKE_SOURCE_DIR}/rgds/rgds_version.h.in" "${CMAKE_CURRENT_BINARY_DIR}/rgds_version.h" @ONLY)

set(CPP "${UPSTREAM}/shared/src/commonMain/cpp")
file(GLOB UP_CORE CONFIGURE_DEPENDS "${UPSTREAM}/3ds/core/*.c")
file(GLOB UP_HOST CONFIGURE_DEPENDS "${UPSTREAM}/3ds/host/*.c")
add_executable(pokedaisy
    rgds/main.c
    ${UP_HOST} ${UP_CORE}
    "${UPSTREAM}/3ds/desktop/pd_png.c"
    "${CPP}/pk_host.c" "${CPP}/pk_call.c" "${CPP}/pk_cheats.c" "${CPP}/pk_gb_field.c" "${CPP}/pk_wide.c" "${CPP}/pk_wide_gb.c"
    "${CPP}/pk_flight.c" "${CPP}/pk_gb_audio.c"
    "${UPSTREAM}/linux/fly.c" "${UPSTREAM}/linux/flash.c" "${UPSTREAM}/linux/flight.c" "${UPSTREAM}/linux/tm_teach.c"
    "${UPSTREAM}/linux/field_items.c" "${UPSTREAM}/linux/gb_field.c" "${UPSTREAM}/linux/wild.c" "${UPSTREAM}/linux/hud.c"
    "${UPSTREAM}/linux/quick_menu.c"
    ${PD_ARMGBA_GLUE} ${PD_GPSP_GLUE})
target_include_directories(pokedaisy PRIVATE
    "${UPSTREAM}/3ds/core" "${UPSTREAM}/3ds/desktop" "${UPSTREAM}/linux" "${CPP}"
    "${UPSTREAM}/third_party/mgba/include" "${UPSTREAM}/third_party/mgba/src" "${CMAKE_CURRENT_BINARY_DIR}/mgba/include"
    "${CMAKE_CURRENT_BINARY_DIR}" ${PD_SDL_INCLUDES})
target_compile_definitions(pokedaisy PRIVATE M_CORE_GBA M_CORE_GB BUILD_STATIC PK_WIDE_CACHE
    PK_WIDE_MAX_VIEW_W=400 PK_WIDE_MAX_VIEW_H=240)
target_compile_options(pokedaisy PRIVATE -std=gnu11 -O2 -Wall -Wno-unused-parameter)
target_link_libraries(pokedaisy PRIVATE mgba pd_armgba pd_gpsp zlibstatic ${PD_SDL_TARGET} Threads::Threads m dl)
pd_mgba_renames(pokedaisy)
install(TARGETS pokedaisy RUNTIME DESTINATION bin)

# --- pokedaisy-legacy: the port before the sync ---
if(PD_LEGACY)
    file(GLOB LEGACY_CORE CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/core/*.c")
    add_executable(pokedaisy-legacy
        linux/host.c linux/pd_pc.c linux/pd_png.c linux/pd_ra.c linux/pd_zip.c linux/pd_sha1.c
        third_party/tinf/tinflate.c ${LEGACY_CORE})
    target_include_directories(pokedaisy-legacy PRIVATE
        "${CMAKE_SOURCE_DIR}/core" "${CMAKE_SOURCE_DIR}/linux" "${CMAKE_SOURCE_DIR}/third_party/tinf"
        "${UPSTREAM}/third_party/mgba/include" "${UPSTREAM}/third_party/mgba/src" "${CMAKE_CURRENT_BINARY_DIR}/mgba/include"
        ${PD_SDL_INCLUDES})
    target_compile_definitions(pokedaisy-legacy PRIVATE M_CORE_GBA BUILD_STATIC USE_PTHREADS
        PD_SHARE_DIR="${CMAKE_INSTALL_PREFIX}/share/pokedaisy")
    target_compile_options(pokedaisy-legacy PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(pokedaisy-legacy PRIVATE mgba ${PD_SDL_TARGET} m pthread dl)

    add_executable(pokedaisy-preview linux/preview.c linux/pd_png.c ${LEGACY_CORE})
    target_include_directories(pokedaisy-preview PRIVATE "${CMAKE_SOURCE_DIR}/core" "${CMAKE_SOURCE_DIR}/linux")
    target_link_libraries(pokedaisy-preview PRIVATE m)
    target_compile_options(pokedaisy-preview PRIVATE -Wall -Wextra)
endif()
