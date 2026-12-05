# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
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
zephyr_linker_sources(SECTIONS ${NRF_MATTER_COMMON}/clusters/cluster_init.ld)

include(${ZEPHYR_NRF_MODULE_DIR}/samples/matter/common/cmake/data_model.cmake)
include(${ZEPHYR_NRF_MODULE_DIR}/samples/matter/common/cmake/zap_helpers.cmake)
ncs_get_zap_parent_dir(ZAP_PARENT_DIR)

target_include_directories(app PRIVATE src ${ZAP_PARENT_DIR})
target_sources(app PRIVATE src/main.cpp)

ncs_configure_data_model()
