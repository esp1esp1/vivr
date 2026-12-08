// the history fill (history.comp, docs/vr-gapfill.md "History fill"): the background the game frame showed at a
// place in earlier frames, moved along with its motion, in render texels (every hs-th; hs from the image's size, the
// replay allocates it exactly). rgb, a = age in frames; histz its reversed-Z depth
layout(set = 0, binding = 12, rgba16f) uniform readonly image2D hist;
layout(set = 0, binding = 13, r32f) uniform readonly image2D histz;
const float HIST_AGE_MAX = 30.0; // history.comp's age_max (replay.py HIST_AGE_MAX)
// the history at 4K point q where it holds a surface at the gap's far surface's disparity (far_d; within a quarter of
// the step to the nearer surface, cut = their midpoint), seen in an earlier frame (age 0 is the frame itself: at a
// hidden point that is the edge's own pixel, the nearer surface's colour anti-aliased in): rgb, a = confidence
// (bilinear coverage x (1 - age / max)). 8 loads
vec4 hist_at(vec2 q, float far_d, float cut)
{
    const ivec2 hsz = imageSize(hist);
    const float hs = float((pc.rw + uint(hsz.x) - 1u) / uint(hsz.x));
    const vec2 g = q / (vec2(pc.sx, pc.sy) * hs) - 0.5;
    const ivec2 i0 = ivec2(floor(g));
    const vec2 f = g - vec2(i0);
    const float tol = 0.5 * (cut - far_d) + 1.0;
    vec3 sum = vec3(0.0);
    float n = 0.0, conf = 0.0;
    for (int j = 0; j < 4; ++j)
    {
        const ivec2 t = clamp(i0 + ivec2(j & 1, j >> 1), ivec2(0), hsz - 1);
        const vec4 v = imageLoad(hist, t);
        const float dz = imageLoad(histz, t).x;
        const float dp = dz > 0.0 ? min(pc.k * dz / pc.near_z, pc.cap) : 0.0;
        const float w = ((j & 1) != 0 ? f.x : 1.0 - f.x) * ((j >> 1) != 0 ? f.y : 1.0 - f.y);
        const float k = v.a >= 1.0 && v.a < HIST_AGE_MAX && dp <= cut && abs(dp - far_d) <= tol ? w : 0.0;
        sum += v.rgb * k;
        n += k;
        conf += k * (1.0 - v.a / HIST_AGE_MAX);
    }
    return n > 0.0 ? vec4(sum / n, conf) : vec4(0.0);
}
// the far surface's own hidden point of a gap pixel (eye px along the baseline -> 4K): the edge mm, hole_d back
// behind it (the mirror's sample reflected)
vec2 hist_point(vec2 q0, float ex, vec2 dv, float mm, float hole, float hole_d)
{
    return q0 + (mm - hole * hole_d - ex) * dv;
}
// YCoCg, for the neighbourhood clamp
vec3 to_ycocg(vec3 c) { return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b); }
vec3 from_ycocg(vec3 y) { return vec3(y.x + y.y - y.z, y.x + y.z, y.x - y.y - y.z); }
// gf_tap that also widens a YCoCg box over the taps it keeps
void gf_tap_box(vec2 q0, float ex, vec2 dv, float m, float r, float cut, float w, inout vec4 sum, inout float n,
                inout vec3 lo, inout vec3 hi)
{
    const vec2 qs = q0 + (m - ex) * dv + r * (vec2(-dv.y, dv.x) / length(dv));
    const bool on = imageLoad(dmap, texel_at(qs)).x <= cut;
    const vec4 c = frame_at(qs);
    const vec3 y = to_ycocg(c.rgb);
    lo = on ? min(lo, y) : lo;
    hi = on ? max(hi, y) : hi;
    sum += c * (on ? w : 0.0);
    n += on ? w : 0.0;
}
