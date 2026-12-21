/****************************************************************************
 * BK7258 DevKit GC2145 DVP camera driver header
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Derived from: open-vela/contest2026_098_zhanshangxingguang@65da7e24
 *               board/contest_board/include/bk7258_camera.h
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

#ifndef __BOARDS_ARM_BK7258_BK7258_DEVKIT_INCLUDE_BK7258_CAMERA_H
#define __BOARDS_ARM_BK7258_BK7258_DEVKIT_INCLUDE_BK7258_CAMERA_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

int bk7258_camera_pwrdump(void);
int bk7258_camera_id(void);
int bk7258_camera_io(void);
int bk7258_camera_buf(void);
int bk7258_camera_init(void);
int bk7258_camera_stop(void);
int bk7258_camera_sync(void);
int bk7258_camera_grab(void);
int bk7258_camera_stream(int n_frames);
typedef bool (*bk7258_camera_preview_frame_cb_t)(uint32_t frame, void *arg);

int bk7258_camera_preview(int n_frames, int lcd_devno, int swap_uv);
int bk7258_camera_preview_run(int lcd_devno, int swap_uv,
                              bk7258_camera_preview_frame_cb_t cb,
                              void *arg);
int bk7258_camera_cycle(int rounds, int frames_per_round);
bool bk7258_camera_dvp_active(void);

#ifdef __cplusplus
}
#endif

#endif /* __BOARDS_ARM_BK7258_BK7258_DEVKIT_INCLUDE_BK7258_CAMERA_H */
