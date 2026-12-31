cmake_minimum_required(VERSION 3.22)
project(OpenDollhouseVita VERSION 0.0.1 LANGUAGES C CXX)
if(NOT VITASDK)
  message(FATAL_ERROR "Use VitaSDK's vita.toolchain.cmake")
endif()
include("${VITASDK}/share/vita.cmake" REQUIRED)
option(ODH_VITA_BRIDGE_DIAGNOSTICS "Expose Vita test-session reports to PluginDevVita" OFF)
option(ODH_VITA_PSP2_TOOLING "Build for USB console and PSP2 profiling with host-side symbols" OFF)
if(ODH_VITA_PSP2_TOOLING)
  if(ODH_VITA_BRIDGE_DIAGNOSTICS)
    message(FATAL_ERROR "Choose either PluginDevVita diagnostics or psp2-tooling")
  endif()
  # Keep Release optimization, but retain DWARF and use the active newlib
  # thread's stdio when running under LOADP.
  add_compile_options(-g)
  add_compile_definitions(__DYNAMIC_REENT__)
endif()
option(ODH_VITA_SELECTIVE_LTO "Experiment: link-time optimization outside the SimAntics VM" OFF)
option(ODH_VITA_FAST_VM_DISPATCH "Experiment: shorten TS1 action checks and route growth queries" OFF)
option(ODH_VITA_REUSE_CHOICE_WORKSPACE "Experiment: reuse autonomy work buffers and combine supported BHAV checks" OFF)
set(ODH_VITA_VITAGL_PREFIX "" CACHE PATH "Optional VitaGL and patched SDL2 RGBA-only dependency prefix")
set(ODH_BUILD_DESKTOP OFF CACHE BOOL "" FORCE)
set(ODH_BUILD_LEGACY_TOOLS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
if(ODH_VITA_VITAGL_PREFIX)
  # The VitaGL SDL renderer compiles all enabled shaders at startup. ODH only
  # uses RGBA; use the patched SDL2 build with SDL_HAVE_YUV=0 from this prefix.
  set(SDL2_DIR "${ODH_VITA_VITAGL_PREFIX}/lib/cmake/SDL2" CACHE PATH "VitaGL SDL2 package" FORCE)
endif()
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
if(ODH_VITA_FAST_VM_DISPATCH)
  target_compile_definitions(odh_engine PRIVATE ODH_VITA_FAST_VM_DISPATCH)
endif()
if(ODH_VITA_REUSE_CHOICE_WORKSPACE)
  # VMThread and VMEntity declarations must agree across all engine consumers.
  target_compile_definitions(odh_engine PUBLIC ODH_VITA_REUSE_CHOICE_WORKSPACE)
endif()
add_executable(opendollhouse VitaMain.cpp VitaHost.cpp VitaDisplayClock.cpp VitaPowerProfile.cpp VitaLotSpritePrefetch.cpp DevBridge.cpp StdioCapture.cpp PrintfFormatCompat.cpp ../desktop/SdlAudio.cpp
  "${CMAKE_CURRENT_LIST_DIR}/../../../tools/reference_patch_setup.cpp")
target_compile_features(opendollhouse PRIVATE cxx_std_17)
target_include_directories(opendollhouse PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../desktop")
target_compile_definitions(opendollhouse PRIVATE SDL_MAIN_HANDLED ODH_PLATFORM_VITA)
if(ODH_VITA_PSP2_TOOLING)
  target_compile_definitions(opendollhouse PRIVATE ODH_VITA_PSP2_TOOLING)
endif()
set(odh_vita_name "OpenDollhouse")
if(ODH_VITA_BRIDGE_DIAGNOSTICS)
  target_compile_definitions(opendollhouse PRIVATE ODH_VITA_BRIDGE_DIAGNOSTICS)
endif()
target_link_libraries(opendollhouse PRIVATE odh_engine SDL2::SDL2-static SceSysmem_stub SceAppMgr_stub SceCommonDialog_stub SceNet_stub SceSysmodule_stub ScePower_stub SceDisplay_stub)
if(ODH_VITA_VITAGL_PREFIX)
  target_compile_definitions(opendollhouse PRIVATE ODH_VITA_VITAGL)
  target_compile_definitions(odh_engine PUBLIC ODH_VITA_TERRAIN_STRIPS)
  target_sources(opendollhouse PRIVATE
    VitaFrameWorker.cpp
    VitaLargeRegion.cpp
    VitaLargeAllocations.cpp
    VitaLotProducer.cpp
    VitaObjectReadAhead.cpp
    VitaInteractionResources.cpp
    VitaAvatarPoser.cpp
    VitaPosePool.cpp
    VitaPoseComposer.cpp
    VitaRawSpriteComposer.cpp
    VitaScenePlan.cpp
    VitaSceneStage.cpp
    retained_renderer/VitaGpuPresenter.cpp
    retained_renderer/gfx/gl.cpp
    retained_renderer/gfx/sprite_renderer.cpp
    retained_renderer/gfx/lot_layer.cpp
    retained_renderer/render/draw_list.cpp
    retained_renderer/render/canvas.cpp)
  target_include_directories(opendollhouse PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/retained_renderer"
    "${ODH_VITA_VITAGL_PREFIX}/include")
  target_link_directories(opendollhouse PRIVATE "${ODH_VITA_VITAGL_PREFIX}/lib")
  target_link_libraries(opendollhouse PRIVATE vitaGL vitashark mathneon SceShaccCgExt taihen_stub)
  # As in the reference Vita renderer, libstdc++'s weak pthread references
  # require the archive to be linked in full for real mutexes/condition waits.
  target_link_libraries(opendollhouse PRIVATE -Wl,--whole-archive pthread -Wl,--no-whole-archive)
  # Keep the SDK allocator for the ordinary Vita path and use the separated
  # large-allocation arena only for the explicit Vita runtime profile.
  target_link_options(opendollhouse PRIVATE
    "-Wl,--wrap=_Znwj,--wrap=_Znaj,--wrap=_ZnwjRKSt9nothrow_t,--wrap=_ZnajRKSt9nothrow_t"
    "-Wl,--wrap=_ZdlPv,--wrap=_ZdaPv,--wrap=_ZdlPvj,--wrap=_ZdaPvj,--wrap=_ZdlPvRKSt9nothrow_t,--wrap=_ZdaPvRKSt9nothrow_t")
endif()
if(ODH_VITA_SELECTIVE_LTO)
  # TheSimsVita's Vita build reports a VM regression under whole-program LTO.
  # Compare that methodology independently, retaining the current VM compiler
  # options while optimizing the surrounding engine and presentation modules.
  include(CheckIPOSupported)
  check_ipo_supported(RESULT odh_ipo_supported OUTPUT odh_ipo_error LANGUAGES CXX)
  if(NOT odh_ipo_supported)
    message(FATAL_ERROR "VitaSDK selective LTO is unavailable: ${odh_ipo_error}")
  endif()
  set_property(TARGET odh_engine odh_original_ui opendollhouse
    PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  get_target_property(odh_vita_engine_sources odh_engine SOURCES)
  get_target_property(odh_vita_engine_dir odh_engine SOURCE_DIR)
  foreach(odh_vita_source IN LISTS odh_vita_engine_sources)
    if(odh_vita_source MATCHES "odh-engine/src/simantics/")
      get_filename_component(odh_vita_absolute_source "${odh_vita_source}" ABSOLUTE BASE_DIR "${odh_vita_engine_dir}")
      set_property(SOURCE "${odh_vita_absolute_source}" TARGET_DIRECTORY odh_engine
        APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
    endif()
  endforeach()
endif()

# The installed Vita newlib does not support the C99 z/j/t printf lengths.
# Keep this ABI adapter local to this executable, including static dependencies.
# vita-elf-create appends SCE metadata to the executable segment. Reserve a
# 64 KiB-aligned gap before writable data using the SDK linker's own option;
# otherwise a change in code size can leave insufficient room for packaging.
target_link_options(opendollhouse PRIVATE
  "-Wl,--defsym=__sce_headroom=0x10000"
  "-Wl,--wrap=printf,--wrap=fprintf,--wrap=sprintf,--wrap=snprintf,--wrap=vprintf,--wrap=vfprintf,--wrap=vsprintf,--wrap=vsnprintf")
if(ODH_VITA_PSP2_TOOLING)
  vita_create_self(eboot.bin opendollhouse UNSAFE NOASLR)
else()
  vita_create_self(eboot.bin opendollhouse UNSAFE)
endif()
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
set(ODH_VITA_BUILD_REF "" CACHE STRING "Override the LiveArea source revision (defaults to the Git commit)")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(odh_livearea_dir "${CMAKE_CURRENT_LIST_DIR}/livearea-art")
if(ODH_VITA_LIVEAREA_DIR)
  set(odh_livearea_dir "${ODH_VITA_LIVEAREA_DIR}")
endif()
set(odh_livearea)
foreach(odh_asset IN ITEMS icon0.png pic0.png livearea/contents/bg0.png
    livearea/contents/startup.png livearea/contents/template.xml)
  set(odh_staged_asset "${CMAKE_CURRENT_BINARY_DIR}/livearea-art/${odh_asset}")
  if(odh_asset STREQUAL "livearea/contents/bg0.png")
    # The revision is resolved on each build, including an incremental build
    # after a checkout or commit. The script only rewrites changed pixels.
    set(odh_stamp_args)
    if(ODH_VITA_BUILD_REF)
      list(APPEND odh_stamp_args --ref "${ODH_VITA_BUILD_REF}")
    endif()
    add_custom_target(odh_livearea_build_ref
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/stamp-livearea.py"
        "${odh_livearea_dir}/${odh_asset}" "${odh_staged_asset}"
        "${CMAKE_CURRENT_LIST_DIR}/../../.." ${odh_stamp_args}
      BYPRODUCTS "${odh_staged_asset}"
      DEPENDS "${odh_livearea_dir}/${odh_asset}" "${CMAKE_CURRENT_LIST_DIR}/stamp-livearea.py"
      VERBATIM)
  else()
    configure_file("${odh_livearea_dir}/${odh_asset}" "${odh_staged_asset}" COPYONLY)
  endif()
  list(APPEND odh_livearea "${odh_staged_asset}" "sce_sys/${odh_asset}")
endforeach()
# The SDK's vita_create_vpk flattens file paths into a space-separated string.
# Keep resource arguments as a CMake list so builds on a path containing spaces work.
set(odh_vpk_files ${odh_notices} ${odh_livearea}
  "${CMAKE_CURRENT_LIST_DIR}/../../../engine/odh-engine/src/third_party/thai_dictionary/thai-breaks.bin" "thai-breaks.bin")
set(ODH_VITA_FEATURE_PROFILE "" CACHE FILEPATH "Optional Vita feature profile bundled with the VPK")
if(ODH_VITA_FEATURE_PROFILE)
  if(ODH_VITA_BRIDGE_DIAGNOSTICS OR ODH_VITA_PSP2_TOOLING OR NOT ODH_VITA_VITAGL_PREFIX)
    message(FATAL_ERROR "A bundled Vita feature profile requires the regular VitaGL build")
  endif()
  target_compile_definitions(opendollhouse PRIVATE ODH_VITA_PACKAGED_FEATURE_PROFILE)
  configure_file("${ODH_VITA_FEATURE_PROFILE}" "${CMAKE_CURRENT_BINARY_DIR}/vita-feature-profile.txt" COPYONLY)
  file(STRINGS "${ODH_VITA_FEATURE_PROFILE}" odh_profile_lines ENCODING UTF-8)
  set(odh_profile_entries "")
  foreach(odh_marker IN LISTS odh_profile_lines)
    if(odh_marker MATCHES "^#" OR odh_marker STREQUAL "")
      continue()
    endif()
    if(NOT odh_marker MATCHES "^(vita|portable)-[a-z0-9-]+$")
      message(FATAL_ERROR "Invalid Vita feature profile marker: ${odh_marker}")
    endif()
    string(APPEND odh_profile_entries "    \"${odh_marker}\",\n")
  endforeach()
  if(odh_profile_entries STREQUAL "")
    message(FATAL_ERROR "The bundled Vita feature profile is empty")
  endif()
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/VitaPackagedFeatures.inc"
    CONTENT "${odh_profile_entries}" @ONLY)
  target_include_directories(opendollhouse PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  list(APPEND odh_vpk_files "${CMAKE_CURRENT_BINARY_DIR}/vita-feature-profile.txt" "vita-feature-profile.txt")
endif()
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
add_dependencies(OpenDollhouse.vpk-vpk eboot.bin-self odh_livearea_build_ref)
