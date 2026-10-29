cmake_minimum_required(VERSION 3.16)

set(IDF_TARGET "esp32p4" CACHE STRING "ESP-IDF target")
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components"
                         "${CMAKE_CURRENT_LIST_DIR}/../../private/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(PROJECT_VER "0.1.0")
project(mackodash_triple_center)

# LVGL's private headers pull in driver/ppa.h on the P4, but LVGL only
# requires the PPA driver privately, so a clean build of the image decoder
# (it includes lvgl_private.h) cannot find it.
if(TARGET lvgl_docoder_lib)
    target_link_libraries(lvgl_docoder_lib PRIVATE idf::esp_driver_ppa)
endif()
