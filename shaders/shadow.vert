#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec4 in_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in uint in_uv_layer;

layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out int v_layer;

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

layout(push_constant) uniform ChunkPush {
    vec4 chunk_offset;
} pc;

void main() {
    vec3 wp = in_pos + pc.chunk_offset.xyz;
    v_uv = vec2(float(in_uv_layer & 0xFFu), float((in_uv_layer >> 8u) & 0xFFu));
    v_layer = int(in_uv_layer >> 16u);
    gl_Position = ubo.light_view_proj * vec4(wp, 1.0);
}
