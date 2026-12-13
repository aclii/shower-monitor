idf_component_register(
    SRCS
        # Application services and policy.
        "main.c"
        "app_menu.c"
        "active_power.c"
        "audio_service.c"
        "clock_service.c"
        "device_info.c"
        "display_service.c"
        "session_schedule.c"
        "session_tracker.c"
        "sound_controller.c"
        # Configuration and persistence.
        "settings_store.c"
        "device_config.c"
        "last_session.c"
        "beep_config.c"
        "session_timing_config.c"
        "timezone_config.c"
        "ui_theme_config.c"
        # Device drivers and presentation.
        "board_i2c.c"
        "adc1_reader.c"
        "battery_monitor.c"
        "light_sensor.c"
        "low_power.c"
        "shtc3_sensor.c"
        "sound_signature.c"
        "ssd1681_waveshare.c"
        "ui_display.c"
        # Network services.
        "config_web.c"
        "portal_frontend.c"
        "wifi_setup.c"
        "water_meter.c"
        # Generated assets.
        "fonts/pixel_font_1x.c"
        "fonts/pixel_font_2x.c"
        "fonts/icon_font_16.c"
        "fonts/status_font.c"
        "fonts/digit_font_10x.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        esp_driver_gpio
        esp_rom
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_spi
        esp_adc
        esp_pm
        app_update
        esp_hal_i2c
        esp_hal_touch_sens
        esp_http_server
        esp_event
        esp_netif
        lwip
        esp_wifi
        nvs_flash
        esp_codec_dev
        esp_lcd
        esp_lcd_ssd1681
        qrcode
        mqtt
        dns_server
        ulp
        lvgl
)

# A normal firmware build regenerates the frontend when its sources change.
# CI can provide the exact frontend artifact built and tested in a separate job.
set(PORTAL_ASSETS_DIR "" CACHE PATH "Directory containing prebuilt portal assets")
set(portal_files portal_prefix.html portal_middle.html portal_suffix.html app.js.gz app.css.gz)
if(PORTAL_ASSETS_DIR)
    set(portal_assets_dir "${PORTAL_ASSETS_DIR}")
    foreach(portal_file IN LISTS portal_files)
        if(NOT EXISTS "${portal_assets_dir}/${portal_file}")
            message(FATAL_ERROR "Missing portal asset: ${portal_assets_dir}/${portal_file}")
        endif()
    endforeach()
else()
    find_program(PORTAL_NODE_EXECUTABLE NAMES node nodejs REQUIRED)
    if(NOT EXISTS "${PROJECT_DIR}/web/node_modules/vite/package.json")
        message(FATAL_ERROR "Install Node.js 24 and run npm ci --prefix web before building firmware")
    endif()
    set(portal_assets_dir "${CMAKE_BINARY_DIR}/web_portal")
    file(GLOB_RECURSE portal_sources CONFIGURE_DEPENDS
        "${PROJECT_DIR}/web/src/*" "${PROJECT_DIR}/web/scripts/*")
    set(portal_outputs)
    foreach(portal_file IN LISTS portal_files)
        list(APPEND portal_outputs "${portal_assets_dir}/${portal_file}")
    endforeach()
    add_custom_command(OUTPUT ${portal_outputs}
        COMMAND "${PORTAL_NODE_EXECUTABLE}" "${PROJECT_DIR}/web/scripts/build.mjs"
            --out-dir "${portal_assets_dir}"
        DEPENDS ${portal_sources} "${PROJECT_DIR}/web/index.html"
            "${PROJECT_DIR}/web/vite.config.ts" "${PROJECT_DIR}/web/package.json"
            "${PROJECT_DIR}/web/svelte.config.js" "${PROJECT_DIR}/web/tsconfig.json"
            "${PROJECT_DIR}/web/package-lock.json"
        WORKING_DIRECTORY "${PROJECT_DIR}/web"
        VERBATIM)
    add_custom_target(portal_assets DEPENDS ${portal_outputs})
endif()
foreach(portal_file IN LISTS portal_files)
    if(PORTAL_ASSETS_DIR)
        target_add_binary_data(${COMPONENT_LIB} "${portal_assets_dir}/${portal_file}" BINARY)
    else()
        target_add_binary_data(${COMPONENT_LIB} "${portal_assets_dir}/${portal_file}" BINARY DEPENDS portal_assets)
    endif()
endforeach()

idf_component_get_property(SSD1681_COMPONENT_DIR espressif__esp_lcd_ssd1681 COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${SSD1681_COMPONENT_DIR}"
    "${SSD1681_COMPONENT_DIR}/examples/epaper_demo/main"
)

set(ulp_app_name ulp_shower_light)
set(ulp_riscv_sources "ulp/light_gate.c")
set(ulp_exp_dep_srcs "main.c")
# ESP-IDF 6.x's generic ULP-RISC-V target also compiles its shared I2C and
# touch helper sources, so expose the target HAL include roots to that build.
target_include_directories(${COMPONENT_LIB} INTERFACE
    "${IDF_PATH}/components/ulp/ulp_common/include"
    "${IDF_PATH}/components/ulp/ulp_riscv/include"
    "${IDF_PATH}/components/hal/include"
    "${IDF_PATH}/components/hal/${IDF_TARGET}/include"
    "${IDF_PATH}/components/esp_hal_i2c/include"
    "${IDF_PATH}/components/esp_hal_i2c/${IDF_TARGET}/include"
    "${IDF_PATH}/components/esp_hal_touch_sens/include"
    "${IDF_PATH}/components/esp_hal_touch_sens/${IDF_TARGET}/include"
)
ulp_embed_binary(${ulp_app_name} "${ulp_riscv_sources}"
    "${ulp_exp_dep_srcs}" TYPE riscv
)
