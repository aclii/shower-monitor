#include "ui_display.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ssd1681.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "qrcode.h"
#include "ssd1681_waveshare.h"
#include "timezone_config.h"
#include "ui_theme_config.h"

#define UI_DISPLAY_WIDTH 200
#define UI_DISPLAY_HEIGHT 200
#define UI_DISPLAY_PIXELS (UI_DISPLAY_WIDTH * UI_DISPLAY_HEIGHT)
#define UI_DISPLAY_BYTES (UI_DISPLAY_PIXELS / 8)
#define UI_DRAW_BUFFER_LINES 20
#define UI_DRAW_BUFFER_PIXELS (UI_DISPLAY_WIDTH * UI_DRAW_BUFFER_LINES)
#define UI_PANEL_POWER_OFF_DELAY_MS 20U
#define UI_PANEL_POWER_ON_DELAY_MS 20U
#define UI_PANEL_RESET_DELAY_MS 100U
#define UI_PANEL_SLEEP_DELAY_MS 100U
#define UI_FULL_REFRESH_TIMEOUT_MS 20000U
#define UI_MAX_MENU_ITEMS 24
#define UI_MENU_VISIBLE_ROWS 8
#define UI_MAX_LIVE_INFO_LINES 8
#define UI_MONO_BLACK_THRESHOLD 128
#define UI_PARTIAL_REFRESH_PASSES 2
#define UI_TITLE_TOP_Y 5
#define UI_INFO_TITLE_TOP_Y (UI_TITLE_TOP_Y + 4)
#define UI_DASHBOARD_LITRES_LABEL_COUNT 3
#define UI_RECOVERY_HEADER_BOTTOM_Y 10
#define UI_RECOVERY_DIVIDER_Y 170
#define UI_RECOVERY_TEXT_HEIGHT 7
#define UI_RECOVERY_TEXT_ROW_GAP 2
#define UI_RECOVERY_QR_TEXT_GAP 2
#define UI_RECOVERY_QR_QUIET_MODULES 4
#define UI_RECOVERY_QR_SCALE 3
#define UI_RECOVERY_QR_MAX_VERSION 4
#define UI_STATUS_GLYPH_QUIET "\xee\x80\x80"
#define UI_STATUS_GLYPH_METER "\xee\x80\x81"

static const char *TAG = "ui_display";

LV_FONT_DECLARE(pixel_font_1x);
LV_FONT_DECLARE(pixel_font_2x);
LV_FONT_DECLARE(icon_font_16);
LV_FONT_DECLARE(status_font);
LV_FONT_DECLARE(digit_font_10x);

static esp_lcd_panel_handle_t display_panel;
static esp_lcd_panel_io_handle_t display_panel_io;
static gpio_num_t display_power_pin;
static gpio_num_t display_busy_pin;
static lv_disp_draw_buf_t draw_buffer;
static lv_disp_drv_t display_driver;
static lv_disp_t *lv_display;
static lv_color_t *lv_buffer;
static lv_color_t *lv_shadow_buffer;
static uint8_t *packed_black_bitmap;
static uint8_t *recovery_qr_buffer;
static lv_obj_t *recovery_qr_canvas;
static lv_obj_t *menu_rows[UI_MENU_VISIBLE_ROWS];
static lv_obj_t *menu_labels[UI_MENU_VISIBLE_ROWS];
static lv_obj_t *live_info_labels[UI_MAX_LIVE_INFO_LINES];
static size_t live_info_count;
static const char *const *menu_items;
static size_t menu_count;
static size_t menu_visible_start;
static size_t menu_visible_count;
static unsigned int menu_selection;
static size_t menu_rendered_start;
static unsigned int menu_rendered_selection;
static bool menu_rendered_valid;
static bool menu_active;
static bool live_info_active;
static bool dashboard_active;
static lv_obj_t *reboot_countdown_label;
static lv_obj_t *dashboard_session_label;
static lv_obj_t *dashboard_datetime_label;
static lv_obj_t *dashboard_quiet_indicator_label;
static lv_obj_t *dashboard_meter_indicator_label;
static lv_obj_t *dashboard_litres_labels[UI_DASHBOARD_LITRES_LABEL_COUNT];
static lv_obj_t *dashboard_wifi_bar_objects[4];
static lv_obj_t *dashboard_battery_bar_objects[5];
static lv_coord_t dashboard_litres_label_y;
static size_t dashboard_litres_digit_count;
static unsigned int dashboard_wifi_bar_count;
static unsigned int dashboard_battery_bar_count;
static bool initialized;
static ui_theme_t current_theme = UI_THEME_LIGHT;
static bool last_refresh_succeeded;
static bool panel_awake;
static bool keep_panel_awake;
static bool force_full_refresh = true;
static bool refresh_batch_active;
static bool refresh_batch_full;
static bool refresh_batch_failed;
static size_t refresh_batch_pixels;
static lv_area_t refresh_batch_area;

static lv_obj_t *create_icon_rect(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                                  lv_coord_t width, lv_coord_t height,
                                  bool filled);

static uint32_t pack_monochrome_frame(const lv_color_t *pixels)
{
    uint32_t black_pixels = 0;
    memset(packed_black_bitmap, 0, UI_DISPLAY_BYTES);
    for (size_t index = 0; index < UI_DISPLAY_PIXELS; ++index) {
        /* Quantize each LVGL pixel to black or white for the 1-bit panel
         * bitmap. */
        if (lv_color_brightness(pixels[index]) < UI_MONO_BLACK_THRESHOLD) {
            packed_black_bitmap[index / 8] |=
                (uint8_t)(1U << (7U - (index % 8U)));
            ++black_pixels;
        }
    }
    return black_pixels;
}

static esp_err_t draw_monochrome_planes(const lv_color_t *pixels)
{
    const uint32_t black_pixels = pack_monochrome_frame(pixels);
    ESP_LOGI(TAG,
             "LVGL frame converted to monochrome (%" PRIu32 " black pixels)",
             black_pixels);

    /* Seed both controller RAM planes with the same full-frame image. */
    esp_err_t err = epaper_panel_set_bitmap_color(display_panel,
                                                  SSD1681_EPAPER_BITMAP_BLACK);
    if (err == ESP_OK) {
        err = esp_lcd_panel_draw_bitmap(display_panel, 0, 0, UI_DISPLAY_WIDTH,
                                        UI_DISPLAY_HEIGHT, packed_black_bitmap);
    }
    if (err == ESP_OK) {
        err = epaper_panel_set_bitmap_color(display_panel,
                                            SSD1681_EPAPER_BITMAP_RED);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_draw_bitmap(display_panel, 0, 0, UI_DISPLAY_WIDTH,
                                        UI_DISPLAY_HEIGHT, packed_black_bitmap);
    }
    return err;
}

static esp_err_t refresh_panel(const lv_color_t *pixels)
{
    bool refresh_timed_out = false;
    esp_err_t err = gpio_set_level(display_power_pin, 1);
    if (err != ESP_OK) {
        return err;
    }
    panel_awake = false;
    vTaskDelay(pdMS_TO_TICKS(UI_PANEL_POWER_OFF_DELAY_MS));
    err = gpio_set_level(display_power_pin, 0);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(UI_PANEL_POWER_ON_DELAY_MS));
    err = esp_lcd_panel_reset(display_panel);
    if (err != ESP_OK) {
        goto power_down;
    }
    vTaskDelay(pdMS_TO_TICKS(UI_PANEL_RESET_DELAY_MS));
    err = esp_lcd_panel_init(display_panel);
    if (err != ESP_OK) {
        goto power_down;
    }
    panel_awake = true;
    err = esp_lcd_panel_disp_on_off(display_panel, true);
    if (err != ESP_OK) {
        goto power_down;
    }

    err = draw_monochrome_planes(pixels);
    if (err != ESP_OK) {
        goto power_down;
    }
    err = ssd1681_waveshare_start_full_refresh(display_panel, display_panel_io,
                                               current_theme == UI_THEME_DARK);
    if (err != ESP_OK) {
        goto power_down;
    }
    if (!ssd1681_waveshare_wait_refresh(
            display_busy_pin, pdMS_TO_TICKS(UI_FULL_REFRESH_TIMEOUT_MS))) {
        ESP_LOGE(
            TAG,
            "Timed out waiting for e-paper refresh; leaving panel powered");
        refresh_timed_out = true;
        err = ESP_ERR_TIMEOUT;
        goto power_down;
    }

    if (keep_panel_awake) {
        ESP_LOGI(TAG, "Keeping e-paper controller awake for partial updates");
        return ESP_OK;
    }

    err = esp_lcd_panel_disp_on_off(display_panel, false);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(UI_PANEL_SLEEP_DELAY_MS));
    }

power_down:
    if (!refresh_timed_out) {
        const esp_err_t power_err = gpio_set_level(display_power_pin, 1);
        panel_awake = false;
        if (err == ESP_OK) {
            err = power_err;
        }
    }
    return err;
}

static bool area_covers_full_screen(const lv_area_t *area)
{
    return area->x1 == 0 && area->y1 == 0 && area->x2 == UI_DISPLAY_WIDTH - 1 &&
           area->y2 == UI_DISPLAY_HEIGHT - 1;
}

static esp_err_t write_monochrome_partial_area(const lv_area_t *area)
{
    if (area == NULL || area->x1 < 0 || area->y1 < 0 ||
        area->x2 >= UI_DISPLAY_WIDTH || area->y2 >= UI_DISPLAY_HEIGHT ||
        area->x1 > area->x2 || area->y1 > area->y2 || (area->x1 % 8) != 0 ||
        ((area->x2 - area->x1 + 1) % 8) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t width = (size_t)(area->x2 - area->x1 + 1);
    const size_t height = (size_t)(area->y2 - area->y1 + 1);
    const size_t row_bytes = width / 8U;
    memset(packed_black_bitmap, 0, row_bytes * height);
    for (size_t row = 0; row < height; ++row) {
        const size_t screen_row =
            (size_t)(area->y1 + (int)row) * UI_DISPLAY_WIDTH + (size_t)area->x1;
        for (size_t column = 0; column < width; ++column) {
            if (lv_color_brightness(lv_shadow_buffer[screen_row + column]) <
                UI_MONO_BLACK_THRESHOLD) {
                packed_black_bitmap[row * row_bytes + column / 8U] |=
                    (uint8_t)(1U << (7U - (column % 8U)));
            }
        }
    }

    return ssd1681_waveshare_partial_write(display_panel, area->x1, area->y1,
                                           (int)width, (int)height,
                                           packed_black_bitmap);
}

static void include_refresh_area(const lv_area_t *area)
{
    if (area->x1 < refresh_batch_area.x1)
        refresh_batch_area.x1 = area->x1;
    if (area->y1 < refresh_batch_area.y1)
        refresh_batch_area.y1 = area->y1;
    if (area->x2 > refresh_batch_area.x2)
        refresh_batch_area.x2 = area->x2;
    if (area->y2 > refresh_batch_area.y2)
        refresh_batch_area.y2 = area->y2;
}

static esp_err_t update_shadow_region(const lv_area_t *area,
                                      const lv_color_t *pixels)
{
    if (area->x1 < 0 || area->y1 < 0 || area->x2 >= UI_DISPLAY_WIDTH ||
        area->y2 >= UI_DISPLAY_HEIGHT) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t width = (size_t)(area->x2 - area->x1 + 1);
    const size_t height = (size_t)(area->y2 - area->y1 + 1);
    for (size_t row = 0; row < height; ++row) {
        const size_t screen_offset =
            (size_t)(area->y1 + (int)row) * UI_DISPLAY_WIDTH + (size_t)area->x1;
        memcpy(&lv_shadow_buffer[screen_offset], &pixels[row * width],
               width * sizeof(lv_color_t));
    }
    return ESP_OK;
}

static void display_rounder(lv_disp_drv_t *driver, lv_area_t *area)
{
    (void)driver;
    area->x1 &= ~7;
    area->x2 |= 7;
    if (area->x1 < 0)
        area->x1 = 0;
    if (area->x2 >= UI_DISPLAY_WIDTH)
        area->x2 = UI_DISPLAY_WIDTH - 1;
}

static void display_flush(lv_disp_drv_t *driver, const lv_area_t *area,
                          lv_color_t *color_map)
{
    const esp_err_t shadow_err = update_shadow_region(area, color_map);
    if (shadow_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not update the full-frame shadow (%s)",
                 esp_err_to_name(shadow_err));
        last_refresh_succeeded = false;
        lv_disp_flush_ready(driver);
        return;
    }

    if (!refresh_batch_active) {
        refresh_batch_active = true;
        refresh_batch_area = *area;
        refresh_batch_full = force_full_refresh || !panel_awake ||
                             (!menu_active && area_covers_full_screen(area));
        refresh_batch_failed = false;
        refresh_batch_pixels = 0;
        if (!refresh_batch_full &&
            !ssd1681_waveshare_partial_begin(display_panel, display_panel_io,
                                             display_busy_pin,
                                             current_theme == UI_THEME_DARK)) {
            refresh_batch_failed = true;
        }
    } else {
        include_refresh_area(area);
    }

    const size_t area_pixels =
        (size_t)(area->x2 - area->x1 + 1) * (size_t)(area->y2 - area->y1 + 1);
    refresh_batch_pixels += area_pixels;
    /* Menu navigation stays on the partial waveform even when scrolling
     * invalidates most visible rows. prepare_screen() requests a full refresh
     * for each actual screen transition. */
    if (!menu_active && (area_covers_full_screen(area) ||
                         refresh_batch_pixels >= UI_DISPLAY_PIXELS / 2U)) {
        refresh_batch_full = true;
    }

    if (lv_disp_flush_is_last(driver)) {
        if (refresh_batch_full || refresh_batch_failed) {
            last_refresh_succeeded = refresh_panel(lv_shadow_buffer) == ESP_OK;
            if (last_refresh_succeeded) {
                force_full_refresh = false;
                ESP_LOGI(TAG, "LVGL full e-paper refresh completed");
            }
        } else {
            esp_err_t partial_err = ESP_OK;
            for (unsigned int pass = 0;
                 pass < UI_PARTIAL_REFRESH_PASSES && partial_err == ESP_OK;
                 ++pass) {
                partial_err =
                    write_monochrome_partial_area(&refresh_batch_area);
                if (partial_err == ESP_OK &&
                    !ssd1681_waveshare_partial_end(display_panel_io,
                                                   display_busy_pin)) {
                    partial_err = ESP_ERR_TIMEOUT;
                }
            }
            last_refresh_succeeded = partial_err == ESP_OK;
            if (last_refresh_succeeded) {
                ESP_LOGI(TAG,
                         "LVGL partial e-paper refresh completed (%u passes)",
                         UI_PARTIAL_REFRESH_PASSES);
            } else {
                ESP_LOGW(
                    TAG,
                    "Partial refresh failed (%s); falling back to full refresh",
                    esp_err_to_name(partial_err));
                last_refresh_succeeded =
                    refresh_panel(lv_shadow_buffer) == ESP_OK;
                if (last_refresh_succeeded) {
                    force_full_refresh = false;
                }
            }
        }
        if (!last_refresh_succeeded) {
            ESP_LOGE(TAG, "Could not refresh e-paper from LVGL");
        }
        refresh_batch_active = false;
    }
    lv_disp_flush_ready(&display_driver);
}

static void set_menu_row_selection(size_t index, bool selected)
{
    const lv_color_t row_color = selected ? lv_color_black() : lv_color_white();
    /* Set both states so LVGL focus styling keeps the inverse selection. */
    lv_obj_set_style_bg_color(menu_rows[index], row_color, LV_PART_MAIN);
    lv_obj_set_style_bg_color(menu_rows[index], row_color,
                              LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_set_style_bg_opa(menu_rows[index], LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(menu_rows[index], LV_OPA_COVER,
                            LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_set_style_text_color(menu_labels[index],
                                selected ? lv_color_white() : lv_color_black(),
                                LV_PART_MAIN);
}

static void update_visible_menu(void)
{
    if (menu_count == 0 || menu_items == NULL || menu_visible_count == 0) {
        return;
    }

    if (menu_selection < menu_visible_start) {
        menu_visible_start = menu_selection;
    } else if (menu_selection >= menu_visible_start + menu_visible_count) {
        menu_visible_start = menu_selection - menu_visible_count + 1U;
    }

    const bool window_changed =
        !menu_rendered_valid || menu_rendered_start != menu_visible_start;
    if (window_changed) {
        for (size_t row = 0; row < menu_visible_count; ++row) {
            const size_t item_index = menu_visible_start + row;
            const char *new_text = menu_items[item_index];
            if (strcmp(lv_label_get_text(menu_labels[row]), new_text) != 0) {
                lv_label_set_text(menu_labels[row], new_text);
            }
        }
    }

    if (!menu_rendered_valid) {
        set_menu_row_selection(menu_selection - menu_visible_start, true);
    } else {
        const bool old_selection_visible =
            menu_rendered_selection >= menu_rendered_start &&
            menu_rendered_selection < menu_rendered_start + menu_visible_count;
        const size_t old_row = old_selection_visible ? menu_rendered_selection -
                                                           menu_rendered_start
                                                     : 0;
        const size_t new_row = menu_selection - menu_visible_start;
        if (!old_selection_visible || old_row != new_row) {
            if (old_selection_visible) {
                set_menu_row_selection(old_row, false);
            }
            set_menu_row_selection(new_row, true);
        }
    }

    menu_rendered_start = menu_visible_start;
    menu_rendered_selection = menu_selection;
    menu_rendered_valid = true;
}

static void clear_current_view(void)
{
    menu_count = 0;
    menu_items = NULL;
    menu_visible_count = 0;
    menu_visible_start = 0;
    menu_rendered_valid = false;
    menu_active = false;
    live_info_active = false;
    live_info_count = 0;
    dashboard_active = false;
    reboot_countdown_label = NULL;
    dashboard_session_label = NULL;
    dashboard_datetime_label = NULL;
    dashboard_quiet_indicator_label = NULL;
    dashboard_meter_indicator_label = NULL;
    for (size_t index = 0; index < 4; ++index) {
        dashboard_wifi_bar_objects[index] = NULL;
    }
    for (size_t index = 0; index < 5; ++index) {
        dashboard_battery_bar_objects[index] = NULL;
    }
    dashboard_wifi_bar_count = 0;
    dashboard_battery_bar_count = 0;
    for (size_t index = 0; index < UI_DASHBOARD_LITRES_LABEL_COUNT; ++index) {
        dashboard_litres_labels[index] = NULL;
    }
    dashboard_litres_digit_count = 0;
    keep_panel_awake = false;
    lv_obj_clean(lv_disp_get_scr_act(lv_display));
    free(recovery_qr_buffer);
    recovery_qr_buffer = NULL;
    recovery_qr_canvas = NULL;
}

static lv_obj_t *create_label(lv_obj_t *parent, const char *text,
                              const lv_font_t *font, lv_coord_t width,
                              lv_color_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text != NULL ? text : "");
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(label, width);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
    lv_obj_set_style_text_opa(label, LV_OPA_COVER, LV_PART_MAIN);
    return label;
}

static void add_inline_piece(lv_obj_t *row, const char *text, size_t length,
                             const lv_font_t *font, lv_color_t color)
{
    if (length == 0) {
        return;
    }

    char *segment = malloc(length + 1U);
    if (segment == NULL) {
        return;
    }
    memcpy(segment, text, length);
    segment[length] = '\0';

    lv_obj_t *label = lv_label_create(row);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
    lv_obj_set_style_text_opa(label, LV_OPA_COVER, LV_PART_MAIN);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_label_set_text(label, segment);
    lv_obj_set_size(label, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    free(segment);
}

/* Lay out large button symbols and smaller text on a shared vertical center. */
static lv_obj_t *create_rich_label(lv_obj_t *parent, const char *text,
                                   const lv_font_t *font, lv_coord_t width,
                                   lv_color_t color)
{
    static const char *const power_icon = "⏻";
    static const char *const settings_icon = "⚙";
    const char *cursor = text != NULL ? text : "";
    const bool has_button_icon = strstr(cursor, power_icon) != NULL ||
                                 strstr(cursor, settings_icon) != NULL;
    if (!has_button_icon) {
        return create_label(parent, cursor, font, width, color);
    }

    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 0, LV_PART_MAIN);
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_size(row, width, 18);

    while (*cursor != '\0') {
        const char *power_at = strstr(cursor, power_icon);
        const char *settings_at = strstr(cursor, settings_icon);
        const char *icon_at = NULL;
        const char *icon_text = NULL;

        if (power_at != NULL &&
            (settings_at == NULL || power_at < settings_at)) {
            icon_at = power_at;
            icon_text = power_icon;
        } else if (settings_at != NULL) {
            icon_at = settings_at;
            icon_text = settings_icon;
        }

        if (icon_at == NULL) {
            add_inline_piece(row, cursor, strlen(cursor), font, color);
            break;
        }
        if (icon_at > cursor) {
            add_inline_piece(row, cursor, (size_t)(icon_at - cursor), font,
                             color);
        }
        add_inline_piece(row, icon_text, strlen(icon_text), &icon_font_16,
                         color);
        cursor = icon_at + strlen(icon_text);
    }
    return row;
}

static lv_obj_t *create_centered_rich_label(lv_obj_t *parent, const char *text,
                                            const lv_font_t *font,
                                            lv_coord_t width, lv_color_t color)
{
    static const char *const power_icon = "⏻";
    static const char *const settings_icon = "⚙";
    const char *value = text != NULL ? text : "";
    const bool has_button_icon = strstr(value, power_icon) != NULL ||
                                 strstr(value, settings_icon) != NULL;
    lv_obj_t *label = create_rich_label(parent, value, font, width, color);
    if (has_button_icon) {
        lv_obj_set_flex_align(label, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
    } else {
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
    return label;
}

static lv_obj_t *prepare_screen(const char *title)
{
    lv_obj_t *screen = lv_disp_get_scr_act(lv_display);
    force_full_refresh = true;
    clear_current_view();
    lv_obj_set_style_bg_color(screen, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(screen, 0, LV_PART_MAIN);

    lv_obj_t *heading = NULL;
    if (title != NULL && title[0] != '\0') {
        const size_t title_length = strlen(title);
        const bool compact_title = title_length > 15U;
        heading = create_label(screen, title, &pixel_font_2x,
                               compact_title ? UI_DISPLAY_WIDTH
                                             : UI_DISPLAY_WIDTH - 16,
                               lv_color_black());
        lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER,
                                    LV_PART_MAIN);
        if (compact_title) {
            lv_obj_set_style_text_letter_space(heading, -1, LV_PART_MAIN);
        }
        lv_obj_align(heading, LV_ALIGN_TOP_MID, 0, UI_TITLE_TOP_Y);
    }
    /* Screen transitions are shown with a clean full refresh. */
    lv_obj_invalidate(screen);
    return heading;
}

bool ui_display_init(esp_lcd_panel_handle_t panel,
                     esp_lcd_panel_io_handle_t panel_io, gpio_num_t power_pin,
                     gpio_num_t busy_pin)
{
    if (panel == NULL || panel_io == NULL || busy_pin < 0) {
        return false;
    }
    if (initialized) {
        return true;
    }

    display_panel = panel;
    display_panel_io = panel_io;
    display_power_pin = power_pin;
    display_busy_pin = busy_pin;
    (void)ui_theme_config_get(&current_theme);

    lv_buffer = heap_caps_malloc(UI_DRAW_BUFFER_PIXELS * sizeof(lv_color_t),
                                 MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_shadow_buffer = heap_caps_malloc(UI_DISPLAY_PIXELS * sizeof(lv_color_t),
                                        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    packed_black_bitmap = heap_caps_malloc(
        UI_DISPLAY_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (lv_buffer == NULL || lv_shadow_buffer == NULL ||
        packed_black_bitmap == NULL) {
        ESP_LOGE(TAG, "Could not allocate LVGL display buffers");
        return false;
    }
    for (size_t index = 0; index < UI_DRAW_BUFFER_PIXELS; ++index) {
        lv_buffer[index] = lv_color_white();
    }
    for (size_t index = 0; index < UI_DISPLAY_PIXELS; ++index) {
        lv_shadow_buffer[index] = lv_color_white();
    }

    lv_init();
    lv_disp_draw_buf_init(&draw_buffer, lv_buffer, NULL, UI_DRAW_BUFFER_PIXELS);
    lv_disp_drv_init(&display_driver);
    display_driver.hor_res = UI_DISPLAY_WIDTH;
    display_driver.ver_res = UI_DISPLAY_HEIGHT;
    display_driver.flush_cb = display_flush;
    display_driver.draw_buf = &draw_buffer;
    display_driver.rounder_cb = display_rounder;
    display_driver.full_refresh = false;
    lv_display = lv_disp_drv_register(&display_driver);
    if (lv_display == NULL) {
        ESP_LOGE(TAG, "Could not register LVGL display driver");
        return false;
    }

    initialized = true;
    ESP_LOGI(TAG, "LVGL v8 display ready (%dx%d, %u-byte draw buffer)",
             UI_DISPLAY_WIDTH, UI_DISPLAY_HEIGHT,
             (unsigned int)(UI_DRAW_BUFFER_PIXELS * sizeof(lv_color_t)));
    return true;
}

static void update_recovery_qr_palette(void)
{
    if (recovery_qr_canvas == NULL) {
        return;
    }
    /* Counter the panel inversion so QR modules and their quiet zone keep
     * their usual black-on-white contrast in either enclosure theme. */
    const bool dark = current_theme == UI_THEME_DARK;
    lv_canvas_set_palette(recovery_qr_canvas, 0,
                          dark ? lv_color_black() : lv_color_white());
    lv_canvas_set_palette(recovery_qr_canvas, 1,
                          dark ? lv_color_white() : lv_color_black());
    lv_obj_invalidate(recovery_qr_canvas);
}

bool ui_display_apply_theme(void)
{
    ui_theme_t theme;
    if (!initialized || ui_theme_config_get(&theme) != ESP_OK) {
        return false;
    }
    if (theme == current_theme) {
        return true;
    }

    const ui_theme_t previous_theme = current_theme;
    current_theme = theme;
    update_recovery_qr_palette();
    force_full_refresh = true;
    lv_obj_invalidate(lv_disp_get_scr_act(lv_display));
    lv_refr_now(lv_display);
    if (!last_refresh_succeeded) {
        current_theme = previous_theme;
        update_recovery_qr_palette();
        force_full_refresh = true;
        return false;
    }
    return true;
}

typedef struct {
    lv_obj_t *screen;
    int details_y;
    bool qr_created;
} recovery_qr_context_t;

static void create_recovery_qr_canvas(esp_qrcode_handle_t qrcode,
                                      void *user_data)
{
    recovery_qr_context_t *context = user_data;
    const int qr_size = esp_qrcode_get_size(qrcode);
    if (qr_size <= 0 || qr_size > 17 + 4 * UI_RECOVERY_QR_MAX_VERSION) {
        return;
    }
    const int quiet_pixels =
        UI_RECOVERY_QR_QUIET_MODULES * UI_RECOVERY_QR_SCALE;
    const int symbol_pixels = qr_size * UI_RECOVERY_QR_SCALE + 2 * quiet_pixels;
    const int detail_height =
        3 * UI_RECOVERY_TEXT_HEIGHT + 2 * UI_RECOVERY_TEXT_ROW_GAP;
    const int gap_space = UI_RECOVERY_DIVIDER_Y - UI_RECOVERY_HEADER_BOTTOM_Y -
                          symbol_pixels - detail_height - quiet_pixels;
    const int base_gap = gap_space / 3;
    const int extra_gaps = gap_space % 3;
    const int origin_y = UI_RECOVERY_HEADER_BOTTOM_Y + UI_RECOVERY_QR_TEXT_GAP +
                         base_gap + (extra_gaps > 0 ? 1 : 0);

    recovery_qr_buffer = calloc(
        1, LV_CANVAS_BUF_SIZE_INDEXED_1BIT(symbol_pixels, symbol_pixels));
    if (recovery_qr_buffer == NULL) {
        ESP_LOGW(TAG, "Could not allocate recovery QR canvas");
        return;
    }
    lv_obj_t *canvas = lv_canvas_create(context->screen);
    if (canvas == NULL) {
        free(recovery_qr_buffer);
        recovery_qr_buffer = NULL;
        return;
    }
    lv_canvas_set_buffer(canvas, recovery_qr_buffer, symbol_pixels,
                         symbol_pixels, LV_IMG_CF_INDEXED_1BIT);
    recovery_qr_canvas = canvas;
    update_recovery_qr_palette();
    lv_img_dsc_t *image = lv_canvas_get_img(canvas);
    const lv_color_t black_index = {.full = 1};
    for (int y = 0; y < qr_size; ++y) {
        for (int x = 0; x < qr_size; ++x) {
            if (!esp_qrcode_get_module(qrcode, x, y)) {
                continue;
            }
            const int pixel_x = quiet_pixels + x * UI_RECOVERY_QR_SCALE;
            const int pixel_y = quiet_pixels + y * UI_RECOVERY_QR_SCALE;
            for (int dy = 0; dy < UI_RECOVERY_QR_SCALE; ++dy) {
                for (int dx = 0; dx < UI_RECOVERY_QR_SCALE; ++dx) {
                    lv_img_buf_set_px_color(image, pixel_x + dx, pixel_y + dy,
                                            black_index);
                }
            }
        }
    }
    lv_obj_set_pos(canvas, (UI_DISPLAY_WIDTH - symbol_pixels) / 2, origin_y);
    context->details_y = origin_y + symbol_pixels + UI_RECOVERY_QR_TEXT_GAP +
                         base_gap + (extra_gaps > 1 ? 1 : 0);
    context->qr_created = true;
    ESP_LOGI(TAG, "Recovery Wi-Fi QR: %d modules at %d px/module", qr_size,
             UI_RECOVERY_QR_SCALE);
}

static void create_recovery_label(lv_obj_t *screen, const char *text,
                                  const lv_font_t *font, int y)
{
    lv_obj_t *label =
        create_label(screen, text, font, UI_DISPLAY_WIDTH, lv_color_black());
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
}

bool ui_display_show_recovery(const char *ssid, const char *password,
                              const char *ip_address)
{
    if (!initialized || ssid == NULL || password == NULL ||
        ip_address == NULL) {
        return false;
    }
    prepare_screen(NULL);
    lv_obj_t *screen = lv_disp_get_scr_act(lv_display);
    recovery_qr_context_t context = {.screen = screen};
    char payload[96];
    const int payload_length = snprintf(
        payload, sizeof(payload), "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
    if (payload_length >= 0 && (size_t)payload_length < sizeof(payload)) {
        esp_qrcode_config_t qr_config = ESP_QRCODE_CONFIG_DEFAULT();
        qr_config.display_func_with_cb = create_recovery_qr_canvas;
        qr_config.user_data = &context;
        qr_config.max_qrcode_version = UI_RECOVERY_QR_MAX_VERSION;
        qr_config.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
        /* The encoder's INFO log includes the AP password. */
        esp_log_level_set("QRCODE", ESP_LOG_WARN);
        const esp_err_t err = esp_qrcode_generate(&qr_config, payload);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not generate recovery QR: %s",
                     esp_err_to_name(err));
        }
    }

    int network_y;
    if (context.qr_created) {
        create_recovery_label(screen, "SCAN QR TO JOIN", &pixel_font_1x, 3);
        char ssid_line[48];
        char password_line[48];
        snprintf(ssid_line, sizeof(ssid_line), "SSID: %s", ssid);
        snprintf(password_line, sizeof(password_line), "PASS: %s", password);
        const int row_pitch =
            UI_RECOVERY_TEXT_HEIGHT + UI_RECOVERY_TEXT_ROW_GAP;
        create_recovery_label(screen, ssid_line, &pixel_font_1x,
                              context.details_y);
        create_recovery_label(screen, password_line, &pixel_font_1x,
                              context.details_y + row_pitch);
        network_y = context.details_y + 2 * row_pitch;
    } else {
        ESP_LOGW(TAG, "Recovery QR unavailable; showing manual credentials");
        create_recovery_label(screen, "SETUP WIFI", &pixel_font_2x, 10);
        create_recovery_label(screen, "SSID:", &pixel_font_1x, 42);
        create_recovery_label(screen, ssid, &pixel_font_2x, 55);
        create_recovery_label(screen, "PASSWORD:", &pixel_font_1x, 88);
        create_recovery_label(screen, password, &pixel_font_2x, 102);
        network_y = 147;
    }
    char network_line[64];
    snprintf(network_line, sizeof(network_line), "IP: %s", ip_address);
    create_recovery_label(screen, network_line, &pixel_font_1x, network_y);
    create_icon_rect(screen, 10, UI_RECOVERY_DIVIDER_Y, UI_DISPLAY_WIDTH - 20,
                     1, true);
    lv_obj_t *footer =
        create_centered_rich_label(screen, "⏻ ACTIVE MODE", &pixel_font_1x,
                                   UI_DISPLAY_WIDTH - 20, lv_color_black());
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -2);

    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_show_lines(const char *title, const char *const lines[],
                           size_t line_count, const char *footer)
{
    if (!initialized || (line_count > 0 && lines == NULL)) {
        return false;
    }
    prepare_screen(title);
    if (line_count > 6) {
        line_count = 6;
    }
    for (size_t index = 0; index < line_count; ++index) {
        lv_obj_t *label = create_rich_label(
            lv_disp_get_scr_act(lv_display), lines[index], &pixel_font_2x,
            UI_DISPLAY_WIDTH - 20, lv_color_black());
        lv_obj_align(label, LV_ALIGN_TOP_LEFT, 10, 36 + (int)index * 21);
    }
    if (footer != NULL) {
        lv_obj_t *footer_label = create_centered_rich_label(
            lv_disp_get_scr_act(lv_display), footer, &pixel_font_1x,
            UI_DISPLAY_WIDTH - 20, lv_color_black());
        lv_obj_align(footer_label, LV_ALIGN_BOTTOM_MID, 0, -5);
    }

    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

static bool show_info_page(const char *title, const char *const lines[],
                           size_t line_count, const char *footer,
                           bool enable_live_updates)
{
    if (!initialized || (line_count > 0 && lines == NULL)) {
        return false;
    }
    lv_obj_t *heading = prepare_screen(title);
    if (!enable_live_updates && heading != NULL) {
        lv_obj_align(heading, LV_ALIGN_TOP_MID, 0, UI_INFO_TITLE_TOP_Y);
    }
    if (line_count > UI_MAX_LIVE_INFO_LINES) {
        line_count = UI_MAX_LIVE_INFO_LINES;
    }
    for (size_t index = 0; index < line_count; ++index) {
        lv_obj_t *label = create_rich_label(
            lv_disp_get_scr_act(lv_display), lines[index], &pixel_font_1x,
            UI_DISPLAY_WIDTH - 20, lv_color_black());
        lv_obj_align(label, LV_ALIGN_TOP_LEFT, 10, 38 + (int)index * 15);
        if (enable_live_updates) {
            live_info_labels[index] = label;
        }
    }
    if (footer != NULL) {
        lv_obj_t *footer_label = create_centered_rich_label(
            lv_disp_get_scr_act(lv_display), footer, &pixel_font_1x,
            UI_DISPLAY_WIDTH - 20, lv_color_black());
        lv_obj_align(footer_label, LV_ALIGN_BOTTOM_MID, 0, -5);
    }

    if (enable_live_updates) {
        live_info_count = line_count;
        live_info_active = true;
        keep_panel_awake = true;
    }
    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_show_info(const char *title, const char *const lines[],
                          size_t line_count, const char *footer)
{
    return show_info_page(title, lines, line_count, footer, false);
}

bool ui_display_show_live_info(const char *title, const char *const lines[],
                               size_t line_count, const char *footer)
{
    return show_info_page(title, lines, line_count, footer, true);
}

bool ui_display_update_live_info(const char *const lines[], size_t line_count)
{
    if (!initialized || !live_info_active || lines == NULL ||
        line_count != live_info_count) {
        return false;
    }

    bool changed = false;
    for (size_t index = 0; index < line_count; ++index) {
        const char *text = lines[index] != NULL ? lines[index] : "";
        if (strcmp(lv_label_get_text(live_info_labels[index]), text) != 0) {
            lv_label_set_text(live_info_labels[index], text);
            changed = true;
        }
    }

    last_refresh_succeeded = true;
    if (changed) {
        lv_refr_now(lv_display);
    }
    return last_refresh_succeeded;
}

static bool show_sectioned_info_page(const char *title,
                                     const ui_display_info_section_t sections[],
                                     size_t section_count, const char *footer,
                                     bool enable_live_updates, int section_gap)
{
    if (!initialized || (section_count > 0 && sections == NULL)) {
        return false;
    }

    size_t total_lines = 0;
    for (size_t section_index = 0; section_index < section_count;
         ++section_index) {
        if (sections[section_index].line_count > 0 &&
            sections[section_index].lines == NULL) {
            return false;
        }
        total_lines += sections[section_index].line_count;
    }
    if (enable_live_updates && total_lines > UI_MAX_LIVE_INFO_LINES) {
        return false;
    }

    prepare_screen(title);

    lv_obj_t *screen = lv_disp_get_scr_act(lv_display);
    int y = 34;
    size_t live_line_index = 0;
    for (size_t section_index = 0; section_index < section_count;
         ++section_index) {
        const ui_display_info_section_t *section = &sections[section_index];
        if (section->heading != NULL && section->heading[0] != '\0') {
            lv_obj_t *heading =
                create_label(screen, section->heading, &pixel_font_1x,
                             UI_DISPLAY_WIDTH - 16, lv_color_black());
            lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER,
                                        LV_PART_MAIN);
            lv_obj_align(heading, LV_ALIGN_TOP_MID, 0, y);
            y += 12;
            create_icon_rect(screen, 10, y, UI_DISPLAY_WIDTH - 20, 1, true);
            y += 4;
        }

        for (size_t line_index = 0; line_index < section->line_count;
             ++line_index) {
            lv_obj_t *line =
                enable_live_updates
                    ? create_label(screen, section->lines[line_index],
                                   &pixel_font_1x, UI_DISPLAY_WIDTH - 20,
                                   lv_color_black())
                    : create_rich_label(screen, section->lines[line_index],
                                        &pixel_font_1x, UI_DISPLAY_WIDTH - 20,
                                        lv_color_black());
            lv_obj_align(line, LV_ALIGN_TOP_LEFT, 10, y);
            y += 18;
            if (enable_live_updates) {
                live_info_labels[live_line_index++] = line;
            }
        }
        y += 4;
        if (section_index + 1U < section_count) {
            y += section_gap;
        }
    }

    if (footer != NULL) {
        lv_obj_t *footer_label =
            create_centered_rich_label(screen, footer, &pixel_font_1x,
                                       UI_DISPLAY_WIDTH - 20, lv_color_black());
        lv_obj_align(footer_label, LV_ALIGN_BOTTOM_MID, 0, -5);
    }

    if (enable_live_updates) {
        live_info_count = live_line_index;
        live_info_active = true;
        keep_panel_awake = true;
    }
    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_show_sectioned_info(const char *title,
                                    const ui_display_info_section_t sections[],
                                    size_t section_count, const char *footer)
{
    return show_sectioned_info_page(title, sections, section_count, footer,
                                    false, 15);
}

bool ui_display_show_live_sectioned_info(
    const char *title, const ui_display_info_section_t sections[],
    size_t section_count, const char *footer)
{
    return show_sectioned_info_page(title, sections, section_count, footer,
                                    true, 15);
}

bool ui_display_show_live_sectioned_info_compact(
    const char *title, const ui_display_info_section_t sections[],
    size_t section_count, const char *footer)
{
    return show_sectioned_info_page(title, sections, section_count, footer,
                                    true, 2);
}

static lv_obj_t *create_icon_rect(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                                  lv_coord_t width, lv_coord_t height,
                                  bool filled)
{
    lv_obj_t *shape = lv_obj_create(parent);
    lv_obj_set_size(shape, width, height);
    lv_obj_set_pos(shape, x, y);
    lv_obj_clear_flag(shape, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(shape, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shape, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shape, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(shape, filled ? 0 : 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(shape, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_border_opa(shape, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(shape, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shape, filled ? LV_OPA_COVER : LV_OPA_TRANSP,
                            LV_PART_MAIN);
    return shape;
}

static void set_icon_rect_filled(lv_obj_t *shape, bool filled)
{
    if (shape == NULL) {
        return;
    }
    lv_obj_set_style_border_width(shape, filled ? 0 : 1, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shape, filled ? LV_OPA_COVER : LV_OPA_TRANSP,
                            LV_PART_MAIN);
}

static unsigned int dashboard_wifi_bars(const ui_display_dashboard_t *dashboard)
{
    if (!dashboard->wifi_connected) {
        return 0;
    }
    if (dashboard->wifi_rssi >= -55)
        return 4;
    if (dashboard->wifi_rssi >= -65)
        return 3;
    if (dashboard->wifi_rssi >= -75)
        return 2;
    return 1;
}

static unsigned int
dashboard_battery_bars(const ui_display_dashboard_t *dashboard)
{
    if (!dashboard->battery_voltage_valid)
        return 0;
    if (dashboard->battery_mv >= 4050U)
        return 5;
    if (dashboard->battery_mv >= 3925U)
        return 4;
    if (dashboard->battery_mv >= 3800U)
        return 3;
    if (dashboard->battery_mv >= 3675U)
        return 2;
    if (dashboard->battery_mv >= 3550U)
        return 1;
    return 0;
}

static size_t
get_dashboard_litres_parts(const ui_display_dashboard_t *dashboard,
                           char leading_digits[32], char final_digit[2])
{
    leading_digits[0] = '\0';
    final_digit[1] = '\0';
    if (!dashboard->consumption_valid) {
        final_digit[0] = '-';
        return 1;
    }

    char litres_digits[32];
    snprintf(litres_digits, sizeof(litres_digits), "%" PRIu32,
             dashboard->litres);
    const size_t digit_count = strlen(litres_digits);
    if (digit_count == 0) {
        final_digit[0] = '0';
        return 1;
    }
    if (digit_count > 1) {
        const size_t leading_length = digit_count - 1U;
        memcpy(leading_digits, litres_digits, leading_length);
        leading_digits[leading_length] = '\0';
    }
    final_digit[0] = litres_digits[digit_count - 1U];
    return digit_count;
}

static void position_dashboard_litres_labels(size_t digit_count)
{
    const lv_coord_t digit_width =
        lv_txt_get_width("0", 1, &digit_font_10x, 0, LV_TEXT_FLAG_NONE);
    lv_font_glyph_dsc_t digit_glyph;
    lv_coord_t digit_bitmap_offset = 0;
    /* The 10x digit advances 60 px but its bitmap is only 50 px wide. */
    if (lv_font_get_glyph_dsc(&digit_font_10x, &digit_glyph, '0', 0U) &&
        digit_width > digit_glyph.box_w) {
        digit_bitmap_offset = (digit_width - digit_glyph.box_w) / 2;
    }

    if (digit_count < 1)
        digit_count = 1;
    if (digit_count > 3)
        digit_count = 3;
    const lv_coord_t prefix_width =
        digit_width * (lv_coord_t)(digit_count - 1U);
    const lv_coord_t number_width = digit_width * (lv_coord_t)digit_count;
    const lv_coord_t number_left =
        (UI_DISPLAY_WIDTH - number_width) / 2 + digit_bitmap_offset;

    lv_obj_set_pos(dashboard_litres_labels[0], number_left,
                   dashboard_litres_label_y);
    lv_obj_set_pos(dashboard_litres_labels[1], number_left + prefix_width,
                   dashboard_litres_label_y);
}

static void
update_dashboard_litres_labels(const ui_display_dashboard_t *dashboard)
{
    char leading_digits[32];
    char final_digit[2];
    size_t digit_count =
        get_dashboard_litres_parts(dashboard, leading_digits, final_digit);

    if (digit_count > 3) {
        digit_count = 3;
    }
    if (dashboard_litres_digit_count != digit_count) {
        position_dashboard_litres_labels(digit_count);
        dashboard_litres_digit_count = digit_count;
    }

    if (strcmp(lv_label_get_text(dashboard_litres_labels[0]), leading_digits) !=
        0) {
        lv_label_set_text(dashboard_litres_labels[0], leading_digits);
    }
    if (strcmp(lv_label_get_text(dashboard_litres_labels[1]), final_digit) !=
        0) {
        lv_label_set_text(dashboard_litres_labels[1], final_digit);
    }
}

static void format_session_elapsed(uint32_t elapsed_seconds, char *output,
                                   size_t output_size)
{
    const uint32_t minutes = elapsed_seconds / 60U;
    const uint32_t seconds = elapsed_seconds % 60U;
    (void)snprintf(output, output_size, "%02" PRIu32 ":%02" PRIu32, minutes,
                   seconds);
}

static void
format_dashboard_session_time(const ui_display_dashboard_t *dashboard,
                              char *output, size_t output_size)
{
    output[0] = '\0';
    if (dashboard->session_active) {
        format_session_elapsed(dashboard->session_elapsed_seconds, output,
                               output_size);
        return;
    }
    if (!dashboard->consumption_valid) {
        return;
    }
    if (!dashboard->last_session_time_valid ||
        dashboard->last_session_epoch < 0) {
        (void)snprintf(output, output_size, "TIME UNKNOWN");
    } else {
        const time_t timestamp = (time_t)dashboard->last_session_epoch;
        if (!timezone_config_format_short_datetime(timestamp, output,
                                                   output_size)) {
            (void)snprintf(output, output_size, "TIME UNKNOWN");
        }
    }
    if (dashboard->last_session_duration_valid) {
        char duration[16];
        format_session_elapsed(dashboard->last_session_duration_seconds,
                               duration, sizeof(duration));
        const size_t used = strlen(output);
        if (used < output_size) {
            (void)snprintf(output + used, output_size - used, " (%s)",
                           duration);
        }
    }
}

static void
update_dashboard_session_time(const ui_display_dashboard_t *dashboard)
{
    if (dashboard_datetime_label == NULL) {
        return;
    }
    char date_time[32];
    format_dashboard_session_time(dashboard, date_time, sizeof(date_time));
    if (strcmp(lv_label_get_text(dashboard_datetime_label), date_time) != 0) {
        lv_label_set_text(dashboard_datetime_label, date_time);
    }
}

static void set_dashboard_indicator_text(lv_obj_t *label, const char *symbol,
                                         uint8_t count)
{
    if (label == NULL || symbol == NULL) {
        return;
    }

    if (count > 4U) {
        count = 4U;
    }
    const size_t symbol_length = strlen(symbol);
    if (symbol_length == 0U || symbol_length > 3U) {
        return;
    }

    char text[13];
    size_t text_length = 0U;
    for (uint8_t index = 0; index < count; ++index) {
        memcpy(&text[text_length], symbol, symbol_length);
        text_length += symbol_length;
    }
    text[text_length] = '\0';
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void
update_dashboard_exit_indicators(const ui_display_dashboard_t *dashboard)
{
    set_dashboard_indicator_text(
        dashboard_quiet_indicator_label, UI_STATUS_GLYPH_QUIET,
        dashboard->session_active ? dashboard->session_quiet_indicator_count
                                  : 0U);
    set_dashboard_indicator_text(
        dashboard_meter_indicator_label, UI_STATUS_GLYPH_METER,
        dashboard->session_active ? dashboard->session_meter_indicator_count
                                  : 0U);
}

bool ui_display_show_dashboard(const ui_display_dashboard_t *dashboard)
{
    if (!initialized || dashboard == NULL) {
        return false;
    }

    prepare_screen(NULL);
    dashboard_active = true;
    keep_panel_awake = dashboard->session_active;
    lv_obj_t *screen = lv_disp_get_scr_act(lv_display);
    const lv_coord_t top_bar_center_y = 16;
    const lv_coord_t top_divider_y = 32;
    const lv_coord_t bottom_divider_y = 170;

    /* Space visible glyph boxes; line heights include unused descender rows. */
    const lv_coord_t title_row_height =
        pixel_font_1x.line_height - pixel_font_1x.base_line;
    const lv_coord_t datetime_row_height =
        pixel_font_1x.line_height - pixel_font_1x.base_line;
    const lv_coord_t value_row_height =
        digit_font_10x.line_height - digit_font_10x.base_line;
    const lv_coord_t caption_row_height =
        pixel_font_1x.line_height - pixel_font_1x.base_line;
    const lv_coord_t content_top_y = top_divider_y + 1;
    const lv_coord_t content_height = bottom_divider_y - content_top_y;
    const lv_coord_t rows_height = title_row_height + datetime_row_height +
                                   value_row_height + caption_row_height;
    const lv_coord_t gap_count = 5; /* Before, between, and after four rows. */
    const lv_coord_t gap_space = content_height - rows_height;
    const lv_coord_t line_gap = gap_space / gap_count;
    const lv_coord_t extra_gap_count = gap_space % gap_count;
    const lv_coord_t row_heights[] = {
        title_row_height,
        datetime_row_height,
        value_row_height,
        caption_row_height,
    };
    lv_coord_t row_y[sizeof(row_heights) / sizeof(row_heights[0])];
    lv_coord_t next_row_y = content_top_y;
    for (size_t row = 0; row < sizeof(row_heights) / sizeof(row_heights[0]);
         ++row) {
        next_row_y += line_gap + (row < extra_gap_count ? 1 : 0);
        row_y[row] = next_row_y;
        next_row_y += row_heights[row];
    }
    const lv_coord_t session_label_y = row_y[0];
    const lv_coord_t session_datetime_y = row_y[1];
    const lv_coord_t litres_value_y = row_y[2];
    const lv_coord_t litres_caption_y = row_y[3];

    /* Signal-strength bars at the left of the top status row. */
    const unsigned int wifi_bars = dashboard_wifi_bars(dashboard);
    dashboard_wifi_bar_count = wifi_bars;
    for (unsigned int bar = 0; bar < 4; ++bar) {
        const lv_coord_t height = (lv_coord_t)(5U + bar * 3U);
        dashboard_wifi_bar_objects[bar] =
            create_icon_rect(screen, (lv_coord_t)(10U + bar * 5U),
                             (lv_coord_t)(top_bar_center_y + 7 - height), 3,
                             height, bar < wifi_bars);
    }

    /* Show the operation state between Wi-Fi and the battery indicator. */
    lv_obj_t *mode_icon =
        create_label(screen, dashboard->session_active ? "▶" : "⏹",
                     &icon_font_16, 18, lv_color_black());
    /* The glyph is 16 px high; the 18 px font line has 2 px below it. */
    const lv_coord_t mode_icon_height =
        icon_font_16.line_height - icon_font_16.base_line;
    lv_obj_align(mode_icon, LV_ALIGN_TOP_MID, 0,
                 top_bar_center_y - mode_icon_height / 2);

    const lv_coord_t status_glyph_height =
        status_font.line_height - status_font.base_line;
    dashboard_quiet_indicator_label =
        create_label(screen, "", &status_font, 24, lv_color_black());
    lv_obj_set_style_text_align(dashboard_quiet_indicator_label,
                                LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_align(dashboard_quiet_indicator_label, LV_ALIGN_TOP_MID, -26,
                 top_bar_center_y - status_glyph_height / 2);
    dashboard_meter_indicator_label =
        create_label(screen, "", &status_font, 24, lv_color_black());
    lv_obj_set_style_text_align(dashboard_meter_indicator_label,
                                LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_align(dashboard_meter_indicator_label, LV_ALIGN_TOP_MID, 26,
                 top_bar_center_y - status_glyph_height / 2);
    update_dashboard_exit_indicators(dashboard);

    /* Five voltage-based bars, with no text, aligned at the right edge. */
    create_icon_rect(screen, 162, top_bar_center_y - 8, 27, 16, false);
    create_icon_rect(screen, 189, top_bar_center_y - 4, 3, 8, true);
    const unsigned int battery_bars = dashboard_battery_bars(dashboard);
    dashboard_battery_bar_count = battery_bars;
    for (unsigned int bar = 0; bar < 5; ++bar) {
        dashboard_battery_bar_objects[bar] =
            create_icon_rect(screen, (lv_coord_t)(166U + bar * 4U),
                             top_bar_center_y - 5, 3, 10, bar < battery_bars);
    }

    create_icon_rect(screen, 10, top_divider_y, 180, 1, true);
    dashboard_session_label = create_label(
        screen, dashboard->session_active ? "CURRENT SESSION" : "LAST SESSION",
        &pixel_font_1x, UI_DISPLAY_WIDTH - 20, lv_color_black());
    lv_obj_set_style_text_align(dashboard_session_label, LV_TEXT_ALIGN_CENTER,
                                LV_PART_MAIN);
    lv_obj_align(dashboard_session_label, LV_ALIGN_TOP_MID, 0, session_label_y);

    dashboard_datetime_label = create_label(
        screen, "", &pixel_font_1x, UI_DISPLAY_WIDTH - 12, lv_color_black());
    lv_obj_set_style_text_align(dashboard_datetime_label, LV_TEXT_ALIGN_CENTER,
                                LV_PART_MAIN);
    lv_obj_align(dashboard_datetime_label, LV_ALIGN_TOP_MID, 0,
                 session_datetime_y);
    update_dashboard_session_time(dashboard);

    char leading_digits[32];
    char final_digit[2];
    dashboard_litres_digit_count =
        get_dashboard_litres_parts(dashboard, leading_digits, final_digit);
    if (dashboard_litres_digit_count > 3) {
        dashboard_litres_digit_count = 3;
    }
    const lv_coord_t digit_width =
        lv_txt_get_width("0", 1, &digit_font_10x, 0, LV_TEXT_FLAG_NONE);
    dashboard_litres_labels[0] =
        create_label(screen, leading_digits, &digit_font_10x, digit_width * 2,
                     lv_color_black());
    dashboard_litres_labels[1] = create_label(
        screen, final_digit, &digit_font_10x, digit_width, lv_color_black());
    dashboard_litres_labels[2] =
        create_label(screen, "LITRES", &pixel_font_1x, UI_DISPLAY_WIDTH - 12,
                     lv_color_black());
    lv_obj_set_height(dashboard_litres_labels[0], digit_font_10x.line_height);
    lv_obj_set_height(dashboard_litres_labels[1], digit_font_10x.line_height);
    lv_obj_set_style_text_align(dashboard_litres_labels[0], LV_TEXT_ALIGN_LEFT,
                                LV_PART_MAIN);
    lv_obj_set_style_text_align(dashboard_litres_labels[1],
                                LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_align(dashboard_litres_labels[2],
                                LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    dashboard_litres_label_y = litres_value_y;
    position_dashboard_litres_labels(dashboard_litres_digit_count);
    lv_obj_align(dashboard_litres_labels[2], LV_ALIGN_TOP_MID, 0,
                 litres_caption_y);

    create_icon_rect(screen, 10, bottom_divider_y, 180, 1, true);
    lv_obj_t *settings_footer = create_centered_rich_label(
        screen,
        dashboard->wake_up_action ? "⏻ WAKE-UP"
                                  : "⏻ STANDBY   ⚙ SETTINGS",
        &pixel_font_1x, UI_DISPLAY_WIDTH - 12, lv_color_black());
    lv_obj_align(settings_footer, LV_ALIGN_BOTTOM_MID, 0, -2);

    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_update_dashboard(const ui_display_dashboard_t *dashboard)
{
    if (!initialized || dashboard == NULL) {
        return false;
    }
    if (!dashboard_active || dashboard_session_label == NULL ||
        dashboard_litres_labels[0] == NULL) {
        return ui_display_show_dashboard(dashboard);
    }

    keep_panel_awake = dashboard->session_active;
    const char *session_text =
        dashboard->session_active ? "CURRENT SESSION" : "LAST SESSION";
    if (strcmp(lv_label_get_text(dashboard_session_label), session_text) != 0) {
        lv_label_set_text(dashboard_session_label, session_text);
    }
    update_dashboard_session_time(dashboard);
    update_dashboard_exit_indicators(dashboard);

    const unsigned int wifi_bars = dashboard_wifi_bars(dashboard);
    if (wifi_bars != dashboard_wifi_bar_count) {
        for (unsigned int bar = 0; bar < 4; ++bar) {
            const bool was_filled = bar < dashboard_wifi_bar_count;
            const bool is_filled = bar < wifi_bars;
            if (was_filled != is_filled) {
                set_icon_rect_filled(dashboard_wifi_bar_objects[bar],
                                     is_filled);
            }
        }
        dashboard_wifi_bar_count = wifi_bars;
    }
    const unsigned int battery_bars = dashboard_battery_bars(dashboard);
    if (battery_bars != dashboard_battery_bar_count) {
        for (unsigned int bar = 0; bar < 5; ++bar) {
            const bool was_filled = bar < dashboard_battery_bar_count;
            const bool is_filled = bar < battery_bars;
            if (was_filled != is_filled) {
                set_icon_rect_filled(dashboard_battery_bar_objects[bar],
                                     is_filled);
            }
        }
        dashboard_battery_bar_count = battery_bars;
    }

    update_dashboard_litres_labels(dashboard);

    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_show_power_off(void)
{
    if (!initialized) {
        return false;
    }
    lv_obj_t *heading = prepare_screen("POWERED OFF");
    lv_obj_align(heading, LV_ALIGN_CENTER, 0, -12);
    lv_obj_t *hint = create_centered_rich_label(
        lv_disp_get_scr_act(lv_display), "⏻ POWER ON", &pixel_font_1x,
        UI_DISPLAY_WIDTH - 20, lv_color_black());
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 12);

    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_show_reboot_countdown(unsigned int seconds_remaining)
{
    if (!initialized || seconds_remaining > 9U) {
        return false;
    }

    lv_font_glyph_dsc_t digit_glyph;
    if (!lv_font_get_glyph_dsc(&digit_font_10x, &digit_glyph, '0', 0U)) {
        return false;
    }

    prepare_screen(NULL);
    keep_panel_awake = true;
    lv_obj_t *screen = lv_disp_get_scr_act(lv_display);
    const lv_coord_t title_y = 24;
    const lv_coord_t divider_y = 170;
    lv_obj_t *heading = create_label(screen, "REBOOT", &pixel_font_2x,
                                     UI_DISPLAY_WIDTH, lv_color_black());
    lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(heading, LV_ALIGN_TOP_MID, 0, title_y);

    const char digit[] = {(char)('0' + seconds_remaining), '\0'};
    const lv_coord_t digit_width =
        lv_txt_get_width(digit, 1, &digit_font_10x, 0, LV_TEXT_FLAG_NONE);
    reboot_countdown_label = create_label(screen, digit, &digit_font_10x,
                                          digit_width, lv_color_black());
    lv_obj_set_height(reboot_countdown_label, digit_font_10x.line_height);
    lv_obj_set_style_text_align(reboot_countdown_label, LV_TEXT_ALIGN_LEFT,
                                LV_PART_MAIN);
    const lv_coord_t content_top_y =
        title_y + pixel_font_2x.line_height - pixel_font_2x.base_line;
    const lv_coord_t digit_top_y =
        (content_top_y + divider_y - digit_glyph.box_h) / 2;
    const lv_coord_t glyph_top_offset = digit_font_10x.line_height -
                                        digit_font_10x.base_line -
                                        digit_glyph.box_h - digit_glyph.ofs_y;
    lv_obj_set_pos(reboot_countdown_label,
                   (UI_DISPLAY_WIDTH - digit_glyph.box_w) / 2 -
                       digit_glyph.ofs_x,
                   digit_top_y - glyph_top_offset);

    create_icon_rect(screen, 10, divider_y, UI_DISPLAY_WIDTH - 20, 1, true);
    lv_obj_t *footer = create_centered_rich_label(
        screen, "HOLD ⏻ FOR RECOVERY", &pixel_font_1x, UI_DISPLAY_WIDTH - 20,
        lv_color_black());
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -2);

    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_update_reboot_countdown(unsigned int seconds_remaining)
{
    if (!initialized || reboot_countdown_label == NULL ||
        seconds_remaining > 9U) {
        return false;
    }
    const char digit[] = {(char)('0' + seconds_remaining), '\0'};
    if (strcmp(lv_label_get_text(reboot_countdown_label), digit) == 0) {
        return true;
    }
    lv_label_set_text(reboot_countdown_label, digit);
    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

void ui_display_power_down(void)
{
    keep_panel_awake = false;
    if (!initialized || !panel_awake) {
        return;
    }
    const esp_err_t display_err =
        esp_lcd_panel_disp_on_off(display_panel, false);
    if (display_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not put e-paper controller to sleep: %s",
                 esp_err_to_name(display_err));
    }
    vTaskDelay(pdMS_TO_TICKS(UI_PANEL_SLEEP_DELAY_MS));
    const esp_err_t power_err = gpio_set_level(display_power_pin, 1);
    if (power_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not switch e-paper power off: %s",
                 esp_err_to_name(power_err));
    }
    panel_awake = false;
    force_full_refresh = true;
}

bool ui_display_show_menu(const char *title, const char *const items[],
                          size_t item_count, unsigned int selected,
                          const char *footer, const char *hint)
{
    if (!initialized || items == NULL || item_count == 0 ||
        item_count > UI_MAX_MENU_ITEMS) {
        return false;
    }
    prepare_screen(title);
    menu_items = items;
    menu_count = item_count;
    menu_visible_count =
        item_count < UI_MENU_VISIBLE_ROWS ? item_count : UI_MENU_VISIBLE_ROWS;
    menu_selection = selected % item_count;
    menu_visible_start = menu_selection >= menu_visible_count
                             ? menu_selection - menu_visible_count + 1U
                             : 0U;
    menu_active = true;
    keep_panel_awake = true;
    const bool compact = item_count > 7;
    const lv_coord_t row_height = compact ? 15 : 19;
    const lv_coord_t row_gap = compact ? 1 : 2;
    const lv_coord_t first_row_y = compact ? 28 : 36;
    for (size_t index = 0; index < menu_visible_count; ++index) {
        lv_obj_t *row = lv_btn_create(lv_disp_get_scr_act(lv_display));
        menu_rows[index] = row;
        lv_obj_set_size(row, UI_DISPLAY_WIDTH - 12, row_height);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0,
                     first_row_y + (lv_coord_t)index * (row_height + row_gap));
        lv_obj_set_style_radius(row, 0, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 0, LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(row, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_bg_color(row, lv_color_white(),
                                  LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER,
                                LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_pad_left(row, 5, LV_PART_MAIN);
        lv_obj_set_style_pad_right(row, 2, LV_PART_MAIN);
        lv_obj_set_style_pad_top(row, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(row, 0, LV_PART_MAIN);

        lv_obj_t *label = create_label(row, items[index], &pixel_font_1x,
                                       UI_DISPLAY_WIDTH - 24, lv_color_black());
        menu_labels[index] = label;
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    if (footer != NULL) {
        lv_obj_t *footer_label = create_centered_rich_label(
            lv_disp_get_scr_act(lv_display), footer, &pixel_font_1x,
            UI_DISPLAY_WIDTH - 12, lv_color_black());
        lv_obj_align(footer_label, LV_ALIGN_BOTTOM_MID, 0,
                     hint != NULL ? -23 : -2);
    }
    if (hint != NULL) {
        lv_obj_t *hint_label = create_rich_label(
            lv_disp_get_scr_act(lv_display), hint, &pixel_font_1x,
            UI_DISPLAY_WIDTH - 12, lv_color_black());
        lv_obj_align(hint_label, LV_ALIGN_BOTTOM_MID, 0, -2);
    }

    update_visible_menu();
    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_set_menu_selection(unsigned int selected)
{
    if (!initialized || !menu_active || selected >= menu_count) {
        return false;
    }
    const unsigned int previous_selection = menu_selection;
    menu_selection = selected;
    if (previous_selection != menu_selection) {
        ESP_LOGI(TAG, "Menu focus changed: %u -> %u", previous_selection,
                 menu_selection);
    }
    update_visible_menu();
    last_refresh_succeeded = true;
    lv_refr_now(lv_display);
    return last_refresh_succeeded;
}

bool ui_display_update_menu_items(const char *const items[], size_t item_count)
{
    if (!initialized || !menu_active || items == NULL ||
        item_count != menu_count) {
        return false;
    }

    /* Keep the current menu active so changed value labels use partial refresh.
     */
    menu_items = items;
    bool changed = false;
    for (size_t row = 0; row < menu_visible_count; ++row) {
        const size_t item_index = menu_visible_start + row;
        const char *text = items[item_index] != NULL ? items[item_index] : "";
        if (strcmp(lv_label_get_text(menu_labels[row]), text) != 0) {
            lv_label_set_text(menu_labels[row], text);
            changed = true;
        }
    }

    last_refresh_succeeded = true;
    if (changed) {
        lv_refr_now(lv_display);
    }
    return last_refresh_succeeded;
}
