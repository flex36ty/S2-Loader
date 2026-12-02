// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool zbic_decompress(const uint8_t *source, size_t size, uint8_t *output, size_t output_size);
