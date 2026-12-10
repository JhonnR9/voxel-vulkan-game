#version 460
#extension GL_EXT_ray_query : enable
#extension GL_EXT_buffer_reference : enable
#extension GL_EXT_scalar_block_layout : enable
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : enable

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec4 v_color;
layout(location = 4) flat in int v_layer;
layout(location = 5) in vec4 v_curr_clip;
layout(location = 6) in vec4 v_prev_clip;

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
    vec4 shadow_params; // x = texel_size, y = shadow_enabled, z = shadow_dist
    vec4 rt_params;     // x = rt_shadows, y = rt_reflections, z = fsr_mode, w = render_scale
    vec4 torch_positions[16];
    vec4 extra_layers;
} ubo;

layout(set = 0, binding = 1) uniform sampler2DArray albedo_array;
layout(set = 0, binding = 2) uniform sampler2DShadow shadow_map;
layout(set = 0, binding = 3) uniform accelerationStructureEXT top_level_as;

struct RTVertex {
    vec3 pos;
    uint packed_normal;
    uint packed_color;
    uint uv_layer;
};

layout(buffer_reference, scalar) readonly buffer VertexArray { RTVertex v[]; };
layout(buffer_reference, scalar) readonly buffer IndexArray { uint idx[]; };

struct ChunkRTAddr {
    uint64_t vb;
    uint64_t ib;
};

layout(set = 0, binding = 4, std430) readonly buffer ChunkRTBuffer {
    ChunkRTAddr chunks[];
} rt_chunks;

float compute_shadow_map(vec3 world_pos, vec3 normal, float ndotl) {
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
    float dist_cam = length(world_pos - ubo.camera_pos.xyz);
    shadow /= 9.0;
    float far_texel = texel * 1.75;
    float far_shadow = 0.0;
    far_shadow += texture(shadow_map, vec3(proj.xy + vec2(-far_texel, -far_texel), ref_depth));
    far_shadow += texture(shadow_map, vec3(proj.xy + vec2( far_texel, -far_texel), ref_depth));
    far_shadow += texture(shadow_map, vec3(proj.xy + vec2(-far_texel,  far_texel), ref_depth));
    far_shadow += texture(shadow_map, vec3(proj.xy + vec2( far_texel,  far_texel), ref_depth));
    far_shadow *= 0.25;
    float lod_blend = smoothstep(ubo.shadow_params.z * 0.45, ubo.shadow_params.z * 0.72, dist_cam);
    shadow = mix(shadow, far_shadow, lod_blend);
    float fade = smoothstep(ubo.shadow_params.z * 0.90, ubo.shadow_params.z, dist_cam);
    return mix(shadow, 1.0, fade);
}

float trace_rt_shadow(vec3 origin, vec3 dir) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(
        rq, top_level_as,
        gl_RayFlagsTerminateOnFirstHitEXT,
        0xFF, origin, 0.03, dir, 110.0);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint inst_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            uint prim_id = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
            vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);

            ChunkRTAddr addr = rt_chunks.chunks[inst_id];
            IndexArray ib = IndexArray(addr.ib);
            VertexArray vb = VertexArray(addr.vb);

            uint i0 = ib.idx[prim_id * 3u + 0u];
            uint i1 = ib.idx[prim_id * 3u + 1u];
            uint i2 = ib.idx[prim_id * 3u + 2u];

            uint p0 = vb.v[i0].uv_layer;
            uint p1 = vb.v[i1].uv_layer;
            uint p2 = vb.v[i2].uv_layer;
            int layer = int(p0 >> 16u);
            vec2 uv0 = vec2(float(p0 & 0xFFu), float((p0 >> 8u) & 0xFFu));
            vec2 uv1 = vec2(float(p1 & 0xFFu), float((p1 >> 8u) & 0xFFu));
            vec2 uv2 = vec2(float(p2 & 0xFFu), float((p2 >> 8u) & 0xFFu));
            vec2 uv = uv0 * (1.0 - bary.x - bary.y) + uv1 * bary.x + uv2 * bary.y;
            if (layer == 0) {
                uv = fract(uv);
                uv.y = mix(1.5 / 32.0, 31.5 / 32.0, uv.y);
                uv.x = mix(0.5 / 32.0, 31.5 / 32.0, uv.x);
            }
            float alpha = textureLod(albedo_array, vec3(uv, float(layer)), 0.0).a;
            if (alpha >= 0.5) {
                rayQueryConfirmIntersectionEXT(rq);
            }
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        return 0.0;
    }
    return 1.0;
}

float trace_rt_ao(vec3 origin, vec3 N, vec2 frag_xy) {
    vec3 up = abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, N));
    vec3 B = cross(N, T);

    float t_off = (ubo.rt_params.z > 0.5) ? float(int(ubo.jitter_params.z) & 15) * 5.588238 : 0.0;
    float ign = fract(52.9829189 * fract(dot(frag_xy + t_off, vec2(0.06711056, 0.00583715))));
    float angle = ign * 6.2831853;

    const int NUM_RAYS = 8;
    const float GOLDEN_ANGLE = 2.39996323;
    const float max_dist = 1.85;

    float occ = 0.0;
    for (int i = 0; i < NUM_RAYS; ++i) {
        float fi = float(i) + 0.5;
        float r = sqrt(fi / float(NUM_RAYS));
        float z = sqrt(max(0.0, 1.0 - r * r));
        float theta = angle + fi * GOLDEN_ANGLE;
        vec3 ray_dir = normalize(T * (r * cos(theta)) + B * (r * sin(theta)) + N * z);

        rayQueryEXT rq;
        rayQueryInitializeEXT(
            rq, top_level_as,
            gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
            0xFF, origin, 0.015, ray_dir, max_dist);
        while (rayQueryProceedEXT(rq)) {}
        if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
            float hit_t = rayQueryGetIntersectionTEXT(rq, true);
            occ += 1.0 - smoothstep(0.0, max_dist, hit_t);
        }
    }
    return clamp(1.0 - (occ / float(NUM_RAYS)) * 0.78, 0.22, 1.0);
}

void main() {
    vec2 block_uv = v_uv;
    vec2 uv_dx = dFdx(v_uv);
    vec2 uv_dy = dFdy(v_uv);
    if (v_layer == 0) {
        block_uv = fract(v_uv);
        block_uv.y = mix(1.5 / 32.0, 31.5 / 32.0, block_uv.y);
        block_uv.x = mix(0.5 / 32.0, 31.5 / 32.0, block_uv.x);
        uv_dx *= vec2(31.0, 30.0) / 32.0;
        uv_dy *= vec2(31.0, 30.0) / 32.0;
    }

    vec4 tex = textureGrad(albedo_array, vec3(block_uv, float(v_layer)), uv_dx, uv_dy);
    if (tex.a < 0.5) discard;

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

    vec3 albedo = tex.rgb * v_color.rgb;
    float ao = mix(1.0, clamp(v_color.a, 0.0, 1.0), 0.45);
    vec3 N = normalize(v_normal);
    if (ubo.shadow_params.w > 0.5 && dist < 36.0) {
        float rtao = trace_rt_ao(v_world_pos + N * 0.015, N, gl_FragCoord.xy);
        float ao_fade = 1.0 - smoothstep(26.0, 36.0, dist);
        ao = mix(ao, rtao, ao_fade);
    }

    vec3 sun_d = normalize(ubo.sun_dir.xyz);
    vec3 moon_d = normalize(ubo.moon_dir.xyz);

    float sun_dot = dot(N, sun_d);
    float moon_dot = dot(N, moon_d);
    float sun_ndotl = max(sun_dot, 0.0);
    float moon_ndotl = max(moon_dot, 0.0);
    // Match the regular path with a soft, continuous diffuse response.
    float sun_wrap = clamp((sun_dot + 0.18) / 1.18, 0.0, 1.0);
    float moon_wrap = clamp((moon_dot + 0.12) / 1.12, 0.0, 1.0);
    float sun_diffuse = mix(sun_wrap, sun_ndotl, 0.78) * 0.72;
    float moon_diffuse = mix(moon_wrap, moon_ndotl, 0.82);

    float sun_shadow = 1.0;
    if (ubo.shadow_params.y > 0.5 && ubo.sun_color.w > 0.01) {
        if (sun_ndotl <= 0.0) {
            sun_shadow = 0.0;
        } else if (ubo.rt_params.x > 0.5) {
            if (dist < min(72.0, fog_end)) {
                sun_shadow = trace_rt_shadow(v_world_pos + N * 0.03, sun_d);
            } else if (dist < fog_end) {
                // Keep distant coverage inexpensive with the filtered shadow map.
                sun_shadow = compute_shadow_map(v_world_pos, N, sun_ndotl);
            }
        } else {
            sun_shadow = compute_shadow_map(v_world_pos, N, sun_ndotl);
        }
    }

    vec3 direct_light = ubo.sun_color.rgb * (sun_diffuse * ubo.sun_color.w * sun_shadow) +
                        ubo.moon_color.rgb * (moon_diffuse * ubo.moon_color.w);
    vec3 ambient = ubo.ambient_color.rgb * ubo.ambient_color.w;

    // Torch & lava point lights
    vec3 torch_light = vec3(0.0);
    int tcount = int(ubo.ore_layers.w);
    for (int i = 0; i < tcount; ++i) {
        vec3 to_light = ubo.torch_positions[i].xyz - v_world_pos;
        float tdist = length(to_light);
        float radius = ubo.torch_positions[i].w > 0.0 ? ubo.torch_positions[i].w : 14.0;
        if (tdist < radius) {
            float att = clamp(1.0 - tdist / radius, 0.0, 1.0);
            att = att * att;
            float ndotl = max(dot(N, to_light / max(tdist, 0.001)), 0.30);
            torch_light += vec3(1.0, 0.74, 0.40) * (att * ndotl * 1.25);
        }
    }
    float max_tl = max(torch_light.r, max(torch_light.g, torch_light.b));
    if (max_tl > 0.0001) {
        torch_light /= (1.0 + max_tl * 0.65);
    }

    vec3 emission = vec3(0.0);
    if (v_layer == int(ubo.ore_layers.z)) {
        emission = tex.rgb * smoothstep(0.35, 0.7, tex.r) * 2.0;
    } else if (v_layer == int(ubo.ore_layers.x)) {
        float inclusion = smoothstep(0.045, 0.16, tex.r - tex.b);
        emission = tex.rgb * inclusion * 0.65;
    } else if (v_layer == int(ubo.ore_layers.y)) {
        float inclusion = smoothstep(0.025, 0.15, min(tex.g, tex.b) - tex.r);
        emission = tex.rgb * inclusion * 1.25;
    } else if (v_layer == int(ubo.extra_layers.x) && int(ubo.extra_layers.x) >= 0) {
        float pulse = 0.85 + 0.15 * sin(ubo.fog_params.y * 2.2 + v_world_pos.x * 0.65 + v_world_pos.z * 0.65);
        vec3 lava_lit = tex.rgb * (0.68 * pulse);
        vec3 lava_final = mix(lava_lit, ubo.fog_color.rgb, fog_factor);
        out_color = vec4(lava_final, 1.0);
        return;
    }

    vec3 lit = albedo * (ambient * ao + direct_light * mix(1.0, ao, 0.25) + torch_light) + emission;
    vec3 final_rgb = mix(lit, ubo.fog_color.rgb, fog_factor);

    out_color = vec4(final_rgb, 1.0);
}
