/* vrcap.inc - the VR stereo replay capture (native/tools/replay/README.md "VR stereo"; 2026-12-08, AI-assisted).
 * Included by vr.inc before vr_record_pair.
 *
 * The switch VRCAP_FLAG (a file or a folder; `replay.py capture` makes and removes it) takes the next VRCAP_N
 * consecutive blocks' real-frame eye pairs, each with everything its eye pass (vrstereo.comp) read: the 4K frame, the
 * VR generator's dilated depth and steadied depth at the live render size, B's snapshot (the game's motion + depth:
 * the pass-1 input, and the motion the replay's flicker score compensates), and the push constants (the pair's, and
 * the generator's pass 1 as fg_run sends them) - plus the last block's eye texture as the console drew it, to check
 * the replay against. One dispatch of vrcap.comp right after the pair copies them bit for bit into host-visible
 * buffers, allocated at the arm for the live render size (at PSSR 45 % on a Pro, 1728x972: 3 x 66.8 MB + 86 MB at
 * eye scale 1.40, ~286 MB) and freed after the save, once the last recorded block has run on the GPU. The writer thread (mvview.inc mv_writer) saves VIVR_DIR ps5-vrcap-<i>.bin,
 * ps5-vrcap-eye.bin and ps5-vrcap-index.txt and logs "vrcap: saved" in ps5-vr.txt.
 * Off (no switch): one cached switch look per worker poll (0.5 s) and one atomic load per real pair.
 *
 * The CPU never writes the capture buffers (2026-12-08, console): they are allocated late, after VR's eye buffer has
 * taken the driver's pool, so they come from the kernel - and the worker's first CPU store into them, the header word
 * this file used to clear before each dispatch, died with SIGSEGV inside vr_record_pair (both attempts on a Pro: exit
 * 0x8b = 128 + 11, the backtrace through the signal trampoline into worker_frame's call of vr_record_pair(-1); the
 * GPU then stalled on the dead worker's copy flag, which looked like a GPU hang). The dispatch writes the header's seq
 * and the check compares it with the block's (seqs only grow, so a word left from before never matches); the arm
 * logs each buffer's mapping and protection (sceKernelQueryMemoryProtection), and no capture starts on memory the
 * CPU cannot read or the GPU cannot write.
 * Bisecting: words in the switch file limit the copy - frame, depth, snap, eye (any of them; none = all), or
 * nodispatch (arm and record with no copy at all, nothing saved): `replay.py capture <name> --parts <words>`.
 *
 * Generated pairs (2026-12-10; the switch VRCAP_GEN_FLAG, read at the arm; off by default): ONE block instead of
 * VRCAP_N - its generated pairs (the first two: vr_record_pair's gen 0 and 1) into slots 0 and 1, its real pair into
 * slot 2 - so the three pairs the headset showed in a row can be replayed and looked at. A generated pair's slot holds
 * what its eye pass read: the generator's output image where the real pair's has the 4K frame, the generator's level 0
 * at the pair's time (g_fg_lvl[gen][0]: motion, depth, valid) where it has the dilated depth, the steadied depth; no
 * snapshot (those words are left as allocated). vrcap.comp is unchanged: only the sets' bindings differ. Every pair's
 * eye texture is copied, so two more eye buffers (2 x g_vr_eye_bytes: 2 x 86 MB at eye scale 1.40, ~458 MB armed in
 * all) are allocated at the arm, only with the switch; when they cannot be had the capture goes on without the
 * generated pairs' eye textures. The block's three copy dispatches run in one block (about 3 x the plain capture's
 * last block). A block without a generated pair is not taken (the 30 s limit ends the wait).
 *
 * The start history (2026-12-13; the switch file's word "hist", on with "all"): a replay starts from nothing, so it
 * could not show what the headset showed where the history fill's calm hold had built up over many frames. Before the
 * history fill's pass of the block that starts the capture (loop_label_inline.inc calls vrcap_hist just before
 * vrhist_record), one more dispatch of vrcap.comp copies what that block's passes read from the blocks before it: the
 * history fill's history (both halves' live rows, rw x 2rh RG32UI) and its 16 state words, the depth steadying's
 * history that PASS 1 just read (g_fg_stab[cur ^ 1], rw x rh RG32F: PASS 1 writes the other one), and land's outer
 * fill colours (the last pair's) - into one more host-visible buffer, saved as ps5-vrcap-hist.bin (the index's first
 * line says "hist <parts>"). At PSSR 45 % on a Pro (1728x972) 40.3 MB: a plain capture 326.6 MB instead of 286.2. The
 * history fill's part only while its pass runs and does not start again this block (else the replay's start from
 * nothing is the console's); the steadying's only while the eye pairs read it. A block that may start the capture is
 * copied (vrcap_record's slot choice), at most VRCAP_HIST_COPIES times an arm; vrcap_check keeps the copy only when
 * its seq is the first captured block's, and the set is saved without it otherwise. Ordering: every dispatch ends with
 * a CS partial flush in the driver (ps5vk_compute.c ps5vk_dispatch), so the copy has read everything before the
 * history pass, or the next block's PASS 1, writes it. */
#include <errno.h>
#include "vrcap_spv.h"
#define VRCAP_FLAG VIVR_DIR "ps5-fg-vr-capture"
#define VRCAP_GEN_FLAG VIVR_DIR "ps5-fg-vrcap-gen" /* generated pairs too: one block, its pairs (the header) */
#define VRCAP_N 3u
#define VRCAP_GENS 2u /* generated pairs taken with VRCAP_GEN_FLAG: slots 0 and 1, the real pair's is VRCAP_N - 1 */
#define VRCAP_TRIES 8u
#define VRCAP_HDR 64u   /* header words before the frame (vrcap.comp) */
#define VRCAP_OUTER 256u /* the start history's outer fill words (vr.inc VR_OUTER_WORDS) */
#define VRCAP_HIST_COPIES 8u /* start history copies an arm at most (blocks that may start the capture) */
#define VRCAP_GRID 4096u /* vrcap.comp's grid width in threads */
enum
{
    VRCAP_OFF = 0,
    VRCAP_ARMED = 1,
    VRCAP_RECORDED = 2,
    VRCAP_SAVING = 3
};
static volatile int g_vrcap_state = VRCAP_OFF;
static bool g_vrcap_seen = false; /* the switch at the last poll: a capture per appearance */
static VkPipeline g_vrcap_pipe = VK_NULL_HANDLE;
static VkPipelineLayout g_vrcap_layout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_vrcap_dsl = VK_NULL_HANDLE;
static VkDescriptorPool g_vrcap_pool = VK_NULL_HANDLE;
static VkDevice g_vrcap_dev = VK_NULL_HANDLE;
static VmaAllocator g_vrcap_vma = VK_NULL_HANDLE;
struct vrcap_push /* vrcap.comp's push constants */
{
    uint32_t seq, rw, rh, snap_base, land_last, eye_base, eye_n, parts;
};
enum /* vrcap.comp pc.parts */
{
    VRCAP_FRAME = 1,
    VRCAP_DEPTH = 2,
    VRCAP_SNAP = 4,
    VRCAP_EYE = 8,
    VRCAP_COPY = 15, /* what a pair's dispatch copies */
    VRCAP_HIST = 16, /* the switch file's "hist": the start history (its own dispatch, vrcap_hist) */
    VRCAP_ALL = 31
};
enum /* vrcap.comp pc.parts in the start history's dispatch (its header word 3, the index's "hist") */
{
    VRCAP_HIST_MODE = 16,
    VRCAP_HIST_FILL = 32, /* the history fill's history and state words */
    VRCAP_HIST_STAB = 64  /* the depth steadying's history */
};
struct vrcap_slot
{
    VkBuffer buf;
    VmaAllocation alloc;
    uint32_t *map;
    VkDescriptorSet set[3]; /* by the block's frame ring image (g_fg_block_count % 3) */
    uint64_t seq;
    uint32_t ring, phase0, phase1;
    bool classic;
    int gen; /* VRCAP_GEN_FLAG: the generated pair's index (set[target & 1]); -1 the real pair */
    vr_stereo_push pc; /* the pair's, as vr_record_pair dispatched it (pc.phase: see phase0 / phase1) */
    fg_push_c prep;    /* the generator's pass 1 this block, as fg_run sent it (classic) */
};
static vrcap_slot g_vrcap[VRCAP_N] = {};
static VkBuffer g_vrcap_eye = VK_NULL_HANDLE;
static VmaAllocation g_vrcap_eye_alloc = VK_NULL_HANDLE;
static uint32_t *g_vrcap_eye_map = nullptr;
static uint32_t g_vrcap_n = 0, g_vrcap_rw = 0, g_vrcap_rh = 0, g_vrcap_tries = 0;
static size_t g_vrcap_bytes = 0;
static uint64_t g_vrcap_armed_tsc = 0;
static uint32_t g_vrcap_parts = VRCAP_ALL; /* the switch file's words (vrcap_mode) */
static bool g_vrcap_nodispatch = false;
static bool g_vrcap_gen = false; /* VRCAP_GEN_FLAG at the arm: one block's generated pairs and its real pair */
static uint32_t g_vrcap_have = 0;  /* with it: the slots recorded for the block being taken (bit i = slot i) */
static VkBuffer g_vrcap_geye[VRCAP_GENS] = {}; /* the generated pairs' eye textures (only with VRCAP_GEN_FLAG) */
static VmaAllocation g_vrcap_geye_alloc[VRCAP_GENS] = {};
static uint32_t *g_vrcap_geye_map[VRCAP_GENS] = {};
static uint64_t g_vrcap_last = ~0ull; /* the last block whose chain uses the buffers (~0: none since the arm) */
/* the start history (the header): its buffer, the two sets (by the steadying image PASS 1 read, g_fg_stab[k]), what
 * the first vrcap_hist call of the arm bound, and the last copy (only the last one stays in the buffer) */
static VkBuffer g_vrcap_hbuf = VK_NULL_HANDLE;
static VmaAllocation g_vrcap_halloc = VK_NULL_HANDLE;
static uint32_t *g_vrcap_hmap = nullptr;
static size_t g_vrcap_hbytes = 0;
static VkDescriptorSet g_vrcap_hset[2] = {};
static bool g_vrcap_hset_ok = false;
static VkImageView g_vrcap_hview = VK_NULL_HANDLE; /* the history fill's image the sets hold (null: the stand-in) */
static VkImageView g_vrcap_stand = VK_NULL_HANDLE; /* binding 9 where there is no history fill image: 8x8, never read */
static uint32_t g_vrcap_hcopies = 0, g_vrcap_hparts = 0, g_vrcap_hflags = 0;
static uint64_t g_vrcap_hseq = ~0ull;
static bool g_vrcap_hist_ok = false; /* vrcap_check: the buffer holds the first captured block's start */
static bool marker_reached(uint64_t seq); /* loop_label_inline.inc: block seq's chain has run on the GPU */

static void vrcap_init(VkDevice device, VmaAllocator allocator) /* vr_stereo_init: what the arm will need */
{
    g_vrcap_dev = device;
    g_vrcap_vma = allocator;
}

/* the direct memory's largest free run (2 MiB aligned) in MiB, -1 when it cannot be asked. The argument order is
 * m2r/dmsprobe.c's (size, then where), as the loader's "largest free run" line reads it */
extern "C" int64_t sceKernelGetDirectMemorySize(void);
extern "C" int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, uint64_t alignment, uint64_t *size,
                                                  int64_t *phys) __attribute__((weak));
static long long vrcap_dmem_free_mib(void)
{
    uint64_t size = 0;
    int64_t phys = -1;
    if (!sceKernelAvailableDirectMemorySize ||
        sceKernelAvailableDirectMemorySize(0, sceKernelGetDirectMemorySize(), 0x200000, &size, &phys) != 0)
        return -1;
    return (long long)(size >> 20);
}

static void vrcap_free(void)
{
    /* saves slowing down capture after capture (console 2026-12-12): the addresses and the direct memory left show
     * whether the buffers really go, and whether the pool shrinks or fragments from one capture to the next */
    const bool held = g_vrcap[0].buf || g_vrcap_eye;
    const void *const was[7] = {g_vrcap[0].map, g_vrcap[1].map, g_vrcap[2].map, g_vrcap_eye_map, g_vrcap_geye_map[0],
                                g_vrcap_geye_map[1], g_vrcap_hmap};
    static_assert(VRCAP_N == 3u && VRCAP_GENS == 2u, "the free line names 3 buffers and 2 generated eye buffers");
    for (uint32_t i = 0; i < VRCAP_N; i++)
    {
        if (g_vrcap[i].buf)
            vmaDestroyBuffer(g_vrcap_vma, g_vrcap[i].buf, g_vrcap[i].alloc);
        g_vrcap[i] = {};
    }
    if (g_vrcap_eye)
        vmaDestroyBuffer(g_vrcap_vma, g_vrcap_eye, g_vrcap_eye_alloc);
    g_vrcap_eye = VK_NULL_HANDLE;
    g_vrcap_eye_alloc = VK_NULL_HANDLE;
    g_vrcap_eye_map = nullptr;
    for (uint32_t g = 0; g < VRCAP_GENS; g++)
    {
        if (g_vrcap_geye[g])
            vmaDestroyBuffer(g_vrcap_vma, g_vrcap_geye[g], g_vrcap_geye_alloc[g]);
        g_vrcap_geye[g] = VK_NULL_HANDLE;
        g_vrcap_geye_alloc[g] = VK_NULL_HANDLE;
        g_vrcap_geye_map[g] = nullptr;
    }
    if (g_vrcap_hbuf)
        vmaDestroyBuffer(g_vrcap_vma, g_vrcap_hbuf, g_vrcap_halloc);
    g_vrcap_hbuf = VK_NULL_HANDLE;
    g_vrcap_halloc = VK_NULL_HANDLE;
    g_vrcap_hmap = nullptr;
    g_vrcap_hset[0] = g_vrcap_hset[1] = VK_NULL_HANDLE;
    g_vrcap_hset_ok = false;
    if (g_vrcap_pool)
        vkResetDescriptorPool(g_vrcap_dev, g_vrcap_pool, 0);
    if (held)
        flog(VR_LOG, "vrcap: freed buffers %p %p %p, eye buffer %p, generated eye buffers %p %p, start history %p; the "
                     "direct memory's largest free run now %lld MiB\n", was[0], was[1], was[2], was[3], was[4], was[5],
             was[6], vrcap_dmem_free_mib());
}

/* the pipeline (once) and the descriptor pool; the compiler's blocks from our arena, as vr_stereo_init's */
static bool vrcap_pipeline(void)
{
    if (g_vrcap_pipe)
        return true;
    /* binding 9's stand-in (the format vrcap.comp declares), kept for the session once made: 64 texels */
    if (!g_vrcap_stand && !(g_vrcap_stand = fg_image(g_vrcap_dev, g_vrcap_vma, 8, 8, VK_FORMAT_R32G32_UINT)))
        return false;
    const VkDescriptorType CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    /* 9 - 11: the start history's sources (vrcap.comp): every set binds them, the pairs' sets the stand-ins */
    const VkDescriptorType types[12] = {CS, ST, ST, SB, SB, SB, SB, SB, SB, ST, SB, ST};
    VkDescriptorSetLayoutBinding b[12] = {};
    FG_LAYOUT_FITS(b);
    for (uint32_t i = 0; i < 12; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 12;
    lci.pBindings = b;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(vrcap_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_vrcap_dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_vrcap_spv_words * 4u;
    uint32_t *sized = nullptr; /* the ring's stride (mvfg.inc fg_spv_sized), as the generator's */
    smi.pCode = fg_spv_sized(g_vrcap_spv, g_vrcap_spv_words, g_fg_cap_w, g_fg_cap_h, &sized);
    VkShaderModule module = VK_NULL_HANDLE;
    const uint32_t sets = VRCAP_N * 3u + 2u; /* the pairs' (3 a slot) and the start history's two */
    VkDescriptorPoolSize ps[3] = {{CS, sets}, {ST, sets * 4u}, {SB, sets * 7u}};
    VkDescriptorPoolCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dci.maxSets = sets;
    dci.poolSizeCount = 3;
    dci.pPoolSizes = ps;
    lsfg_heap_scope(1);
    bool ok = vkCreateDescriptorSetLayout(g_vrcap_dev, &lci, nullptr, &g_vrcap_dsl) == VK_SUCCESS &&
              vkCreatePipelineLayout(g_vrcap_dev, &pci, nullptr, &g_vrcap_layout) == VK_SUCCESS &&
              smi.pCode && vkCreateShaderModule(g_vrcap_dev, &smi, nullptr, &module) == VK_SUCCESS &&
              vkCreateDescriptorPool(g_vrcap_dev, &dci, nullptr, &g_vrcap_pool) == VK_SUCCESS;
    if (ok)
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = g_vrcap_layout;
        ok = vkCreateComputePipelines(g_vrcap_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &g_vrcap_pipe) == VK_SUCCESS;
    }
    free(sized);
    if (module)
        vkDestroyShaderModule(g_vrcap_dev, module, nullptr); /* the pipeline keeps what it needs */
    if (!ok)
    { /* what was made, so the next arm starts over */
        if (g_vrcap_pipe)
            vkDestroyPipeline(g_vrcap_dev, g_vrcap_pipe, nullptr);
        if (g_vrcap_pool)
            vkDestroyDescriptorPool(g_vrcap_dev, g_vrcap_pool, nullptr);
        if (g_vrcap_layout)
            vkDestroyPipelineLayout(g_vrcap_dev, g_vrcap_layout, nullptr);
        if (g_vrcap_dsl)
            vkDestroyDescriptorSetLayout(g_vrcap_dev, g_vrcap_dsl, nullptr);
        g_vrcap_pipe = VK_NULL_HANDLE;
        g_vrcap_pool = VK_NULL_HANDLE;
        g_vrcap_layout = VK_NULL_HANDLE;
        g_vrcap_dsl = VK_NULL_HANDLE;
    }
    lsfg_heap_scope(-1);
    return ok;
}

/* a host-visible buffer the GPU writes (its CPU lines cleaned by vrcap_arm once vrcap_probe passed it, as
 * mvcalib.inc's) */
static uint32_t *vrcap_buffer(size_t bytes, VkBuffer *buf, VmaAllocation *alloc)
{
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    aci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info = {};
    if (vmaCreateBuffer(g_vrcap_vma, &bci, &aci, buf, alloc, &info) != VK_SUCCESS || !info.pMappedData)
        return nullptr;
    return (uint32_t *)info.pMappedData;
}

/* the switch file's words: what the dispatch copies (none = all), or nodispatch; a folder or an empty file = all */
static void vrcap_mode(void)
{
    char text[128];
    g_vrcap_parts = 0;
    g_vrcap_nodispatch = false;
    if (sw_read_file(VRCAP_FLAG, text, sizeof(text)) > 0)
        for (char *t = strtok(text, " ,\t\r\n"); t; t = strtok(nullptr, " ,\t\r\n"))
        {
            if (!strcmp(t, "frame"))
                g_vrcap_parts |= VRCAP_FRAME;
            else if (!strcmp(t, "depth"))
                g_vrcap_parts |= VRCAP_DEPTH;
            else if (!strcmp(t, "snap"))
                g_vrcap_parts |= VRCAP_SNAP;
            else if (!strcmp(t, "eye"))
                g_vrcap_parts |= VRCAP_EYE;
            else if (!strcmp(t, "hist"))
                g_vrcap_parts |= VRCAP_HIST;
            else if (!strcmp(t, "nodispatch"))
                g_vrcap_nodispatch = true;
            else if (strcmp(t, "all"))
                flog(VR_LOG, "vrcap: '%s' in the switch file is not frame, depth, snap, eye, hist, all or "
                             "nodispatch - left out\n", t);
        }
    if (!g_vrcap_parts)
        g_vrcap_parts = VRCAP_ALL;
}

/* where a capture buffer is mapped and how (sceKernelQueryMemoryProtection, dcbprobe.inc): false when the CPU cannot
 * read it all or the GPU cannot write it; logged when `what` is given */
static bool vrcap_probe(const void *p, size_t bytes, const char *what)
{
    if (!sceKernelQueryMemoryProtection)
    {
        if (what)
            flog(VR_LOG, "vrcap: %s at %p, %zu bytes: protection unknown (no sceKernelQueryMemoryProtection)\n", what,
                 p, bytes);
        return true;
    }
    void *start = nullptr, *end = nullptr;
    uint32_t prot = 0;
    const int rc = sceKernelQueryMemoryProtection(const_cast<void *>(p), &start, &end, &prot);
    const bool whole = rc == 0 && (uintptr_t)start <= (uintptr_t)p && (uintptr_t)p + bytes <= (uintptr_t)end;
    const bool ok = whole && (prot & 1u) != 0 && (prot & 0x20u) != 0; /* CPU read, GPU write */
    if (what || !ok)
        flog(VR_LOG, "vrcap: %s at %p, %zu bytes: mapping %p..%p, rc 0x%x, protection 0x%x (CPU %s%s, GPU %s%s)%s\n",
             what ? what : "buffer", p, bytes, start, end, (unsigned)rc, prot, (prot & 1u) ? "r" : "-",
             (prot & 2u) ? "w" : "-", (prot & 0x10u) ? "r" : "-", (prot & 0x20u) ? "w" : "-",
             ok ? "" : whole ? " - NOT usable (the CPU reads it, the GPU writes it)" : " - NOT one mapping");
    return ok;
}

/* the switch appeared: buffers for the live render size, their sets, and armed */
static void vrcap_arm(void)
{
    const uint32_t rw = g_fg_round.rw, rh = g_fg_round.rh;
    if (!g_vr_eye || !g_vr_eye_buf || !g_vr_land || !g_fg_dil || !g_fg_stab_z || !g_fg_snap || !g_backend ||
        g_fg_round.seq == ~0ull)
    {
        flog(VR_LOG, "vrcap: no eye pairs to capture (VR and its generator not running)\n");
        return;
    }
    if (!g_mv_writer_ok)
    { /* the writer thread saves the set (vrcap_save): without it the state would stay SAVING with the buffers held */
        flog(VR_LOG, "vrcap: no writer thread (ps5-worker.txt 'mvview: writer thread') - no capture\n");
        return;
    }
    if (!vrcap_pipeline())
    {
        flog(VR_LOG, "vrcap: pipeline FAILED\n");
        return;
    }
    const uint64_t t0 = tsc();
    vrcap_mode();
    g_vrcap_gen = sw_on(VRCAP_GEN_FLAG);
    g_vrcap_bytes = ((size_t)VRCAP_HDR + (size_t)FG_OW * FG_OH + (size_t)rw * rh * 5u) * 4u;
    bool ok = true;
    for (uint32_t i = 0; ok && i < VRCAP_N; i++)
        ok = (g_vrcap[i].map = vrcap_buffer(g_vrcap_bytes, &g_vrcap[i].buf, &g_vrcap[i].alloc)) != nullptr;
    ok = ok && (g_vrcap_eye_map = vrcap_buffer(g_vr_eye_bytes, &g_vrcap_eye, &g_vrcap_eye_alloc)) != nullptr;
    bool geye = ok && g_vrcap_gen; /* the generated pairs' eye textures: without them the capture still goes on */
    for (uint32_t g = 0; geye && g < VRCAP_GENS; g++)
        geye = (g_vrcap_geye_map[g] = vrcap_buffer(g_vr_eye_bytes, &g_vrcap_geye[g], &g_vrcap_geye_alloc[g])) != nullptr &&
               vrcap_probe(g_vrcap_geye_map[g], g_vr_eye_bytes, g ? "generated eye buffer 1" : "generated eye buffer 0");
    if (ok && g_vrcap_gen && !geye)
    {
        flog(VR_LOG, "vrcap: 2 x %zu bytes for the generated pairs' eye textures: allocation FAILED - their inputs are "
                     "captured, their eye textures not\n", g_vr_eye_bytes);
        for (uint32_t g = 0; g < VRCAP_GENS; g++)
        {
            if (g_vrcap_geye[g])
                vmaDestroyBuffer(g_vrcap_vma, g_vrcap_geye[g], g_vrcap_geye_alloc[g]);
            g_vrcap_geye[g] = VK_NULL_HANDLE;
            g_vrcap_geye_alloc[g] = VK_NULL_HANDLE;
            g_vrcap_geye_map[g] = nullptr;
        }
    }
    VkDescriptorSetLayout layouts[3] = {g_vrcap_dsl, g_vrcap_dsl, g_vrcap_dsl};
    for (uint32_t i = 0; ok && i < VRCAP_N; i++)
    {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_vrcap_pool;
        ai.descriptorSetCount = 3;
        ai.pSetLayouts = layouts;
        ok = vkAllocateDescriptorSets(g_vrcap_dev, &ai, g_vrcap[i].set) == VK_SUCCESS;
        for (uint32_t r = 0; ok && r < 3; r++)
        {
            /* a generated pair's slot (VRCAP_GEN_FLAG): what vr_stereo_init's g_vr_st_gen[i][r] binds, by output
             * set r = target & 1 (its third set is never bound: written as the first) */
            const bool gs = g_vrcap_gen && i < VRCAP_GENS;
            const VkImageView src = gs ? g_backend->OutputView(i, r & 1u) : g_backend->FrameView((uint64_t)r);
            ok = src != VK_NULL_HANDLE && (!gs || g_fg_lvl[i][0]);
            fg_writer w;
            w.begin(g_vrcap[i].set[r]);
            w.image(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, src, g_fg_sampler);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, gs ? g_fg_lvl[i][0] : g_fg_dil);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_stab_z);
            w.buffer(g_fg_snap, g_fg_snap_bytes); /* the ring's size (mvfg_init) */
            w.buffer(g_vr_land, g_vr_land_bytes);
            w.buffer(g_vr_eye_buf, (VkDeviceSize)g_vr_eye_bytes * VR_EYES);
            w.buffer(g_vrcap[i].buf, g_vrcap_bytes);
            w.buffer(gs && g_vrcap_geye[i] ? g_vrcap_geye[i] : g_vrcap_eye, g_vr_eye_bytes);
            w.buffer(g_fg_tags, 64);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_vrcap_stand); /* 9 - 11: the start history's, never read here */
            w.buffer(g_fg_tags, 64);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_stab[0]);
            if (ok)
                w.commit(g_vrcap_dev);
        }
    }
    if (!ok)
    {
        flog(VR_LOG, "vrcap: %u x %zu + %zu bytes (render %ux%u): allocation FAILED, no capture\n", VRCAP_N,
             g_vrcap_bytes, g_vr_eye_bytes, rw, rh);
        vrcap_free();
        return;
    }
    for (uint32_t i = 0; ok && i <= VRCAP_N; i++)
    {
        char what[24];
        if (i < VRCAP_N)
            snprintf(what, sizeof(what), "buffer %u", i);
        else
            snprintf(what, sizeof(what), "eye buffer");
        ok = vrcap_probe(i < VRCAP_N ? (const void *)g_vrcap[i].map : (const void *)g_vrcap_eye_map,
                         i < VRCAP_N ? g_vrcap_bytes : g_vr_eye_bytes, what);
    }
    if (!ok)
    {
        flog(VR_LOG, "vrcap: buffers the CPU cannot read or the GPU cannot write - FAILED, no capture\n");
        vrcap_free();
        return;
    }
    /* the start history (the header): without its buffer or sets the capture goes on without it. Its sets are written
     * by the arm's first vrcap_hist call, which knows the history fill's image */
    g_vrcap_hbytes = ((size_t)VRCAP_HDR + VRCAP_OUTER + (size_t)rw * rh * 6u) * 4u;
    if ((g_vrcap_parts & VRCAP_HIST) && !g_vrcap_nodispatch && (!g_fg_stab[0] || !g_fg_stab[1]))
        flog(VR_LOG, "vrcap: no depth steadying history images - the start history is not captured\n");
    else if ((g_vrcap_parts & VRCAP_HIST) && !g_vrcap_nodispatch)
    {
        g_vrcap_hmap = vrcap_buffer(g_vrcap_hbytes, &g_vrcap_hbuf, &g_vrcap_halloc);
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_vrcap_pool;
        ai.descriptorSetCount = 2;
        ai.pSetLayouts = layouts;
        if (!g_vrcap_hmap || !vrcap_probe(g_vrcap_hmap, g_vrcap_hbytes, "start history buffer") ||
            vkAllocateDescriptorSets(g_vrcap_dev, &ai, g_vrcap_hset) != VK_SUCCESS)
        {
            flog(VR_LOG, "vrcap: %zu bytes for the start history: allocation FAILED - the capture goes on without it\n",
                 g_vrcap_hbytes);
            if (g_vrcap_hbuf)
                vmaDestroyBuffer(g_vrcap_vma, g_vrcap_hbuf, g_vrcap_halloc);
            g_vrcap_hbuf = VK_NULL_HANDLE;
            g_vrcap_halloc = VK_NULL_HANDLE;
            g_vrcap_hmap = nullptr;
            g_vrcap_hset[0] = g_vrcap_hset[1] = VK_NULL_HANDLE; /* the pool's reset at the free takes them back */
        }
        else
            ps5vk_flush_cpu_cache(g_vrcap_hmap, g_vrcap_hbytes); /* after the probe, as the others */
    }
    g_vrcap_hset_ok = false;
    g_vrcap_hview = VK_NULL_HANDLE;
    g_vrcap_hcopies = 0;
    g_vrcap_hparts = 0;
    g_vrcap_hflags = 0;
    g_vrcap_hseq = ~0ull;
    g_vrcap_hist_ok = false;
    for (uint32_t i = 0; i < VRCAP_N; i++) /* only now: the flush touches every line, so after the probe */
        ps5vk_flush_cpu_cache(g_vrcap[i].map, g_vrcap_bytes);
    ps5vk_flush_cpu_cache(g_vrcap_eye_map, g_vr_eye_bytes);
    for (uint32_t g = 0; g < VRCAP_GENS; g++)
        if (g_vrcap_geye_map[g])
            ps5vk_flush_cpu_cache(g_vrcap_geye_map[g], g_vr_eye_bytes);
    g_vrcap_have = 0;
    g_vrcap_rw = rw;
    g_vrcap_rh = rh;
    g_vrcap_n = 0;
    g_vrcap_tries = 0;
    g_vrcap_last = ~0ull;
    g_vrcap_armed_tsc = tsc();
    __atomic_store_n(&g_vrcap_state, VRCAP_ARMED, __ATOMIC_RELEASE);
    if (g_vrcap_gen)
        flog(VR_LOG, "vrcap: generated pairs too (%s) - one block: its generated pairs, then its real pair; %u eye "
                     "buffers of %zu bytes\n", VRCAP_GEN_FLAG, g_vrcap_geye[0] ? 1u + VRCAP_GENS : 1u, g_vr_eye_bytes);
    flog(VR_LOG, "vrcap: armed - %u real frames in a row at render %ux%u (%u x %zu + %zu + %zu bytes, %llu ms), copying%s%s%s%s%s%s\n",
         g_vrcap_gen ? 1u : VRCAP_N, rw, rh, VRCAP_N, g_vrcap_bytes, g_vr_eye_bytes, g_vrcap_hbuf ? g_vrcap_hbytes : (size_t)0,
         (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull),
         g_vrcap_nodispatch ? " nothing (nodispatch)" : "", !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_FRAME) ? " frame" : "",
         !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_DEPTH) ? " depth" : "",
         !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_SNAP) ? " snap" : "",
         !g_vrcap_nodispatch && (g_vrcap_parts & VRCAP_EYE) ? " eye" : "", g_vrcap_hbuf ? " hist" : "");
}

/* vr_record_pair, a pair just recorded (the worker): the real frame's (gen < 0) into the next slot; with
 * VRCAP_GEN_FLAG one block's generated pairs (gen 0 and 1, output set target & 1) into slots 0 and 1 and its real
 * pair, which ends the capture, into the last */
static void vrcap_record(VkCommandBuffer cmd, const vr_stereo_push &pc, uint32_t phase0, uint32_t phase1, int gen,
                         uint32_t target)
{
    if (__atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE) != VRCAP_ARMED)
        return;
    if (gen >= 0 && !g_vrcap_gen)
        return;
    uint32_t c = g_vrcap_n;
    if ((uint32_t)g_fg_round.seq != pc.seq || g_fg_round.rw != g_vrcap_rw || g_fg_round.rh != g_vrcap_rh)
        return; /* not this block's round, or another render size: a gap, the sequence starts over below */
    if (g_vrcap_gen)
    {
        if (g_vrcap_have && g_vrcap[g_vrcap_have & 1u ? 0u : 1u].seq != g_fg_round.seq)
            g_vrcap_have = 0; /* generated pairs of a block whose real pair never came: this block starts over */
        if (gen >= 0)
        { /* the first pair of each generated image only: a third one (mvfg_record_extra) is drawn into output 0 again */
            if ((uint32_t)gen >= VRCAP_GENS || (g_vrcap_have & (1u << gen)))
                return;
            c = (uint32_t)gen;
        }
        else if (!g_vrcap_have)
            return; /* a block without generated pairs: not the one wanted */
        else
            c = VRCAP_N - 1u;
    }
    else if (c > 0 && g_fg_round.seq != g_vrcap[c - 1].seq + 1u)
        c = 0;
    vrcap_slot &s = g_vrcap[c];
    s.seq = g_fg_round.seq;
    s.ring = gen >= 0 ? (target & 1u) : (uint32_t)(g_fg_block_count % 3u);
    s.gen = gen;
    s.classic = g_fg_round.classic;
    s.pc = pc;
    s.phase0 = phase0;
    s.phase1 = phase1;
    { /* pass 1's push constants as fg_run makes them for the VR generator (mvfg.inc), from the round's */
        const fg_push &g = g_fg_round.pc;
        fg_push_c &p = s.prep;
        p = {};
        p.seq = g.seq;
        p.ntimes = g.ntimes;
        p.t0 = g.t0;
        p.t1 = g.t1;
        p.t = g.t;
        p.half_ = g.half_;
        p.hud_mask = (g.hud_mask & 3u) | ((g.hud_mask & 32u) != 0u ? 4u : 0u);
        p.stale = g.stale;
        p.rw = g_vrcap_rw;
        p.rh = g_vrcap_rh;
        p.sx = (float)FG_OW / (float)g_vrcap_rw;
        p.sy = (float)FG_OH / (float)g_vrcap_rh;
        p.near_z = g_fg_block_near;
        p.stab = g.stab;
        memcpy(p.q_ab, g.q_ab, sizeof(p.q_ab));
        memcpy(p.q_prev, g_fg_head.q_prev, sizeof(p.q_prev));
        p.tan_[1] = g.tan_[1];
        p.tan_[0] = g.tan_[1] * (float)g_vrcap_rw / (float)g_vrcap_rh / g_fg_block_proj;
    }
    const bool last = c + 1u == VRCAP_N;
    vrcap_push cp = {};
    cp.seq = pc.seq;
    cp.rw = g_vrcap_rw;
    cp.rh = g_vrcap_rh;
    cp.snap_base = (pc.seq % 3u) * g_fg_cap_w * g_fg_cap_h; /* mvfg_classic.comp PASS 1: slot_of(pc.seq), the ring's size */
    cp.land_last = 2u * g_vr_eye_w * g_vr_eye_h;
    cp.eye_base = pc.slot * (uint32_t)(g_vr_eye_bytes / 4u);
    /* the eye texture: the last block's; with VRCAP_GEN_FLAG every pair's that has a buffer for it */
    const bool eye = gen >= 0 ? g_vrcap_geye[gen] != VK_NULL_HANDLE : last;
    cp.eye_n = eye && (g_vrcap_parts & VRCAP_EYE) ? (uint32_t)(g_vr_eye_bytes / 4u) : 0u;
    /* a generated pair has no snapshot of its own; without its eye buffer the set's binding 7 is the real pair's */
    cp.parts = (gen >= 0 ? g_vrcap_parts & ~((uint32_t)VRCAP_SNAP | (eye ? 0u : (uint32_t)VRCAP_EYE)) : g_vrcap_parts) &
               (uint32_t)VRCAP_COPY; /* bit 16 is the start history's dispatch (vrcap_hist) */
    size_t n = (g_vrcap_parts & VRCAP_FRAME) ? (size_t)FG_OW * FG_OH : (size_t)g_vrcap_rw * g_vrcap_rh;
    if (cp.eye_n > n)
        n = cp.eye_n;
    /* no CPU store into s.map here (the header of this file): the dispatch writes the seq the check looks for */
    if (!g_vrcap_nodispatch)
    {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrcap_pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrcap_layout, 0, 1, &s.set[s.ring], 0, nullptr);
        vkCmdPushConstants(cmd, g_vrcap_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cp), &cp);
        vkCmdDispatch(cmd, VRCAP_GRID / 8u, (uint32_t)((n + VRCAP_GRID * 8u - 1u) / (VRCAP_GRID * 8u)), 1);
        g_blk_dispatches++;
    }
    g_vrcap_last = s.seq; /* recorded with nodispatch too: the sets are bound to the block either way */
    g_vrcap_n = c + 1u;
    g_vrcap_have |= 1u << c;
    if (last)
        __atomic_store_n(&g_vrcap_state, VRCAP_RECORDED, __ATOMIC_RELEASE);
}

/* the worker, every headset block (loop_label_inline.inc, before vrhist_record): armed? One atomic load */
static inline bool vrcap_armed(void)
{
    return __atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE) == VRCAP_ARMED;
}

/* the start history (the header), armed, before the history fill's pass of block seq: copied when this block may
 * start the capture (vrcap_record's slot choice), at most VRCAP_HIST_COPIES times an arm. fill: the history fill's
 * image when its pass runs this block and does not start again (else null), fill_state its state words, fill_w x
 * fill_h a half's size; fill_flags the pass's calm hold and stored guess bits (vrhist_record's hp.flags 8, 128) */
static void vrcap_hist(VkCommandBuffer cmd, uint64_t seq, VkImageView fill, VkBuffer fill_state, uint32_t fill_w,
                       uint32_t fill_h, uint32_t fill_flags)
{
    if (!g_vrcap_hbuf || __atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE) != VRCAP_ARMED)
        return;
    if (g_fg_round.seq != seq || g_fg_round.rw != g_vrcap_rw || g_fg_round.rh != g_vrcap_rh)
        return; /* vrcap_record takes no pair of this block either */
    /* the slot this block's (first) pair would take: a new start unless it goes on from the slot before */
    const bool starts = g_vrcap_gen ? !g_vrcap_have || g_vrcap[g_vrcap_have & 1u ? 0u : 1u].seq != seq
                                    : g_vrcap_n == 0 || seq != g_vrcap[g_vrcap_n - 1u].seq + 1u;
    if (!starts || g_vrcap_hcopies >= VRCAP_HIST_COPIES)
        return;
    if (!g_vrcap_hset_ok)
    { /* the arm's first call: its sets, fresh from the pool (no block holds them yet) */
        g_vrcap_hview = fill;
        for (uint32_t k = 0; k < 2u; k++)
        {
            fg_writer w;
            w.begin(g_vrcap_hset[k]);
            w.image(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, g_backend->FrameView(0), g_fg_sampler); /* not read */
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_dil);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_stab_z);
            w.buffer(g_fg_snap, g_fg_snap_bytes);
            w.buffer(g_vr_land, g_vr_land_bytes); /* the outer fill's colours */
            w.buffer(g_vr_eye_buf, (VkDeviceSize)g_vr_eye_bytes * VR_EYES);
            w.buffer(g_vrcap_hbuf, g_vrcap_hbytes); /* 6: out */
            w.buffer(g_vrcap_eye, g_vr_eye_bytes);
            w.buffer(g_fg_tags, 64);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, fill ? fill : g_vrcap_stand);
            w.buffer(fill && fill_state ? fill_state : g_fg_tags, 64);
            w.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, g_fg_stab[k]); /* the steadying image PASS 1 read */
            w.commit(g_vrcap_dev);
        }
        g_vrcap_hset_ok = true;
    }
    const uint32_t rw = g_vrcap_rw, rh = g_vrcap_rh;
    const bool with_fill = fill && fill == g_vrcap_hview && fill_state && rw <= fill_w && rh <= fill_h;
    vrcap_push cp = {};
    cp.seq = (uint32_t)seq;
    cp.rw = rw;
    cp.rh = rh;
    cp.snap_base = fill_h; /* a half's rows */
    const uint32_t cells = 2u * g_vr_eye_w * g_vr_eye_h; /* vrstereo.comp outer_base: the marks, 64, the gap marks */
    cp.land_last = cells + 64u + cells / 32u;
    cp.parts = VRCAP_HIST_MODE | (with_fill ? (uint32_t)VRCAP_HIST_FILL : 0u) | (g_fg_stab_on ? (uint32_t)VRCAP_HIST_STAB : 0u);
    size_t n = with_fill ? 2u * (size_t)rw * rh : (g_fg_stab_on ? (size_t)rw * rh : 0u);
    n = n > VRCAP_OUTER ? n : VRCAP_OUTER;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrcap_pipe);
    /* this block's PASS 1 wrote g_fg_stab[cur] and read the other one (mvfg.inc FG_STAB_CUR1) */
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrcap_layout, 0, 1, &g_vrcap_hset[g_fg_stab_cur ^ 1u],
                            0, nullptr);
    vkCmdPushConstants(cmd, g_vrcap_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cp), &cp);
    vkCmdDispatch(cmd, VRCAP_GRID / 8u, (uint32_t)((n + VRCAP_GRID * 8u - 1u) / (VRCAP_GRID * 8u)), 1);
    g_blk_dispatches++;
    /* the history pass and the next block's PASS 1 write what was read: this driver records no barrier and ends every
     * dispatch with a CS partial flush (ps5vk_compute.c), which is what orders them; the barrier says it in Vulkan */
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
    g_vrcap_hcopies++;
    g_vrcap_hseq = seq;
    g_vrcap_hparts = cp.parts;
    g_vrcap_hflags = fill_flags;
    g_vrcap_last = seq; /* the buffer is in this block's chain (vrcap_release waits for it) */
}

/* the start history's words in the file (vrcap.comp): the header, the outer colours, the steadying's, the fill's */
static size_t vrcap_hist_file_bytes(uint32_t parts)
{
    const size_t rn = (size_t)g_vrcap_rw * g_vrcap_rh;
    return ((size_t)VRCAP_HDR + VRCAP_OUTER + ((parts & VRCAP_HIST_FILL) ? 6u * rn : (parts & VRCAP_HIST_STAB) ? 2u * rn : 0u)) * 4u;
}

/* vrcap_check, every block's copy ran: is the start history the first captured block's? (g_vrcap_hist_ok) */
static void vrcap_hist_check(void)
{
    g_vrcap_hist_ok = false;
    if (!g_vrcap_hbuf)
        return;
    const uint64_t first = g_vrcap_gen ? g_vrcap[VRCAP_N - 1u].seq : g_vrcap[0].seq;
    if (g_vrcap_hseq != first)
    {
        if (g_vrcap_hcopies)
            flog(VR_LOG, "vrcap: the start history was copied before block %llu, not before the first captured block "
                         "%llu (%u copies of at most %u) - saved without it\n", (unsigned long long)g_vrcap_hseq,
                 (unsigned long long)first, g_vrcap_hcopies, VRCAP_HIST_COPIES);
        else
            flog(VR_LOG, "vrcap: no start history copied before block %llu - saved without it\n",
                 (unsigned long long)first);
        return;
    }
    if (!vrcap_probe(g_vrcap_hmap, 64, nullptr))
    {
        flog(VR_LOG, "vrcap: the start history's buffer is no longer readable - saved without it\n");
        return;
    }
    ps5vk_flush_cpu_cache(g_vrcap_hmap, 64);
    if (g_vrcap_hmap[0] != (uint32_t)first || g_vrcap_hmap[3] != g_vrcap_hparts)
    {
        flog(VR_LOG, "vrcap: the start history's copy did not run (header seq %u parts 0x%x, block %llu parts 0x%x) - "
                     "saved without it\n", g_vrcap_hmap[0], g_vrcap_hmap[3], (unsigned long long)first, g_vrcap_hparts);
        return;
    }
    g_vrcap_hist_ok = true;
}

/* recorded: once the last block's chain has run, did every block's? (each dispatch wrote its seq) */
static void vrcap_check(void)
{
    if (!marker_reached(g_vrcap[VRCAP_N - 1u].seq))
        return;
    if (g_vrcap_nodispatch)
    {
        flog(VR_LOG, "vrcap: saved nothing (nodispatch) - blocks %llu..%llu recorded and ran without the copy\n",
             (unsigned long long)g_vrcap[0].seq, (unsigned long long)g_vrcap[VRCAP_N - 1u].seq);
        __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
        return;
    }
    uint32_t bad = 0;
    const uint32_t have = g_vrcap_gen ? g_vrcap_have : (1u << VRCAP_N) - 1u; /* the slots this capture recorded */
    for (uint32_t i = 0; i < VRCAP_N; i++)
        if (!vrcap_probe(g_vrcap[i].map, 64, nullptr))
        {
            flog(VR_LOG, "vrcap: buffer %u no longer readable - giving up\n", i);
            __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
            return;
        }
    for (uint32_t i = 0; i < VRCAP_N; i++)
    {
        ps5vk_flush_cpu_cache(g_vrcap[i].map, 64);
        if ((have & (1u << i)) && g_vrcap[i].map[0] != (uint32_t)g_vrcap[i].seq)
            bad |= 1u << i;
    }
    if (!bad)
    {
        vrcap_hist_check();
        __atomic_store_n(&g_vrcap_state, VRCAP_SAVING, __ATOMIC_RELEASE);
        return;
    }
    g_vrcap_tries++;
    flog(VR_LOG, "vrcap: try %u - blocks 0x%x of %llu.. did not run - %s\n", g_vrcap_tries, bad,
         (unsigned long long)g_vrcap[0].seq, g_vrcap_tries >= VRCAP_TRIES ? "giving up" : "again");
    g_vrcap_n = 0;
    g_vrcap_have = 0;
    __atomic_store_n(&g_vrcap_state, g_vrcap_tries >= VRCAP_TRIES ? VRCAP_OFF : VRCAP_ARMED, __ATOMIC_RELEASE);
}

/* off with buffers held: free them once no recorded block can still write them on the GPU (the last recorded one's
 * chain has run). True when nothing is held any more */
static bool vrcap_release(void)
{
    if (!g_vrcap[0].buf && !g_vrcap_eye)
        return true;
    if (g_vrcap_last != ~0ull && !marker_reached(g_vrcap_last))
        return false;
    vrcap_free();
    g_vrcap_last = ~0ull;
    return true;
}

/* the worker's switches poll (mvview.inc mvview_poll) */
static void vrcap_poll(void)
{
    static bool s_first = true;
    if (s_first)
    { /* a switch left behind (a crash, or replay.py stopped) would be taken by this first poll, while VR is not
       * running yet, and then block the next capture: it belongs to an earlier session */
        s_first = false;
        if (unlink(VRCAP_FLAG) == 0 || rmdir(VRCAP_FLAG) == 0)
            flog(VR_LOG, "vrcap: an earlier session's switch removed (%s)\n", VRCAP_FLAG);
    }
    const bool want = sw_on(VRCAP_FLAG);
    int st = __atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE);
    if (want && !g_vrcap_seen && st == VRCAP_OFF)
    { /* st is from before the arm: going on with it would free the buffers just made (the OFF branch below) */
        if (!vrcap_release())
            return; /* the last capture's buffers still in use on the GPU: armed at a later poll (seen stays off) */
        vrcap_arm();
        g_vrcap_seen = want;
        return;
    }
    g_vrcap_seen = want;
    if ((st == VRCAP_ARMED || st == VRCAP_RECORDED) && TSC_NS(g_vrcap_armed_tsc, tsc()) > 30000000000ull)
    { /* off now; the buffers go once the last recorded block has run (vrcap_release) */
        if (g_vrcap_gen)
            flog(VR_LOG, "vrcap: no block with generated pairs and its real pair that ran, in 30 s (VR eye pairs "
                         "running? generated frames shown? the render size steady?) - giving up\n");
        else
            flog(VR_LOG, "vrcap: no %u real frames in a row that ran, in 30 s (VR eye pairs running? the render size "
                         "steady?) - giving up\n", VRCAP_N);
        __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
        st = VRCAP_OFF;
    }
    if (st == VRCAP_RECORDED)
        vrcap_check();
    else if (st == VRCAP_OFF)
        (void)vrcap_release();
}

static bool vrcap_saving(void)
{
    return __atomic_load_n(&g_vrcap_state, __ATOMIC_ACQUIRE) == VRCAP_SAVING;
}

/* one file of the set (the writer thread), with its line in the VR log. Console 2026-12-12: the saves took 1.4-1.6 s
 * for the first four captures of a launch, then 5-90 s, the headset's flips dropping meanwhile, and stayed slow
 * after 5 minutes without a capture; a relaunch made them fast again. The line splits a save into the CPU cache
 * flush, the open (O_TRUNC frees the last capture's blocks), the writes (4 MiB each: the first and the slowest) and
 * the fsync. fsync: the set is on the SSD before "vrcap: saved", so no capture leaves write-back behind for the
 * next one's truncate and writes, or for the game's own I/O while the PC fetches */
static void vrcap_write_file(const char *path, const void *data, size_t bytes, bool gpu_written)
{
    static uint64_t s_total = 0; /* bytes this launch's captures wrote */
    const uint64_t t0 = tsc();
    if (gpu_written)
        ps5vk_flush_cpu_cache(data, bytes); /* the GPU wrote it; its lines were clean */
    const uint64_t t1 = tsc();
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    const int open_err = fd < 0 ? errno : 0;
    const uint64_t t2 = tsc();
    size_t done = 0;
    uint64_t first_ns = 0, worst_ns = 0;
    int write_err = 0, sync_rc = 0;
    while (fd >= 0 && done < bytes)
    {
        const size_t chunk = bytes - done < (4u << 20) ? bytes - done : (4u << 20);
        const uint64_t c0 = tsc();
        const ssize_t w = write(fd, (const uint8_t *)data + done, chunk);
        const uint64_t ns = TSC_NS(c0, tsc());
        if (w <= 0)
        {
            write_err = w < 0 ? errno : -1;
            break;
        }
        first_ns = done ? first_ns : ns;
        worst_ns = ns > worst_ns ? ns : worst_ns;
        done += (size_t)w;
    }
    const uint64_t t3 = tsc();
    if (fd >= 0)
    {
        sync_rc = fsync(fd) == 0 ? 0 : errno;
        close(fd);
    }
    const uint64_t t4 = tsc();
    s_total += done;
    const char *name = strrchr(path, '/');
    const uint64_t write_ms = TSC_NS(t2, t3) / 1000000ull;
    flog(VR_LOG, "vrcap: wrote %s: %zu of %zu bytes%s - flush %llu ms, open %llu ms%s, write %llu ms (%.0f MB/s; 4 MiB "
                 "writes: the first %llu ms, the slowest %llu ms)%s, fsync %llu ms%s | %llu MB written by this "
                 "launch's captures\n",
         name ? name + 1 : path, done, bytes, done == bytes ? "" : " - SHORT", (unsigned long long)(TSC_NS(t0, t1) / 1000000ull),
         (unsigned long long)(TSC_NS(t1, t2) / 1000000ull), fd < 0 ? " (open failed)" : "", (unsigned long long)write_ms,
         write_ms ? (double)done / 1e3 / (double)write_ms : 0.0, (unsigned long long)(first_ns / 1000000ull),
         (unsigned long long)(worst_ns / 1000000ull), write_err ? " (a write failed)" : "",
         (unsigned long long)(TSC_NS(t3, t4) / 1000000ull), sync_rc ? " (fsync failed)" : "",
         (unsigned long long)(s_total / 1000000ull));
    if (open_err || write_err || sync_rc)
        flog(VR_LOG, "vrcap: %s: errno open %d, write %d, fsync %d\n", path, open_err, write_err, sync_rc);
}

/* the writer thread (mvview.inc mv_writer): the set to /data, then off (the worker's next poll frees the buffers) */
static void vrcap_save(void)
{
    const uint64_t t0 = tsc();
    static char text[16384];
    /* with VRCAP_GEN_FLAG: "gen 1", and a line per pair of the one block ("gen" its generated image, -1 the real
     * pair; its t is the push constants' tg), each with its eye texture when "eye 1" (ps5-vrcap-eye-<i>.bin; the real
     * pair's stays ps5-vrcap-eye.bin) */
    const uint32_t have = g_vrcap_gen ? g_vrcap_have : (1u << VRCAP_N) - 1u;
    /* "hist": the start history's parts (vrcap.comp pc.parts: 16 ps5-vrcap-hist.bin is there, 32 the history fill's,
     * 64 the depth steadying's; 0 none), hist_flags the history pass's calm hold / stored guess bits (128, 8) */
    const uint32_t hist = g_vrcap_hist_ok ? g_vrcap_hparts : 0u;
    int n = snprintf(text, sizeof(text), "vrcap 1 blocks %u hdr_words %u eye_w %u eye_h %u guard %u tex_w %u gen %d hist %u "
                     "hist_flags %u\n", (uint32_t)__builtin_popcount(have), VRCAP_HDR, g_vr_eye_w, g_vr_eye_h, g_vr_guard,
                     g_vr_tex_w, g_vrcap_gen ? 1 : 0, hist, hist ? g_vrcap_hflags : 0u);
    for (uint32_t i = 0; i < VRCAP_N; i++)
    {
        if (!(have & (1u << i)))
            continue;
        const vrcap_slot &s = g_vrcap[i];
        const bool gs = g_vrcap_gen && s.gen >= 0;
        if (gs && g_vrcap_geye_map[i])
        {
            char epath[96];
            snprintf(epath, sizeof(epath), VIVR_DIR "ps5-vrcap-eye-%u.bin", i);
            vrcap_write_file(epath, g_vrcap_geye_map[i], g_vr_eye_bytes, true);
        }
        char path[96];
        snprintf(path, sizeof(path), VIVR_DIR "ps5-vrcap-%u.bin", i);
        vrcap_write_file(path, s.map, g_vrcap_bytes, true); /* flushed first: the header words below are read after */
        n += snprintf(text + n, sizeof(text) - (size_t)n,
                      "%u seq %llu ring %u rw %u rh %u classic %d tex %ux%u fovea %08x hud %08x eye %d gen %d | phase0 %08x "
                      "phase1 %08x | vr",
                      i, (unsigned long long)s.seq, s.ring, g_vrcap_rw, g_vrcap_rh, (int)s.classic, s.map[1], s.map[2],
                      s.map[3], s.map[4], (gs ? g_vrcap_geye_map[i] != nullptr : i + 1u == VRCAP_N) ? 1 : 0,
                      g_vrcap_gen ? s.gen : -1, s.phase0, s.phase1);
        uint32_t w[32];
        static_assert(sizeof(vr_stereo_push) == sizeof(w), "vr_stereo_push is 32 words (vrstereo.comp)");
        memcpy(w, &s.pc, sizeof(w));
        for (uint32_t k = 0; k < 32u; k++)
            n += snprintf(text + n, sizeof(text) - (size_t)n, " %08x", w[k]);
        n += snprintf(text + n, sizeof(text) - (size_t)n, " | prep");
        uint32_t p[26];
        static_assert(sizeof(fg_push_c) == sizeof(p), "fg_push_c is 26 words (mvfg_classic.comp)");
        memcpy(p, &s.prep, sizeof(p));
        for (uint32_t k = 0; k < 26u; k++)
            n += snprintf(text + n, sizeof(text) - (size_t)n, " %08x", p[k]);
        n += snprintf(text + n, sizeof(text) - (size_t)n, "\n");
    }
    vrcap_write_file(VIVR_DIR "ps5-vrcap-eye.bin", g_vrcap_eye_map, g_vr_eye_bytes, true);
    if (hist)
    {
        vrcap_write_file(VIVR_DIR "ps5-vrcap-hist.bin", g_vrcap_hmap, vrcap_hist_file_bytes(hist), true);
        flog(VR_LOG, "vrcap: start history of block %llu: the history fill's %s, the depth steadying's %s, the outer "
                     "fill's colours (%u copies)\n", (unsigned long long)g_vrcap_hseq,
             (hist & VRCAP_HIST_FILL) ? (g_vrcap_hflags & 128u ? "(calm hold on)" : "(calm hold off)") : "not (off, or "
             "starting again)", (hist & VRCAP_HIST_STAB) ? "too" : "not (off)", g_vrcap_hcopies);
    }
    vrcap_write_file(VIVR_DIR "ps5-vrcap-index.txt", text, (size_t)n, false);
    if (g_vrcap_gen)
        flog(VR_LOG, "vrcap: saved block %llu's pairs (generated%s%s, then the real one; render %ux%u) in %llu ms\n",
             (unsigned long long)g_vrcap[VRCAP_N - 1u].seq, have & 1u ? " 0" : "", have & 2u ? " 1" : "", g_vrcap_rw,
             g_vrcap_rh, (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull));
    else
        flog(VR_LOG, "vrcap: saved %u blocks (%llu..%llu, render %ux%u) in %llu ms\n", VRCAP_N,
             (unsigned long long)g_vrcap[0].seq, (unsigned long long)g_vrcap[VRCAP_N - 1u].seq, g_vrcap_rw, g_vrcap_rh,
             (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull));
    __atomic_store_n(&g_vrcap_state, VRCAP_OFF, __ATOMIC_RELEASE);
}
