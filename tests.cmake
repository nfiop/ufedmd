cmake_minimum_required(VERSION 3.20)

# Use ./run-tests.sh to build and run this
add_executable(ufedmd-tests ${BASE_SOURCES} tests/tests.c)

add_dependencies(ufedmd-tests jansson ufedm-dev)

target_compile_definitions(ufedmd-tests PRIVATE
        CONFIGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/configs")

target_compile_options(ufedmd-tests PRIVATE -Wall -Wextra -Werror -g -O1
        -fno-omit-frame-pointer
        -fsanitize=address,undefined -fno-sanitize-recover=undefined)
target_link_options(ufedmd-tests PRIVATE -fsanitize=address,undefined)

target_include_directories(ufedmd-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${JANSSON_INCLUDE_DIR}
        ${UFEDM_DEV_INCLUDE_DIR})

target_link_libraries(ufedmd-tests PRIVATE jansson ${UFEDM_DEV_LIBRARY})
