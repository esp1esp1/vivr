// replay_gen.cpp - run the VR generator (native/m3b3/mvfg_classic.comp, passes 1 to 6) on the PC, on two real frames
// in a row of a VR capture or a synthetic set, with lavapipe: the generated frames the console's block would make
// (the 4K picture and level 0, the motion and depth at time t the eye pass reads). The scaffolding is
// replay_vrstereo.cpp's (included below, its main renamed).
//
// As mvfg.inc's mvfg_record runs a block (classic): 1 prep, 2 + 3 scatter, 4 / 5 the pyramids (FG_LEVELS 9) per time,
// 6 the resolve per time. Not run: 0 (the snapshots are the sets' snap.bin), 7 (the HUD check: tag[3] = "hud").
// The stereo depth's history starts from nothing (stab 0 unless given).
//
// usage: replay_gen <dir A> <dir B> <spv-dir> <out-prefix> <rw> <rh> [key=value ...]
//   dir:     frame.words (3840x2160 uint32), snap.bin (rw x rh x (half2 motion, depth float bits))
//   spv-dir: mvfgc1.spv .. mvfgc6.spv (mvfg_classic.comp -DPASS=n)
//   keys:    t0, t1 (0.333333, 0.666667), ntimes (2), hud_mask (hex, 0), near (0.05), stab (hex, 0), hud (hex, 0),
//            q_ab=x,y,z,w q_prev=x,y,z,w tan=x,y (with hud_mask bit 2, HEAD)
//   writes:  <out>.gen0, .gen1 (3840x2160 words), <out>.lvl0, .lvl1 (rw x rh half4: level 0 at t0 / t1),
//            <out>.keys0, .keys1 (rw x rh uint32: 0 = a hole), <out>.dil (rw x rh half4)
#define main replay_vrstereo_main
#include "replay_vrstereo.cpp"
#undef main

struct push_c /* mvfg.inc fg_push_c */
{
    uint32_t seq, ntimes;
    float t0, t1, t;
    uint32_t half_, hud_mask, stale, rw, rh, dw, dh;
    float sx, sy, near_z;
    uint32_t stab;
    float q_ab[4], q_prev[4], tan_[2];
};
static_assert(sizeof(push_c) == 104, "fg_push_c");

int main(int argc, char **argv)
{
    if (argc < 7)
    {
        fprintf(stderr, "usage: replay_gen <dir A> <dir B> <spv-dir> <out-prefix> <rw> <rh> [key=value ...]\n");
        return 2;
    }
    const std::string da = argv[1], db = argv[2], spv = argv[3], outp = argv[4];
    const uint32_t rw = (uint32_t)atoi(argv[5]), rh = (uint32_t)atoi(argv[6]);
    push_c pc{};
    pc.seq = 7; /* B = slot 1, A = slot 0 */
    pc.ntimes = 2;
    pc.t0 = 1.0f / 3.0f, pc.t1 = 2.0f / 3.0f;
    pc.near_z = 0.05f;
    pc.q_ab[3] = pc.q_prev[3] = 1.0f;
    pc.tan_[0] = pc.tan_[1] = 1.0f;
    uint32_t hud = 0;
    for (int i = 7; i < argc; i++)
    {
        const char *e = strchr(argv[i], '=');
        if (!e)
            continue;
        const std::string k(argv[i], e - argv[i]);
        const char *v = e + 1;
        if (k == "t0") pc.t0 = (float)atof(v);
        else if (k == "t1") pc.t1 = (float)atof(v);
        else if (k == "ntimes") pc.ntimes = (uint32_t)atoi(v);
        else if (k == "hud_mask") pc.hud_mask = (uint32_t)strtoul(v, nullptr, 16);
        else if (k == "near") pc.near_z = (float)atof(v);
        else if (k == "stab") pc.stab = (uint32_t)strtoul(v, nullptr, 16);
        else if (k == "hud") hud = (uint32_t)strtoul(v, nullptr, 16);
        else if (k == "q_ab") sscanf(v, "%f,%f,%f,%f", &pc.q_ab[0], &pc.q_ab[1], &pc.q_ab[2], &pc.q_ab[3]);
        else if (k == "q_prev") sscanf(v, "%f,%f,%f,%f", &pc.q_prev[0], &pc.q_prev[1], &pc.q_prev[2], &pc.q_prev[3]);
        else if (k == "tan") sscanf(v, "%f,%f", &pc.tan_[0], &pc.tan_[1]);
        else
        {
            fprintf(stderr, "unknown key %s\n", k.c_str());
            return 2;
        }
    }
    if (rw < 64 || rh < 36 || rw > RW || rh > RH)
        return 2;

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    VkInstance inst;
    CK(vkCreateInstance(&ici, nullptr, &inst));
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(inst, &n, nullptr);
    if (!n)
        return 1;
    std::vector<VkPhysicalDevice> pds(n);
    vkEnumeratePhysicalDevices(inst, &n, pds.data());
    pd = pds[0];
    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf.data());
    for (qfam = 0; qfam < qn && !(qf[qfam].queueFlags & VK_QUEUE_COMPUTE_BIT); qfam++)
        ;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = qfam;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkPhysicalDeviceFeatures feats{};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.pEnabledFeatures = &feats;
    CK(vkCreateDevice(pd, &dci, nullptr, &dev));
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = qfam;
    CK(vkCreateCommandPool(dev, &cpi, nullptr, &pool));
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 256},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 64;
    dpi.poolSizeCount = 3;
    dpi.pPoolSizes = ps;
    CK(vkCreateDescriptorPool(dev, &dpi, nullptr, &dpool));
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; /* mvfg.inc g_fg_sampler */
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    CK(vkCreateSampler(dev, &sci, nullptr, &sampler));

    const VkDescriptorType ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                           CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const int LEVELS = 9; /* mvfg.inc FG_LEVELS */
    const VkFormat H4F = VK_FORMAT_R16G16B16A16_SFLOAT;
    Img fa = make_img(VK_FORMAT_R8G8B8A8_UNORM, W4, H4, 4), fb = make_img(VK_FORMAT_R8G8B8A8_UNORM, W4, H4, 4);
    Img out[2] = {make_img(VK_FORMAT_R8G8B8A8_UNORM, W4, H4, 4), make_img(VK_FORMAT_R8G8B8A8_UNORM, W4, H4, 4)};
    Img dil = make_img(H4F, RW, RH, 8), stabz = make_img(VK_FORMAT_R32_SFLOAT, RW, RH, 4);
    Img h0 = make_img(VK_FORMAT_R32G32_SFLOAT, RW, RH, 8), h1 = make_img(VK_FORMAT_R32G32_SFLOAT, RW, RH, 8);
    Img lvl[2][LEVELS + 1];
    uint32_t lw[LEVELS + 1], lh[LEVELS + 1], cw[LEVELS + 1], ch[LEVELS + 1];
    for (int l = 0; l <= LEVELS; l++)
    {
        cw[l] = l == 0 ? RW : (cw[l - 1] + 1u) / 2u; /* the images': halved from the ring's size */
        ch[l] = l == 0 ? RH : (ch[l - 1] + 1u) / 2u;
        lw[l] = l == 0 ? rw : (lw[l - 1] + 1u) / 2u; /* the part used */
        lh[l] = l == 0 ? rh : (lh[l - 1] + 1u) / 2u;
        for (int h = 0; h < 2; h++)
        {
            lvl[h][l] = make_img(H4F, cw[l], ch[l], 8);
            to_general(lvl[h][l]);
        }
    }
    for (Img *im : {&fa, &fb, &out[0], &out[1], &dil, &stabz, &h0, &h1})
        to_general(*im);
    upload(fa, read_file(da + "/frame.words", (size_t)W4 * H4 * 4).data(), W4, H4);
    upload(fb, read_file(db + "/frame.words", (size_t)W4 * H4 * 4).data(), W4, H4);
    Buf snap = make_buf((size_t)RN * 8 * 3), keys = make_buf((size_t)RN * 4 * 2), tags = make_buf(64);
    const std::string dirs[2] = {da, db};
    for (uint32_t k = 0; k < 2; k++)
    {
        const std::vector<char> sn = read_file(dirs[k] + "/snap.bin", (size_t)rw * rh * 8);
        const uint32_t slot = (pc.seq - 1u + k) % 3u;
        for (uint32_t y = 0; y < rh; y++)
            memcpy((char *)snap.p + ((size_t)slot * RN + (size_t)y * RW) * 8, sn.data() + (size_t)y * rw * 8, (size_t)rw * 8);
        ((uint32_t *)tags.p)[slot] = pc.seq - 1u + k;
    }
    ((uint32_t *)tags.p)[3] = hud;

    Pass p1 = make_pass(spv + "/mvfgc1.spv", {SB, ST, SB, ST, ST, ST, ST, ST}, 104);
    Pass p2 = make_pass(spv + "/mvfgc2.spv", {ST, SB}, 104);
    Pass p3 = make_pass(spv + "/mvfgc3.spv", {ST, SB, ST, ST}, 104);
    Pass p4 = make_pass(spv + "/mvfgc4.spv", {ST, ST}, 104);
    Pass p5 = make_pass(spv + "/mvfgc5.spv", {ST, ST}, 104);
    Pass p6 = make_pass(spv + "/mvfgc6.spv", {CS, CS, ST, SB, SB, SB, ST}, 104);
    VkDescriptorSet s1 = make_set(p1, {{nullptr, &snap}, {&dil}, {nullptr, &keys}, {&lvl[0][0]}, {&lvl[1][0]}, {&h0}, {&h1}, {&stabz}});
    VkDescriptorSet s2 = make_set(p2, {{&dil}, {nullptr, &keys}});
    VkDescriptorSet s3 = make_set(p3, {{&dil}, {nullptr, &keys}, {&lvl[0][0]}, {&lvl[1][0]}});

    pc.rw = rw, pc.rh = rh;
    pc.sx = (float)W4 / (float)rw, pc.sy = (float)H4 / (float)rh;
    auto groups = [](uint32_t v) { return (v + 7u) / 8u; };
    VkCommandBuffer cb = begin();
    run(cb, p1, s1, &pc, 104, groups(rw), groups(rh));
    run(cb, p2, s2, &pc, 104, groups(rw), groups(rh));
    run(cb, p3, s3, &pc, 104, groups(rw), groups(rh));
    submit(cb);
    for (uint32_t h = 0; h < pc.ntimes; h++)
    {
        cb = begin();
        push_c c = pc;
        c.half_ = h;
        for (int l = 0; l < LEVELS; l++)
        {
            c.rw = lw[l], c.rh = lh[l], c.dw = lw[l + 1], c.dh = lh[l + 1];
            run(cb, p4, make_set(p4, {{&lvl[h][l]}, {&lvl[h][l + 1]}}), &c, 104, groups(lw[l + 1]), groups(lh[l + 1]));
        }
        for (int l = LEVELS - 1; l >= 0; l--)
        {
            c.rw = lw[l], c.rh = lh[l], c.dw = lw[l + 1], c.dh = lh[l + 1];
            run(cb, p5, make_set(p5, {{&lvl[h][l]}, {&lvl[h][l + 1]}}), &c, 104, groups(lw[l]), groups(lh[l]));
        }
        submit(cb);
    }
    for (uint32_t g = 0; g < pc.ntimes; g++)
    {
        cb = begin();
        push_c c = pc;
        c.t = g == 0 ? pc.t0 : pc.t1;
        c.half_ = g;
        VkDescriptorSet s6 = make_set(p6, {{&fa}, {&fb}, {&lvl[g][0]}, {nullptr, &keys}, {nullptr, &snap}, {nullptr, &tags}, {&out[g]}});
        const auto t0 = std::chrono::steady_clock::now();
        run(cb, p6, s6, &c, 104, groups(W4), groups(H4));
        submit(cb);
        fprintf(stderr, "resolve %u (t %.3f): %.0f ms\n", g, c.t,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        const std::vector<char> o = download(out[g], W4, H4), l0 = download(lvl[g][0], rw, rh);
        write_file(outp + (g ? ".gen1" : ".gen0"), o.data(), o.size());
        write_file(outp + (g ? ".lvl1" : ".lvl0"), l0.data(), l0.size());
        std::vector<uint32_t> kk((size_t)rw * rh);
        for (uint32_t y = 0; y < rh; y++)
            memcpy(&kk[(size_t)y * rw], (uint32_t *)keys.p + (size_t)g * RN + (size_t)y * RW, (size_t)rw * 4);
        write_file(outp + (g ? ".keys1" : ".keys0"), kk.data(), kk.size() * 4);
    }
    const std::vector<char> d = download(dil, rw, rh);
    write_file(outp + ".dil", d.data(), d.size());
    return 0;
}
