#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec4 v_tint;
layout(location = 4) out vec4 v_curr_clip;
layout(location = 5) out vec4 v_prev_clip;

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

layout(push_constant) uniform EntityPush {
    mat4 model;
    vec4 tint;
} pc;

void main() {
    vec4 wp = pc.model * vec4(in_pos, 1.0);
    v_world_pos = wp.xyz;
    v_normal = normalize(mat3(pc.model) * in_normal);
    v_uv = in_uv;
    v_tint = pc.tint;
    vec4 clip = ubo.view_proj * wp;
    v_curr_clip = vec4(clip.xy - ubo.jitter_params.xy * clip.w, clip.zw);
    v_prev_clip = ubo.prev_view_proj * wp;
    gl_Position = clip;
}
