cmake_minimum_required(VERSION 3.20)

include(ExternalProject)

set(UFEDM_DEV_SOURCE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/ufedm-dev"
)

set(UFEDM_DEV_ROOT_DIR
    "${CMAKE_BINARY_DIR}/ufedm-dev"
)

set(UFEDM_DEV_BUILD_DIR
    "${UFEDM_DEV_ROOT_DIR}/build"
)

# A parent project might need to define another place for libufedm-dev 
# install directory.
if(NOT DEFINED UFEDM_DEV_INSTALL_DIR)
    set(UFEDM_DEV_INSTALL_DIR "${UFEDM_DEV_ROOT_DIR}/install")
endif()

ExternalProject_Add(ufedm-dev
    SOURCE_DIR
        "${UFEDM_DEV_SOURCE_DIR}"

    BINARY_DIR
        "${UFEDM_DEV_BUILD_DIR}"

    CMAKE_ARGS
        -DCMAKE_SYSTEM_NAME=${CMAKE_SYSTEM_NAME}
        -DCMAKE_INSTALL_PREFIX=${UFEDM_DEV_INSTALL_DIR}
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DCMAKE_SYSTEM_PROCESSOR=${CMAKE_SYSTEM_PROCESSOR}
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DCMAKE_AR=${CMAKE_AR}
        -DCMAKE_RANLIB=${CMAKE_RANLIB}
        -DCMAKE_AR=${CMAKE_AR}
        -DCMAKE_RANLIB=${CMAKE_RANLIB}
        -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}

    BUILD_COMMAND
        ${CMAKE_COMMAND} --build <BINARY_DIR>

    INSTALL_COMMAND
        ${CMAKE_COMMAND} --install <BINARY_DIR>

    BUILD_ALWAYS
        TRUE
)

set(UFEDM_DEV_LIBRARY
    "${UFEDM_DEV_INSTALL_DIR}/lib/libufedm-dev.a"
)

set(UFEDM_DEV_INCLUDE_DIR
    "${UFEDM_DEV_INSTALL_DIR}/include"
)
