/* reg_shared.h - shared between the RegisterBuffers2 hook (inside the game) and the arm/read payload.
 * Lives in the unused tail of the game's .bss. The hook rides along with the game's own buffer registration: it lets the
 * game's call run, then registers our extra buffers in the same instant using the game's own attribute pointer. */
#pragma once
#include <stdint.h>

#define REG_MAGIC UINT64_C(0x6765526d46355350)       /* identifies our resident struct ("PS5FmReg") */
#define REG_PLACEHOLDER UINT64_C(0x5a5a4d52425a5a5a) /* movabs immediate in reghook.c, patched to the struct address */
/* The reghook runs at the game's startup RegisterBuffers2, where large direct allocations succeed
 * (m2inj allocs 132 MB of buffers there). It ALSO pre-allocates the module's load region here, early,
 * so the loader never has to allocate it late from a spawned thread (which EAGAINs on 13.00 despite
 * free memory - a late/thread-context failure). 32 MiB covers the ~21 MB module with margin. */
#define MOD_REGION_BYTES UINT64_C(0x2000000)
/* the driver's device-memory pool, mapped early by the reghook: up to 1.25 GiB (LSFG's bring-up needs ~1 GB),
 * capped by what stays free above the game (reghook.c). type 12 = GPU host-visible (the driver's proven type). */
#define MOD_POOL_BYTES UINT64_C(0x50000000)
/* The game's direct-memory map (allocmon, 13.60 native; the same addresses as 13.00): first-fit from 0, type-11
 * blocks up to GAME_LOW_END, then the TileHeap - ONE contiguous WC_GARLIC block of TILEHEAP_ORIG bytes (eboot
 * 0x85443a2, int 0x41 when it fails) - then a GAME_MID_BLOCK block (its call is not in allocmon's log: the gap it
 * fills), then a 13 MiB type-11 block. That ends at 0x34ce00000 of dms 0x355600000: 136 MiB free, too little for
 * the driver pool. So the payload shrinks the TileHeap by TILEHEAP_SHRINK (its peak use measured in the world:
 * 4.2 GiB of 6.1) and the reghook stacks our memory from dms down (reghook.c). Anything of ours inside the game's
 * run pushes one of its later blocks out: black screen after the splash, or SIGBUS in System Init.
 * reg_shared.tileheap_bytes carries the TileHeap size the game will actually ask for. */
#define MOD_SEARCH_START INT64_C(0x200000000) /* fallback: no dms getter */
#define MOD_SEARCH_END INT64_C(0x340000000)
#define GAME_LOW_END INT64_C(0x190e00000)
#define TILEHEAP_ORIG INT64_C(0x185c00000)
#define TILEHEAP_SHRINK INT64_C(0x60000000) /* 1536 MiB */
#define GAME_MID_BLOCK INT64_C(0x35800000)
#define GAME_TOP_BLOCK_BYTES INT64_C(0xd00000)
/* keep this much unused above the game's total: it allocates more after its boot blocks (outside allocmon's log).
 * Runs that left it 130 MiB or less stalled at boot (black screen); 136 (nothing of ours) and 1288 MiB worked. */
#ifndef TOP_MARGIN
#define TOP_MARGIN INT64_C(0x10000000) /* 256 MiB */
#endif
/* type 12 = display/host-visible direct memory: the type that actually allocates on 13.00 after the
 * game's big block (type 0 WB_ONION returns EAGAIN from the same thread and range). The 11.40 driver
 * used type 12 for its device memory too, and PS5SX2 uses it on this console for CPU-heavy memory.
 * Type 11 (the game's own GPU-block type) is NOT CPU-cached: run fg60-run4's loop CPU-copied 33 MB
 * into/out of a type-11 pool in ~94 ms (~350 MB/s; 11.40 type 12: ~3.5 ms), so only 2.2 generated
 * frames/s. Item 36's "type-12 pool crashes the game" has no fault in its klog (only the close-time
 * suspend timeout), and its type-12 1 GiB allocation itself succeeded at the game's big call. */
#ifndef MOD_POOL_TYPE
#define MOD_POOL_TYPE 12
#endif

/* The second allocator's GOT slot and its unresolved (lazy PLT) value, eboot-relative (PPSA38500).
 * Firmware-independent: these are offsets in the game, not in a system library. */
#define REG_VA_GOT2 0xa3eb400u
#define REG_VA_GOT2_LAZY 0x8f68c96u
#define REG_VA_EBOOT_END 0xe7c8000u
/* reg_shared sits at eboot+0xe7c6000 and alloc_shared at +0xe7c7000: only this much is ours. h2[] runs past
 * that page if all 64 entries fill, so the hook stops logging at the last entry that fits. */
#define REG_SHARED_PAGE 0x1000u
/* VR step 3 (the game camera follows the head, VR-DESIGN.md §6): native/one writes, after the world check, a jump at
 * VR_VA_CAM_SITE in the game's camera-to-viewport function (0xa776f0) into a 28-byte stub. The stub runs the replaced
 * instruction and goes on unless VR_VA_CAM_SLOT holds the module's entry (vr.inc vr_cam_entry), which turns the
 * function's stack copy of the camera frame by the head pose. VR_VA_CAM_OK holds VR_CAM_OK_MAGIC once all of it is in:
 * the module arms the slot only then. The stub is the code area's fourth piece (native/one/cave.inc): its usual place
 * VR_CAM_STUB_PREF, past VI-Patch's Prone (0x8f6be60..0x8f6bf07) and No clothing (0x8f6bf10..0x8f6bf68), before its
 * FOV (0x8f6bfa8). The slot and marker are in the free .bss between the published upscaler inputs (mvview.inc
 * MV_PUB_ADDR 0xe7c5500, 0xd8 bytes) and reg_shared (0xe7c6000). */
#define VR_VA_CAM_SITE 0xa784ccu   /* mov rax, [rbx+0x258] (7 bytes): the stack frame is complete, none of it used yet */
#define VR_CAM_SITE_LEN 7u
#define VR_CAM_STUB_PREF 0x8f6bf70u
#define VR_CAM_STUB_LEN 86u /* the camera stub (28 bytes), the aim stub (VR_AIM_STUB_OFF), the look stub (VR_LOOK_STUB_OFF) */
#define VR_VA_CAM_SLOT 0xe7c5ff0u
#define VR_VA_CAM_OK 0xe7c5ff8u
#define VR_CAM_OK_MAGIC UINT64_C(0x314b4f4d41435256) /* "VRCAMOK1" */
_Static_assert(0xe7c5500u + 0xd8u <= VR_VA_CAM_SLOT && VR_VA_CAM_OK + 8u <= 0xe7c6000u,
               "the camera hook's slot and marker are not between the published inputs and reg_shared");
/* VR step 3b (aim follows the head): the camera system publishes its frame (GAME 0xd826970: rows right, forward, up,
 * position; aiming, the weapon, the crosshair and the camera-to-viewport function read it) at VR_VA_AIM_SITE, a call of
 * its matrix setter VR_AIM_SETTER (rdi = 0xd826970, rsi = its stack matrix). native/one points that call at the aim
 * stub, after the camera stub in the same piece of the code area:
 *   A+0   push rax                       50                    the setter's stack alignment
 *   A+1   call setter                    e8 rel32
 *   A+6   pop rcx                        59
 *   A+7   cmp qword [rip -> slot], 0     48 83 3d rel32 00
 *   A+15  je A+23                        74 06
 *   A+17  jmp qword [rip -> slot]        ff 25 rel32           the module's vr_aim_hook (returns to the publisher)
 *   A+23  ret                            c3
 * The registers after the call are the setter's to change, so the module's hook is a plain function. VR_VA_AIM_OK
 * holds VR_AIM_OK_MAGIC once the site is in. */
#define VR_VA_AIM_SITE 0x4726d54u /* call 0xa77140 (e8 e7 03 35 fc) */
#define VR_AIM_SITE_LEN 5u
#define VR_AIM_SETTER 0xa77140u
#define VR_AIM_STUB_OFF 28u
#define VR_VA_AIM_SLOT 0xe7c5fd8u
#define VR_VA_AIM_OK 0xe7c5fe0u
#define VR_AIM_OK_MAGIC UINT64_C(0x314b4f4d49415256) /* "VRAIMOK1" */
_Static_assert(0xe7c5500u + 0xd8u <= VR_VA_AIM_SLOT && VR_VA_AIM_OK + 8u <= VR_VA_CAM_SLOT,
               "the aim hook's slot and marker are not between the published inputs and the camera slot");
/* VR step 3c (the game itself turns with the head): camLookAroundHelper::Update (0x4b96dc0) finishes the frame's look
 * delta at VR_VA_LOOK_SITE ([rbx]: x = heading, y = pitch, radians, + = left / up; rbx = the helper; xmm0-2 dead after;
 * soldsawn/ps5-gta6-rawaim hooks the same place). Everything after - the camera, aiming, the weapon - integrates it.
 * native/one jumps from the site to the look stub, after the aim stub:
 *   L+0   the 13 replaced bytes          c5 f8 10 43 30 / c5 f8 59 03 / c5 f8 11 03
 *   L+13  cmp qword [rip -> slot], 0     48 83 3d rel32 00
 *   L+21  je L+29                        74 06
 *   L+23  jmp qword [rip -> slot]        ff 25 rel32           the module's vr_look_entry (returns to site + 13)
 *   L+29  jmp site+13                    e9 rel32
 * and the site: jmp L, then 8 nops. VR_VA_LOOK_OK holds VR_LOOK_OK_MAGIC once it is in. */
#define VR_VA_LOOK_SITE 0x4b97483u
#define VR_LOOK_SITE_LEN 13u
#define VR_LOOK_STUB_OFF 52u
#define VR_VA_LOOK_SLOT 0xe7c5fc8u
#define VR_VA_LOOK_OK 0xe7c5fd0u
#define VR_LOOK_OK_MAGIC UINT64_C(0x314b4f4b4f4f4c56) /* "VLOOKOK1" */
_Static_assert(0xe7c5500u + 0xd8u <= VR_VA_LOOK_SLOT && VR_VA_LOOK_OK + 8u <= VR_VA_AIM_SLOT,
               "the look hook's slot and marker are not between the published inputs and the aim slot");
/* hook2's fixed offset in the reghook blob (reghook.ld places it, build.sh checks it, m2inj arms cave + this).
 * 0xC80, not the original 0xC00: reg_entry grew past 0xC00 with clang 21 (3082 bytes); hook2 (677) still ends
 * before native/one's world-wait stub at cave + 0xF80. */
#define REG_HOOK2_OFF 0xC80u

struct reg_shared {
    uint64_t magic;
    uint64_t orig_register; /* original GOT value for sceVideoOutRegisterBuffers2 */
    uint64_t fn_alloc;      /* sceKernelAllocateDirectMemory (the scan-out buffers) */
    uint64_t fn_map;        /* sceKernelMapDirectMemory */
    uint64_t fn_mmap;       /* mmap - for the module region (CPU/flexible memory, NOT display memory:
                             * a 32 MB type-12 direct alloc here black-screens the 13.00 compositor) */
    uint64_t want_expand;   /* 1 = allocate + append our buffers when the game next registers */
    uint64_t nbuf;          /* how many buffers to append (<= 6) */
    uint64_t buf_bytes;     /* bytes per buffer */
    uint64_t mirror_rec;    /* 1 = our appended record copies the game's buffer-0 record (meta/r0/r1),
                             * only .data swapped to ours (13.00 diag: meta=0 may blank video) */
    uint64_t want_mod_region; /* 1 = pre-allocate the module region in the hook (default); 0 = skip it
                               * (control: 13.00 add0 black-screens with it, so isolate the alloc) */
    uint64_t mod_mem_type;    /* direct-memory type for the module region (0 = mmap/CPU instead).
                               * The driver needs GPU-window DIRECT memory (handoff fix #1: mmap fails /
                               * the driver can't run from it). type 12 is the DISPLAY type and
                               * black-screens 13.00; try a non-display type (e.g. 0 = WB_ONION). */
    /* written by the hook */
    uint64_t seen_calls;    /* how many times the game called RegisterBuffers2 since arming */
    uint64_t last[5];       /* handle, setIndex, startIndex, count, attr of the most recent game call */
    uint64_t alloc_done;
    int64_t alloc_rc[6];
    int64_t map_rc[6];
    uint64_t buf_phys[6];
    uint64_t buf_virt[6];
    int64_t game_rc;        /* rc of the combined registration (or the fallback original) */
    uint64_t expanded;      /* 1 = the combined game+ours registration succeeded */
    int64_t expand_rc;      /* rc of the combined call */
    uint64_t our_start;     /* the buffer index our buffers got (game's count) */
    uint64_t final_count;   /* total buffers registered in the combined call */
    uint64_t fallback;      /* 1 = combined call failed, fell back to the game's original call */
    uint64_t game_bufs[2];  /* the game's own buffer .data addresses of its LATEST registration (read live) */
    uint64_t raw_rec[12];   /* the first 96 bytes of the game's buffer-record array, as the hook saw it,
                             * so we can read 13.00's actual record stride/layout (11.40 was 0x20 = 4 u64) */
    /* the module's load region, pre-allocated early by the hook (MOD_REGION_BYTES). 0 = not allocated. */
    uint64_t mod_region;        /* virt address the module loads at (ldbase) */
    uint64_t mod_region_bytes;  /* its size (MOD_REGION_BYTES) */
    int64_t mod_alloc_rc;       /* sceKernelAllocateDirectMemory rc for it */
    int64_t mod_map_rc;         /* sceKernelMapDirectMemory rc for it */
    /* the driver's device-memory pool, mapped early (type 12, GPU host-visible) */
    uint64_t pool_base;
    uint64_t pool_bytes;
    int64_t pool_alloc_rc;
    int64_t pool_map_rc;
    /* 13.00 top-placement: the game's direct-memory size at registration, the availability probe,
     * and where the pool actually landed. Appended so every earlier offset stays put. */
    uint64_t fn_dms;        /* resolved sceKernelGetDirectMemorySize (0 = unavailable) */
    uint64_t fn_avail;      /* resolved sceKernelAvailableDirectMemorySize (0 = unavailable) */
    int64_t dms;            /* the value the hook measured in the game process */
    int64_t avail_rc;       /* rc of the availability probe over [0, dms) */
    uint64_t avail_size;    /* largest free run the probe reported */
    int64_t avail_phys;     /* its physical address */
    uint64_t pool_phys;     /* physical address of the pool */
    uint64_t top_use;       /* bytes we placed at the top (region + pool) */
    /* second allocator (the 6.2 GiB call's import; 0x800299610 on 13.00 only - a system-library address,
     * different on every firmware, so it is never hardcoded: fn_alloc2 = 0 means "read the GOT slot live at
     * registration, and skip hook2 if it is still unresolved"). Patched into its GOT slot at
     * registration and hooked on the game's MAIN thread, where sceKernelAvailableDirectMemorySize
     * actually works (the flip thread returns ENOMEM even with 7 GiB free). Every call and the free
     * space after it is logged here. */
    uint64_t fn_alloc2;
    uint64_t fn_mprotect;
    uint64_t got2;
    uint64_t hook2_addr;
    uint64_t h2_installed;
    uint64_t h2_seq;
    uint64_t h2_n;
    uint64_t h2_total;      /* sum of sizes seen by hook2 (to trigger after the type-11 total) */
    uint64_t late_done;     /* hook2 has attempted the post-big-block allocation */
    /* The game may register its display buffers more than once (11.60; HDR on 13.00): a later registration
     * of the same handle/set/start gets ours appended again, otherwise the frame loop's indices 2..5 vanish
     * (flips fail 0x8029000a). expand_count counts the combined calls; expand_rc holds the latest rc,
     * expand_first_rc the first. */
    uint64_t expand_count;  /* combined (game + ours) registrations made */
    int64_t expand_first_rc; /* rc of the first one (expand_rc holds the latest) */
    /* Identity of the registration our buffers were first appended to; a different set is left alone. */
    uint64_t first_handle;
    uint64_t first_set;
    uint64_t first_start;
    /* The attribute struct copied at CALL time (the game's pointer is stale later); attr0 = first call,
     * attr1 = latest. The pixel-format word tells SDR from HDR. */
    uint64_t attr0[8];
    uint64_t attr1[8];
    uint64_t first_attr_seen;
    /* direct-memory types of our appended display buffers and of the driver pool (m2inj: BUF_MEM_TYPE,
     * MOD_POOL_TYPE), and the TileHeap size the game will ask for (TILEHEAP_ORIG, less TILEHEAP_SHRINK once
     * applied). Before h2[]: the struct's tail runs past REG_SHARED_PAGE into alloc_shared, which the loader
     * overwrites later. */
    uint64_t buf_mem_type;
    uint64_t pool_mem_type;
    int64_t tileheap_bytes;
    struct h2_ent {
        uint64_t size, start, end, phys;
        int32_t type;
        int32_t rc;
        int64_t avail_rc;
        uint64_t avail_size;
        int64_t avail_phys;
    } h2[64];
};
