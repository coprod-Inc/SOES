# Host tests of the CoE and mailbox parts of the stack. They build the stack sources for the
# host, with the options in this folder, and need no hardware.
#
#   cmake -S test -B <build dir>
#   cmake --build <build dir>
#   ctest --test-dir <build dir> --output-on-failure
cmake_minimum_required (VERSION 3.10)
project (SOES_TESTS C)

enable_testing ()

set (SOES_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../soes)

option (SOES_TESTS_SANITIZE "Build the tests with address and undefined behaviour sanitizers" ON)

add_library (soes_under_test STATIC
  ${SOES_DIR}/esc.c
  ${SOES_DIR}/esc_coe.c
  ${SOES_DIR}/ecat_slv.c
  )
target_include_directories (soes_under_test PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${SOES_DIR}
  ${SOES_DIR}/include/sys/gcc
  )
target_compile_options (soes_under_test PUBLIC -std=gnu11 -Wall -Wextra -g)
if (SOES_TESTS_SANITIZE)
  target_compile_options (soes_under_test PUBLIC
    -fsanitize=address,undefined -fno-sanitize-recover=undefined)
  target_link_libraries (soes_under_test PUBLIC -fsanitize=address,undefined)
endif ()

foreach (name coe_download_hook coe_object_visibility mailbox_repeat)
  add_executable (${name} ${name}.c)
  target_link_libraries (${name} soes_under_test)
  add_test (NAME ${name} COMMAND ${name})
endforeach ()
