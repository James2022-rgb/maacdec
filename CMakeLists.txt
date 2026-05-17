cmake_minimum_required(VERSION 3.22)

# --------------------------------------------------------------------------------
# Internal variables
#

set(TARGET_NAME "maacdec")
set(SRC_DIR "src")

# --------------------------------------------------------------------------------
# Project
#

project(${TARGET_NAME}
  VERSION 0.1.0.0
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED True)
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Werror=thread-safety")
endif()

# --------------------------------------------------------------------------------
# thirdparty targets
#
# libfdk-aac (Fraunhofer FDK AAC). License is proprietary-permissive with
# patent restrictions -- the bundling NOTICE must accompany binary
# distributions. Acceptable for an internal playground / personal app;
# flag before any production / public distribution.
#

if(NOT TARGET fdk-aac)
  include(FetchContent)
  FetchContent_Declare(fdk-aac
    GIT_REPOSITORY https://github.com/mstorsjo/fdk-aac.git
    GIT_TAG        v2.0.3
  )
  set(BUILD_PROGRAMS    OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(fdk-aac)
  if(TARGET fdk-aac)
    set_target_properties(fdk-aac PROPERTIES FOLDER "external/fdk-aac")

    # Android NDK shim for libfdk-aac's AOSP-internal include.
    # libSBRdec/src/lpp_tran.cpp does:
    #   #ifdef __ANDROID__
    #   #include "log/log.h"
    #   #endif
    # and calls `android_errorWriteLog(0x534e4554, "112160868")` at
    # two security-fix sites (the "SNET" + AOSP-issue-id tag pattern
    # AOSP uses for security event reporting). Both `log/log.h` (an
    # AOSP system/core header) and `android_errorWriteLog` (an
    # internal liblog symbol) are absent from the NDK, so an NDK
    # build fails on both the include and the call. Drop a private
    # shim header that no-ops the function -- the security event
    # logging only matters inside the AOSP build.
    if(ANDROID)
      set(_fdk_aac_log_stub_dir "${CMAKE_CURRENT_BINARY_DIR}/fdk_aac_log_stub")
      file(WRITE "${_fdk_aac_log_stub_dir}/log/log.h"
        "// Stub for libfdk-aac's AOSP-only liblog usage on NDK builds.\n"
        "#pragma once\n"
        "#ifdef __cplusplus\n"
        "extern \"C\" {\n"
        "#endif\n"
        "static inline int android_errorWriteLog(int /*tag*/, const char* /*subTag*/) { return 0; }\n"
        "#ifdef __cplusplus\n"
        "}\n"
        "#endif\n")
      target_include_directories(fdk-aac PRIVATE "${_fdk_aac_log_stub_dir}")
    endif()
  endif()
endif()

# --------------------------------------------------------------------------------
# project target
#

add_library(${TARGET_NAME} STATIC)
target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)

set(SOURCES_PRIVATE_ROOT_DIR "${SRC_DIR}/${TARGET_NAME}/private")
set(SOURCES_PUBLIC_ROOT_DIR  "${SRC_DIR}/${TARGET_NAME}/public")

set(SOURCES_MAACDEC_PUBLIC
  ${SOURCES_PUBLIC_ROOT_DIR}/aac_fdk_decoder.h
  ${SOURCES_PUBLIC_ROOT_DIR}/aac_sample_source.h
  ${SOURCES_PUBLIC_ROOT_DIR}/streaming_aac_audio_source.h
)
source_group("Public" FILES ${SOURCES_MAACDEC_PUBLIC})

set(SOURCES_MAACDEC_PRIVATE
  ${SOURCES_PRIVATE_ROOT_DIR}/aac_fdk_decoder.cpp
  ${SOURCES_PRIVATE_ROOT_DIR}/streaming_aac_audio_source.cpp
)
source_group("Private" FILES ${SOURCES_MAACDEC_PRIVATE})

target_sources(${TARGET_NAME} PRIVATE
  ${SOURCES_MAACDEC_PUBLIC}
  ${SOURCES_MAACDEC_PRIVATE}
)

target_include_directories(${TARGET_NAME} PUBLIC
  ${SRC_DIR}
)

target_include_directories(${TARGET_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${SOURCES_PRIVATE_ROOT_DIR}
)

target_link_libraries(${TARGET_NAME} PUBLIC
  mbase
  maudio
)

target_link_libraries(${TARGET_NAME} PRIVATE
  fdk-aac
)
