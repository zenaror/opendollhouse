cmake_minimum_required(VERSION 3.22)
project(OpenDollhouseVita VERSION 0.0.1 LANGUAGES C CXX)
if(NOT VITASDK)
  message(FATAL_ERROR "Use VitaSDK's vita.toolchain.cmake")
endif()
include("${VITASDK}/share/vita.cmake" REQUIRED)
option(ODH_VITA_BRIDGE_DIAGNOSTICS "Expose Vita test-session reports to PluginDevVita" OFF)
set(ODH_BUILD_DESKTOP OFF CACHE BOOL "" FORCE)
set(ODH_BUILD_LEGACY_TOOLS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
find_package(SDL2 2.0.18 CONFIG REQUIRED)
set(ODH_VITA_ICONV_ROOT "" CACHE PATH "Local static libiconv prefix from prepare-vita-iconv.sh")
if(NOT EXISTS "${ODH_VITA_ICONV_ROOT}/include/iconv.h" OR
   NOT EXISTS "${ODH_VITA_ICONV_ROOT}/lib/libiconv.a")
  message(FATAL_ERROR "Prepare Vita iconv and set ODH_VITA_ICONV_ROOT; SDK headers alone are insufficient")
endif()
set(Iconv_IS_BUILT_IN FALSE CACHE BOOL "Use the Vita static conversion library" FORCE)
set(Iconv_INCLUDE_DIR "${ODH_VITA_ICONV_ROOT}/include" CACHE PATH "Vita iconv header" FORCE)
set(Iconv_LIBRARY "${ODH_VITA_ICONV_ROOT}/lib/libiconv.a" CACHE FILEPATH "Vita iconv library" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../.." "${CMAKE_BINARY_DIR}/engine-root")
add_executable(opendollhouse VitaMain.cpp DevBridge.cpp StdioCapture.cpp PrintfFormatCompat.cpp ../desktop/SdlAudio.cpp
  "${CMAKE_CURRENT_LIST_DIR}/../../../tools/reference_patch_setup.cpp")
target_compile_features(opendollhouse PRIVATE cxx_std_17)
target_compile_definitions(opendollhouse PRIVATE SDL_MAIN_HANDLED ODH_PLATFORM_VITA)
set(odh_vita_name "OpenDollhouse")
if(ODH_VITA_BRIDGE_DIAGNOSTICS)
  target_compile_definitions(opendollhouse PRIVATE ODH_VITA_BRIDGE_DIAGNOSTICS)
  set(odh_vita_name "OpenDollhouse Diagnostics")
endif()
target_link_libraries(opendollhouse PRIVATE odh_engine SDL2::SDL2-static SceSysmem_stub SceAppMgr_stub SceCommonDialog_stub SceNet_stub SceSysmodule_stub ScePower_stub)
# The installed Vita newlib does not support the C99 z/j/t printf lengths.
# Keep this ABI adapter local to this executable, including static dependencies.
# vita-elf-create appends SCE metadata to the executable segment. Reserve a
# 64 KiB-aligned gap before writable data using the SDK linker's own option;
# otherwise a change in code size can leave insufficient room for packaging.
target_link_options(opendollhouse PRIVATE
  "-Wl,--defsym=__sce_headroom=0x10000"
  "-Wl,--wrap=printf,--wrap=fprintf,--wrap=sprintf,--wrap=snprintf,--wrap=vprintf,--wrap=vfprintf,--wrap=vsprintf,--wrap=vsnprintf")
vita_create_self(eboot.bin opendollhouse UNSAFE)
set(odh_notices
  "${CMAKE_CURRENT_LIST_DIR}/../../odh-engine/LICENSE" "licenses/Sims3DS-MPL-2.0.txt"
  "${CMAKE_CURRENT_LIST_DIR}/../../odh-engine/CREDITS.md" "licenses/Sims3DS-CREDITS.md"
  "${CMAKE_CURRENT_LIST_DIR}/../../odh-engine/src/third_party/minimp3/LICENSE" "licenses/minimp3.txt"
  "${ODH_SDL_SOURCE}/LICENSE.txt" "licenses/SDL2.txt"
  "${ODH_ZLIB_SOURCE}/LICENSE" "licenses/zlib.txt"
  "${ODH_VITA_ICONV_ROOT}/share/licenses/libiconv-LGPL-2.1.txt" "licenses/libiconv-LGPL-2.1.txt"
  "${ODH_VITA_ICONV_ROOT}/share/licenses/libiconv-source.txt" "licenses/libiconv-source.txt")
file(GLOB odh_engine_notices "${CMAKE_CURRENT_LIST_DIR}/../../odh-engine/LICENSES/*" "${CMAKE_CURRENT_LIST_DIR}/licenses/*")
foreach(odh_notice IN LISTS odh_engine_notices)
  get_filename_component(odh_leaf "${odh_notice}" NAME)
  list(APPEND odh_notices "${odh_notice}" "licenses/${odh_leaf}")
endforeach()
set(ODH_VITA_LIVEAREA_DIR "" CACHE PATH "Override the bundled Vita LiveArea artwork directory")
set(odh_livearea_dir "${CMAKE_CURRENT_LIST_DIR}/livearea-art")
if(ODH_VITA_LIVEAREA_DIR)
  set(odh_livearea_dir "${ODH_VITA_LIVEAREA_DIR}")
endif()
set(odh_livearea)
foreach(odh_asset IN ITEMS icon0.png pic0.png livearea/contents/bg0.png
    livearea/contents/startup.png livearea/contents/template.xml)
  set(odh_staged_asset "${CMAKE_CURRENT_BINARY_DIR}/livearea-art/${odh_asset}")
  configure_file("${odh_livearea_dir}/${odh_asset}" "${odh_staged_asset}" COPYONLY)
  list(APPEND odh_livearea "${odh_staged_asset}" "sce_sys/${odh_asset}")
endforeach()
# The SDK's vita_create_vpk flattens file paths into a space-separated string.
# Keep resource arguments as a CMake list so builds on a path containing spaces work.
set(odh_vpk_files ${odh_notices} ${odh_livearea}
  "${CMAKE_CURRENT_LIST_DIR}/../../../engine/odh-engine/src/third_party/thai_dictionary/thai-breaks.bin" "thai-breaks.bin")
set(odh_vpk_args)
set(odh_vpk_deps)
while(odh_vpk_files)
  list(POP_FRONT odh_vpk_files odh_source odh_destination)
  list(APPEND odh_vpk_args -a "${odh_source}=${odh_destination}")
  list(APPEND odh_vpk_deps "${odh_source}")
endwhile()
separate_arguments(odh_sfo_flags NATIVE_COMMAND "${VITA_MKSFOEX_FLAGS}")
separate_arguments(odh_pack_flags NATIVE_COMMAND "${VITA_PACK_VPK_FLAGS}")
set(odh_param "${CMAKE_CURRENT_BINARY_DIR}/OpenDollhouse.vpk_param.sfo")
set(odh_exec "${CMAKE_CURRENT_BINARY_DIR}/eboot.bin")
set(odh_vpk "${CMAKE_CURRENT_BINARY_DIR}/OpenDollhouse.vpk")
add_custom_command(OUTPUT "${odh_param}"
  COMMAND "${VITA_MKSFOEX}" ${odh_sfo_flags} -s APP_VER=00.01 -s TITLE_ID=ODH000001 "${odh_vita_name}" "${odh_param}"
  DEPENDS "${odh_exec}" VERBATIM)
add_custom_command(OUTPUT "${odh_vpk}"
  COMMAND "${VITA_PACK_VPK}" ${odh_pack_flags} ${odh_vpk_args} -s "${odh_param}" -b "${odh_exec}" "${odh_vpk}.out"
  COMMAND "${CMAKE_COMMAND}" -E copy "${odh_vpk}.out" "${odh_vpk}"
  DEPENDS "${odh_param}" "${odh_exec}" ${odh_vpk_deps} VERBATIM)
add_custom_target(OpenDollhouse.vpk-vpk ALL DEPENDS "${odh_vpk}")
add_dependencies(OpenDollhouse.vpk-vpk eboot.bin-self)
