// SPDX-License-Identifier: APSL-2.0
#pragma once
#if !defined(__x86_64__) || CODE_SIGNING_MONITOR || PMAP_CS
#error "This interface requires an Intel target using opaque entitlement contexts"
#endif
#include <CoreEntitlements/CoreEntitlements.h>

/* XNU 12377 exports pointers in its Intel code-signing interfaces.
 * Do not assign storage, guess the ABI, or implement any policy here.
 * Any operation that needs a concrete layout must fail to compile. */
typedef struct CEContext CEContext_t;
