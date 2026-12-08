#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 0) out vec4 v_curr_clip;
layout(location = 1) out vec4 v_prev_clip;
layout(location = 2) out vec4 v_color;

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
} ubo;

layout(push_constant) uniform OutlinePush {
    vec4 block_pos;
    vec4 color;
} pc;

void main() {
    vec3 wp = (pc.block_pos.w > 1.001)
        ? (in_pos * pc.block_pos.w - vec3((pc.block_pos.w - 1.0) * 0.5) + pc.block_pos.xyz)
        : (in_pos + pc.block_pos.xyz);
    vec4 clip = ubo.view_proj * vec4(wp, 1.0);
    v_curr_clip = clip;
    v_prev_clip = ubo.prev_view_proj * vec4(wp, 1.0);
    v_color = pc.color;
    gl_Position = clip;
}
