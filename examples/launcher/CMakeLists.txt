cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Tells the bootloader build where the guard is; bootloader_components/guard pulls it in. Only the project that
# flashes the bootloader needs this.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../bootloader_components")
    set(guard_dir "${CMAKE_CURRENT_LIST_DIR}/../../bootloader_components")
else()
    set(guard_dir "${CMAKE_CURRENT_LIST_DIR}/managed_components/mastashake08__esp_bootloader/bootloader_components")
endif()
idf_build_set_property(BOOTLOADER_EXTRA_COMPONENT_DIRS "${guard_dir}" APPEND)

project(launcher)
