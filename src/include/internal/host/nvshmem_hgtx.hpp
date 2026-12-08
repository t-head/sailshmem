/*
 * Copyright (c) 2020-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

/* needed for definition of NULL. */
// IWYU pragma: no_include <hgtx3/hgtxDetail/hgtxImplCore.h>
#include <cstddef>  // for NULL

#ifndef _NVSHMEM_HGTX_HPP_
#define _NVSHMEM_HGTX_HPP_

#ifndef HGTX_DISABLE

extern int nvshmem_hgtx_options;
extern void nvshmem_hgtx_print_options();

typedef enum hgtxOpt {
    INIT_OPT = (1 << 0),
    ALLOC_OPT = (1 << 1),
    LAUNCH_OPT = (1 << 2),
    COLL_OPT = (1 << 3),
    WAIT_OPT = (1 << 4),
    WAIT_ON_STREAM_OPT = (1 << 5),
    TEST_OPT = (1 << 6),
    MEMORDER_OPT = (1 << 7),
    QUIET_ON_STREAM_OPT = (1 << 8),
    ATOMIC_FETCH_OPT = (1 << 9),
    ATOMIC_SET_OPT = (1 << 10),
    RMA_BLOCKING_OPT = (1 << 11),
    RMA_NONBLOCKING_OPT = (1 << 12),
    PROXY_OPT = (1 << 13),

    DEFAULT_OPT = INIT_OPT | ALLOC_OPT | LAUNCH_OPT | COLL_OPT | WAIT_OPT | MEMORDER_OPT |
                  ATOMIC_FETCH_OPT | RMA_BLOCKING_OPT | PROXY_OPT,
    ALL_OPT = DEFAULT_OPT | WAIT_ON_STREAM_OPT | TEST_OPT | QUIET_ON_STREAM_OPT | ATOMIC_SET_OPT |
              RMA_NONBLOCKING_OPT
} hgtxOpt_t;

#include "internal/host/hgtx3.hpp"  // for domain, domain::global

template <class D = hgtx3::domain::global>
class hgtx_cond_range {
   public:
    hgtx_cond_range() = default;
    explicit hgtx_cond_range(hgtx3::event_attributes const& attr) noexcept : generate(true) {
        hgtxDomainRangePushEx(hgtx3::domain::get<D>(), attr.get());
    }

    ~hgtx_cond_range() noexcept {
        if (generate) {
            hgtxDomainRangePop(hgtx3::domain::get<D>());
        }
    }

    hgtx_cond_range(const hgtx_cond_range& other) = delete;
    hgtx_cond_range& operator=(const hgtx_cond_range& other) = delete;
    hgtx_cond_range(hgtx_cond_range&& other) noexcept {
        generate = other.generate;
        other.generate = false;
    }
    hgtx_cond_range& operator=(hgtx_cond_range&& other) noexcept {
        generate = other.generate;
        other.generate = false;

        return *this;
    }

   private:
    bool generate = false;
};  // class nvshmem_range

#define HGTX3_FUNC_RANGE_IN_IF(D, C)                                                     \
    hgtx_cond_range<D> range__{};                                                        \
    if (C) {                                                                             \
        static ::hgtx3::v1::registered_string<D> const hgtx3_func_name__{__func__};      \
        static ::hgtx3::v1::event_attributes const hgtx3_func_attr__{hgtx3_func_name__}; \
        range__ = hgtx_cond_range<D>{hgtx3_func_attr__};                                 \
    }

#define HGTX3_SCOPE_RANGE_IN_IF(D, C, N)                                                     \
    hgtx_cond_range<D> range_##N##__{};                                                      \
    if (C) {                                                                                 \
        static ::hgtx3::v1::registered_string<D> const hgtx3_string_##N##__{#N};             \
        static ::hgtx3::v1::event_attributes const hgtx3_attr_##N##__{hgtx3_string_##N##__}; \
        range_##N##__ = hgtx_cond_range<D>{hgtx3_attr_##N##__};                              \
    }

/* if NVSHMEM_HGTX_DOMAIN is defined before including nvshmem_hgtx.hpp, its
   value is used a domain name instead of the default domain name "sailSHMEM" */
#ifdef NVSHMEM_HGTX_DOMAIN
#define HGTX_TOSTRING(s) _HGTX_TOSTRING(s)  // expands s, if it is a macro
#define _HGTX_TOSTRING(s) #s

#define HGTX_CONCAT(a, b) _HGTX_CONCAT(a, b)  // expands a and b if they are macros
#define _HGTX_CONCAT(a, b) a##b

struct HGTX_CONCAT(nvshmem_domain, NVSHMEM_HGTX_DOMAIN) {
    static constexpr char const* name = HGTX_TOSTRING(NVSHMEM_HGTX_DOMAIN);
};
#define HGTX_SCOPE_IN_GROUP(G, N)                                             \
    HGTX3_SCOPE_RANGE_IN_IF(HGTX_CONCAT(nvshmem_domain, NVSHMEM_HGTX_DOMAIN), \
                            nvshmem_hgtx_options& G##_OPT, N)

#else /* NVSHMEM_HGTX_DOMAIN */

struct nvshmem_domain {
    static constexpr char const* name = "sailSHMEM";
};

// NVSHMEM-specific short versions
#define HGTX_FUNC_RANGE_IN_GROUP(G) \
    HGTX3_FUNC_RANGE_IN_IF(nvshmem_domain, nvshmem_hgtx_options& G##_OPT)

#define HGTX_SCOPE_IN_GROUP(G, N) \
    HGTX3_SCOPE_RANGE_IN_IF(nvshmem_domain, nvshmem_hgtx_options& G##_OPT, N)

#endif /* NVSHMEM_HGTX_DOMAIN */

extern void nvshmem_hgtx_set_thread_name(int pe, const char* suffix = NULL);

#else /* !HGTX_DISABLE */

static inline void nvshmem_hgtx_set_thread_name(int pe, const char* suffix = NULL) {}

#define HGTX_FUNC_RANGE_IN_GROUP(G)
#define HGTX_SCOPE_IN_GROUP(G, N)

#endif /* !HGTX_DISABLE */

extern void nvshmem_hgtx_init(void);

#endif /* _NVSHMEM_HGTX_HPP_ */
