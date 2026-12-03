# SPDX-License-Identifier: GPL-3.0-or-later
#
# The Rust parts (src/rust: the demo player reader vt_demo, the lighting bake vt_lighting, the
# compiled shader reader vt_shader, the VTF reader vt_texture and the compiled map reader vt_bsp),
# built by cargo into the build folder as one static library (vt_rs: two would each bring Rust's
# standard library and clash) and linked into the core.

find_program(CARGO_EXECUTABLE cargo REQUIRED)
set(VT_RUST_DIR "${PROJECT_SOURCE_DIR}/src/rust")
set(VT_RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/rust")
set(VT_RUST_LIB "${VT_RUST_TARGET_DIR}/release/${CMAKE_STATIC_LIBRARY_PREFIX}vt_rs${CMAKE_STATIC_LIBRARY_SUFFIX}")
file(GLOB_RECURSE VT_RUST_SOURCES CONFIGURE_DEPENDS "${VT_RUST_DIR}/*.rs" "${VT_RUST_DIR}/*/Cargo.toml")

add_custom_command(
    OUTPUT "${VT_RUST_LIB}"
    COMMAND "${CARGO_EXECUTABLE}" build --release -p vt_rs --target-dir "${VT_RUST_TARGET_DIR}"
    WORKING_DIRECTORY "${VT_RUST_DIR}"
    DEPENDS ${VT_RUST_SOURCES} "${VT_RUST_DIR}/Cargo.toml"
    COMMENT "Building the Rust parts"
    VERBATIM)
add_custom_target(vt_rust_build DEPENDS "${VT_RUST_LIB}")

add_library(vt_rust STATIC IMPORTED GLOBAL)
set_target_properties(vt_rust PROPERTIES IMPORTED_LOCATION "${VT_RUST_LIB}")
target_include_directories(vt_rust INTERFACE "${VT_RUST_DIR}/vt_demo" "${VT_RUST_DIR}/vt_lighting" "${VT_RUST_DIR}/vt_shader"
    "${VT_RUST_DIR}/vt_texture" "${VT_RUST_DIR}/vt_bsp")
add_dependencies(vt_rust vt_rust_build)
if(UNIX)
    target_link_libraries(vt_rust INTERFACE ${CMAKE_DL_LIBS} m Threads::Threads)
elseif(WIN32)
    target_link_libraries(vt_rust INTERFACE ws2_32 userenv ntdll bcrypt synchronization dbghelp)
endif()
