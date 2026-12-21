/****************************************************************************
 * BK7258 camera preview with left-screen FPS UI
 *
 * Left  /dev/lcd0 (LVGL):  live preview frame rate
 * Right /dev/lcd1 (direct): GC2145 160x160 preview from camera driver
 * S1 pauses/resumes preview, S3 exits, S2 is ignored.
 *
 * SPDX-License-Identifier: Apache-2.0
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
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
#include <nuttx/video/fb.h>

#include <arch/board/bk7258_camera.h>
#include <arch/board/bk7258_keys.h>

#define CAMUI_LEFT_PATH  "/dev/lcd0"
#define CAMUI_RIGHT_PATH "/dev/lcd1"

#define CAMUI_REFRESH_MS 1000
#define CAMUI_PREVIEW_DEVNO 1
#define CAMUI_SWAP_UV 1
#define CAMUI_WORKER_STACKSIZE 8192
#define CAMUI_KEY_STACKSIZE 4096
#define CAMUI_KEY_POLL_US 10000
#define CAMUI_KEY_RELEASE_SAMPLES 3
#define CAMUI_KEY_PRIORITY 150
#define CAMUI_BLACK_ROWS 16

struct camui_ctx_s
{
  lv_display_t *left;
  lv_obj_t *fps_label;
  pthread_t worker;
  pthread_t key_thread;
  bool worker_started;
  bool key_started;
  bool camera_ready;
  volatile bool stop;
  volatile bool done;
  volatile int worker_ret;
  volatile uint32_t frames;
  volatile uint32_t total_frames;
  volatile uint32_t last_frames;
  volatile uint32_t last_ms;
  volatile bool paused;
  volatile bool key_stop;
  volatile bool s1_toggle;
  volatile bool exit_request;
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

  if (g_ui.paused || frames == 0u)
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

static int camui_clear_display(const char *path)
{
  struct fb_videoinfo_s vinfo;
  struct lcddev_area_s area;
  fb_coord_t width;
  fb_coord_t height;
  fb_coord_t rows;
  fb_coord_t y;
  size_t band_bytes;
  uint8_t *band;
  int fd;
  int ret;

  fd = open(path, O_RDWR);
  if (fd < 0)
    {
      printf("camui: open %s failed: %d\n", path, errno);
      return -errno;
    }

  memset(&vinfo, 0, sizeof(vinfo));
  ret = ioctl(fd, LCDDEVIO_GETVIDEOINFO, (unsigned long)&vinfo);
  if (ret < 0)
    {
      printf("camui: GETVIDEOINFO(%s) failed: %d\n", path, ret);
      close(fd);
      return ret;
    }

  width = (fb_coord_t)vinfo.xres;
  height = (fb_coord_t)vinfo.yres;
  rows = CAMUI_BLACK_ROWS;
  if (height < rows)
    {
      rows = height;
    }

  if (width <= 0 || height <= 0 || rows <= 0)
    {
      close(fd);
      return -EINVAL;
    }

  band_bytes = (size_t)width * (size_t)rows * 2u;
  band = malloc(band_bytes);
  if (band == NULL)
    {
      printf("camui: no memory for black band\n");
      close(fd);
      return -ENOMEM;
    }

  memset(band, 0, band_bytes);
  memset(&area, 0, sizeof(area));
  area.col_start = 0;
  area.col_end = width - 1;
  area.stride = width * 2;
  area.data = band;

  ret = 0;
  for (y = 0; y < height && ret == 0; y += rows)
    {
      fb_coord_t y1 = y + rows - 1;

      if (y1 >= height)
        {
          y1 = height - 1;
        }

      area.row_start = y;
      area.row_end = y1;
      ret = ioctl(fd, LCDDEVIO_PUTAREA, &area);
    }

  free(band);
  close(fd);
  if (ret < 0)
    {
      printf("camui: clear %s failed: %d\n", path, ret);
    }

  return ret;
}

static void camui_clear_exit_screens(void)
{
  int ret;

  /* Turn both panels off so the shared backlight is off while their GRAM is
   * filled black, then re-enable both together.
   */

  ui_set_power(CAMUI_LEFT_PATH, 0);
  ui_set_power(CAMUI_RIGHT_PATH, 0);

  ret = camui_clear_display(CAMUI_LEFT_PATH);
  if (ret < 0)
    {
      printf("camui: clear left failed: %d\n", ret);
    }

  ret = camui_clear_display(CAMUI_RIGHT_PATH);
  if (ret < 0)
    {
      printf("camui: clear right failed: %d\n", ret);
    }

  ui_set_power(CAMUI_LEFT_PATH, 1);
  ui_set_power(CAMUI_RIGHT_PATH, 1);
  printf("camui: exit screens cleared\n");
  fflush(stdout);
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
  ctx->total_frames++;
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

/* Latch a press on the first sample that sees the key down.  The camera
 * preview and LCD busy-wait loops can delay this thread, so waiting for
 * several consecutive pressed samples can miss short presses.  Re-arm only
 * after the key has been released for a few samples to filter release
 * bounce.
 */

static bool camui_key_edge(uint8_t raw, uint8_t bit, bool *armed,
                           uint32_t *release_samples)
{
  if ((raw & bit) != 0u)
    {
      *release_samples = 0;
      if (*armed)
        {
          *armed = false;
          return true;
        }
    }
  else if (!*armed)
    {
      if (++(*release_samples) >= CAMUI_KEY_RELEASE_SAMPLES)
        {
          *armed = true;
          *release_samples = 0;
        }
    }

  return false;
}

static void *camui_key_thread(void *arg)
{
  struct camui_ctx_s *ctx = arg;
  uint8_t raw;
  bool s1_armed;
  bool s3_armed;
  uint32_t s1_release = 0;
  uint32_t s3_release = 0;

  raw = bk7258_keys_read();
  s1_armed = (raw & BK7258_KEY_BIT(BK7258_KEY_S1)) == 0u;
  s3_armed = (raw & BK7258_KEY_BIT(BK7258_KEY_S3)) == 0u;

  while (!ctx->key_stop)
    {
      usleep(CAMUI_KEY_POLL_US);
      raw = bk7258_keys_read();
      if (camui_key_edge(raw, BK7258_KEY_BIT(BK7258_KEY_S1),
                         &s1_armed, &s1_release))
        {
          ctx->s1_toggle = true;
        }

      if (camui_key_edge(raw, BK7258_KEY_BIT(BK7258_KEY_S3),
                         &s3_armed, &s3_release))
        {
          ctx->exit_request = true;
        }
    }

  return NULL;
}

static int camui_keys_start(void)
{
  pthread_attr_t attr;
  struct sched_param param;
  int ret;

  ret = bk7258_keys_init();
  if (ret < 0)
    {
      printf("camui: keys init failed: %d\n", ret);
      return ret;
    }

  g_ui.key_stop = false;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, CAMUI_KEY_STACKSIZE);

  /* Run above the camui task (priority 100) so the busy-wait SPI writes of
   * the camera preview cannot starve key sampling.
   */

  param.sched_priority = CAMUI_KEY_PRIORITY;
  pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
  pthread_attr_setschedparam(&attr, &param);
  pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
  ret = pthread_create(&g_ui.key_thread, &attr, camui_key_thread, &g_ui);
  pthread_attr_destroy(&attr);
  if (ret != 0)
    {
      printf("camui: key thread create failed: %d\n", ret);
      bk7258_keys_deinit();
      return -ret;
    }

  g_ui.key_started = true;
  return 0;
}

static void camui_keys_stop(void)
{
  g_ui.key_stop = true;
  if (g_ui.key_started)
    {
      pthread_join(g_ui.key_thread, NULL);
      g_ui.key_started = false;
    }

  bk7258_keys_deinit();
}

static int camui_preview_start(void)
{
  pthread_attr_t attr;
  int ret;

  if (g_ui.worker_started)
    {
      return 0;
    }

  if (!g_ui.camera_ready)
    {
      ret = bk7258_camera_init();
      if (ret < 0)
        {
          printf("camui: camera init failed: %d\n", ret);
          return ret;
        }

      g_ui.camera_ready = true;
    }

  g_ui.stop = false;
  g_ui.done = false;
  g_ui.worker_ret = 0;
  g_ui.frames = 0;
  g_ui.last_frames = 0;
  g_ui.last_ms = 0;

  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, CAMUI_WORKER_STACKSIZE);
  ret = pthread_create(&g_ui.worker, &attr, camui_worker, &g_ui);
  pthread_attr_destroy(&attr);
  if (ret != 0)
    {
      printf("camui: preview thread create failed: %d\n", ret);
      bk7258_camera_stop();
      g_ui.camera_ready = false;
      return -ret;
    }

  g_ui.worker_started = true;
  g_ui.paused = false;
  return 0;
}

static void camui_preview_stop(void)
{
  g_ui.stop = true;
  if (g_ui.worker_started)
    {
      pthread_join(g_ui.worker, NULL);
      g_ui.worker_started = false;
    }

  if (g_ui.camera_ready)
    {
      bk7258_camera_stop();
      g_ui.camera_ready = false;
    }

  g_ui.frames = 0;
  g_ui.last_frames = 0;
  g_ui.last_ms = 0;
}

static void camui_pause(void)
{
  g_ui.paused = true;
  camui_preview_stop();
  (void)ui_set_power(CAMUI_RIGHT_PATH, 1);
  if (camui_clear_display(CAMUI_RIGHT_PATH) < 0)
    {
      printf("camui: warning: right panel may not be black\n");
    }

  ui_set_fps_label("00.0");
  lv_refr_now(g_ui.left);
  printf("camui: paused\n");
  fflush(stdout);
}

static void camui_resume(void)
{
  int ret = camui_preview_start();

  if (ret < 0)
    {
      printf("camui: resume failed: %d\n", ret);
      ui_set_fps_label("ERR");
      lv_refr_now(g_ui.left);
      fflush(stdout);
      return;
    }

  printf("camui: resumed\n");
  fflush(stdout);
}

static void ui_usage(void)
{
  printf("Usage: camui [seconds]\n"
         "  Left /dev/lcd0 shows preview FPS; right /dev/lcd1 shows live "
         "GC2145 preview.\n"
         "  No argument or 0 runs until S3; positive seconds runs that long.\n"
         "  S1 pauses/resumes preview, S3 exits, S2 is ignored.\n");
}

int main(int argc, char *argv[])
{
  lv_nuttx_dsc_t dsc;
  lv_nuttx_result_t result;
  lv_timer_t *fps_timer = NULL;
  struct timespec t0;
  struct timespec t1;
  uint32_t loop_start;
  uint32_t done_ms;
  uint32_t avg_x10;
  int seconds = CONFIG_EXAMPLES_CAMUI_DURATION;
  int rc = 0;
  bool lv_inited = false;
  bool nuttx_inited = false;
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

  memset(&g_ui, 0, sizeof(g_ui));
  memset(&result, 0, sizeof(result));
  g_ui.min_interval = UINT32_MAX;

  if (camui_keys_start() < 0)
    {
      return 1;
    }

  /* The right panel is driven directly by the camera preview, so LVGL only
   * owns the left display.  Turn both panels and the shared backlight off
   * while the initial left frame is written to GRAM.
   */

  ui_set_power(CAMUI_LEFT_PATH, 0);
  ui_set_power(CAMUI_RIGHT_PATH, 0);

  lv_init();
  lv_inited = true;
  lv_nuttx_dsc_init(&dsc);
  dsc.fb_path = CAMUI_LEFT_PATH;
  lv_nuttx_init(&dsc, &result);
  if (result.disp == NULL)
    {
      printf("camui: failed to open %s\n", CAMUI_LEFT_PATH);
      rc = 1;
      goto out;
    }

  nuttx_inited = true;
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

  if (camui_preview_start() < 0)
    {
      snprintf(text, sizeof(text), "ERR");
      ui_set_fps_label(text);
      lv_refr_now(g_ui.left);
      ui_set_power(CAMUI_LEFT_PATH, 1);
      rc = 1;
      goto out;
    }

  /* The preview thread powers the right panel on when it starts; the left
   * panel already holds a complete initial frame, so it can now be shown.
   */

  ui_set_power(CAMUI_LEFT_PATH, 1);
  fflush(stdout);

  loop_start = lv_tick_get();
  fps_timer = lv_timer_create(ui_fps_timer_cb, CAMUI_REFRESH_MS, NULL);

  while ((seconds == 0 ||
          (uint32_t)(lv_tick_get() - loop_start) <
          (uint32_t)seconds * 1000U) &&
         (g_ui.paused || !g_ui.done) && !g_ui.exit_request)
    {
      uint32_t idle;

      if (g_ui.s1_toggle)
        {
          g_ui.s1_toggle = false;
          if (g_ui.paused)
            {
              camui_resume();
            }
          else
            {
              camui_pause();
            }
        }

      if (g_ui.exit_request)
        {
          break;
        }

      idle = lv_timer_handler();
      if (idle > 50U)
        {
          idle = 50U;
        }

      usleep((idle > 0U ? idle : 5U) * 1000U);
    }

  if (!g_ui.exit_request && !g_ui.paused && seconds > 0)
    {
      if (ui_update_fps(lv_tick_get()))
        {
          lv_refr_now(g_ui.left);
        }
    }

  done_ms = lv_tick_get() - loop_start;

  if (!g_ui.paused && g_ui.done && g_ui.worker_ret < 0)
    {
      printf("camui: preview stopped early: %d\n", g_ui.worker_ret);
      snprintf(text, sizeof(text), "ERR");
      ui_set_fps_label(text);
      lv_refr_now(g_ui.left);
    }

  if (g_ui.exit_request)
    {
      printf("camui: exit by S3\n");
    }

  avg_x10 = (done_ms > 0u) ?
            (uint32_t)(((uint64_t)g_ui.total_frames * 10000ull) /
                       done_ms) : 0u;
  printf("camui: done after %us, frames=%u avg=%u.%u fps, ",
         (unsigned)(done_ms / 1000U), (unsigned)g_ui.total_frames,
         (unsigned)(avg_x10 / 10u), (unsigned)(avg_x10 % 10u));
  printf("updates=%u [interval %u..%u ms]\n",
         (unsigned)g_ui.updates,
         (unsigned)(g_ui.updates > 1U ? g_ui.min_interval : 0U),
         (unsigned)(g_ui.updates > 1U ? g_ui.max_interval : 0U));
  fflush(stdout);

out:
  g_ui.stop = true;
  if (g_ui.worker_started)
    {
      pthread_join(g_ui.worker, NULL);
      g_ui.worker_started = false;
    }

  if (g_ui.camera_ready)
    {
      bk7258_camera_stop();
      g_ui.camera_ready = false;
    }

  camui_keys_stop();

  if (fps_timer != NULL)
    {
      lv_timer_delete(fps_timer);
    }

  if (nuttx_inited)
    {
      ui_release_display_buffers(g_ui.left);
      lv_nuttx_deinit(&result);
    }

  if (lv_inited)
    {
      lv_deinit();
    }

  if (rc == 0)
    {
      camui_clear_exit_screens();
    }

  return rc;
}
