/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#ifndef DRV_EXTENSION_H_
#define DRV_EXTENSION_H_

#include <hggc_runtime.h>
#include "internal/host/drv_eit/drv_eit_pccl.h"

// ppu1.0
#define CE_DISPATCH_MASK_L 0x100FF
#define CE_DISPATCH_MASK_H 0x2FF00

// ppu1.5
#define CU_DISPATCH_MASK_L 0x00000000FFFFF
#define CU_DISPATCH_MASK_H 0xFFFFF00000000

union  ppuDispatchStrategy_100 {
  struct {
    unsigned int        disp_mode             : 1;
    unsigned int        jump_dim              : 1;
    unsigned int        onebatch_per_ce       : 1;
    unsigned int        skew_en               : 1;
    unsigned int        tb_per_cu             : 4;
    unsigned int        traverse_y_step       : 7;
    unsigned int        rsvd_15               : 1;
    unsigned int        traverse_stride_width : 7;
    unsigned int        rsvd_23               : 1;
    unsigned int        wait_en               : 1;
    unsigned int        rsvd_31_25            : 7;
  } bits;
  unsigned int          val;
};

union ppuDispatchMask_100 {
  struct {
    unsigned int        ce_mask              : 18;
    unsigned int        rsvd_27_18           : 10;
    unsigned int        cu_mask              : 4;
  } bits;
  unsigned int          val;
};

struct ppuDispatchStrategy_105 {
  union {
    struct {
      uint32_t dispMode          : 1;
      uint32_t jumpDim           : 1;
      uint32_t oneBatchPerCe     : 1;
      uint32_t skewEn            : 1;
      uint32_t tbPerCu           : 4;
      uint32_t rsvd23_8          : 16;
      uint32_t waitEn            : 1;
      uint32_t d2dDispPingPongEn : 1;
      uint32_t startCeEn         : 1;
      uint32_t startCeId         : 4;
      uint32_t reserved          : 1;
    } bits;
    uint32_t val;
  } strategy;

  union {
    struct {
      uint32_t traverseYStep       : 7;
      uint32_t traverseXStep       : 6;
      uint32_t preAllocateEn       : 1;
      uint32_t lastRoundEn         : 1;
      uint32_t lastRoundOnetbPerCe : 1;
      uint32_t lastRoundTbPerCu    : 4;
      uint32_t reserved            : 12;
    } bits;
    uint32_t val;
  } strategy1;

  union {
    struct {
      uint32_t lastRoundBeginNumber : 32;
    } bits;
    uint32_t val;
  } strategy2;
};

struct ppuDispatchMask_105 {
  uint64_t cu_mask;
  uint64_t cu_mask1;
  uint64_t cu_mask2;
};

union ppukernelControl_105 {
  struct {
    uint32_t rsvd_13_0       : 14;
    uint32_t fbStallStEn     : 1;
    uint32_t fbStallStType   : 1;
    uint32_t rsvd_24_16      : 9;
    uint32_t blockAgeEn      : 1;
    uint32_t rsvd_31_26      : 6;
  } bits;
  uint32_t val;
};

enum ppuFuncAttribute {
  ppuFuncAttributeMaxDynamicSharedMemorySize        = 8, /**< Maximum dynamic shared memory size */
  ppuFuncAttributePreferredSharedMemoryCarveout     = 9, /**< Preferred shared memory-L1 cache split */
  ppuFuncAttributeDispatchStrategy                  = 128, /**< Dispatch Strategy */
  ppuFuncAttributeBlockAgeEn                        = 129, /* block age priority when scheduling warps*/
  ppuFuncAttributeDispatchMask                      = 130, /* Dispatch mask*/
  ppuFuncAttributeMax
};

enum ppuDeviceAttr {
  ppuDevAttrPpuId                             = 201, /**< Device's PPU ID */
  ppuDevAttrDevDispatchMask                   = 202, /**< Device's dispatch mask (CE and CU mask) */
  ppuDevAttrIcnDispatchMask                   = 203, /**< Device's dispatch CE mask that is icn performance friendly */
  ppuDevAttrPrivateEnd
};

enum ppuDeviceP2PAttr {
  ppuDevP2PAttrMinPath                      = 256, /**< Path count between two devices */
  ppuDevP2PAttrBandWidth                    = 257, /**< Band width in MB */
  ppuDevP2PAttrIsNeighbor                   = 258, /**< Whether two devices are direct neighbor or not */
};

enum ppuEitFuncAttribute {
  ppuEitFuncAttributeKernelControl     = 0, /**< Kernel control setting */
  ppuEitFuncAttributeDispatchCuMask    = 1, /**< Kernel dispatch ce/cumask setting */
  ppuEitFuncAttributeDispatchStrategy  = 200, /**< Kernel dispatch strategy setting */
};

void sailshmem_init_icn_dispatch_mask();

#endif
