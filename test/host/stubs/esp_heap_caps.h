/* SPDX-License-Identifier: MIT */
/* Host stub: just enough of the ESP-IDF header for test_mains_holdover.c. */
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define heap_caps_calloc(n, size, caps) calloc(n, size)
