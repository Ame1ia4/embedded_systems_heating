cmake_minimum_required(VERSION 3.16)

# Firmware version, stored in the image and compared by OTA. Raise it for every
# release; override for one build with: idf.py -D PROJECT_VER=1.0.1 build
if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER "1.0.0")
endif()
set(EXTRA_COMPONENT_DIRS ../common)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(heat_sensor_node)
