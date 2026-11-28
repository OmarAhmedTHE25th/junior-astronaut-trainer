cmake_minimum_required(VERSION 3.20)
project(jamt_engine VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(JAMT_ENABLE_LIBPQ "Link libpq for PostgreSQL cold-storage sink if available" ON)
option(JAMT_ENABLE_TESTS "Build unit and crash-recovery test suites" ON)
option(JAMT_ENABLE_BENCH "Build headless 10k-astronaut load benchmark (jamt-bench)" ON)
option(JAMT_STATIC_LINK "Build statically linked release binary where possible" OFF)

# Strict warning flags across all targets
set(JAMT_WARN_FLAGS -Wall -Wextra -Werror -Wpedantic)

# Separate Debug (ASan + UBSan) and Release (-O3, no sanitizers to preserve RAM during load tests)
set(JAMT_DEBUG_FLAGS -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined)
set(JAMT_RELEASE_FLAGS -O3 -DNDEBUG)

# Enable SSE4.2 CRC32C hardware instruction on x86_64
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    set(JAMT_ARCH_FLAGS -msse4.2)
else()
    set(JAMT_ARCH_FLAGS "")
endif()

find_package(Threads REQUIRED)

# Optional libpq discovery
set(JAMT_HAS_LIBPQ 0)
if(JAMT_ENABLE_LIBPQ)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBPQ QUIET libpq)
    endif()
    if(LIBPQ_FOUND)
        set(JAMT_HAS_LIBPQ 1)
        message(STATUS "JAMT: libpq found (${LIBPQ_VERSION}) — enabling native PostgreSQL pipelined cold sync")
    else()
        message(STATUS "JAMT: libpq not found — building pg_sink with dry-run/spool fallback (install libpq-dev to enable native PG sync)")
    endif()
endif()

# Core static library shared by jamt-engine, jamt-bench, and jamt-tests
add_library(jamt_core STATIC
    src/sim/soa_world.cpp
    src/net/ws_codec.cpp
    src/net/epoll_reactor.cpp
    src/net/donki_chaos.cpp
    src/storage/flight_recorder.cpp
    src/storage/wal_ledger.cpp
    src/storage/pg_sink.cpp
    src/hw/uart_bridge.cpp
)

target_include_directories(jamt_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(jamt_core PUBLIC
    ${JAMT_WARN_FLAGS}
    ${JAMT_ARCH_FLAGS}
    $<$<CONFIG:Debug>:${JAMT_DEBUG_FLAGS}>
    $<$<CONFIG:Release>:${JAMT_RELEASE_FLAGS}>
    $<$<CONFIG:RelWithDebInfo>:${JAMT_RELEASE_FLAGS} -g>
)

target_link_options(jamt_core PUBLIC
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)

target_link_libraries(jamt_core PUBLIC Threads::Threads)

if(JAMT_HAS_LIBPQ)
    target_compile_definitions(jamt_core PUBLIC JAMT_HAS_LIBPQ=1)
    target_include_directories(jamt_core PUBLIC ${LIBPQ_INCLUDE_DIRS})
    target_link_libraries(jamt_core PUBLIC ${LIBPQ_LIBRARIES})
else()
    target_compile_definitions(jamt_core PUBLIC JAMT_HAS_LIBPQ=0)
endif()

# Main production daemon
add_executable(jamt-engine src/main.cpp)
target_link_libraries(jamt-engine PRIVATE jamt_core)
if(JAMT_STATIC_LINK AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_link_options(jamt-engine PRIVATE -static-libgcc -static-libstdc++)
endif()

# Headless 10k-astronaut load benchmark
if(JAMT_ENABLE_BENCH)
    add_executable(jamt-bench src/bench/jamt_bench.cpp)
    target_link_libraries(jamt-bench PRIVATE jamt_core)
endif()

# Self-contained CTest test suite (zero external network fetches required)
if(JAMT_ENABLE_TESTS)
    enable_testing()
    add_executable(jamt-tests tests/test_jamt.cpp)
    target_link_libraries(jamt-tests PRIVATE jamt_core)
    add_test(NAME jamt_unit_and_crash_suite COMMAND jamt-tests)
endif()
