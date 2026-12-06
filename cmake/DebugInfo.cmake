# Debug builds' debug information kept out of the programs: in .dwo files beside the objects
# (where gdb finds it), the rest compressed. With it all inside, a RelWithDebInfo vomit-tools
# came to 520 MB, 490 of them debug information, and every test program as much again. Included
# before the dependencies, whose debug information goes into the same programs.
include(CheckLinkerFlag)

option(VOMIT_TOOLS_SPLIT_DEBUG "Keep debug builds' debug information out of the programs (GCC and Clang off Windows)" ON)

if(VOMIT_TOOLS_SPLIT_DEBUG AND NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(_debug_configs "$<CONFIG:Debug,RelWithDebInfo>")
    add_compile_options("$<$<AND:${_debug_configs},$<COMPILE_LANGUAGE:C,CXX>>:-gsplit-dwarf>")
    check_linker_flag(CXX "LINKER:--compress-debug-sections=zstd" VOMIT_TOOLS_LINKER_ZSTD)
    if(VOMIT_TOOLS_LINKER_ZSTD)
        add_link_options("$<${_debug_configs}:LINKER:--compress-debug-sections=zstd>")
    endif()
endif()
