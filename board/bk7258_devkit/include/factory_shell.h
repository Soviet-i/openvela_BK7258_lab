/* SPDX-License-Identifier: Apache-2.0 */

#ifndef BK7258_DEVKIT_FACTORY_SHELL_H
#define BK7258_DEVKIT_FACTORY_SHELL_H

#include <stdbool.h>
#include <stdint.h>

/* Conversational AI R1 factory CP: MB_CHNL_LOG (logical channel 14). */

#define BK7258_R1_LOG_TX       0x1eu
#define BK7258_R1_LOG_RX       0x4eu
#define BK7258_R1_LOG_OUT      1u
#define BK7258_R1_LOG_DONE     2u
#define BK7258_R1_USER_INPUT   3u
#define BK7258_R1_LOG_UNBLOCK  5u

#define BK7258_R1_ACK_PENDING  1u
#define BK7258_R1_ACK_COMPLETE 2u
#define BK7258_R1_ACK_FAIL     3u
#define BK7258_R1_ACK_BLOCK    0x10000u

/* The two 16-byte mailbox envelopes in this CP build. Command text lives
 * separately in CPU0 SRAM, below the base of our AP allocation.
 */

#define BK7258_R1_CP_BOX0      0x28005374u
#define BK7258_R1_CP_BOX1      0x28005384u
#define BK7258_R1_CP_RAM_BASE  0x28000000u

static inline bool bk7258_r1_log_accepted(uint32_t ack)
{
  return ack == BK7258_R1_ACK_COMPLETE || ack == BK7258_R1_ACK_PENDING ||
         ack == (BK7258_R1_ACK_PENDING | BK7258_R1_ACK_BLOCK);
}

#endif
