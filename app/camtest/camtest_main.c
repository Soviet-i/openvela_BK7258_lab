/****************************************************************************
 * BK7258 GC2145 DVP camera test application
 *
 * SPDX-License-Identifier: Apache-2.0
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arch/board/bk7258_camera.h>

static void print_usage(void)
{
  printf("Usage: camtest <cmd> [args]\n");
  printf("  pwrdump              dump power/clock/IRQ/PSRAM regs\n");
  printf("  id                   probe GC2145 chip ID via SCCB\n");
  printf("  io                   verify DVP P29-P39 pin mux/restore\n");
  printf("  buf                  alloc & verify 64B-aligned PSRAM double buffers\n");
  printf("  init                 power + MCLK + GC2145 640x480 VYUY init\n");
  printf("  sync                 count VSYNC / YUV_ARRIVED IRQs\n");
  printf("  grab                 single-frame DMA capture to PSRAM\n");
  printf("  stream [n]           continuous ping-pong capture (default 30)\n");
  printf("  preview [n] [dev] [uv] capture + display (default 60, 1, 1=VYUY 0=UYVY)\n");
  printf("  cycle [r] [n]        repeat init->stream->stop r times (default 10, 10)\n");
  printf("  stop                 stop DVP, power off sensor, free PSRAM buffers\n");
}

int main(int argc, char *argv[])
{
  if (argc < 2)
    {
      print_usage();
      return 1;
    }

  if (strcmp(argv[1], "pwrdump") == 0)
    {
      return bk7258_camera_pwrdump() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "id") == 0)
    {
      return bk7258_camera_id() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "io") == 0)
    {
      return bk7258_camera_io() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "buf") == 0)
    {
      return bk7258_camera_buf() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "init") == 0)
    {
      return bk7258_camera_init() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "sync") == 0)
    {
      return bk7258_camera_sync() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "grab") == 0)
    {
      return bk7258_camera_grab() < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "stream") == 0)
    {
      int n = (argc >= 3) ? atoi(argv[2]) : 30;
      return bk7258_camera_stream(n) < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "preview") == 0)
    {
      int n = (argc >= 3) ? atoi(argv[2]) : 60;
      int dev = (argc >= 4) ? atoi(argv[3]) : 1;
      int uv = (argc >= 5) ? atoi(argv[4]) : 1;
      return bk7258_camera_preview(n, dev, uv) < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "cycle") == 0)
    {
      int r = (argc >= 3) ? atoi(argv[2]) : 10;
      int n = (argc >= 4) ? atoi(argv[3]) : 10;
      return bk7258_camera_cycle(r, n) < 0 ? 1 : 0;
    }
  else if (strcmp(argv[1], "stop") == 0)
    {
      return bk7258_camera_stop() < 0 ? 1 : 0;
    }

  print_usage();
  return 1;
}
