cmake_minimum_required(VERSION 3.22)
project(orbvi_studio VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
include(cmake/FoxgloveSdk.cmake)

option(ORBVI_STUDIO_BUILD_LIVE
  "Build the native ORBVI SDK-backed live STUDIO process" OFF)
option(ORBVI_STUDIO_INTERNAL
  "Enable Internal-only modules; must not be used for external releases" OFF)

if(ORBVI_STUDIO_INTERNAL)
  add_compile_definitions(ORBVI_STUDIO_INTERNAL=1)
else()
  add_compile_definitions(ORBVI_STUDIO_INTERNAL=0)
endif()

orbvi_studio_add_sdk(orbvi_studio_vendor_sdk)

file(READ
  "${CMAKE_CURRENT_SOURCE_DIR}/schemas/orbvi.DeviceStatus.schema.json"
  ORBVI_DEVICE_STATUS_SCHEMA_JSON
)
configure_file(
  cmake/device_status_schema.hpp.in
  generated/orbvi_studio/device_status_schema.hpp
  @ONLY
)

add_library(orbvi_studio_core
  adapter/src/bridge_health.cpp
  adapter/src/bridge_health_ticker.cpp
  adapter/src/bridge_runtime.cpp
  adapter/src/client_presence.cpp
  adapter/src/device_connection.cpp
  adapter/src/device_connection_lifecycle.cpp
  adapter/src/endpoint_store.cpp
  adapter/src/recording.cpp
  adapter/src/message_mapper.cpp
  adapter/src/stream_activation.cpp
  adapter/src/stream_demand.cpp
  adapter/src/user_facing_error.cpp
)
target_include_directories(orbvi_studio_core
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_compile_features(orbvi_studio_core PUBLIC cxx_std_17)
target_compile_definitions(orbvi_studio_core
  PUBLIC ORBVI_STUDIO_VERSION="${PROJECT_VERSION}"
)

if(MSVC)
  target_compile_options(orbvi_studio_core PRIVATE /W4 /permissive-)
else()
  target_compile_options(orbvi_studio_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(orbvi_studio_sdk_sink adapter/src/foxglove_sink.cpp)
target_include_directories(orbvi_studio_sdk_sink
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
)
target_link_libraries(orbvi_studio_sdk_sink
  PUBLIC
    orbvi_studio_core
  PRIVATE
    orbvi_studio_vendor_sdk
)
target_compile_definitions(orbvi_studio_sdk_sink PUBLIC
  "ORBVI_STUDIO_TRANSPORT_TCP_NODELAY=${ORBVI_STUDIO_TRANSPORT_TCP_NODELAY}"
)
target_compile_features(orbvi_studio_sdk_sink PUBLIC cxx_std_17)

add_library(orbvi_studio_demo_source adapter/src/demo_source.cpp)
target_include_directories(orbvi_studio_demo_source
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
)
target_link_libraries(orbvi_studio_demo_source PUBLIC orbvi_studio_core)
target_compile_features(orbvi_studio_demo_source PUBLIC cxx_std_17)

add_executable(orbvi_studio_demo adapter/src/main.cpp)
target_link_libraries(orbvi_studio_demo
  PRIVATE
    orbvi_studio_demo_source
    orbvi_studio_sdk_sink
)

install(TARGETS orbvi_studio_demo RUNTIME DESTINATION bin)

if(ORBVI_STUDIO_BUILD_LIVE)
  find_package(orbvi_sdk 2.0.0 CONFIG REQUIRED COMPONENTS shared)
  if(NOT TARGET orbvi_sdk::shared)
    message(FATAL_ERROR
      "orbvi_sdk CONFIG package did not export orbvi_sdk::shared")
  endif()

  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_LIBRARIES orbvi_sdk::shared)
  unset(ORBVI_STUDIO_SDK_HAS_FULL_BULK CACHE)
  check_cxx_source_compiles("
    #include <orbvi_sdk/transport_options.hpp>
    #include <orbvi_sdk/status.hpp>
    #include <orbvi_sdk/registered_cloud.hpp>
    int main() {
      auto profile = orbvi_sdk::TransportProfile::VendorBulkFull;
      auto predicted = orbvi_sdk::StreamId::PredictedPose;
      auto optimized = orbvi_sdk::StreamId::OptimizedPose;
      auto pose_format = orbvi_sdk::FrameFormat::LocalizationPose;
      auto registered = orbvi_sdk::StreamId::RegisteredCloud;
      auto decode_registered = &orbvi_sdk::DecodeRegisteredCloud;
      (void)profile;
      (void)predicted; (void)optimized; (void)pose_format;
      (void)registered; (void)decode_registered;
    }" ORBVI_STUDIO_SDK_HAS_FULL_BULK)
  unset(CMAKE_REQUIRED_LIBRARIES)
  if(NOT ORBVI_STUDIO_SDK_HAS_FULL_BULK)
    message(FATAL_ERROR
      "ORBVI STUDIO requires the current SDK with VendorBulkFull, split pose streams and registered RGB clouds; "
      "install the latest SDK and use a fresh build directory (see docs/SDK_MIGRATION.md)")
  endif()

  add_library(orbvi_studio_orbvi_mapper
    adapter/src/orbvi_status_mapper.cpp
    adapter/src/sdk_telemetry_mapper.cpp
  )
  target_include_directories(orbvi_studio_orbvi_mapper
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  )
  target_link_libraries(orbvi_studio_orbvi_mapper
    PUBLIC
      orbvi_studio_core
      orbvi_sdk::shared
  )
  target_compile_features(orbvi_studio_orbvi_mapper PUBLIC cxx_std_17)

  add_library(orbvi_studio_image_mapper adapter/src/image_mapper.cpp)
  target_include_directories(orbvi_studio_image_mapper
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  )
  target_link_libraries(orbvi_studio_image_mapper PUBLIC orbvi_sdk::shared)
  target_compile_features(orbvi_studio_image_mapper PUBLIC cxx_std_17)

  add_library(orbvi_studio_sensor_mapper adapter/src/sensor_mapper.cpp)
  target_include_directories(orbvi_studio_sensor_mapper
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  )
  target_link_libraries(orbvi_studio_sensor_mapper
    PUBLIC
      orbvi_studio_core
      orbvi_sdk::shared
  )
  target_compile_features(orbvi_studio_sensor_mapper PUBLIC cxx_std_17)

  add_library(orbvi_studio_orbvi_source adapter/src/orbvi_sdk_source.cpp)
  target_include_directories(orbvi_studio_orbvi_source
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  )
  target_link_libraries(orbvi_studio_orbvi_source
    PUBLIC orbvi_studio_orbvi_mapper
  )
  target_compile_features(orbvi_studio_orbvi_source PUBLIC cxx_std_17)

  add_library(orbvi_studio_orbvi_adapter
    adapter/src/orbvi_sdk_client_adapter.cpp
  )
  target_include_directories(orbvi_studio_orbvi_adapter
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  )
  target_link_libraries(orbvi_studio_orbvi_adapter
    PUBLIC orbvi_studio_orbvi_source
  )
  target_compile_features(orbvi_studio_orbvi_adapter PUBLIC cxx_std_17)

  add_library(orbvi_studio_live_bridge
    adapter/src/live_bridge.cpp
    adapter/src/recording_session.cpp)
  target_include_directories(orbvi_studio_live_bridge
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/adapter/include>
  )
  target_link_libraries(orbvi_studio_live_bridge
    PUBLIC
      orbvi_studio_orbvi_adapter
      orbvi_studio_image_mapper
      orbvi_studio_sensor_mapper
      orbvi_studio_sdk_sink
  )
  target_compile_features(orbvi_studio_live_bridge PUBLIC cxx_std_17)

  add_library(orbvi_studio_live_cli OBJECT adapter/src/live_main.cpp)
  target_link_libraries(orbvi_studio_live_cli
    PRIVATE
      orbvi_studio_live_bridge
  )
  target_compile_features(orbvi_studio_live_cli PRIVATE cxx_std_17)

  add_executable(orbvi_studio_live
    $<TARGET_OBJECTS:orbvi_studio_live_cli>
  )
  target_link_libraries(orbvi_studio_live
    PRIVATE
      orbvi_studio_live_bridge
      orbvi_sdk::shared
  )
  set_target_properties(orbvi_studio_live PROPERTIES
    OUTPUT_NAME orbvi_studio
  )
  if(APPLE)
    set_target_properties(orbvi_studio_live PROPERTIES
      INSTALL_RPATH "@loader_path/../lib")
  elseif(UNIX)
    set_target_properties(orbvi_studio_live PROPERTIES
      INSTALL_RPATH "$ORIGIN/../lib")
  endif()
  install(TARGETS orbvi_studio_live
    RUNTIME DESTINATION bin
    COMPONENT live)
  install(IMPORTED_RUNTIME_ARTIFACTS orbvi_sdk::shared
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    COMPONENT live)

  install(PROGRAMS scripts/orbvi_studio_service.sh
    DESTINATION bin
    COMPONENT live)
  if(WIN32)
    install(PROGRAMS scripts/OrbviStudioService.ps1
      DESTINATION bin
      COMPONENT live)
  endif()

  if(BUILD_TESTING)
    add_executable(test_orbvi_status_mapper adapter/test/test_orbvi_status_mapper.cpp)
    target_link_libraries(test_orbvi_status_mapper
      PRIVATE orbvi_studio_orbvi_mapper
    )
    add_test(NAME test_orbvi_status_mapper COMMAND test_orbvi_status_mapper)

    add_executable(test_orbvi_sdk_source adapter/test/test_orbvi_sdk_source.cpp)
    target_link_libraries(test_orbvi_sdk_source
      PRIVATE orbvi_studio_orbvi_source
    )
    add_test(NAME test_orbvi_sdk_source COMMAND test_orbvi_sdk_source)

    add_executable(test_orbvi_sdk_client_adapter
      adapter/test/test_orbvi_sdk_client_adapter.cpp)
    target_link_libraries(test_orbvi_sdk_client_adapter
      PRIVATE orbvi_studio_orbvi_adapter)
    add_test(NAME test_orbvi_sdk_client_adapter COMMAND test_orbvi_sdk_client_adapter)

    add_executable(test_image_mapper adapter/test/test_image_mapper.cpp)
    target_link_libraries(test_image_mapper
      PRIVATE orbvi_studio_image_mapper
    )
    target_compile_definitions(test_image_mapper PRIVATE
      ORBVI_STUDIO_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/adapter/test/fixtures")
    add_test(NAME test_image_mapper COMMAND test_image_mapper)

    add_executable(test_sensor_mapper adapter/test/test_sensor_mapper.cpp)
    target_link_libraries(test_sensor_mapper
      PRIVATE orbvi_studio_sensor_mapper
    )
    add_test(NAME test_sensor_mapper COMMAND test_sensor_mapper)
  endif()
endif()

if(BUILD_TESTING)
  add_executable(test_bridge_health adapter/test/test_bridge_health.cpp)
  target_link_libraries(test_bridge_health PRIVATE orbvi_studio_core)
  add_test(NAME test_bridge_health COMMAND test_bridge_health)

  add_executable(test_bridge_health_ticker
    adapter/test/test_bridge_health_ticker.cpp)
  target_link_libraries(test_bridge_health_ticker PRIVATE orbvi_studio_core)
  add_test(NAME test_bridge_health_ticker COMMAND test_bridge_health_ticker)

  add_executable(test_device_connection adapter/test/test_device_connection.cpp)
  target_link_libraries(test_device_connection PRIVATE orbvi_studio_core)
  add_test(NAME test_device_connection COMMAND test_device_connection)

  add_executable(test_device_connection_lifecycle
    adapter/test/test_device_connection_lifecycle.cpp
  )
  target_link_libraries(test_device_connection_lifecycle
    PRIVATE orbvi_studio_core
  )
  add_test(
    NAME test_device_connection_lifecycle
    COMMAND test_device_connection_lifecycle
  )

  if(ORBVI_STUDIO_BUILD_LIVE)
    add_executable(test_recording adapter/test/test_recording.cpp)
    target_link_libraries(test_recording PRIVATE orbvi_studio_live_bridge)
    target_compile_definitions(test_recording PRIVATE
      ORBVI_STUDIO_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/adapter/test/fixtures")
    add_test(NAME test_recording COMMAND test_recording)
  endif()

  add_executable(test_endpoint_store adapter/test/test_endpoint_store.cpp)
  target_link_libraries(test_endpoint_store PRIVATE orbvi_studio_core)
  add_test(NAME test_endpoint_store COMMAND test_endpoint_store)

  add_executable(test_user_facing_error adapter/test/test_user_facing_error.cpp)
  target_link_libraries(test_user_facing_error PRIVATE orbvi_studio_core)
  add_test(NAME test_user_facing_error COMMAND test_user_facing_error)

  add_executable(test_bridge_core adapter/test/test_bridge_core.cpp)
  target_link_libraries(test_bridge_core PRIVATE orbvi_studio_core)
  add_test(NAME test_bridge_core COMMAND test_bridge_core)

  add_executable(test_stream_demand adapter/test/test_stream_demand.cpp)
  target_link_libraries(test_stream_demand PRIVATE orbvi_studio_core)
  add_test(NAME test_stream_demand COMMAND test_stream_demand)

  add_executable(test_timestamp_pacer adapter/test/test_timestamp_pacer.cpp)
  target_link_libraries(test_timestamp_pacer PRIVATE orbvi_studio_core)
  add_test(NAME test_timestamp_pacer COMMAND test_timestamp_pacer)

  add_executable(test_foxglove_sink adapter/test/test_foxglove_sink.cpp)
  target_link_libraries(test_foxglove_sink PRIVATE orbvi_studio_sdk_sink)
  add_test(NAME test_foxglove_sink COMMAND test_foxglove_sink)

  add_executable(test_demo_source adapter/test/test_demo_source.cpp)
  target_link_libraries(test_demo_source PRIVATE orbvi_studio_demo_source)
  add_test(NAME test_demo_source COMMAND test_demo_source)
endif()
