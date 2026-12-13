cmake_minimum_required(VERSION 3.20)

include(ExternalProject)

# A parent project might need to define another place for Jansson 
# source directory.
if(NOT DEFINED UFEDMD_JANSSON_SOURCE_DIR)
    set(UFEDMD_JANSSON_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/jansson")
endif()

set(JANSSON_ROOT_DIR
    "${CMAKE_BINARY_DIR}/jansson"
)


# A parent project might need to define another place for Jansson 
# install directory.
if(NOT DEFINED JANSSON_INSTALL_DIR)
    set(JANSSON_INSTALL_DIR "${JANSSON_ROOT_DIR}/install")
endif()

set(JANSSON_INCLUDE_DIR
    "${JANSSON_INSTALL_DIR}/include"
)

ExternalProject_Add(jansson_external
    SOURCE_DIR ${UFEDMD_JANSSON_SOURCE_DIR}
    BINARY_DIR ${CMAKE_BINARY_DIR}/jansson-build

    CMAKE_ARGS
        -DCMAKE_SYSTEM_NAME=${CMAKE_SYSTEM_NAME}
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DCMAKE_INSTALL_PREFIX=${JANSSON_INSTALL_DIR}
        -DCMAKE_SYSTEM_PROCESSOR=${CMAKE_SYSTEM_PROCESSOR}
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DCMAKE_AR=${CMAKE_AR}
        -DCMAKE_RANLIB=${CMAKE_RANLIB}
        -DJANSSON_BUILD_SHARED_LIBS=OFF
        -DJANSSON_BUILD_DOCS=OFF
        -DJANSSON_WITHOUT_TESTS=ON

    INSTALL_DIR ${JANSSON_INSTALL_DIR}

    BUILD_BYPRODUCTS
        ${JANSSON_INSTALL_DIR}/lib/libjansson.a
)

add_library(jansson STATIC IMPORTED GLOBAL)

set_target_properties(jansson PROPERTIES
    IMPORTED_LOCATION
        ${JANSSON_INSTALL_DIR}/lib/libjansson.a
)

add_dependencies(jansson jansson_external)
