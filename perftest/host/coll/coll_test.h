/*
 * Copyright (c) 2019-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef COLL_TEST_H
#define COLL_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <cstring>
#include <assert.h>
#include <unistd.h>
#include "utils.h"
#include <hggc_runtime.h>
#include <hggc.h>
#include <sys/time.h>
#include <algorithm>

#define MAX_SKIP 16
#define MAX_ITERS 128
#define BARRIER_MAX_ITERS 1000
#define FCOLLECT_MAX_ITERS 1024
#define BARRIER_MAX_SKIP 10

extern int coll_max_iters;

#define call_shmem_broadcast(TYPENAME, TYPE, team, d_dest, d_source, num_elems, root) \
    do {                                                                              \
        nvshmem_##TYPENAME##_broadcast(team, d_dest, d_source, num_elems, root);      \
    } while (0)

#define call_shmem_fcollect(TYPENAME, TYPE, team, d_dest, d_source, num_elems, root) \
    do {                                                                             \
        nvshmem_##TYPENAME##_fcollect(team, d_dest, d_source, num_elems);            \
    } while (0)

#define call_shmem_alltoall(TYPENAME, TYPE, team, d_dest, d_source, num_elems, root) \
    do {                                                                             \
        nvshmem_##TYPENAME##_alltoall(team, d_dest, d_source, num_elems);            \
    } while (0)

#define call_shmem_broadcast_on_stream(TYPENAME, TYPE, team, d_dest, d_source, num_elems, root, \
                                       stream)                                                  \
    do {                                                                                        \
        nvshmemx_##TYPENAME##_broadcast_on_stream(team, d_dest, d_source, num_elems, root,      \
                                                  stream);                                      \
    } while (0)

#define call_shmem_fcollect_on_stream(TYPENAME, TYPE, team, d_dest, d_source, num_elems, root, \
                                      stream)                                                  \
    do {                                                                                       \
        nvshmemx_##TYPENAME##_fcollect_on_stream(team, d_dest, d_source, num_elems, stream);   \
    } while (0)

#define call_shmem_alltoall_on_stream(TYPENAME, TYPE, team, d_dest, d_source, num_elems, root, \
                                      stream)                                                  \
    do {                                                                                       \
        nvshmemx_##TYPENAME##_alltoall_on_stream(team, d_dest, d_source, num_elems, stream);   \
    } while (0)

#define RUN_COLL_ON_STREAM(coll, COLL, TYPENAME, TYPE, d_source, h_source, d_dest, h_dest, npes, \
                           root, stream, size_array, latency_array)                              \
    do {                                                                                         \
        if (use_graph) {                                                                         \
            RUN_COLL_ON_STREAM_GRAPH(coll, COLL, TYPENAME, TYPE, d_source, h_source, d_dest,     \
                                     h_dest, npes, root, stream, size_array, latency_array);     \
        } else {                                                                                 \
            RUN_COLL_ON_STREAM_STREAM(coll, COLL, TYPENAME, TYPE, d_source, h_source, d_dest,    \
                                      h_dest, npes, root, stream, size_array, latency_array);    \
        }                                                                                        \
    } while (0)

/* */
#define RUN_COLL_ON_STREAM_STREAM(coll, COLL, TYPENAME, TYPE, d_source, h_source, d_dest, h_dest, \
                                  npes, root, stream, size_array, latency_array)                  \
    do {                                                                                          \
        int array_index = 0;                                                                      \
        size_t min_elems, max_elems;                                                              \
        if (strcmp(#coll, "broadcast") == 0) {                                                    \
            min_elems = max(static_cast<size_t>(1), min_size / sizeof(TYPE));                     \
            max_elems = max(static_cast<size_t>(1), max_size / sizeof(TYPE));                     \
        } else {                                                                                  \
            min_elems = max(static_cast<size_t>(1), min_size / (npes * sizeof(TYPE)));            \
            max_elems = max(static_cast<size_t>(1), max_size / (npes * sizeof(TYPE)));            \
        }                                                                                         \
        for (size_t num_elems = min_elems; num_elems <= max_elems; num_elems *= step_factor) {    \
            float latency = 0;                                                                    \
            hggcEvent_t t_start, t_stop;                                                          \
            HGGC_CHECK(hggcEventCreate(&t_start));                                                \
            HGGC_CHECK(hggcEventCreate(&t_stop));                                                 \
            int latency_iters = 0;                                                                \
            auto lat_idx_array = latency_array[array_index];                                      \
            nvshmemx_barrier_all_on_stream(stream);                                               \
            for (int iter = 0; iter < warmup_iters; iter++) {                                     \
                call_shmem_##coll##_on_stream(TYPENAME, TYPE, NVSHMEM_TEAM_WORLD, d_dest,         \
                                              d_source, num_elems, root, stream);                 \
            }                                                                                     \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                            \
            nvshmemx_barrier_all_on_stream(stream);                                               \
            for (int iter = 0; iter < iters; iter++) {                                            \
                HGGC_CHECK(hggcEventRecord(t_start, stream));                                     \
                call_shmem_##coll##_on_stream(TYPENAME, TYPE, NVSHMEM_TEAM_WORLD, d_dest,         \
                                              d_source, num_elems, root, stream);                 \
                HGGC_CHECK(hggcEventRecord(t_stop, stream));                                      \
                HGGC_CHECK(hggcStreamSynchronize(stream));                                        \
                HGGC_CHECK(hggcEventElapsedTime(&latency, t_start, t_stop));                      \
                lat_idx_array[latency_iters] = latency * 1e+3;                                    \
                latency_iters++;                                                                  \
            }                                                                                     \
            HGGC_CHECK(hggcEventDestroy(t_start));                                                \
            HGGC_CHECK(hggcEventDestroy(t_stop));                                                 \
            const char *op_name = #coll;                                                          \
            size_array[array_index] =                                                             \
                calculate_collective_size(op_name, num_elems, sizeof(TYPE), npes);                \
            array_index++;                                                                        \
        }                                                                                         \
    } while (0)

#define RUN_COLL_ON_STREAM_GRAPH(coll, COLL, TYPENAME, TYPE, d_source, h_source, d_dest, h_dest, \
                                 npes, root, stream, size_array, latency_array)                  \
    do {                                                                                         \
        int array_index = 0;                                                                     \
        hggcEvent_t t_start, t_stop;                                                             \
        HGGC_CHECK(hggcEventCreate(&t_start));                                                   \
        HGGC_CHECK(hggcEventCreate(&t_stop));                                                    \
        size_t min_elems, max_elems;                                                             \
        if (strcmp(#coll, "broadcast") == 0) {                                                   \
            min_elems = max(static_cast<size_t>(1), min_size / sizeof(TYPE));                    \
            max_elems = max(static_cast<size_t>(1), max_size / sizeof(TYPE));                    \
        } else {                                                                                 \
            min_elems = max(static_cast<size_t>(1), min_size / (npes * sizeof(TYPE)));           \
            max_elems = max(static_cast<size_t>(1), max_size / (npes * sizeof(TYPE)));           \
        }                                                                                        \
        for (size_t num_elems = min_elems; num_elems <= max_elems; num_elems *= step_factor) {   \
            float ms = 0.0f;                                                                     \
            auto lat_idx_array = latency_array[array_index];                                     \
            /* Run coll once as a warmup */                                                      \
            call_shmem_##coll##_on_stream(TYPENAME, TYPE, NVSHMEM_TEAM_WORLD, d_dest, d_source,  \
                                          num_elems, root, stream);                              \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
            /* Start graph capture */                                                            \
            hggcGraph_t graph;                                                                   \
            hggcGraphExec_t graph_instance;                                                      \
            HGGC_CHECK(hggcStreamBeginCapture(stream, hggcStreamCaptureModeGlobal));             \
            for (int iter = 0; iter < warmup_iters + iters; iter++) {                            \
                call_shmem_##coll##_on_stream(TYPENAME, TYPE, NVSHMEM_TEAM_WORLD, d_dest,        \
                                              d_source, num_elems, root, stream);                \
            }                                                                                    \
            HGGC_CHECK(hggcStreamEndCapture(stream, &graph));                                    \
            HGGC_CHECK(hggcGraphInstantiate(&graph_instance, graph, NULL, NULL, 0));             \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
                                                                                                 \
            /* Warmup launch with no timing */                                                   \
            HGGC_CHECK(hggcGraphLaunch(graph_instance, stream));                                 \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
                                                                                                 \
            /* Real launch with timing */                                                        \
            HGGC_CHECK(hggcEventRecord(t_start, stream));                                        \
            HGGC_CHECK(hggcGraphLaunch(graph_instance, stream));                                 \
            HGGC_CHECK(hggcEventRecord(t_stop, stream));                                         \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
            HGGC_CHECK(hggcEventElapsedTime(&ms, t_start, t_stop));                              \
            /* Cleanup */                                                                        \
            HGGC_CHECK(hggcGraphExecDestroy(graph_instance));                                    \
            HGGC_CHECK(hggcGraphDestroy(graph));                                                 \
            /* Divide by niters*/                                                                \
            ms /= (iters + warmup_iters);                                                        \
            lat_idx_array[0] = ms * 1e+3;                                                        \
            const char *op_name = #coll;                                                         \
            size_array[array_index] =                                                            \
                calculate_collective_size(op_name, num_elems, sizeof(TYPE), npes);               \
            array_index++;                                                                       \
        }                                                                                        \
    } while (0)

#define RUN_RDXN(coll, TYPENAME, TYPE, OP, team, d_source, d_dest, size_array, latency_array, \
                 stream)                                                                      \
    do {                                                                                      \
        if (use_graph) {                                                                      \
            RUN_RDXN_GRAPH(coll, TYPENAME, TYPE, OP, team, d_source, d_dest, size_array,      \
                           latency_array, stream);                                            \
        } else {                                                                              \
            RUN_RDXN_STREAM(coll, TYPENAME, TYPE, OP, team, d_source, d_dest, size_array,     \
                            latency_array, stream);                                           \
        }                                                                                     \
    } while (0)

#define RUN_RDXN_GRAPH(coll, TYPENAME, TYPE, OP, team, d_source, d_dest, size_array,             \
                       latency_array, stream)                                                    \
    do {                                                                                         \
        hggcEvent_t start_event, stop_event;                                                     \
        HGGC_CHECK(hggcEventCreate(&start_event));                                               \
        HGGC_CHECK(hggcEventCreate(&stop_event));                                                \
        float ms = 0.0f;                                                                         \
        if (strcmp(#coll, "reduce") == 0) {                                                      \
            min_elems = max(static_cast<size_t>(1), min_size / sizeof(TYPE));                    \
            max_elems = max(static_cast<size_t>(1), max_size / sizeof(TYPE));                    \
        } else {                                                                                 \
            min_elems = max(static_cast<size_t>(1), min_size / (npes * sizeof(TYPE)));           \
            max_elems = max(static_cast<size_t>(1), max_size / (npes * sizeof(TYPE)));           \
        }                                                                                        \
        int idx = 0;                                                                             \
        for (size_t num_elems = min_elems; num_elems <= max_elems; num_elems *= step_factor) {   \
            /* Run collective once as a warmup, per HGGC team's recommendation. Without this,    \
             * sizes above 256K do not work. */                                                  \
            nvshmemx_##TYPENAME##_##OP##_##coll##_on_stream(                                     \
                team, (TYPE *)d_dest, (const TYPE *)d_source, num_elems, stream);                \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
            hggcGraph_t graph;                                                                   \
            hggcGraphExec_t graph_instance;                                                      \
            HGGC_CHECK(hggcStreamBeginCapture(stream, hggcStreamCaptureModeGlobal));             \
            for (int iter = 0; iter < iters + warmup_iters; iter++) {                            \
                nvshmemx_##TYPENAME##_##OP##_##coll##_on_stream(                                 \
                    team, (TYPE *)d_dest, (const TYPE *)d_source, num_elems, stream);            \
            }                                                                                    \
            HGGC_CHECK(hggcStreamEndCapture(stream, &graph));                                    \
            HGGC_CHECK(hggcGraphInstantiate(&graph_instance, graph, NULL, NULL, 0));             \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
            /* Warmup Launch - no timing */                                                      \
            HGGC_CHECK(hggcGraphLaunch(graph_instance, stream));                                 \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            /* Real launch. Start timer */                                                       \
            HGGC_CHECK(hggcEventRecord(start_event, stream));                                    \
            HGGC_CHECK(hggcGraphLaunch(graph_instance, stream));                                 \
            HGGC_CHECK(hggcEventRecord(stop_event, stream));                                     \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            HGGC_CHECK(hggcStreamSynchronize(stream));                                           \
            HGGC_CHECK(hggcEventElapsedTime(&ms, start_event, stop_event));                      \
            /* Cleanup */                                                                        \
            HGGC_CHECK(hggcGraphExecDestroy(graph_instance));                                    \
            HGGC_CHECK(hggcGraphDestroy(graph));                                                 \
            /* Divide by niters*/                                                                \
            ms /= (iters + warmup_iters);                                                        \
            latency_array[idx][0] = ms * 1e+3;                                                   \
            const char *op_name = #coll;                                                         \
            size_array[idx] = calculate_collective_size(op_name, num_elems, sizeof(TYPE), npes); \
            idx++;                                                                               \
        }                                                                                        \
        HGGC_CHECK(hggcEventDestroy(start_event));                                               \
        HGGC_CHECK(hggcEventDestroy(stop_event));                                                \
    } while (0)

#define RUN_RDXN_STREAM(coll, TYPENAME, TYPE, OP, team, d_source, d_dest, size_array,            \
                        latency_array, stream)                                                   \
    do {                                                                                         \
        hggcEvent_t start_event, stop_event;                                                     \
        HGGC_CHECK(hggcEventCreate(&start_event));                                               \
        HGGC_CHECK(hggcEventCreate(&stop_event));                                                \
        float ms = 0.0f;                                                                         \
        if (strcmp(#coll, "reduce") == 0) {                                                      \
            min_elems = max(static_cast<size_t>(1), min_size / sizeof(TYPE));                    \
            max_elems = max(static_cast<size_t>(1), max_size / sizeof(TYPE));                    \
        } else {                                                                                 \
            min_elems = max(static_cast<size_t>(1), min_size / (npes * sizeof(TYPE)));           \
            max_elems = max(static_cast<size_t>(1), max_size / (npes * sizeof(TYPE)));           \
        }                                                                                        \
        int idx = 0;                                                                             \
        for (size_t num_elems = min_elems; num_elems <= max_elems; num_elems *= step_factor) {   \
            nvshmemx_barrier_all_on_stream(stream);                                              \
            for (int iter = 0; iter < iters + warmup_iters; iter++) {                            \
                if (iter >= warmup_iters) HGGC_CHECK(hggcEventRecord(start_event, stream));      \
                nvshmemx_##TYPENAME##_##OP##_##coll##_on_stream(                                 \
                    team, (TYPE *)d_dest, (const TYPE *)d_source, num_elems, stream);            \
                if (iter >= warmup_iters) {                                                      \
                    HGGC_CHECK(hggcEventRecord(stop_event, stream));                             \
                    HGGC_CHECK(hggcStreamSynchronize(stream));                                   \
                    HGGC_CHECK(hggcEventElapsedTime(&ms, start_event, stop_event));              \
                    latency_array[idx][iter - warmup_iters] = ms * 1e+3;                         \
                }                                                                                \
            }                                                                                    \
            const char *op_name = #coll;                                                         \
            size_array[idx] = calculate_collective_size(op_name, num_elems, sizeof(TYPE), npes); \
            idx++;                                                                               \
        }                                                                                        \
        HGGC_CHECK(hggcEventDestroy(start_event));                                               \
        HGGC_CHECK(hggcEventDestroy(stop_event));                                                \
    } while (0)

#define RUN_RDXN_BITWISE_DATATYPE(coll, TYPENAME, TYPE, team, d_source, d_dest, num_elems, stream, \
                                  size_array, latency_array)                                       \
    switch (reduce_op.type) {                                                                      \
        case NVSHMEM_SUM:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, sum, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_MIN:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, min, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_MAX:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, max, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_PROD:                                                                         \
            RUN_RDXN(coll, TYPENAME, TYPE, prod, team, d_source, d_dest, size_array,               \
                     latency_array, stream);                                                       \
            break;                                                                                 \
        case NVSHMEM_AND:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, and, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_OR:                                                                           \
            RUN_RDXN(coll, TYPENAME, TYPE, or, team, d_source, d_dest, size_array, latency_array,  \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_XOR:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, xor, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        default:                                                                                   \
            printf("Invalid reduction operation\n");                                               \
            break;                                                                                 \
    }

#define RUN_RDXN_DATATYPE(coll, TYPENAME, TYPE, team, d_source, d_dest, num_elems, stream,         \
                          size_array, latency_array)                                               \
    switch (reduce_op.type) {                                                                      \
        case NVSHMEM_SUM:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, sum, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_MIN:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, min, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_MAX:                                                                          \
            RUN_RDXN(coll, TYPENAME, TYPE, max, team, d_source, d_dest, size_array, latency_array, \
                     stream);                                                                      \
            break;                                                                                 \
        case NVSHMEM_PROD:                                                                         \
            RUN_RDXN(coll, TYPENAME, TYPE, prod, team, d_source, d_dest, size_array,               \
                     latency_array, stream);                                                       \
            break;                                                                                 \
        default:                                                                                   \
            printf("Invalid reduction operation\n");                                               \
            break;                                                                                 \
    }
#endif /*COLL_TEST_H*/
