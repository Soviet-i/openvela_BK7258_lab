/****************************************************************************
 * BK7258 camera preview with left-screen FPS UI
 *
 * Left  /dev/lcd0 (LVGL):  live preview frame rate
 * Right /dev/lcd1 (direct): GC2145 160x160 preview from camera driver
 *
 * SPDX-License-Identifier: Apache-2.0
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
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

#include <arch/board/bk7258_camera.h>

#define CAMUI_LEFT_PATH  "/dev/lcd0"
#define CAMUI_RIGHT_PATH "/dev/lcd1"

#define CAMUI_REFRESH_MS 1000
#define CAMUI_PREVIEW_DEVNO 1
#define CAMUI_SWAP_UV 1
#define CAMUI_WORKER_STACKSIZE 8192

struct camui_ctx_s
{
  lv_display_t *left;
  lv_obj_t *fps_label;
  pthread_t worker;
  bool worker_started;
  volatile bool stop;
  volatile bool done;
  volatile int worker_ret;
  volatile uint32_t frames;
  volatile uint32_t last_frames;
  volatile uint32_t last_ms;
  uint32_t updates;
  uint32_t last_update_ms;
  uint32_t min_interval;
  uint32_t max_interval;
};

static struct camui_ctx_s g_ui;

static double timespec_ms(const struct timespec *start,
                          const struct timespec *end)
{
  return (double)(end->tv_sec - start->tv_sec) * 1000.0 +
         (double)(end->tv_nsec - start->tv_nsec) / 1.0e6;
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

/* The left panel is round: keep all labels inside the central safe circle. */

static void ui_build_left(lv_display_t *disp)
{
  lv_obj_t *screen = ui_prepare_screen(disp, lv_color_hex(0x0f172a));

  ui_create_label(screen, "CAMERA", &lv_font_montserrat_20,
                  lv_color_hex(0xffffff), LV_ALIGN_TOP_MID, 0, 32);
  g_ui.fps_label = ui_create_label(screen, "00.0",
                                   &lv_font_montserrat_28,
                                   lv_color_hex(0x38bdf8),
                                   LV_ALIGN_TOP_MID, 0, 72);
  ui_create_label(screen, "FPS / LCD1", &lv_font_montserrat_14,
                  lv_color_hex(0x94a3b8), LV_ALIGN_TOP_MID, 0, 108);
}

static void ui_set_fps_label(const char *text)
{
  lv_label_set_text(g_ui.fps_label, text);
  lv_obj_align(g_ui.fps_label, LV_ALIGN_TOP_MID, 0, 72);
}

static bool ui_update_fps(uint32_t now)
{
  uint32_t frames = g_ui.frames;
  uint32_t elapsed;
  uint32_t delta_frames;
  uint32_t fps10;
  char text[16];

  if (frames == 0u)
    {
      return false;
    }

  elapsed = now - g_ui.last_ms;
  if (elapsed < 100u)
    {
      return false;
    }

  delta_frames = frames - g_ui.last_frames;
  fps10 = (uint32_t)(((uint64_t)delta_frames * 10000ull +
                      (uint64_t)elapsed / 2u) / elapsed);
  if (fps10 > 999u)
    {
      fps10 = 999u;
    }

  snprintf(text, sizeof(text), "%02u.%u",
           (unsigned)(fps10 / 10u), (unsigned)(fps10 % 10u));
  ui_set_fps_label(text);

  if (g_ui.updates > 0u)
    {
      uint32_t interval = now - g_ui.last_update_ms;

      if (interval < g_ui.min_interval)
        {
          g_ui.min_interval = interval;
        }

      if (interval > g_ui.max_interval)
        {
          g_ui.max_interval = interval;
        }
    }

  g_ui.last_update_ms = now;
  g_ui.updates++;
  g_ui.last_frames = frames;
  g_ui.last_ms = now;
  return true;
}

static void ui_fps_timer_cb(lv_timer_t *timer)
{
  (void)timer;
  (void)ui_update_fps(lv_tick_get());
}

static int ui_set_power(const char *path, int on)
{
  int fd;
  int ret;

  fd = open(path, O_RDWR);
  if (fd < 0)
    {
      printf("camui: open %s failed: %d\n", path, errno);
      return -errno;
    }

  ret = ioctl(fd, LCDDEVIO_SETPOWER, on);
  close(fd);
  if (ret < 0)
    {
      printf("camui: setpower(%s,%d) failed: %d\n", path, on, ret);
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

static bool camui_frame_cb(uint32_t frame, void *arg)
{
  struct camui_ctx_s *ctx = arg;

  if (frame == 1u)
    {
      ctx->last_frames = 1u;
      ctx->last_ms = lv_tick_get();
    }

  ctx->frames = frame;
  return !ctx->stop;
}

static void *camui_worker(void *arg)
{
  struct camui_ctx_s *ctx = arg;

  ctx->worker_ret = bk7258_camera_preview_run(CAMUI_PREVIEW_DEVNO,
                                              CAMUI_SWAP_UV,
                                              camui_frame_cb, ctx);
  ctx->done = true;
  return NULL;
}

static void ui_usage(void)
{
  printf("Usage: camui [seconds]\n"
         "  Left /dev/lcd0 shows preview FPS; right /dev/lcd1 shows live "
         "GC2145 preview.\n"
         "  seconds defaults to %d; 0 runs until killed.\n",
         CONFIG_EXAMPLES_CAMUI_DURATION);
}

int main(int argc, char *argv[])
{
  lv_nuttx_dsc_t dsc;
  lv_nuttx_result_t result;
  lv_timer_t *fps_timer = NULL;
  pthread_attr_t attr;
  struct timespec t0;
  struct timespec t1;
  uint32_t loop_start;
  uint32_t done_ms;
  uint32_t avg_x10;
  int seconds = CONFIG_EXAMPLES_CAMUI_DURATION;
  int ret;
  bool camera_ready = false;
  char text[16];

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
      printf("camui: LVGL is already initialized\n");
      return 1;
    }

  /* The right panel is driven directly by the camera preview, so LVGL only
   * owns the left display.  Turn both panels and the shared backlight off
   * while the initial left frame is written to GRAM.
   */

  ui_set_power(CAMUI_LEFT_PATH, 0);
  ui_set_power(CAMUI_RIGHT_PATH, 0);

  memset(&g_ui, 0, sizeof(g_ui));
  memset(&result, 0, sizeof(result));
  g_ui.min_interval = UINT32_MAX;

  lv_init();
  lv_nuttx_dsc_init(&dsc);
  dsc.fb_path = CAMUI_LEFT_PATH;
  lv_nuttx_init(&dsc, &result);
  if (result.disp == NULL)
    {
      printf("camui: failed to open %s\n", CAMUI_LEFT_PATH);
      lv_deinit();
      return 1;
    }

  g_ui.left = result.disp;
  lv_display_set_default(g_ui.left);
  ui_build_left(g_ui.left);

  printf("camui: left=/dev/lcd0 (LVGL FPS) right=/dev/lcd1 (camera) "
         "lcd=%p duration=%ds\n", (void *)g_ui.left, seconds);

  clock_gettime(CLOCK_MONOTONIC, &t0);
  lv_refr_now(g_ui.left);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  printf("camui: lcd0 initial refresh %.1f ms\n",
         timespec_ms(&t0, &t1));

  ret = bk7258_camera_init();
  if (ret < 0)
    {
      printf("camui: camera init failed: %d\n", ret);
      snprintf(text, sizeof(text), "ERR");
      ui_set_fps_label(text);
      lv_refr_now(g_ui.left);
      ui_set_power(CAMUI_LEFT_PATH, 1);
      ui_release_display_buffers(g_ui.left);
      lv_nuttx_deinit(&result);
      lv_deinit();
      return 1;
    }

  camera_ready = true;

  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, CAMUI_WORKER_STACKSIZE);
  ret = pthread_create(&g_ui.worker, &attr, camui_worker, &g_ui);
  pthread_attr_destroy(&attr);
  if (ret != 0)
    {
      printf("camui: pthread_create failed: %d\n", ret);
      snprintf(text, sizeof(text), "ERR");
      ui_set_fps_label(text);
      lv_refr_now(g_ui.left);
      ui_set_power(CAMUI_LEFT_PATH, 1);
      bk7258_camera_stop();
      camera_ready = false;
      ui_release_display_buffers(g_ui.left);
      lv_nuttx_deinit(&result);
      lv_deinit();
      return 1;
    }

  g_ui.worker_started = true;

  /* The preview thread powers the right panel on when it starts; the left
   * panel already holds a complete initial frame, so it can now be shown.
   */

  ui_set_power(CAMUI_LEFT_PATH, 1);
  fflush(stdout);

  loop_start = lv_tick_get();
  fps_timer = lv_timer_create(ui_fps_timer_cb, CAMUI_REFRESH_MS, NULL);

  while ((seconds == 0 ||
          (uint32_t)(lv_tick_get() - loop_start) <
          (uint32_t)seconds * 1000U) && !g_ui.done)
    {
      uint32_t idle = lv_timer_handler();

      if (idle > 50U)
        {
          idle = 50U;
        }

      usleep((idle > 0U ? idle : 5U) * 1000U);
    }

  if (!g_ui.done && seconds > 0)
    {
      if (ui_update_fps(lv_tick_get()))
        {
          lv_refr_now(g_ui.left);
        }
    }

  done_ms = lv_tick_get() - loop_start;

  if (g_ui.done && g_ui.worker_ret < 0)
    {
      printf("camui: preview stopped early: %d\n", g_ui.worker_ret);
      snprintf(text, sizeof(text), "ERR");
      ui_set_fps_label(text);
      lv_refr_now(g_ui.left);
    }

  avg_x10 = (done_ms > 0u) ?
            (uint32_t)(((uint64_t)g_ui.frames * 10000ull) / done_ms) : 0u;
  printf("camui: done after %us, frames=%u avg=%u.%u fps, ",
         (unsigned)(done_ms / 1000U), (unsigned)g_ui.frames,
         (unsigned)(avg_x10 / 10u), (unsigned)(avg_x10 % 10u));
  printf("updates=%u [interval %u..%u ms]\n",
         (unsigned)g_ui.updates,
         (unsigned)(g_ui.updates > 1U ? g_ui.min_interval : 0U),
         (unsigned)(g_ui.updates > 1U ? g_ui.max_interval : 0U));

  g_ui.stop = true;
  if (g_ui.worker_started)
    {
      pthread_join(g_ui.worker, NULL);
      g_ui.worker_started = false;
    }

  if (camera_ready)
    {
      bk7258_camera_stop();
      camera_ready = false;
    }

  if (fps_timer != NULL)
    {
      lv_timer_delete(fps_timer);
    }

  ui_release_display_buffers(g_ui.left);
  lv_nuttx_deinit(&result);
  lv_deinit();
  return 0;
}
