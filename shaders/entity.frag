#version 450

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec4 v_tint;
layout(location = 4) in vec4 v_curr_clip;
layout(location = 5) in vec4 v_prev_clip;

layout(location = 0) out vec4 out_color;
layout(location = 1) out vec2 out_motion;

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 view_proj;
    mat4 inv_view_proj;
    mat4 light_view_proj;
    mat4 prev_view_proj;
    vec4 jitter_params;
    vec4 camera_pos;
    vec4 sun_dir;
    vec4 sun_color;
    vec4 moon_dir;
    vec4 moon_color;
    vec4 ambient_color;
    vec4 fog_color;
    vec4 fog_params;
    vec4 ore_layers;
    vec4 shadow_params;
    vec4 rt_params;
    vec4 torch_positions[16];
    vec4 extra_layers;
} ubo;

layout(set = 0, binding = 2) uniform sampler2DShadow shadow_map;
layout(set = 1, binding = 0) uniform sampler2D entity_tex;

float compute_shadow(vec3 world_pos, vec3 normal, float ndotl) {
    if (ubo.shadow_params.y < 0.5) return 1.0;
    float normal_offset = mix(0.22, 0.08, ndotl);
    vec4 light_clip = ubo.light_view_proj * vec4(world_pos + normal * normal_offset, 1.0);
    vec3 proj = light_clip.xyz / light_clip.w;
    proj.xy = proj.xy * 0.5 + 0.5;
    if (proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0 || proj.z < 0.0 || proj.z > 1.0) {
        return 1.0;
    }
    float bias = max(0.00065 * (1.0 - ndotl), 0.00028);
    float ref_depth = proj.z - bias;
    float texel = ubo.shadow_params.x;
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            shadow += texture(shadow_map, vec3(proj.xy + vec2(x, y) * texel, ref_depth));
        }
    }
    shadow /= 9.0;
    float dist_cam = length(world_pos - ubo.camera_pos.xyz);
    float fade = smoothstep(ubo.shadow_params.z * 0.90, ubo.shadow_params.z, dist_cam);
    return mix(shadow, 1.0, fade);
}

void main() {
    vec4 tex = texture(entity_tex, v_uv);
    if (tex.a < 0.005) discard;

    vec2 curr_ndc = v_curr_clip.xy / v_curr_clip.w;
    vec2 prev_ndc = v_prev_clip.xy / v_prev_clip.w;
    vec2 motion = prev_ndc - curr_ndc;
    if (ubo.rt_params.z > 1.5) motion += ubo.jitter_params.xy;
    out_motion = motion * 0.5;

    float dist = length(v_world_pos - ubo.camera_pos.xyz);
    float fog_start = ubo.fog_color.w;
    float fog_end = ubo.fog_params.x;
    float fog_linear = clamp((dist - fog_start) / max(fog_end - fog_start, 1.0), 0.0, 1.0);
    float fog_factor = sqrt(fog_linear);
    if (fog_factor >= 0.995) {
        out_color = vec4(ubo.fog_color.rgb, 1.0);
        return;
    }

    vec3 albedo = tex.rgb * v_tint.rgb;
    vec3 N = normalize(v_normal);
    vec3 sun_d = normalize(ubo.sun_dir.xyz);
    vec3 moon_d = normalize(ubo.moon_dir.xyz);

    float sun_dot = dot(N, sun_d);
    float moon_dot = dot(N, moon_d);
    float sun_ndotl = max(sun_dot, 0.0);
    float moon_ndotl = max(moon_dot, 0.0);
    float sun_wrap = clamp((sun_dot + 0.18) / 1.18, 0.0, 1.0);
    float moon_wrap = clamp((moon_dot + 0.12) / 1.12, 0.0, 1.0);
    float sun_diffuse = mix(sun_wrap, sun_ndotl, 0.78) * 0.75;
    float moon_diffuse = mix(moon_wrap, moon_ndotl, 0.82);

    float sun_shadow = 1.0;
    if (ubo.shadow_params.y > 0.5 && ubo.sun_color.w > 0.01) {
        sun_shadow = (sun_ndotl > 0.0) ? compute_shadow(v_world_pos, N, sun_ndotl) : 0.0;
    }

    vec3 direct_light = ubo.sun_color.rgb * (sun_diffuse * ubo.sun_color.w * sun_shadow) +
                        ubo.moon_color.rgb * (moon_diffuse * ubo.moon_color.w);
    vec3 ambient = ubo.ambient_color.rgb * ubo.ambient_color.w;

    vec3 torch_light = vec3(0.0);
    int tcount = int(ubo.ore_layers.w);
    for (int i = 0; i < tcount; ++i) {
        vec3 to_light = ubo.torch_positions[i].xyz - v_world_pos;
        float d = length(to_light);
        float radius = ubo.torch_positions[i].w > 0.0 ? ubo.torch_positions[i].w : 14.0;
        if (d < radius) {
            float att = clamp(1.0 - d / radius, 0.0, 1.0);
            att = att * att;
            float ndotl = max(dot(N, to_light / max(d, 0.001)), 0.30);
            torch_light += vec3(1.0, 0.74, 0.40) * (att * ndotl * 1.25);
        }
    }

    vec3 lit = albedo * (ambient + direct_light + torch_light);
    lit = mix(lit, ubo.fog_color.rgb, fog_factor);
    out_color = vec4(lit, 1.0);
}
