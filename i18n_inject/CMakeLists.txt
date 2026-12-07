cmake_minimum_required(VERSION 3.20)
# Use forward-slash long paths (CMake 4.3 mishandles backslash escapes).
set(CMAKE_RC_COMPILER "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/rc.exe" CACHE FILEPATH "" FORCE)
set(CMAKE_MT "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/mt.exe" CACHE FILEPATH "" FORCE)
project(vc_i18n_inject LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)

# The localisation DLL: self-contained CJK engine + inline hooks.
add_library(vc_i18n_inject SHARED
    dllmain.cpp
    hook.cpp
    symbols.cpp
    engine/vc_i18n.cpp
    engine/ckf.cpp
    engine/shp_zh.cpp
)
target_include_directories(vc_i18n_inject PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# CJK captions are embedded as UTF-8 string literals; MSVC must not interpret
# them through the active system code page (936 on this machine).
target_compile_options(vc_i18n_inject PRIVATE /utf-8)
target_link_libraries(vc_i18n_inject PRIVATE dbghelp)
# Emit a MAP so crash offsets can be mapped back to functions.
target_link_options(vc_i18n_inject PRIVATE /MAP:vc_i18n_inject.map /MAPINFO:EXPORTS)

# The injector launcher.
add_executable(vc_inject injector.cpp)

# Copy the translation tables + fonts next to the built DLL at configure time
# so a test run needs no manual staging.
set(I18N_DIR "${CMAKE_CURRENT_SOURCE_DIR}/engine")
set(OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}/i18n/zh-cn")
file(GLOB CKF_FILES "${I18N_DIR}/*.ckf")
foreach(f ${CKF_FILES})
    get_filename_component(fname "${f}" NAME)
    configure_file("${f}" "${OUT_DIR}/i18n/zh-cn/${fname}" COPYONLY)
endforeach()
# Translation assets: one merged zh-cn.tsv (numeric TXT_ ids + English
# literals). Staged next to the built DLL for test runs; the shipping package
# keeps it under i18n/<lang>/ in the game directory.
file(GLOB TSV_FILES "${CMAKE_CURRENT_SOURCE_DIR}/../assets/zh-cn/*.tsv")
foreach(f ${TSV_FILES})
    get_filename_component(fname "${f}" NAME)
    configure_file("${f}" "${OUT_DIR}/i18n/zh-cn/${fname}" COPYONLY)
endforeach()
