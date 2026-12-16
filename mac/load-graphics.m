// SPDX-License-Identifier: GPL-2.0-or-later
// Load the local, uninstalled bundle and its drivers, without opening a GPU.
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    @autoreleasepool {
        NSString *path = [NSString stringWithUTF8String:argv[1]];
        NSArray<NSArray<NSString *> *> *exports = @[
            @[@"libxnu_m2v.dylib", @"xm2v_device_open_direct"],
            @[@"libvulkan.1.dylib", @"vkGetInstanceProcAddr"],
            @[@"libvulkan_virtio.dylib", @"vk_icdGetInstanceProcAddr"]
        ];
        for (NSArray<NSString *> *pair in exports) {
            NSString *frameworks = [path stringByAppendingPathComponent:@"Contents/Frameworks"];
            NSString *lib = [frameworks stringByAppendingPathComponent:pair[0]];
            void *handle = dlopen(lib.fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
            if (!handle || !dlsym(handle, pair[1].UTF8String)) {
                fprintf(stderr, "error: %s: %s\n", pair[0].UTF8String, dlerror());
                return 1;
            }
            printf("Loaded %s and resolved %s\n", pair[0].UTF8String, pair[1].UTF8String);
        }
        NSBundle *bundle = [NSBundle bundleWithPath:path];
        NSError *err = nil;
        if (!bundle || ![bundle loadAndReturnError:&err] || !bundle.principalClass) {
            fprintf(stderr, "error: plugin load failed: %s\n",
                    err ? err.localizedDescription.UTF8String : "missing principal class");
            return 1;
        }
        printf("Loaded %s (no FKI or GPU execution)\n", NSStringFromClass(bundle.principalClass).UTF8String);
    }
    return 0;
}
