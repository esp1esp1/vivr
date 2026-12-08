    if (hole != 0.0)
    {
        // hist-cone with the history clamped (YCoCg) to the box of cone-xl's far-surface taps, widened by a quarter
        // of its size + 2 levels (SuperDepth3D's neighbourhood clamp): limits ghosting where the history went wrong,
        // and also what it can bring that the visible far surface lacks. 9 points + 8 loads
        const float m = mm + hole * (hole_d + 2.0), rad = min(0.8 * hole_d, 20.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        vec3 lo = vec3(1e9), hi = vec3(-1e9);
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                gf_tap_box(q0, ex, dv, m + rad * float(i), rad * length(dv) * float(j), hole_cut,
                           (i == 0 ? 2.0 : 1.0) * (j == 0 ? 2.0 : 1.0), sum, n, lo, hi);
        c = n > 0.0 ? sum / n : frame_at(q);
        const vec4 hv = hist_at(hist_point(q0, ex, dv, mm, hole, hole_d), shown, hole_cut);
        const vec3 pad = 0.25 * (hi - lo) + 2.0 / 255.0;
        const vec3 hc = n > 0.0 ? from_ycocg(clamp(to_ycocg(hv.rgb), lo - pad, hi + pad)) : hv.rgb;
        c.rgb = mix(c.rgb, hc, hv.a);
    }
