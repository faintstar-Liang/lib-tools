cmake_minimum_required(VERSION 3.16)

project(libtools
    VERSION 0.1.0
    DESCRIPTION "Small C daemon toolbox for embedded Linux"
    LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

option(LT_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(LT_BUILD_EXAMPLES "Build libtools examples" ON)
option(MUSICROOMD_ENABLE_SQLITE "Enable optional SQLite backend for musicroomd" OFF)
option(NETPROBE_ENABLE_OPENSSL "Enable optional OpenSSL-backed TLS probes for netprobe" OFF)

set(LT_PUBLIC_HEADERS
    include/tools/addr.h
    include/tools/base64.h
    include/tools/buf.h
    include/tools/cache.h
    include/tools/config.h
    include/tools/compat.h
    include/tools/connect.h
    include/tools/crc.h
    include/tools/daemon.h
    include/tools/domain.h
    include/tools/dns.h
    include/tools/error.h
    include/tools/export.h
    include/tools/file.h
    include/tools/filter.h
    include/tools/flow.h
    include/tools/gsm7.h
    include/tools/hash.h
    include/tools/hex.h
    include/tools/host.h
    include/tools/http.h
    include/tools/http_client.h
    include/tools/icmp.h
    include/tools/json.h
    include/tools/log.h
    include/tools/loop.h
    include/tools/net.h
    include/tools/nflog.h
    include/tools/nft.h
    include/tools/options.h
    include/tools/packet.h
    include/tools/path.h
    include/tools/proc.h
    include/tools/prng.h
    include/tools/probe.h
    include/tools/proto.h
    include/tools/pubsub.h
    include/tools/random.h
    include/tools/rate.h
    include/tools/ring.h
    include/tools/sample.h
    include/tools/metrics.h
    include/tools/serial.h
    include/tools/sms.h
    include/tools/sse.h
    include/tools/tcp.h
    include/tools/telnet.h
    include/tools/tick.h
    include/tools/time.h
    include/tools/tls.h
    include/tools/tools.h
    include/tools/trace.h
    include/tools/tty.h
    include/tools/utf.h
    include/tools/ws.h)

set(LT_SOURCES
    src/addr.c
    src/base64.c
    src/buf.c
    src/cache.c
    src/config.c
    src/connect.c
    src/crc.c
    src/daemon.c
    src/domain.c
    src/dns.c
    src/error.c
    src/file.c
    src/filter.c
    src/flow.c
    src/gsm7.c
    src/hash.c
    src/hex.c
    src/host.c
    src/http.c
    src/http_client.c
    src/icmp.c
    src/json.c
    src/log.c
    src/loop.c
    src/net.c
    src/nflog.c
    src/nft.c
    src/options.c
    src/packet.c
    src/path.c
    src/proc.c
    src/prng.c
    src/probe.c
    src/proto.c
    src/pubsub.c
    src/random.c
    src/rate.c
    src/ring.c
    src/sample.c
    src/metrics.c
    src/serial.c
    src/sms.c
    src/sse.c
    src/tcp.c
    src/telnet.c
    src/tick.c
    src/time.c
    src/tls.c
    src/trace.c
    src/tty.c
    src/utf.c
    src/ws.c)

# Platform note: host/net/proc/nflog/nft read Linux /proc, /sys, netlink and
# spawn the `nft` binary. Off Linux they are replaced by a stubs translation
# unit that returns -ENOTSUP so daemon apps still build and run with their
# kernel-collector views reporting "unavailable". packet.c keeps its pure
# protocol classifiers cross-platform and only stubs the AF_PACKET sampler.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(REMOVE_ITEM LT_SOURCES
        src/host.c
        src/net.c
        src/proc.c
        src/nflog.c
        src/nft.c)
    list(APPEND LT_SOURCES src/lt_linux_only_stubs.c)
endif()

add_library(tools_objects OBJECT ${LT_SOURCES} ${LT_PUBLIC_HEADERS})
target_compile_features(tools_objects PRIVATE c_std_99)
target_compile_definitions(tools_objects PRIVATE _GNU_SOURCE LT_BUILDING_LIBRARY)
target_include_directories(tools_objects
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(tools_objects
    PRIVATE
        -Wall
        -Wextra
        -Werror
        -fvisibility=hidden)
set_target_properties(tools_objects PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(tools_objects PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(tools_objects PRIVATE -fsanitize=address,undefined)
endif()

if(NETPROBE_ENABLE_OPENSSL)
    find_package(OpenSSL REQUIRED)
    target_compile_definitions(tools_objects PRIVATE NETPROBE_ENABLE_OPENSSL)
    target_link_libraries(tools_objects PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

add_library(tools_static STATIC $<TARGET_OBJECTS:tools_objects>)
add_library(tools_shared SHARED $<TARGET_OBJECTS:tools_objects>)

add_library(libtools::static ALIAS tools_static)
add_library(libtools::shared ALIAS tools_shared)

foreach(target tools_static tools_shared)
    target_include_directories(${target}
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_compile_features(${target} PUBLIC c_std_99)
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME tools
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
endforeach()

set_target_properties(tools_static PROPERTIES EXPORT_NAME static)
set_target_properties(tools_shared PROPERTIES
    EXPORT_NAME shared
    VERSION ${PROJECT_VERSION}
    SOVERSION 0)

if(LT_ENABLE_ASAN)
    target_link_options(tools_static PUBLIC -fsanitize=address,undefined)
    target_link_options(tools_shared PUBLIC -fsanitize=address,undefined)
endif()

if(NETPROBE_ENABLE_OPENSSL)
    target_link_libraries(tools_static PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    target_link_libraries(tools_shared PUBLIC OpenSSL::SSL OpenSSL::Crypto)
endif()

if(LT_BUILD_EXAMPLES)
    add_executable(minid examples/minid.c)
    target_link_libraries(minid PRIVATE tools_static)
    target_compile_options(minid PRIVATE -Wall -Wextra -Werror)
endif()

add_library(musicroomd_core STATIC
    apps/musicroomd/src/mr_core.c
    apps/musicroomd/src/mr_core.h)
target_include_directories(musicroomd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/musicroomd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(musicroomd_core PUBLIC tools_static)
target_compile_features(musicroomd_core PUBLIC c_std_99)
target_compile_definitions(musicroomd_core PRIVATE _GNU_SOURCE)
target_compile_options(musicroomd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(musicroomd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(musicroomd apps/musicroomd/src/musicroomd.c)
target_link_libraries(musicroomd PRIVATE musicroomd_core tools_static)
target_compile_definitions(musicroomd
    PRIVATE
        _GNU_SOURCE
        MR_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/musicroomd/web")
target_compile_options(musicroomd PRIVATE -Wall -Wextra -Werror)
set_target_properties(musicroomd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(MUSICROOMD_ENABLE_SQLITE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
    target_compile_definitions(musicroomd_core PUBLIC MUSICROOMD_ENABLE_SQLITE=1)
    target_link_libraries(musicroomd_core PUBLIC PkgConfig::SQLITE3)
endif()

if(LT_ENABLE_ASAN)
    target_compile_options(musicroomd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(musicroomd PRIVATE -fsanitize=address,undefined)
endif()

add_library(serialtool_core STATIC
    apps/serialtool/src/serial_core.c
    apps/serialtool/src/serial_core.h)
target_include_directories(serialtool_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/serialtool/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(serialtool_core PUBLIC tools_static)
target_compile_features(serialtool_core PUBLIC c_std_99)
target_compile_definitions(serialtool_core PRIVATE _GNU_SOURCE)
target_compile_options(serialtool_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(serialtool_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(serialtool apps/serialtool/src/serialtool.c)
target_link_libraries(serialtool PRIVATE serialtool_core tools_static)
target_compile_definitions(serialtool
    PRIVATE
        _GNU_SOURCE
        ST_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/serialtool/web")
target_compile_options(serialtool PRIVATE -Wall -Wextra -Werror)
set_target_properties(serialtool PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(serialtool_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(serialtool PRIVATE -fsanitize=address,undefined)
endif()

add_library(filexfer_core STATIC
    apps/filexfer/src/fx_core.c
    apps/filexfer/src/fx_core.h)
target_include_directories(filexfer_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/filexfer/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(filexfer_core PUBLIC tools_static)
target_compile_features(filexfer_core PUBLIC c_std_99)
target_compile_definitions(filexfer_core PRIVATE _GNU_SOURCE)
target_compile_options(filexfer_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(filexfer_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(filexfer apps/filexfer/src/filexfer.c)
target_link_libraries(filexfer PRIVATE filexfer_core tools_static)
target_compile_definitions(filexfer
    PRIVATE
        _GNU_SOURCE
        FX_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/filexfer/web")
target_compile_options(filexfer PRIVATE -Wall -Wextra -Werror)
set_target_properties(filexfer PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(filexfer_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(filexfer PRIVATE -fsanitize=address,undefined)
endif()

add_library(cligw_core STATIC
    apps/cligw/src/cg_core.c
    apps/cligw/src/cg_core.h)
target_include_directories(cligw_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/cligw/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(cligw_core PUBLIC tools_static)
target_compile_features(cligw_core PUBLIC c_std_99)
target_compile_definitions(cligw_core PRIVATE _GNU_SOURCE)
target_compile_options(cligw_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(cligw_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(cligw apps/cligw/src/cligw.c)
target_link_libraries(cligw PRIVATE cligw_core tools_static)
target_compile_definitions(cligw
    PRIVATE
        _GNU_SOURCE
        CG_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/cligw/web")
target_compile_options(cligw PRIVATE -Wall -Wextra -Werror)
set_target_properties(cligw PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(cligw_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(cligw PRIVATE -fsanitize=address,undefined)
endif()

add_library(dotsroomd_core STATIC
    apps/dotsroomd/src/dg_core.c
    apps/dotsroomd/src/dg_core.h)
target_include_directories(dotsroomd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/dotsroomd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(dotsroomd_core PUBLIC tools_static)
target_compile_features(dotsroomd_core PUBLIC c_std_99)
target_compile_definitions(dotsroomd_core PRIVATE _GNU_SOURCE)
target_compile_options(dotsroomd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(dotsroomd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(dotsroomd apps/dotsroomd/src/dotsroomd.c)
target_link_libraries(dotsroomd PRIVATE dotsroomd_core tools_static)
target_compile_definitions(dotsroomd
    PRIVATE
        _GNU_SOURCE
        DG_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/dotsroomd/web")
target_compile_options(dotsroomd PRIVATE -Wall -Wextra -Werror)
set_target_properties(dotsroomd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(dotsroomd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(dotsroomd PRIVATE -fsanitize=address,undefined)
endif()

add_library(trailroomd_core STATIC
    apps/trailroomd/src/tr_core.c
    apps/trailroomd/src/tr_core.h)
target_include_directories(trailroomd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/trailroomd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trailroomd_core PUBLIC tools_static m)
target_compile_features(trailroomd_core PUBLIC c_std_99)
target_compile_definitions(trailroomd_core PRIVATE _GNU_SOURCE)
target_compile_options(trailroomd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(trailroomd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(trailroomd apps/trailroomd/src/trailroomd.c)
target_link_libraries(trailroomd PRIVATE trailroomd_core tools_static)
target_compile_definitions(trailroomd
    PRIVATE
        _GNU_SOURCE
        TR_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/trailroomd/web")
target_compile_options(trailroomd PRIVATE -Wall -Wextra -Werror)
set_target_properties(trailroomd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(trailroomd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(trailroomd PRIVATE -fsanitize=address,undefined)
endif()

add_library(dashroomd_core STATIC
    apps/dashroomd/src/dr_core.c
    apps/dashroomd/src/dr_core.h)
target_include_directories(dashroomd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/dashroomd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(dashroomd_core PUBLIC tools_static m)
target_compile_features(dashroomd_core PUBLIC c_std_99)
target_compile_definitions(dashroomd_core PRIVATE _GNU_SOURCE)
target_compile_options(dashroomd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(dashroomd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(dashroomd apps/dashroomd/src/dashroomd.c)
target_link_libraries(dashroomd PRIVATE dashroomd_core tools_static)
target_compile_definitions(dashroomd
    PRIVATE
        _GNU_SOURCE
        DR_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/dashroomd/web")
target_compile_options(dashroomd PRIVATE -Wall -Wextra -Werror)
set_target_properties(dashroomd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(dashroomd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(dashroomd PRIVATE -fsanitize=address,undefined)
endif()

add_library(netdashd_core STATIC
    apps/netdashd/src/nd_core.c
    apps/netdashd/src/nd_core.h)
target_include_directories(netdashd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/netdashd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(netdashd_core PUBLIC tools_static)
target_compile_features(netdashd_core PUBLIC c_std_99)
target_compile_definitions(netdashd_core PRIVATE _GNU_SOURCE)
target_compile_options(netdashd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(netdashd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(netdashd apps/netdashd/src/netdashd.c)
target_link_libraries(netdashd PRIVATE netdashd_core tools_static)
target_compile_definitions(netdashd
    PRIVATE
        _GNU_SOURCE
        ND_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/netdashd/web")
target_compile_options(netdashd PRIVATE -Wall -Wextra -Werror)
set_target_properties(netdashd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(netdashd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(netdashd PRIVATE -fsanitize=address,undefined)
endif()

add_library(netprobe_core STATIC
    apps/netprobe/src/np_core.c
    apps/netprobe/src/np_core.h)
target_include_directories(netprobe_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/netprobe/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(netprobe_core PUBLIC tools_static m)
target_compile_features(netprobe_core PUBLIC c_std_99)
target_compile_definitions(netprobe_core PRIVATE _GNU_SOURCE)
if(NETPROBE_ENABLE_OPENSSL)
    target_compile_definitions(netprobe_core PRIVATE NETPROBE_ENABLE_OPENSSL)
endif()
target_compile_options(netprobe_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(netprobe_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(netprobe apps/netprobe/src/netprobe.c)
target_link_libraries(netprobe PRIVATE netprobe_core tools_static)
target_compile_definitions(netprobe
    PRIVATE
        _GNU_SOURCE
        NP_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/netprobe/web")
target_compile_options(netprobe PRIVATE -Wall -Wextra -Werror)
set_target_properties(netprobe PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(netprobe_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(netprobe PRIVATE -fsanitize=address,undefined)
endif()

add_library(netaudit_core STATIC
    apps/netaudit/src/na_core.c
    apps/netaudit/src/na_core.h)
target_include_directories(netaudit_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/netaudit/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(netaudit_core PUBLIC tools_static)
target_compile_features(netaudit_core PUBLIC c_std_99)
target_compile_definitions(netaudit_core PRIVATE _GNU_SOURCE)
target_compile_options(netaudit_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(netaudit_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(netaudit apps/netaudit/src/netaudit.c)
target_link_libraries(netaudit PRIVATE netaudit_core tools_static)
target_compile_definitions(netaudit
    PRIVATE
        _GNU_SOURCE
        NA_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/netaudit/web")
target_compile_options(netaudit PRIVATE -Wall -Wextra -Werror)
set_target_properties(netaudit PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(netaudit_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(netaudit PRIVATE -fsanitize=address,undefined)
endif()

add_library(adfilterd_core STATIC
    apps/adfilterd/src/af_core.c
    apps/adfilterd/src/af_core.h)
target_include_directories(adfilterd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/adfilterd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(adfilterd_core PUBLIC tools_static)
target_compile_features(adfilterd_core PUBLIC c_std_99)
target_compile_definitions(adfilterd_core PRIVATE _GNU_SOURCE)
target_compile_options(adfilterd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(adfilterd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(adfilterd apps/adfilterd/src/adfilterd.c)
target_link_libraries(adfilterd PRIVATE adfilterd_core tools_static)
target_compile_definitions(adfilterd
    PRIVATE
        _GNU_SOURCE
        AF_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/adfilterd/web")
target_compile_options(adfilterd PRIVATE -Wall -Wextra -Werror)
set_target_properties(adfilterd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(adfilterd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(adfilterd PRIVATE -fsanitize=address,undefined)
endif()

add_library(smscodec_core STATIC
    apps/smscodec/src/sc_core.c
    apps/smscodec/src/sc_core.h)
target_include_directories(smscodec_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/smscodec/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(smscodec_core PUBLIC tools_static)
target_compile_features(smscodec_core PUBLIC c_std_99)
target_compile_definitions(smscodec_core PRIVATE _GNU_SOURCE)
target_compile_options(smscodec_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(smscodec_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(smscodec apps/smscodec/src/smscodec.c)
target_link_libraries(smscodec PRIVATE smscodec_core tools_static)
target_compile_definitions(smscodec
    PRIVATE
        _GNU_SOURCE
        SC_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/smscodec/web")
target_compile_options(smscodec PRIVATE -Wall -Wextra -Werror)
set_target_properties(smscodec PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(smscodec_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(smscodec PRIVATE -fsanitize=address,undefined)
endif()

add_library(sysdashd_core STATIC
    apps/sysdashd/src/sd_core.c
    apps/sysdashd/src/sd_core.h)
target_include_directories(sysdashd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/sysdashd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(sysdashd_core PUBLIC tools_static)
target_compile_features(sysdashd_core PUBLIC c_std_99)
target_compile_definitions(sysdashd_core PRIVATE _GNU_SOURCE)
target_compile_options(sysdashd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(sysdashd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(sysdashd apps/sysdashd/src/sysdashd.c)
target_link_libraries(sysdashd PRIVATE sysdashd_core tools_static)
target_compile_definitions(sysdashd
    PRIVATE
        _GNU_SOURCE
        SD_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/sysdashd/web")
target_compile_options(sysdashd PRIVATE -Wall -Wextra -Werror)
set_target_properties(sysdashd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(sysdashd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(sysdashd PRIVATE -fsanitize=address,undefined)
endif()

add_library(ntfyd_core STATIC
    apps/ntfyd/src/nf_core.c
    apps/ntfyd/src/nf_core.h)
target_include_directories(ntfyd_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/ntfyd/src
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ntfyd_core PUBLIC tools_static)
target_compile_features(ntfyd_core PUBLIC c_std_99)
target_compile_definitions(ntfyd_core PRIVATE _GNU_SOURCE)
target_compile_options(ntfyd_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(ntfyd_core PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

add_executable(ntfyd apps/ntfyd/src/ntfyd.c)
target_link_libraries(ntfyd PRIVATE ntfyd_core tools_static)
target_compile_definitions(ntfyd
    PRIVATE
        _GNU_SOURCE
        NF_WEB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/apps/ntfyd/web")
target_compile_options(ntfyd PRIVATE -Wall -Wextra -Werror)
set_target_properties(ntfyd PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(LT_ENABLE_ASAN)
    target_compile_options(ntfyd_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(ntfyd PRIVATE -fsanitize=address,undefined)
endif()

if(BUILD_TESTING)
    function(lt_add_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE tools_static)
        target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
        if(NETPROBE_ENABLE_OPENSSL)
            target_compile_definitions(${name} PRIVATE NETPROBE_ENABLE_OPENSSL)
        endif()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE "77")
        if(LT_ENABLE_ASAN)
            set_tests_properties(${name} PROPERTIES
                ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1"
                SKIP_RETURN_CODE "77")
        endif()
    endfunction()

    lt_add_test(test_error tests/test_error.c)
    lt_add_test(test_log tests/test_log.c)
    lt_add_test(test_config tests/test_config.c)
    lt_add_test(test_options tests/test_options.c)
    lt_add_test(test_daemon tests/test_daemon.c)
    lt_add_test(test_loop tests/test_loop.c)
    lt_add_test(test_buf tests/test_buf.c)
    lt_add_test(test_path tests/test_path.c)
    lt_add_test(test_json tests/test_json.c)
    lt_add_test(test_http tests/test_http.c)
    lt_add_test(test_ws tests/test_ws.c)
    lt_add_test(test_tcp tests/test_tcp.c)
    lt_add_test(test_hex tests/test_hex.c)
    lt_add_test(test_base64 tests/test_base64.c)
    lt_add_test(test_crc tests/test_crc.c)
    lt_add_test(test_time tests/test_time.c)
    lt_add_test(test_tty tests/test_tty.c)
    lt_add_test(test_serial tests/test_serial.c)
    lt_add_test(test_hash tests/test_hash.c)
    lt_add_test(test_file tests/test_file.c)
    lt_add_test(test_sample tests/test_sample.c)
    lt_add_test(test_packet tests/test_packet.c)
    lt_add_test(test_net tests/test_net.c)
    lt_add_test(test_host tests/test_host.c)
    lt_add_test(test_proc tests/test_proc.c)
    lt_add_test(test_metrics tests/test_metrics.c)
    lt_add_test(test_random tests/test_random.c)
    lt_add_test(test_prng tests/test_prng.c)
    lt_add_test(test_rate tests/test_rate.c)
    lt_add_test(test_tick tests/test_tick.c)
    lt_add_test(test_ring tests/test_ring.c)
    lt_add_test(test_telnet tests/test_telnet.c)
    lt_add_test(test_addr tests/test_addr.c)
    lt_add_test(test_domain tests/test_domain.c)
    lt_add_test(test_filter tests/test_filter.c)
    lt_add_test(test_cache tests/test_cache.c)
    lt_add_test(test_gsm7 tests/test_gsm7.c)
    lt_add_test(test_utf tests/test_utf.c)
    lt_add_test(test_sms tests/test_sms.c)
    lt_add_test(test_sse tests/test_sse.c)
    lt_add_test(test_dns tests/test_dns.c)
    lt_add_test(test_icmp tests/test_icmp.c)
    lt_add_test(test_connect tests/test_connect.c)
    lt_add_test(test_http_client tests/test_http_client.c)
    lt_add_test(test_tls tests/test_tls.c)
    lt_add_test(test_probe tests/test_probe.c)
    lt_add_test(test_flow tests/test_flow.c)
    lt_add_test(test_proto tests/test_proto.c)
    lt_add_test(test_pubsub tests/test_pubsub.c)
    lt_add_test(test_nflog tests/test_nflog.c)
    lt_add_test(test_nft tests/test_nft.c)

    add_executable(test_musicroomd_core tests/test_musicroomd_core.c)
    target_link_libraries(test_musicroomd_core PRIVATE musicroomd_core tools_static)
    target_compile_definitions(test_musicroomd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_musicroomd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_musicroomd_core COMMAND test_musicroomd_core)
    set_tests_properties(test_musicroomd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_musicroomd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_musicroomd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_serialtool_core tests/test_serialtool_core.c)
    target_link_libraries(test_serialtool_core PRIVATE serialtool_core tools_static)
    target_compile_definitions(test_serialtool_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_serialtool_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_serialtool_core COMMAND test_serialtool_core)
    set_tests_properties(test_serialtool_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_serialtool_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_serialtool_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_filexfer_core tests/test_filexfer_core.c)
    target_link_libraries(test_filexfer_core PRIVATE filexfer_core tools_static)
    target_compile_definitions(test_filexfer_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_filexfer_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_filexfer_core COMMAND test_filexfer_core)
    set_tests_properties(test_filexfer_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_filexfer_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_filexfer_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_cligw_core tests/test_cligw_core.c)
    target_link_libraries(test_cligw_core PRIVATE cligw_core tools_static)
    target_compile_definitions(test_cligw_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_cligw_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_cligw_core COMMAND test_cligw_core)
    set_tests_properties(test_cligw_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_cligw_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_cligw_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_dotsroomd_core tests/test_dotsroomd_core.c)
    target_link_libraries(test_dotsroomd_core PRIVATE dotsroomd_core tools_static)
    target_compile_definitions(test_dotsroomd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_dotsroomd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_dotsroomd_core COMMAND test_dotsroomd_core)
    set_tests_properties(test_dotsroomd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_dotsroomd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_dotsroomd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_trailroomd_core tests/test_trailroomd_core.c)
    target_link_libraries(test_trailroomd_core PRIVATE trailroomd_core tools_static)
    target_compile_definitions(test_trailroomd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_trailroomd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_trailroomd_core COMMAND test_trailroomd_core)
    set_tests_properties(test_trailroomd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_trailroomd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_trailroomd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_dashroomd_core tests/test_dashroomd_core.c)
    target_link_libraries(test_dashroomd_core PRIVATE dashroomd_core tools_static)
    target_compile_definitions(test_dashroomd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_dashroomd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_dashroomd_core COMMAND test_dashroomd_core)
    set_tests_properties(test_dashroomd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_dashroomd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_dashroomd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_netdashd_core tests/test_netdashd_core.c)
    target_link_libraries(test_netdashd_core PRIVATE netdashd_core tools_static)
    target_compile_definitions(test_netdashd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_netdashd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_netdashd_core COMMAND test_netdashd_core)
    set_tests_properties(test_netdashd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_netdashd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_netdashd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_netprobe_core tests/test_netprobe_core.c)
    target_link_libraries(test_netprobe_core PRIVATE netprobe_core tools_static)
    target_compile_definitions(test_netprobe_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_netprobe_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_netprobe_core COMMAND test_netprobe_core)
    set_tests_properties(test_netprobe_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_netprobe_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_netprobe_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_netaudit_core tests/test_netaudit_core.c)
    target_link_libraries(test_netaudit_core PRIVATE netaudit_core tools_static)
    target_compile_definitions(test_netaudit_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_netaudit_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_netaudit_core COMMAND test_netaudit_core)
    set_tests_properties(test_netaudit_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_netaudit_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_netaudit_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_adfilterd_core tests/test_adfilterd_core.c)
    target_link_libraries(test_adfilterd_core PRIVATE adfilterd_core tools_static)
    target_compile_definitions(test_adfilterd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_adfilterd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_adfilterd_core COMMAND test_adfilterd_core)
    set_tests_properties(test_adfilterd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_adfilterd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_adfilterd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_smscodec_core tests/test_smscodec_core.c)
    target_link_libraries(test_smscodec_core PRIVATE smscodec_core tools_static)
    target_compile_definitions(test_smscodec_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_smscodec_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_smscodec_core COMMAND test_smscodec_core)
    set_tests_properties(test_smscodec_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_smscodec_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_smscodec_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_sysdashd_core tests/test_sysdashd_core.c)
    target_link_libraries(test_sysdashd_core PRIVATE sysdashd_core tools_static)
    target_compile_definitions(test_sysdashd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_sysdashd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_sysdashd_core COMMAND test_sysdashd_core)
    set_tests_properties(test_sysdashd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_sysdashd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_sysdashd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()

    add_executable(test_ntfyd_core tests/test_ntfyd_core.c)
    target_link_libraries(test_ntfyd_core PRIVATE ntfyd_core tools_static)
    target_compile_definitions(test_ntfyd_core PRIVATE _GNU_SOURCE)
    target_compile_options(test_ntfyd_core PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_ntfyd_core COMMAND test_ntfyd_core)
    set_tests_properties(test_ntfyd_core PROPERTIES SKIP_RETURN_CODE "77")
    if(LT_ENABLE_ASAN)
        target_link_options(test_ntfyd_core PRIVATE -fsanitize=address,undefined)
        set_tests_properties(test_ntfyd_core PROPERTIES
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1")
    endif()
endif()

configure_package_config_file(
    cmake/libtoolsConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/libtoolsConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libtools)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/libtoolsConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

file(RELATIVE_PATH LT_PC_PREFIX_FROM_PCFILEDIR
    "${CMAKE_INSTALL_FULL_LIBDIR}/pkgconfig"
    "${CMAKE_INSTALL_PREFIX}")
if(LT_PC_PREFIX_FROM_PCFILEDIR STREQUAL "")
    set(LT_PC_PREFIX_FROM_PCFILEDIR ".")
endif()
if(NETPROBE_ENABLE_OPENSSL)
    set(LT_PC_PRIVATE_LIBS "-lssl -lcrypto")
else()
    set(LT_PC_PRIVATE_LIBS "")
endif()

configure_file(
    cmake/libtools.pc.in
    ${CMAKE_CURRENT_BINARY_DIR}/libtools.pc
    @ONLY)

install(TARGETS tools_static tools_shared
    EXPORT libtoolsTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

install(TARGETS musicroomd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/musicroomd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/musicroomd/web)
install(TARGETS serialtool RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/serialtool/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/serialtool/web)
install(TARGETS filexfer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/filexfer/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/filexfer/web)
install(TARGETS cligw RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/cligw/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/cligw/web)
install(TARGETS dotsroomd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/dotsroomd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/dotsroomd/web)
install(TARGETS trailroomd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/trailroomd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/trailroomd/web)
install(TARGETS dashroomd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/dashroomd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/dashroomd/web)
install(TARGETS netdashd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/netdashd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/netdashd/web)
install(TARGETS netprobe RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/netprobe/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/netprobe/web)
install(TARGETS netaudit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/netaudit/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/netaudit/web)
install(TARGETS adfilterd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/adfilterd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/adfilterd/web)
install(TARGETS smscodec RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/smscodec/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/smscodec/web)
install(TARGETS sysdashd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/sysdashd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/sysdashd/web)
install(TARGETS ntfyd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY apps/ntfyd/web/ DESTINATION ${CMAKE_INSTALL_DATADIR}/ntfyd/web)

install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(EXPORT libtoolsTargets
    FILE libtoolsTargets.cmake
    NAMESPACE libtools::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libtools)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/libtoolsConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/libtoolsConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libtools)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/libtools.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
