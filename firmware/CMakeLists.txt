cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# LVGL remembers 32 changed areas per frame by default; the weather animation moves more objects
# than that, and on overflow LVGL redraws the whole screen every frame.
idf_build_set_property(COMPILE_DEFINITIONS "LV_INV_BUF_SIZE=128" APPEND)
project(knobbi)
