    if (hole != 0.0)
    {
        // the history fill over MIRROR (the tree's 1-point fill): 1 point + 8 loads
        const vec2 qm = q0 + (mm + hole * (hole_d + 2.0) - ex) * dv;
        c = frame_at(disparity(qm) <= hole_cut ? qm : q);
        const vec4 hv = hist_at(hist_point(q0, ex, dv, mm, hole, hole_d), shown, hole_cut);
        c.rgb = mix(c.rgb, hv.rgb, hv.a);
    }
