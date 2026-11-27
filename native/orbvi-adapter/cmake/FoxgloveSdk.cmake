include_guard(GLOBAL)

include(FetchContent)

set(ORBVI_STUDIO_SDK_VERSION "0.24.0" CACHE STRING "Pinned Foxglove SDK version")
set(ORBVI_STUDIO_SDK_ARCHIVE "" CACHE FILEPATH
  "Optional pre-downloaded Foxglove SDK archive; SHA256 is still verified")
set(ORBVI_STUDIO_SDK_DIST_DIR "" CACHE PATH
  "Optional locally built Foxglove SDK dist with ORBVI transport identity")
option(ORBVI_STUDIO_REQUIRE_TCP_NODELAY
  "Reject Foxglove SDK artifacts without the ORBVI TCP_NODELAY transport patch"
  OFF)

set(ORBVI_STUDIO_SDK_SOURCE_COMMIT
  "429c28100fc1679c95536c5c321adbd95abb9a07")
set(ORBVI_STUDIO_SDK_TRANSPORT_PATCH "tcp-nodelay-v1")
set(ORBVI_STUDIO_SDK_TRANSPORT_PATCH_SHA256
  "40377b2ede57219d350a6dad38d8d83afb351f2dd4121cd68c56648d15774d4c")

function(orbvi_studio_add_sdk target_name)
  if(TARGET "${target_name}")
    return()
  endif()

  if(NOT ORBVI_STUDIO_SDK_VERSION STREQUAL "0.24.0")
    message(FATAL_ERROR
      "Unsupported Foxglove SDK version ${ORBVI_STUDIO_SDK_VERSION}; "
      "update the platform SHA256 table before changing the version.")
  endif()

  set(tcp_nodelay_patched FALSE)
  if(ORBVI_STUDIO_SDK_DIST_DIR)
    get_filename_component(
      foxglove_sdk_source "${ORBVI_STUDIO_SDK_DIST_DIR}" ABSOLUTE
    )
    set(identity_file
      "${foxglove_sdk_source}/orbvi-foxglove-transport.json")
    if(NOT EXISTS "${identity_file}")
      message(FATAL_ERROR
        "ORBVI_STUDIO_SDK_DIST_DIR is missing ${identity_file}")
    endif()
    file(READ "${identity_file}" identity_json)
    string(JSON identity_version ERROR_VARIABLE identity_error
      GET "${identity_json}" sdk_version)
    if(identity_error)
      message(FATAL_ERROR "Invalid Foxglove SDK identity: ${identity_error}")
    endif()
    string(JSON identity_commit GET "${identity_json}" source_commit)
    string(JSON identity_patch GET "${identity_json}" transport_patch)
    string(JSON identity_patch_sha256 GET "${identity_json}" patch_sha256)
    if(NOT identity_version STREQUAL ORBVI_STUDIO_SDK_VERSION OR
       NOT identity_commit STREQUAL ORBVI_STUDIO_SDK_SOURCE_COMMIT OR
       NOT identity_patch STREQUAL ORBVI_STUDIO_SDK_TRANSPORT_PATCH OR
       NOT identity_patch_sha256 STREQUAL
           ORBVI_STUDIO_SDK_TRANSPORT_PATCH_SHA256)
      message(FATAL_ERROR
        "Foxglove SDK identity mismatch: version=${identity_version}, "
        "commit=${identity_commit}, patch=${identity_patch}, "
        "patch_sha256=${identity_patch_sha256}")
    endif()
    if(NOT EXISTS
       "${foxglove_sdk_source}/lib/cmake/foxglove-sdk/foxglove-sdkConfig.cmake")
      message(FATAL_ERROR
        "ORBVI_STUDIO_SDK_DIST_DIR is not a Foxglove SDK dist: "
        "${foxglove_sdk_source}")
    endif()
    set(tcp_nodelay_patched TRUE)
  else()
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" processor)
    if(processor MATCHES "^(arm64|aarch64)$")
      set(architecture "aarch64")
    elseif(processor MATCHES "^(x86_64|amd64)$")
      set(architecture "x86_64")
    else()
      message(FATAL_ERROR "Unsupported processor for Foxglove SDK: ${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    if(APPLE)
      set(platform "${architecture}-apple-darwin")
    elseif(WIN32)
      set(platform "${architecture}-pc-windows-msvc")
    elseif(UNIX)
      set(platform "${architecture}-unknown-linux-gnu")
    else()
      message(FATAL_ERROR "Unsupported operating system for Foxglove SDK")
    endif()

    set(sha256_aarch64-apple-darwin
      "61b0c86a062234253c5afee5b0f43d72ebdcdbf84071d3fa61f56b430293b552")
    set(sha256_x86_64-apple-darwin
      "8242bb96ccc8f874fc8e788524d7cd3c027bcf523544cd1bb274fdc17e6c1945")
    set(sha256_aarch64-pc-windows-msvc
      "b8d228975e73c489bacbc2474ec6e699a1a966b104d66c37f66fd84b8e27271f")
    set(sha256_x86_64-pc-windows-msvc
      "7823b85f3b9bcc51e6cad5e96c9a56ba83653c0e1f7bee9c017654355b9c673e")
    set(sha256_aarch64-unknown-linux-gnu
      "27f689210f277bbf05cddc96df14e1149ac34c9b68a6f05ba14f2c7baa7ee6ae")
    set(sha256_x86_64-unknown-linux-gnu
      "4381e1759f08b76f3bb2bf27ac4ab480caeb5cd71b8119221866c469534490c4")

    set(archive_sha256 "${sha256_${platform}}")
    if(NOT archive_sha256)
      message(FATAL_ERROR "Missing Foxglove SDK SHA256 for ${platform}")
    endif()

    set(archive_name
      "foxglove-v${ORBVI_STUDIO_SDK_VERSION}-cpp-${platform}.zip")
    if(ORBVI_STUDIO_SDK_ARCHIVE)
      if(NOT EXISTS "${ORBVI_STUDIO_SDK_ARCHIVE}")
        message(FATAL_ERROR
          "ORBVI_STUDIO_SDK_ARCHIVE does not exist: "
          "${ORBVI_STUDIO_SDK_ARCHIVE}")
      endif()
      get_filename_component(
        local_archive "${ORBVI_STUDIO_SDK_ARCHIVE}" ABSOLUTE
      )
      set(archive_url "file://${local_archive}")
    else()
      set(archive_url
        "https://github.com/foxglove/foxglove-sdk/releases/download/"
        "sdk/v${ORBVI_STUDIO_SDK_VERSION}/${archive_name}")
      string(CONCAT archive_url ${archive_url})
    endif()

    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
      set(extract_timestamp_option DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    endif()
    FetchContent_Declare(
      foxglove_sdk_dist
      URL "${archive_url}"
      URL_HASH "SHA256=${archive_sha256}"
      ${extract_timestamp_option}
    )
    FetchContent_GetProperties(foxglove_sdk_dist)
    if(NOT foxglove_sdk_dist_POPULATED)
      if(POLICY CMP0169)
        cmake_policy(SET CMP0169 OLD)
      endif()
      FetchContent_Populate(foxglove_sdk_dist)
    endif()
    set(foxglove_sdk_source "${foxglove_sdk_dist_SOURCE_DIR}")
  endif()

  if(ORBVI_STUDIO_REQUIRE_TCP_NODELAY AND NOT tcp_nodelay_patched)
    message(FATAL_ERROR
      "A Foxglove SDK dist built by scripts/build_foxglove_sdk_nodelay.* "
      "is required for production packaging")
  endif()

  find_package(foxglove-sdk CONFIG REQUIRED
    PATHS "${foxglove_sdk_source}"
    NO_DEFAULT_PATH
  )
  foxglove_sdk_add_cpp_library("${target_name}" TYPE STATIC REMOTE_ACCESS OFF)
  if(tcp_nodelay_patched)
    target_compile_definitions("${target_name}" PUBLIC
      ORBVI_STUDIO_TRANSPORT_TCP_NODELAY=1)
    set(ORBVI_STUDIO_TRANSPORT_TCP_NODELAY 1 PARENT_SCOPE)
  else()
    target_compile_definitions("${target_name}" PUBLIC
      ORBVI_STUDIO_TRANSPORT_TCP_NODELAY=0)
    set(ORBVI_STUDIO_TRANSPORT_TCP_NODELAY 0 PARENT_SCOPE)
  endif()

  # v0.24.0's Apple static archive uses Rust sysinfo IOKit symbols, but the
  # distributed CMake package only propagates Security and CoreFoundation.
  if(APPLE)
    target_link_libraries("${target_name}" PUBLIC "-framework IOKit")
  endif()
endfunction()
