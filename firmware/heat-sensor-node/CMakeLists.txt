cmake_minimum_required(VERSION 3.16)

# Firmware version, stored in the image and compared by OTA. Raise it for every
# release.
set(FW_VERSION "1.0.0")
# idf.py -D PROJECT_VER=1.0.1 overrides it for this configure only. Clearing the
# cache entry stops an old override from hiding later edits to FW_VERSION.
if(DEFINED CACHE{PROJECT_VER})
    set(PROJECT_VER "$CACHE{PROJECT_VER}")
    unset(PROJECT_VER CACHE)
else()
    set(PROJECT_VER "${FW_VERSION}")
endif()
message(STATUS "Firmware version: ${PROJECT_VER}")
set(EXTRA_COMPONENT_DIRS ../common)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(heat_sensor_node)
