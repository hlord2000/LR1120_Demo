# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.13.1)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(lr1120_lora_native_demo LANGUAGES C)

if(CONFIG_APP_LR1120_GNSS_FULL_ALMANAC_UPDATE AND
   NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/lr1120_full_almanac.inc)
  message(FATAL_ERROR
    "CONFIG_APP_LR1120_GNSS_FULL_ALMANAC_UPDATE requires "
    "src/lr1120_full_almanac.inc. Generate it with "
    "scripts/make_lr1120_gnss_service_conf.py --full-almanac-file ... "
    "--full-almanac-header src/lr1120_full_almanac.inc "
    "-o /tmp/lr1120_gnss_full_almanac.conf, then build with "
    "EXTRA_CONF_FILE=\"gnss.conf;/tmp/lr1120_gnss_full_almanac.conf\"")
endif()

target_sources(app PRIVATE src/main.c)
