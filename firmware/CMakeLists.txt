cmake_minimum_required(VERSION 3.16)

# Shared components live outside the project so host tests and the SDK reuse them.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../components"
    "${CMAKE_CURRENT_LIST_DIR}/../sdk"
    "${CMAKE_CURRENT_LIST_DIR}/../examples/hello")

# Build only what the firmware needs; keeps size reports and SBOM honest.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(giiicon)
