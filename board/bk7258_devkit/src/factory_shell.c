/* SPDX-License-Identifier: Apache-2.0 */

/* NuttX serial lower-half backend for the R1 factory CP's line-forwarding
 * shell. The CP owns the physical UART. Its LOG protocol passes references,
 * not UART bytes: a pending ACK leaves the payload owned by the reader.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <nuttx/circbuf.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/kthread.h>
#include <nuttx/semaphore.h>
#include <nuttx/signal.h>
#include <nuttx/spinlock.h>
#include "../include/board.h"
#include "hardware/bk7258_mbox.h"

#define R1_INPUT_MAX 159u
#define R1_RESPONSE_TAG (7u << 11)
#define R1_TAG_INDEX    0x07ffu

static uint8_t g_txmem[CONFIG_BK7258_MB_UART0_TXBUFSIZE];
static uint8_t g_rxmem[CONFIG_BK7258_MB_UART0_RXBUFSIZE];
static struct circbuf_s g_tx = CIRCBUF_INITIALIZER(g_txmem, sizeof(g_txmem));
static struct circbuf_s g_rx = CIRCBUF_INITIALIZER(g_rxmem, sizeof(g_rxmem));
static sem_t g_wake = SEM_INITIALIZER(0);
static bk7258_mb_uart_callback_t g_notify;
static void *g_notify_arg;
static bool g_started;
static bool g_probe;
static bool g_busy;
static bool g_held;
static bool g_probe_held;
static uint16_t g_tag;
static size_t g_unconfirmed;
static uint8_t g_data[BK7258_MB_UART_CHUNK_SIZE] aligned_data(32);
static uint8_t g_ping = '\r';

#ifdef CONFIG_EXAMPLES_PERFBENCH
/* The serial core may split a prompt across writes. Timestamp the first
 * complete prompt accepted by the AP console, before the CP's USB latency.
 * CLOCK_MONOTONIC starts at SysTick initialization; later prompts must
 * not move this endpoint.
 */

static uint32_t g_first_prompt_us;

static void observe_prompt(const uint8_t *data, ssize_t len)
{
  static const char prompt[] = CONFIG_NSH_PROMPT_STRING;
  static size_t matched;

  for (ssize_t i = 0; i < len && !g_first_prompt_us; i++)
    {
      matched = data[i] == prompt[matched] ? matched + 1 :
                (size_t)(data[i] == prompt[0]);
      if (matched == sizeof(prompt) - 1)
        {
          struct timespec ts;
          clock_systime_timespec(&ts);
          g_first_prompt_us = (uint32_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
          matched = 0;
        }
    }
}

uint32_t bk7258_first_prompt_us(void)
{
  return g_first_prompt_us;
}
#endif

static void consume_data(void)
{
  circbuf_skip(&g_tx, g_unconfirmed);
  g_unconfirmed = 0;
}

static void tx_ack(const struct bk7258_mb_wire_message *ack, int result,
                   void *arg)
{
  bool *held = arg;

  /* The logical transport has matched channel, command and sequence.
   * An uncertain timeout is not permission to overwrite shared data.
   * A later release or a peer reset can relinquish the slot.
   */

  if (ack != NULL && held == &g_held)
    {
      if (result == 0)
        {
          consume_data();
        }
      else
        {
          g_unconfirmed = 0;  /* CPU0 rejected it: leave the ring intact. */
        }
    }

  if (ack != NULL && (result < 0 || ack->reserved == BK7258_R1_ACK_COMPLETE))
    {
      *held = false;
    }
  else if (ack == NULL && held == &g_probe_held)
    {
      /* A lost probe ACK must not prevent another probe. Its one byte is
       * immutable, even if the CP still references the original request.
       */

      g_probe_held = false;
    }

  g_busy = false;
  nxsem_post(&g_wake);
}

static int shell_rx(const struct bk7258_mb_wire_message *m, uint8_t *reply,
                    void *arg)
{
  const uint8_t *p = (const uint8_t *)(uintptr_t)m->payload_address;
  size_t n = m->payload_length;
  uint8_t cmd = bk7258_mb_header_cmd(m);
  uint16_t tag = (uint16_t)m->crc8 << 8 | m->flags;

  *reply = BK7258_R1_ACK_FAIL;
  if (cmd == BK7258_R1_LOG_DONE || cmd == BK7258_R1_LOG_UNBLOCK)
    {
      if (g_held && p == g_data && tag == g_tag)
        {
          consume_data();  /* DONE may arrive before or instead of the ACK. */
          g_held = false;
        }
      else if (p == &g_ping && tag == 0)
        {
          g_probe_held = false;
        }
    }
  else if (cmd == BK7258_R1_USER_INPUT)
    {
      if (n > R1_INPUT_MAX || m->payload_address < BK7258_R1_CP_RAM_BASE ||
          m->payload_address >= CONFIG_RAM_START ||
          n > CONFIG_RAM_START - m->payload_address)
        {
          return 0;  /* An application-level rejection, not a link error. */
        }

      while (n && (p[n - 1] == '\0' || p[n - 1] == '\r' || p[n - 1] == '\n'))
        {
          n--;
        }

      if (circbuf_space(&g_rx) < n + 1 || memchr(p, '\0', n) != NULL)
        {
          return 0;
        }

      circbuf_write(&g_rx, p, n);
      circbuf_write(&g_rx, "\r", 1);
    }
  else
    {
      return -ENOSYS;
    }

  *reply = BK7258_R1_ACK_COMPLETE;
  nxsem_post(&g_wake);
  return 0;
}

static void send_log(bool probe)
{
  struct bk7258_mb_wire_message m = {0};
  bool *held = probe ? &g_probe_held : &g_held;
  size_t n;
  int ret;

  if (g_busy || g_probe_held || g_held)
    {
      return;
    }

  n = probe ? 1 : circbuf_peek(&g_tx, g_data, sizeof(g_data));
  if (!n)
    {
      return;
    }

  if (!probe)
    {
      /* The response queue returns PENDING and sends LOG_DONE after UART
       * transmission. That independent release also works when the
       * transport ACK was late. Only the immutable probe uses queue 0.
       */

      g_tag = R1_RESPONSE_TAG | ((g_tag + 1u) & R1_TAG_INDEX);
      m.flags = (uint8_t)g_tag;
      m.crc8 = g_tag >> 8;
      g_unconfirmed = n;
    }

  m.header = BK7258_R1_LOG_OUT;
  m.payload_address = (uintptr_t)(probe ? &g_ping : g_data);
  m.payload_length = n;
  *held = true;
  g_busy = true;
  ret = bk7258_mailbox_send_wire(BK7258_R1_LOG_TX, &m, tx_ack, held);
  if (ret < 0)
    {
      *held = false;
      g_busy = false;
      if (!probe)
        {
          g_unconfirmed = 0;
        }
    }
  else if (probe)
    {
      g_probe = false;
    }
}

static int shell_worker(int argc, char *argv[])
{
  uint32_t generation = bk7258_mailbox_peer_reset_generation();

  for (;;)
    {
      irqstate_t flags;
      bk7258_mb_uart_callback_t notify;
      void *arg;
      uint32_t now;

      nxsem_tickwait_uninterruptible(&g_wake, MSEC2TICK(10));
      nxsem_reset(&g_wake, 0);
      flags = enter_critical_section();
      now = bk7258_mailbox_peer_reset_generation();
      if (now != generation)
        {
          generation = now;
          g_unconfirmed = 0;
          g_held = false;
          g_probe_held = false;
        }

      if (bk7258_mailbox_link_state() == BK7258_MB_LINK_PROBING)
        {
          send_log(true);
        }
      else if (bk7258_mailbox_link_ready())
        {
          send_log(g_probe);
        }

      notify = g_notify;
      arg = g_notify_arg;
      leave_critical_section(flags);
      if (notify)
        {
          notify(arg);
        }
    }

  return 0;
}

int bk7258_mb_uart_init(void)
{
  int ret = bk7258_mailbox_register_rx(BK7258_R1_LOG_RX, shell_rx, NULL);
  if (ret >= 0 && !g_started)
    {
      ret = kthread_create("r1-shell", 106, 2048, shell_worker, NULL);
      g_started = ret >= 0;
    }

  return ret < 0 ? ret : 0;
}

void bk7258_mb_uart_start(void)
{
  bk7258_mailbox_start_probe();
  nxsem_post(&g_wake);
}

void bk7258_mb_uart_request_state(void)
{
  irqstate_t flags = enter_critical_section();
  g_probe = true;
  leave_critical_section(flags);
  nxsem_post(&g_wake);
}

ssize_t bk7258_mbox_uart_write(const uint8_t *data, size_t len)
{
  irqstate_t flags = enter_critical_section();
  ssize_t n = circbuf_write(&g_tx, data, len);
#ifdef CONFIG_EXAMPLES_PERFBENCH
  if (!g_first_prompt_us)
    {
      observe_prompt(data, n);
    }
#endif
  leave_critical_section(flags);
  if (g_started && n > 0)
    {
      nxsem_post(&g_wake);
    }

  return n;
}

ssize_t bk7258_mbox_uart_read(uint8_t *data, size_t len, unsigned int *status)
{
  irqstate_t flags = enter_critical_section();
  ssize_t n = circbuf_read(&g_rx, data, len);
  leave_critical_section(flags);
  if (status)
    {
      *status = 0;
    }

  return n;
}

bool bk7258_mbox_uart_rxavailable(void)
{
  irqstate_t flags = enter_critical_section();
  bool ready = !circbuf_is_empty(&g_rx);
  leave_critical_section(flags);
  return ready;
}

bool bk7258_mbox_uart_txready(void)
{
  irqstate_t flags = enter_critical_section();
  bool ready = g_started && !circbuf_is_full(&g_tx);
  leave_critical_section(flags);
  return ready;
}

bool bk7258_mbox_uart_txempty(void)
{
  irqstate_t flags = enter_critical_section();
  bool empty = circbuf_is_empty(&g_tx) && !g_busy && !g_held;
  leave_critical_section(flags);
  return empty;
}

void bk7258_mbox_uart_set_callback(bk7258_mb_uart_callback_t notify, void *arg)
{
  irqstate_t flags = enter_critical_section();
  g_notify = notify;
  g_notify_arg = arg;
  leave_critical_section(flags);
}

int bk7258_mbox_uart_flush(unsigned int timeout_ms)
{
  clock_t start = clock_systime_ticks();
  while (!bk7258_mbox_uart_txempty())
    {
      if (clock_systime_ticks() - start >= MSEC2TICK(timeout_ms))
        {
          return -ETIMEDOUT;
        }

      nxsig_usleep(1000);
    }

  return 0;
}

void bk7258_mbox_uart_early_init(void)
{
  /* The statically initialized TX ring already accepts early output. */
}

void bk7258_mbox_uart_rxflowcontrol(bool upper)
{
  /* CPU0 submits whole lines; shell_rx checks space before accepting one. */
}

void bk7258_mbox_uart_crash_mode(void)
{
}

void bk7258_mbox_uart_drain_polled(void)
{
  /* The factory CP owns the UART; normal LOG transfers require its ACK. */
}

void bk7258_mbox_uart_dump_stats(void)
{
  irqstate_t flags = enter_critical_section();
  size_t rx = circbuf_used(&g_rx);
  size_t tx = circbuf_used(&g_tx);
  bool held = g_held;
  leave_critical_section(flags);
  printf("r1-shell: rx=%zu tx=%zu held=%u\n", rx, tx, held);
}
