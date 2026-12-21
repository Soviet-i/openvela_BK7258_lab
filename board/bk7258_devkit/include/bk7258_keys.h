/****************************************************************************
 * BK7258 DevKit onboard key (S1/S2/S3) header
 *
 * SPDX-License-Identifier: Apache-2.0
 ****************************************************************************/

#ifndef __BOARDS_ARM_BK7258_BK7258_DEVKIT_INCLUDE_BK7258_KEYS_H
#define __BOARDS_ARM_BK7258_BK7258_DEVKIT_INCLUDE_BK7258_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

enum bk7258_key_e
{
  BK7258_KEY_S1 = 0,
  BK7258_KEY_S2 = 1,
  BK7258_KEY_S3 = 2,
  BK7258_KEY_COUNT = 3
};

#define BK7258_KEY_BIT(key) (1u << (unsigned)(key))

int bk7258_keys_init(void);
void bk7258_keys_deinit(void);
uint8_t bk7258_keys_read(void);
bool bk7258_key_pressed(enum bk7258_key_e key);
const char *bk7258_key_name(enum bk7258_key_e key);

#ifdef __cplusplus
}
#endif

#endif /* __BOARDS_ARM_BK7258_BK7258_DEVKIT_INCLUDE_BK7258_KEYS_H */
