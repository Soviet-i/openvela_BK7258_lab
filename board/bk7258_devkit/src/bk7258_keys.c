/****************************************************************************
 * BK7258 DevKit onboard key (S1/S2/S3) polling driver
 *
 * R1/AIDK button mapping (active-low, internal pull-up):
 *   S1 = P13, S2 = P12 (power key), S3 = P8
 *
 * SPDX-License-Identifier: Apache-2.0
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <arch/board/board.h>
#include <arch/board/bk7258_keys.h>

#ifdef CONFIG_ARCH_BOARD_BK7258_DEVKIT

#define KEY_GPIO_INPUT          (1u << 0)
#define KEY_GPIO_OUTPUT         (1u << 1)
#define KEY_GPIO_INPUT_EN       (1u << 2)
#define KEY_GPIO_OUTPUT_EN      (1u << 3)
#define KEY_GPIO_PULL_MODE      (1u << 4)
#define KEY_GPIO_PULL_EN        (1u << 5)
#define KEY_GPIO_2ND_FUNC       (1u << 6)

struct key_gpio_state_s
{
  int       pin;
  uintptr_t cfg_addr;
  uintptr_t func_addr;
  uint32_t  cfg;
  uint32_t  func;
};

static struct key_gpio_state_s g_keys[BK7258_KEY_COUNT] =
{
  { .pin = BK7258_BOARD_KEY_S1_PIN },
  { .pin = BK7258_BOARD_KEY_S2_PIN },
  { .pin = BK7258_BOARD_KEY_S3_PIN },
};

static bool g_keys_inited;

static inline uint32_t key_read32(uintptr_t addr)
{
  return *(volatile uint32_t *)addr;
}

static inline void key_write32(uintptr_t addr, uint32_t value)
{
  *(volatile uint32_t *)addr = value;
}

int bk7258_keys_init(void)
{
  int i;

  if (g_keys_inited)
    {
      return 0;
    }

  for (i = 0; i < BK7258_KEY_COUNT; i++)
    {
      struct key_gpio_state_s *key = &g_keys[i];
      uintptr_t cfg_addr = BK7258_BOARD_AON_GPIO_BASE +
                           (uintptr_t)key->pin * 4u;
      uintptr_t func_addr = BK7258_BOARD_GPIO_FUNC_BASE +
                            (uintptr_t)(key->pin / 8) * 4u;
      uint32_t cfg;
      uint32_t func;
      uint32_t shift = (uint32_t)(key->pin & 7) * 4u;

      cfg = key_read32(cfg_addr);
      func = key_read32(func_addr);
      key->cfg_addr = cfg_addr;
      key->func_addr = func_addr;
      key->cfg = cfg;
      key->func = func;

      /* Select GPIO function, input enabled, output disabled, pull-up. */

      func &= ~(0xfu << shift);
      key_write32(func_addr, func);

      cfg &= ~(KEY_GPIO_2ND_FUNC | KEY_GPIO_OUTPUT);
      cfg |= (KEY_GPIO_INPUT_EN | KEY_GPIO_OUTPUT_EN |
              KEY_GPIO_PULL_MODE | KEY_GPIO_PULL_EN);
      key_write32(cfg_addr, cfg);
    }

  g_keys_inited = true;
  return 0;
}

void bk7258_keys_deinit(void)
{
  int i;

  if (!g_keys_inited)
    {
      return;
    }

  for (i = 0; i < BK7258_KEY_COUNT; i++)
    {
      struct key_gpio_state_s *key = &g_keys[i];

      key_write32(key->cfg_addr, key->cfg);
      key_write32(key->func_addr, key->func);
    }

  g_keys_inited = false;
}

uint8_t bk7258_keys_read(void)
{
  uint8_t mask = 0;
  int i;

  if (!g_keys_inited)
    {
      return 0;
    }

  for (i = 0; i < BK7258_KEY_COUNT; i++)
    {
      uint32_t cfg = key_read32(g_keys[i].cfg_addr);

      if ((cfg & KEY_GPIO_INPUT) == 0u)
        {
          mask |= (uint8_t)BK7258_KEY_BIT(i);
        }
    }

  return mask;
}

bool bk7258_key_pressed(enum bk7258_key_e key)
{
  if (!g_keys_inited || (unsigned)key >= BK7258_KEY_COUNT)
    {
      return false;
    }

  return (bk7258_keys_read() & BK7258_KEY_BIT(key)) != 0u;
}

const char *bk7258_key_name(enum bk7258_key_e key)
{
  switch (key)
    {
      case BK7258_KEY_S1:
        return "S1";
      case BK7258_KEY_S2:
        return "S2";
      case BK7258_KEY_S3:
        return "S3";
      default:
        return "?";
    }
}

#else

int bk7258_keys_init(void)
{
  return -ENOSYS;
}

void bk7258_keys_deinit(void)
{
}

uint8_t bk7258_keys_read(void)
{
  return 0;
}

bool bk7258_key_pressed(enum bk7258_key_e key)
{
  (void)key;
  return false;
}

const char *bk7258_key_name(enum bk7258_key_e key)
{
  (void)key;
  return "?";
}

#endif
