    if (hole != 0.0)
    {
        // the history fill over cone-xl: the background seen at the far surface's hidden point in earlier frames
        // (history-fill.glsl), blended in by its confidence; cone-xl where it has nothing. 9 points + 8 loads
        const float m = mm + hole * (hole_d + 2.0), rad = min(0.8 * hole_d, 20.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                gf_tap(q0, ex, dv, m + rad * float(i), rad * length(dv) * float(j), hole_cut,
                       (i == 0 ? 2.0 : 1.0) * (j == 0 ? 2.0 : 1.0), sum, n);
        c = n > 0.0 ? sum / n : frame_at(q);
        const vec4 hv = hist_at(hist_point(q0, ex, dv, mm, hole, hole_d), shown, hole_cut);
        c.rgb = mix(c.rgb, hv.rgb, hv.a);
    }
