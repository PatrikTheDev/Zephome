# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

# The repository root is a Zephyr module: drivers, bindings and libraries.
get_filename_component(ZEPHOME_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
list(APPEND ZEPHYR_EXTRA_MODULES ${ZEPHOME_ROOT})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zephome)

include(${ZEPHYR_CONNECTEDHOMEIP_MODULE_DIR}/config/nrfconnect/app/enable-gnu-std.cmake)

# Nordic's Matter sample helpers, without board.cpp/led_widget.cpp, which need the DK library.
set(NRF_MATTER_COMMON ${ZEPHYR_NRF_MODULE_DIR}/samples/matter/common/src)
target_include_directories(app PRIVATE ${NRF_MATTER_COMMON})
target_sources(app PRIVATE
    ${NRF_MATTER_COMMON}/app/matter_init.cpp
    ${NRF_MATTER_COMMON}/app/matter_event_handler.cpp
    ${NRF_MATTER_COMMON}/app/task_executor.cpp
    ${NRF_MATTER_COMMON}/clusters/cluster_init.cpp
)
if(CONFIG_CHIP_OTA_REQUESTOR)
  target_sources(app PRIVATE ${NRF_MATTER_COMMON}/dfu/ota/ota_util.cpp)
endif()
zephyr_linker_sources(SECTIONS ${NRF_MATTER_COMMON}/clusters/cluster_init.ld)

include(${ZEPHYR_NRF_MODULE_DIR}/samples/matter/common/cmake/data_model.cmake)
include(${ZEPHYR_NRF_MODULE_DIR}/samples/matter/common/cmake/zap_helpers.cmake)
ncs_get_zap_parent_dir(ZAP_PARENT_DIR)

target_include_directories(app PRIVATE src ${ZAP_PARENT_DIR})
target_sources(app PRIVATE src/main.cpp)

# Matter bindings need the device's generated data model, so they build as
# part of the application.
target_include_directories(app PRIVATE ${ZEPHOME_ROOT}/matter)
if(CONFIG_ZEPHOME_MATTER_LIGHT)
  target_sources(app PRIVATE
    ${ZEPHOME_ROOT}/matter/light/matter_light.cpp
    ${ZEPHYR_CONNECTEDHOMEIP_MODULE_DIR}/src/app/persistence/DeferredAttributePersistenceProvider.cpp
  )
endif()

ncs_configure_data_model()
