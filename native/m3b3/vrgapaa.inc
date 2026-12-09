/* vrgapaa.inc - Gap AA and Gap rows: the gaps' ends smoothed in the eye images (vrgapaa.comp; docs/vr-gapfill.md
 * "Gap AA and Gap rows", 2026-12-08, AI-assisted prototype for a headset test). Included by vr.inc after vrhist.inc.
 *
 * Two live switches, either on runs the pass:
 *  - VR_FILL_AA_FLAG (Gap AA): a pixel a gap's end crosses is drawn as the share of it on each side (the fill and the
 *    real picture), the ends placed from the rows around (+-3): no 1-3 px stair steps along a gap's boundary.
 *  - VR_FILL_ROWS_FLAG (Gap rows): the ends placed from +-24 rows, so a slanted edge's gap has a slanted boundary, not
 *    steps of 40-50 rows (one depth texel sideways every ~22 texel rows on a nearly upright pole).
 * Off (no switch, the default): one bool per pair; no marks, no dispatch, the eye images as before. On, each pair:
 * pc.eye_geom bits 27 / 28 make vrstereo.comp mark its gap pixels (one bit a pixel in g_vr_land's tail, 2 eye_w x
 * eye_h / 8 bytes: 1.9 MB at 2592x2920), then this pass smooths the ends and clears the marks (2 dispatches, a mask
 * word a thread). The first pair after switching on clears them first (the tail is never written while off).
 * The pipeline and its set are made at the first switch-on, on the worker (the thread that records the blocks), and kept
 * until the game closes. A failure turns both off for the session (logged). Log: "fill aa: ..." on each change. */
#include "vrgapaa_spv.h"
#define VR_FILL_AA_FLAG VIVR_DIR "ps5-fg-vr-fill-aa"     /* exists: Gap AA on, live */
#define VR_FILL_ROWS_FLAG VIVR_DIR "ps5-fg-vr-fill-rows" /* exists: Gap rows on, live */
struct vrgapaa_push /* vrgapaa.comp's push constants */
{
    uint32_t slot, eye_geom, flags;
};
static volatile uint32_t g_vrgapaa_want = 0u; /* bit 0 Gap AA, bit 1 Gap rows (vrgapaa_poll, the VR thread) */
static bool g_vrgapaa_failed = false, g_vrgapaa_was_on = false;
static VkPipeline g_vrgapaa_pipe = VK_NULL_HANDLE;
static VkPipelineLayout g_vrgapaa_layout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_vrgapaa_dsl = VK_NULL_HANDLE;
static VkDescriptorSet g_vrgapaa_set = VK_NULL_HANDLE;
static VkDevice g_vrgapaa_dev = VK_NULL_HANDLE;
/* the pass before the rows read together (vrgapaa.comp -DGAPAA_ROWLOOP, the same ends word for word; the default since
 * 2026-12-09, 0.48 ms a block less) while this switch exists; its pipeline compiled at the first use with the pass on,
 * kept until the game closes. A failure leaves the default running */
#define VR_FILL_AA_OLD_FLAG VIVR_DIR "ps5-fg-vr-fill-aa-old"
static volatile bool g_vrgapaa_old_want = false;
static bool g_vrgapaa_old_failed = false;
static VkPipeline g_vrgapaa_old_pipe = VK_NULL_HANDLE;
/* gap-opt trial (2026-12-09, off by default, live): the marks double-buffered. vrstereo.comp marks a pair's gaps into
 * one of two halves (pc.slot bit 16; the second after the outer fill's cells, g_vr_land_bytes), alternating pair by
 * pair, and the pair's smoothing dispatch clears the other half, which the next pair marks: no clear dispatch (and its
 * barrier) of its own, 9 a block. Both halves are cleared when the pass starts or the switch changes */
#define VR_GAPOPT_MARKS2_FLAG VIVR_DIR "ps5-fg-vr-gapopt-marks2"
static volatile bool g_vrgapaa_m2_want = false;
static bool g_vrgapaa_m2 = false;   /* the way the marks are cleared now (the worker) */
static uint32_t g_vrgapaa_half = 0u; /* the half the pair being recorded marks */

/* vr_stereo_init: the device, for the first switch-on */
static void vrgapaa_init(VkDevice device)
{
    g_vrgapaa_dev = device;
}

/* the first switch-on (the worker): the pass and its one set (the eye buffer, the land buffer) */
static bool vrgapaa_setup(void)
{
    const uint64_t t0 = tsc();
    VkDevice dev = g_vrgapaa_dev;
    const VkDescriptorType SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    VkDescriptorSetLayoutBinding b[2] = {};
    FG_LAYOUT_FITS(b);
    for (uint32_t i = 0; i < 2; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = SB;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 2;
    lci.pBindings = b;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(vrgapaa_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_vrgapaa_dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_vrgapaa_spv_words * 4u;
    smi.pCode = g_vrgapaa_spv;
    VkShaderModule module = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorPoolSize ps[1] = {{SB, 2}};
    VkDescriptorPoolCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dci.maxSets = 1;
    dci.poolSizeCount = 1;
    dci.pPoolSizes = ps;
    lsfg_heap_scope(1); /* the compiler's blocks from our arena, as vr_stereo_init's */
    bool ok = dev && g_vr_eye_buf && g_vr_land &&
              vkCreateDescriptorSetLayout(dev, &lci, nullptr, &g_vrgapaa_dsl) == VK_SUCCESS &&
              vkCreatePipelineLayout(dev, &pci, nullptr, &g_vrgapaa_layout) == VK_SUCCESS &&
              vkCreateShaderModule(dev, &smi, nullptr, &module) == VK_SUCCESS &&
              vkCreateDescriptorPool(dev, &dci, nullptr, &pool) == VK_SUCCESS;
    if (ok)
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = g_vrgapaa_layout;
        ok = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &g_vrgapaa_pipe) == VK_SUCCESS;
    }
    lsfg_heap_scope(-1);
    if (module)
        vkDestroyShaderModule(dev, module, nullptr);
    if (ok)
    {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g_vrgapaa_dsl;
        ok = vkAllocateDescriptorSets(dev, &ai, &g_vrgapaa_set) == VK_SUCCESS;
    }
    if (ok)
    {
        fg_writer w;
        w.begin(g_vrgapaa_set);
        w.buffer(g_vr_eye_buf, (VkDeviceSize)g_vr_eye_bytes * VR_EYES);
        w.buffer(g_vr_land, g_vr_land_bytes);
        w.commit(dev);
    }
    else
    {
        if (g_vrgapaa_pipe)
            vkDestroyPipeline(dev, g_vrgapaa_pipe, nullptr);
        if (pool)
            vkDestroyDescriptorPool(dev, pool, nullptr);
        if (g_vrgapaa_layout)
            vkDestroyPipelineLayout(dev, g_vrgapaa_layout, nullptr);
        if (g_vrgapaa_dsl)
            vkDestroyDescriptorSetLayout(dev, g_vrgapaa_dsl, nullptr);
        g_vrgapaa_pipe = VK_NULL_HANDLE;
        g_vrgapaa_layout = VK_NULL_HANDLE;
        g_vrgapaa_dsl = VK_NULL_HANDLE;
        g_vrgapaa_set = VK_NULL_HANDLE;
    }
    flog(VR_LOG, "fill aa: pass and set made in %llu ms -> %s\n", (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull),
         ok ? "ready" : "FAILED: Gap AA and Gap rows stay off");
    return ok;
}

/* one dispatch of the pass over the marks (a mask word a thread), then a barrier for what reads its writes */
static void vrgapaa_dispatch(VkCommandBuffer cmd, uint32_t slot, uint32_t eye_geom, uint32_t flags)
{
    const vrgapaa_push p = {slot, eye_geom, flags};
    /* the clears (flags bit 0) are the same in both */
    const bool old = (flags & 1u) == 0u && g_vrgapaa_old_want && g_vrgapaa_old_pipe;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, old ? g_vrgapaa_old_pipe : g_vrgapaa_pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_vrgapaa_layout, 0, 1, &g_vrgapaa_set, 0, nullptr);
    vkCmdPushConstants(cmd, g_vrgapaa_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(p), &p);
    vkCmdDispatch(cmd, (g_vr_eye_w / 16u + 7u) / 8u, (g_vr_eye_h + 7u) / 8u, 1);
    g_blk_dispatches++;
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
}

/* vr_record_pair, before the eye pass (the worker): pc.eye_geom's bits 27-28 for this pair (0 = off); the first pair
 * after switching on clears the marks first. Binds its own pipeline: call it before vr_record_pair binds the eye pass */
static uint32_t vrgapaa_begin(VkCommandBuffer cmd, uint32_t &slot, uint32_t eye_geom)
{
    const uint32_t want = g_vrgapaa_want;
    if (!want || g_vrgapaa_failed)
    {
        g_vrgapaa_was_on = false;
        return 0u;
    }
    if (!g_vrgapaa_pipe && !vrgapaa_setup())
    {
        g_vrgapaa_failed = true;
        return 0u;
    }
    if (g_vrgapaa_old_want && !g_vrgapaa_old_failed && !g_vrgapaa_old_pipe)
    { /* the old pass's first use */
        const uint64_t t0 = tsc();
        g_vrgapaa_old_pipe =
            vr_trial_pipe(g_vrgapaa_dev, g_vrgapaa_layout, g_vrgapaa_rowloop_spv, g_vrgapaa_rowloop_spv_words);
        g_vrgapaa_old_failed = !g_vrgapaa_old_pipe;
        flog(VR_LOG, "fill aa: the old pass (a row at a time) made in %llu ms -> %s\n",
             (unsigned long long)(TSC_NS(t0, tsc()) / 1000000ull),
             g_vrgapaa_old_pipe ? "ready" : "FAILED: the default pass stays");
    }
    const bool m2 = g_vrgapaa_m2_want;
    if (!g_vrgapaa_was_on || m2 != g_vrgapaa_m2)
    { /* the tail from nothing, or the other way of clearing it: the second half only matters double-buffered */
        vrgapaa_dispatch(cmd, slot, eye_geom, 1u);
        if (m2)
            vrgapaa_dispatch(cmd, slot, eye_geom, 1u | 16u);
        g_vrgapaa_half = 0u;
    }
    g_vrgapaa_was_on = true;
    g_vrgapaa_m2 = m2;
    if (m2)
    {
        g_vrgapaa_half ^= 1u;
        slot |= g_vrgapaa_half << 16; /* vrstereo.comp gap_mark's half */
    }
    return want << 27;
}

/* vr_record_pair, after the eye pass's phases (the worker): the ends smoothed, the marks cleared; blk_stage after */
static void vrgapaa_end(VkCommandBuffer cmd, uint32_t slot, uint32_t eye_geom, uint32_t flags)
{
    if ((eye_geom & 0x18000000u) == 0u)
        return;
    slot &= 0xffffu; /* the eye texture (bit 16 was the marks' half) */
    if (g_vrgapaa_m2) /* the pair's half smoothed, the other one cleared for the next pair */
        vrgapaa_dispatch(cmd, slot, eye_geom, (flags & 4u) | 8u | (g_vrgapaa_half << 4));
    else
    {
        vrgapaa_dispatch(cmd, slot, eye_geom, flags & 4u);
        vrgapaa_dispatch(cmd, slot, eye_geom, 1u);
    }
    blk_stage(BLK_PAIR);
}

/* vr_poll_flag (the VR thread, every 0.5 s): the two switches, logged on each change */
static void vrgapaa_poll(void)
{
    const uint32_t want = g_vrgapaa_failed ? 0u : (sw_on(VR_FILL_AA_FLAG) ? 1u : 0u) | (sw_on(VR_FILL_ROWS_FLAG) ? 2u : 0u);
    const bool m2 = sw_on(VR_GAPOPT_MARKS2_FLAG);
    if (m2 != g_vrgapaa_m2_want)
    {
        g_vrgapaa_m2_want = m2;
        flog(VR_LOG, "fill aa: %s\n", m2 ? "the marks double-buffered (gap-opt trial: no clear dispatch of their own)"
                                        : "the marks cleared by a dispatch of their own after each pair");
    }
    const bool old = sw_on(VR_FILL_AA_OLD_FLAG);
    if (old != g_vrgapaa_old_want)
    {
        g_vrgapaa_old_want = old;
        flog(VR_LOG, "fill aa: %s\n", old ? "the old pass (a row at a time, the same ends)"
                                         : "the rows read together (the default pass)");
    }
    if (want == g_vrgapaa_want)
        return;
    g_vrgapaa_want = want;
    flog(VR_LOG, "fill aa: Gap AA %s, Gap rows %s - %s%s\n", want & 1u ? "on" : "off", want & 2u ? "on" : "off",
         want == 0u ? "the gaps' ends as found" : want & 2u ? "each end placed from +-24 eye rows (at most 4 px)"
                                                            : "each end placed from +-3 eye rows",
         want & 1u ? ", drawn by coverage" : "");
}
