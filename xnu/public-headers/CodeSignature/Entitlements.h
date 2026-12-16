// SPDX-License-Identifier: APSL-2.0
#pragma once
/* Public Apple entitlement keys, as used by kern_exec.c and necp_client.c.
 * https://developer.apple.com/documentation/bundleresources/entitlements
 * The keys are inputs to XNU's normal entitlement checks. */
#define kCSWebBrowserHostEntitlement       "com.apple.developer.web-browser-engine.host"
#define kCSWebBrowserGPUEntitlement        "com.apple.developer.web-browser-engine.rendering"
#define kCSWebBrowserNetworkEntitlement    "com.apple.developer.web-browser-engine.networking"
#define kCSWebBrowserWebContentEntitlement "com.apple.developer.web-browser-engine.webcontent"
