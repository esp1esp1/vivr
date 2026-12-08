    if (hole != 0.0)
    {
        // diagnostic: the history alone, magenta where it has nothing (its coverage of the gaps)
        const vec4 hv = hist_at(hist_point(q0, ex, dv, mm, hole, hole_d), shown, hole_cut);
        c = hv.a > 0.0 ? vec4(hv.rgb, 1.0) : vec4(1.0, 0.0, 1.0, 1.0);
    }
