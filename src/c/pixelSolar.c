#include <pebble.h>
#include "message_keys.auto.h"

#define M_PI_D 3.14159265358979323846
#define M_PI_2_D 1.57079632679489661923

// Rectangular grid constants (aplite/basalt/diorite/emery/flint)
#define RECT_GRID_COLS 24
#define RECT_GRID_ROWS 28
#define RECT_TOP_ROWS (RECT_GRID_ROWS / 2)

// Main pixel digits (3x7)
#define DIGIT_COLS 3
#define DIGIT_ROWS 7
#define DIGIT_COUNT 4
#define SYMBOL_GAP 1

// Sunrise/sunset pixel icon (11x10, row 0 is blank padding)
#define ICON_COLS 11
#define ICON_ROWS 10

// Small stacked sunrise/sunset digits (3x5)
#define SMALL_DIGIT_COLS 3
#define SMALL_DIGIT_ROWS 5
#define SMALL_DIGIT_GAP 1
#define SMALL_BLOCK_GAP 1
#define SMALL_TIME_COLS (SMALL_DIGIT_COLS * 2 + SMALL_DIGIT_GAP)
#define SMALL_TIME_ROWS (SMALL_DIGIT_ROWS * 2 + SMALL_BLOCK_GAP)

// Animation & refresh intervals
#define SUN_ANIM_STEPS (ICON_ROWS - 1)
#define SUN_ANIM_INTERVAL_MS 80
#define SUN_REQUEST_INTERVAL_SEC (6 * SECONDS_PER_HOUR)
#define SUN_RETRY_INTERVAL_SEC (15 * SECONDS_PER_MINUTE)
#define LOCATION_CHANGE_THRESHOLD_E6 5000  // ~0.005 deg (~550 m)

// Persist keys (preserve keys 1 & 2 for backwards compatibility)
#define PERSIST_KEY_LATITUDE_E6 1
#define PERSIST_KEY_LONGITUDE_E6 2

// Solar calculation constants (Mourner SunCalc algorithm)
#define DEG_TO_RAD (M_PI_D / 180.0)
#define OBLIQUITY (DEG_TO_RAD * 23.4397)
#define J1970 2440588.0
#define J2000 2451545.0
#define J0 0.0009
#define SOLAR_ALTITUDE_DEG (-0.833)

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

typedef struct {
  int cell_size;
  int origin_x;
  int origin_y;
  int cols;
  int top_rows;
  int digit_row;
  int digit_start_col;
  int colon_cols;
  int icon_start_col;
  int icon_start_row;
  int icon_ground_row;
  int small_time_col;
  int small_hour_row;
  int small_minute_row;
  int small_ground_row;
  GRect top_bg_rect;
  bool full_bleed_top;
} GridLayout;

static Window *s_window;
static Layer *s_grid_layer;
static GridLayout s_layout;

static uint8_t s_time_digits[DIGIT_COUNT];
static int s_sunrise_minutes = -1;
static int s_sunset_minutes = -1;
static int s_sunrise_tomorrow_minutes = -1;
static SunIconType s_display_icon = SunIconNone;
static int s_display_minutes = -1;

static SunAnimPhase s_sun_anim_phase = SunAnimNone;
static int s_sun_anim_step = 0;
static SunIconType s_next_display_icon = SunIconNone;
static int s_next_display_minutes = -1;
static AppTimer *s_sun_anim_timer = NULL;

static int32_t s_latitude_e6 = 0;
static int32_t s_longitude_e6 = 0;
static bool s_has_location = false;
static time_t s_last_sun_request = 0;

// 3x5 digits for compact sunrise/sunset times
static const uint8_t SMALL_DIGITS[10][SMALL_DIGIT_ROWS] = {
  {0b111, 0b101, 0b101, 0b101, 0b111},  // 0
  {0b010, 0b110, 0b010, 0b010, 0b111},  // 1
  {0b111, 0b001, 0b111, 0b100, 0b111},  // 2
  {0b111, 0b001, 0b111, 0b001, 0b111},  // 3
  {0b101, 0b101, 0b111, 0b001, 0b001},  // 4
  {0b111, 0b100, 0b111, 0b001, 0b111},  // 5
  {0b111, 0b100, 0b111, 0b101, 0b111},  // 6
  {0b111, 0b001, 0b010, 0b010, 0b010},  // 7
  {0b111, 0b101, 0b111, 0b101, 0b111},  // 8
  {0b111, 0b101, 0b111, 0b001, 0b111},  // 9
};

// 11x10 sunrise/sunset pixel art (1 bits mark lit cells)
static const uint16_t SUNRISE_PATTERN[ICON_ROWS] = {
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

static const uint16_t SUNSET_PATTERN[ICON_ROWS] = {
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

// 3x7 slim dot-matrix digits (low 3 bits per row; 1=filled)
static const uint8_t DIGIT_3x7[10][DIGIT_ROWS] = {
  {0b111, 0b101, 0b101, 0b101, 0b101, 0b101, 0b111},  // 0
  {0b010, 0b110, 0b010, 0b010, 0b010, 0b010, 0b111},  // 1
  {0b111, 0b001, 0b001, 0b111, 0b100, 0b100, 0b111},  // 2
  {0b111, 0b001, 0b001, 0b111, 0b001, 0b001, 0b111},  // 3
  {0b101, 0b101, 0b101, 0b111, 0b001, 0b001, 0b001},  // 4
  {0b111, 0b100, 0b100, 0b111, 0b001, 0b001, 0b111},  // 5
  {0b111, 0b100, 0b100, 0b111, 0b101, 0b101, 0b111},  // 6
  {0b111, 0b001, 0b001, 0b001, 0b001, 0b001, 0b001},  // 7
  {0b111, 0b101, 0b101, 0b111, 0b101, 0b101, 0b111},  // 8
  {0b111, 0b101, 0b101, 0b111, 0b001, 0b001, 0b111},  // 9
};

static void prv_sun_anim_step_cb(void *context);
static void prv_refresh_next_event_now(void);

// ---------------------------------------------------------------------------
// Fast math helpers using Pebble's built-in trig lookup tables (no libm)
// ---------------------------------------------------------------------------

static double prv_fabs(double x) {
  return (x < 0.0) ? -x : x;
}

static double prv_round(double x) {
  return (x >= 0.0) ? (double)(int32_t)(x + 0.5) : (double)(int32_t)(x - 0.5);
}

static double prv_sin_rad(double rad) {
  const int32_t angle = (int32_t)(rad * ((double)TRIG_MAX_ANGLE / (2.0 * M_PI_D)));
  return (double)sin_lookup(angle) / (double)TRIG_MAX_RATIO;
}

static double prv_cos_rad(double rad) {
  const int32_t angle = (int32_t)(rad * ((double)TRIG_MAX_ANGLE / (2.0 * M_PI_D)));
  return (double)cos_lookup(angle) / (double)TRIG_MAX_RATIO;
}

static double prv_sqrt(double x) {
  if(x <= 0.0) {
    return 0.0;
  }
  double guess = (x > 1.0) ? x : 1.0;
  for(int i = 0; i < 7; ++i) {
    guess = 0.5 * (guess + x / guess);
  }
  return guess;
}

static double prv_asin(double x) {
  if(x > 1.0) {
    x = 1.0;
  } else if(x < -1.0) {
    x = -1.0;
  }
  const double abs_x = prv_fabs(x);
  const double c1 = 1.5707288;
  const double c2 = -0.2121144;
  const double c3 = 0.0742610;
  const double c4 = -0.0187293;
  const double res = M_PI_2_D - prv_sqrt(1.0 - abs_x) *
                     (c1 + abs_x * (c2 + abs_x * (c3 + c4 * abs_x)));
  return (x >= 0.0) ? res : -res;
}

static double prv_acos(double x) {
  return M_PI_2_D - prv_asin(x);
}

// ---------------------------------------------------------------------------
// Solar sunrise/sunset calculation
// ---------------------------------------------------------------------------

static int prv_minutes_from_tm(const struct tm *time_info) {
  if(!time_info) {
    return -1;
  }
  return time_info->tm_hour * 60 + time_info->tm_min;
}

static int prv_sanitize_minutes(int minutes) {
  if(minutes < 0 || minutes >= 24 * 60) {
    return -1;
  }
  return minutes;
}

static double prv_to_julian(time_t timestamp) {
  return ((double)timestamp / SECONDS_PER_DAY) - 0.5 + J1970;
}

static time_t prv_from_julian(double j) {
  const double seconds = (j + 0.5 - J1970) * SECONDS_PER_DAY;
  if(seconds < 0.0) {
    return 0;
  }
  return (time_t)seconds;
}

static bool prv_calculate_sun_times_for_timestamp(
    time_t timestamp,
    double latitude_deg,
    double longitude_deg,
    int *out_sunrise_minutes,
    int *out_sunset_minutes) {

  const double lw = DEG_TO_RAD * -longitude_deg;
  const double phi = DEG_TO_RAD * latitude_deg;
  const double d = prv_to_julian(timestamp) - J2000;
  const double n = prv_round(d - J0 - lw / (2.0 * M_PI_D));
  const double ds = J0 + lw / (2.0 * M_PI_D) + n;
  const double M = DEG_TO_RAD * (357.5291 + 0.98560028 * ds);
  const double C = DEG_TO_RAD * (1.9148 * prv_sin_rad(M) +
                                 0.02 * prv_sin_rad(2.0 * M) +
                                 0.0003 * prv_sin_rad(3.0 * M));
  const double L = M + C + DEG_TO_RAD * 102.9372 + M_PI_D;
  const double dec = prv_asin(prv_sin_rad(OBLIQUITY) * prv_sin_rad(L));

  const double cos_h = (prv_sin_rad(DEG_TO_RAD * SOLAR_ALTITUDE_DEG) -
                        prv_sin_rad(phi) * prv_sin_rad(dec)) /
                       (prv_cos_rad(phi) * prv_cos_rad(dec));
  if(cos_h < -1.0 || cos_h > 1.0) {
    // Polar day or polar night
    return false;
  }

  const double w = prv_acos(cos_h);
  const double transit_corr = 0.0053 * prv_sin_rad(M) - 0.0069 * prv_sin_rad(2.0 * L);
  const double Jrise = J2000 + (J0 + (-w + lw) / (2.0 * M_PI_D) + n) + transit_corr;
  const double Jset = J2000 + (J0 + (w + lw) / (2.0 * M_PI_D) + n) + transit_corr;

  if(out_sunrise_minutes) {
    const time_t sunrise_time = prv_from_julian(Jrise);
    struct tm *sunrise_tm = localtime(&sunrise_time);
    *out_sunrise_minutes = sunrise_tm ? prv_minutes_from_tm(sunrise_tm) : -1;
  }

  if(out_sunset_minutes) {
    const time_t sunset_time = prv_from_julian(Jset);
    struct tm *sunset_tm = localtime(&sunset_time);
    *out_sunset_minutes = sunset_tm ? prv_minutes_from_tm(sunset_tm) : -1;
  }

  return true;
}

static void prv_recompute_sun_times_now(void) {
  if(!s_has_location) {
    s_sunrise_minutes = -1;
    s_sunset_minutes = -1;
    s_sunrise_tomorrow_minutes = -1;
    return;
  }

  // Anchor to local noon so the Julian cycle always selects today and tomorrow cleanly.
  const time_t today_noon = time_start_of_today() + 12 * SECONDS_PER_HOUR;
  const time_t tomorrow_noon = today_noon + SECONDS_PER_DAY;

  const double latitude = (double)s_latitude_e6 / 1000000.0;
  const double longitude = (double)s_longitude_e6 / 1000000.0;

  int sunrise_today = -1;
  int sunset_today = -1;
  if(prv_calculate_sun_times_for_timestamp(today_noon, latitude, longitude,
                                           &sunrise_today, &sunset_today)) {
    s_sunrise_minutes = prv_sanitize_minutes(sunrise_today);
    s_sunset_minutes = prv_sanitize_minutes(sunset_today);
  }

  int sunrise_tomorrow = -1;
  if(prv_calculate_sun_times_for_timestamp(tomorrow_noon, latitude, longitude,
                                           &sunrise_tomorrow, NULL)) {
    s_sunrise_tomorrow_minutes = prv_sanitize_minutes(sunrise_tomorrow);
  }

  prv_refresh_next_event_now();
}

// ---------------------------------------------------------------------------
// Sun display & transition animation state
// ---------------------------------------------------------------------------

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

static void prv_refresh_next_event_now(void) {
  const time_t now = time(NULL);
  struct tm *time_info = localtime(&now);
  if(!time_info) {
    return;
  }

  if(s_sun_anim_phase == SunAnimNone) {
    prv_update_sun_display(prv_minutes_from_tm(time_info));
  }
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

static void prv_start_sun_transition_anim(int current_minutes) {
  if(s_sun_anim_phase != SunAnimNone) {
    return;
  }

  prv_compute_sun_display_for_minutes(current_minutes + 1,
                                      &s_next_display_icon,
                                      &s_next_display_minutes);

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

// ---------------------------------------------------------------------------
// Layout & minimal-overdraw grid rendering
// ---------------------------------------------------------------------------

static void prv_compute_layout(Layer *layer) {
  if(!layer) {
    return;
  }

#if defined(PBL_ROUND)
  const GRect bounds = layer_get_bounds(layer);
  const int diameter = (bounds.size.w < bounds.size.h) ? bounds.size.w : bounds.size.h;
  const int cell_size = diameter / 32;  // 8px on gabbro (260x260), 5px on chalk (180x180)
  if(cell_size <= 0) {
    s_layout.cell_size = 0;
    return;
  }

  const int center_x = bounds.origin.x + bounds.size.w / 2;
  const int center_y = bounds.origin.y + bounds.size.h / 2;

  // Align an odd center column directly on center_x, and the equator directly on center_y.
  const int half_cols = (bounds.size.w / 2) / cell_size + 1;
  const int total_cols = half_cols * 2 + 1;
  const int center_col = half_cols;
  const int top_rows = (center_y - bounds.origin.y + cell_size - 1) / cell_size;

  s_layout.cell_size = cell_size;
  s_layout.origin_x = center_x - (cell_size / 2) - center_col * cell_size;
  s_layout.origin_y = center_y - top_rows * cell_size;
  s_layout.cols = total_cols;
  s_layout.top_rows = top_rows;

  // Symmetric 17-col HH:MM (1-col colon centered exactly on center_col), 2 rows above equator.
  s_layout.colon_cols = 1;
  s_layout.digit_start_col = center_col - 8;
  s_layout.digit_row = top_rows - DIGIT_ROWS - 2;

  // Lower semicircle: sun icon (11x9 visible) on left, stacked HH/MM (7x11) on right.
  // Small time right-aligns with the main minutes digits (center_col + 2 .. center_col + 8),
  // balancing bezel clearance symmetrically along the circular arc.
  s_layout.icon_start_col = center_col - 11;
  s_layout.icon_start_row = top_rows;  // row 0 of icon pattern is blank -> visible at top_rows + 1
  s_layout.icon_ground_row = s_layout.icon_start_row + ICON_ROWS - 1;
  s_layout.small_time_col = center_col + 2;
  s_layout.small_hour_row = top_rows + 1;
  s_layout.small_minute_row = s_layout.small_hour_row + SMALL_DIGIT_ROWS + SMALL_BLOCK_GAP;
  s_layout.small_ground_row = s_layout.small_minute_row + SMALL_DIGIT_ROWS - 1;

  s_layout.top_bg_rect = GRect(bounds.origin.x, bounds.origin.y,
                               bounds.size.w, center_y - bounds.origin.y);
  s_layout.full_bleed_top = true;
#else
#if !defined(PBL_PLATFORM_APLITE)
  const GRect bounds = layer_get_unobstructed_bounds(layer);
#else
  const GRect bounds = layer_get_bounds(layer);
#endif
  const int cell_w = bounds.size.w / RECT_GRID_COLS;
  const int cell_h = bounds.size.h / RECT_GRID_ROWS;
  const int cell_size = (cell_w < cell_h) ? cell_w : cell_h;
  if(cell_size <= 0) {
    s_layout.cell_size = 0;
    return;
  }

  const int grid_w = RECT_GRID_COLS * cell_size;
  const int grid_h = RECT_GRID_ROWS * cell_size;

  s_layout.cell_size = cell_size;
  s_layout.origin_x = bounds.origin.x + (bounds.size.w - grid_w) / 2;
  s_layout.origin_y = bounds.origin.y + (bounds.size.h - grid_h) / 2;
  s_layout.cols = RECT_GRID_COLS;
  s_layout.top_rows = RECT_TOP_ROWS;

  s_layout.colon_cols = 2;
  const int digit_band_cols = DIGIT_COLS * DIGIT_COUNT + s_layout.colon_cols + 4 * SYMBOL_GAP;
  s_layout.digit_start_col = (RECT_GRID_COLS - digit_band_cols) / 2;
  s_layout.digit_row = (RECT_TOP_ROWS - DIGIT_ROWS) / 2;

  s_layout.icon_start_col = 1;
  s_layout.icon_start_row = RECT_GRID_ROWS - ICON_ROWS - 2;
  s_layout.icon_ground_row = s_layout.icon_start_row + ICON_ROWS - 1;
  s_layout.small_time_col = RECT_GRID_COLS - SMALL_TIME_COLS - 3;
  s_layout.small_hour_row = RECT_TOP_ROWS + 1;
  s_layout.small_minute_row = s_layout.small_hour_row + SMALL_DIGIT_ROWS + SMALL_BLOCK_GAP;
  s_layout.small_ground_row = s_layout.icon_ground_row;

  s_layout.top_bg_rect = GRect(s_layout.origin_x, s_layout.origin_y,
                               grid_w, RECT_TOP_ROWS * cell_size);
  s_layout.full_bleed_top = false;
#endif
}

static inline void prv_fill_cell_inner(GContext *ctx, int col, int row) {
  const int s = s_layout.cell_size;
  const int inner = (s > 1) ? (s - 1) : 1;
  graphics_fill_rect(ctx,
                     GRect(s_layout.origin_x + col * s + 1,
                           s_layout.origin_y + row * s + 1,
                           inner,
                           inner),
                     0,
                     GCornerNone);
}

static void prv_draw_main_digit(GContext *ctx, int digit, int origin_row, int origin_col) {
  if(digit < 0 || digit > 9) {
    return;
  }
  for(int r = 0; r < DIGIT_ROWS; ++r) {
    const uint8_t bits = DIGIT_3x7[digit][r];
    for(int c = 0; c < DIGIT_COLS; ++c) {
      if((bits >> (DIGIT_COLS - 1 - c)) & 0x1) {
        prv_fill_cell_inner(ctx, origin_col + c, origin_row + r);
      }
    }
  }
}

static void prv_draw_main_time(GContext *ctx) {
  graphics_context_set_fill_color(ctx, GColorBlack);

  int col = s_layout.digit_start_col;
  prv_draw_main_digit(ctx, s_time_digits[0], s_layout.digit_row, col);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_draw_main_digit(ctx, s_time_digits[1], s_layout.digit_row, col);
  col += DIGIT_COLS + SYMBOL_GAP;

  // Colon dots
  prv_fill_cell_inner(ctx, col, s_layout.digit_row + 2);
  prv_fill_cell_inner(ctx, col, s_layout.digit_row + 4);
  col += s_layout.colon_cols + SYMBOL_GAP;

  prv_draw_main_digit(ctx, s_time_digits[2], s_layout.digit_row, col);
  col += DIGIT_COLS + SYMBOL_GAP;

  prv_draw_main_digit(ctx, s_time_digits[3], s_layout.digit_row, col);
}

static void prv_draw_small_digit(GContext *ctx, int start_col, int start_row,
                                 int digit, int vertical_offset, int max_row) {
  if(digit < 0 || digit > 9) {
    return;
  }
  for(int row = 0; row < SMALL_DIGIT_ROWS; ++row) {
    const uint8_t bits = SMALL_DIGITS[digit][row];
    int dest_row = start_row + row + vertical_offset;
    if(dest_row > max_row) {
      dest_row = max_row;
    }
    for(int col = 0; col < SMALL_DIGIT_COLS; ++col) {
      if(bits & (1 << (SMALL_DIGIT_COLS - 1 - col))) {
        prv_fill_cell_inner(ctx, start_col + col, dest_row);
      }
    }
  }
}

static void prv_draw_small_time(GContext *ctx, int minutes) {
  if(minutes < 0) {
    return;
  }

  int hour = minutes / 60;
  const int minute = minutes % 60;
  if(!clock_is_24h_style()) {
    hour %= 12;
    if(hour == 0) {
      hour = 12;
    }
  }

  const int offset = prv_anim_vertical_offset();
  const int col1 = s_layout.small_time_col;
  const int col2 = col1 + SMALL_DIGIT_COLS + SMALL_DIGIT_GAP;
  const int max_row = s_layout.small_ground_row;

  prv_draw_small_digit(ctx, col1, s_layout.small_hour_row, hour / 10, offset, max_row);
  prv_draw_small_digit(ctx, col2, s_layout.small_hour_row, hour % 10, offset, max_row);
  prv_draw_small_digit(ctx, col1, s_layout.small_minute_row, minute / 10, offset, max_row);
  prv_draw_small_digit(ctx, col2, s_layout.small_minute_row, minute % 10, offset, max_row);
}

static void prv_draw_sun_icon(GContext *ctx) {
  if(s_display_icon == SunIconNone || s_display_minutes < 0) {
    return;
  }

  const uint16_t *pattern = (s_display_icon == SunIconSunrise)
                                ? SUNRISE_PATTERN
                                : SUNSET_PATTERN;
  const int ground_idx = ICON_ROWS - 1;
  const int offset = prv_anim_vertical_offset();

  // Always draw horizon line at its resting row
  const uint16_t ground_mask = pattern[ground_idx];
  for(int col = 0; col < ICON_COLS; ++col) {
    if(ground_mask & (1 << (ICON_COLS - 1 - col))) {
      prv_fill_cell_inner(ctx, s_layout.icon_start_col + col, s_layout.icon_ground_row);
    }
  }

  // Draw sun arc and arrow with vertical transition offset
  for(int row = 0; row < ground_idx; ++row) {
    const uint16_t mask = pattern[row];
    if(mask == 0) {
      continue;
    }

    int dest_row = s_layout.icon_start_row + row + offset;
    if(dest_row > s_layout.icon_ground_row) {
      dest_row = s_layout.icon_ground_row;
    }

    for(int col = 0; col < ICON_COLS; ++col) {
      if(mask & (1 << (ICON_COLS - 1 - col))) {
        prv_fill_cell_inner(ctx, s_layout.icon_start_col + col, dest_row);
      }
    }
  }
}

static void prv_draw_top_grid_lines(GContext *ctx) {
  const int s = s_layout.cell_size;
  const int y_top = s_layout.top_bg_rect.origin.y;
  const int y_bot = y_top + s_layout.top_bg_rect.size.h;
  const int x_left = s_layout.top_bg_rect.origin.x;
  const int x_right = x_left + s_layout.top_bg_rect.size.w;

  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 1);

  for(int col = 0; col <= s_layout.cols; ++col) {
    const int x = s_layout.origin_x + col * s;
    if(x >= x_left && x <= x_right) {
      graphics_draw_line(ctx, GPoint(x, y_top), GPoint(x, y_bot));
    }
  }

  for(int row = 0; row <= s_layout.top_rows; ++row) {
    const int y = s_layout.origin_y + row * s;
    if(y >= y_top && y <= y_bot) {
      graphics_draw_line(ctx, GPoint(x_left, y), GPoint(x_right, y));
    }
  }
}

static void prv_grid_update_proc(Layer *layer, GContext *ctx) {
  if(s_layout.cell_size <= 0) {
    return;
  }

  graphics_context_set_antialiased(ctx, false);

  // 1. Upper half white background (window background already provides black lower half)
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, s_layout.top_bg_rect, 0, GCornerNone);

  // 2. Top grid lines (1px black)
  prv_draw_top_grid_lines(ctx);

  // 3. Main time digits in upper half (black pixel blocks inside grid cells)
  prv_draw_main_time(ctx);

  // 4. Lower half: draw only lit white pixel blocks (1px inset preserves grid gaps over black bg)
  graphics_context_set_fill_color(ctx, GColorWhite);
  prv_draw_sun_icon(ctx);
  prv_draw_small_time(ctx, s_display_minutes);
}

// ---------------------------------------------------------------------------
// Time, Location & AppMessage handling
// ---------------------------------------------------------------------------

static void prv_update_time_digits(const struct tm *tick_time) {
  int hour = tick_time->tm_hour;
  if(!clock_is_24h_style()) {
    hour %= 12;
    if(hour == 0) {
      hour = 12;
    }
  }
  const int minute = tick_time->tm_min;

  s_time_digits[0] = (uint8_t)(hour / 10);
  s_time_digits[1] = (uint8_t)(hour % 10);
  s_time_digits[2] = (uint8_t)(minute / 10);
  s_time_digits[3] = (uint8_t)(minute % 10);
}

static void prv_request_sun_data(void) {
  if(!connection_service_peek_pebble_app_connection()) {
    return;
  }

  DictionaryIterator *iter = NULL;
  if(app_message_outbox_begin(&iter) != APP_MSG_OK) {
    return;
  }

  const int32_t request_value = s_has_location ? 1 : 2;
  dict_write_int(iter, MESSAGE_KEY_RequestSunData, &request_value, sizeof(request_value), true);

  if(app_message_outbox_send() == APP_MSG_OK) {
    s_last_sun_request = time(NULL);
  }
}

static void prv_maybe_request_sun_data(void) {
  const time_t now = time(NULL);
  const time_t interval = s_has_location ? SUN_REQUEST_INTERVAL_SEC : SUN_RETRY_INTERVAL_SEC;
  if(s_last_sun_request == 0 || (now - s_last_sun_request) >= interval) {
    prv_request_sun_data();
  }
}

static void prv_handle_new_location(int32_t lat_e6, int32_t lon_e6) {
  const int32_t dlat = lat_e6 - s_latitude_e6;
  const int32_t dlon = lon_e6 - s_longitude_e6;
  const bool moved = !s_has_location ||
                     (dlat > LOCATION_CHANGE_THRESHOLD_E6 || dlat < -LOCATION_CHANGE_THRESHOLD_E6) ||
                     (dlon > LOCATION_CHANGE_THRESHOLD_E6 || dlon < -LOCATION_CHANGE_THRESHOLD_E6);

  if(!moved) {
    return;
  }

  s_latitude_e6 = lat_e6;
  s_longitude_e6 = lon_e6;
  s_has_location = true;

  persist_write_int(PERSIST_KEY_LATITUDE_E6, s_latitude_e6);
  persist_write_int(PERSIST_KEY_LONGITUDE_E6, s_longitude_e6);

  prv_recompute_sun_times_now();
  if(s_grid_layer) {
    layer_mark_dirty(s_grid_layer);
  }
}

static void prv_load_persisted_location(void) {
  if(persist_exists(PERSIST_KEY_LATITUDE_E6) && persist_exists(PERSIST_KEY_LONGITUDE_E6)) {
    s_latitude_e6 = persist_read_int(PERSIST_KEY_LATITUDE_E6);
    s_longitude_e6 = persist_read_int(PERSIST_KEY_LONGITUDE_E6);
    s_has_location = true;
  }
}

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *lat = dict_find(iter, MESSAGE_KEY_LatitudeE6);
  Tuple *lon = dict_find(iter, MESSAGE_KEY_LongitudeE6);
  if(lat && lon) {
    s_last_sun_request = time(NULL);
    prv_handle_new_location(lat->value->int32, lon->value->int32);
  }
}

static void prv_connection_handler(bool connected) {
  if(connected && !s_has_location) {
    prv_request_sun_data();
  }
}

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  prv_update_time_digits(tick_time);

  if(units_changed & DAY_UNIT) {
    prv_recompute_sun_times_now();
  }

  const int current_minutes = prv_minutes_from_tm(tick_time);
  if(s_sun_anim_phase == SunAnimNone) {
    if(s_display_icon != SunIconNone && s_display_minutes >= 0 &&
       current_minutes == s_display_minutes) {
      prv_recompute_sun_times_now();
      prv_start_sun_transition_anim(current_minutes);
    } else {
      prv_update_sun_display(current_minutes);
    }
  }

  if(s_grid_layer) {
    layer_mark_dirty(s_grid_layer);
  }

  prv_maybe_request_sun_data();
}

#if !defined(PBL_ROUND) && !defined(PBL_PLATFORM_APLITE)
static void prv_unobstructed_change(AnimationProgress progress, void *context) {
  prv_compute_layout(s_grid_layer);
  if(s_grid_layer) {
    layer_mark_dirty(s_grid_layer);
  }
}

static void prv_unobstructed_did_change(void *context) {
  prv_compute_layout(s_grid_layer);
  if(s_grid_layer) {
    layer_mark_dirty(s_grid_layer);
  }
}
#endif

static void prv_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  const GRect bounds = layer_get_bounds(window_layer);

  s_grid_layer = layer_create(bounds);
  layer_set_update_proc(s_grid_layer, prv_grid_update_proc);
  layer_add_child(window_layer, s_grid_layer);

  prv_compute_layout(s_grid_layer);

#if !defined(PBL_ROUND) && !defined(PBL_PLATFORM_APLITE)
  UnobstructedAreaHandlers handlers = {
    .change = prv_unobstructed_change,
    .did_change = prv_unobstructed_did_change,
  };
  unobstructed_area_service_subscribe(handlers, NULL);
#endif
}

static void prv_window_unload(Window *window) {
#if !defined(PBL_ROUND) && !defined(PBL_PLATFORM_APLITE)
  unobstructed_area_service_unsubscribe();
#endif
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

  prv_load_persisted_location();

  const time_t now = time(NULL);
  struct tm *time_info = localtime(&now);
  if(time_info) {
    prv_update_time_digits(time_info);
    if(s_has_location) {
      prv_recompute_sun_times_now();
    } else {
      prv_update_sun_display(prv_minutes_from_tm(time_info));
    }
  }

  window_stack_push(s_window, true);

  // Minute ticks only (60x less CPU/redraw overhead than SECOND_UNIT)
  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_handler);

  connection_service_subscribe((ConnectionHandlers) {
    .pebble_app_connection_handler = prv_connection_handler,
  });

  app_message_register_inbox_received(prv_inbox_received);

  const uint32_t inbox_size = dict_calc_buffer_size(2, sizeof(int32_t), sizeof(int32_t));
  const uint32_t outbox_size = dict_calc_buffer_size(1, sizeof(int32_t));
  app_message_open(inbox_size, outbox_size);
}

static void prv_deinit(void) {
  if(s_sun_anim_timer) {
    app_timer_cancel(s_sun_anim_timer);
    s_sun_anim_timer = NULL;
  }
  connection_service_unsubscribe();
  tick_timer_service_unsubscribe();
  app_message_deregister_callbacks();
  window_destroy(s_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
}
