/****************************************************************************
 * BK7258 dual GC9D01 LVGL UI demo
 *
 * SPDX-License-Identifier: Apache-2.0
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <lvgl/lvgl.h>
#include <nuttx/lcd/lcd_dev.h>

#define LCDUI_LEFT_PATH  "/dev/lcd0"
#define LCDUI_RIGHT_PATH "/dev/lcd1"

#define LCDUI_REFRESH_MS 1000

static const uint32_t g_palette[] =
{
  0xef4444, 0xf59e0b, 0x22c55e, 0x06b6d4,
  0x3b82f6, 0xa855f7, 0xec4899, 0xe2e8f0
};

struct lcdui_ctx_s
{
  lv_display_t *left;
  lv_display_t *right;
  lv_obj_t *left_swatch;
  lv_obj_t *left_uptime;
  lv_obj_t *right_uptime;
  lv_obj_t *right_bar;
  uint32_t start_ms;
  uint32_t left_updates;
  uint32_t right_updates;
  uint32_t left_last_ms;
  uint32_t right_last_ms;
  uint32_t left_min_interval;
  uint32_t left_max_interval;
  uint32_t right_min_interval;
  uint32_t right_max_interval;
  uint32_t color_idx;
};

static struct lcdui_ctx_s g_ui;

static double timespec_ms(const struct timespec *start,
                          const struct timespec *end)
{
  return (double)(end->tv_sec - start->tv_sec) * 1000.0 +
         (double)(end->tv_nsec - start->tv_nsec) / 1.0e6;
}

static lv_obj_t *ui_create_box(lv_obj_t *parent, lv_coord_t x,
                               lv_coord_t y, lv_coord_t w, lv_coord_t h,
                               lv_color_t color)
{
  lv_obj_t *box = lv_obj_create(parent);

  lv_obj_remove_style_all(box);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_pos(box, x, y);
  lv_obj_set_size(box, w, h);
  lv_obj_set_style_bg_color(box, color, 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  return box;
}

static lv_obj_t *ui_create_label(lv_obj_t *parent, const char *text,
                                 const lv_font_t *font, lv_color_t color,
                                 lv_align_t align, lv_coord_t x_ofs,
                                 lv_coord_t y_ofs)
{
  lv_obj_t *label = lv_label_create(parent);

  lv_label_set_text(label, text);
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, color, 0);
  lv_obj_align(label, align, x_ofs, y_ofs);
  return label;
}

static lv_obj_t *ui_prepare_screen(lv_display_t *disp, lv_color_t bg)
{
  lv_obj_t *screen = lv_display_get_screen_active(disp);

  lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(screen, bg, 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  return screen;
}

/* Both panels are round: the visible aperture is a circle roughly centered
 * at (80, 80) with a radius near 79 px.  Keep labels and boxes inside the
 * inscribed safe circle instead of using the square corners.
 */

static void ui_build_left(lv_display_t *disp)
{
  lv_obj_t *screen = ui_prepare_screen(disp, lv_color_hex(0x0f172a));

  ui_create_label(screen, "BK7258 R1", &lv_font_montserrat_20,
                  lv_color_hex(0xffffff), LV_ALIGN_TOP_MID, 0, 30);
  ui_create_label(screen, "LEFT / GPIO", &lv_font_montserrat_14,
                  lv_color_hex(0x38bdf8), LV_ALIGN_TOP_MID, 0, 54);

  g_ui.left_swatch = ui_create_box(screen, 28, 74, 104, 32,
                                   lv_color_hex(g_palette[0]));
  g_ui.left_uptime = ui_create_label(screen, "UP 0000s",
                                     &lv_font_montserrat_20,
                                     lv_color_hex(0xf8fafc),
                                     LV_ALIGN_TOP_MID, 0, 110);
  ui_create_label(screen, "LVGL 9", &lv_font_montserrat_14,
                  lv_color_hex(0x94a3b8), LV_ALIGN_BOTTOM_MID, 0, -14);
}

static void ui_build_right(lv_display_t *disp)
{
  lv_obj_t *screen = ui_prepare_screen(disp, lv_color_hex(0x081018));
  lv_obj_t *bar;

  ui_create_label(screen, "RIGHT", &lv_font_montserrat_20,
                  lv_color_hex(0xf472b6), LV_ALIGN_TOP_MID, 0, 30);
  ui_create_label(screen, "SPI1 160x160", &lv_font_montserrat_14,
                  lv_color_hex(0x94a3b8), LV_ALIGN_TOP_MID, 0, 54);

  g_ui.right_uptime = ui_create_label(screen, "UP 0000s",
                                      &lv_font_montserrat_20,
                                      lv_color_hex(0xf8fafc),
                                      LV_ALIGN_TOP_MID, 0, 78);

  bar = lv_bar_create(screen);
  lv_obj_remove_style_all(bar);
  lv_obj_set_pos(bar, 24, 108);
  lv_obj_set_size(bar, 112, 14);
  lv_bar_set_range(bar, 0, 100);
  lv_bar_set_value(bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(bar, 0, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(bar, lv_color_hex(0x1f2937), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(bar, lv_color_hex(0x22c55e),
                            LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
  g_ui.right_bar = bar;

  ui_create_label(screen, "lcd0 + lcd1", &lv_font_montserrat_14,
                  lv_color_hex(0x64748b), LV_ALIGN_BOTTOM_MID, 0, -14);
}

static uint32_t ui_uptime_s(void)
{
  return (lv_tick_get() - g_ui.start_ms) / 1000U;
}

static void ui_track_interval(uint32_t now, uint32_t updates,
                              uint32_t *last_ms, uint32_t *min_interval,
                              uint32_t *max_interval)
{
  if (updates > 0U)
    {
      uint32_t delta = now - *last_ms;

      if (delta < *min_interval)
        {
          *min_interval = delta;
        }

      if (delta > *max_interval)
        {
          *max_interval = delta;
        }
    }

  *last_ms = now;
}

static void ui_update_left(bool track)
{
  uint32_t uptime = ui_uptime_s();
  char text[16];

  if (track)
    {
      ui_track_interval(lv_tick_get(), g_ui.left_updates,
                        &g_ui.left_last_ms, &g_ui.left_min_interval,
                        &g_ui.left_max_interval);
    }

  g_ui.color_idx = (g_ui.color_idx + 1U) %
                   (uint32_t)(sizeof(g_palette) / sizeof(g_palette[0]));
  lv_obj_set_style_bg_color(g_ui.left_swatch,
                            lv_color_hex(g_palette[g_ui.color_idx]), 0);

  snprintf(text, sizeof(text), "UP %04us", (unsigned)uptime);
  lv_label_set_text(g_ui.left_uptime, text);
  lv_obj_align(g_ui.left_uptime, LV_ALIGN_TOP_MID, 0, 110);
  g_ui.left_updates++;
}

static void ui_update_right(bool track)
{
  uint32_t uptime = ui_uptime_s();
  char text[16];
  int32_t value = (int32_t)((uptime * 5U) % 100U);

  if (track)
    {
      ui_track_interval(lv_tick_get(), g_ui.right_updates,
                        &g_ui.right_last_ms, &g_ui.right_min_interval,
                        &g_ui.right_max_interval);
    }

  snprintf(text, sizeof(text), "UP %04us", (unsigned)uptime);
  lv_label_set_text(g_ui.right_uptime, text);
  lv_obj_align(g_ui.right_uptime, LV_ALIGN_TOP_MID, 0, 78);
  lv_bar_set_value(g_ui.right_bar, value, LV_ANIM_OFF);
  g_ui.right_updates++;
}

static void ui_left_timer_cb(lv_timer_t *timer)
{
  (void)timer;
  ui_update_left(true);
}

static void ui_right_timer_cb(lv_timer_t *timer)
{
  (void)timer;
  ui_update_right(true);
}

static int ui_set_power(const char *path, int on)
{
  int fd;
  int ret;

  fd = open(path, O_RDWR);
  if (fd < 0)
    {
      printf("lcdui: open %s failed: %d\n", path, errno);
      return -errno;
    }

  ret = ioctl(fd, LCDDEVIO_SETPOWER, on);
  close(fd);
  if (ret < 0)
    {
      printf("lcdui: setpower(%s,%d) failed: %d\n", path, on, ret);
    }

  return ret;
}

static void ui_release_display_buffers(lv_display_t *disp)
{
  lv_draw_buf_t *buf;
  void *data = NULL;

  if (disp == NULL)
    {
      return;
    }

  buf = lv_display_get_buf_active(disp);
  if (buf != NULL)
    {
      data = buf->data;
    }

  /* The NuttX LCD driver frees disp->buf_1, which points into the display
   * structure rather than to the allocated draw buffer.  Detach the buffer
   * first and free the allocation here.
   */

  lv_display_set_draw_buffers(disp, NULL, NULL);
  if (data != NULL)
    {
      lv_free(data);
    }
}

static void ui_usage(void)
{
  printf("Usage: lcdui [seconds]\n"
         "  Draws a dual-display demo on /dev/lcd0 (left) and /dev/lcd1 "
         "(right).\n"
         "  seconds defaults to %d; 0 runs until killed.\n",
         CONFIG_EXAMPLES_LCDUI_DURATION);
}

int main(int argc, char *argv[])
{
  lv_nuttx_dsc_t dsc;
  lv_nuttx_result_t result;
  lv_timer_t *left_timer = NULL;
  lv_timer_t *right_timer = NULL;
  struct timespec t0;
  struct timespec t1;
  uint32_t loop_start;
  uint32_t done_ms;
  int seconds = CONFIG_EXAMPLES_LCDUI_DURATION;

  if (argc > 2)
    {
      ui_usage();
      return 1;
    }

  if (argc == 2)
    {
      seconds = atoi(argv[1]);
      if (seconds < 0)
        {
          ui_usage();
          return 1;
        }
    }

  if (lv_is_initialized())
    {
      printf("lcdui: LVGL is already initialized\n");
      return 1;
    }

  /* Turn both panels and the shared backlight off so frames written to
   * GRAM are never visible as partial images, including on a rerun.
   */

  ui_set_power(LCDUI_LEFT_PATH, 0);
  ui_set_power(LCDUI_RIGHT_PATH, 0);

  memset(&g_ui, 0, sizeof(g_ui));
  memset(&result, 0, sizeof(result));

  lv_init();
  lv_nuttx_dsc_init(&dsc);
  dsc.fb_path = LCDUI_LEFT_PATH;
  lv_nuttx_init(&dsc, &result);
  if (result.disp == NULL)
    {
      printf("lcdui: failed to open %s\n", LCDUI_LEFT_PATH);
      lv_deinit();
      return 1;
    }

  g_ui.left = result.disp;

  g_ui.right = lv_nuttx_lcd_create(LCDUI_RIGHT_PATH);
  if (g_ui.right == NULL)
    {
      printf("lcdui: failed to open %s\n", LCDUI_RIGHT_PATH);
      ui_release_display_buffers(result.disp);
      lv_nuttx_deinit(&result);
      lv_deinit();
      return 1;
    }

  lv_display_set_default(g_ui.left);
  ui_build_left(g_ui.left);
  ui_build_right(g_ui.right);

  g_ui.left_min_interval = UINT32_MAX;
  g_ui.right_min_interval = UINT32_MAX;

  printf("lcdui: /dev/lcd0 (left, bit-bang) lcd=%p "
         "/dev/lcd1 (right, SPI1) lcd=%p duration=%ds\n",
         (void *)g_ui.left, (void *)g_ui.right, seconds);

  /* Write both initial frames to GRAM while both displays are off. */

  clock_gettime(CLOCK_MONOTONIC, &t0);
  lv_refr_now(g_ui.right);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  printf("lcdui: lcd1 (right) initial refresh %.1f ms\n",
         timespec_ms(&t0, &t1));

  clock_gettime(CLOCK_MONOTONIC, &t0);
  lv_refr_now(g_ui.left);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  printf("lcdui: lcd0 (left) initial refresh %.1f ms\n",
         timespec_ms(&t0, &t1));

  /* Enable both panels only after both GRAM images are complete.  The
   * backlight is shared, so turning one panel on earlier would light the
   * other panel while its display is still off.
   */

  ui_set_power(LCDUI_RIGHT_PATH, 1);
  ui_set_power(LCDUI_LEFT_PATH, 1);
  fflush(stdout);

  /* Start the uptime clock and the update loop only after both initial
   * refreshes complete.  The slow bit-bang full refresh must not shift the
   * first timer deadline or make the displayed uptime jump.
   */

  g_ui.start_ms = lv_tick_get();
  loop_start = g_ui.start_ms;

  left_timer = lv_timer_create(ui_left_timer_cb, LCDUI_REFRESH_MS, NULL);
  right_timer = lv_timer_create(ui_right_timer_cb, LCDUI_REFRESH_MS, NULL);

  while (seconds == 0 ||
         (uint32_t)(lv_tick_get() - loop_start) <
         (uint32_t)seconds * 1000U)
    {
      uint32_t idle = lv_timer_handler();

      if (idle > 50U)
        {
          idle = 50U;
        }

      usleep((idle > 0U ? idle : 5U) * 1000U);
    }

  done_ms = lv_tick_get() - loop_start;

  /* Paint one final frame at exactly the requested duration so a 10 s run
   * ends on UP 0010s instead of stopping at the last 1 s timer tick.
   */

  if (seconds > 0)
    {
      g_ui.start_ms = lv_tick_get() - (uint32_t)seconds * 1000U;
      ui_update_left(false);
      ui_update_right(false);
      lv_refr_now(g_ui.left);
      lv_refr_now(g_ui.right);
    }

  printf("lcdui: done after %us, left_updates=%u [interval %u..%u ms], "
         "right_updates=%u [interval %u..%u ms]\n",
         (unsigned)(done_ms / 1000U),
         (unsigned)g_ui.left_updates,
         (unsigned)(g_ui.left_updates > 1U ? g_ui.left_min_interval : 0U),
         (unsigned)(g_ui.left_updates > 1U ? g_ui.left_max_interval : 0U),
         (unsigned)g_ui.right_updates,
         (unsigned)(g_ui.right_updates > 1U ? g_ui.right_min_interval : 0U),
         (unsigned)(g_ui.right_updates > 1U ? g_ui.right_max_interval : 0U));

  if (left_timer != NULL)
    {
      lv_timer_delete(left_timer);
    }

  if (right_timer != NULL)
    {
      lv_timer_delete(right_timer);
    }

  ui_release_display_buffers(g_ui.right);
  lv_display_delete(g_ui.right);
  g_ui.right = NULL;
  ui_release_display_buffers(result.disp);
  lv_nuttx_deinit(&result);
  lv_deinit();
  return 0;
}
