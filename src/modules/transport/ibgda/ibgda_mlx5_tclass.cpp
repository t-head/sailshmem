/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibgda_mlx5_tclass.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

int ibgda_mlx5_parse_global_tclass(FILE *stream, int *traffic_class) {
    static const char prefix[] = "Global tclass=";
    char line[1024];

    if (!stream || !traffic_class) return IBGDA_MLX5_TCLASS_PARSE_INVALID;

    while (fgets(line, sizeof(line), stream)) {
        if (strncmp(line, prefix, sizeof(prefix) - 1) != 0) continue;

        char *value = line + sizeof(prefix) - 1;
        char *end = NULL;
        errno = 0;
        long parsed = strtol(value, &end, 10);

        if (errno != 0 || end == value) return IBGDA_MLX5_TCLASS_PARSE_INVALID;
        while (isspace(static_cast<unsigned char>(*end))) ++end;
        if (*end != '\0' || parsed < 0 || parsed > 255)
            return IBGDA_MLX5_TCLASS_PARSE_INVALID;

        *traffic_class = static_cast<int>(parsed);
        return IBGDA_MLX5_TCLASS_PARSE_FOUND;
    }

    return ferror(stream) ? IBGDA_MLX5_TCLASS_PARSE_IO_ERROR
                          : IBGDA_MLX5_TCLASS_PARSE_NOT_FOUND;
}
