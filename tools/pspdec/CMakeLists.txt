# Local-only decryption tools. They link pspdecrypt's libkirk (GPL-3.0) from
# references\pspdecrypt at build time and are never shipped or linked into a game.
#   cmake -S psp-native-runtime\tools\pspdec -B psp-native-runtime\tools\pspdec\build-cmake
#   cmake --build psp-native-runtime\tools\pspdec\build-cmake --config Release --target pgddec
cmake_minimum_required(VERSION 3.20)
project(pspdec_tools C CXX)

set(PSPDECRYPT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../references/pspdecrypt"
    CACHE PATH "pspdecrypt checkout (read only)")
if(NOT EXISTS "${PSPDECRYPT_DIR}/libkirk/amctrl.c")
    message(FATAL_ERROR "libkirk not found under PSPDECRYPT_DIR=${PSPDECRYPT_DIR}")
endif()

set(LIBKIRK_SOURCES
    ${PSPDECRYPT_DIR}/libkirk/AES.c
    ${PSPDECRYPT_DIR}/libkirk/SHA1.c
    ${PSPDECRYPT_DIR}/libkirk/amctrl.c
    ${PSPDECRYPT_DIR}/libkirk/bn.c
    ${PSPDECRYPT_DIR}/libkirk/ec.c
    ${PSPDECRYPT_DIR}/libkirk/kirk_engine.c)

add_executable(pgddec pgddec.cpp ${LIBKIRK_SOURCES})
target_include_directories(pgddec PRIVATE ${PSPDECRYPT_DIR})
target_compile_features(pgddec PRIVATE cxx_std_17)
if(MSVC)
    target_compile_definitions(pgddec PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
