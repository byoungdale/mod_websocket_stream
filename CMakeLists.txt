cmake_minimum_required(VERSION 3.20)

project(mod_websocket_stream VERSION 0.1.0 LANGUAGES C)

include(CTest)

option(MWS_WARNINGS_AS_ERRORS "Treat this module's compiler warnings as errors" OFF)
option(MWS_INSTALL_CONFIG "Install default websocket_stream.conf.xml when absent" ON)
set(MWS_SANITIZER "NONE" CACHE STRING
    "Sanitizer configuration: NONE, ASAN_UBSAN, or TSAN")
set_property(CACHE MWS_SANITIZER PROPERTY STRINGS NONE ASAN_UBSAN TSAN)

set(MWS_SANITIZER_COMPILE_OPTIONS "")
set(MWS_SANITIZER_LINK_OPTIONS "")
if(MWS_SANITIZER STREQUAL "ASAN_UBSAN")
    list(APPEND MWS_SANITIZER_COMPILE_OPTIONS
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
    )
    list(APPEND MWS_SANITIZER_LINK_OPTIONS
        -fsanitize=address,undefined
    )
elseif(MWS_SANITIZER STREQUAL "TSAN")
    list(APPEND MWS_SANITIZER_COMPILE_OPTIONS
        -fsanitize=thread
        -fno-omit-frame-pointer
    )
    list(APPEND MWS_SANITIZER_LINK_OPTIONS
        -fsanitize=thread
    )
elseif(NOT MWS_SANITIZER STREQUAL "NONE")
    message(FATAL_ERROR
        "Unsupported MWS_SANITIZER='${MWS_SANITIZER}'. Expected NONE, ASAN_UBSAN, or TSAN.")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# FreeSWITCH's Linux headers use POSIX/GNU interfaces such as strdup(). Keep
# strict C11 for this project while exposing the declarations those headers
# expect on glibc-based systems.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_compile_definitions(_GNU_SOURCE)
endif()

find_package(PkgConfig REQUIRED)

# Homebrew's curl is keg-only because macOS ships an older libcurl. Prefer the
# Homebrew .pc file when it is installed, without baking an architecture-specific
# /opt/homebrew path into the project.
if(APPLE)
    find_program(HOMEBREW_EXECUTABLE brew)
    if(HOMEBREW_EXECUTABLE)
        execute_process(
            COMMAND "${HOMEBREW_EXECUTABLE}" --prefix curl
            RESULT_VARIABLE HOMEBREW_CURL_RESULT
            OUTPUT_VARIABLE HOMEBREW_CURL_PREFIX
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(HOMEBREW_CURL_RESULT EQUAL 0)
            set(ENV{PKG_CONFIG_PATH}
                "${HOMEBREW_CURL_PREFIX}/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")
        endif()
    endif()
endif()

pkg_check_modules(FREESWITCH REQUIRED IMPORTED_TARGET freeswitch>=1.11.0)
pkg_check_modules(LIBCURL REQUIRED IMPORTED_TARGET libcurl>=8.21.0)
pkg_check_modules(SPEEXDSP REQUIRED IMPORTED_TARGET speexdsp>=1.2)
pkg_get_variable(FREESWITCH_MODULE_DIR freeswitch modulesdir)
pkg_get_variable(FREESWITCH_CONF_DIR freeswitch confdir)

set(MWS_MODULE_SOURCES
    src/audio_codec.c
    src/bounded_stream.c
    src/captured_audio_buffer.c
    src/captured_audio_resampler.c
    src/freeswitch_command.c
    src/http_headers.c
    src/mod_websocket_stream.c
    src/mws_api.c
    src/mws_config.c
    src/mws_events_status.c
    src/mws_media_bug.c
    src/mws_registry.c
    src/mws_transport_worker.c
    src/playback_audio_buffer.c
    src/playback_audio_resampler.c
    src/playback_marks.c
    src/playback_rate_controller.c
    src/playback_timing.c
    src/resource_limits.c
    src/source_audio_buffer.c
    src/stream_overrides.c
    src/transport_timers.c
    src/websocket_audio_input.c
    src/websocket_protocol.c
)

set(MWS_MODULE_HEADERS
    src/audio_codec.h
    src/bounded_stream.h
    src/captured_audio_buffer.h
    src/captured_audio_resampler.h
    src/freeswitch_command.h
    src/http_headers.h
    src/mws_internal.h
    src/playback_audio_buffer.h
    src/playback_audio_resampler.h
    src/playback_marks.h
    src/playback_rate_controller.h
    src/playback_timing.h
    src/resource_limits.h
    src/source_audio_buffer.h
    src/stream_overrides.h
    src/transport_timers.h
    src/websocket_audio_input.h
    src/websocket_protocol.h
)

set(MWS_BUILD_HASH_INPUT "")
foreach(_mws_hash_file IN LISTS MWS_MODULE_SOURCES MWS_MODULE_HEADERS)
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${_mws_hash_file}" _mws_file_sha256)
    string(APPEND MWS_BUILD_HASH_INPUT "${_mws_hash_file}:${_mws_file_sha256}\n")
endforeach()
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt" _mws_cmake_sha256)
string(APPEND MWS_BUILD_HASH_INPUT "CMakeLists.txt:${_mws_cmake_sha256}\n")
string(SHA256 MWS_BUILD_SHA256 "${MWS_BUILD_HASH_INPUT}")
string(SUBSTRING "${MWS_BUILD_SHA256}" 0 12 MWS_BUILD_ID)
file(WRITE "${CMAKE_BINARY_DIR}/module-build-id" "${MWS_BUILD_ID}\n")

add_library(mod_websocket_stream MODULE ${MWS_MODULE_SOURCES})

target_link_libraries(mod_websocket_stream PRIVATE
    PkgConfig::FREESWITCH
    PkgConfig::LIBCURL
    PkgConfig::SPEEXDSP
)

target_compile_definitions(mod_websocket_stream PRIVATE
    MWS_BUILD_ID="${MWS_BUILD_ID}"
)

target_compile_options(mod_websocket_stream PRIVATE
    $<$<C_COMPILER_ID:AppleClang,Clang,GNU>:-Wall;-Wextra;-Wpedantic>
    $<$<BOOL:${MWS_WARNINGS_AS_ERRORS}>:-Werror>
    ${MWS_SANITIZER_COMPILE_OPTIONS}
)
target_link_options(mod_websocket_stream PRIVATE
    ${MWS_SANITIZER_LINK_OPTIONS}
)

if(BUILD_TESTING AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    message(STATUS "Tests are not included in this source tree; skipping test targets")
endif()

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    find_package(Threads REQUIRED)

    function(mws_add_unit_test)
        cmake_parse_arguments(MWS_TEST "" "NAME;TARGET" "SOURCES;LIBS" ${ARGN})
        add_executable(${MWS_TEST_TARGET} ${MWS_TEST_SOURCES})
        target_include_directories(${MWS_TEST_TARGET} PRIVATE src)
        if(MWS_TEST_LIBS)
            target_link_libraries(${MWS_TEST_TARGET} PRIVATE ${MWS_TEST_LIBS})
        endif()
        target_compile_options(${MWS_TEST_TARGET} PRIVATE
            $<$<C_COMPILER_ID:AppleClang,Clang,GNU>:-Wall;-Wextra;-Wpedantic>
            $<$<BOOL:${MWS_WARNINGS_AS_ERRORS}>:-Werror>
            ${MWS_SANITIZER_COMPILE_OPTIONS}
        )
        target_link_options(${MWS_TEST_TARGET} PRIVATE
            ${MWS_SANITIZER_LINK_OPTIONS}
        )
        add_test(
            NAME ${MWS_TEST_NAME}
            COMMAND ${MWS_TEST_TARGET}
        )
    endfunction()

    mws_add_unit_test(
        NAME audio_codec
        TARGET test_audio_codec
        SOURCES tests/test_audio_codec.c src/audio_codec.c
        LIBS m
    )
    mws_add_unit_test(
        NAME resource_limits
        TARGET test_resource_limits
        SOURCES tests/test_resource_limits.c src/resource_limits.c
    )
    mws_add_unit_test(
        NAME bounded_stream
        TARGET test_bounded_stream
        SOURCES tests/test_bounded_stream.c src/bounded_stream.c
        LIBS PkgConfig::FREESWITCH
    )
    mws_add_unit_test(
        NAME captured_audio_resampler
        TARGET test_captured_audio_resampler
        SOURCES
            tests/test_captured_audio_resampler.c
            src/captured_audio_resampler.c
            src/captured_audio_buffer.c
        LIBS PkgConfig::FREESWITCH Threads::Threads
    )
    mws_add_unit_test(
        NAME captured_audio_buffer
        TARGET test_captured_audio_buffer
        SOURCES tests/test_captured_audio_buffer.c src/captured_audio_buffer.c
        LIBS PkgConfig::FREESWITCH Threads::Threads
    )
    mws_add_unit_test(
        NAME freeswitch_command
        TARGET test_freeswitch_command
        SOURCES tests/test_freeswitch_command.c src/freeswitch_command.c
    )
    mws_add_unit_test(
        NAME playback_rate_controller
        TARGET test_playback_rate_controller
        SOURCES tests/test_playback_rate_controller.c src/playback_rate_controller.c
    )
    mws_add_unit_test(
        NAME playback_audio_resampler
        TARGET test_playback_audio_resampler
        SOURCES
            tests/test_playback_audio_resampler.c
            src/playback_audio_resampler.c
            src/playback_rate_controller.c
            src/source_audio_buffer.c
        LIBS PkgConfig::FREESWITCH PkgConfig::SPEEXDSP
    )
    mws_add_unit_test(
        NAME playback_timing
        TARGET test_playback_timing
        SOURCES tests/test_playback_timing.c src/playback_rate_controller.c
    )
    mws_add_unit_test(
        NAME playback_timing_diagnostics
        TARGET test_playback_timing_diagnostics
        SOURCES tests/test_playback_timing_diagnostics.c src/playback_timing.c
        LIBS Threads::Threads
    )
    mws_add_unit_test(
        NAME source_audio_buffer
        TARGET test_source_audio_buffer
        SOURCES tests/test_source_audio_buffer.c src/source_audio_buffer.c
    )
    mws_add_unit_test(
        NAME playback_audio_buffer
        TARGET test_playback_audio_buffer
        SOURCES tests/test_playback_audio_buffer.c src/playback_audio_buffer.c
        LIBS Threads::Threads m
    )
    mws_add_unit_test(
        NAME playback_marks
        TARGET test_playback_marks
        SOURCES tests/test_playback_marks.c src/playback_marks.c
    )
    mws_add_unit_test(
        NAME websocket_audio_input
        TARGET test_websocket_audio_input
        SOURCES
            tests/test_websocket_audio_input.c
            src/websocket_audio_input.c
            src/audio_codec.c
            src/source_audio_buffer.c
        LIBS PkgConfig::FREESWITCH
    )
    mws_add_unit_test(
        NAME websocket_protocol
        TARGET test_websocket_protocol
        SOURCES tests/test_websocket_protocol.c src/websocket_protocol.c
    )
    mws_add_unit_test(
        NAME http_headers
        TARGET test_http_headers
        SOURCES tests/test_http_headers.c src/http_headers.c
    )
    mws_add_unit_test(
        NAME transport_timers
        TARGET test_transport_timers
        SOURCES tests/test_transport_timers.c src/transport_timers.c
        LIBS PkgConfig::LIBCURL Threads::Threads
    )
    mws_add_unit_test(
        NAME stream_overrides
        TARGET test_stream_overrides
        SOURCES tests/test_stream_overrides.c src/stream_overrides.c
        LIBS PkgConfig::LIBCURL
    )
endif()

# FreeSWITCH modules use mod_name.so on both Linux and macOS.
set_target_properties(mod_websocket_stream PROPERTIES
    PREFIX ""
    OUTPUT_NAME "mod_websocket_stream"
)

if(NOT FREESWITCH_MODULE_DIR)
    message(FATAL_ERROR "The freeswitch pkg-config file has no modulesdir variable")
endif()

install(TARGETS mod_websocket_stream
    LIBRARY DESTINATION "${FREESWITCH_MODULE_DIR}"
)
if(MWS_INSTALL_CONFIG)
    if(NOT FREESWITCH_CONF_DIR)
        message(FATAL_ERROR "The freeswitch pkg-config file has no confdir variable")
    endif()
    install(CODE "
        set(_mws_conf_dir \"${FREESWITCH_CONF_DIR}/autoload_configs\")
        set(_mws_dest_file \"\$ENV{DESTDIR}\${_mws_conf_dir}/websocket_stream.conf.xml\")
        if(EXISTS \"\${_mws_dest_file}\")
            message(STATUS \"Preserving existing configuration: \${_mws_dest_file}\")
        else()
            file(INSTALL
                DESTINATION \"\${_mws_conf_dir}\"
                TYPE FILE
                FILES \"${CMAKE_CURRENT_SOURCE_DIR}/conf/autoload_configs/websocket_stream.conf.xml\"
            )
        endif()
    ")
endif()
message(STATUS "FreeSWITCH version: ${FREESWITCH_VERSION}")
message(STATUS "FreeSWITCH module directory: ${FREESWITCH_MODULE_DIR}")
message(STATUS "libcurl version: ${LIBCURL_VERSION}")
message(STATUS "SpeexDSP version: ${SPEEXDSP_VERSION}")
message(STATUS "Module build ID: ${MWS_BUILD_ID}")
