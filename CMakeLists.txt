cmake_minimum_required(VERSION 3.16.0)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/src/version.h" MOINK_VERSION_LINE
     REGEX "^#define MOINK_VERSION +\"")
list(GET MOINK_VERSION_LINE 0 MOINK_VERSION_LINE)
string(REGEX REPLACE ".*\"([^\"]+)\".*" "\\1" PROJECT_VER "${MOINK_VERSION_LINE}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(moink)
