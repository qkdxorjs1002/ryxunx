// SPDX-License-Identifier: APSL-2.0
#pragma once
#include <CoreEntitlements/V2/API.h>

/* The provider owns this interface. Intel XNU registers an opaque pointer.
 * No replacement for the implementation in the Apple kernel extension. */
typedef struct CEKernelAPI CEKernelAPI_t;
