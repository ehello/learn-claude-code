# s01 agent loop, C++ edition
#
# Requires: g++, cmake, python3-dev, pip install pybind11
# Optional: libreadline-dev (line editing / history, like code.py's readline)
#
# Build:
#   cmake -S . -B build && cmake --build build
# Run:
#   ./build/s01_agent_loop
cmake_minimum_required(VERSION 3.15)
project(s01_agent_loop CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Locate the pip-installed pybind11 cmake config.
execute_process(
  COMMAND python3 -c "import pybind11; print(pybind11.get_cmake_dir())"
  OUTPUT_VARIABLE PYBIND11_CMAKE_DIR
  OUTPUT_STRIP_TRAILING_WHITESPACE)
list(APPEND CMAKE_PREFIX_PATH "${PYBIND11_CMAKE_DIR}")

find_package(pybind11 REQUIRED)

add_executable(s01_agent_loop main.cpp)
target_link_libraries(s01_agent_loop PRIVATE pybind11::embed)
target_compile_options(s01_agent_loop PRIVATE -Wall)

find_path(READLINE_INCLUDE_DIR readline/readline.h)
find_library(READLINE_LIBRARY readline)
if(READLINE_INCLUDE_DIR AND READLINE_LIBRARY)
  target_compile_definitions(s01_agent_loop PRIVATE HAVE_READLINE)
  target_include_directories(s01_agent_loop PRIVATE ${READLINE_INCLUDE_DIR})
  target_link_libraries(s01_agent_loop PRIVATE ${READLINE_LIBRARY})
endif()
