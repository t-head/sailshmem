/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#ifndef IBGDA_MLX5_TCLASS_H
#define IBGDA_MLX5_TCLASS_H

#include <stdio.h>

enum ibgda_mlx5_tclass_parse_result {
    IBGDA_MLX5_TCLASS_PARSE_IO_ERROR = -2,
    IBGDA_MLX5_TCLASS_PARSE_INVALID = -1,
    IBGDA_MLX5_TCLASS_PARSE_NOT_FOUND = 0,
    IBGDA_MLX5_TCLASS_PARSE_FOUND = 1,
};

int ibgda_mlx5_parse_global_tclass(FILE *stream, int *traffic_class);

#endif
