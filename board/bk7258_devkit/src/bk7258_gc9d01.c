/****************************************************************************
 * BK7258 DevKit GC9D01 160x160 RGB565 LCD driver
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Derived from: open-vela/contest2026_098_zhanshangxingguang@65da7e24
 *               board/contest_board/src/bk7258_gc9d01.c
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

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/lcd/lcd.h>
#include <nuttx/mutex.h>

#include "../include/board.h"

#ifdef CONFIG_BK7258_LCD

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define LCD_WIDTH       160
#define LCD_HEIGHT      160
#define LCD_BPP         16
#define LCD_BYTESPP     2
#define LCD_TILE_BYTES  512
#define LCD_TILE_PIXELS (LCD_TILE_BYTES / 2)

#define BK7258_SPI1_BASE             0x45880000u
#define BK7258_SYS_CLK_EN_REG        (BK7258_BOARD_SYS_REG_BASE + 0x30u)
#define BK7258_SYS_CLK_DIV_REG       (BK7258_BOARD_SYS_REG_BASE + 0x28u)
#define SPI1_CLK_ENABLE_BIT          (1u << 9)
#define SPI1_CLKSEL_BIT              (1u << 5)

#define SPI_REG_GLOBAL_CTRL(base)    ((base) + 0x02u * 4u)
#define SPI_REG_CTRL(base)           ((base) + 0x04u * 4u)
#define SPI_REG_CFG(base)            ((base) + 0x05u * 4u)
#define SPI_REG_INT_STATUS(base)     ((base) + 0x06u * 4u)
#define SPI_REG_DATA(base)           ((base) + 0x07u * 4u)

#define SPI_SOFT_RESET               (1u << 0)
#define SPI_CTRL_ENABLE              (1u << 23)
#define SPI_CTRL_MASTER              (1u << 22)
#define SPI_CTRL_TX_FIFO_INT_EN      (1u << 6)
#define SPI_CTRL_RX_FIFO_INT_EN      (1u << 7)
#define SPI_CTRL_RX_SAMPLE_EDGE      (1u << 30)
#define SPI_CTRL_CLK_RATE_SHIFT      8
#define SPI_CTRL_CLK_RATE_MASK       0xffu
#define SPI_CTRL_TX_FIFO_LVL_SHIFT   0
#define SPI_CTRL_TX_FIFO_LVL_MASK    0x3u

#define SPI_CFG_TX_EN                (1u << 0)
#define SPI_CFG_TX_FINISH_INT_EN     (1u << 2)
#define SPI_CFG_RX_FINISH_INT_EN     (1u << 3)
#define SPI_CFG_TX_TRANS_LEN_SHIFT   8
#define SPI_CFG_TX_TRANS_LEN_MASK    0xfffu

#define SPI_INT_TX_FIFO_WR_READY     (1u << 1)
#define SPI_INT_TX_FIFO_INT          (1u << 8)
#define SPI_INT_TX_UNDERFLOW         (1u << 11)
#define SPI_INT_TX_FINISH            (1u << 13)
#define SPI_INT_TX_FIFO_CLR          (1u << 16)
#define SPI_INT_RX_FIFO_CLR          (1u << 17)

#define LCD_GPIO_2ND_FUNC            (1u << 6)
#define LCD_GPIO_OUTPUT_EN           (1u << 3)
#define LCD_GPIO_INPUT_EN            (1u << 2)
#define LCD_GPIO_OUTPUT              (1u << 1)
#define LCD_GPIO_PULL_EN             (1u << 5)

#define LCD_SPI_BURST                32
#define LCD_SPI_CHUNK_BYTES          1024
#define LCD_SPI_MIN_HW_LEN           8
#define LCD_SPI_POLL_TIMEOUT         5000000u

#ifndef CONFIG_BK7258_LCD_SPI_CLK_DIV
#  define CONFIG_BK7258_LCD_SPI_CLK_DIV 1
#endif

static const uint8_t g_rotation_madctl[4] =
{
  0x00, /*   0 degrees */
  0x60, /*  90 degrees: MV | MX */
  0xc0, /* 180 degrees: MX | MY */
  0xa0  /* 270 degrees: MV | MY */
};

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct lcd_pins_s
{
  int sclk;
  int cs;
  int mosi;
  int dc;
  int rst;
};

struct lcd_gpio_s
{
  uintptr_t addr;
  uint32_t lo;
  uint32_t hi;
};

struct bk7258_lcd_s
{
  struct lcd_dev_s dev;
  struct lcd_planeinfo_s plane;
  struct lcd_pins_s pins;
  struct lcd_gpio_s c_sclk;
  struct lcd_gpio_s c_cs;
  struct lcd_gpio_s c_mosi;
  struct lcd_gpio_s c_dc;
  uint16_t runbuffer[LCD_WIDTH];
  FAR uint8_t *tile;
  mutex_t lock;
  uint8_t power;
  uint8_t contrast;
  uint8_t rotation;
  int framerate;
  bool initialized;
  bool hw_spi;
  bool pins_in_spi;
};

/****************************************************************************
 * Private Function Prototypes
 ****************************************************************************/

static int lcd_putrun(FAR struct lcd_dev_s *dev, fb_coord_t row,
                      fb_coord_t col, FAR const uint8_t *buffer,
                      size_t npixels);
static int lcd_putarea(FAR struct lcd_dev_s *dev,
                       fb_coord_t row_start, fb_coord_t row_end,
                       fb_coord_t col_start, fb_coord_t col_end,
                       FAR const uint8_t *buffer, fb_coord_t stride);
static int lcd_getrun(FAR struct lcd_dev_s *dev, fb_coord_t row,
                      fb_coord_t col, FAR uint8_t *buffer, size_t npixels);

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct lcd_pins_s g_panel_pins[BK7258_BOARD_LCD_COUNT] =
{
  {
    .sclk = BK7258_BOARD_LCD_LEFT_SCLK_PIN,
    .cs   = BK7258_BOARD_LCD_LEFT_CS_PIN,
    .mosi = BK7258_BOARD_LCD_LEFT_MOSI_PIN,
    .dc   = BK7258_BOARD_LCD_LEFT_DC_PIN,
    .rst  = BK7258_BOARD_LCD_LEFT_RST_PIN
  },
  {
    .sclk = BK7258_BOARD_LCD_RIGHT_SCLK_PIN,
    .cs   = BK7258_BOARD_LCD_RIGHT_CS_PIN,
    .mosi = BK7258_BOARD_LCD_RIGHT_MOSI_PIN,
    .dc   = BK7258_BOARD_LCD_RIGHT_DC_PIN,
    .rst  = BK7258_BOARD_LCD_RIGHT_RST_PIN
  }
};

static struct bk7258_lcd_s g_lcd[BK7258_BOARD_LCD_COUNT];
static mutex_t g_power_lock = NXMUTEX_INITIALIZER;
/* Per-panel staging buffers: concurrent writes on one panel never touch
 * the other panel's buffer.
 */
static uint8_t g_tile[BK7258_BOARD_LCD_COUNT][LCD_TILE_BYTES];

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static inline uint32_t lcd_read32(uintptr_t address)
{
  return *(volatile uint32_t *)address;
}

static inline void lcd_write32(uintptr_t address, uint32_t value)
{
  *(volatile uint32_t *)address = value;
}

static inline uintptr_t lcd_gpio_addr(int pin)
{
  return BK7258_BOARD_AON_GPIO_BASE + (uintptr_t)pin * 4u;
}

static void lcd_gpio_set_output(int pin)
{
  uintptr_t addr = lcd_gpio_addr(pin);
  uint32_t cfg = lcd_read32(addr);

  cfg &= ~(LCD_GPIO_2ND_FUNC | LCD_GPIO_OUTPUT_EN | LCD_GPIO_INPUT_EN);
  lcd_write32(addr, cfg);
}

static void lcd_gpio_write(int pin, bool value)
{
  uintptr_t addr = lcd_gpio_addr(pin);
  uint32_t cfg = lcd_read32(addr);

  if (value)
    {
      cfg |= LCD_GPIO_OUTPUT;
    }
  else
    {
      cfg &= ~LCD_GPIO_OUTPUT;
    }

  lcd_write32(addr, cfg);
}

static void lcd_gpio_cache(int pin, struct lcd_gpio_s *cache)
{
  uint32_t cfg;

  cache->addr = lcd_gpio_addr(pin);
  cfg = lcd_read32(cache->addr);
  cfg &= ~(LCD_GPIO_2ND_FUNC | LCD_GPIO_OUTPUT_EN |
           LCD_GPIO_INPUT_EN | LCD_GPIO_OUTPUT);
  lcd_write32(cache->addr, cfg);
  cache->lo = cfg;
  cache->hi = cfg | LCD_GPIO_OUTPUT;
}

static inline void lcd_gpio_cache_write(const struct lcd_gpio_s *cache,
                                        bool value)
{
  lcd_write32(cache->addr, value ? cache->hi : cache->lo);
}

static void lcd_gpio_set_second_func(int pin, uint32_t func)
{
  uintptr_t func_addr;
  uint32_t shift;
  uint32_t cfg;
  uint32_t value;

  cfg = lcd_read32(lcd_gpio_addr(pin));
  cfg |= LCD_GPIO_2ND_FUNC;
  cfg &= ~LCD_GPIO_OUTPUT_EN;
  cfg &= ~LCD_GPIO_INPUT_EN;
  cfg &= ~LCD_GPIO_PULL_EN;

  /* Drive capacity 1 on SCK (matches the reference SPI pin mux). */

  if (pin == BK7258_BOARD_LCD_RIGHT_SCLK_PIN)
    {
      cfg &= ~(3u << 8);
      cfg |= (1u << 8);
    }

  lcd_write32(lcd_gpio_addr(pin), cfg);

  func_addr = BK7258_BOARD_GPIO_FUNC_BASE + (uintptr_t)(pin / 8) * 4u;
  shift = (uint32_t)(pin % 8) * 4u;
  value = lcd_read32(func_addr);
  value &= ~(0xfu << shift);
  value |= (func << shift);
  lcd_write32(func_addr, value);
}

static void lcd_pins_setup(FAR struct bk7258_lcd_s *priv,
                           FAR const struct lcd_pins_s *pins)
{
  priv->pins = *pins;
  lcd_gpio_cache(pins->sclk, &priv->c_sclk);
  lcd_gpio_cache(pins->mosi, &priv->c_mosi);
  lcd_gpio_cache(pins->cs, &priv->c_cs);
  lcd_gpio_cache(pins->dc, &priv->c_dc);
  lcd_gpio_set_output(pins->rst);
  lcd_gpio_write(pins->rst, true);

  /* Idle state: CS high, DC high, clock and data low. */

  lcd_gpio_cache_write(&priv->c_cs, true);
  lcd_gpio_cache_write(&priv->c_dc, true);
  lcd_gpio_cache_write(&priv->c_sclk, false);
  lcd_gpio_cache_write(&priv->c_mosi, false);
  priv->pins_in_spi = false;
}

static void lcd_pins_to_spi(FAR struct bk7258_lcd_s *priv)
{
  if (priv->pins_in_spi || !priv->hw_spi)
    {
      return;
    }

  lcd_gpio_set_second_func(priv->pins.sclk, 0);
  lcd_gpio_set_second_func(priv->pins.mosi, 0);
  priv->pins_in_spi = true;
}

static void lcd_pins_to_gpio(FAR struct bk7258_lcd_s *priv)
{
  if (!priv->pins_in_spi)
    {
      return;
    }

  lcd_gpio_cache(priv->pins.sclk, &priv->c_sclk);
  lcd_gpio_cache(priv->pins.mosi, &priv->c_mosi);
  lcd_gpio_cache_write(&priv->c_sclk, false);
  lcd_gpio_cache_write(&priv->c_mosi, false);
  priv->pins_in_spi = false;
}

static int lcd_spi_hw_init(FAR struct bk7258_lcd_s *priv)
{
  uint32_t ctrl;
  uint32_t cfg;
  uint32_t readback;
  uint32_t div = CONFIG_BK7258_LCD_SPI_CLK_DIV;

  if (BK7258_BOARD_LCD_RIGHT_SCLK_PIN != 2 ||
      BK7258_BOARD_LCD_RIGHT_MOSI_PIN != 4)
    {
      return -EINVAL;
    }

  lcd_write32(BK7258_SYS_CLK_EN_REG,
              lcd_read32(BK7258_SYS_CLK_EN_REG) | SPI1_CLK_ENABLE_BIT);
  if (!(lcd_read32(BK7258_SYS_CLK_EN_REG) & SPI1_CLK_ENABLE_BIT))
    {
      syslog(LOG_ERR, "lcd: SPI1 clock enable failed\n");
      return -EIO;
    }

  /* Select XTAL (26 MHz) as the SPI1 clock source. */

  lcd_write32(BK7258_SYS_CLK_DIV_REG,
              lcd_read32(BK7258_SYS_CLK_DIV_REG) & ~SPI1_CLKSEL_BIT);

  lcd_write32(SPI_REG_GLOBAL_CTRL(BK7258_SPI1_BASE), SPI_SOFT_RESET);

  ctrl = (1u << 4) |                       /* tx underflow int enable */
         (1u << 5) |                       /* rx overflow int enable */
         SPI_CTRL_TX_FIFO_INT_EN |
         SPI_CTRL_RX_FIFO_INT_EN |
         (2u << SPI_CTRL_TX_FIFO_LVL_SHIFT) |
         ((div & SPI_CTRL_CLK_RATE_MASK) << SPI_CTRL_CLK_RATE_SHIFT) |
         SPI_CTRL_MASTER |
         SPI_CTRL_ENABLE |
         SPI_CTRL_RX_SAMPLE_EDGE;
  lcd_write32(SPI_REG_CTRL(BK7258_SPI1_BASE), ctrl);

  cfg = SPI_CFG_TX_EN |
        SPI_CFG_TX_FINISH_INT_EN |
        SPI_CFG_RX_FINISH_INT_EN;
  lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);
  lcd_write32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE), 0xffffffffu);
  lcd_write32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE),
              SPI_INT_TX_FIFO_CLR | SPI_INT_RX_FIFO_CLR);

  readback = lcd_read32(SPI_REG_CTRL(BK7258_SPI1_BASE));
  if (!(readback & SPI_CTRL_ENABLE))
    {
      syslog(LOG_ERR, "lcd: SPI1 enable failed (CTRL=0x%08x)\n",
             (unsigned int)readback);
      return -EIO;
    }

  priv->hw_spi = true;
  priv->pins_in_spi = false;
  return OK;
}

/* This port runs in place from serial flash without an instruction cache.
 * Keep the hot loops on 32-byte boundaries; otherwise a small link-layout
 * shift can make a loop cross a fetch boundary and slow refresh several
 * times.  The swap loop below enforces its own loop alignment in asm.
 */

static int __attribute__((aligned(32)))
lcd_spi_write(FAR const uint8_t *data, size_t len)
{
  size_t i;
  uint32_t cfg;
  uint32_t poll;
  uint32_t status;

  while (len > 0)
    {
      size_t chunk = len > LCD_SPI_CHUNK_BYTES ? LCD_SPI_CHUNK_BYTES : len;

      lcd_write32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE),
                  SPI_INT_TX_FIFO_CLR | SPI_INT_RX_FIFO_CLR);
      lcd_write32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE), 0x7f00u);

      /* Set the transfer length while TX is disabled: tx_en's rising
       * edge latches tx_trans_len.
       */

      cfg = lcd_read32(SPI_REG_CFG(BK7258_SPI1_BASE));
      cfg &= ~SPI_CFG_TX_EN;
      cfg &= ~(SPI_CFG_TX_TRANS_LEN_MASK << SPI_CFG_TX_TRANS_LEN_SHIFT);
      cfg |= ((uint32_t)chunk << SPI_CFG_TX_TRANS_LEN_SHIFT) |
             SPI_CFG_TX_FINISH_INT_EN;
      lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);
      cfg |= SPI_CFG_TX_EN;
      lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);

      for (i = 0; i < chunk; )
        {
          size_t burst = chunk - i;
          size_t j;

          if (burst > LCD_SPI_BURST)
            {
              burst = LCD_SPI_BURST;
            }

          /* tx_fifo_int is write-1-to-clear; clear before each poll. */

          lcd_write32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE),
                      SPI_INT_TX_FIFO_INT);
          poll = LCD_SPI_POLL_TIMEOUT;
          while (!(lcd_read32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE)) &
                   SPI_INT_TX_FIFO_INT))
            {
              if (--poll == 0)
                {
                  status = lcd_read32(
                      SPI_REG_INT_STATUS(BK7258_SPI1_BASE));
                  syslog(LOG_ERR,
                         "lcd: SPI1 FIFO timeout at %u/%u, status=0x%08x\n",
                         (unsigned int)i, (unsigned int)chunk,
                         (unsigned int)status);
                  cfg = lcd_read32(SPI_REG_CFG(BK7258_SPI1_BASE));
                  cfg &= ~SPI_CFG_TX_EN;
                  lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);
                  return -ETIMEDOUT;
                }
            }

          for (j = 0; j < burst; j++)
            {
              uint32_t wr_poll = LCD_SPI_POLL_TIMEOUT;

              while (!(lcd_read32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE)) &
                       SPI_INT_TX_FIFO_WR_READY))
                {
                  if (--wr_poll == 0)
                    {
                      cfg = lcd_read32(SPI_REG_CFG(BK7258_SPI1_BASE));
                      cfg &= ~SPI_CFG_TX_EN;
                      lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);
                      return -ETIMEDOUT;
                    }
                }

              lcd_write32(SPI_REG_DATA(BK7258_SPI1_BASE), data[i + j]);
            }

          i += burst;
        }

      poll = LCD_SPI_POLL_TIMEOUT;
      for (; ; )
        {
          status = lcd_read32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE));
          if (status & (SPI_INT_TX_FINISH | SPI_INT_TX_UNDERFLOW))
            {
              break;
            }

          if (--poll == 0)
            {
              syslog(LOG_ERR,
                     "lcd: SPI1 finish timeout, status=0x%08x\n",
                     (unsigned int)status);
              cfg = lcd_read32(SPI_REG_CFG(BK7258_SPI1_BASE));
              cfg &= ~SPI_CFG_TX_EN;
              lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);
              return -ETIMEDOUT;
            }
        }

      /* Let the last byte leave the shift register before disabling TX. */

      up_udelay(10);

      lcd_write32(SPI_REG_INT_STATUS(BK7258_SPI1_BASE),
                  status & (SPI_INT_TX_FINISH | SPI_INT_TX_UNDERFLOW));
      cfg = lcd_read32(SPI_REG_CFG(BK7258_SPI1_BASE));
      cfg &= ~SPI_CFG_TX_EN;
      lcd_write32(SPI_REG_CFG(BK7258_SPI1_BASE), cfg);

      data += chunk;
      len -= chunk;
    }

  return OK;
}

static void __attribute__((aligned(32)))
lcd_spi_bitbang_byte(FAR struct bk7258_lcd_s *priv, uint8_t byte)
{
  int bit;

  for (bit = 7; bit >= 0; bit--)
    {
      lcd_gpio_cache_write(&priv->c_mosi, (byte >> bit) & 1);
      lcd_gpio_cache_write(&priv->c_sclk, true);
      __asm__ volatile("nop; nop;");
      lcd_gpio_cache_write(&priv->c_sclk, false);
      __asm__ volatile("nop; nop;");
    }
}

static void lcd_send_cmd(FAR struct bk7258_lcd_s *priv, uint8_t cmd)
{
  lcd_pins_to_gpio(priv);
  lcd_gpio_cache_write(&priv->c_dc, false);
  lcd_gpio_cache_write(&priv->c_cs, false);
  lcd_spi_bitbang_byte(priv, cmd);
  lcd_gpio_cache_write(&priv->c_cs, true);
}

static void lcd_send_data(FAR struct bk7258_lcd_s *priv,
                          FAR const uint8_t *data, size_t len)
{
  size_t i;

  if (len == 0)
    {
      return;
    }

  if (priv->hw_spi && len >= LCD_SPI_MIN_HW_LEN)
    {
      int ret;

      /* Mux SCLK/MOSI before asserting CS to avoid a mux glitch while
       * CS is low.
       */

      lcd_gpio_cache_write(&priv->c_dc, true);
      lcd_pins_to_spi(priv);
      lcd_gpio_cache_write(&priv->c_cs, false);
      ret = lcd_spi_write(data, len);
      lcd_gpio_cache_write(&priv->c_cs, true);
      lcd_pins_to_gpio(priv);
      if (ret == OK)
        {
          return;
        }
    }

  lcd_pins_to_gpio(priv);
  lcd_gpio_cache_write(&priv->c_dc, true);
  lcd_gpio_cache_write(&priv->c_cs, false);
  for (i = 0; i < len; i++)
    {
      lcd_spi_bitbang_byte(priv, data[i]);
    }

  lcd_gpio_cache_write(&priv->c_cs, true);
}

static void lcd_send_cmd_data(FAR struct bk7258_lcd_s *priv, uint8_t cmd,
                              FAR const uint8_t *data, size_t len)
{
  lcd_send_cmd(priv, cmd);
  if (len > 0)
    {
      lcd_send_data(priv, data, len);
    }
}

static void lcd_set_madctl(FAR struct bk7258_lcd_s *priv)
{
  uint8_t madctl = g_rotation_madctl[priv->rotation & 3];

#ifdef CONFIG_BK7258_LCD_BGR
  madctl |= 0x08;
#endif

  lcd_send_cmd_data(priv, 0x36, &madctl, 1);
}

static void lcd_init_sequence(FAR struct bk7258_lcd_s *priv, bool display_on)
{
  static const uint8_t ff = 0xff;

  lcd_send_cmd(priv, 0xfe);
  lcd_send_cmd(priv, 0xef);

  lcd_send_cmd_data(priv, 0x80, &ff, 1);
  lcd_send_cmd_data(priv, 0x81, &ff, 1);
  lcd_send_cmd_data(priv, 0x82, &ff, 1);
  lcd_send_cmd_data(priv, 0x83, &ff, 1);
  lcd_send_cmd_data(priv, 0x84, &ff, 1);
  lcd_send_cmd_data(priv, 0x85, &ff, 1);
  lcd_send_cmd_data(priv, 0x86, &ff, 1);
  lcd_send_cmd_data(priv, 0x87, &ff, 1);
  lcd_send_cmd_data(priv, 0x88, &ff, 1);
  lcd_send_cmd_data(priv, 0x89, &ff, 1);
  lcd_send_cmd_data(priv, 0x8a, &ff, 1);
  lcd_send_cmd_data(priv, 0x8b, &ff, 1);
  lcd_send_cmd_data(priv, 0x8c, &ff, 1);
  lcd_send_cmd_data(priv, 0x8d, &ff, 1);
  lcd_send_cmd_data(priv, 0x8e, &ff, 1);
  lcd_send_cmd_data(priv, 0x8f, &ff, 1);

  lcd_send_cmd_data(priv, 0x3a, (const uint8_t *)"\x05", 1);
  lcd_send_cmd_data(priv, 0xec, (const uint8_t *)"\x01", 1);
  lcd_send_cmd_data(priv, 0x74,
                    (const uint8_t *)"\x02\x0e\x00\x00\x00\x00\x00", 7);
  lcd_send_cmd_data(priv, 0x98, (const uint8_t *)"\x3e\x99\x3e", 3);
  lcd_send_cmd_data(priv, 0xb5, (const uint8_t *)"\x0d\x0d", 2);
  lcd_send_cmd_data(priv, 0x60, (const uint8_t *)"\x38\x0f\x79\x67", 4);
  lcd_send_cmd_data(priv, 0x61, (const uint8_t *)"\x38\x11\x79\x67", 4);
  lcd_send_cmd_data(priv, 0x64,
                    (const uint8_t *)"\x38\x17\x71\x5f\x79\x67", 6);
  lcd_send_cmd_data(priv, 0x65,
                    (const uint8_t *)"\x38\x13\x71\x5b\x79\x67", 6);
  lcd_send_cmd_data(priv, 0x6a, (const uint8_t *)"\x00\x00", 2);
  lcd_send_cmd_data(priv, 0x6c,
                    (const uint8_t *)"\x22\x02\x22\x02\x22\x22\x50", 7);
  lcd_send_cmd_data(priv, 0x6e,
                    (const uint8_t *)
                    "\x03\x03\x01\x01\x00\x00"
                    "\x0f\x0f\x0d\x0d\x0b\x0b"
                    "\x09\x09\x00\x00\x00\x00"
                    "\x0a\x0a\x0c\x0c\x0e\x0e"
                    "\x10\x10\x00\x00\x02\x02"
                    "\x04\x04", 32);
  lcd_send_cmd_data(priv, 0xbf, (const uint8_t *)"\x01", 1);
  lcd_send_cmd_data(priv, 0xf9, (const uint8_t *)"\x40", 1);
  lcd_send_cmd_data(priv, 0x9b, (const uint8_t *)"\x3b", 1);
  lcd_send_cmd_data(priv, 0x93, (const uint8_t *)"\x33\x7f\x00", 3);
  lcd_send_cmd_data(priv, 0x7e, (const uint8_t *)"\x30", 1);
  lcd_send_cmd_data(priv, 0x70,
                    (const uint8_t *)"\x0d\x02\x08\x0d\x02\x08", 6);
  lcd_send_cmd_data(priv, 0x71, (const uint8_t *)"\x0d\x02\x08", 3);
  lcd_send_cmd_data(priv, 0x91, (const uint8_t *)"\x0e\x09", 2);
  lcd_send_cmd_data(priv, 0xc3, (const uint8_t *)"\x18", 1);
  lcd_send_cmd_data(priv, 0xc4, (const uint8_t *)"\x18", 1);
  lcd_send_cmd_data(priv, 0xc9, (const uint8_t *)"\x3c", 1);
  lcd_send_cmd_data(priv, 0xf0,
                    (const uint8_t *)"\x13\x15\x04\x05\x01\x38", 6);
  lcd_send_cmd_data(priv, 0xf2,
                    (const uint8_t *)"\x13\x15\x04\x05\x01\x34", 6);
  lcd_send_cmd_data(priv, 0xf1,
                    (const uint8_t *)"\x4b\xb8\x7b\x34\x35\xef", 6);
  lcd_send_cmd_data(priv, 0xf3,
                    (const uint8_t *)"\x47\xb4\x72\x34\x35\xda", 6);
  lcd_send_cmd_data(priv, 0x36, (const uint8_t *)"\x00", 1);

  lcd_send_cmd(priv, 0x34);  /* Tearing effect off */
  lcd_send_cmd(priv, 0x11);  /* Sleep out */
  up_mdelay(120);

  if (display_on)
    {
      lcd_send_cmd(priv, 0x29);
    }
}

static void lcd_reset(FAR struct bk7258_lcd_s *priv)
{
  lcd_gpio_write(priv->pins.rst, false);
  up_mdelay(15);
  lcd_gpio_write(priv->pins.rst, true);
  up_mdelay(120);
}

static void lcd_set_window(FAR struct bk7258_lcd_s *priv,
                           uint16_t x0, uint16_t y0,
                           uint16_t x1, uint16_t y1)
{
  uint8_t ca[4] =
  {
    (uint8_t)(x0 >> 8), (uint8_t)x0,
    (uint8_t)(x1 >> 8), (uint8_t)x1
  };
  uint8_t ra[4] =
  {
    (uint8_t)(y0 >> 8), (uint8_t)y0,
    (uint8_t)(y1 >> 8), (uint8_t)y1
  };

  lcd_send_cmd_data(priv, 0x2a, ca, 4);
  lcd_send_cmd_data(priv, 0x2b, ra, 4);
  lcd_send_cmd(priv, 0x2c);
}

static void lcd_begin_pixels(FAR struct bk7258_lcd_s *priv)
{
  lcd_gpio_cache_write(&priv->c_dc, true);
  lcd_pins_to_spi(priv);
  lcd_gpio_cache_write(&priv->c_cs, false);
}

static void lcd_end_pixels(FAR struct bk7258_lcd_s *priv)
{
  lcd_gpio_cache_write(&priv->c_cs, true);
  lcd_pins_to_gpio(priv);
}

static void
lcd_swapped_tile(FAR uint8_t *tile,
                 FAR const uint8_t *pixels, size_t npixels)
{
  /* The LCD expects the RGB565 high byte first, while NuttX/LVGL buffers
   * store each 16-bit pixel in CPU (little-endian) byte order.  The loop
   * label is aligned to 32 bytes so its fetch placement stays fast.
   */

  __asm__ volatile
    (
     "cmp %2, #0\n"
     "beq 2f\n"
     ".p2align 5\n"
     "1:\n"
     "ldrb r3, [%1, #1]\n"
     "strb r3, [%0, #0]\n"
     "ldrb r3, [%1, #0]\n"
     "strb r3, [%0, #1]\n"
     "adds %1, %1, #2\n"
     "adds %0, %0, #2\n"
     "subs %2, %2, #1\n"
     "bne 1b\n"
     "2:\n"
     : "+r"(tile), "+r"(pixels), "+r"(npixels)
     :
     : "r3", "cc", "memory");
}

static int lcd_write_pixels(FAR struct bk7258_lcd_s *priv,
                            FAR const uint8_t *buffer,
                            size_t cols, size_t rows, size_t stride)
{
  size_t r;

  if (!priv->hw_spi)
    {
      for (r = 0; r < rows; r++)
        {
          FAR const uint8_t *row = buffer + r * stride;
          size_t c;

          for (c = 0; c < cols; c++)
            {
              lcd_spi_bitbang_byte(priv, row[c * 2 + 1]);
              lcd_spi_bitbang_byte(priv, row[c * 2]);
            }
        }

      return OK;
    }

  if (stride == cols * LCD_BYTESPP)
    {
      FAR const uint8_t *src = buffer;
      size_t remaining = cols * rows;

      while (remaining > 0)
        {
          size_t npixels = remaining > LCD_TILE_PIXELS ?
                           LCD_TILE_PIXELS : remaining;
          int ret;

          lcd_swapped_tile(priv->tile, src, npixels);
          ret = lcd_spi_write(priv->tile, npixels * LCD_BYTESPP);
          if (ret < 0)
            {
              return ret;
            }

          src += npixels * LCD_BYTESPP;
          remaining -= npixels;
        }

      return OK;
    }

  for (r = 0; r < rows; r++)
    {
      FAR const uint8_t *src = buffer + r * stride;
      size_t remaining = cols;

      while (remaining > 0)
        {
          size_t npixels = remaining > LCD_TILE_PIXELS ?
                           LCD_TILE_PIXELS : remaining;
          int ret;

          lcd_swapped_tile(priv->tile, src, npixels);
          ret = lcd_spi_write(priv->tile, npixels * LCD_BYTESPP);
          if (ret < 0)
            {
              return ret;
            }

          src += npixels * LCD_BYTESPP;
          remaining -= npixels;
        }
    }

  return OK;
}

static int lcd_write_rect(FAR struct bk7258_lcd_s *priv,
                          uint16_t x0, uint16_t y0,
                          uint16_t x1, uint16_t y1,
                          FAR const uint8_t *buffer, size_t stride)
{
  size_t cols = (size_t)x1 - x0 + 1;
  size_t rows = (size_t)y1 - y0 + 1;
  size_t row_size = cols * LCD_BYTESPP;
  int ret;

  if (stride == 0)
    {
      stride = row_size;
    }

  lcd_set_window(priv, x0, y0, x1, y1);
  lcd_begin_pixels(priv);
  ret = lcd_write_pixels(priv, buffer, cols, rows, stride);
  lcd_end_pixels(priv);
  return ret;
}

static void lcd_fill_solid(FAR struct bk7258_lcd_s *priv, uint16_t color)
{
  size_t i;
  uint8_t hi = (uint8_t)(color >> 8);
  uint8_t lo = (uint8_t)color;

  lcd_set_window(priv, 0, 0, LCD_WIDTH - 1, LCD_HEIGHT - 1);
  lcd_begin_pixels(priv);

  if (priv->hw_spi)
    {
      for (i = 0; i < LCD_TILE_BYTES; i += 2)
        {
          priv->tile[i] = hi;
          priv->tile[i + 1] = lo;
        }

      i = LCD_WIDTH * LCD_HEIGHT;
      while (i > 0)
        {
          size_t npixels = i > LCD_TILE_PIXELS ? LCD_TILE_PIXELS : i;

          if (lcd_spi_write(priv->tile, npixels * LCD_BYTESPP) < 0)
            {
              break;
            }

          i -= npixels;
        }
    }
  else
    {
      for (i = 0; i < LCD_WIDTH * LCD_HEIGHT; i++)
        {
          lcd_spi_bitbang_byte(priv, hi);
          lcd_spi_bitbang_byte(priv, lo);
        }
    }

  lcd_end_pixels(priv);
}

/****************************************************************************
 * LCD Device Methods
 ****************************************************************************/

static int lcd_getvideoinfo(FAR struct lcd_dev_s *dev,
                            FAR struct fb_videoinfo_s *vinfo)
{
  if (dev == NULL || vinfo == NULL)
    {
      return -EINVAL;
    }

  vinfo->fmt = FB_FMT_RGB16_565;
  vinfo->xres = LCD_WIDTH;
  vinfo->yres = LCD_HEIGHT;
  vinfo->nplanes = 1;
  return OK;
}

static int lcd_getplaneinfo(FAR struct lcd_dev_s *dev, unsigned int planeno,
                            FAR struct lcd_planeinfo_s *pinfo)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;

  if (dev == NULL || pinfo == NULL || planeno != 0)
    {
      return -EINVAL;
    }

  pinfo->putrun = lcd_putrun;
  pinfo->putarea = lcd_putarea;
  pinfo->getrun = lcd_getrun;
  pinfo->buffer = (FAR uint8_t *)priv->runbuffer;
  pinfo->bpp = LCD_BPP;
  pinfo->dev = dev;
  return OK;
}

static int lcd_putrun(FAR struct lcd_dev_s *dev, fb_coord_t row,
                      fb_coord_t col, FAR const uint8_t *buffer,
                      size_t npixels)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  int ret;

  if (dev == NULL || buffer == NULL)
    {
      return -EINVAL;
    }

  if (npixels == 0)
    {
      return OK;
    }

  if (row < 0 || row >= LCD_HEIGHT || col < 0 || col >= LCD_WIDTH ||
      npixels > (size_t)(LCD_WIDTH - col))
    {
      return -EINVAL;
    }

  ret = nxmutex_lock(&priv->lock);
  if (ret < 0)
    {
      return ret;
    }

  ret = lcd_write_rect(priv, col, row, col + npixels - 1, row,
                       buffer, npixels * LCD_BYTESPP);
  nxmutex_unlock(&priv->lock);
  return ret;
}

static int lcd_putarea(FAR struct lcd_dev_s *dev,
                       fb_coord_t row_start, fb_coord_t row_end,
                       fb_coord_t col_start, fb_coord_t col_end,
                       FAR const uint8_t *buffer, fb_coord_t stride)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  int ret;

  if (dev == NULL || buffer == NULL)
    {
      return -EINVAL;
    }

  if (row_start < 0 || col_start < 0 ||
      row_start > row_end || col_start > col_end ||
      row_end >= LCD_HEIGHT || col_end >= LCD_WIDTH)
    {
      return -EINVAL;
    }

  if (stride < 0)
    {
      return -EINVAL;
    }

  ret = nxmutex_lock(&priv->lock);
  if (ret < 0)
    {
      return ret;
    }

  ret = lcd_write_rect(priv, col_start, row_start, col_end, row_end,
                       buffer, stride);
  nxmutex_unlock(&priv->lock);
  return ret;
}

static int lcd_getrun(FAR struct lcd_dev_s *dev, fb_coord_t row,
                      fb_coord_t col, FAR uint8_t *buffer, size_t npixels)
{
  return -ENOSYS;
}

static int lcd_getpower(FAR struct lcd_dev_s *dev)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  return priv->power;
}

static int lcd_setpower(FAR struct lcd_dev_s *dev, int power)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  bool any_on = false;
  int i;
  int ret;

  if (dev == NULL || power < 0 || power > CONFIG_LCD_MAXPOWER)
    {
      return -EINVAL;
    }

  /* Power transitions touch the shared backlight and 3.3 V rail, so
   * serialize them across both panels.  The per-panel lock keeps panel
   * commands ordered with concurrent pixel writes on the same panel.
   */

  ret = nxmutex_lock(&g_power_lock);
  if (ret < 0)
    {
      return ret;
    }

  ret = nxmutex_lock(&priv->lock);
  if (ret < 0)
    {
      nxmutex_unlock(&g_power_lock);
      return ret;
    }

  if (power > 0)
    {
      if (priv->power == 0)
        {
          lcd_send_cmd(priv, 0x29);
          up_mdelay(20);
        }

      priv->power = CONFIG_LCD_MAXPOWER;
    }
  else
    {
      if (priv->power != 0)
        {
          lcd_send_cmd(priv, 0x28);
        }

      priv->power = 0;
    }

  nxmutex_unlock(&priv->lock);

  /* The backlight is shared by both panels: it stays on while at least one
   * panel is powered, and turns off only when both panels are off.
   */

  for (i = 0; i < BK7258_BOARD_LCD_COUNT; i++)
    {
      if (g_lcd[i].power > 0)
        {
          any_on = true;
          break;
        }
    }

  lcd_gpio_write(BK7258_BOARD_LCD_BACKLIGHT_PIN, any_on);
  nxmutex_unlock(&g_power_lock);
  return OK;
}

static int lcd_getcontrast(FAR struct lcd_dev_s *dev)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  return priv->contrast;
}

static int lcd_setcontrast(FAR struct lcd_dev_s *dev, unsigned int contrast)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;

  if (contrast > CONFIG_LCD_MAXCONTRAST)
    {
      contrast = CONFIG_LCD_MAXCONTRAST;
    }

  priv->contrast = (uint8_t)contrast;
  return OK;
}

static int lcd_setframerate(FAR struct lcd_dev_s *dev, int rate)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  priv->framerate = rate;
  return OK;
}

static int lcd_getframerate(FAR struct lcd_dev_s *dev)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  return priv->framerate;
}

static int lcd_getareaalign(FAR struct lcd_dev_s *dev,
                            FAR struct lcddev_area_align_s *align)
{
  if (dev == NULL || align == NULL)
    {
      return -EINVAL;
    }

  align->row_start_align = 1;
  align->height_align = 1;
  align->col_start_align = 1;
  align->width_align = 1;
  align->buf_align = 4;
  return OK;
}

static int lcd_ioctl(FAR struct lcd_dev_s *dev, int cmd, unsigned long arg)
{
  FAR struct bk7258_lcd_s *priv = (FAR struct bk7258_lcd_s *)dev;
  int ret;

  if (dev == NULL)
    {
      return -EINVAL;
    }

  if (cmd == BK7258_LCDIOC_SET_ROTATION)
    {
      if (arg > 3)
        {
          return -EINVAL;
        }

      ret = nxmutex_lock(&priv->lock);
      if (ret < 0)
        {
          return ret;
        }

      priv->rotation = (uint8_t)arg;
      lcd_set_madctl(priv);
      nxmutex_unlock(&priv->lock);
      return OK;
    }

  if (cmd == BK7258_LCDIOC_SET_TE)
    {
      if (arg > 2)
        {
          return -EINVAL;
        }

      ret = nxmutex_lock(&priv->lock);
      if (ret < 0)
        {
          return ret;
        }

      if (arg == 0)
        {
          lcd_send_cmd(priv, 0x34);  /* Tearing effect off */
        }
      else
        {
          uint8_t mode = (uint8_t)(arg - 1);  /* 0: V-blank, 1: H+V */

          lcd_send_cmd_data(priv, 0x35, &mode, 1);  /* TEON */
        }

      nxmutex_unlock(&priv->lock);
      return OK;
    }

  return -ENOTTY;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int board_lcd_initialize(void)
{
  int devno;
  int ret;

  if (g_lcd[0].initialized)
    {
      return OK;
    }

  /* LCD 3.3 V rail (U3 ME6211C33), then backlight off. */

  ret = nxmutex_lock(&g_power_lock);
  if (ret < 0)
    {
      return ret;
    }

  lcd_gpio_set_output(BK7258_BOARD_LCD_LDO_EN_PIN);
  lcd_gpio_write(BK7258_BOARD_LCD_LDO_EN_PIN, true);
  up_mdelay(50);

  lcd_gpio_set_output(BK7258_BOARD_LCD_BACKLIGHT_PIN);
  lcd_gpio_write(BK7258_BOARD_LCD_BACKLIGHT_PIN, false);
  nxmutex_unlock(&g_power_lock);

  for (devno = 0; devno < BK7258_BOARD_LCD_COUNT; devno++)
    {
      FAR struct bk7258_lcd_s *priv = &g_lcd[devno];

      ret = nxmutex_init(&priv->lock);
      if (ret < 0)
        {
          return ret;
        }

      lcd_pins_setup(priv, &g_panel_pins[devno]);
      priv->tile = g_tile[devno];

      /* The right panel is wired to SPI1 on P2/P4; the left panel is
       * bit-banged on P22/P24.
       */

      if (devno == 1)
        {
          ret = lcd_spi_hw_init(priv);
          if (ret < 0)
            {
              syslog(LOG_WARNING,
                     "lcd: SPI1 unavailable (%d), using bit-bang\n", ret);
            }
        }

      priv->rotation = 0;
      priv->power = 0;
      priv->contrast = 0;
      priv->framerate = 0;

      lcd_reset(priv);

      ret = nxmutex_lock(&priv->lock);
      if (ret < 0)
        {
          return ret;
        }

      lcd_init_sequence(priv, false);
      lcd_set_madctl(priv);
      lcd_fill_solid(priv, 0x0000);
      nxmutex_unlock(&priv->lock);

      priv->dev.getvideoinfo = lcd_getvideoinfo;
      priv->dev.getplaneinfo = lcd_getplaneinfo;
      priv->dev.getpower = lcd_getpower;
      priv->dev.setpower = lcd_setpower;
      priv->dev.getcontrast = lcd_getcontrast;
      priv->dev.setcontrast = lcd_setcontrast;
      priv->dev.setframerate = lcd_setframerate;
      priv->dev.getframerate = lcd_getframerate;
      priv->dev.getareaalign = lcd_getareaalign;
      priv->dev.ioctl = lcd_ioctl;
      priv->plane.dev = &priv->dev;
      priv->plane.bpp = LCD_BPP;
      priv->plane.buffer = (FAR uint8_t *)priv->runbuffer;
      priv->initialized = true;

      syslog(LOG_INFO, "lcd: GC9D01 %s panel initialized (%s)\n",
             devno == 0 ? "left" : "right",
             priv->hw_spi ? "SPI1" : "bit-bang");
    }

  return OK;
}

struct lcd_dev_s *board_lcd_getdev(int devno)
{
  if (devno < 0 || devno >= BK7258_BOARD_LCD_COUNT ||
      !g_lcd[devno].initialized)
    {
      return NULL;
    }

  return &g_lcd[devno].dev;
}

#endif /* CONFIG_BK7258_LCD */
