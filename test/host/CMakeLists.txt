cmake_minimum_required(VERSION 3.16)
project(esp_bootloader_host_tests CXX)
enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror -fsanitize=address,undefined)
add_link_options(-fsanitize=address,undefined)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_executable(session_test session_test.cpp ${ROOT}/src/transfer_session.cpp)
target_include_directories(session_test PRIVATE ${ROOT}/src)
add_test(NAME session COMMAND session_test)

# The Python client talks to the C++ protocol through this program.
add_executable(session_bridge session_bridge.cpp ${ROOT}/src/transfer_session.cpp)
target_include_directories(session_bridge PRIVATE ${ROOT}/src)
add_test(NAME client COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/client_test.py $<TARGET_FILE:session_bridge>)
