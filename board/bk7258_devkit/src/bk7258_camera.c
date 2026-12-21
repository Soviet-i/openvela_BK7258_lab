/****************************************************************************
 * BK7258 DevKit GC2145 DVP camera driver with PSRAM ping-pong double buffer
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Derived from: open-vela/contest2026_098_zhanshangxingguang@65da7e24
 *               board/contest_board/src/bk7258_camera.c
 *               open-vela/contest2026_264_VelaSightsuixingAIzhinengyanjing@cdc88286
 *               board/beken/chips/bk7258/bk7258_yuv_buf.c
 *
 * Licensed to the Apache Software Foundation (ASF) under one or more
 * contributor license agreements.  See the NOTICE file distributed with
 * this work for additional information regarding copyright ownership.  The
 * ASF licenses this file to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance with the
 * License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  See the
 * License for the specific language governing permissions and limitations
 * under the License.
 *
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

#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/semaphore.h>
#include <nuttx/spinlock.h>
#if defined(CONFIG_BK7258_LCD) && defined(CONFIG_LCD_DEV)
#  include <nuttx/lcd/lcd_dev.h>
#endif

#include "../include/board.h"
#include "../include/bk7258_camera.h"
#include "bk7258_psram.h"
#include "hardware/bk7258_psram.h"
#include "hardware/bk7258_sysctrl.h"

#ifdef CONFIG_BK7258_CAMERA

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* R1 v1.1 camera pinout (no overlap with UART0/LED/LCD/Audio PA) */

#define CAM_PIN_SDA               43
#define CAM_PIN_SCL               42
#define CAM_PIN_RST               28  /* active-low */
#define CAM_PIN_PWR_CTL           49  /* active-high */
#define CAM_PIN_MCLK              27  /* CIS_CLK (func=1) */

#define DVP_PIN_FIRST             29  /* P29=PCLK, P30=HSYNC, P31=VSYNC, P32..39=D0..7 */
#define DVP_PIN_LAST              39
#define DVP_PIN_COUNT             (DVP_PIN_LAST - DVP_PIN_FIRST + 1)

/* GPIO bit definitions (BK7258 AON GPIO) */

#define CAM_GPIO_INPUT            (1u << 0)
#define CAM_GPIO_OUTPUT           (1u << 1)
#define CAM_GPIO_INPUT_EN         (1u << 2)
#define CAM_GPIO_OUTPUT_EN        (1u << 3) /* active-low: 0=enabled */
#define CAM_GPIO_PULL_MODE        (1u << 4)
#define CAM_GPIO_PULL_EN          (1u << 5)
#define CAM_GPIO_2ND_FUNC         (1u << 6)

/* GC2145 SCCB parameters */

#define GC2145_SCCB_ADDR          0x3cu
#define GC2145_REG_ID_H           0xf0u
#define GC2145_REG_ID_L           0xf1u
#define GC2145_ID_EXPECTED        0x2145u
#define SCCB_HALF_PERIOD_US       5u
#define SCCB_TIMEOUT_ITER         1000

/* BK7258 SYSCTRL clock & power registers */

#define CAM_SYS_BASE              BK7258_BOARD_SYS_REG_BASE
#define CAM_CLK_DIV_REG           (CAM_SYS_BASE + 0x28u)
#define CAM_DEV_CLK_REG           (CAM_SYS_BASE + 0x30u)
#define CAM_CLK_EN_REG            (CAM_SYS_BASE + 0x34u)
#define CAM_PWR_WAKEUP_REG        (CAM_SYS_BASE + 0x40u)
#define CAM_PWD_VIDP_BIT          (1u << 7)  /* 0=VIDP on, 1=VIDP off */
#define CAM_GPIO_FUNC_24_31_REG   (CAM_SYS_BASE + 0xccu)

#define CAM_CKSEL_AUXS_CIS        3u
#define CAM_CKDIV_24MHZ           19u
#define CAM_CKSEL_POS             15u
#define CAM_CKSEL_MASK            0x3u
#define CAM_CKDIV_POS             17u
#define CAM_CKDIV_MASK            0x1fu
#define CAM_H264_CLKEN_BIT        (1u << 0)
#define CAM_YUV_BUF_CLKEN_BIT     (1u << 3)
#define CAM_CIS_AUXS_CKEN_BIT     (1u << 9)
#define CAM_P27_FUNC_SHIFT        12u
#define CAM_P27_FUNC_MASK         0xfu
#define CAM_P27_FUNC_CIS_CLK      1u

/* CIS / YUV_BUF controller (0x48020000) */

#define YUV_BUF_REG_BASE          0x48020000u
#define YUV_BUF_REG_0x02          (YUV_BUF_REG_BASE + 0x02u * 4u) /* GLOBAL_CTRL */
#define YUV_BUF_REG_0x04          (YUV_BUF_REG_BASE + 0x04u * 4u) /* CTRL */
#define YUV_BUF_REG_0x05          (YUV_BUF_REG_BASE + 0x05u * 4u) /* PIXEL */
#define YUV_BUF_REG_0x08          (YUV_BUF_REG_BASE + 0x08u * 4u) /* EM_BASE_ADDR */
#define YUV_BUF_REG_0x09          (YUV_BUF_REG_BASE + 0x09u * 4u) /* INT_EN */
#define YUV_BUF_REG_0x0a          (YUV_BUF_REG_BASE + 0x0au * 4u) /* INT_STATUS */
#define YUV_BUF_REG_0x0b          (YUV_BUF_REG_BASE + 0x0bu * 4u) /* INT_MASKS */
#define YUV_BUF_REG_0x0c          (YUV_BUF_REG_BASE + 0x0cu * 4u) /* EMR_BASE_ADDR */
#define YUV_BUF_REG_0x0d          (YUV_BUF_REG_BASE + 0x0du * 4u) /* RESIZE_PIXEL */

#define YUV_BUF_GLOBAL_SOFT_RESET (1u << 0)
#define YUV_BUF_GLOBAL_CLK_GATE   (1u << 1)

/* Exact BK7258 yuv_buf_struct.h bit positions (bk_avdk_smp v3.1.1) */

#define YUV_BUF_CTRL_YUV_MODE     (1u << 0)
#define YUV_BUF_CTRL_FMT_SEL_MASK (0x3u << 2)
#define YUV_BUF_CTRL_FMT_YUYV     (0u << 2)
#define YUV_BUF_CTRL_HSYNC_REV    (1u << 6)
#define YUV_BUF_CTRL_VSYNC_REV    (1u << 7)
#define YUV_BUF_CTRL_SYNC_EDGE    (1u << 9)   /* edge-triggered VSYNC/HSYNC */
#define YUV_BUF_CTRL_MCLK_DIV_MSK (0x3u << 10)
#define YUV_BUF_CTRL_MCLK_DIV_3   (0x3u << 10)
#define YUV_BUF_CTRL_H264_MODE    (1u << 12)
#define YUV_BUF_CTRL_BPS_CIS      (1u << 13)
#define YUV_BUF_CTRL_MEMREV       (1u << 14)
#define YUV_BUF_CTRL_SOI_HSYNC    (1u << 19)  /* align frame start to HSYNC */
#define YUV_BUF_INT_MASKS_DEFAULT ((1u << 2) | (1u << 3) | (1u << 4))

#define YUV_BUF_PIXEL_X_MASK      0xffu
#define YUV_BUF_PIXEL_Y_MASK      0xff00u
#define YUV_BUF_PIXEL_Y_POS       8u
#define YUV_BUF_PIXEL_BLK_MASK    0xffff0000u
#define YUV_BUF_PIXEL_BLK_POS     16u

#define YUV_BUF_INT_VSYNC_NEGE    (1u << 0)
#define YUV_BUF_INT_YUV_ARV       (1u << 1)
#define YUV_BUF_INT_RES_ERR       (1u << 6)
#define YUV_BUF_INT_STATUS_MASK   0x1ffu

/* BK7258 YUVB external IRQ = 58 -> NuttX IRQ = 16 + 58 = 74.
 * bk7258_irq.c up_enable_irq() routes BK7258_CPU1_IRQ_EN1 automatically.
 */

#define CAM_IRQ_YUVB              (16 + 58)

/* Capture and preview geometry */

#define CAM_HRES                  640
#define CAM_VRES                  480
#define CAM_BPP                   2
#define CAM_FRAME_SIZE            (CAM_HRES * CAM_VRES * CAM_BPP) /* 614400 B */
#define CAM_BUF_ALIGN             64u
#define CAM_BUF_COUNT             2

#define PREVIEW_W                 160
#define PREVIEW_H                 160
#define PREVIEW_BYTES             (PREVIEW_W * PREVIEW_H * 2) /* 51200 B */

/****************************************************************************
 * Private Types
 ****************************************************************************/

typedef struct
{
  uint32_t  cfg;
  uint32_t  func;
  int       pin;
  uintptr_t cfg_addr;
  uintptr_t func_addr;
} cam_gpio_state_t;

typedef struct
{
  uint32_t clk_div;
  uint32_t clk_en;
  uint32_t func2431;
  uint32_t p27_cfg;
  bool     valid;
} cam_mclk_state_t;

typedef struct
{
  uint32_t pwr_vidp;
  uint32_t clk_en;
  uint32_t global_ctrl;
  bool     valid;
} cam_dvp_mod_state_t;

typedef struct
{
  uint32_t ctrl;
  uint32_t pixel;
  uint32_t em_base;
  uint32_t int_en;
  bool     valid;
} cam_dvp_ctrl_state_t;

/****************************************************************************
 * Private Data
 ****************************************************************************/

static cam_gpio_state_t g_dvp_state[DVP_PIN_COUNT];
static bool g_dvp_pins_configed = false;

static cam_dvp_mod_state_t g_dvp_mod_saved = { .valid = false };
static bool g_dvp_mod_enabled = false;

static cam_dvp_ctrl_state_t g_dvp_ctrl_saved = { .valid = false };
static bool g_dvp_ctrl_configed = false;
static bool g_dvp_irq_attached = false;

/* PSRAM double buffers (allocated from CPU1 AP PSRAM heap, 64B aligned) */

static void *g_frame_raw[CAM_BUF_COUNT] = { NULL, NULL };
static volatile uint8_t *g_frame_buf[CAM_BUF_COUNT] = { NULL, NULL };
static bool g_framebuf_allocated = false;

/* Ping-pong double-buffer ownership state:
 *   g_cur_buf   : index currently written by DVP DMA (0 or 1)
 *   g_ready_buf : completed frame waiting for consumer (-1 if none)
 *   g_busy_buf  : frame locked by consumer (-1 if none)
 * Invariant: g_cur_buf != g_busy_buf at all times -> zero tearing.
 */

static sem_t g_frame_sem;
static bool g_sem_inited = false;
static volatile bool g_stream_active = false;
static volatile int g_cur_buf = 0;
static volatile int g_ready_buf = -1;
static volatile int g_busy_buf = -1;
static volatile uint32_t g_vsync_count = 0;
static volatile uint32_t g_frame_count = 0;
static volatile uint32_t g_pingpong_count = 0;
static volatile uint32_t g_drop_count = 0;
static volatile uint32_t g_res_err_count = 0;

/* GC2145 init & 640x480 tables (Apache-2.0, ARMino dvp_gc2145.c via ref_098) */

static const uint8_t gc2145_init[][2] =
{
  {0xfe, 0xf0},
  {0xfe, 0xf0},
  {0xfe, 0xf0},
  {0xfc, 0x06},
  {0xf6, 0x00},
  {0xf7, 0x1d},
  {0xf8, 0x84},
  {0xfa, 0x00},
  {0xf9, 0xfe},
  {0xf2, 0x00},
  {0xfe, 0x00},
  {0x03, 0x04},
  {0x04, 0xe2},
  {0x09, 0x00},
  {0x0a, 0x00},
  {0x0b, 0x00},
  {0x0c, 0x00},
  {0x0d, 0x04},
  {0x0e, 0xc0},
  {0x0f, 0x06},
  {0x10, 0x52},
  {0x12, 0x2e},
  {0x17, 0x14},
  {0x18, 0x22},
  {0x19, 0x0e},
  {0x1a, 0x01},
  {0x1b, 0x4b},
  {0x1c, 0x07},
  {0x1d, 0x10},
  {0x1e, 0x88},
  {0x1f, 0x78},
  {0x20, 0x03},
  {0x21, 0x40},
  {0x22, 0xa0},
  {0x24, 0x16},
  {0x25, 0x01},
  {0x26, 0x10},
  {0x2d, 0x60},
  {0x30, 0x01},
  {0x31, 0x90},
  {0x33, 0x06},
  {0x34, 0x01},
  {0xfe, 0x00},
  {0x80, 0x7f},
  {0x81, 0x26},
  {0x82, 0xfa},
  {0x83, 0x00},
  {0x84, 0x02},  /* output format (PSRAM byte order = VYUY) */
  {0x86, 0x03},
  {0x88, 0x03},
  {0x89, 0x03},
  {0x85, 0x08},
  {0x8a, 0x00},
  {0x8b, 0x00},
  {0xb0, 0x55},
  {0xc3, 0x00},
  {0xc4, 0x80},
  {0xc5, 0x90},
  {0xc6, 0x3b},
  {0xc7, 0x46},
  {0xec, 0x06},
  {0xed, 0x04},
  {0xee, 0x60},
  {0xef, 0x90},
  {0xb6, 0x01},
  {0x90, 0x01},
  {0x91, 0x00},
  {0x92, 0x00},
  {0x93, 0x00},
  {0x94, 0x00},
  {0x95, 0x04},
  {0x96, 0xb0},
  {0x97, 0x06},
  {0x98, 0x40},
  {0xfe, 0x00},
  {0x40, 0x42},
  {0x41, 0x00},
  {0x43, 0x5b},
  {0x5e, 0x00},
  {0x5f, 0x00},
  {0x60, 0x00},
  {0x61, 0x00},
  {0x62, 0x00},
  {0x63, 0x00},
  {0x64, 0x00},
  {0x65, 0x00},
  {0x66, 0x20},
  {0x67, 0x20},
  {0x68, 0x20},
  {0x69, 0x20},
  {0x76, 0x00},
  {0x6a, 0x08},
  {0x6b, 0x08},
  {0x6c, 0x08},
  {0x6d, 0x08},
  {0x6e, 0x08},
  {0x6f, 0x08},
  {0x70, 0x08},
  {0x71, 0x08},
  {0x76, 0x00},
  {0x72, 0xf0},
  {0x7e, 0x3c},
  {0x7f, 0x00},
  {0xfe, 0x02},
  {0x48, 0x15},
  {0x49, 0x00},
  {0x4b, 0x0b},
  {0xfe, 0x00},
  {0xfe, 0x01},
  {0x01, 0x04},
  {0x02, 0xc0},
  {0x03, 0x04},
  {0x04, 0x90},
  {0x05, 0x30},
  {0x06, 0x90},
  {0x07, 0x30},
  {0x08, 0x80},
  {0x09, 0x00},
  {0x0a, 0x82},
  {0x0b, 0x11},
  {0x0c, 0x10},
  {0x11, 0x10},
  {0x13, 0x7b},
  {0x17, 0x00},
  {0x1c, 0x11},
  {0x1e, 0x61},
  {0x1f, 0x35},
  {0x20, 0x40},
  {0x22, 0x40},
  {0x23, 0x20},
  {0xfe, 0x02},
  {0x0f, 0x04},
  {0xfe, 0x01},
  {0x12, 0x35},
  {0x15, 0xb0},
  {0x10, 0x31},
  {0x3e, 0x28},
  {0x3f, 0xb0},
  {0x40, 0x90},
  {0x41, 0x0f},
  {0xfe, 0x02},
  {0x90, 0x6c},
  {0x91, 0x03},
  {0x92, 0xcb},
  {0x94, 0x33},
  {0x95, 0x84},
  {0x97, 0x65},
  {0xa2, 0x11},
  {0xfe, 0x00},
  {0xfe, 0x02},
  {0x80, 0xc1},
  {0x81, 0x08},
  {0x82, 0x05},
  {0x83, 0x08},
  {0x84, 0x0a},
  {0x86, 0xf0},
  {0x87, 0x50},
  {0x88, 0x15},
  {0x89, 0xb0},
  {0x8a, 0x30},
  {0x8b, 0x10},
  {0xfe, 0x01},
  {0x21, 0x04},
  {0xfe, 0x02},
  {0xa3, 0x50},
  {0xa4, 0x20},
  {0xa5, 0x40},
  {0xa6, 0x80},
  {0xab, 0x40},
  {0xae, 0x0c},
  {0xb3, 0x46},
  {0xb4, 0x64},
  {0xb6, 0x38},
  {0xb7, 0x01},
  {0xb9, 0x2b},
  {0x3c, 0x04},
  {0x3d, 0x15},
  {0x4b, 0x06},
  {0x4c, 0x20},
  {0xfe, 0x00},
  {0xfe, 0x02},
  {0x10, 0x09},
  {0x11, 0x0d},
  {0x12, 0x13},
  {0x13, 0x19},
  {0x14, 0x27},
  {0x15, 0x37},
  {0x16, 0x45},
  {0x17, 0x53},
  {0x18, 0x69},
  {0x19, 0x7d},
  {0x1a, 0x8f},
  {0x1b, 0x9d},
  {0x1c, 0xa9},
  {0x1d, 0xbd},
  {0x1e, 0xcd},
  {0x1f, 0xd9},
  {0x20, 0xe3},
  {0x21, 0xea},
  {0x22, 0xef},
  {0x23, 0xf5},
  {0x24, 0xf9},
  {0x25, 0xff},
  {0xfe, 0x00},
  {0xc6, 0x20},
  {0xc7, 0x2b},
  {0xfe, 0x02},
  {0x26, 0x0f},
  {0x27, 0x14},
  {0x28, 0x19},
  {0x29, 0x1e},
  {0x2a, 0x27},
  {0x2b, 0x33},
  {0x2c, 0x3b},
  {0x2d, 0x45},
  {0x2e, 0x59},
  {0x2f, 0x69},
  {0x30, 0x7c},
  {0x31, 0x89},
  {0x32, 0x98},
  {0x33, 0xae},
  {0x34, 0xc0},
  {0x35, 0xcf},
  {0x36, 0xda},
  {0x37, 0xe2},
  {0x38, 0xe9},
  {0x39, 0xf3},
  {0x3a, 0xf9},
  {0x3b, 0xff},
  {0xfe, 0x02},
  {0xd1, 0x32},
  {0xd2, 0x32},
  {0xd3, 0x40},
  {0xd6, 0xf0},
  {0xd7, 0x10},
  {0xd8, 0xda},
  {0xdd, 0x14},
  {0xde, 0x86},
  {0xed, 0x80},
  {0xee, 0x00},
  {0xef, 0x3f},
  {0xd8, 0xd8},
  {0xfe, 0x01},
  {0x9f, 0x40},
  {0xfe, 0x01},
  {0xc2, 0x14},
  {0xc3, 0x0d},
  {0xc4, 0x0c},
  {0xc8, 0x15},
  {0xc9, 0x0d},
  {0xca, 0x0a},
  {0xbc, 0x24},
  {0xbd, 0x10},
  {0xbe, 0x0b},
  {0xb6, 0x25},
  {0xb7, 0x16},
  {0xb8, 0x15},
  {0xc5, 0x00},
  {0xc6, 0x00},
  {0xc7, 0x00},
  {0xcb, 0x00},
  {0xcc, 0x00},
  {0xcd, 0x00},
  {0xbf, 0x07},
  {0xc0, 0x00},
  {0xc1, 0x00},
  {0xb9, 0x00},
  {0xba, 0x00},
  {0xbb, 0x00},
  {0xaa, 0x01},
  {0xab, 0x01},
  {0xac, 0x00},
  {0xad, 0x05},
  {0xae, 0x06},
  {0xaf, 0x0e},
  {0xb0, 0x0b},
  {0xb1, 0x07},
  {0xb2, 0x06},
  {0xb3, 0x17},
  {0xb4, 0x0e},
  {0xb5, 0x0e},
  {0xd0, 0x09},
  {0xd1, 0x00},
  {0xd2, 0x00},
  {0xd6, 0x08},
  {0xd7, 0x00},
  {0xd8, 0x00},
  {0xd9, 0x00},
  {0xda, 0x00},
  {0xdb, 0x00},
  {0xd3, 0x0a},
  {0xd4, 0x00},
  {0xd5, 0x00},
  {0xa4, 0x00},
  {0xa5, 0x00},
  {0xa6, 0x77},
  {0xa7, 0x77},
  {0xa8, 0x77},
  {0xa9, 0x77},
  {0xa1, 0x80},
  {0xa2, 0x80},
  {0xfe, 0x01},
  {0xdf, 0x0d},
  {0xdc, 0x25},
  {0xdd, 0x30},
  {0xe0, 0x77},
  {0xe1, 0x80},
  {0xe2, 0x77},
  {0xe3, 0x90},
  {0xe6, 0x90},
  {0xe7, 0xa0},
  {0xe8, 0x90},
  {0xe9, 0xa0},
  {0xfe, 0x00},
  {0xfe, 0x01},
  {0x4f, 0x00},
  {0x4f, 0x00},
  {0x4b, 0x01},
  {0x4f, 0x00},
  {0x4c, 0x01},
  {0x4d, 0x71},
  {0x4e, 0x01},
  {0x4c, 0x01},
  {0x4d, 0x91},
  {0x4e, 0x01},
  {0x4c, 0x01},
  {0x4d, 0x70},
  {0x4e, 0x01},
  {0x4c, 0x01},
  {0x4d, 0x90},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0xb0},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0x8f},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0x6f},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0xaf},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0xd0},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0xf0},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0xcf},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0xef},
  {0x4e, 0x02},
  {0x4c, 0x01},
  {0x4d, 0x6e},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x8e},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xae},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xce},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x4d},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x6d},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x8d},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xad},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xcd},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x4c},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x6c},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x8c},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xac},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xcc},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xcb},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x4b},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x6b},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x8b},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0xab},
  {0x4e, 0x03},
  {0x4c, 0x01},
  {0x4d, 0x8a},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0xaa},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0xca},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0xca},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0xc9},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0x8a},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0x89},
  {0x4e, 0x04},
  {0x4c, 0x01},
  {0x4d, 0xa9},
  {0x4e, 0x04},
  {0x4c, 0x02},
  {0x4d, 0x0b},
  {0x4e, 0x05},
  {0x4c, 0x02},
  {0x4d, 0x0a},
  {0x4e, 0x05},
  {0x4c, 0x01},
  {0x4d, 0xeb},
  {0x4e, 0x05},
  {0x4c, 0x01},
  {0x4d, 0xea},
  {0x4e, 0x05},
  {0x4c, 0x02},
  {0x4d, 0x09},
  {0x4e, 0x05},
  {0x4c, 0x02},
  {0x4d, 0x29},
  {0x4e, 0x05},
  {0x4c, 0x02},
  {0x4d, 0x2a},
  {0x4e, 0x05},
  {0x4c, 0x02},
  {0x4d, 0x4a},
  {0x4e, 0x05},
  {0x4c, 0x02},
  {0x4d, 0x8a},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0x49},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0x69},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0x89},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0xa9},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0x48},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0x68},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0x69},
  {0x4e, 0x06},
  {0x4c, 0x02},
  {0x4d, 0xca},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xc9},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xe9},
  {0x4e, 0x07},
  {0x4c, 0x03},
  {0x4d, 0x09},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xc8},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xe8},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xa7},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xc7},
  {0x4e, 0x07},
  {0x4c, 0x02},
  {0x4d, 0xe7},
  {0x4e, 0x07},
  {0x4c, 0x03},
  {0x4d, 0x07},
  {0x4e, 0x07},
  {0x4f, 0x01},
  {0x50, 0x80},
  {0x51, 0xa8},
  {0x52, 0x47},
  {0x53, 0x38},
  {0x54, 0xc7},
  {0x56, 0x0e},
  {0x58, 0x08},
  {0x5b, 0x00},
  {0x5c, 0x74},
  {0x5d, 0x8b},
  {0x61, 0xdb},
  {0x62, 0xb8},
  {0x63, 0x86},
  {0x64, 0xc0},
  {0x65, 0x04},
  {0x67, 0xa8},
  {0x68, 0xb0},
  {0x69, 0x00},
  {0x6a, 0xa8},
  {0x6b, 0xb0},
  {0x6c, 0xaf},
  {0x6d, 0x8b},
  {0x6e, 0x50},
  {0x6f, 0x18},
  {0x73, 0xf0},
  {0x70, 0x0d},
  {0x71, 0x60},
  {0x72, 0x80},
  {0x74, 0x01},
  {0x75, 0x01},
  {0x7f, 0x0c},
  {0x76, 0x70},
  {0x77, 0x58},
  {0x78, 0xa0},
  {0x79, 0x5e},
  {0x7a, 0x54},
  {0x7b, 0x58},
  {0xfe, 0x00},
  {0xfe, 0x02},
  {0xc0, 0x01},
  {0xc1, 0x44},
  {0xc2, 0xfd},
  {0xc3, 0x04},
  {0xc4, 0xF0},
  {0xc5, 0x48},
  {0xc6, 0xfd},
  {0xc7, 0x46},
  {0xc8, 0xfd},
  {0xc9, 0x02},
  {0xca, 0xe0},
  {0xcb, 0x45},
  {0xcc, 0xec},
  {0xcd, 0x48},
  {0xce, 0xf0},
  {0xcf, 0xf0},
  {0xe3, 0x0c},
  {0xe4, 0x4b},
  {0xe5, 0xe0},
  {0xfe, 0x01},
  {0x9f, 0x40},
  {0xfe, 0x00},
  {0xfe, 0x00},
  {0xf2, 0x0f},
  {0xfe, 0x02},
  {0x40, 0xbf},
  {0x46, 0xcf},
  {0xfe, 0x00},
  {0xfe, 0x00},
  {0x24, 0xff},
  {0xfe, 0x00},
};

static const uint8_t gc2145_640x480[][2] =
{
  {0xfe, 0x00},
  {0x05, 0x01},
  {0x06, 0x56},
  {0x07, 0x00},
  {0x08, 0x32},
  {0xfe, 0x01},
  {0x25, 0x00},
  {0x26, 0xfa},
  {0x27, 0x04},
  {0x28, 0xe2},
  {0x29, 0x04},
  {0x2a, 0xe2},
  {0x2b, 0x04},
  {0x2c, 0xe2},
  {0x2d, 0x04},
  {0x2e, 0xe2},
  {0xfe, 0x00},
  {0xfe, 0x00},
  {0xfe, 0x00},
  {0xf8, 0x85},
  {0xfa, 0x00},
  {0xfe, 0x00},
  {0x09, 0x00},
  {0x0a, 0x78},
  {0x0b, 0x00},
  {0x0c, 0xA0},
  {0x0d, 0x03},
  {0x0e, 0xd0},
  {0x0f, 0x05},
  {0x10, 0x10},
  {0xfd, 0x01},
  {0x90, 0x01},
  {0x91, 0x00},
  {0x92, 0x00},
  {0x93, 0x00},
  {0x94, 0x00},
  {0x95, 0x01},
  {0x96, 0xe0},
  {0x97, 0x02},
  {0x98, 0x80},
};

/****************************************************************************
 * Low-level MMIO & Timing Helpers
 ****************************************************************************/

static inline uint32_t cam_read32(uintptr_t addr)
{
  return *(volatile uint32_t *)addr;
}

static inline void cam_write32(uintptr_t addr, uint32_t val)
{
  *(volatile uint32_t *)addr = val;
}

static inline uintptr_t cam_gpio_cfg_addr(int pin)
{
  return BK7258_BOARD_AON_GPIO_BASE + (uintptr_t)pin * 4u;
}

static inline uintptr_t cam_gpio_func_addr(int pin)
{
  return BK7258_BOARD_GPIO_FUNC_BASE + (uintptr_t)(pin / 8) * 4u;
}

static uint64_t cam_now_us(void)
{
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000u);
}

/****************************************************************************
 * GPIO & Open-Drain SCCB Helpers
 ****************************************************************************/

static void cam_gpio_save(int pin, cam_gpio_state_t *s)
{
  int shift = (pin & 7) * 4;

  s->pin       = pin;
  s->cfg_addr  = cam_gpio_cfg_addr(pin);
  s->func_addr = cam_gpio_func_addr(pin);
  s->cfg       = cam_read32(s->cfg_addr);
  s->func      = (cam_read32(s->func_addr) >> shift) & 0xfu;
}

static void cam_gpio_restore(const cam_gpio_state_t *s)
{
  int shift = (s->pin & 7) * 4;
  uint32_t val;

  cam_write32(s->cfg_addr, s->cfg);
  val = cam_read32(s->func_addr);
  val &= ~(0xfu << shift);
  val |= (s->func & 0xfu) << shift;
  cam_write32(s->func_addr, val);
}

static void cam_gpio_drive_low(int pin)
{
  uintptr_t addr = cam_gpio_cfg_addr(pin);
  uint32_t cfg = cam_read32(addr);

  cfg &= ~(CAM_GPIO_2ND_FUNC | CAM_GPIO_OUTPUT | CAM_GPIO_OUTPUT_EN);
  cam_write32(addr, cfg);
}

static void cam_gpio_drive_high(int pin)
{
  uintptr_t addr = cam_gpio_cfg_addr(pin);
  uint32_t cfg = cam_read32(addr);

  cfg &= ~(CAM_GPIO_2ND_FUNC | CAM_GPIO_OUTPUT_EN);
  cfg |= CAM_GPIO_OUTPUT;
  cam_write32(addr, cfg);
}

static void cam_gpio_release(int pin)
{
  uintptr_t addr = cam_gpio_cfg_addr(pin);
  uint32_t cfg = cam_read32(addr);

  cfg &= ~(CAM_GPIO_2ND_FUNC | CAM_GPIO_OUTPUT);
  cfg |= (CAM_GPIO_OUTPUT_EN | CAM_GPIO_INPUT_EN);
  cam_write32(addr, cfg);
}

static bool cam_gpio_read(int pin)
{
  return (cam_read32(cam_gpio_cfg_addr(pin)) & CAM_GPIO_INPUT) != 0;
}

static int sccb_scl_wait_high(void)
{
  int timeout = SCCB_TIMEOUT_ITER;

  while (timeout-- > 0)
    {
      if (cam_gpio_read(CAM_PIN_SCL))
        {
          return 0;
        }

      up_udelay(SCCB_HALF_PERIOD_US);
    }

  printf("[cam] SCL stuck low\n");
  return -ETIMEDOUT;
}

static int sccb_start(void)
{
  int ret;

  cam_gpio_release(CAM_PIN_SDA);
  cam_gpio_release(CAM_PIN_SCL);
  up_udelay(SCCB_HALF_PERIOD_US);

  if (!cam_gpio_read(CAM_PIN_SCL))
    {
      ret = sccb_scl_wait_high();
      if (ret < 0)
        {
          return ret;
        }
    }

  if (!cam_gpio_read(CAM_PIN_SDA))
    {
      int i;

      for (i = 0; i < 9; i++)
        {
          cam_gpio_drive_low(CAM_PIN_SCL);
          up_udelay(SCCB_HALF_PERIOD_US);
          cam_gpio_release(CAM_PIN_SCL);
          ret = sccb_scl_wait_high();
          if (ret < 0)
            {
              return ret;
            }

          up_udelay(SCCB_HALF_PERIOD_US);
          if (cam_gpio_read(CAM_PIN_SDA))
            {
              break;
            }
        }

      if (!cam_gpio_read(CAM_PIN_SDA))
        {
          printf("[cam] SDA stuck low - recovery failed\n");
          return -EIO;
        }
    }

  cam_gpio_drive_low(CAM_PIN_SDA);
  up_udelay(SCCB_HALF_PERIOD_US);
  cam_gpio_drive_low(CAM_PIN_SCL);
  up_udelay(SCCB_HALF_PERIOD_US);
  return 0;
}

static int sccb_stop(void)
{
  int ret;

  cam_gpio_drive_low(CAM_PIN_SDA);
  up_udelay(SCCB_HALF_PERIOD_US);

  cam_gpio_release(CAM_PIN_SCL);
  ret = sccb_scl_wait_high();
  if (ret < 0)
    {
      return ret;
    }

  up_udelay(SCCB_HALF_PERIOD_US);
  cam_gpio_release(CAM_PIN_SDA);
  up_udelay(SCCB_HALF_PERIOD_US);
  return 0;
}

static int sccb_write_byte(uint8_t byte)
{
  int i;
  int ret;
  bool ack;

  for (i = 7; i >= 0; i--)
    {
      if ((byte >> i) & 1u)
        {
          cam_gpio_release(CAM_PIN_SDA);
        }
      else
        {
          cam_gpio_drive_low(CAM_PIN_SDA);
        }

      up_udelay(SCCB_HALF_PERIOD_US);
      cam_gpio_release(CAM_PIN_SCL);
      ret = sccb_scl_wait_high();
      if (ret < 0)
        {
          return ret;
        }

      up_udelay(SCCB_HALF_PERIOD_US);
      cam_gpio_drive_low(CAM_PIN_SCL);
      up_udelay(SCCB_HALF_PERIOD_US);
    }

  cam_gpio_release(CAM_PIN_SDA);
  up_udelay(SCCB_HALF_PERIOD_US);
  cam_gpio_release(CAM_PIN_SCL);
  ret = sccb_scl_wait_high();
  if (ret < 0)
    {
      return ret;
    }

  up_udelay(SCCB_HALF_PERIOD_US);
  ack = !cam_gpio_read(CAM_PIN_SDA);
  cam_gpio_drive_low(CAM_PIN_SCL);
  up_udelay(SCCB_HALF_PERIOD_US);
  return ack ? 0 : -EIO;
}

static int sccb_read_byte(bool ack)
{
  uint8_t byte = 0;
  int i;
  int ret;

  cam_gpio_release(CAM_PIN_SDA);

  for (i = 7; i >= 0; i--)
    {
      up_udelay(SCCB_HALF_PERIOD_US);
      cam_gpio_release(CAM_PIN_SCL);
      ret = sccb_scl_wait_high();
      if (ret < 0)
        {
          return ret;
        }

      up_udelay(SCCB_HALF_PERIOD_US);
      if (cam_gpio_read(CAM_PIN_SDA))
        {
          byte |= (uint8_t)(1u << i);
        }

      cam_gpio_drive_low(CAM_PIN_SCL);
      up_udelay(SCCB_HALF_PERIOD_US);
    }

  if (ack)
    {
      cam_gpio_drive_low(CAM_PIN_SDA);
    }
  else
    {
      cam_gpio_release(CAM_PIN_SDA);
    }

  up_udelay(SCCB_HALF_PERIOD_US);
  cam_gpio_release(CAM_PIN_SCL);
  ret = sccb_scl_wait_high();
  if (ret < 0)
    {
      return ret;
    }

  up_udelay(SCCB_HALF_PERIOD_US);
  cam_gpio_drive_low(CAM_PIN_SCL);
  up_udelay(SCCB_HALF_PERIOD_US);
  cam_gpio_release(CAM_PIN_SDA);
  return (int)byte;
}

static int sccb_read_reg(uint8_t reg_addr)
{
  int ret;
  int value;
  int stop_ret;

  ret = sccb_start();
  if (ret < 0)
    {
      return ret;
    }

  ret = sccb_write_byte((uint8_t)((GC2145_SCCB_ADDR << 1) | 0u));
  if (ret < 0)
    {
      goto stop_fail;
    }

  ret = sccb_write_byte(reg_addr);
  if (ret < 0)
    {
      goto stop_fail;
    }

  stop_ret = sccb_stop();
  if (stop_ret < 0)
    {
      return stop_ret;
    }

  ret = sccb_start();
  if (ret < 0)
    {
      return ret;
    }

  ret = sccb_write_byte((uint8_t)((GC2145_SCCB_ADDR << 1) | 1u));
  if (ret < 0)
    {
      goto stop_fail;
    }

  value = sccb_read_byte(false);
  if (value < 0)
    {
      ret = value;
      goto stop_fail;
    }

  stop_ret = sccb_stop();
  if (stop_ret < 0)
    {
      return stop_ret;
    }

  return value;

stop_fail:
  stop_ret = sccb_stop();
  return (stop_ret < 0) ? stop_ret : ret;
}

static int sccb_write_reg(uint8_t reg_addr, uint8_t val)
{
  int ret;
  int stop_ret;

  ret = sccb_start();
  if (ret < 0)
    {
      return ret;
    }

  ret = sccb_write_byte((uint8_t)((GC2145_SCCB_ADDR << 1) | 0u));
  if (ret < 0)
    {
      goto stop_fail;
    }

  ret = sccb_write_byte(reg_addr);
  if (ret < 0)
    {
      goto stop_fail;
    }

  ret = sccb_write_byte(val);
  if (ret < 0)
    {
      goto stop_fail;
    }

  stop_ret = sccb_stop();
  if (stop_ret < 0)
    {
      return stop_ret;
    }

  return 0;

stop_fail:
  stop_ret = sccb_stop();
  return (stop_ret < 0) ? stop_ret : ret;
}

static int gc2145_write_table(const uint8_t (*table)[2], int count)
{
  int i;
  int ret;

  for (i = 0; i < count; i++)
    {
      ret = sccb_write_reg(table[i][0], table[i][1]);
      if (ret < 0)
        {
          printf("[cam] table[%d] reg 0x%02x NACK (err=%d)\n",
                 i, table[i][0], ret);
          return ret;
        }
    }

  return 0;
}

/****************************************************************************
 * MCLK, Power, Reset & DVP Pin Mux
 ****************************************************************************/

static void mclk_save(cam_mclk_state_t *ms)
{
  ms->clk_div = cam_read32(CAM_CLK_DIV_REG) &
                ((CAM_CKSEL_MASK << CAM_CKSEL_POS) |
                 (CAM_CKDIV_MASK << CAM_CKDIV_POS));
  ms->clk_en  = cam_read32(CAM_CLK_EN_REG) & CAM_CIS_AUXS_CKEN_BIT;
  ms->func2431 = cam_read32(CAM_GPIO_FUNC_24_31_REG) &
                 (CAM_P27_FUNC_MASK << CAM_P27_FUNC_SHIFT);
  ms->p27_cfg = cam_read32(cam_gpio_cfg_addr(CAM_PIN_MCLK));
  ms->valid   = true;
}

static void mclk_restore(const cam_mclk_state_t *ms)
{
  uint32_t val;

  if (!ms->valid)
    {
      return;
    }

  val = cam_read32(CAM_CLK_EN_REG) & ~CAM_CIS_AUXS_CKEN_BIT;
  cam_write32(CAM_CLK_EN_REG, val);

  val = cam_read32(CAM_CLK_DIV_REG);
  val &= ~((CAM_CKSEL_MASK << CAM_CKSEL_POS) |
           (CAM_CKDIV_MASK << CAM_CKDIV_POS));
  val |= ms->clk_div;
  cam_write32(CAM_CLK_DIV_REG, val);

  val = cam_read32(CAM_GPIO_FUNC_24_31_REG);
  val &= ~(CAM_P27_FUNC_MASK << CAM_P27_FUNC_SHIFT);
  val |= ms->func2431;
  cam_write32(CAM_GPIO_FUNC_24_31_REG, val);

  cam_write32(cam_gpio_cfg_addr(CAM_PIN_MCLK), ms->p27_cfg);

  val = cam_read32(CAM_CLK_EN_REG) & ~CAM_CIS_AUXS_CKEN_BIT;
  val |= ms->clk_en;
  cam_write32(CAM_CLK_EN_REG, val);
}

static void mclk_enable_24mhz(void)
{
  uint32_t val;

  val = cam_read32(CAM_CLK_EN_REG) & ~CAM_CIS_AUXS_CKEN_BIT;
  cam_write32(CAM_CLK_EN_REG, val);

  val = cam_read32(CAM_GPIO_FUNC_24_31_REG);
  val &= ~(CAM_P27_FUNC_MASK << CAM_P27_FUNC_SHIFT);
  val |= (CAM_P27_FUNC_CIS_CLK << CAM_P27_FUNC_SHIFT);
  cam_write32(CAM_GPIO_FUNC_24_31_REG, val);

  val = cam_read32(cam_gpio_cfg_addr(CAM_PIN_MCLK));
  val |= CAM_GPIO_OUTPUT_EN;
  val &= ~(CAM_GPIO_INPUT_EN | CAM_GPIO_PULL_EN);
  val |= CAM_GPIO_2ND_FUNC;
  cam_write32(cam_gpio_cfg_addr(CAM_PIN_MCLK), val);

  val = cam_read32(CAM_CLK_DIV_REG);
  val &= ~((CAM_CKSEL_MASK << CAM_CKSEL_POS) |
           (CAM_CKDIV_MASK << CAM_CKDIV_POS));
  val |= (CAM_CKSEL_AUXS_CIS << CAM_CKSEL_POS);
  val |= (CAM_CKDIV_24MHZ << CAM_CKDIV_POS);
  cam_write32(CAM_CLK_DIV_REG, val);

  val = cam_read32(CAM_CLK_EN_REG) | CAM_CIS_AUXS_CKEN_BIT;
  cam_write32(CAM_CLK_EN_REG, val);
}

static void cam_power_on(cam_gpio_state_t *pwr_saved, bool *pwr_ok)
{
  cam_gpio_save(CAM_PIN_PWR_CTL, pwr_saved);
  *pwr_ok = true;
  cam_gpio_drive_high(CAM_PIN_PWR_CTL);
  up_udelay(5000);
}

static void cam_power_off(void)
{
  uint32_t val = cam_read32(CAM_CLK_EN_REG) & ~CAM_CIS_AUXS_CKEN_BIT;
  cam_write32(CAM_CLK_EN_REG, val);
  cam_gpio_drive_low(CAM_PIN_PWR_CTL);
}

static void cam_reset_pulse(void)
{
  cam_gpio_drive_low(CAM_PIN_RST);
  up_udelay(10000);
  cam_gpio_release(CAM_PIN_RST);
  up_udelay(5000);
}

static int dvp_io_config(void)
{
  int i;

  if (g_dvp_pins_configed)
    {
      return 0;
    }

  for (i = 0; i < DVP_PIN_COUNT; i++)
    {
      int pin = DVP_PIN_FIRST + i;
      uint32_t val;

      cam_gpio_save(pin, &g_dvp_state[i]);

      val = cam_read32(cam_gpio_func_addr(pin));
      val &= ~(0xfu << ((pin & 7) * 4));
      cam_write32(cam_gpio_func_addr(pin), val);

      val = cam_read32(cam_gpio_cfg_addr(pin));
      val |= CAM_GPIO_OUTPUT_EN;
      val &= ~(CAM_GPIO_INPUT_EN | CAM_GPIO_PULL_EN);
      val |= CAM_GPIO_2ND_FUNC;
      cam_write32(cam_gpio_cfg_addr(pin), val);
    }

  g_dvp_pins_configed = true;
  return 0;
}

static void dvp_io_deconfig(void)
{
  int i;

  if (!g_dvp_pins_configed)
    {
      return;
    }

  for (i = DVP_PIN_COUNT - 1; i >= 0; i--)
    {
      cam_gpio_restore(&g_dvp_state[i]);
    }

  g_dvp_pins_configed = false;
}

/****************************************************************************
 * PSRAM Aligned Double-Buffer Allocator (CPU1 AP PSRAM Heap)
 ****************************************************************************/

static void cam_framebuf_free(void)
{
  int i;

  for (i = 0; i < CAM_BUF_COUNT; i++)
    {
      if (g_frame_raw[i] != NULL)
        {
          bk7258_psram_free(g_frame_raw[i]);
          g_frame_raw[i] = NULL;
          g_frame_buf[i] = NULL;
        }
    }

  g_framebuf_allocated = false;
}

static int cam_framebuf_alloc(void)
{
  int i;

  if (g_framebuf_allocated)
    {
      return 0;
    }

  /* Factory CP already powers PSRAM (DEV_CLK b19=1, ANA13 b31=1); initialize
   * the dedicated AP PSRAM heap directly if PWC boot handshake skipped it.
   */

  {
    int psram_ret = bk7258_psram_initialize();
    if (psram_ret < 0)
      {
        printf("[cam] bk7258_psram_initialize failed: %d\n", psram_ret);
        return psram_ret;
      }
  }

  for (i = 0; i < CAM_BUF_COUNT; i++)
    {
      uintptr_t raw;
      uintptr_t aligned;

      g_frame_raw[i] = bk7258_psram_malloc(CAM_FRAME_SIZE + CAM_BUF_ALIGN);
      if (g_frame_raw[i] == NULL)
        {
          printf("[cam] PSRAM alloc buf[%d] (%d B) failed (used=%lu)\n",
                 i, CAM_FRAME_SIZE, (unsigned long)bk7258_psram_heap_used());
          cam_framebuf_free();
          return -ENOMEM;
        }

      raw = (uintptr_t)g_frame_raw[i];
      aligned = (raw + (CAM_BUF_ALIGN - 1u)) & ~(uintptr_t)(CAM_BUF_ALIGN - 1u);
      g_frame_buf[i] = (volatile uint8_t *)aligned;
    }

  g_framebuf_allocated = true;
  printf("[cam] PSRAM double-buf ready: buf0=0x%08lx buf1=0x%08lx "
         "used=%lu B\n",
         (unsigned long)(uintptr_t)g_frame_buf[0],
         (unsigned long)(uintptr_t)g_frame_buf[1],
         (unsigned long)bk7258_psram_heap_used());
  return 0;
}

/****************************************************************************
 * DVP / YUV_BUF Controller & Interrupt
 ****************************************************************************/

static void dvp_mod_enable(void)
{
  uint32_t val;

  if (g_dvp_mod_enabled)
    {
      return;
    }

  /* Power ON VIDP domain (pwd_vidp bit7 = 0) before accessing YUV_BUF regs */

  val = cam_read32(CAM_PWR_WAKEUP_REG);
  g_dvp_mod_saved.pwr_vidp = val & CAM_PWD_VIDP_BIT;
  if (val & CAM_PWD_VIDP_BIT)
    {
      val &= ~CAM_PWD_VIDP_BIT;
      cam_write32(CAM_PWR_WAKEUP_REG, val);
      up_udelay(200);
    }

  val = cam_read32(CAM_CLK_EN_REG);
  g_dvp_mod_saved.clk_en = val & (CAM_H264_CLKEN_BIT | CAM_YUV_BUF_CLKEN_BIT);
  g_dvp_mod_saved.valid = true;

  val |= (CAM_H264_CLKEN_BIT | CAM_YUV_BUF_CLKEN_BIT);
  cam_write32(CAM_CLK_EN_REG, val);
  up_udelay(50);

  g_dvp_mod_saved.global_ctrl = cam_read32(YUV_BUF_REG_0x02);

  val = cam_read32(YUV_BUF_REG_0x02);
  val &= ~YUV_BUF_GLOBAL_SOFT_RESET;
  cam_write32(YUV_BUF_REG_0x02, val);
  val |= (YUV_BUF_GLOBAL_SOFT_RESET | YUV_BUF_GLOBAL_CLK_GATE);
  cam_write32(YUV_BUF_REG_0x02, val);

  g_dvp_mod_enabled = true;
}

static void dvp_mod_disable(void)
{
  uint32_t val;

  if (!g_dvp_mod_enabled)
    {
      return;
    }

  val = cam_read32(YUV_BUF_REG_0x02) & ~YUV_BUF_GLOBAL_SOFT_RESET;
  cam_write32(YUV_BUF_REG_0x02, val);

  val = cam_read32(CAM_CLK_EN_REG);
  val &= ~(CAM_H264_CLKEN_BIT | CAM_YUV_BUF_CLKEN_BIT);
  val |= g_dvp_mod_saved.clk_en;
  cam_write32(CAM_CLK_EN_REG, val);

  if (g_dvp_mod_saved.valid)
    {
      cam_write32(YUV_BUF_REG_0x02, g_dvp_mod_saved.global_ctrl);
      val = cam_read32(CAM_PWR_WAKEUP_REG);
      val &= ~CAM_PWD_VIDP_BIT;
      val |= g_dvp_mod_saved.pwr_vidp;
      cam_write32(CAM_PWR_WAKEUP_REG, val);
    }

  g_dvp_mod_enabled = false;
}

static int dvp_ctrl_config(uint32_t em_base)
{
  uint32_t val;
  uint32_t x_pixel = CAM_HRES / 8u;
  uint32_t y_pixel = CAM_VRES / 8u;
  uint32_t frame_blk = (x_pixel * y_pixel) / 2u;

  if (g_dvp_ctrl_configed)
    {
      return 0;
    }

  dvp_mod_enable();

  g_dvp_ctrl_saved.ctrl    = cam_read32(YUV_BUF_REG_0x04);
  g_dvp_ctrl_saved.pixel   = cam_read32(YUV_BUF_REG_0x05);
  g_dvp_ctrl_saved.em_base = cam_read32(YUV_BUF_REG_0x08);
  g_dvp_ctrl_saved.int_en  = cam_read32(YUV_BUF_REG_0x09);
  g_dvp_ctrl_saved.valid   = true;

  /* Configure PIXEL, RESIZE_PIXEL, INT_MASKS, and EM/EMR addresses BEFORE
   * enabling yuv_mode, with SYNC_EDGE + SOI_HSYNC so frame capture always
   * starts cleanly on a VSYNC/HSYNC boundary (no vertical/horizontal wrap).
   */

  val = (x_pixel & YUV_BUF_PIXEL_X_MASK) |
        ((y_pixel << YUV_BUF_PIXEL_Y_POS) & YUV_BUF_PIXEL_Y_MASK) |
        ((frame_blk << YUV_BUF_PIXEL_BLK_POS) & YUV_BUF_PIXEL_BLK_MASK);
  cam_write32(YUV_BUF_REG_0x05, val);
  cam_write32(YUV_BUF_REG_0x0d, (x_pixel << 1) | (y_pixel << 9));
  cam_write32(YUV_BUF_REG_0x0b, YUV_BUF_INT_MASKS_DEFAULT);
  cam_write32(YUV_BUF_REG_0x08, em_base);
  cam_write32(YUV_BUF_REG_0x0c, em_base);

  val = g_dvp_ctrl_saved.ctrl;
  val &= ~(YUV_BUF_CTRL_YUV_MODE | YUV_BUF_CTRL_FMT_SEL_MASK |
           YUV_BUF_CTRL_HSYNC_REV | YUV_BUF_CTRL_VSYNC_REV |
           YUV_BUF_CTRL_MCLK_DIV_MSK | YUV_BUF_CTRL_H264_MODE |
           YUV_BUF_CTRL_BPS_CIS | YUV_BUF_CTRL_MEMREV);
  val |= (YUV_BUF_CTRL_FMT_YUYV | YUV_BUF_CTRL_SYNC_EDGE |
          YUV_BUF_CTRL_MCLK_DIV_3 | YUV_BUF_CTRL_SOI_HSYNC);
  cam_write32(YUV_BUF_REG_0x04, val);

  cam_write32(YUV_BUF_REG_0x0a, YUV_BUF_INT_STATUS_MASK);

  val |= YUV_BUF_CTRL_YUV_MODE;
  cam_write32(YUV_BUF_REG_0x04, val);

  g_dvp_ctrl_configed = true;
  return 0;
}

static void dvp_ctrl_deconfig(void)
{
  if (!g_dvp_ctrl_configed)
    {
      return;
    }

  cam_write32(YUV_BUF_REG_0x09, 0u);
  cam_write32(YUV_BUF_REG_0x0a, YUV_BUF_INT_STATUS_MASK);

  if (g_dvp_ctrl_saved.valid)
    {
      cam_write32(YUV_BUF_REG_0x04, g_dvp_ctrl_saved.ctrl);
      cam_write32(YUV_BUF_REG_0x05, g_dvp_ctrl_saved.pixel);
      cam_write32(YUV_BUF_REG_0x08, g_dvp_ctrl_saved.em_base);
      cam_write32(YUV_BUF_REG_0x09, g_dvp_ctrl_saved.int_en);
    }

  g_dvp_ctrl_configed = false;
  dvp_mod_disable();
}

static int dvp_irq_handler(int irq, void *context, void *arg)
{
  uint32_t status = cam_read32(YUV_BUF_REG_0x0a);

  UNUSED(irq);
  UNUSED(context);
  UNUSED(arg);

  if (status & YUV_BUF_INT_VSYNC_NEGE)
    {
      g_vsync_count++;
    }

  if (status & YUV_BUF_INT_RES_ERR)
    {
      g_res_err_count++;
    }

  if (status & YUV_BUF_INT_YUV_ARV)
    {
      g_frame_count++;

      if (g_stream_active)
        {
          int next_buf = 1 - g_cur_buf;

          if (g_ready_buf < 0 && next_buf != g_busy_buf)
            {
              g_ready_buf = g_cur_buf;
              g_cur_buf = next_buf;
              g_pingpong_count++;
              {
                uint32_t next_addr = (uint32_t)(uintptr_t)g_frame_buf[g_cur_buf];
                cam_write32(YUV_BUF_REG_0x08, next_addr);
                cam_write32(YUV_BUF_REG_0x0c, next_addr);
              }
              if (g_sem_inited)
                {
                  nxsem_post(&g_frame_sem);
                }
            }
          else
            {
              g_drop_count++;
            }
        }
      else if (g_sem_inited)
        {
          nxsem_post(&g_frame_sem);
        }
    }

  cam_write32(YUV_BUF_REG_0x0a, status & YUV_BUF_INT_STATUS_MASK);
  return OK;
}

static int dvp_irq_attach(void)
{
  int ret;

  if (g_dvp_irq_attached)
    {
      return 0;
    }

  if (!g_sem_inited)
    {
      nxsem_init(&g_frame_sem, 0, 0);
      g_sem_inited = true;
    }
  else
    {
      nxsem_reset(&g_frame_sem, 0);
    }

  g_vsync_count = 0;
  g_frame_count = 0;
  g_pingpong_count = 0;
  g_drop_count = 0;
  g_res_err_count = 0;

  ret = irq_attach(CAM_IRQ_YUVB, dvp_irq_handler, NULL);
  if (ret < 0)
    {
      printf("[cam] irq_attach(%d) failed: %d\n", CAM_IRQ_YUVB, ret);
      return ret;
    }

  cam_write32(YUV_BUF_REG_0x0a, YUV_BUF_INT_STATUS_MASK);
  cam_write32(YUV_BUF_REG_0x09,
              YUV_BUF_INT_VSYNC_NEGE | YUV_BUF_INT_YUV_ARV);
  up_enable_irq(CAM_IRQ_YUVB);

  g_dvp_irq_attached = true;
  return 0;
}

static void dvp_irq_detach(void)
{
  if (!g_dvp_irq_attached)
    {
      return;
    }

  up_disable_irq(CAM_IRQ_YUVB);
  cam_write32(YUV_BUF_REG_0x09, 0u);
  cam_write32(YUV_BUF_REG_0x0a, YUV_BUF_INT_STATUS_MASK);
  irq_detach(CAM_IRQ_YUVB);
  g_dvp_irq_attached = false;
}

static uintptr_t dvp_frame_acquire(uint32_t timeout_ms)
{
  uint64_t deadline = cam_now_us() + (uint64_t)timeout_ms * 1000ull;

  for (; ; )
    {
      irqstate_t flags = enter_critical_section();
      int idx = g_ready_buf;

      if (idx >= 0)
        {
          uintptr_t addr = (uintptr_t)g_frame_buf[idx];

          g_busy_buf = idx;
          g_ready_buf = -1;
          leave_critical_section(flags);
          __asm__ volatile("dmb sy" ::: "memory");
          return addr;
        }

      leave_critical_section(flags);

      if (cam_now_us() >= deadline)
        {
          return 0;
        }

      nxsem_tickwait_uninterruptible(&g_frame_sem, MSEC2TICK(20));
    }
}

static void dvp_frame_release(void)
{
  irqstate_t flags = enter_critical_section();

  g_busy_buf = -1;
  leave_critical_section(flags);
}

/****************************************************************************
 * VYUY (640x480) -> Native Little-Endian RGB565 (160x160)
 ****************************************************************************/

/* Fast 32-bit aligned YUYV ([Y0, Cb, Y1, Cr], GC2145 reg 0x84=0x02) -> RGB565
 * band converter.  Uses 1 aligned 32-bit PSRAM read per output pixel, pure
 * shift fixed-point BT.601 math (zero division), and writes into a small
 * SRAM band buffer (zero PSRAM writes during preview).
 */

#define PREVIEW_BAND_ROWS 16
static uint16_t g_sram_band[PREVIEW_BAND_ROWS * PREVIEW_W];

static void yuv422_to_rgb565_band(const uint8_t *src, uint16_t *dst,
                                  int dst_y0, int rows, int swap_uv)
{
  int dy;
  int dx;

  /* PSRAM byte layout confirmed on R1: Y on odd bytes [1],[3], chroma on
   * even bytes [0],[2].  swap_uv=0: UYVY [Cb, Y0, Cr, Y1];
   * swap_uv=1: VYUY [Cr, Y0, Cb, Y1].
   * Horizontal mirror ((PREVIEW_W - 1) - dx) matches front-facing display.
   */

  for (dy = 0; dy < rows; dy++)
    {
      int sy = (dst_y0 + dy) * (CAM_VRES / PREVIEW_H);
      const uint32_t *row32 = (const uint32_t *)(src + sy * CAM_HRES * 2);
      uint16_t *out_row = dst + dy * PREVIEW_W;

      for (dx = 0; dx < PREVIEW_W; dx++)
        {
          uint32_t w = row32[dx * 2];
          int c0 = (int)(w & 0xffu) - 128;
          int y0 = (int)((w >> 8) & 0xffu);
          int c2 = (int)((w >> 16) & 0xffu) - 128;
          int cb = swap_uv ? c2 : c0;
          int cr = swap_uv ? c0 : c2;
          int r = y0 + ((cr * 359) >> 8);
          int g = y0 - ((cb * 88 + cr * 183) >> 8);
          int b = y0 + ((cb * 454) >> 8);

          if ((unsigned int)r > 255u) r = (r < 0) ? 0 : 255;
          if ((unsigned int)g > 255u) g = (g < 0) ? 0 : 255;
          if ((unsigned int)b > 255u) b = (b < 0) ? 0 : 255;

          out_row[(PREVIEW_W - 1) - dx] = (uint16_t)(((r & 0xf8) << 8) |
                                                     ((g & 0xfc) << 3) |
                                                     (b >> 3));
        }
    }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool bk7258_camera_dvp_active(void)
{
  return g_dvp_pins_configed;
}

int bk7258_camera_pwrdump(void)
{
  uint32_t dev_clk  = cam_read32(CAM_DEV_CLK_REG);
  uint32_t cam_clk  = cam_read32(CAM_CLK_EN_REG);
  uint32_t pwr_wake = cam_read32(CAM_PWR_WAKEUP_REG);
  uint32_t irq_en1  = cam_read32(BK7258_CPU1_IRQ_EN1);
  uint32_t ana13    = cam_read32(CAM_SYS_BASE + 0x134u);

  printf("[cam] DEV_CLK(0x30)   = 0x%08lx (PSRAM_b19=%lu SPI1_b9=%lu)\n",
         (unsigned long)dev_clk,
         (unsigned long)((dev_clk >> 19) & 1u),
         (unsigned long)((dev_clk >> 9) & 1u));
  printf("[cam] CAM_CLK(0x34)   = 0x%08lx (H264_b0=%lu YUVB_b3=%lu MCLK_b9=%lu)\n",
         (unsigned long)cam_clk,
         (unsigned long)((cam_clk >> 0) & 1u),
         (unsigned long)((cam_clk >> 3) & 1u),
         (unsigned long)((cam_clk >> 9) & 1u));
  printf("[cam] PWR_WAKE(0x40)  = 0x%08lx (AHBP_b5=%lu AUDP_b6=%lu VIDP_b7=%lu)\n",
         (unsigned long)pwr_wake,
         (unsigned long)((pwr_wake >> 5) & 1u),
         (unsigned long)((pwr_wake >> 6) & 1u),
         (unsigned long)((pwr_wake >> 7) & 1u));
  printf("[cam] CPU1_IRQ1(0x8c) = 0x%08lx (YUVB_b26=%lu)\n",
         (unsigned long)irq_en1,
         (unsigned long)((irq_en1 >> 26) & 1u));
  printf("[cam] ANA13(0x134)    = 0x%08lx (enpsram_b31=%lu)\n",
         (unsigned long)ana13,
         (unsigned long)((ana13 >> 31) & 1u));
  printf("[cam] AP_PSRAM_HEAP   = 0x%08lx size=%lu used=%lu\n",
         (unsigned long)BK7258_AP_PSRAM_HEAP_BASE,
         (unsigned long)BK7258_AP_PSRAM_HEAP_SIZE,
         (unsigned long)bk7258_psram_heap_used());
  return 0;
}

int bk7258_camera_id(void)
{
  cam_gpio_state_t sda_s;
  cam_gpio_state_t scl_s;
  cam_gpio_state_t rst_s;
  cam_gpio_state_t pwr_s;
  cam_mclk_state_t mclk_s = { .valid = false };
  bool pwr_ok = false;
  int id_h;
  int id_l;
  uint16_t chip_id;
  int ret = 0;

  cam_gpio_save(CAM_PIN_SDA, &sda_s);
  cam_gpio_save(CAM_PIN_SCL, &scl_s);
  cam_gpio_save(CAM_PIN_RST, &rst_s);

  cam_gpio_release(CAM_PIN_SDA);
  cam_gpio_release(CAM_PIN_SCL);
  up_udelay(100);

  cam_power_on(&pwr_s, &pwr_ok);
  mclk_save(&mclk_s);
  mclk_enable_24mhz();
  up_udelay(500);
  cam_reset_pulse();

  id_h = sccb_read_reg(GC2145_REG_ID_H);
  if (id_h < 0)
    {
      printf("[cam] ID high read failed: %d\n", id_h);
      ret = id_h;
      goto cleanup;
    }

  id_l = sccb_read_reg(GC2145_REG_ID_L);
  if (id_l < 0)
    {
      printf("[cam] ID low read failed: %d\n", id_l);
      ret = id_l;
      goto cleanup;
    }

  chip_id = (uint16_t)((id_h << 8) | id_l);
  printf("[cam] Sensor ID = 0x%04x (0xf0=0x%02x 0xf1=0x%02x)\n",
         chip_id, (unsigned int)id_h, (unsigned int)id_l);
  ret = (chip_id == GC2145_ID_EXPECTED) ? 0 : -ENODEV;

cleanup:
  (void)sccb_stop();
  mclk_restore(&mclk_s);
  cam_gpio_restore(&rst_s);
  if (pwr_ok)
    {
      cam_gpio_restore(&pwr_s);
    }

  cam_gpio_restore(&scl_s);
  cam_gpio_restore(&sda_s);
  return ret;
}

int bk7258_camera_io(void)
{
  int i;
  int ret = 0;

  dvp_io_config();

  for (i = 0; i < DVP_PIN_COUNT; i++)
    {
      int pin = DVP_PIN_FIRST + i;
      uint32_t val = cam_read32(cam_gpio_cfg_addr(pin));

      if (!(val & CAM_GPIO_2ND_FUNC) || (val & CAM_GPIO_INPUT_EN))
        {
          printf("[cam] P%d DVP mux verify failed: 0x%08lx\n",
                 pin, (unsigned long)val);
          ret = -EIO;
          break;
        }
    }

  dvp_io_deconfig();

  for (i = 0; i < DVP_PIN_COUNT; i++)
    {
      int pin = DVP_PIN_FIRST + i;
      uint32_t val = cam_read32(cam_gpio_cfg_addr(pin));

      if (val != g_dvp_state[i].cfg)
        {
          printf("[cam] P%d restore mismatch: 0x%08lx vs 0x%08lx\n",
                 pin, (unsigned long)val, (unsigned long)g_dvp_state[i].cfg);
          ret = -EIO;
          break;
        }
    }

  if (ret == 0)
    {
      printf("[cam] DVP IO config/deconfig verify OK (P29-P39)\n");
    }

  return ret;
}

int bk7258_camera_buf(void)
{
  int b;
  int i;
  int ret;

  ret = cam_framebuf_alloc();
  if (ret < 0)
    {
      return ret;
    }

  for (b = 0; b < CAM_BUF_COUNT; b++)
    {
      volatile uint8_t *buf = g_frame_buf[b];

      if (((uintptr_t)buf & (CAM_BUF_ALIGN - 1u)) != 0u)
        {
          printf("[cam] buf[%d] alignment error: 0x%08lx\n",
                 b, (unsigned long)(uintptr_t)buf);
          return -EINVAL;
        }

      for (i = 0; i < CAM_FRAME_SIZE; i += 4096)
        {
          buf[i] = (uint8_t)((i >> 12) ^ (b ? 0xa5 : 0x5a));
        }

      __asm__ volatile("dmb sy" ::: "memory");

      for (i = 0; i < CAM_FRAME_SIZE; i += 4096)
        {
          uint8_t exp = (uint8_t)((i >> 12) ^ (b ? 0xa5 : 0x5a));
          if (buf[i] != exp)
            {
              printf("[cam] PSRAM verify mismatch buf[%d]+%d: got 0x%02x exp 0x%02x\n",
                     b, i, buf[i], exp);
              return -EIO;
            }
        }
    }

  printf("[cam] PSRAM double-buf 64B-aligned read/write verify OK\n");
  return 0;
}

int bk7258_camera_init(void)
{
  cam_gpio_state_t sda_s;
  cam_gpio_state_t scl_s;
  cam_gpio_state_t rst_s;
  cam_gpio_state_t pwr_s;
  cam_mclk_state_t mclk_s = { .valid = false };
  bool pwr_ok = false;
  int id_h;
  int id_l;
  int val84;
  int val97;
  int ret;

  ret = cam_framebuf_alloc();
  if (ret < 0)
    {
      return ret;
    }

  dvp_io_config();

  cam_gpio_save(CAM_PIN_SDA, &sda_s);
  cam_gpio_save(CAM_PIN_SCL, &scl_s);
  cam_gpio_save(CAM_PIN_RST, &rst_s);

  cam_gpio_release(CAM_PIN_SDA);
  cam_gpio_release(CAM_PIN_SCL);
  up_udelay(100);

  cam_power_on(&pwr_s, &pwr_ok);
  mclk_save(&mclk_s);
  mclk_enable_24mhz();
  up_udelay(500);
  cam_reset_pulse();

  id_h = sccb_read_reg(GC2145_REG_ID_H);
  id_l = sccb_read_reg(GC2145_REG_ID_L);
  if (id_h < 0 || id_l < 0)
    {
      printf("[cam] ID read failed: h=%d l=%d\n", id_h, id_l);
      ret = -EIO;
      goto fail;
    }

  if (((uint16_t)((id_h << 8) | id_l)) != GC2145_ID_EXPECTED)
    {
      printf("[cam] Unexpected ID: 0x%02x%02x\n", id_h, id_l);
      ret = -ENODEV;
      goto fail;
    }

  ret = gc2145_write_table(gc2145_init,
                           (int)(sizeof(gc2145_init) / sizeof(gc2145_init[0])));
  if (ret < 0)
    {
      goto fail;
    }

  ret = gc2145_write_table(gc2145_640x480,
                           (int)(sizeof(gc2145_640x480) / sizeof(gc2145_640x480[0])));
  if (ret < 0)
    {
      goto fail;
    }

  val84 = sccb_read_reg(0x84u);
  val97 = sccb_read_reg(0x97u);
  if (val84 != 0x02 || val97 != 0x02)
    {
      printf("[cam] Reg verify failed: 0x84=0x%02x 0x97=0x%02x\n",
             val84, val97);
      ret = -EIO;
      goto fail;
    }

  (void)sccb_stop();
  cam_gpio_restore(&scl_s);
  cam_gpio_restore(&sda_s);
  printf("[cam] GC2145 init OK: 640x480 VYUY (0x84=0x%02x 0x97=0x%02x)\n",
         val84, val97);
  return 0;

fail:
  (void)sccb_stop();
  mclk_restore(&mclk_s);
  cam_gpio_restore(&rst_s);
  if (pwr_ok)
    {
      cam_gpio_restore(&pwr_s);
    }

  cam_gpio_restore(&scl_s);
  cam_gpio_restore(&sda_s);
  dvp_io_deconfig();
  return ret;
}

int bk7258_camera_stop(void)
{
  g_stream_active = false;
  dvp_irq_detach();
  dvp_ctrl_deconfig();
  dvp_mod_disable();
  cam_power_off();
  dvp_io_deconfig();
  cam_framebuf_free();
  printf("[cam] Stopped (PSRAM used=%lu B)\n",
         (unsigned long)bk7258_psram_heap_used());
  return 0;
}

int bk7258_camera_sync(void)
{
  uint64_t t0;
  uint64_t t1;
  int ret;

  if (!g_dvp_pins_configed || !g_framebuf_allocated)
    {
      printf("[cam] Run 'camtest init' first\n");
      return -ENODEV;
    }

  g_stream_active = false;
  dvp_ctrl_config((uint32_t)(uintptr_t)g_frame_buf[0]);
  ret = dvp_irq_attach();
  if (ret < 0)
    {
      dvp_ctrl_deconfig();
      return ret;
    }

  t0 = cam_now_us();
  while (g_vsync_count < 10u && (cam_now_us() - t0) < 5000000ull)
    {
      nxsem_tickwait_uninterruptible(&g_frame_sem, MSEC2TICK(50));
    }

  t1 = cam_now_us();
  printf("[cam] Sync: vsync=%lu frame=%lu res_err=%lu elapsed=%lu ms "
         "int_status=0x%08lx\n",
         (unsigned long)g_vsync_count,
         (unsigned long)g_frame_count,
         (unsigned long)g_res_err_count,
         (unsigned long)((t1 - t0) / 1000ull),
         (unsigned long)cam_read32(YUV_BUF_REG_0x0a));

  ret = (g_vsync_count > 0u) ? 0 : -ETIMEDOUT;
  dvp_irq_detach();
  dvp_ctrl_deconfig();
  return ret;
}

int bk7258_camera_grab(void)
{
  uint64_t t0;
  uint32_t changed = 0;
  uint32_t y_sum = 0;
  int i;
  int ret;

  if (!g_dvp_pins_configed || !g_framebuf_allocated)
    {
      printf("[cam] Run 'camtest init' first\n");
      return -ENODEV;
    }

  memset((void *)g_frame_buf[0], 0x5a, CAM_FRAME_SIZE);
  __asm__ volatile("dmb sy" ::: "memory");

  g_stream_active = false;
  dvp_ctrl_config((uint32_t)(uintptr_t)g_frame_buf[0]);
  ret = dvp_irq_attach();
  if (ret < 0)
    {
      dvp_ctrl_deconfig();
      return ret;
    }

  t0 = cam_now_us();
  while (g_frame_count == 0u && (cam_now_us() - t0) < 5000000ull)
    {
      nxsem_tickwait_uninterruptible(&g_frame_sem, MSEC2TICK(50));
    }

  dvp_irq_detach();
  dvp_ctrl_deconfig();

  if (g_frame_count == 0u)
    {
      printf("[cam] Grab TIMEOUT (vsync=%lu res_err=%lu)\n",
             (unsigned long)g_vsync_count, (unsigned long)g_res_err_count);
      return -ETIMEDOUT;
    }

  __asm__ volatile("dmb sy" ::: "memory");
  for (i = 0; i < CAM_FRAME_SIZE; i += 64)
    {
      if (g_frame_buf[0][i] != 0x5au)
        {
          changed++;
        }

      y_sum += g_frame_buf[0][i + 1];
    }

  printf("[cam] Grab OK: vsync=%lu frame=%lu res_err=%lu elapsed=%lu ms "
         "non5A=%lu/%d Y_avg=%lu\n",
         (unsigned long)g_vsync_count,
         (unsigned long)g_frame_count,
         (unsigned long)g_res_err_count,
         (unsigned long)((cam_now_us() - t0) / 1000ull),
         (unsigned long)changed, CAM_FRAME_SIZE / 64,
         (unsigned long)(y_sum / (CAM_FRAME_SIZE / 64)));

  printf("[cam] First 32B:");
  for (i = 0; i < 32; i++)
    {
      printf(" %02x", g_frame_buf[0][i]);
    }

  printf("\n");
  return (changed > 0u) ? 0 : -EIO;
}

int bk7258_camera_stream(int n_frames)
{
  int captured = 0;
  int ret;
  uint64_t t_start = 0;
  uint64_t t_end = 0;

  if (n_frames <= 0)
    {
      n_frames = 30;
    }

  if (!g_dvp_pins_configed || !g_framebuf_allocated)
    {
      printf("[cam] Run 'camtest init' first\n");
      return -ENODEV;
    }

  dvp_ctrl_config((uint32_t)(uintptr_t)g_frame_buf[0]);
  ret = dvp_irq_attach();
  if (ret < 0)
    {
      dvp_ctrl_deconfig();
      return ret;
    }

  g_cur_buf = 0;
  g_ready_buf = -1;
  g_busy_buf = -1;
  g_stream_active = true;

  while (captured < n_frames)
    {
      uintptr_t addr = dvp_frame_acquire(5000);
      const uint8_t *buf;
      uint32_t y_sum = 0;
      int samples = 0;
      int row;

      if (addr == 0u)
        {
          printf("[cam] Stream TIMEOUT at %d/%d\n", captured + 1, n_frames);
          ret = -ETIMEDOUT;
          break;
        }

      if (captured == 0)
        {
          t_start = cam_now_us();
        }

      buf = (const uint8_t *)addr;
      for (row = 0; row < CAM_VRES; row += 16)
        {
          int col;
          const uint8_t *rptr = buf + row * CAM_HRES * 2;
          for (col = 0; col < CAM_HRES; col += 16)
            {
              y_sum += rptr[col * 2 + 1];
              samples++;
            }
        }

      t_end = cam_now_us();
      captured++;
      dvp_frame_release();

      if (captured == 1 || captured == n_frames || (captured % 30) == 0)
        {
          printf("[cam] stream %d/%d vsync=%lu frame=%lu pp=%lu drop=%lu "
                 "err=%lu Y=%lu\n",
                 captured, n_frames,
                 (unsigned long)g_vsync_count,
                 (unsigned long)g_frame_count,
                 (unsigned long)g_pingpong_count,
                 (unsigned long)g_drop_count,
                 (unsigned long)g_res_err_count,
                 (unsigned long)(samples > 0 ? y_sum / (uint32_t)samples : 0));
        }
    }

  g_stream_active = false;
  dvp_irq_detach();
  dvp_ctrl_deconfig();

  if (captured > 1 && t_end > t_start)
    {
      uint64_t elapsed_ms = (t_end - t_start) / 1000ull;
      uint32_t fps_x10 = (uint32_t)(((uint64_t)(captured - 1) * 10000ull) /
                                    (elapsed_ms > 0 ? elapsed_ms : 1));
      printf("[cam] Stream summary: captured=%d elapsed=%lu ms fps=%lu.%lu "
             "pp=%lu drop=%lu err=%lu\n",
             captured, (unsigned long)elapsed_ms,
             (unsigned long)(fps_x10 / 10u), (unsigned long)(fps_x10 % 10u),
             (unsigned long)g_pingpong_count,
             (unsigned long)g_drop_count,
             (unsigned long)g_res_err_count);
    }

  return (captured == n_frames) ? 0 : (ret < 0 ? ret : -EIO);
}

static int cam_preview_loop(int n_frames, int lcd_devno, int swap_uv,
                            bk7258_camera_preview_frame_cb_t cb, void *arg)
{
#if defined(CONFIG_BK7258_LCD) && defined(CONFIG_LCD_DEV)
  char lcd_path[16];
  struct lcddev_area_s area;
  int fd;
  int i;
  int captured = 0;
  int ret = 0;
  uint64_t t_start = 0;
  uint64_t t_end = 0;
  uint64_t conv_us_sum = 0;
  uint64_t blit_us_sum = 0;

  if (lcd_devno < 0 || lcd_devno >= BK7258_BOARD_LCD_COUNT)
    {
      lcd_devno = 1; /* default to SPI1 right panel (51 ms/frame) */
    }

  if (!g_dvp_pins_configed || !g_framebuf_allocated)
    {
      printf("[cam] Run 'camtest init' first\n");
      return -ENODEV;
    }

  snprintf(lcd_path, sizeof(lcd_path), "/dev/lcd%d", lcd_devno);
  fd = open(lcd_path, O_RDWR);
  if (fd < 0)
    {
      printf("[cam] open %s failed: %d\n", lcd_path, errno);
      return -errno;
    }

  (void)ioctl(fd, LCDDEVIO_SETPOWER, 1ul);

  dvp_ctrl_config((uint32_t)(uintptr_t)g_frame_buf[0]);
  ret = dvp_irq_attach();
  if (ret < 0)
    {
      dvp_ctrl_deconfig();
      close(fd);
      return ret;
    }

  g_cur_buf = 0;
  g_ready_buf = -1;
  g_busy_buf = -1;
  g_stream_active = true;

  /* Discard 10 warm-up frames for sensor AE/AWB convergence */

  for (i = 0; i < 10; i++)
    {
      if (dvp_frame_acquire(3000) == 0u)
        {
          printf("[cam] Preview warm-up TIMEOUT at %d\n", i);
          ret = -ETIMEDOUT;
          goto stop;
        }

      dvp_frame_release();
    }

  memset(&area, 0, sizeof(area));
  area.col_start = 0;
  area.col_end   = PREVIEW_W - 1;
  area.stride    = PREVIEW_W * 2;
  area.data      = (FAR uint8_t *)g_sram_band;

  t_start = cam_now_us();

  while (n_frames <= 0 || captured < n_frames)
    {
      uintptr_t addr = dvp_frame_acquire(5000);
      uint64_t f_conv_us = 0;
      uint64_t f_blit_us = 0;
      int band_y;

      if (addr == 0u)
        {
          printf("[cam] Preview TIMEOUT at frame %d\n", captured + 1);
          ret = -ETIMEDOUT;
          break;
        }

      for (band_y = 0; band_y < PREVIEW_H; band_y += PREVIEW_BAND_ROWS)
        {
          int rows = PREVIEW_BAND_ROWS;
          uint64_t t0;
          uint64_t t1;
          uint64_t t2;

          if (band_y + rows > PREVIEW_H)
            {
              rows = PREVIEW_H - band_y;
            }

          t0 = cam_now_us();
          yuv422_to_rgb565_band((const uint8_t *)addr, g_sram_band, band_y, rows, swap_uv);
          t1 = cam_now_us();

          area.row_start = band_y;
          area.row_end   = band_y + rows - 1;
          ret = ioctl(fd, LCDDEVIO_PUTAREA, &area);
          t2 = cam_now_us();
          if (ret < 0)
            {
              printf("[cam] PUTAREA failed: %d\n", errno);
              ret = -errno;
              break;
            }

          f_conv_us += (t1 - t0);
          f_blit_us += (t2 - t1);
        }

      dvp_frame_release();
      if (ret < 0)
        {
          break;
        }

      conv_us_sum += f_conv_us;
      blit_us_sum += f_blit_us;
      captured++;
      t_end = cam_now_us();

      if (n_frames > 0 &&
          (captured == 1 || captured == n_frames || (captured % 30) == 0))
        {
          uint64_t ms = (t_end - t_start) / 1000ull;
          uint32_t fps_x10 = (uint32_t)(((uint64_t)captured * 10000ull) /
                                        (ms > 0 ? ms : 1));
          printf("[cam] preview %s %d/%d fps=%lu.%lu conv=%lu.%lums "
                 "blit=%lu.%lums pp=%lu drop=%lu\n",
                 lcd_path, captured, n_frames,
                 (unsigned long)(fps_x10 / 10u),
                 (unsigned long)(fps_x10 % 10u),
                 (unsigned long)((conv_us_sum / (uint64_t)captured) / 1000ull),
                 (unsigned long)(((conv_us_sum / (uint64_t)captured) % 1000ull) / 100ull),
                 (unsigned long)((blit_us_sum / (uint64_t)captured) / 1000ull),
                 (unsigned long)(((blit_us_sum / (uint64_t)captured) % 1000ull) / 100ull),
                 (unsigned long)g_pingpong_count,
                 (unsigned long)g_drop_count);
        }

      if (cb != NULL && !cb((uint32_t)captured, arg))
        {
          break;
        }
    }

stop:
  g_stream_active = false;
  dvp_irq_detach();
  dvp_ctrl_deconfig();
  close(fd);

  if (ret < 0)
    {
      return ret;
    }

  if (n_frames > 0 && captured < n_frames)
    {
      return -EIO;
    }

  return 0;
#else
  UNUSED(n_frames);
  UNUSED(lcd_devno);
  UNUSED(swap_uv);
  UNUSED(cb);
  UNUSED(arg);
  printf("[cam] LCD_DEV not enabled\n");
  return -ENOSYS;
#endif
}

int bk7258_camera_preview(int n_frames, int lcd_devno, int swap_uv)
{
  if (n_frames <= 0)
    {
      n_frames = 60;
    }

  return cam_preview_loop(n_frames, lcd_devno, swap_uv, NULL, NULL);
}

int bk7258_camera_preview_run(int lcd_devno, int swap_uv,
                              bk7258_camera_preview_frame_cb_t cb,
                              void *arg)
{
  return cam_preview_loop(0, lcd_devno, swap_uv, cb, arg);
}

int bk7258_camera_cycle(int rounds, int frames_per_round)
{
  int r;

  if (rounds <= 0)
    {
      rounds = 10;
    }

  if (frames_per_round <= 0)
    {
      frames_per_round = 10;
    }

  for (r = 1; r <= rounds; r++)
    {
      int ret;

      printf("[cam] === Cycle %d/%d ===\n", r, rounds);
      ret = bk7258_camera_init();
      if (ret < 0)
        {
          printf("[cam] Cycle %d init failed: %d\n", r, ret);
          bk7258_camera_stop();
          return ret;
        }

      ret = bk7258_camera_stream(frames_per_round);
      bk7258_camera_stop();
      if (ret < 0)
        {
          printf("[cam] Cycle %d stream failed: %d\n", r, ret);
          return ret;
        }
    }

  printf("[cam] Start/stop cycle PASS: %d/%d rounds\n", rounds, rounds);
  return 0;
}

#endif /* CONFIG_BK7258_CAMERA */
