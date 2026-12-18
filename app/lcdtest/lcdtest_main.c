/****************************************************************************
 * BK7258 GC9D01 LCD test application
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

#include <arch/board/board.h>
#include <nuttx/fs/ioctl.h>
#include <nuttx/lcd/lcd_dev.h>
#include <nuttx/video/fb.h>

#define LCDTEST_PATH_FMT "/dev/lcd%d"

static uint16_t rgb888_to_rgb565(uint32_t rgb)
{
  uint32_t r = (rgb >> 16) & 0xff;
  uint32_t g = (rgb >> 8) & 0xff;
  uint32_t b = rgb & 0xff;

  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static int parse_hex(const char *text, uint32_t *value)
{
  char *end;
  unsigned long parsed;

  if (text == NULL || *text == '\0')
    {
      return -EINVAL;
    }

  errno = 0;
  parsed = strtoul(text, &end, 16);
  if (errno != 0 || *end != '\0' || parsed > 0xfffffful)
    {
      return -EINVAL;
    }

  *value = (uint32_t)parsed;
  return 0;
}

static int lcd_open(int devno)
{
  char path[16];
  int fd;

  snprintf(path, sizeof(path), LCDTEST_PATH_FMT, devno);
  fd = open(path, O_RDWR);
  if (fd < 0)
    {
      printf("lcdtest: open %s failed: %d\n", path, errno);
    }

  return fd;
}

static int put_rect(int fd, fb_coord_t y0, fb_coord_t y1,
                    fb_coord_t x0, fb_coord_t x1,
                    const uint8_t *buffer, fb_coord_t width)
{
  struct lcddev_area_s area;

  memset(&area, 0, sizeof(area));
  area.row_start = y0;
  area.row_end = y1;
  area.col_start = x0;
  area.col_end = x1;
  area.stride = width * 2;
  area.data = (FAR uint8_t *)buffer;

  return ioctl(fd, LCDDEVIO_PUTAREA, &area);
}

static int put_band(int fd, fb_coord_t y0, fb_coord_t y1,
                    const uint8_t *buffer, fb_coord_t width)
{
  return put_rect(fd, y0, y1, 0, width - 1, buffer, width);
}

static int lcd_show_power(int fd, int power)
{
  int ret = ioctl(fd, LCDDEVIO_SETPOWER, (unsigned long)power);
  printf("lcdtest: setpower(%d) -> %d\n", power, ret);
  return ret;
}

static int lcd_info(int fd, int devno)
{
  struct fb_videoinfo_s vinfo;
  struct lcd_planeinfo_s pinfo;
  int power = 0;
  int ret;

  memset(&vinfo, 0, sizeof(vinfo));
  memset(&pinfo, 0, sizeof(pinfo));

  ret = ioctl(fd, LCDDEVIO_GETVIDEOINFO, (unsigned long)&vinfo);
  if (ret < 0)
    {
      printf("lcdtest: GETVIDEOINFO failed: %d\n", ret);
      return ret;
    }

  ret = ioctl(fd, LCDDEVIO_GETPLANEINFO, (unsigned long)&pinfo);
  if (ret < 0)
    {
      printf("lcdtest: GETPLANEINFO failed: %d\n", ret);
      return ret;
    }

  ret = ioctl(fd, LCDDEVIO_GETPOWER, (unsigned long)&power);
  if (ret < 0)
    {
      printf("lcdtest: GETPOWER failed: %d\n", ret);
      return ret;
    }

  printf("lcd%d: %ux%u fmt=%u nplanes=%u bpp=%u putarea=%s "
         "putrun=%s getrun=%s power=%d\n",
         devno,
         (unsigned)vinfo.xres, (unsigned)vinfo.yres,
         (unsigned)vinfo.fmt, (unsigned)vinfo.nplanes,
         (unsigned)pinfo.bpp,
         pinfo.putarea != NULL ? "yes" : "no",
         pinfo.putrun != NULL ? "yes" : "no",
         pinfo.getrun != NULL ? "yes" : "no",
         power);
  return 0;
}

static int lcd_get_geometry(int fd, fb_coord_t *width, fb_coord_t *height)
{
  struct fb_videoinfo_s vinfo;
  int ret;

  memset(&vinfo, 0, sizeof(vinfo));
  ret = ioctl(fd, LCDDEVIO_GETVIDEOINFO, (unsigned long)&vinfo);
  if (ret < 0)
    {
      printf("lcdtest: GETVIDEOINFO failed: %d\n", ret);
      return ret;
    }

  *width = (fb_coord_t)vinfo.xres;
  *height = (fb_coord_t)vinfo.yres;
  return 0;
}

static int lcd_solid(int fd, uint16_t color)
{
  fb_coord_t width;
  fb_coord_t height;
  fb_coord_t y;
  fb_coord_t r;
  fb_coord_t c;
  int ret;
  uint8_t *band;

  ret = lcd_get_geometry(fd, &width, &height);
  if (ret < 0)
    {
      return ret;
    }

  band = malloc((size_t)width * 16 * 2);
  if (band == NULL)
    {
      printf("lcdtest: no memory for solid buffer\n");
      return -ENOMEM;
    }

  for (r = 0; r < 16; r++)
    {
      uint8_t *line = band + (size_t)r * width * 2;

      for (c = 0; c < width; c++)
        {
          line[c * 2] = (uint8_t)(color & 0xff);    /* little-endian RGB565 */
          line[c * 2 + 1] = (uint8_t)(color >> 8);
        }
    }

  /* The driver consumes native little-endian RGB565. */

  for (y = 0; y < height; y += 16)
    {
      fb_coord_t y1 = y + 15;
      if (y1 >= height)
        {
          y1 = height - 1;
        }

      ret = put_band(fd, y, y1, band, width);
      if (ret < 0)
        {
          printf("lcdtest: PUTAREA row %d failed: %d\n", (int)y, ret);
          break;
        }
    }

  free(band);
  printf("lcdtest: solid 0x%04x done (%d)\n", color, ret);
  return ret;
}

static int lcd_bars(int fd)
{
  static const uint16_t colors[8] =
  {
    0xf800, 0xffe0, 0x07e0, 0x07ff,
    0x001f, 0xf81f, 0xffff, 0x0000
  };
  fb_coord_t width;
  fb_coord_t height;
  fb_coord_t y;
  fb_coord_t rows = 16;
  uint8_t *band;
  int ret = 0;

  ret = lcd_get_geometry(fd, &width, &height);
  if (ret < 0)
    {
      return ret;
    }

  band = malloc((size_t)width * rows * 2);
  if (band == NULL)
    {
      printf("lcdtest: no memory for band buffer\n");
      return -ENOMEM;
    }

  for (y = 0; y < height && ret == 0; y += rows)
    {
      fb_coord_t y1 = y + rows - 1;
      fb_coord_t r;
      fb_coord_t c;

      if (y1 >= height)
        {
          y1 = height - 1;
        }

      for (r = y; r <= y1; r++)
        {
          uint8_t *line = band + (size_t)(r - y) * width * 2;

          for (c = 0; c < width; c++)
            {
              uint16_t color = colors[(c * 8) / width];
              line[c * 2] = (uint8_t)(color & 0xff);
              line[c * 2 + 1] = (uint8_t)(color >> 8);
            }
        }

      ret = put_band(fd, y, y1, band, width);
      if (ret < 0)
        {
          printf("lcdtest: bars row %d failed: %d\n", (int)y, ret);
        }
    }

  free(band);
  printf("lcdtest: bars done (%d)\n", ret);
  return ret;
}

static int lcd_checker(int fd, int size)
{
  fb_coord_t width;
  fb_coord_t height;
  fb_coord_t y;
  fb_coord_t x;
  uint8_t *band;
  int ret;

  if (size <= 0)
    {
      size = 16;
    }

  ret = lcd_get_geometry(fd, &width, &height);
  if (ret < 0)
    {
      return ret;
    }

  band = malloc((size_t)width * 16 * 2);
  if (band == NULL)
    {
      printf("lcdtest: no memory for checker buffer\n");
      return -ENOMEM;
    }

  for (y = 0; y < height && ret == 0; y += 16)
    {
      fb_coord_t y1 = y + 15;
      fb_coord_t r;

      if (y1 >= height)
        {
          y1 = height - 1;
        }

      for (r = y; r <= y1; r++)
        {
          uint8_t *line = band + (size_t)(r - y) * width * 2;

          for (x = 0; x < width; x++)
            {
              bool white = (((x / size) + (r / size)) & 1) != 0;
              uint16_t color = white ? 0xffff : 0x0000;
              line[x * 2] = (uint8_t)(color & 0xff);
              line[x * 2 + 1] = (uint8_t)(color >> 8);
            }
        }

      ret = put_band(fd, y, y1, band, width);
      if (ret < 0)
        {
          printf("lcdtest: checker row %d failed: %d\n", (int)y, ret);
        }
    }

  free(band);
  printf("lcdtest: checker size=%d done (%d)\n", size, ret);
  return ret;
}

static int lcd_timing(int fd, int frames)
{
  struct fb_videoinfo_s vinfo;
  struct timespec start;
  struct timespec end;
  uint8_t *frame;
  size_t bytes;
  int i;
  int ret = 0;
  double total_ms;
  double total_bytes;

  if (frames <= 0)
    {
      frames = 3;
    }

  memset(&vinfo, 0, sizeof(vinfo));
  ret = ioctl(fd, LCDDEVIO_GETVIDEOINFO, (unsigned long)&vinfo);
  if (ret < 0)
    {
      printf("lcdtest: GETVIDEOINFO failed: %d\n", ret);
      return ret;
    }

  bytes = (size_t)vinfo.xres * vinfo.yres * 2;
  frame = malloc(bytes);
  if (frame == NULL)
    {
      printf("lcdtest: no memory for full frame (%u bytes)\n",
             (unsigned)bytes);
      return -ENOMEM;
    }

  for (i = 0; i < (int)bytes; i += 2)
    {
      uint16_t color = (uint16_t)((i * 73) & 0xffff);
      frame[i] = (uint8_t)(color & 0xff);
      frame[i + 1] = (uint8_t)(color >> 8);
    }

  clock_gettime(CLOCK_MONOTONIC, &start);
  for (i = 0; i < frames; i++)
    {
      struct lcddev_area_s area;

      memset(&area, 0, sizeof(area));
      area.row_start = 0;
      area.row_end = vinfo.yres - 1;
      area.col_start = 0;
      area.col_end = vinfo.xres - 1;
      area.stride = vinfo.xres * 2;
      area.data = (FAR uint8_t *)frame;

      ret = ioctl(fd, LCDDEVIO_PUTAREA, &area);
      if (ret < 0)
        {
          printf("lcdtest: timing PUTAREA failed: %d\n", ret);
          break;
        }
    }

  clock_gettime(CLOCK_MONOTONIC, &end);

  total_ms = (double)(end.tv_sec - start.tv_sec) * 1000.0 +
             (double)(end.tv_nsec - start.tv_nsec) / 1.0e6;
  total_bytes = (double)bytes * frames;

  if (ret == 0)
    {
      double seconds = total_ms / 1000.0;
      printf("lcdtest: timing %d frames, %.1f ms/frame, %.1f KB/s\n",
             frames, total_ms / frames,
             seconds > 0.0 ? total_bytes / 1024.0 / seconds : 0.0);
    }

  free(frame);
  return ret;
}

static int lcd_rot(int fd, int rot)
{
  int ret;

  if (rot < 0 || rot > 3)
    {
      printf("lcdtest: rotation must be 0..3\n");
      return -EINVAL;
    }

  ret = ioctl(fd, BK7258_LCDIOC_SET_ROTATION, (unsigned long)rot);
  printf("lcdtest: rotation %d -> %d\n", rot, ret);
  return ret;
}

/* Geometry calibration: /dev/lcd0 draws an expanding ring while
 * /dev/lcd1 shows the current radius in pixels.
 */

#define CALIB_RING_COLOR    0x07e0
#define CALIB_LABEL_WIDTH   128
#define CALIB_LABEL_HEIGHT   48
#define CALIB_FONT_SCALE      4
#define CALIB_GLYPH_W        20
#define CALIB_ADVANCE        24
#define CALIB_TEXT_H         28

static bool calib_ring_pixel(int x, int y, int width, int height,
                             int radius)
{
  int32_t dx2 = 2 * x + 1 - width;
  int32_t dy2 = 2 * y + 1 - height;
  int32_t d2 = dx2 * dx2 + dy2 * dy2;
  int32_t inner;
  int32_t outer;

  if (radius <= 0)
    {
      return false;
    }

  inner = 2 * (radius - 1);
  outer = 2 * (radius + 1);
  if (inner < 0)
    {
      inner = 0;
    }

  return d2 >= inner * inner && d2 <= outer * outer;
}

static int calib_put_run(int fd, int y, int x0, int x1,
                         uint16_t color, uint8_t *line)
{
  int len = x1 - x0 + 1;
  int i;

  for (i = 0; i < len; i++)
    {
      line[i * 2] = (uint8_t)(color & 0xff);
      line[i * 2 + 1] = (uint8_t)(color >> 8);
    }

  return put_rect(fd, y, y, x0, x1, line, len);
}

static int calib_draw_ring(int fd, int width, int height, int radius,
                           uint16_t color, uint8_t *line)
{
  int y;
  int ret = 0;

  for (y = 0; y < height && ret == 0; y++)
    {
      int x = 0;

      while (x < width)
        {
          int x0;
          int x1;

          if (!calib_ring_pixel(x, y, width, height, radius))
            {
              x++;
              continue;
            }

          x0 = x;
          while (x + 1 < width &&
                 calib_ring_pixel(x + 1, y, width, height, radius))
            {
              x++;
            }

          x1 = x;
          ret = calib_put_run(fd, y, x0, x1, color, line);
          x++;
        }
    }

  return ret;
}

static int calib_draw_center(int fd, int width, int height, uint8_t *line)
{
  int y;
  int ret = 0;
  int radius = 3;

  for (y = 0; y < height && ret == 0; y++)
    {
      int32_t dy2 = 2 * y + 1 - height;
      int x = 0;

      while (x < width)
        {
          int32_t dx2;
          int x0;
          int x1;

          dx2 = 2 * x + 1 - width;
          if (dx2 * dx2 + dy2 * dy2 > 4 * radius * radius)
            {
              x++;
              continue;
            }

          x0 = x;
          do
            {
              x++;
              dx2 = 2 * x + 1 - width;
            }
          while (x < width &&
                 dx2 * dx2 + dy2 * dy2 <= 4 * radius * radius);

          x1 = x - 1;
          ret = calib_put_run(fd, y, x0, x1, 0xffff, line);
        }
    }

  return ret;
}

static uint8_t calib_glyph_row(char ch, int row)
{
  static const uint8_t digits[10][7] =
  {
    { 0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e },
    { 0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e },
    { 0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f },
    { 0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e },
    { 0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02 },
    { 0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e },
    { 0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e },
    { 0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },
    { 0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e },
    { 0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c }
  };
  static const uint8_t letter_r[7] =
  {
    0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11
  };
  static const uint8_t equal_sign[7] =
  {
    0x00, 0x1f, 0x00, 0x1f, 0x00, 0x00, 0x00
  };

  if (row < 0 || row >= 7)
    {
      return 0;
    }

  if (ch == 'R')
    {
      return letter_r[row];
    }

  if (ch == '=')
    {
      return equal_sign[row];
    }

  if (ch >= '0' && ch <= '9')
    {
      return digits[ch - '0'][row];
    }

  return 0;
}

static int calib_draw_label(int fd, int width, int height, int radius,
                            uint8_t *band)
{
  char text[8];
  int box_x = (width - CALIB_LABEL_WIDTH) / 2;
  int box_y = (height - CALIB_LABEL_HEIGHT) / 2;
  int text_len;
  int text_w;
  int start_x;
  int start_y;
  int by;
  int ret = 0;

  snprintf(text, sizeof(text), "R=%03d", radius % 1000);
  text_len = (int)strlen(text);
  text_w = (text_len - 1) * CALIB_ADVANCE + CALIB_GLYPH_W;
  start_x = box_x + (CALIB_LABEL_WIDTH - text_w) / 2;
  start_y = box_y + (CALIB_LABEL_HEIGHT - CALIB_TEXT_H) / 2;

  for (by = 0; by < CALIB_LABEL_HEIGHT && ret == 0; by += 16)
    {
      int bh = CALIB_LABEL_HEIGHT - by;
      int ly;

      if (bh > 16)
        {
          bh = 16;
        }

      memset(band, 0, (size_t)CALIB_LABEL_WIDTH * bh * 2);

      for (ly = 0; ly < bh; ly++)
        {
          int gy = box_y + by + ly;
          int ty = gy - start_y;
          uint8_t *line;
          int lx;

          if (ty < 0 || ty >= CALIB_TEXT_H)
            {
              continue;
            }

          line = band + (size_t)ly * CALIB_LABEL_WIDTH * 2;
          for (lx = 0; lx < CALIB_LABEL_WIDTH; lx++)
            {
              int gx = box_x + lx;
              int tx = gx - start_x;
              int ci;
              int col;
              int frow;

              if (tx < 0 || tx >= text_w)
                {
                  continue;
                }

              ci = tx / CALIB_ADVANCE;
              col = (tx % CALIB_ADVANCE) / CALIB_FONT_SCALE;
              frow = ty / CALIB_FONT_SCALE;
              if (ci >= text_len || col >= 5)
                {
                  continue;
                }

              if (calib_glyph_row(text[ci], frow) &
                  (1u << (4 - col)))
                {
                  line[lx * 2] = 0xff;
                  line[lx * 2 + 1] = 0xff;
                }
            }
        }

      ret = put_rect(fd, box_y + by, box_y + by + bh - 1,
                     box_x, box_x + CALIB_LABEL_WIDTH - 1,
                     band, CALIB_LABEL_WIDTH);
    }

  return ret;
}

static int lcd_calib(int hold_ms)
{
  int fd_left;
  int fd_right;
  fb_coord_t width_left;
  fb_coord_t height_left;
  fb_coord_t width_right;
  fb_coord_t height_right;
  uint8_t *line = NULL;
  uint8_t *band = NULL;
  int old_radius = 0;
  int radius;
  int ret = 0;

  fd_left = lcd_open(0);
  if (fd_left < 0)
    {
      return -1;
    }

  fd_right = lcd_open(1);
  if (fd_right < 0)
    {
      close(fd_left);
      return -1;
    }

  lcd_show_power(fd_left, 1);
  lcd_show_power(fd_right, 1);

  ret = lcd_get_geometry(fd_left, &width_left, &height_left);
  if (ret == 0)
    {
      ret = lcd_get_geometry(fd_right, &width_right, &height_right);
    }

  if (ret == 0)
    {
      line = malloc((size_t)width_left * 2);
      band = malloc((size_t)CALIB_LABEL_WIDTH * 16 * 2);
      if (line == NULL || band == NULL)
        {
          printf("lcdtest: no memory for calib buffers\n");
          ret = -ENOMEM;
        }
    }

  if (ret == 0)
    {
      lcd_solid(fd_left, 0x0000);
      lcd_solid(fd_right, 0x0000);
      calib_draw_center(fd_left, (int)width_left, (int)height_left, line);
      printf("lcdtest: calib ring on /dev/lcd0, radius on /dev/lcd1, "
             "hold %d ms\n", hold_ms);
      fflush(stdout);

      for (radius = 40; radius <= 80 && ret == 0; radius += 2)
        {
          if (old_radius > 0)
            {
              ret = calib_draw_ring(fd_left, (int)width_left,
                                    (int)height_left, old_radius,
                                    0x0000, line);
            }

          if (ret == 0)
            {
              ret = calib_draw_ring(fd_left, (int)width_left,
                                    (int)height_left, radius,
                                    CALIB_RING_COLOR, line);
            }

          if (ret == 0)
            {
              ret = calib_draw_label(fd_right, (int)width_right,
                                     (int)height_right, radius, band);
            }

          printf("lcdtest: calib radius=%d\n", radius);
          fflush(stdout);

          if (ret == 0 && hold_ms > 0)
            {
              usleep((useconds_t)hold_ms * 1000u);
            }

          old_radius = radius;
        }
    }

  if (band != NULL)
    {
      free(band);
    }

  if (line != NULL)
    {
      free(line);
    }

  close(fd_right);
  close(fd_left);
  printf("lcdtest: calib done (%d)\n", ret);
  return ret;
}

static void usage(void)
{
  printf("Usage: lcdtest [-d <devno>] <command> [args]\n"
         "  info\n"
         "  power <0|1>\n"
         "  solid <RRGGBB>\n"
         "  bars\n"
         "  checker [size]\n"
         "  rot <0..3>\n"
         "  timing [frames]\n"
         "  calib [hold_ms]\n"
         "  all\n"
         "Default device is /dev/lcd0; -d 1 selects /dev/lcd1.\n"
         "calib draws an expanding ring (r=40..80) on /dev/lcd0 and the\n"
         "radius on /dev/lcd1; hold_ms defaults to 700.\n");
}

static int lcd_all(int fd, int devno)
{
  int ret;

  ret = lcd_info(fd, devno);
  if (ret < 0)
    {
      return ret;
    }

  lcd_show_power(fd, 1);
  usleep(100000);
  ret = lcd_solid(fd, 0xf800);
  if (ret < 0)
    {
      return ret;
    }

  usleep(500000);
  lcd_bars(fd);
  usleep(500000);
  lcd_checker(fd, 16);
  usleep(500000);
  lcd_timing(fd, 3);
  usleep(500000);
  lcd_rot(fd, 0);
  return 0;
}

int main(int argc, char *argv[])
{
  int devno = 0;
  int argi = 1;
  int fd;
  int ret = 0;

  if (argc >= 4 && strcmp(argv[1], "-d") == 0)
    {
      devno = atoi(argv[2]);
      argi = 3;
    }

  if (argc <= argi)
    {
      usage();
      return 1;
    }

  if (strcmp(argv[argi], "calib") == 0)
    {
      int hold_ms = argc > argi + 1 ? atoi(argv[argi + 1]) : 700;

      if (hold_ms < 0)
        {
          hold_ms = 0;
        }

      ret = lcd_calib(hold_ms);
      fflush(stdout);
      return ret < 0 ? 1 : 0;
    }

  fd = lcd_open(devno);
  if (fd < 0)
    {
      return 1;
    }

  if (strcmp(argv[argi], "info") == 0)
    {
      ret = lcd_info(fd, devno);
    }
  else if (strcmp(argv[argi], "power") == 0)
    {
      if (argc <= argi + 1)
        {
          usage();
          ret = -EINVAL;
        }
      else
        {
          ret = lcd_show_power(fd, atoi(argv[argi + 1]) ? 1 : 0);
        }
    }
  else if (strcmp(argv[argi], "solid") == 0)
    {
      uint32_t rgb;

      if (argc <= argi + 1 || parse_hex(argv[argi + 1], &rgb) < 0)
        {
          printf("lcdtest: solid requires RRGGBB\n");
          ret = -EINVAL;
        }
      else
        {
          ret = lcd_solid(fd, rgb888_to_rgb565(rgb));
        }
    }
  else if (strcmp(argv[argi], "bars") == 0)
    {
      ret = lcd_bars(fd);
    }
  else if (strcmp(argv[argi], "checker") == 0)
    {
      ret = lcd_checker(fd,
                        argc > argi + 1 ? atoi(argv[argi + 1]) : 16);
    }
  else if (strcmp(argv[argi], "rot") == 0)
    {
      if (argc <= argi + 1)
        {
          usage();
          ret = -EINVAL;
        }
      else
        {
          ret = lcd_rot(fd, atoi(argv[argi + 1]));
        }
    }
  else if (strcmp(argv[argi], "timing") == 0)
    {
      ret = lcd_timing(fd,
                       argc > argi + 1 ? atoi(argv[argi + 1]) : 3);
    }
  else if (strcmp(argv[argi], "all") == 0)
    {
      ret = lcd_all(fd, devno);
    }
  else
    {
      usage();
      ret = -EINVAL;
    }

  close(fd);
  fflush(stdout);
  return ret < 0 ? 1 : 0;
}
