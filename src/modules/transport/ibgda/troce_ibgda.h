/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#ifndef TROCE_GDA_H_
#define TROCE_GDA_H_

/* Must be included outside of the extern "C" block below: verbs.h pulls in
   <limits> when compiled as C++, and C++ standard headers must not be given
   C linkage. verbs.h already declares its own symbols as extern "C". */
#include <infiniband/verbs.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TROCE_SIZE_OF_DATA_SEG 16
#define TROCE_RC_OVERHEAD 192
#define TROCE_SEND_WQE_PAD 12
#define TROCE_SEND_WQE_BB 64
#define TROCE_SEND_WQE_BB_FACTOR 4
#define TROCE_SQ_MIN_WQEBB 32UL
#define TROCE_QPC_PAGE_OFFSET_QUANTA 64
#define TROCE_SQ_ALIGN 1024UL
#define TROCE_SQ_UAR_SIZE 8

#define TROCE_RECV_WQE_BB 16
#define TROCE_MIN_RQ_SIZE 64UL
#define TROCE_RQ_ALIGN 4096UL

enum troce_queue_alloc_type {
        TROCE_ALLOC_DRIVER = 0,   /* normal mode */
        TROCE_ALLOC_GPU = 1,      /* gpu mode */
};

struct troce_qp_context {
troce_queue_alloc_type alloc_type;   /* input, decide queue type */
void *sq_addr;/* input, sq ring buffer address */
size_t sq_len;/* input, sq ring buffer length */

void *rq_addr;/* input, rq ring buffer address */
size_t rq_len;/* input, rq ring buffer length */

/* input, GPU VRAM address for the RQ doorbell record.  Leaving it NULL makes
 * the provider allocate the record itself.  The field must be present even
 * when unused: omitting it shifts sq_tail_reg/rq_tail_reg by one slot and
 * makes the provider write past the end of this struct. */
void *recv_db_addr;

void *sq_tail_reg;/* output, the tail reg of sq */
void *rq_tail_reg;/* output, the tail reg of rq */
};

struct troce_cq_context {
        int alloc_type;    /* input, decide queue type */
        void *addr;        /* input, cq ring buffer address */
        size_t len;        /* input, cq ring buffer length */
        void *cq_tail_reg; /* output, the tail reg of cq */
        uint32_t cqn;      /* output, return cqn */
        uint32_t flags;    /* input, use IBV_CREATE_CQ_ATTR_IGNORE_OVERRUN */
};

enum trocedv_qp_attr_mask {
    TROCEDV_QP_ATTR_TC = 1U << 0,
};

struct trocedv_qp_attr {
    uint32_t attr_mask;
    uint32_t actual_mask;
    uint8_t tc;
};

/*
 * troce function table - loaded at runtime via dlopen when a SNIC NIC is detected.
 * This avoids a compile-time link dependency on libtroce.
 */
struct nvshmemt_troce_function_table {
    struct ibv_qp *(*troce_create_qp_with_context)(struct ibv_pd *pd,
                                                   struct ibv_qp_init_attr *attr,
                                                   struct troce_qp_context *qp_context);
    int (*troce_destroy_qp_with_context)(struct ibv_qp *ibqp,
                                         struct troce_qp_context *qp_context);
    struct ibv_cq *(*troce_create_cq_with_context)(struct ibv_context *context, int cqe,
                                                   struct ibv_comp_channel *channel,
                                                   int comp_vector,
                                                   struct troce_cq_context *cq_context);
    int (*troce_destroy_cq_with_context)(struct ibv_cq *cq,
                                         struct troce_cq_context *cq_context);
    int (*trocedv_query_qp_attr)(struct ibv_qp *qp, struct trocedv_qp_attr *qp_attr);
};

int nvshmemt_troce_ftable_init(void **troce_handle,
                               struct nvshmemt_troce_function_table *ftable, int log_level);
void nvshmemt_troce_ftable_fini(void **troce_handle);

#ifdef __cplusplus
}
#endif

#endif