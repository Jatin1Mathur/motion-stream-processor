cmake_minimum_required(VERSION 3.20)
project(motion_stream_processor
  VERSION 1.0.0
  DESCRIPTION "C++17 pipeline: IMU data over MQTT/Protobuf -> parallel motion features -> PostgreSQL"
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

option(MSP_BUILD_TESTS "Build unit tests" ON)
option(MSP_BUILD_BENCH "Build the throughput benchmark" ON)
option(MSP_WERROR "Treat warnings as errors" OFF)
set(MSP_SANITIZER "" CACHE STRING "Sanitizer: '', address (ASan+UBSan) or thread (TSan)")

# ---------------------------------------------------------------- warnings
add_library(msp_warnings INTERFACE)
target_compile_options(msp_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
  -Wno-sign-conversion)
if(MSP_WERROR)
  target_compile_options(msp_warnings INTERFACE -Werror)
endif()

# ---------------------------------------------------------------- sanitizers
if(MSP_SANITIZER STREQUAL "address")
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
elseif(MSP_SANITIZER STREQUAL "thread")
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
elseif(NOT MSP_SANITIZER STREQUAL "")
  message(FATAL_ERROR "Unknown MSP_SANITIZER '${MSP_SANITIZER}'")
endif()

# ---------------------------------------------------------------- dependencies
find_package(Threads REQUIRED)
find_package(Protobuf REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)
pkg_check_modules(PQXX REQUIRED IMPORTED_TARGET libpqxx)

# ---------------------------------------------------------------- protobuf
add_library(msp_proto STATIC proto/imu.proto)
protobuf_generate(TARGET msp_proto LANGUAGE cpp
  IMPORT_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/proto
  PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
# protoc output lands in gen/ or gen/proto/ depending on the CMake version
target_include_directories(msp_proto PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/gen ${CMAKE_CURRENT_BINARY_DIR}/gen/proto)
target_link_libraries(msp_proto PUBLIC protobuf::libprotobuf)

# ---------------------------------------------------------------- embedded schema
# sql/schema.sql is the single source of truth; it is compiled into the binary
# so the processor can create its table on start-up.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/sql/schema.sql MSP_SCHEMA_SQL)
configure_file(cmake/schema_sql.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/gen/schema_sql.hpp @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS sql/schema.sql)

# ---------------------------------------------------------------- core library
# Everything except main() lives here, so tests and benchmark use the same code.
add_library(msp_core STATIC
  src/config.cpp
  src/decoder.cpp
  src/validator.cpp
  src/feature_extractor.cpp
  src/windower.cpp
  src/pipeline.cpp
  src/csv_storage.cpp
  src/postgres_storage.cpp
  src/mqtt_subscriber.cpp)
target_include_directories(msp_core PUBLIC include PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
target_link_libraries(msp_core
  PUBLIC msp_proto Threads::Threads
  PRIVATE msp_warnings PkgConfig::MOSQUITTO PkgConfig::PQXX)

add_executable(msp_processor src/main.cpp)
target_link_libraries(msp_processor PRIVATE msp_core msp_warnings)

if(MSP_BUILD_BENCH)
  add_executable(msp_bench bench/bench_pipeline.cpp)
  target_link_libraries(msp_bench PRIVATE msp_core msp_warnings)
endif()

if(MSP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

install(TARGETS msp_processor RUNTIME DESTINATION bin)
