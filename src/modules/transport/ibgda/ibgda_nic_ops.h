/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

/* NIC-specific IBGDA resource and QP operations. */
#ifndef NVSHMEM_IBGDA_NIC_OPS_H
#define NVSHMEM_IBGDA_NIC_OPS_H

#include "ibgda_internal.h"

struct ibgda_nic_ops {
    nic_provider_type_t provider;
    int (*init)(int log_level);
    void (*fini)();
    int (*gpu_mem_alloc)(void **ptr, size_t size);
    int (*create_cq)(nvshmemt_ibgda_state_t *state, struct ibgda_cq **out,
                     struct ibgda_device *device, int cc);
    int (*destroy_cq)(struct ibgda_cq *cq);
    int (*create_cq_shared_objects)(nvshmemt_ibgda_state_t *state, struct ibgda_device *device,
                                    int n_pes, int num_rc_eps_per_pe);
    int (*create_qp_shared_objects)(nvshmemt_ibgda_state_t *state, struct ibgda_device *device,
                                    int n_pes, int num_rc_eps_per_pe);
    int (*create_qp)(nvshmemt_ibgda_state_t *state, struct ibgda_ep **out,
                     struct ibgda_device *device, int portid, uint32_t qp_idx,
                     nvshmemi_ibgda_device_qp_type_t qp_type, bool shared_rq);
    int (*qp_rst2init)(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                       const struct ibgda_device *device, int portid);
    int (*dci_init2rtr)(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                        const struct ibgda_device *device, int portid);
    int (*rc_init2rtr)(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                       const struct ibgda_device *device, int portid,
                       struct ibgda_rc_handle *peer);
    int (*qp_rtr2rts)(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                       const struct ibgda_device *device);
    int (*destroy_ep)(struct ibgda_ep *ep);
    int (*reg_mem_handle)(nvshmemt_ibgda_state_t *state, struct ibgda_device *device,
                          nvshmem_mem_handle_t *handle, void *buf, size_t length,
                          bool local_only, void *alias_va_ptr);
    __be32 (*device_key)(uint32_t key);
    void (*populate_device_qp)(nvshmemi_ibgda_device_qp_t *out,
                               const struct ibgda_device *device, const struct ibgda_ep *ep,
                               int ep_idx);
    bool supports_dci_dct;
    void (*populate_device_cq)(nvshmemi_ibgda_device_cq_t *out,
                               const struct ibgda_cq *cq);
    int (*create_dct_shared_objects)(nvshmemt_ibgda_state_t *state,
                                     struct ibgda_device *device, int portid);
    int (*destroy_dct_shared_objects)(struct ibgda_device *device);
    int (*create_dct)(nvshmemt_ibgda_state_t *state, struct ibgda_ep **out,
                      const struct ibgda_device *device, int portid);
    int (*get_dct_handle)(struct ibgda_dct_handle *out, const struct ibgda_ep *ep,
                          const struct ibgda_device *device);
    int (*check_nic_mapping_memtypes)(nvshmemt_ibgda_state_t *state,
                                      struct ibgda_device *device,
                                      ibgda_nic_mapping_memtype_reqeust_t request);
    int (*check_gpu_mapping_nic_uar)(struct ibgda_device *device);
    nvshmemi_ibgda_device_type_t device_type;
    bool has_write_imm_recv_qps;
    size_t max_reg_mr_length;
    int (*resolve_traffic_class)(nvshmemt_ibgda_state_t *state, struct ibgda_device *device,
                                 int portid, int requested, int *effective,
                                 bool *global_override);
    void (*populate_device_dct)(nvshmemi_ibgda_device_dct_t *out,
                                const struct ibgda_device *device);
    int (*destroy_shared_objects)(nvshmemt_ibgda_state_t *state, struct ibgda_device *device);
    void (*runtime_init)(int log_level, bool disable_data_direct);
    void (*runtime_fini)();
    bool (*runtime_available)();
    bool (*check_device_caps)(struct ibv_context *context);
    int (*check_extended_atomics)(struct ibv_context *context);
    int (*query_atomic_endianness)(uint32_t *size, struct ibv_context *context);
    bool (*supports_qp_ooo)(struct ibv_context *context);
    void (*progress_ring_doorbell)(struct ibgda_ep *ep, uint64_t producer_index);
    int (*get_pci_path)(struct ibgda_device *device, char **path, int log_level);
};

const ibgda_nic_ops *ibgda_get_mlx5_ops();
const ibgda_nic_ops *ibgda_get_troce_ops();
const ibgda_nic_ops *ibgda_get_eic_ops();

/* Helpers shared with the provider implementations. */
extern struct nvshmemt_ibv_function_table ftable;
extern struct nvshmemt_troce_function_table troce_ftable;
extern struct nvshmemi_hggc_fn_table *ibgda_hggc_syms;
extern int ibgda_qp_depth;
extern int ibgda_srq_depth;
extern int ibgda_num_fetch_slots_per_rc;
extern int ibgda_num_fetch_slots_per_dci;
extern ibgda_nic_handler_t ibgda_nic_handler;

int ibgda_gpu_mem_alloc(struct ibgda_mem_object **out, size_t size, size_t alignment,
                        bool host_mapping);
void ibgda_gpu_mem_free(struct ibgda_mem_object *mem);
int ibgda_host_mem_alloc(struct ibgda_mem_object **out, size_t size, size_t alignment,
                         bool gpu_mapping);
void ibgda_host_mem_free(struct ibgda_mem_object *mem);
int ibgda_nic_control_alloc(struct ibgda_mem_object **out, size_t size, size_t alignment);
void ibgda_nic_control_free(struct ibgda_mem_object *mem);
int ibgda_create_cq_mobjects(nvshmemt_ibgda_state_t *state, struct ibgda_cq *cq,
                              struct ibgda_device *device);
int ibgda_destroy_cq_mobjects(struct ibgda_cq *cq);
int ibgda_create_qp_mobjects(struct ibgda_qp_control_structures *ctrl,
                              nvshmemt_ibgda_state_t *state, struct ibgda_device *device,
                              int num_eps);
void ibgda_destroy_qp_mobjects(struct ibgda_qp_control_structures *ctrl);
int ibgda_rc_create_internal_buffer(struct ibgda_ep *ep, nvshmemt_ibgda_state_t *state,
                                    struct ibgda_device *device);
int ibgda_destroy_internal_buffer(struct ibgda_internal_buffer *buf,
                                   nvshmemt_ibgda_state_t *state);
int ibgda_create_internal_buffer(struct ibgda_internal_buffer *buf,
                                 nvshmemt_ibgda_state_t *state,
                                 struct ibgda_device *device, size_t size);
int ibgda_alloc_and_map_qp_uar(struct ibv_context *context, ibgda_nic_handler_t handler,
                               struct ibgda_mem_object **out, bool use_nc_uar = false);
void ibgda_unmap_and_free_qp_uar(struct ibgda_mem_object *mem);
int ibgda_troce_nic_mem_gpu_map(struct ibgda_mem_object **out, void *addr, size_t size);
void ibgda_troce_unmap_and_free_qp_uar(struct ibgda_mem_object *mem);
int ibgda_create_cq(nvshmemt_ibgda_state_t *state, struct ibgda_cq **out,
                    struct ibgda_device *device, int cc = 1);
int ibgda_destroy_cq(struct ibgda_cq *cq);

#endif  // NVSHMEM_IBGDA_NIC_OPS_H
