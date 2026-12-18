/****************************************************************************
 * BK7258 DevKit board - boot initialization
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Board: Agora & Broadcom "Conversational AI Dev Kit R1" (Beken BK7258)
 ****************************************************************************/

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <nuttx/board.h>
#include <nuttx/arch.h>
#include <nuttx/config.h>
#include <nuttx/irq.h>
#include <nuttx/spinlock.h>
#ifdef CONFIG_FS_PROCFS
#  include <nuttx/fs/fs.h>
#endif
#if defined(CONFIG_BK7258_LCD) && defined(CONFIG_LCD_DEV)
#  include <nuttx/lcd/lcd_dev.h>
#endif

#include "../include/board.h"
#include "hardware/bk7258_mbox.h"

#ifdef CONFIG_BK7258_WIFI
#  include "bk7258_wifi.h"
#endif

#ifdef CONFIG_ARCH_BOARD_BK7258_DEVKIT

/* PWC command the CP's CPU1 boot watchdog waits for.  It is private to
 * bk7258_pm_pwc.c as PM_CPU1_BOOT_READY_CMD, but board_early_initialize has to
 * post the frame directly because the scheduler is not running yet.
 */

#define BK7258_BOARD_PWC_CPU1_BOOT_READY 0x05u

static inline uint32_t bk7258_board_read(uintptr_t address)
{
  return *(volatile uint32_t *)address;
}

static inline void bk7258_board_write(uintptr_t address, uint32_t value)
{
  *(volatile uint32_t *)address = value;
}

static int bk7258_board_configure_led(unsigned int pin, bool on)
{
  uintptr_t func_address;
  uintptr_t gpio_address;
  uint32_t func_shift;
  uint32_t value;

  if (pin >= 56)
    {
      return -EINVAL;
    }

  /* Each system-function register contains eight four-bit pin selectors.
   * Selector zero is the ordinary GPIO function. */

  func_address = BK7258_BOARD_GPIO_FUNC_BASE + (pin / 8) * 4;
  func_shift = (pin % 8) * 4;
  value = bk7258_board_read(func_address);
  value &= ~(0xfu << func_shift);
  bk7258_board_write(func_address, value);

  /* Keep unrelated GPIO fields intact.  In particular, do not write the
   * whole word with 0x2/0x0: the SDK uses bit 3 as an active-low output
   * enable, and other bits may belong to pull or alternate-function setup. */

  gpio_address = BK7258_BOARD_AON_GPIO_BASE + pin * 4;
  value = bk7258_board_read(gpio_address);
  value &= ~(BK7258_BOARD_GPIO_MODE_MASK |
             BK7258_BOARD_GPIO_VALUE |
             BK7258_BOARD_GPIO_PULL_MODE |
             BK7258_BOARD_GPIO_PULL_EN |
             BK7258_BOARD_GPIO_2ND_FUNC);
  if (on == (BK7258_BOARD_LED_ACTIVE_HIGH != 0))
    {
      value |= BK7258_BOARD_GPIO_VALUE;
    }

  bk7258_board_write(gpio_address, value);
  return 0;
}

bool bk7258_board_feedback_available(void)
{
  return true;
}

void bk7258_board_audio_pa(bool enabled)
{
  /* GPIO50 -> R70 -> PA CTRL; R71 pulls down to shutdown. */
  irqstate_t flags = enter_critical_section();
  uintptr_t gpio = BK7258_BOARD_AON_GPIO_BASE + 50 * 4;
  uintptr_t func = BK7258_BOARD_GPIO_FUNC_BASE + (50 / 8) * 4;
  uint32_t value = bk7258_board_read(gpio);

  value &= ~(BK7258_BOARD_GPIO_MODE_MASK | BK7258_BOARD_GPIO_VALUE |
             BK7258_BOARD_GPIO_PULL_MODE | BK7258_BOARD_GPIO_PULL_EN |
             BK7258_BOARD_GPIO_2ND_FUNC);
  if (enabled)
    {
      value |= BK7258_BOARD_GPIO_VALUE;
    }

  bk7258_board_write(gpio, value);
  value = bk7258_board_read(func) & ~(0xfu << ((50 % 8) * 4));
  bk7258_board_write(func, value);
  leave_critical_section(flags);
}

int bk7258_board_set_led(unsigned int led, bool on)
{
  unsigned int pin;

  if (led == 0)
    {
      pin = BK7258_BOARD_RED_LED_PIN;
    }
  else if (led == 1)
    {
      pin = BK7258_BOARD_GREEN_LED_PIN;
    }
  else
    {
      return -EINVAL;
    }

  return bk7258_board_configure_led(pin, on);
}

int bk7258_board_set_feedback(enum bk7258_board_feedback_e feedback)
{
  bool red;
  bool green;

  switch (feedback)
    {
      case BK7258_BOARD_FEEDBACK_LISTENING:
        red = false;
        green = true;
        break;

      case BK7258_BOARD_FEEDBACK_THINKING:
        red = true;
        green = true;
        break;

      case BK7258_BOARD_FEEDBACK_RESPONDING:
        red = false;
        green = true;
        break;

      case BK7258_BOARD_FEEDBACK_REMINDER:
      case BK7258_BOARD_FEEDBACK_ERROR:
        red = true;
        green = false;
        break;

      case BK7258_BOARD_FEEDBACK_OFF:
        red = false;
        green = false;
        break;

      default:
        return -EINVAL;
    }

  if (bk7258_board_set_led(0, red) < 0 ||
      bk7258_board_set_led(1, green) < 0)
    {
      return -EIO;
    }

  return 0;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: openvela_board_initialize
 *
 * Description:
 *   Set the initial AP-owned outputs. The factory CP handles the USB serial
 *   console and forwards CPU1 commands over the mailbox.
 *
 ****************************************************************************/

void openvela_board_initialize(void)
{
#ifdef CONFIG_BK7258_AUDIO
  bk7258_board_audio_pa(false);
#endif
  /* Leave both status LEDs off until an application state claims them. */
  (void)bk7258_board_set_feedback(BK7258_BOARD_FEEDBACK_OFF);
}

/****************************************************************************
 * Name: board_early_initialize
 *
 * Description:
 *   Called from nx_start() on the startup thread when
 *   CONFIG_BOARD_EARLY_INITIALIZE is enabled.
 *
 ****************************************************************************/

void board_early_initialize(void)
{
#ifdef CONFIG_ARCH_PERF_EVENTS
  up_perf_init((void *)(uintptr_t)BK7258_BOARD_CORE_HZ);
#endif
  openvela_board_initialize();

  /* The CP's CPU1 boot watchdog gives the AP roughly 500 ms before it reports
   * "cp0 boot cp1 time out" and retries twice.  The PWC boot-ready frame is
   * what clears it, but the full service needs mutexes and semaphores that the
   * scheduler cannot provide yet, so only the frame itself is posted here.
   * bk7258_pwc_start() still runs from board_late_initialize and waits for the
   * acknowledgement as before. */

  (void)bk7258_mailbox_send_pwc(BK7258_BOARD_PWC_CPU1_BOOT_READY, 1, 0, 0);
}

#ifdef CONFIG_BOARD_LATE_INITIALIZE

void board_late_initialize(void)
{
  int ret;

  /* The CP's CPU1 boot watchdog waits for the AP's PWC boot-ready frame, which
   * board_early_initialize already posted inside the watchdog window.  Starting
   * the service here waits for the acknowledgement and brings up the worker. */

  ret = bk7258_pwc_start();
  if (ret < 0)
    {
      printf("BK7258 PWC boot-ready failed: %d\n", ret);
      return;
    }

  /* Start the CP heartbeat before waiting for the shell's mailbox ACK. */
  ret = bk7258_ipc_heartbeat_start();
  if (ret < 0)
    {
      printf("BK7258 IPC heartbeat failed: %d\n", ret);
      return;
    }

  ret = bk7258_mailbox_wait_link_ready(8000);
  if (ret < 0)
    {
      printf("BK7258 mailbox link failed: %d\n", ret);
      bk7258_mailbox_dump_stats();
      return;
    }

  printf("BK7258 mailbox, heartbeat and CPU1 boot-ready services active\n");

#ifdef CONFIG_BK7258_PSRAM
  ret = bk7258_pwc_psram_start();
  if (ret < 0)
    {
      /* Voice will reject allocation; retain the console and networking. */
      printf("BK7258 PSRAM unavailable: %d; voice disabled, boot continues\n", ret);
    }
#endif

#ifdef CONFIG_FS_PROCFS
  ret = nx_mount(NULL, "/proc", "procfs", 0, NULL);
  if (ret < 0 && ret != -EBUSY)
    {
      printf("BK7258 procfs mount failed: %d\n", ret);
    }
#endif

#ifdef CONFIG_BK7258_LCD
  ret = board_lcd_initialize();
  if (ret < 0)
    {
      printf("BK7258 LCD initialization failed: %d\n", ret);
    }
#ifdef CONFIG_LCD_DEV
  else
    {
      int devno;

      for (devno = 0; devno < BK7258_BOARD_LCD_COUNT; devno++)
        {
          ret = lcddev_register(devno);
          if (ret < 0)
            {
              printf("BK7258 /dev/lcd%d registration failed: %d\n",
                     devno, ret);
            }
          else
            {
              printf("BK7258 LCD /dev/lcd%d registered\n", devno);
            }
        }
    }
#endif
#endif

#ifdef CONFIG_BK7258_WIFI
  ret = bk7258_wifi_initialize();
  if (ret < 0)
    {
      printf("BK7258 Wi-Fi initialization failed: %d\n", ret);
      return;
    }

  printf("BK7258 Wi-Fi netdev initialized\n");
#endif
}

#endif /* CONFIG_BOARD_LATE_INITIALIZE */

#ifdef CONFIG_BOARDCTL

/****************************************************************************
 * Name: board_app_initialize
 *
 * Description:
 *   Perform application specific initialization.  This function is never
 *   called directly from application code, but only indirectly via the
 *   (non-standard) boardctl() interface using the command BOARDIOC_INIT.
 *
 ****************************************************************************/

int board_app_initialize(uintptr_t arg)
{
  UNUSED(arg);
  return 0;
}

#endif /* CONFIG_BOARDCTL */

#ifdef CONFIG_BOARDCTL_RESET

/****************************************************************************
 * Name: board_reset
 ****************************************************************************/

int board_reset(int status)
{
  UNUSED(status);
  up_systemreset();
  return 0;
}

#endif /* CONFIG_BOARDCTL_RESET */

#endif /* CONFIG_ARCH_BOARD_BK7258_DEVKIT */
