#include <pebble.h>
#include "message_keys.auto.h"

#define GRID_COLS 24
#define GRID_ROWS 28
#define TOP_ROWS (GRID_ROWS / 2)

#define DIGIT_COLS 3
#define DIGIT_ROWS 7
#define DIGIT_COUNT 4
#define COLON_COLS 2
#define ROW_SCALE 1
#define COL_SCALE 1
#define DIGIT_ROW_OFFSET ((TOP_ROWS - DIGIT_ROWS) / 2)
#define SYMBOL_GAP 1

#define ICON_COLS 11
#define SUNRISE_ROWS 10
#define SUNSET_ROWS 10
#define ICON_START_COL 1
#define ICON_START_ROW (GRID_ROWS - SUNRISE_ROWS - 2)

#define SMALL_DIGIT_COLS 3
#define SMALL_DIGIT_ROWS 5
#define SMALL_DIGIT_GAP 1
#define SMALL_BLOCK_GAP 1
#define SMALL_TIME_COLS (SMALL_DIGIT_COLS * 2 + SMALL_DIGIT_GAP)
#define SMALL_TIME_START_COL (GRID_COLS - SMALL_TIME_COLS - 3)
#define SMALL_HOUR_ROW (TOP_ROWS + 1)
#define SMALL_MINUTE_ROW (SMALL_HOUR_ROW + SMALL_DIGIT_ROWS + SMALL_BLOCK_GAP)

#define SUN_REQUEST_INTERVAL_MIN 60

typedef enum {
  SunIconNone,
  SunIconSunrise,
  SunIconSunset,
} SunIconType;

static Window *s_window;
static Layer *s_grid_layer;
static int s_time_digits[DIGIT_COUNT];
static int s_sunrise_minutes = -1;
static int s_sunset_minutes = -1;
static int s_sunrise_tomorrow_minutes = -1;
static SunIconType s_display_icon = SunIconNone;
static int s_display_minutes = -1;
static time_t s_last_sun_request = 0;

static int prv_minutes_from_tm(const struct tm *time_info);
static void prv_update_sun_display(int current_minutes);
static void prv_refresh_next_event_now(void);
static void prv_request_sun_data(void);
static void prv_maybe_request_sun_data(void);

// 3x5 digits for compact sunrise/sunset times
static const uint8_t SMALL_DIGITS[10][SMALL_DIGIT_ROWS] = {
  // 0
  {0b111, 0b101, 0b101, 0b101, 0b111},
  // 1
  {0b010, 0b110, 0b010, 0b010, 0b111},
  // 2
  {0b111, 0b001, 0b111, 0b100, 0b111},
  // 3
  {0b111, 0b001, 0b111, 0b001, 0b111},
  // 4
  {0b101, 0b101, 0b111, 0b001, 0b001},
  // 5
  {0b111, 0b100, 0b111, 0b001, 0b111},
  // 6
  {0b111, 0b100, 0b111, 0b101, 0b111},
  // 7
  {0b111, 0b001, 0b010, 0b010, 0b010},
  // 8
  {0b111, 0b101, 0b111, 0b101, 0b111},
  // 9
  {0b111, 0b101, 0b111, 0b001, 0b111},
};

// pixel art lifted from sunrise_sunset.png (1 bits mark lit cells)
static const uint16_t SUNRISE_PATTERN[SUNRISE_ROWS] = {
  0x0,
  0x20,
  0x70,
  0xA8,
  0x20,
  0x0,
  0x272,
  0x88,
  0x104,
  0x7FF,
};

static const uint16_t SUNSET_PATTERN[SUNSET_ROWS] = {
  0x0,
  0x20,
  0xA8,
  0x70,
  0x20,
  0x0,
  0x272,
  0x88,
  0x104,
  0x7FF,
};

// 3x7 slim dot-matrix digits（每行仅使用低 3 位；1=填充，0=留白）
static const uint8_t DIGIT_3x7[10][DIGIT_ROWS] = {
  // 0
  {0b111, 0b101, 0b101, 0b101, 0b101, 0b101, 0b111},
  // 1
  {0b010, 0b110, 0b010, 0b010, 0b010, 0b010, 0b111},
  // 2
  {0b111, 0b001, 0b001, 0b111, 0b100, 0b100, 0b111},
  // 3
  {0b111, 0b001, 0b001, 0b111, 0b001, 0b001, 0b111},
  // 4
  {0b101, 0b101, 0b101, 0b111, 0b001, 0b001, 0b001},
  // 5
  {0b111, 0b100, 0b100, 0b111, 0b001, 0b001, 0b111},
  // 6
  {0b111, 0b100, 0b100, 0b111, 0b101, 0b101, 0b111},
  // 7
  {0b111, 0b001, 0b001, 0b001, 0b001, 0b001, 0b001},
  // 8
  {0b111, 0b101, 0b101, 0b111, 0b101, 0b101, 0b111},
  // 9
  {0b111, 0b101, 0b101, 0b111, 0b001, 0b001, 0b111},
};

static GColor prv_lower_bg_color(void) {
#if defined(PBL_COLOR)
  return GColorFromRGB(30, 30, 30);
#else
  return GColorBlack;
#endif
}

static GColor prv_digit_color(void) {
#if defined(PBL_COLOR)
  return GColorFromRGB(40, 40, 40);
#else
  return GColorBlack;
#endif
}

static void prv_update_time(const struct tm *tick_time) {
  const int hour = tick_time->tm_hour;
  const int minute = tick_time->tm_min;

  s_time_digits[0] = hour / 10;
  s_time_digits[1] = hour % 10;
  s_time_digits[2] = minute / 10;
  s_time_digits[3] = minute % 10;

  prv_update_sun_display(prv_minutes_from_tm(tick_time));
}

static void prv_draw_cell(GContext *ctx, int origin_x, int origin_y, int cell_size, int col, int row, GColor color) {
  const GRect rect = GRect(origin_x + col * cell_size, origin_y + row * cell_size, cell_size, cell_size);
  graphics_context_set_fill_color(ctx, color);
  graphics_fill_rect(ctx, rect, 0, GCornerNone);
}

static void prv_draw_grid_lines(GContext *ctx, int origin_x, int origin_y, int cell_size) {
  const int grid_width = GRID_COLS * cell_size;
  const int grid_height = GRID_ROWS * cell_size;

  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 1);

  for(int col = 0; col <= GRID_COLS; ++col) {
    const int x = origin_x + col * cell_size;
    graphics_draw_line(ctx, GPoint(x, origin_y), GPoint(x, origin_y + grid_height));
  }

  for(int row = 0; row <= GRID_ROWS; ++row) {
    const int y = origin_y + row * cell_size;
    graphics_draw_line(ctx, GPoint(origin_x, y), GPoint(origin_x + grid_width, y));
  }
}

static void prv_draw_digit(GContext *ctx, int origin_x, int origin_y, int cell_size, int start_col, int digit, GColor color) {
  if(digit < 0 || digit > 9) {
    return;
  }
  for(int row = 0; row < DIGIT_ROWS; ++row) {
    const uint8_t bits = DIGIT_3x7[digit][row];
    for(int col = 0; col < DIGIT_COLS; ++col) {
      if(bits & (1 << (DIGIT_COLS - 1 - col))) {
        for(int dy = 0; dy < ROW_SCALE; ++dy) {
          for(int dx = 0; dx < COL_SCALE; ++dx) {
            prv_draw_cell(ctx, origin_x, origin_y, cell_size,
                start_col + col * COL_SCALE + dx,
                DIGIT_ROW_OFFSET + row * ROW_SCALE + dy,
                color);
          }
        }
      }
    }
  }
}

static void prv_draw_colon(GContext *ctx, int origin_x, int origin_y, int cell_size, int start_col, GColor color) {
  // 单列冒号：在 5x7 框的行 2 和行 4 处各画 1 列，符合参考图“细点”风格
  const int rows[] = {2, 4};
  for (size_t i = 0; i < ARRAY_LENGTH(rows); ++i) {
    const int base_row = rows[i];
    for (int dy = 0; dy < ROW_SCALE; ++dy) {
      prv_draw_cell(ctx, origin_x, origin_y, cell_size,
          start_col,                       // 仅 1 列
          DIGIT_ROW_OFFSET + base_row * ROW_SCALE + dy,
          color);
    }
  }
}

static void prv_draw_digits(GContext *ctx, int origin_x, int origin_y, int cell_size) {
  const GColor color = prv_digit_color();
  const int component_cols = DIGIT_COLS * DIGIT_COUNT + COLON_COLS;
  const int total_gaps = 4 * SYMBOL_GAP; // between each symbol
  const int digit_band_cols = component_cols + total_gaps;
  const int left_margin = (GRID_COLS - digit_band_cols) / 2;

  int col = left_margin;
  prv_draw_digit(ctx, origin_x, origin_y, cell_size, col, s_time_digits[0], color);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_draw_digit(ctx, origin_x, origin_y, cell_size, col, s_time_digits[1], color);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_draw_colon(ctx, origin_x, origin_y, cell_size, col, color);
  col += COLON_COLS + SYMBOL_GAP;

  prv_draw_digit(ctx, origin_x, origin_y, cell_size, col, s_time_digits[2], color);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_draw_digit(ctx, origin_x, origin_y, cell_size, col, s_time_digits[3], color);
}

static void prv_draw_small_digit(GContext *ctx, int origin_x, int origin_y, int cell_size,
    int start_col, int start_row, int digit, GColor color) {
  if(digit < 0 || digit > 9) {
    return;
  }
  for(int row = 0; row < SMALL_DIGIT_ROWS; ++row) {
    const uint8_t bits = SMALL_DIGITS[digit][row];
    for(int col = 0; col < SMALL_DIGIT_COLS; ++col) {
      if(bits & (1 << (SMALL_DIGIT_COLS - 1 - col))) {
        prv_draw_cell(ctx, origin_x, origin_y, cell_size,
            start_col + col,
            start_row + row,
            color);
      }
    }
  }
}

static void prv_draw_small_digit_pair(GContext *ctx, int origin_x, int origin_y, int cell_size,
    int start_col, int start_row, int first_digit, int second_digit, GColor color) {
  prv_draw_small_digit(ctx, origin_x, origin_y, cell_size, start_col, start_row, first_digit, color);
  prv_draw_small_digit(ctx, origin_x, origin_y, cell_size,
      start_col + SMALL_DIGIT_COLS + SMALL_DIGIT_GAP, start_row, second_digit, color);
}

static void prv_draw_small_time(GContext *ctx, int origin_x, int origin_y, int cell_size,
    int start_col, int minutes, GColor color) {
  if(minutes < 0) {
    return;
  }

  const int hour = minutes / 60;
  const int minute = minutes % 60;

  prv_draw_small_digit_pair(ctx, origin_x, origin_y, cell_size,
      start_col, SMALL_HOUR_ROW, hour / 10, hour % 10, color);

  prv_draw_small_digit_pair(ctx, origin_x, origin_y, cell_size,
      start_col, SMALL_MINUTE_ROW, minute / 10, minute % 10, color);
}

static void prv_draw_icon_rows(GContext *ctx, int origin_x, int origin_y, int cell_size,
    int start_col, int start_row, const uint16_t *rows, int row_count, GColor color) {
  for(int row = 0; row < row_count; ++row) {
    const uint16_t mask = rows[row];
    if(mask == 0) {
      continue;
    }
    for(int col = 0; col < ICON_COLS; ++col) {
      const uint16_t bit = 1 << (ICON_COLS - 1 - col);
      if(mask & bit) {
        prv_draw_cell(ctx, origin_x, origin_y, cell_size, start_col + col, start_row + row, color);
      }
    }
  }
}

static void prv_draw_next_sun_icon(GContext *ctx, int origin_x, int origin_y, int cell_size) {
  if(s_display_icon == SunIconNone || s_display_minutes < 0) {
    return;
  }
  const bool draw_sunrise = (s_display_icon == SunIconSunrise);
  const uint16_t *pattern = draw_sunrise ? SUNRISE_PATTERN : SUNSET_PATTERN;
  const int rows = draw_sunrise ? SUNRISE_ROWS : SUNSET_ROWS;
  prv_draw_icon_rows(ctx, origin_x, origin_y, cell_size,
      ICON_START_COL, ICON_START_ROW, pattern, rows, GColorWhite);
}

static int prv_minutes_from_tm(const struct tm *time_info) {
  if(!time_info) {
    return 0;
  }
  return time_info->tm_hour * 60 + time_info->tm_min;
}

static void prv_update_sun_display(int current_minutes) {
  SunIconType new_icon = SunIconNone;
  int new_minutes = -1;

  const bool has_sunrise_today = (s_sunrise_minutes >= 0);
  const bool has_sunset_today = (s_sunset_minutes >= 0);
  const bool has_sunrise_tomorrow = (s_sunrise_tomorrow_minutes >= 0);

  if(has_sunrise_today && current_minutes < s_sunrise_minutes) {
    new_icon = SunIconSunrise;
    new_minutes = s_sunrise_minutes;
  } else if(has_sunset_today && current_minutes < s_sunset_minutes) {
    new_icon = SunIconSunset;
    new_minutes = s_sunset_minutes;
  } else if(has_sunrise_tomorrow) {
    new_icon = SunIconSunrise;
    new_minutes = s_sunrise_tomorrow_minutes;
  } else if(has_sunrise_today) {
    new_icon = SunIconSunrise;
    new_minutes = s_sunrise_minutes;
  } else if(has_sunset_today) {
    new_icon = SunIconSunset;
    new_minutes = s_sunset_minutes;
  }

  if(new_icon != s_display_icon || new_minutes != s_display_minutes) {
    s_display_icon = new_icon;
    s_display_minutes = new_minutes;
    if(s_grid_layer) {
      layer_mark_dirty(s_grid_layer);
    }
  }
}

static void prv_refresh_next_event_now(void) {
  time_t now = time(NULL);
  prv_update_sun_display(prv_minutes_from_tm(localtime(&now)));
}

static int prv_sanitize_minutes(int minutes) {
  if(minutes < 0 || minutes >= 24 * 60) {
    return -1;
  }
  return minutes;
}

static void prv_request_sun_data(void) {
  DictionaryIterator *iter = NULL;
  const AppMessageResult begin_result = app_message_outbox_begin(&iter);
  if(begin_result != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox begin failed: %d", begin_result);
    return;
  }

  const int32_t request_value = 1;
  dict_write_int(iter, MESSAGE_KEY_RequestSunData, &request_value, sizeof(request_value), true);

  const AppMessageResult send_result = app_message_outbox_send();
  if(send_result != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox send failed: %d", send_result);
    return;
  }

  s_last_sun_request = time(NULL);
}

static void prv_maybe_request_sun_data(void) {
  const time_t now = time(NULL);
  if(s_last_sun_request == 0 || (now - s_last_sun_request) >= SUN_REQUEST_INTERVAL_MIN * 60) {
    prv_request_sun_data();
  }
}

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  bool updated = false;

  Tuple *sunrise = dict_find(iter, MESSAGE_KEY_SunriseMinutes);
  if(sunrise) {
    s_sunrise_minutes = prv_sanitize_minutes((int)sunrise->value->int32);
    updated = true;
  }

  Tuple *sunset = dict_find(iter, MESSAGE_KEY_SunsetMinutes);
  if(sunset) {
    s_sunset_minutes = prv_sanitize_minutes((int)sunset->value->int32);
    updated = true;
  }

  Tuple *sunrise_tomorrow = dict_find(iter, MESSAGE_KEY_SunriseTomorrowMinutes);
  if(sunrise_tomorrow) {
    s_sunrise_tomorrow_minutes = prv_sanitize_minutes((int)sunrise_tomorrow->value->int32);
    updated = true;
  }

  if(updated) {
    prv_refresh_next_event_now();
    if(s_grid_layer) {
      layer_mark_dirty(s_grid_layer);
    }
  }
}

static void prv_inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Inbox dropped: %d", reason);
}

static void prv_outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Outbox failed: %d", reason);
}

static void prv_grid_update_proc(Layer *layer, GContext *ctx) {
  const GRect bounds = layer_get_bounds(layer);
  const int cell_width = bounds.size.w / GRID_COLS;
  const int cell_height = bounds.size.h / GRID_ROWS;
  const int cell_size = cell_width < cell_height ? cell_width : cell_height;
  if(cell_size <= 0) {
    return;
  }

  const int grid_width = GRID_COLS * cell_size;
  const int grid_height = GRID_ROWS * cell_size;
  const int origin_x = (bounds.size.w - grid_width) / 2;
  const int origin_y = (bounds.size.h - grid_height) / 2;

  graphics_context_set_antialiased(ctx, false);

  for(int row = 0; row < GRID_ROWS; ++row) {
    const bool is_top_half = row < TOP_ROWS;
    const GColor bg = is_top_half ? GColorWhite : prv_lower_bg_color();
    for(int col = 0; col < GRID_COLS; ++col) {
      prv_draw_cell(ctx, origin_x, origin_y, cell_size, col, row, bg);
    }
  }

  prv_draw_digits(ctx, origin_x, origin_y, cell_size);
  const GColor info_color = GColorWhite;
  prv_draw_small_time(ctx, origin_x, origin_y, cell_size,
      SMALL_TIME_START_COL, s_display_minutes, info_color);
  prv_draw_next_sun_icon(ctx, origin_x, origin_y, cell_size);
  prv_draw_grid_lines(ctx, origin_x, origin_y, cell_size);
}

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  prv_update_time(tick_time);
  if(s_grid_layer) {
    layer_mark_dirty(s_grid_layer);
  }
  prv_maybe_request_sun_data();
}

static void prv_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  const GRect bounds = layer_get_bounds(window_layer);

  s_grid_layer = layer_create(bounds);
  layer_set_update_proc(s_grid_layer, prv_grid_update_proc);
  layer_add_child(window_layer, s_grid_layer);
}

static void prv_window_unload(Window *window) {
  layer_destroy(s_grid_layer);
  s_grid_layer = NULL;
}

static void prv_init(void) {
  s_window = window_create();
  window_set_background_color(s_window, GColorBlack);
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = prv_window_load,
    .unload = prv_window_unload,
  });

  const time_t now = time(NULL);
  prv_update_time(localtime(&now));

  const bool animated = true;
  window_stack_push(s_window, animated);

  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_handler);

  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  app_message_register_outbox_failed(prv_outbox_failed);

  app_message_open(app_message_inbox_size_maximum(), app_message_outbox_size_maximum());
  prv_request_sun_data();
}

static void prv_deinit(void) {
  tick_timer_service_unsubscribe();
  app_message_deregister_callbacks();
  window_destroy(s_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
}
