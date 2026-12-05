cmake_minimum_required(VERSION 3.16)
set(PROJECT_VER "1.0.0")
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# A failed LVGL assert must stop with a backtrace, not spin forever: include/xbp_lv_assert.h, named by
# CONFIG_LV_ASSERT_HANDLER_INCLUDE, is found through this include path.
idf_build_set_property(COMPILE_OPTIONS "-I${CMAKE_CURRENT_LIST_DIR}/include" APPEND)
project(xbp_native)
