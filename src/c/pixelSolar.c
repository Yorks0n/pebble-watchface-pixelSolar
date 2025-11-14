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
#define SUN_GROUND_ROW (ICON_START_ROW + SUNRISE_ROWS - 1)
#define SUN_TOP_ROW ((ICON_START_ROW < SMALL_HOUR_ROW) ? ICON_START_ROW : SMALL_HOUR_ROW)
#define SUN_ANIM_STEPS (SUN_GROUND_ROW - SUN_TOP_ROW)
#define SUN_ANIM_INTERVAL_MS 80

typedef enum {
  PIXEL_NONE = 0,    // 空
  PIXEL_DIGIT_HOUR,
  PIXEL_DIGIT_MIN,
  PIXEL_DECORATION,
  PIXEL_BACKGROUND
} PixelType;

typedef struct {
  bool      on;
  PixelType type;
  uint8_t   brightness;
  int8_t    anim_phase;
} PixelCell;

typedef enum {
  SunAnimNone,
  SunAnimFalling,
  SunAnimRising
} SunAnimPhase;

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
static PixelCell s_grid[GRID_ROWS][GRID_COLS];
static SunAnimPhase s_sun_anim_phase = SunAnimNone;
static int s_sun_anim_step = 0;
static SunIconType s_next_display_icon = SunIconNone;
static int s_next_display_minutes = -1;
static AppTimer *s_sun_anim_timer = NULL;
static int s_last_auto_anim_second_of_day = -1;

static int prv_minutes_from_tm(const struct tm *time_info);
static void prv_update_sun_display(int current_minutes);
static void prv_refresh_next_event_now(void);
static void prv_request_sun_data(void);
static void prv_maybe_request_sun_data(void);
static void prv_compute_sun_display_for_minutes(int current_minutes, SunIconType *out_icon, int *out_minutes);
static void prv_start_sun_transition_anim(int current_minutes);
static void prv_sun_anim_step_cb(void *context);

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

static void prv_clear_grid(void) {
  for(int row = 0; row < GRID_ROWS; ++row) {
    for(int col = 0; col < GRID_COLS; ++col) {
      PixelCell *cell = &s_grid[row][col];
      cell->on = false;
      cell->type = PIXEL_BACKGROUND;
      cell->brightness = 0;
      cell->anim_phase = 0;
    }
  }
}

static void prv_set_cell(int row, int col, PixelType type, uint8_t brightness) {
  if(row < 0 || row >= GRID_ROWS || col < 0 || col >= GRID_COLS) {
    return;
  }
  PixelCell *cell = &s_grid[row][col];
  cell->on = true;
  cell->type = type;
  cell->brightness = brightness;
  cell->anim_phase = 0;
}

static void prv_plot_digit_to_grid(int digit, int origin_row, int origin_col, PixelType type) {
  if(digit < 0 || digit > 9) {
    return;
  }
  for(int r = 0; r < DIGIT_ROWS; ++r) {
    const uint8_t row_bits = DIGIT_3x7[digit][r];
    for(int c = 0; c < DIGIT_COLS; ++c) {
      const bool bit_on = (row_bits >> (DIGIT_COLS - 1 - c)) & 0x1;
      if(!bit_on) {
        continue;
      }
      const int base_row = origin_row + r * ROW_SCALE;
      const int base_col = origin_col + c * COL_SCALE;
      for(int dy = 0; dy < ROW_SCALE; ++dy) {
        for(int dx = 0; dx < COL_SCALE; ++dx) {
          prv_set_cell(base_row + dy, base_col + dx, type, 255);
        }
      }
    }
  }
}

static void prv_plot_colon_to_grid(int start_col) {
  const int rows[] = {2, 4};
  for(size_t i = 0; i < ARRAY_LENGTH(rows); ++i) {
    const int base_row = DIGIT_ROW_OFFSET + rows[i] * ROW_SCALE;
    for(int dy = 0; dy < ROW_SCALE; ++dy) {
      prv_set_cell(base_row + dy, start_col, PIXEL_DIGIT_HOUR, 255);
    }
  }
}

static void prv_plot_digits(void) {
  const int component_cols = DIGIT_COLS * DIGIT_COUNT + COLON_COLS;
  const int total_gaps = 4 * SYMBOL_GAP;
  const int digit_band_cols = component_cols + total_gaps;
  const int left_margin = (GRID_COLS - digit_band_cols) / 2;

  int col = left_margin;
  prv_plot_digit_to_grid(s_time_digits[0], DIGIT_ROW_OFFSET, col, PIXEL_DIGIT_HOUR);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_plot_digit_to_grid(s_time_digits[1], DIGIT_ROW_OFFSET, col, PIXEL_DIGIT_HOUR);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_plot_colon_to_grid(col);
  col += COLON_COLS + SYMBOL_GAP;

  prv_plot_digit_to_grid(s_time_digits[2], DIGIT_ROW_OFFSET, col, PIXEL_DIGIT_MIN);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_plot_digit_to_grid(s_time_digits[3], DIGIT_ROW_OFFSET, col, PIXEL_DIGIT_MIN);
}

static int prv_anim_vertical_offset(void) {
  if(s_sun_anim_phase == SunAnimFalling) {
    return s_sun_anim_step;
  }
  if(s_sun_anim_phase == SunAnimRising) {
    return SUN_ANIM_STEPS - s_sun_anim_step;
  }
  return 0;
}

static void prv_plot_small_digit(int start_col, int start_row, int digit, PixelType type, int vertical_offset) {
  if(digit < 0 || digit > 9) {
    return;
  }
  for(int row = 0; row < SMALL_DIGIT_ROWS; ++row) {
    const uint8_t bits = SMALL_DIGITS[digit][row];
    for(int col = 0; col < SMALL_DIGIT_COLS; ++col) {
      if(bits & (1 << (SMALL_DIGIT_COLS - 1 - col))) {
        int dest_row = start_row + row + vertical_offset;
        if(dest_row > SUN_GROUND_ROW) {
          dest_row = SUN_GROUND_ROW;
        }
        prv_set_cell(dest_row, start_col + col, type, 255);
      }
    }
  }
}

static void prv_plot_small_digit_pair(int start_col, int start_row, int first_digit, int second_digit, PixelType type, int vertical_offset) {
  prv_plot_small_digit(start_col, start_row, first_digit, type, vertical_offset);
  prv_plot_small_digit(start_col + SMALL_DIGIT_COLS + SMALL_DIGIT_GAP, start_row, second_digit, type, vertical_offset);
}

static void prv_plot_small_time(int start_col, int minutes) {
  if(minutes < 0) {
    return;
  }

  const int hour = minutes / 60;
  const int minute = minutes % 60;

  const int vertical_offset = prv_anim_vertical_offset();

  prv_plot_small_digit_pair(start_col, SMALL_HOUR_ROW, hour / 10, hour % 10, PIXEL_DECORATION, vertical_offset);
  prv_plot_small_digit_pair(start_col, SMALL_MINUTE_ROW, minute / 10, minute % 10, PIXEL_DECORATION, vertical_offset);
}

static void prv_plot_next_sun_icon(void) {
  if(s_display_icon == SunIconNone || s_display_minutes < 0) {
    return;
  }

  const bool draw_sunrise = (s_display_icon == SunIconSunrise);
  const uint16_t *pattern = draw_sunrise ? SUNRISE_PATTERN : SUNSET_PATTERN;
  const int rows = draw_sunrise ? SUNRISE_ROWS : SUNSET_ROWS;

  if(rows <= 0) {
    return;
  }

  const int ground_row_index = rows - 1;

  const int offset = prv_anim_vertical_offset();

  const uint16_t ground_mask = pattern[ground_row_index];
  if(ground_mask) {
    for(int col = 0; col < ICON_COLS; ++col) {
      const uint16_t bit = 1 << (ICON_COLS - 1 - col);
      if(ground_mask & bit) {
        prv_set_cell(ICON_START_ROW + ground_row_index,
            ICON_START_COL + col,
            PIXEL_DECORATION,
            255);
      }
    }
  }

  for(int row = 0; row < ground_row_index; ++row) {
    const uint16_t mask = pattern[row];
    if(mask == 0) {
      continue;
    }

    int dest_row = ICON_START_ROW + row + offset;
    const int max_row = SUN_GROUND_ROW;
    if(dest_row > max_row) {
      dest_row = max_row;
    }

    for(int col = 0; col < ICON_COLS; ++col) {
      const uint16_t bit = 1 << (ICON_COLS - 1 - col);
      if(mask & bit) {
        prv_set_cell(dest_row,
            ICON_START_COL + col,
            PIXEL_DECORATION,
            255);
      }
    }
  }
}

static GColor prv_color_for_cell(int row, const PixelCell *cell) {
  const bool is_top_half = row < TOP_ROWS;
  const GColor background = is_top_half ? GColorWhite : prv_lower_bg_color();
  if(!cell->on) {
    return background;
  }

  switch(cell->type) {
    case PIXEL_DIGIT_HOUR:
    case PIXEL_DIGIT_MIN:
      return prv_digit_color();
    case PIXEL_DECORATION:
      return GColorWhite;
    case PIXEL_BACKGROUND:
    case PIXEL_NONE:
    default:
      return background;
  }
}

static void prv_update_time(const struct tm *tick_time) {
  const int hour = tick_time->tm_hour;
  const int minute = tick_time->tm_min;

  s_time_digits[0] = hour / 10;
  s_time_digits[1] = hour % 10;
  s_time_digits[2] = minute / 10;
  s_time_digits[3] = minute % 10;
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

static void prv_render_grid(GContext *ctx, int origin_x, int origin_y, int cell_size) {
  for(int row = 0; row < GRID_ROWS; ++row) {
    for(int col = 0; col < GRID_COLS; ++col) {
      const PixelCell *cell = &s_grid[row][col];
      const GColor color = prv_color_for_cell(row, cell);
      prv_draw_cell(ctx, origin_x, origin_y, cell_size, col, row, color);
    }
  }
}

static int prv_minutes_from_tm(const struct tm *time_info) {
  if(!time_info) {
    return 0;
  }
  return time_info->tm_hour * 60 + time_info->tm_min;
}

static void prv_compute_sun_display_for_minutes(
    int current_minutes,
    SunIconType *out_icon,
    int *out_minutes) {

  SunIconType icon = SunIconNone;
  int minutes = -1;

  const bool has_sunrise_today = (s_sunrise_minutes >= 0);
  const bool has_sunset_today = (s_sunset_minutes >= 0);
  const bool has_sunrise_tomorrow = (s_sunrise_tomorrow_minutes >= 0);

  if(has_sunrise_today && current_minutes < s_sunrise_minutes) {
    icon = SunIconSunrise;
    minutes = s_sunrise_minutes;
  } else if(has_sunset_today && current_minutes < s_sunset_minutes) {
    icon = SunIconSunset;
    minutes = s_sunset_minutes;
  } else if(has_sunrise_tomorrow) {
    icon = SunIconSunrise;
    minutes = s_sunrise_tomorrow_minutes;
  } else if(has_sunrise_today) {
    icon = SunIconSunrise;
    minutes = s_sunrise_minutes;
  } else if(has_sunset_today) {
    icon = SunIconSunset;
    minutes = s_sunset_minutes;
  }

  if(out_icon) {
    *out_icon = icon;
  }
  if(out_minutes) {
    *out_minutes = minutes;
  }
}

static void prv_update_sun_display(int current_minutes) {
  SunIconType new_icon;
  int new_minutes;
  prv_compute_sun_display_for_minutes(current_minutes, &new_icon, &new_minutes);

  if(new_icon != s_display_icon || new_minutes != s_display_minutes) {
    s_display_icon = new_icon;
    s_display_minutes = new_minutes;
    if(s_grid_layer) {
      layer_mark_dirty(s_grid_layer);
    }
  }
}

static void prv_start_sun_transition_anim(int current_minutes) {
  if(s_sun_anim_phase != SunAnimNone) {
    return;
  }

  prv_compute_sun_display_for_minutes(current_minutes + 1, &s_next_display_icon, &s_next_display_minutes);

  s_sun_anim_phase = SunAnimFalling;
  s_sun_anim_step = 0;

  s_sun_anim_timer = app_timer_register(
      SUN_ANIM_INTERVAL_MS,
      prv_sun_anim_step_cb,
      NULL);
}

static void prv_sun_anim_step_cb(void *context) {
  if(s_sun_anim_phase == SunAnimNone) {
    s_sun_anim_timer = NULL;
    return;
  }

  s_sun_anim_step++;

  if(s_sun_anim_phase == SunAnimFalling) {
    if(s_sun_anim_step >= SUN_ANIM_STEPS) {
      s_display_icon = s_next_display_icon;
      s_display_minutes = s_next_display_minutes;
      s_sun_anim_phase = SunAnimRising;
      s_sun_anim_step = 0;
    }
  } else if(s_sun_anim_phase == SunAnimRising) {
    if(s_sun_anim_step >= SUN_ANIM_STEPS) {
      s_sun_anim_phase = SunAnimNone;
      s_sun_anim_timer = NULL;
      if(s_grid_layer) {
        layer_mark_dirty(s_grid_layer);
      }
      return;
    }
  }

  if(s_grid_layer) {
    layer_mark_dirty(s_grid_layer);
  }

  s_sun_anim_timer = app_timer_register(
      SUN_ANIM_INTERVAL_MS,
      prv_sun_anim_step_cb,
      NULL);
}

static void prv_refresh_next_event_now(void) {
  time_t now = time(NULL);
  struct tm *time_info = localtime(&now);
  if(!time_info) {
    return;
  }

  if(s_sun_anim_phase == SunAnimNone) {
    prv_update_sun_display(prv_minutes_from_tm(time_info));
  }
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

  prv_clear_grid();
  prv_plot_digits();
  prv_plot_small_time(SMALL_TIME_START_COL, s_display_minutes);
  prv_plot_next_sun_icon();
  prv_render_grid(ctx, origin_x, origin_y, cell_size);
  prv_draw_grid_lines(ctx, origin_x, origin_y, cell_size);
}

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  prv_update_time(tick_time);

  const int current_minutes = prv_minutes_from_tm(tick_time);
  const int current_second_of_day =
      tick_time->tm_hour * 3600 + tick_time->tm_min * 60 + tick_time->tm_sec;

  if(s_sun_anim_phase == SunAnimNone) {
    prv_update_sun_display(current_minutes);

    if(s_display_icon != SunIconNone && s_display_minutes >= 0) {
      const bool at_scheduled_time = (current_minutes == s_display_minutes);
      const bool ten_second_tick = (tick_time->tm_sec % 10) == 0 &&
          current_second_of_day != s_last_auto_anim_second_of_day;

      if(ten_second_tick) {
        s_last_auto_anim_second_of_day = current_second_of_day;
      }

      if(at_scheduled_time || ten_second_tick) {
        prv_start_sun_transition_anim(current_minutes);
      }
    }
  }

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
  struct tm *time_info = localtime(&now);
  if(time_info) {
    prv_update_time(time_info);
    prv_update_sun_display(prv_minutes_from_tm(time_info));
  }

  const bool animated = true;
  window_stack_push(s_window, animated);

  tick_timer_service_subscribe(SECOND_UNIT, prv_tick_handler);

  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  app_message_register_outbox_failed(prv_outbox_failed);

  app_message_open(app_message_inbox_size_maximum(), app_message_outbox_size_maximum());
  prv_request_sun_data();
}

static void prv_deinit(void) {
  if(s_sun_anim_timer) {
    app_timer_cancel(s_sun_anim_timer);
    s_sun_anim_timer = NULL;
  }
  tick_timer_service_unsubscribe();
  app_message_deregister_callbacks();
  window_destroy(s_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
}
