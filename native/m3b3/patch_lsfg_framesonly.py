#!/usr/bin/env python3
"""patch_lsfg_framesonly.py - the game MVFG (2026-12-08): a backend without LSFG's passes.

The motion-vector generator and the VR output use only the backend's images (the 3-frame ring, the output images) and
its frame count; LSFG's shaders come from the player's Lossless.dll, and compiling its passes took ~7 s of the start
(console 2026-12-08, startup_stamp). Backend::Create with no shader modules now makes those images only:
  - lsfg_chain: LsfgChain(..., frames_only) stops after the frame ring and the null image (no passes, no pipelines);
  - lsfg_backend: Create takes empty modules as frames only (no shader check, no chain targets); LsfgReady() says
    whether LSFG's passes exist; Record() without them only moves the frame count on (as Advance) and says no frame.
Run on the /tmp work copy after patch_lsfg_mvfg.py (setup.sh, G6_MVFG=1). Anchors must match exactly once.
"""
import sys

TAG = "the game frames-only"
S = "/tmp/lsfg-src/"


def patch(name, subs):
    path = S + name
    text = open(path).read()
    if TAG in text:
        print(f"{path}: already patched")
        return
    for old, new in subs:
        n = text.count(old)
        if n != 1:
            sys.exit(f"FAIL {path}: anchor matched {n}x:\n{old[:200]}")
        text = text.replace(old, new)
    open(path, "w").write(text)
    print(f"patched {path} ({len(subs)} edits)")


patch("lsfg_chain.h", [
    ("    LsfgChain(const Device& device, const LsfgShaders& shaders,\n"
     "              VkExtent2D extent, VkFormat format, f32 flow_scale);",
     "    /* " + TAG + ": frames_only = the input frames and the null image, none of the passes */\n"
     "    LsfgChain(const Device& device, const LsfgShaders& shaders,\n"
     "              VkExtent2D extent, VkFormat format, f32 flow_scale, bool frames_only = false);"),
])

patch("lsfg_chain.cpp", [
    ("                     f32 flow_scale)\n",
     "                     f32 flow_scale, bool frames_only)\n"),
    ("    LsfgDescriptorWriter::SetNullView(null_image.View());\n",
     "    LsfgDescriptorWriter::SetNullView(null_image.View());\n"
     "    if (frames_only) /* " + TAG + " */\n"
     "        return;\n"),
])

patch("lsfg_backend.h", [
    ("\tu64 Advance() { m_frames++; return m_count++; }",
     "\tu64 Advance() { m_frames++; return m_count++; }\n"
     "\t/* " + TAG + ": LSFG's passes exist (Create had the shader modules); without them only the images do */\n"
     "\tbool LsfgReady() const { return m_lsfg; }"),
    ("\tstd::unique_ptr<LsfgShaders> m_shaders;",
     "\tstd::unique_ptr<LsfgShaders> m_shaders;\n"
     "\tbool m_lsfg = false;"),
])

patch("lsfg_backend.cpp", [
    ("\tm_shaders = std::make_unique<LsfgShaders>(m_device, wide ? retyped : modules);\n"
     "\tif (!m_shaders->IsValid())\n",
     "\t/* " + TAG + ": no modules = the images only (the motion-vector generator's), none of LSFG's passes */\n"
     "\tconst bool frames_only = modules.empty();\n"
     "\tm_shaders = std::make_unique<LsfgShaders>(m_device, wide ? retyped : modules);\n"
     "\tif (!frames_only && !m_shaders->IsValid())\n"),
    ("\tm_chain = std::make_unique<LsfgChain>(m_device, *m_shaders, extent, frame_format, flow_scale);\n",
     "\tm_chain = std::make_unique<LsfgChain>(m_device, *m_shaders, extent, frame_format, flow_scale, frames_only);\n"),
    ("\tif (m_device.Ok())\n\t\tfor (u32 t = 0; t < 2; ++t)\n",
     "\tif (m_device.Ok() && !frames_only)\n\t\tfor (u32 t = 0; t < 2; ++t)\n"),
    ("\tm_flow_scale = flow_scale;\n\tm_count = 0;\n\treturn true;\n",
     "\tm_flow_scale = flow_scale;\n\tm_count = 0;\n\tm_lsfg = !frames_only;\n\treturn true;\n"),
    ("\tm_shaders.reset();\n\tm_width = m_height = 0;\n",
     "\tm_shaders.reset();\n\tm_lsfg = false;\n\tm_width = m_height = 0;\n"),
    ("bool Backend::Record(VkCommandBuffer cmd, u32 gens, u32 target)\n{\n\tif (!m_chain)\n",
     "bool Backend::Record(VkCommandBuffer cmd, u32 gens, u32 target)\n{\n"
     "\tif (m_chain && !m_lsfg) /* " + TAG + ": the next ring image, no passes */\n"
     "\t{\n\t\tAdvance();\n\t\treturn false;\n\t}\n"
     "\tif (!m_chain)\n"),
])
