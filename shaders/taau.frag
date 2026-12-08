#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D scene_color;
layout(set = 0, binding = 1) uniform sampler2D motion_vectors;
layout(set = 0, binding = 2) uniform sampler2D history_color;

layout(push_constant) uniform TaauPush {
    float scale_x;
    float scale_y;
    float texel_x;
    float texel_y;
    int fsr_mode;
    int reset_history;
} pc;

vec3 rgb_to_ycocg(vec3 c) {
    float y  =  0.25 * c.r + 0.50 * c.g + 0.25 * c.b;
    float co =  0.50 * c.r - 0.50 * c.b;
    float cg = -0.25 * c.r + 0.50 * c.g - 0.25 * c.b;
    return vec3(y, co, cg);
}

vec3 ycocg_to_rgb(vec3 c) {
    float t  = c.x - c.z;
    float r  = t + c.y;
    float g  = c.x + c.z;
    float b  = t - c.y;
    return clamp(vec3(r, g, b), 0.0, 1.0);
}

vec2 to_scene_uv(vec2 uv) {
    vec2 max_uv = vec2(max(0.0, pc.scale_x - pc.texel_x * 0.5),
                       max(0.0, pc.scale_y - pc.texel_y * 0.5));
    return clamp(uv * vec2(pc.scale_x, pc.scale_y), vec2(0.0), max_uv);
}

vec3 sample_scene(vec2 suv) {
    vec2 max_uv = vec2(max(0.0, pc.scale_x - pc.texel_x * 0.5),
                       max(0.0, pc.scale_y - pc.texel_y * 0.5));
    return texture(scene_color, clamp(suv, vec2(0.0), max_uv)).rgb;
}

void main() {
    vec2 suv = to_scene_uv(v_uv);
    vec3 curr = sample_scene(suv);

    if (pc.fsr_mode == 0) {
        out_color = vec4(curr, 1.0);
        return;
    }

    vec2 d = vec2(pc.texel_x, pc.texel_y);
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 nb_min = vec3(1.0);
    vec3 nb_max = vec3(0.0);
    vec3 n_col = curr, s_col = curr, w_col = curr, e_col = curr;

    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec3 c = sample_scene(suv + vec2(float(x), float(y)) * d);
            if (x == 0 && y == -1) n_col = c;
            if (x == 0 && y ==  1) s_col = c;
            if (x == -1 && y == 0) w_col = c;
            if (x ==  1 && y == 0) e_col = c;
            nb_min = min(nb_min, c);
            nb_max = max(nb_max, c);
            vec3 ycc = rgb_to_ycocg(c);
            m1 += ycc;
            m2 += ycc * ycc;
        }
    }

    vec3 mean = m1 / 9.0;
    vec3 stddev = sqrt(max(m2 / 9.0 - mean * mean, vec3(0.0)));
    float gamma = 1.25;
    vec3 clip_min = mean - stddev * gamma;
    vec3 clip_max = mean + stddev * gamma;

    vec2 motion = texture(motion_vectors, suv).rg;
    vec2 hist_uv = v_uv + motion;

    vec3 resolved = curr;
    if (pc.reset_history == 0 &&
        hist_uv.x >= 0.0 && hist_uv.x <= 1.0 &&
        hist_uv.y >= 0.0 && hist_uv.y <= 1.0) {
        vec3 hist = texture(history_color, hist_uv).rgb;
        vec3 hist_ycc = clamp(rgb_to_ycocg(hist), clip_min, clip_max);
        vec3 hist_clipped = ycocg_to_rgb(hist_ycc);

        float vel_len = length(motion) * 64.0;
        float alpha = mix((pc.fsr_mode == 1) ? 0.12 : 0.16, 0.35, clamp(vel_len, 0.0, 1.0));
        resolved = mix(hist_clipped, curr, alpha);
    }

    // Subtle safe RCAS sharpening
    vec3 mn = min(resolved, min(min(n_col, s_col), min(w_col, e_col)));
    vec3 mx = max(resolved, max(max(n_col, s_col), max(w_col, e_col)));
    vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0);
    float sharp = (pc.fsr_mode == 1) ? 0.08 : 0.12;
    vec3 weight = -sharp * sqrt(amp);
    vec3 sharp_res = (resolved + (n_col + s_col + w_col + e_col) * weight) / (1.0 + 4.0 * weight);
    out_color = vec4(clamp(sharp_res, mn, mx), 1.0);
}
