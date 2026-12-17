/* SPDX-License-Identifier: APSL-2.0 */
/* Runs only in the measured, diskless Linux VM test. All entry addresses
 * come from the linked kernel at build time, never from the mailbox. */
#include <pexpert/i386/boot.h>
#include "rx_video.h"

#define RX_FN(name, signature) ((signature)RX_XNU_##name)
#define RX_VM_MIN 0xffffff8000000000ULL
#define RX_ARGS (RX_PLATFORM + RX_PLATFORM_TEXT + RX_PLATFORM_CONST + 4096)
_Static_assert(sizeof(boot_args) == 4096, "Tahoe boot arguments");
_Static_assert(RX_XNU_TREE_ALIAS > RX_VM_MIN + RX_XNU_BYTES, "tree alias");
#if RX_HAS_MEMORY
#include "memory.inc"
#endif

static int linked_platform(struct rx_boot_record *r, int first)
{
    boot_args *ba = (boot_args *)RX_ARGS;
    void (*init)(int, void *) = RX_FN(PE_init_platform, void (*)(int, void *));
    const char *(*args)(void) = RX_FN(PE_boot_args, const char *(*)(void));
    int (*parse)(const char *, void *, int) =
        RX_FN(PE_parse_boot_argn, int (*)(const char *, void *, int));
    int (*console)(struct PE_Video *) =
        RX_FN(PE_current_console, int (*)(struct PE_Video *));
    struct PE_Video video;
    const char key[] = "ryxunx_cpus=";
    if (!r->expected_cpus || r->expected_cpus > 99 || r->portrait > 1)
        return 20;
    if (first) {
        ba->Revision = kBootArgsRevision;
        ba->Version = kBootArgsVersion;
        ba->efiMode = 64;
#if RX_HAS_MEMORY
        ba->PhysicalMemorySize = RX_RAM_BYTES;
        ba->MemoryMap = RX_EFI_MAP_PA;
        ba->MemoryMapSize = ba->MemoryMapDescriptorSize = sizeof(EfiMemoryRange);
        ba->MemoryMapDescriptorVersion = 1;
#endif
        ba->deviceTreeP = RX_XNU_TREE_ALIAS - RX_VM_MIN + RX_BOOT_SLOT +
                          offsetof(struct rx_boot_record, tree);
        ba->deviceTreeLength = r->length;
        ba->Video.v_display = GRAPHICS_MODE;
        ba->Video.v_baseAddr = RX_VIDEO_PA;
        ba->Video.v_width = r->portrait ? 1600 : 2560;
        ba->Video.v_height = r->portrait ? 2560 : 1600;
        ba->Video.v_rowBytes = ba->Video.v_width * 4;
        ba->Video.v_depth = 32;
        ba->Video.v_rotate = r->portrait;
        unsigned int i = 0;
        for (; i < sizeof(key)-1; i++) ba->CommandLine[i] = key[i];
        if (r->expected_cpus >= 10) ba->CommandLine[i++] = '0' + r->expected_cpus/10;
        ba->CommandLine[i++] = '0' + r->expected_cpus%10;
        ba->CommandLine[i] = 0;
        init(0, ba);
#if RX_HAS_THREADS
        if (RX_FN(rx_fki_stack_init,int (*)(void))()) return 104;
#endif
    }
#if RX_HAS_MEMORY
    int memory_status = linked_memory(r, ba, first);
    if (memory_status) return memory_status;
#endif
    if (args() != ba->CommandLine || ba->deviceTreeLength != r->length)
        return 21;
    r->parsed_cpus = 0;
    if (!parse("ryxunx_cpus", &r->parsed_cpus, sizeof(r->parsed_cpus)) ||
        r->parsed_cpus != r->expected_cpus)
        return 22;
    if (console(&video) || video.v_rotate != r->portrait ||
        video.v_rowBytes != ba->Video.v_rowBytes || video.v_depth != 32 ||
        video.v_width != 2560 || video.v_height != 1600 ||
        video.v_baseAddr != RX_VIDEO_PA || video.v_display != GRAPHICS_MODE)
        return 23;
    r->video_width = video.v_width;
    r->video_height = video.v_height;
    r->darwin = *(const volatile unsigned int *)RX_XNU_version_major;
    return r->darwin == 25 ? 0 : 24;
}
#define SecureDTLookupEntry RX_FN(SecureDTLookupEntry, __typeof__(&SecureDTLookupEntry))
#define SecureDTGetProperty RX_FN(SecureDTGetProperty, __typeof__(&SecureDTGetProperty))

#if RX_HAS_MACHINE
#include "../ryxunx_hosted.h"

static int linked_machine(struct rx_boot_record *r)
{
    struct rx_xnu_machine state = {
        .version = RX_MACHINE_VERSION, .size = sizeof(state),
        .tsc_hz = r->observed_tsc, .reference_hz = r->frequency,
    };
    typedef int (*machine_fn)(struct rx_xnu_machine *);
    if (!r->amd || r->family != 0x1a || !r->observed_tsc || !r->frequency)
        return 30;
    int status = RX_FN(rx_fki_cpu_init,machine_fn)(&state);
    if (status) return 30-status;
    if (state.family != r->family || state.apic != r->apic ||
        state.threads != r->addressable_threads || state.cores != r->addressable_cores)
        return 39;
    status = RX_FN(rx_fki_clock_init,machine_fn)(&state);
    if (status) return 40-status;
    r->cpu_signature = state.signature;
    r->cpu_subtype = state.subtype;
    r->cache_line = state.cache_line;
    r->xsave_mask = state.mask_offset;
    r->core_slots = state.core_slots;
    r->thread_slots = state.thread_slots;
    r->darwin_ns = state.elapsed_ns;
    r->darwin_tsc = state.elapsed_tsc;
#if RX_HAS_LOCAL
    /* GS must identify an actual cpu_data_t in this kernel's array.
     * Ask XNU to register it, then read back via its cpu_number(). */
    typedef int (*bind_t)(unsigned int,unsigned int,uintptr_t);
    typedef int (*number_t)(void);
    uintptr_t base;
    __asm__ volatile("rdgsbase %0" : "=r"(base) :: "memory");
    uintptr_t offset = base - RX_XNU_scdatas;
    if (offset >= RX_XNU_CPU_COUNT * RX_XNU_CPU_STRIDE ||
        offset % RX_XNU_CPU_STRIDE) return 100;
    unsigned int index = offset / RX_XNU_CPU_STRIDE;
    if (index >= r->expected_cpus || RX_FN(rx_fki_bind_cpu,bind_t)(index,r->apic,base))
        return 101;
    int logical = RX_FN(cpu_number,number_t)();
    if (logical < 0 || (unsigned)logical != index) return 102;
    r->logical_cpu = (unsigned)logical;
#endif
    return 0;
}
#endif
