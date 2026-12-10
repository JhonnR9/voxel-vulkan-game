#version 450

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec4 v_curr_clip;
layout(location = 2) in vec4 v_prev_clip;
layout(location = 3) in vec3 v_normal;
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

layout(set = 0, binding = 1) uniform sampler2DArray albedo_array;

float hash_noise(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float value_noise(vec2 p) {
    vec2 cell = floor(p);
    vec2 local = fract(p);
    local = local * local * (3.0 - 2.0 * local);
    float a = hash_noise(cell);
    float b = hash_noise(cell + vec2(1.0, 0.0));
    float c = hash_noise(cell + vec2(0.0, 1.0));
    float d = hash_noise(cell + vec2(1.0, 1.0));
    return mix(mix(a, b, local.x), mix(c, d, local.x), local.y);
}

void main() {
    float time = ubo.fog_params.y;
    float daylight = ubo.sun_dir.w;

    vec2 base_uv = abs(v_normal.y) > 0.5
        ? v_world_pos.xz
        : vec2(v_world_pos.x + v_world_pos.z, -v_world_pos.y);
    vec2 flow_dir = abs(v_normal.y) > 0.5 ? vec2(0.08, 0.06) : vec2(0.0, 0.45);
    float distortion_noise = value_noise(base_uv * 1.7 + flow_dir * time);
    vec2 water_uv = base_uv + flow_dir * time + (distortion_noise - 0.5) * 0.03;

    float wave_noise = value_noise((base_uv + flow_dir * time) * 2.0);
    float wave_intensity = smoothstep(0.6, 0.9, wave_noise);

    float tex_luma = 1.0;
    int water_layer = int(ubo.extra_layers.y);
    if (water_layer >= 0) {
        tex_luma = texture(albedo_array, vec3(water_uv, float(water_layer))).r;
    }

    vec3 water_base = vec3(0.18, 0.42, 0.86) * mix(0.75, 1.22, tex_luma);
    float water_light = mix(0.08, 1.0, daylight);
    vec3 animated_water = (water_base + wave_intensity * vec3(0.14)) * water_light;

    float dist = length(v_world_pos - ubo.camera_pos.xyz);
    float fog_start = ubo.fog_color.w;
    float fog_end = ubo.fog_params.x;
    float fog_linear = clamp((dist - fog_start) / max(fog_end - fog_start, 1.0), 0.0, 1.0);
    float fog_factor = sqrt(fog_linear);
    vec3 final_rgb = mix(animated_water, ubo.fog_color.rgb, fog_factor);

    out_color = vec4(final_rgb, 0.72);
    vec2 curr_ndc = v_curr_clip.xy / v_curr_clip.w;
    vec2 prev_ndc = v_prev_clip.xy / v_prev_clip.w;
    vec2 motion = prev_ndc - curr_ndc;
    if (ubo.rt_params.z > 1.5) motion += ubo.jitter_params.xy;
    out_motion = motion * 0.5;
}
