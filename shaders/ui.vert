#version 450

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
layout(location = 3) in ivec2 in_mode_layer; // x = mode (0=solid, 1=font_tex, 2=block_array), y = layer

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) flat out ivec2 v_mode_layer;

layout(push_constant) uniform UIPush {
    vec2 screen_size;
} pc;

void main() {
    vec2 ndc = (in_pos / pc.screen_size) * 2.0 - 1.0;
    v_uv = in_uv;
    v_color = in_color;
    v_mode_layer = in_mode_layer;
    gl_Position = vec4(ndc, 0.0, 1.0);
}
