# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

set(EXTRA_DTC_OVERLAY_FILE
    ${CMAKE_CURRENT_SOURCE_DIR}/BSP/sam_v71_xult.overlay)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(panel_controller_primary)

# Layers: Drivers -> Services -> app. Common/ holds the protocol shared with
# the TRM firmware (proto.h).
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Common
    ${CMAKE_CURRENT_SOURCE_DIR}/Drivers
    ${CMAKE_CURRENT_SOURCE_DIR}/Services/srv_com
    ${CMAKE_CURRENT_SOURCE_DIR}/app/src)

target_sources(app PRIVATE
    # Drivers
    Drivers/canfd_drv.c
    # Services
    Services/srv_com/srv_com.c
    Services/srv_com/srv_com_cfg.c
    # Application
    app/src/main.c
    app/src/app_sm.c
    app/src/trm_mgr.c
    app/src/link_mon.c
    app/src/nmt_ctl.c
    app/src/cfg_push.c
    app/src/ui_dash.c
    app/src/btn.c)
