cmake_minimum_required(VERSION 3.20)

project(ufedmd C)

# Include dependencies for libufedmd or just ufedmd (as an app)
include (libs/jansson.cmake)
include (libs/ufedm-dev.cmake)

option(BUILD_STANDALONE "Build as standalone application" ON)
option(BUILD_TESTS "Build the tests too" OFF)

message(STATUS "C compiler: ${CMAKE_C_COMPILER}")
message(STATUS "System: ${CMAKE_SYSTEM_NAME}")

set(BASE_SOURCES src/ufedmd-common/hashmap.c
            src/ufedmd-common/logging.c
            src/config/common.c
            src/config/file_parser.c
            src/config/objs/codec.c
            src/config/objs/pipeline.c
            src/config/objs/partition.c
            src/pipeline/scheme.c
            src/pipeline/standard_pipeline.c
            src/pipeline/codec.c
            src/pipeline/page_layout.c
            src/pipeline/codecs/linux-ecc-hamming.c
            src/pipeline/codecs/memset.c
            src/pipeline/codecs/xor.c)

# The auxiliary channel is a feature of the ufedm kernel module
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND BASE_SOURCES src/aux_channel/aux_channel.c)
endif()

if(BUILD_STANDALONE)
    include(app.cmake)
else()
    include(library.cmake)
endif()

add_dependencies(ufedmd jansson ufedm-dev)
target_link_libraries(ufedmd PRIVATE jansson ${UFEDM_DEV_LIBRARY})
target_compile_options(ufedmd PRIVATE -Wall -Wextra -Werror)

target_include_directories(ufedmd PRIVATE 
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${JANSSON_INCLUDE_DIR}
        ${UFEDM_DEV_INCLUDE_DIR})

if(BUILD_TESTS)
    include(tests.cmake)
endif()

install(TARGETS ufedmd
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

# Optional: debug build support
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_options(ufedmd PRIVATE -O0 -g)
endif()
