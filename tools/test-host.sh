#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT
compile_test() {
    local output=$1
    shift
    "${CC:-cc}" -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -g \
        -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie \
        -I tests/host/include -I main "$@" -o "$test_dir/$output"
}

compile_test test-storage \
    tests/host/test_storage.c main/settings_store.c main/last_session.c \
    main/beep_config.c main/session_timing_config.c main/timezone_config.c \
    main/ui_theme_config.c main/device_config.c -lm
for scenario in missing valid invalid timing session errors \
    timezone timezone-saved timezone-invalid \
    theme theme-saved theme-invalid theme-read-error \
    device device-saved device-invalid device-short device-read-error; do
    "$test_dir/test-storage" "$scenario"
done
compile_test test-light tests/host/test_light_sensor.c main/light_sensor.c
for scenario in missing saved; do
    "$test_dir/test-light" "$scenario"
done
compile_test test-i2c-stock tests/host/test_board_i2c.c main/board_i2c.c
compile_test test-i2c-switched -DCONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS=1 \
    tests/host/test_board_i2c.c main/board_i2c.c
for scenario in lifecycle bus-error missing-device; do
    "$test_dir/test-i2c-stock" "$scenario"
    "$test_dir/test-i2c-switched" "$scenario"
done
for scenario in pin-error sleep-error; do
    "$test_dir/test-i2c-switched" "$scenario"
done
compile_test test-session tests/host/test_session_tracker.c main/session_tracker.c -lm
"$test_dir/test-session"
compile_test test-schedule tests/host/test_session_schedule.c main/session_schedule.c
"$test_dir/test-schedule"
compile_test test-menu tests/host/test_app_menu.c main/app_menu.c \
    main/sound_controller.c -lm
"$test_dir/test-menu"
compile_test test-portal tests/host/test_portal_frontend.c \
    tests/host/portal_assets.S main/portal_frontend.c
"$test_dir/test-portal"
