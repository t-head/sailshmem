/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include <hggc_runtime.h>

#include <unordered_set>
#include "host/nvshmemx_api.h"
#include "internal/host/util.h"
#include "internal/host/sailshmemi_drv_extension.h"

class hggcEitInterface {
public:
  hggcEitInterface(hggcEitInterface const&) = delete;
  void operator=(hggcEitInterface const&) = delete;
  static hggcEitInterface& getInstance() {
    static hggcEitInterface instance;
    return instance;
  }

  bool checkExtTable() {
    if (pFuncTable == NULL) return false;
    else return true;
  }

  hggcError_t wrapHggcDeviceGetP2PAttributeMinPath(int* value, int srcDevice, int dstDevice) {
    return hggcDeviceGetP2PAttribute(value, (hggcDeviceP2PAttr)(ppuDevP2PAttrMinPath), srcDevice, dstDevice);
  }

  hggcError_t wrapHggcDeviceGetAttributePpuId(int* value, int device) {
    return hggcDeviceGetAttribute(value, (hggcDeviceAttr)(ppuDevAttrPpuId), device);
  }

  hggcError_t wrapHggcDeviceGetAttributeDevDispatchMask(int* value, int device) {
    return hggcDeviceGetAttribute(value, (hggcDeviceAttr)(ppuDevAttrDevDispatchMask), device);
  }

  hggcError_t wrapHggcDeviceGetAttributeIcnDispatchMask(int* value, int device) {
    return hggcDeviceGetAttribute(value, (hggcDeviceAttr)(ppuDevAttrIcnDispatchMask), device);
  }

  // force cast from HGresult(eit api return value) to hggcError_t.
  hggcError_t wrapHggcPointerGetIpcAttribute(HGdeviceptr devPtr, HGpointerIpc_attribute* ptrIpcAttr) {
    if (pFuncTable != NULL && pFuncTable->hgPointerGetIpcAttribute != NULL) {
      return (hggcError_t)pFuncTable->hgPointerGetIpcAttribute(devPtr, ptrIpcAttr);
    } else {
      WARN("EIT: hgPointerGetIpcAttribute not available");
      return hggcSuccess;
    }
  }

  hggcError_t wrapHggcMemDump(void* cpuPtr, HGdeviceptr devPtr, ssize_t size) {
    if (pFuncTable != NULL && pFuncTable->hgMemDump != NULL) {
      return (hggcError_t)pFuncTable->hgMemDump(cpuPtr, devPtr, size);
    } else {
      WARN("EIT: hgMemDump not available");
      return hggcSuccess;
    }
  }

  hggcError_t wrapHggcMemLock(HGdeviceptr devPtr, void** ppCpuPtr) {
    if (pFuncTable != NULL && pFuncTable->hgMemLock != NULL) {
      return (hggcError_t)pFuncTable->hgMemLock(devPtr, ppCpuPtr);
    } else {
      WARN("EIT: hgMemLock not available");
      return hggcSuccess;
    }
  }

  hggcError_t wrapHggcMemUnlock(HGdeviceptr dptr) {
    if (pFuncTable != NULL && pFuncTable->hgMemUnlock != NULL) {
      return (hggcError_t)pFuncTable->hgMemUnlock(dptr);
    } else {
      WARN("EIT: hgMemUnlock not available");
      return hggcSuccess;
    }
  }

  hggcError_t wrapHggcStreamCreateForCopyEngine(hggcStream_t* stream) {
    if (pFuncTable != NULL && pFuncTable->hgStreamCreate!= NULL) {
      return (hggcError_t)pFuncTable->hgStreamCreate((HGstream*)stream, HG_EIT_STREAM_NON_BLOCKING | HG_EIT_STREAM_COPY_ENGINE);
    } else {
      NVSHMEMI_ERROR_PRINT("EIT: hgStreamCreate not available");
      return hggcSuccess;
    }
  }

  hggcError_t wrapHggcEitFuncSetAttribute(const void* pSymbol, HGeitFuncAttribute attr, void* pData, uint32_t size) {
    if (pFuncTable != NULL && pFuncTable->hgEitFuncSetAttribute != NULL) {
      hggcError_t res = hggcSuccess;
      HGfunction pFunc = NULL;
      if ((res = hggcGetFuncBySymbol(reinterpret_cast<hggcFunction_t*>(&pFunc), pSymbol)) != hggcSuccess) return res;
      res = (hggcError_t)pFuncTable->hgEitFuncSetAttribute(pFunc, attr, pData, size);
      return res;
    } else {
      WARN("EIT: hgEitFuncSetAttribute not available");
      return hggcSuccess;
    }
  }

  hggcError_t wrapHggcFuncSetDispatchStrategy(const void* pFunc, void* pData, uint32_t size) {
    return wrapHggcEitFuncSetAttribute(pFunc, (HGeitFuncAttribute)(ppuEitFuncAttributeDispatchStrategy), pData, size);
  }

  hggcError_t wrapHggcFuncSetKernelControl(const void* pFunc, void* pData, uint32_t size) {
    return wrapHggcEitFuncSetAttribute(pFunc, (HGeitFuncAttribute)(ppuEitFuncAttributeKernelControl), pData, size);
  }

  hggcError_t wrapHggcFuncSetDispatchCuMask(const void* pFunc, void* pData, uint32_t size) {
    return wrapHggcEitFuncSetAttribute(pFunc, (HGeitFuncAttribute)(ppuEitFuncAttributeDispatchCuMask), pData, size);
  }

  // HGfunction-based variants: caller already has the driver handle (e.g. from JIT
  // cuModuleGetFunction), so we skip hggcGetFuncBySymbol and forward directly to the
  // EIT table.
  HGresult wrapHggcEitFuncSetAttributeByHandle(HGfunction pFunc, HGeitFuncAttribute attr, void* pData, uint32_t size) {
    if (pFuncTable != NULL && pFuncTable->hgEitFuncSetAttribute != NULL) {
      return pFuncTable->hgEitFuncSetAttribute(pFunc, attr, pData, size);
    } else {
      WARN("EIT: hgEitFuncSetAttribute not available");
      return HGGC_SUCCESS;
    }
  }

  HGresult wrapHggcFuncSetDispatchStrategyByHandle(HGfunction pFunc, void* pData, uint32_t size) {
    return wrapHggcEitFuncSetAttributeByHandle(pFunc, HG_EIT_FUNC_ATTRIBUTE_DISPATCH_STRTEGY, pData, size);
  }

  HGresult wrapHggcFuncSetKernelControlByHandle(HGfunction pFunc, void* pData, uint32_t size) {
    return wrapHggcEitFuncSetAttributeByHandle(pFunc, HG_EIT_FUNC_ATTRIBUTE_KERNEL_CONTROL, pData, size);
  }

  HGresult wrapHggcFuncSetDispatchCuMaskByHandle(HGfunction pFunc, void* pData, uint32_t size) {
    return wrapHggcEitFuncSetAttributeByHandle(pFunc, HG_EIT_FUNC_ATTRIBUTE_DISPATCH_CU_MASK, pData, size);
  }

private:
  hggcEitInterface() {
    hggcError_t getEitRes = hggcSuccess;
    pFuncTable = NULL;
    getEitRes = hggcGetExportTable(reinterpret_cast<const void**>(&pFuncTable), reinterpret_cast<const hggcUUID_t *>(&HG_EIT_ID_PCCL));
    if (getEitRes != hggcSuccess || pFuncTable == NULL) {
      WARN("EIT: Fail to get hggc pccl eit table for sailSHMEM, hggcPcclEit: %p", pFuncTable);
      pFuncTable = NULL;
    }
  }

  const HGeitPccl *pFuncTable;
};

int icnDispatchMask;

void sailshmem_init_icn_dispatch_mask() {
  int myDev;
  HGGC_RUNTIME_CHECK(hggcGetDevice(&myDev));
  HGGC_RUNTIME_CHECK(hggcEitInterface::getInstance().wrapHggcDeviceGetAttributeIcnDispatchMask(&icnDispatchMask, myDev));
}

static inline bool seen_before(const void* func) {
    static std::unordered_set<const void*> cache;
    return !cache.insert(func).second;
}

static inline bool seen_before_handle(HGfunction func) {
    static std::unordered_set<HGfunction> cache;
    return !cache.insert(func).second;
}

void sailshmemid_set_dispatch_strategy(const void* func, const sailshmemi_dispatch_config* config) {
  if (seen_before(func)) return;

  bool set_cu_mask = true;
  int sm = get_hggc_comp_cap();
  if (sm == 80) {
    ppuDispatchStrategy_100 schedule = {0};
    schedule.bits.disp_mode = nvshmemi_options.DISP_MODE;
    schedule.bits.tb_per_cu = nvshmemi_options.TB_PER_CU;
    schedule.bits.traverse_y_step = nvshmemi_options.TRAVERSE_Y_STEP;
    if (nvshmemi_options.ONE_BATCH_PER_CE_provided || !config)
        schedule.bits.onebatch_per_ce = nvshmemi_options.ONE_BATCH_PER_CE;
    else
        schedule.bits.onebatch_per_ce = config->one_batch_per_ce;

    ppuDispatchMask_100 dispMask = {0};
    if (nvshmemi_options.CU_MASK_provided) {
      dispMask.bits.cu_mask = nvshmemi_options.CU_MASK;
    } else {
      dispMask.bits.cu_mask = 0xf;
    }

    if (nvshmemi_options.CE_MASK_provided) {
      dispMask.bits.ce_mask = nvshmemi_options.CE_MASK;
    } else if (icnDispatchMask != 0) {
      if (((icnDispatchMask >> 30) & 0x3) == 0x2) {
        // dispatch to bit 8 ~ 15, 17
        dispMask.bits.ce_mask = icnDispatchMask & CE_DISPATCH_MASK_H;
      } else {
        // dispatch to bit 0 ~ 7, 16
        dispMask.bits.ce_mask = icnDispatchMask & CE_DISPATCH_MASK_L;
      }

      // adjust based on user's config
      if (config) {
        if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_ADAPTIVE) {
          int ce_count = __builtin_popcount(dispMask.bits.ce_mask);
          int cu_count = __builtin_popcount(dispMask.bits.cu_mask);
          int max_blocks = ce_count * cu_count;
          if(config->num_blocks > max_blocks) set_cu_mask = false;
        } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_NO) {
          set_cu_mask = false;
        } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_FULL) {
          dispMask.bits.ce_mask = CE_DISPATCH_MASK_L | CE_DISPATCH_MASK_H;
        } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_DEFAULT) {
          // TBD
        }
      }
    } else {
      TRACE(NVSHMEM_COLL, "No specified or ICN dispatch CE mask, use 0xff as default");
      dispMask.bits.ce_mask = 0xff;
    }

    TRACE(NVSHMEM_COLL, "set dispatch strategy 0x%08x", schedule.val);
    HGGC_RUNTIME_CHECK(hggcFuncSetAttribute(func, static_cast<hggcFuncAttribute>(ppuFuncAttributeDispatchStrategy), schedule.val));

    if (set_cu_mask) {
      TRACE(NVSHMEM_COLL, "set dispatch mask 0x%08x", dispMask.val);
      HGGC_RUNTIME_CHECK(hggcFuncSetAttribute(func, static_cast<hggcFuncAttribute>(ppuFuncAttributeDispatchMask), dispMask.val));
    } else {
      TRACE(NVSHMEM_COLL, "skip set dispatch mask !");
    }
  } else if (sm == 89) {
    ppuDispatchStrategy_105 schedule = {0};
    schedule.strategy.bits.dispMode = nvshmemi_options.DISP_MODE;
    schedule.strategy.bits.jumpDim = nvshmemi_options.JUMP_DIM;
    schedule.strategy.bits.skewEn = nvshmemi_options.SKEW_EN;
    schedule.strategy.bits.tbPerCu = nvshmemi_options.TB_PER_CU;
    schedule.strategy.bits.waitEn = nvshmemi_options.WAIT_EN;
    schedule.strategy.bits.d2dDispPingPongEn = nvshmemi_options.D2D_DISP_PING_PONG_EN;
    schedule.strategy.bits.startCeEn = nvshmemi_options.START_CE_EN;
    schedule.strategy.bits.startCeId = nvshmemi_options.START_CE_ID;
    if (nvshmemi_options.ONE_BATCH_PER_CE_provided || !config)
        schedule.strategy.bits.oneBatchPerCe = nvshmemi_options.ONE_BATCH_PER_CE;
    else
        schedule.strategy.bits.oneBatchPerCe = config->one_batch_per_ce;

    schedule.strategy1.bits.traverseYStep = nvshmemi_options.TRAVERSE_Y_STEP;
    schedule.strategy1.bits.traverseXStep = nvshmemi_options.TRAVERSE_X_STEP;
    schedule.strategy1.bits.preAllocateEn = nvshmemi_options.PRE_ALLOC_EN;
    schedule.strategy1.bits.lastRoundEn = nvshmemi_options.LAST_ROUND_EN;
    schedule.strategy1.bits.lastRoundOnetbPerCe = nvshmemi_options.LAST_ROUND_ONETB_PER_CE;
    schedule.strategy1.bits.lastRoundTbPerCu = nvshmemi_options.LAST_ROUND_TB_PER_CU;

    schedule.strategy2.bits.lastRoundBeginNumber = nvshmemi_options.LAST_ROUND_BEGIN_NUMBER;

    ppukernelControl_105 control = {0};
    control.bits.fbStallStEn = nvshmemi_options.FB_STALL_ST_EN;
    control.bits.fbStallStType = nvshmemi_options.FB_STALL_ST_TYPE;
    control.bits.blockAgeEn = nvshmemi_options.BLOCK_AGE_EN;

    ppuDispatchMask_105 cuMask = {0};
    if (nvshmemi_options.CU_MASK_provided) {
      cuMask.cu_mask = nvshmemi_options.CU_MASK;
    } else if (nvshmemi_options.NDIES == 1) {
      cuMask.cu_mask = CU_DISPATCH_MASK_L;
    } else if (nvshmemi_options.NDIES == 2){
      cuMask.cu_mask = CU_DISPATCH_MASK_H | CU_DISPATCH_MASK_L;
    }

    // adjust based on user's config
    if (config) {
      if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_ADAPTIVE) {
        int max_blocks = __builtin_popcountll(cuMask.cu_mask);
        if(config->num_blocks > max_blocks) set_cu_mask = false;
      } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_NO) {
        set_cu_mask = false;
      } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_FULL) {
        if (!nvshmemi_options.CU_MASK_provided) cuMask.cu_mask = CU_DISPATCH_MASK_H | CU_DISPATCH_MASK_L;
      } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_DEFAULT) {
        // TBD
      }
    }

    TRACE(NVSHMEM_COLL, "set dispatch strategy 0x%08x 0x%08x 0x%08x",
                        schedule.strategy.val, schedule.strategy1.val, schedule.strategy2.val);
    HGGC_RUNTIME_CHECK(hggcEitInterface::getInstance().wrapHggcFuncSetDispatchStrategy(func, (void*)&schedule, sizeof(schedule)));

    if (control.bits.fbStallStEn == 1) {
      TRACE(NVSHMEM_COLL, "set kernel control 0x%08x", control.val);
      HGGC_RUNTIME_CHECK(hggcEitInterface::getInstance().wrapHggcFuncSetKernelControl(func, (void*)&control, sizeof(control)));
    }

    if (set_cu_mask) {
      TRACE(NVSHMEM_COLL, "set cumask 0x%010lx", cuMask.cu_mask);
      HGGC_RUNTIME_CHECK(hggcEitInterface::getInstance().wrapHggcFuncSetDispatchCuMask(func, (void*)&cuMask, sizeof(cuMask)));
    } else {
      TRACE(NVSHMEM_COLL, "skip set dispatch mask !");
    }
  }
}

// HGfunction-based variant: caller already holds a driver function handle (e.g.
// obtained from cuModuleGetFunction in a JIT path). The host-symbol-based runtime
// API hggcFuncSetAttribute(const void*, ...) cannot accept HGfunction, so we route
// every attribute set through the EIT table that takes HGfunction directly.
int sailshmemid_set_dispatch_strategy_by_handle(HGfunction func, const sailshmemi_dispatch_config* config) {
  if (seen_before_handle(func)) return 0;

  bool set_cu_mask = true;
  int sm = get_hggc_comp_cap();
  if (sm == 80) {
    ppuDispatchStrategy_100 schedule = {0};
    schedule.bits.disp_mode = nvshmemi_options.DISP_MODE;
    schedule.bits.tb_per_cu = nvshmemi_options.TB_PER_CU;
    schedule.bits.traverse_y_step = nvshmemi_options.TRAVERSE_Y_STEP;
    if (nvshmemi_options.ONE_BATCH_PER_CE_provided || !config)
        schedule.bits.onebatch_per_ce = nvshmemi_options.ONE_BATCH_PER_CE;
    else
        schedule.bits.onebatch_per_ce = config->one_batch_per_ce;

    ppuDispatchMask_100 dispMask = {0};
    if (nvshmemi_options.CU_MASK_provided) {
      dispMask.bits.cu_mask = nvshmemi_options.CU_MASK;
    } else {
      dispMask.bits.cu_mask = 0xf;
    }

    if (nvshmemi_options.CE_MASK_provided) {
      dispMask.bits.ce_mask = nvshmemi_options.CE_MASK;
    } else if (icnDispatchMask != 0) {
      if (((icnDispatchMask >> 30) & 0x3) == 0x2) {
        // dispatch to bit 8 ~ 15, 17
        dispMask.bits.ce_mask = icnDispatchMask & CE_DISPATCH_MASK_H;
      } else {
        // dispatch to bit 0 ~ 7, 16
        dispMask.bits.ce_mask = icnDispatchMask & CE_DISPATCH_MASK_L;
      }

      // adjust based on user's config
      if (config) {
        if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_ADAPTIVE) {
          int ce_count = __builtin_popcount(dispMask.bits.ce_mask);
          int cu_count = __builtin_popcount(dispMask.bits.cu_mask);
          int max_blocks = ce_count * cu_count;
          if(config->num_blocks > max_blocks) set_cu_mask = false;
        } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_NO) {
          set_cu_mask = false;
        } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_FULL) {
          dispMask.bits.ce_mask = CE_DISPATCH_MASK_L | CE_DISPATCH_MASK_H;
        } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_DEFAULT) {
          // TBD
        }
      }
    } else {
      TRACE(NVSHMEM_COLL, "No specified or ICN dispatch CE mask, use 0xff as default");
      dispMask.bits.ce_mask = 0xff;
    }

    TRACE(NVSHMEM_COLL, "[by_handle] set dispatch strategy 0x%08x", schedule.val);
    // Note: on sm80, route attribute setting through driver-level hgFuncSetAttribute
    // instead of the EIT table. The EIT wrappers (wrapHggcFuncSet*ByHandle) cause
    // hangs under hook-mode overlap on ZW810E; hgFuncSetAttribute with .val avoids
    // the descriptor-read/set race entirely.
    HGGC_DRIVER_CHECK(hgFuncSetAttribute(func,
                       static_cast<HGfunction_attribute>(HG_FUNC_ATTRIBUTE_DISPATCH_STRATEGY),
                       schedule.val));

    if (set_cu_mask) {
      TRACE(NVSHMEM_COLL, "[by_handle] set dispatch mask 0x%08x", dispMask.val);
      HGGC_DRIVER_CHECK(hgFuncSetAttribute(func,
                         static_cast<HGfunction_attribute>(HG_FUNC_ATTRIBUTE_DISPATCH_MASK),
                         dispMask.val));
    } else {
      TRACE(NVSHMEM_COLL, "[by_handle] skip set dispatch mask !");
    }
  } else if (sm == 89) {
    ppuDispatchStrategy_105 schedule = {0};
    schedule.strategy.bits.dispMode = nvshmemi_options.DISP_MODE;
    schedule.strategy.bits.jumpDim = nvshmemi_options.JUMP_DIM;
    schedule.strategy.bits.skewEn = nvshmemi_options.SKEW_EN;
    schedule.strategy.bits.tbPerCu = nvshmemi_options.TB_PER_CU;
    schedule.strategy.bits.waitEn = nvshmemi_options.WAIT_EN;
    schedule.strategy.bits.d2dDispPingPongEn = nvshmemi_options.D2D_DISP_PING_PONG_EN;
    schedule.strategy.bits.startCeEn = nvshmemi_options.START_CE_EN;
    schedule.strategy.bits.startCeId = nvshmemi_options.START_CE_ID;
    if (nvshmemi_options.ONE_BATCH_PER_CE_provided || !config)
        schedule.strategy.bits.oneBatchPerCe = nvshmemi_options.ONE_BATCH_PER_CE;
    else
        schedule.strategy.bits.oneBatchPerCe = config->one_batch_per_ce;

    schedule.strategy1.bits.traverseYStep = nvshmemi_options.TRAVERSE_Y_STEP;
    schedule.strategy1.bits.traverseXStep = nvshmemi_options.TRAVERSE_X_STEP;
    schedule.strategy1.bits.preAllocateEn = nvshmemi_options.PRE_ALLOC_EN;
    schedule.strategy1.bits.lastRoundEn = nvshmemi_options.LAST_ROUND_EN;
    schedule.strategy1.bits.lastRoundOnetbPerCe = nvshmemi_options.LAST_ROUND_ONETB_PER_CE;
    schedule.strategy1.bits.lastRoundTbPerCu = nvshmemi_options.LAST_ROUND_TB_PER_CU;

    schedule.strategy2.bits.lastRoundBeginNumber = nvshmemi_options.LAST_ROUND_BEGIN_NUMBER;

    ppukernelControl_105 control = {0};
    control.bits.fbStallStEn = nvshmemi_options.FB_STALL_ST_EN;
    control.bits.fbStallStType = nvshmemi_options.FB_STALL_ST_TYPE;
    control.bits.blockAgeEn = nvshmemi_options.BLOCK_AGE_EN;

    ppuDispatchMask_105 cuMask = {0};
    if (nvshmemi_options.CU_MASK_provided) {
      cuMask.cu_mask = nvshmemi_options.CU_MASK;
    } else if (nvshmemi_options.NDIES == 1) {
      cuMask.cu_mask = CU_DISPATCH_MASK_L;
    } else if (nvshmemi_options.NDIES == 2){
      cuMask.cu_mask = CU_DISPATCH_MASK_H | CU_DISPATCH_MASK_L;
    }

    // adjust based on user's config
    if (config) {
      if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_ADAPTIVE) {
        int max_blocks = __builtin_popcountll(cuMask.cu_mask);
        if(config->num_blocks > max_blocks) set_cu_mask = false;
      } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_NO) {
        set_cu_mask = false;
      } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_MASK_FULL) {
        if (!nvshmemi_options.CU_MASK_provided) cuMask.cu_mask = CU_DISPATCH_MASK_H | CU_DISPATCH_MASK_L;
      } else if (config->dispatch_policy == SAILSHMEM_DISPATCH_STRATEGY_DEFAULT) {
        // TBD
      }
    }

    TRACE(NVSHMEM_COLL, "[by_handle] set dispatch strategy 0x%08x 0x%08x 0x%08x",
                        schedule.strategy.val, schedule.strategy1.val, schedule.strategy2.val);
    HGGC_DRIVER_CHECK(hggcEitInterface::getInstance().wrapHggcFuncSetDispatchStrategyByHandle(
        func, (void*)&schedule, sizeof(schedule)));

    if (control.bits.fbStallStEn == 1) {
      TRACE(NVSHMEM_COLL, "[by_handle] set kernel control 0x%08x", control.val);
      HGGC_DRIVER_CHECK(hggcEitInterface::getInstance().wrapHggcFuncSetKernelControlByHandle(
          func, (void*)&control, sizeof(control)));
    }

    if (set_cu_mask) {
      TRACE(NVSHMEM_COLL, "[by_handle] set cumask 0x%010lx", cuMask.cu_mask);
      HGGC_DRIVER_CHECK(hggcEitInterface::getInstance().wrapHggcFuncSetDispatchCuMaskByHandle(
          func, (void*)&cuMask, sizeof(cuMask)));
    } else {
      TRACE(NVSHMEM_COLL, "[by_handle] skip set dispatch mask !");
    }
  }
  return 0;
}
