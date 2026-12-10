#version 450

layout(location = 0) in vec4 v_curr_clip;
layout(location = 1) in vec4 v_prev_clip;
layout(location = 2) in vec4 v_color;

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

void main() {
    out_color = v_color;
    vec2 curr_ndc = v_curr_clip.xy / v_curr_clip.w;
    vec2 prev_ndc = v_prev_clip.xy / v_prev_clip.w;
    vec2 motion = prev_ndc - curr_ndc;
    if (ubo.rt_params.z > 1.5) motion += ubo.jitter_params.xy;
    out_motion = motion * 0.5;
}
