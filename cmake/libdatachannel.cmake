# libdatachannel (MPL-2.0) for the phone's direct connection and live video (docs/phone-protocol.md sections 8 and 9),
# built static for Melange.exe, with its libjuice (MPL-2.0), usrsctp (BSD-3-Clause), libsrtp (BSD-3-Clause), plog (MIT)
# and Mbed TLS (Apache-2.0).
# Included only with -DMELANGE_PHONE_DIRECT=ON: nothing is downloaded or linked otherwise. Notices: THIRD_PARTY.md.
include(FetchContent)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)   # the static CRT of the top level, in projects with an older minimum
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)   # their option() calls keep the values set here
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# Mbed TLS 3.6 LTS (the release archive: it carries its generated sources). libdatachannel needs DTLS-SRTP declared
# even without media, which the default configuration leaves out.
FetchContent_Declare(mbedtls
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
    URL_HASH SHA256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR not-a-cmake-project)
FetchContent_MakeAvailable(mbedtls)
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/generated/melange_mbedtls_config.h CONTENT "#define MBEDTLS_SSL_DTLS_SRTP\n")
set(MBEDTLS_USER_CONFIG_FILE ${CMAKE_BINARY_DIR}/generated/melange_mbedtls_config.h CACHE FILEPATH "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
add_subdirectory(${mbedtls_SOURCE_DIR} ${mbedtls_BINARY_DIR} EXCLUDE_FROM_ALL)
# So libdatachannel does not look for an installed one. Imported, not an alias: its install(EXPORT) rules, which are never
# run here, would otherwise want Mbed TLS in an export set.
# All three of the finder's names: libsrtp's find_package re-points MbedTLS::MbedTLS at the other two.
foreach(name MbedTLS MbedCrypto MbedX509)
    add_library(MbedTLS::${name} INTERFACE IMPORTED GLOBAL)
endforeach()
target_link_libraries(MbedTLS::MbedTLS INTERFACE mbedtls mbedx509 mbedcrypto)
target_link_libraries(MbedTLS::MbedCrypto INTERFACE mbedtls mbedx509 mbedcrypto)
target_link_libraries(MbedTLS::MbedX509 INTERFACE mbedx509 mbedcrypto)

# libdatachannel v0.24.9 and the four of its submodules this build needs, at the commits it names, as source
# archives checked by SHA-256. libsrtp alone is newer than the one it names: 2.8.3 has length checks that 2.8.0 lacks.
function(melange_direct_source name repo commit sha)
    FetchContent_Declare(${name}
        URL https://github.com/${repo}/archive/${commit}.tar.gz
        URL_HASH SHA256=${sha}
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR not-a-cmake-project
        ${ARGN})
    FetchContent_MakeAvailable(${name})
    set(${name}_SOURCE_DIR ${${name}_SOURCE_DIR} PARENT_SCOPE)
    set(${name}_BINARY_DIR ${${name}_BINARY_DIR} PARENT_SCOPE)
endfunction()
melange_direct_source(libdatachannel paullouisageneau/libdatachannel bdd115e4f8f303591cb8d1932efed4375036a112
    0d3e3558aeaff055ce1d5082caf991c6636650da78a4d6dac81802fe0a8bbb15)
# Each into its place under libdatachannel's deps/.
melange_direct_source(libjuice paullouisageneau/libjuice 9924b454794e00237192c799b7d07d9c7b00af2e
    fae77ffe265e7d0634d70b19fe4d1b19de7268a2f89b48691a49768095f00338 SOURCE_DIR ${libdatachannel_SOURCE_DIR}/deps/libjuice)
melange_direct_source(usrsctp_src paullouisageneau/usrsctp 6a768c4618ca2442cfda21064075f84ff94c1863
    ffa7076ee8b93d10a7048af9a45be38bf45f3b05cecfa4334c087120898be1ed SOURCE_DIR ${libdatachannel_SOURCE_DIR}/deps/usrsctp)
melange_direct_source(plog SergiusTheBest/plog 94899e0b926ac1b0f4750bfbd495167b4a6ae9ef
    92a08bce559b5f28aa88d3fd9071567414b9f43a83fe2a05a6dd14f1da536072 SOURCE_DIR ${libdatachannel_SOURCE_DIR}/deps/plog)
melange_direct_source(libsrtp_src cisco/libsrtp 64e5ecf17f546428a3ecd23851489a959a8ba0dd
    435db275965f7034da941ea633425df0f20b405d36be675e649ae7263b43e0ac SOURCE_DIR ${libdatachannel_SOURCE_DIR}/deps/libsrtp)
# libsrtp looks for an installed Mbed TLS (libdatachannel's finder): it is given the one built here.
set(MbedTLS_INCLUDE_DIR ${mbedtls_SOURCE_DIR}/include CACHE PATH "" FORCE)
foreach(name MbedTLS MbedCrypto MbedX509)
    set(${name}_LIBRARY MbedTLS::${name} CACHE STRING "" FORCE)
endforeach()
set(LIBSRTP_TEST_APPS OFF CACHE BOOL "" FORCE)
set(ENABLE_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)

set(USE_MBEDTLS ON CACHE BOOL "" FORCE)
set(NO_MEDIA OFF CACHE BOOL "" FORCE)
set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
add_subdirectory(${libdatachannel_SOURCE_DIR} ${libdatachannel_BINARY_DIR} EXCLUDE_FROM_ALL)
