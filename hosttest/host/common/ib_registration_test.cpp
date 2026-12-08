/* Host tests for the actual common/MLX registration bodies. GPU allocation
 * queries, exported FDs and RDMA calls are mocked; no NIC or GPU is required. */
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <unistd.h>
using HGdeviceptr = uintptr_t;
using nvshmem_mem_handle_t = nvshmemt_ib_common_mem_handle;
constexpr int NVSHMEM_MEM_HANDLE_SIZE = 128;
constexpr int hggcSuccess = 0, hggcMemoryTypeDevice = 2;
constexpr int HG_MEM_RANGE_HANDLE_TYPE_DMA_BUF_FD = 1;
constexpr int HG_MEM_RANGE_FLAG_DMA_BUF_MAPPING_TYPE_PCIE = 2;
constexpr int MLX5DV_REG_DMABUF_ACCESS_DATA_DIRECT = 1;
constexpr int NVSHMEMX_ERROR_INVALID_VALUE = 2, NVSHMEMX_ERROR_INTERNAL = 3;
constexpr int NVSHMEMX_ERROR_OUT_OF_MEMORY = 4, NVSHMEMX_ERROR_NOT_SUPPORTED = 5;
struct hggcPointerAttributes { int type; };
struct nvshmemi_hggc_fn_table { bool hgMemGetHandleForAddressRange = true; };
static int pointer_kind, export_flags, access_seen, mlx_flags, closes, deregistrations;
static int verbs_calls, mlx_calls, ordinary_calls, alias_calls, export_calls;
static bool fail_dmabuf, fail_ordinary, fail_export;
static size_t length_seen;
static uint64_t iova_seen;
static void *addr_seen;
static ibv_mr mr;
static int hggcPointerGetAttributes(hggcPointerAttributes *attr, void *) {
    attr->type = pointer_kind;
    return pointer_kind == -1 ? 1 : 0;
}
static void hggcGetLastError() {}
static int hgMemGetHandleForAddressRange(int *fd, HGdeviceptr, size_t, int, int flags) {
    ++export_calls; export_flags = flags; *fd = 41; return fail_export ? 17 : 0;
}
static int test_close(int fd) { assert(fd == 41); ++closes; return 0; }
static ibv_mr *reg_dmabuf(ibv_pd *, uint64_t offset, size_t length, uint64_t iova, int fd, int access) {
    assert(offset == 0 && fd == 41);
    ++verbs_calls; length_seen = length; iova_seen = iova; access_seen = access;
    return fail_dmabuf ? nullptr : &mr;
}
static ibv_mr *reg_mlx(ibv_pd *pd, uint64_t off, size_t len, uint64_t iova, int fd, int access, int flags) {
    ++mlx_calls; mlx_flags = flags;
    auto *result = reg_dmabuf(pd, off, len, iova, fd, access); --verbs_calls; return result;
}
static ibv_mr *reg_mr(ibv_pd *, void *addr, size_t length, int access) {
    ++ordinary_calls; addr_seen = addr; length_seen = length; access_seen = access;
    return fail_ordinary ? nullptr : &mr;
}
static ibv_mr *reg_alias(ibv_pd *pd, void *addr, size_t length, uint64_t iova, int access) {
    ++alias_calls; iova_seen = iova; auto *result = reg_mr(pd, addr, length, access);
    --ordinary_calls; return result;
}
static int dereg_mr(ibv_mr *value) { assert(value == &mr); ++deregistrations; return 0; }
#define HGPFN(table, fn) ((table)->fn)
#define HGCHECKGOTO(table, expr, status, label) do { status = (expr); if (status) goto label; } while (0)
#define INFO(...) ((void)0)
#define NVSHMEMI_NULL_ERROR_JMP(ptr, status, code, label, ...) do { if (!(ptr)) { status = code; goto label; } } while (0)
#define NVSHMEMT_ERRNO_NULL_ERROR_JMP NVSHMEMI_NULL_ERROR_JMP
#define NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, code, label, ...) do { if (status) { status = code; goto label; } } while (0)
int nvshmemt_ib_common_reg_mem_handle_ex(nvshmemt_ibv_function_table *, ibv_pd *, nvshmem_mem_handle_t *, void *, size_t, bool, bool, nvshmemi_hggc_fn_table *, int, bool, void *, int, const nvshmemt_ib_dmabuf_registration * = nullptr);
int nvshmemt_mlx5_reg_mem_handle_ex(nvshmemt_ibv_function_table *, nvshmemt_mlx5dv_function_table *, ibv_pd *, nvshmem_mem_handle_t *, void *, size_t, bool, bool, nvshmemi_hggc_fn_table *, int, bool, bool, void *, int);
int nvshmemt_ib_common_release_mem_handle(nvshmemt_ibv_function_table *, nvshmem_mem_handle_t *, int);
int main() {
    nvshmemt_ibv_function_table verbs = {};
    verbs.reg_dmabuf_mr = reg_dmabuf; verbs.reg_mr = reg_mr;
    verbs.reg_mr_iova = reg_alias; verbs.dereg_mr = dereg_mr;
    nvshmemt_mlx5dv_function_table mlx = {}; mlx.mlx5dv_internal_reg_dmabuf_mr = reg_mlx;
    nvshmemi_hggc_fn_table gpu;
    const uintptr_t page = sysconf(_SC_PAGESIZE);
    void *buf = reinterpret_cast<void *>(page * 4 + 7);
    void *alias = reinterpret_cast<void *>(page * 9);
    const int base_access = IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ;
    mr.lkey = 123; mr.rkey = 456;
    for (int kind : {-1, 0, hggcMemoryTypeDevice}) {
        for (bool use_alias : {false, true}) {
            for (bool fail_dma : {false, true}) {
                for (bool direct : {false, true}) {
#ifndef NVSHMEM_USE_MLX5DV
                    if (direct) continue;
#endif
                    pointer_kind = kind; fail_dmabuf = fail_dma;
                    export_calls = verbs_calls = mlx_calls = closes = ordinary_calls = alias_calls = deregistrations = 0;
                    nvshmem_mem_handle_t handle = {};
                    assert(nvshmemt_mlx5_reg_mem_handle_ex(&verbs, &mlx, nullptr, &handle, buf, page, true, true, &gpu, 0, true, direct, use_alias ? alias : nullptr, base_access) == 0);
                    const bool dma = kind == hggcMemoryTypeDevice;
                    const bool fallback = !dma || fail_dma;
                    assert(export_calls == int(dma));
                    assert(mlx_calls == int(dma && direct));
                    assert(verbs_calls == int(dma && !direct));
                    assert(ordinary_calls == int(fallback && !use_alias));
                    assert(alias_calls == int(fallback && use_alias));
                    assert(closes == int(dma && fail_dma));
                    assert(access_seen == (base_access | IBV_ACCESS_RELAXED_ORDERING));
                    assert(!(access_seen & IBV_ACCESS_REMOTE_ATOMIC));
                    if (dma) {
                        assert(export_flags == (direct ? HG_MEM_RANGE_FLAG_DMA_BUF_MAPPING_TYPE_PCIE : 0));
                        if (direct) assert(mlx_flags == MLX5DV_REG_DMABUF_ACCESS_DATA_DIRECT);
                    }
                    assert(length_seen == (fallback ? page : page * 2));
                    if (fallback) assert(addr_seen == (use_alias ? alias : buf));
                    if (fallback && use_alias) assert(iova_seen == uintptr_t(buf));
                    if (!fallback) assert(iova_seen == page * 4);
                    assert(handle.fd == (fallback ? 0 : 41));
                    assert(handle.mr == &mr && handle.buf == buf && handle.local_only);
                    assert(handle.lkey == 123 && handle.rkey == 456);
                    assert(nvshmemt_ib_common_release_mem_handle(&verbs, &handle, 0) == 0);
                    assert(deregistrations == 1 && closes == int(dma));
                }
            }
        }
    }
    nvshmem_mem_handle_t handle = {};
#ifdef NVSHMEM_USE_MLX5DV
    // Data Direct metadata must not affect ordinary host registration.
    pointer_kind = 0;
    assert(nvshmemt_mlx5_reg_mem_handle_ex(&verbs, nullptr, nullptr, &handle, buf, page, false, true, &gpu, 0, false, true, nullptr, base_access) == 0);
    pointer_kind = hggcMemoryTypeDevice;
    export_calls = 0;
    assert(nvshmemt_mlx5_reg_mem_handle_ex(&verbs, nullptr, nullptr, &handle, buf, page, false, true, &gpu, 0, false, true, nullptr, base_access) == NVSHMEMX_ERROR_INVALID_VALUE);
    assert(export_calls == 0);
#endif
    pointer_kind = hggcMemoryTypeDevice; fail_dmabuf = false; fail_export = true;
    assert(nvshmemt_ib_common_reg_mem_handle_ex(&verbs, nullptr, &handle, buf, page, false, true, &gpu, 0, false, nullptr, base_access) == 17);
    fail_export = false; pointer_kind = 0; verbs.reg_mr_iova = nullptr;
    assert(nvshmemt_ib_common_reg_mem_handle_ex(&verbs, nullptr, &handle, buf, page, false, false, &gpu, 0, false, alias, base_access) == NVSHMEMX_ERROR_NOT_SUPPORTED);
    fail_ordinary = true;
    assert(nvshmemt_ib_common_reg_mem_handle_ex(&verbs, nullptr, &handle, buf, page, false, false, &gpu, 0, false, nullptr, base_access) == NVSHMEMX_ERROR_OUT_OF_MEMORY);
    puts("PASS: common/MLX registration, access rights, alignment, Data Direct, alias fallback and FD lifetime");
}
#define close test_close
