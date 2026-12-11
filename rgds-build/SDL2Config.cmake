# find_package(SDL2) for the handheld's own libSDL2 (copied off the device) and the matching release headers.
# Layout: $SYSROOT/include/SDL2/*.h, $SYSROOT/lib/libSDL2-2.0.so.0
get_filename_component(_rgds_sys "${SDL2_DIR}" ABSOLUTE)
set(SDL2_FOUND TRUE)
set(SDL2_INCLUDE_DIRS "${_rgds_sys}/include/SDL2")
set(SDL2_LIBRARIES "${_rgds_sys}/lib/libSDL2-2.0.so.0")
