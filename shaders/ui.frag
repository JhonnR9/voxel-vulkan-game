#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in ivec2 v_mode_layer;

layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D font_atlas;
layout(set = 0, binding = 1) uniform sampler2DArray block_array;

void main() {
    if (v_mode_layer.x == 1) {
        vec4 t = texture(font_atlas, v_uv);
        out_color = vec4(v_color.rgb * t.rgb, v_color.a * t.a);
    } else if (v_mode_layer.x == 2) {
        vec4 t = texture(block_array, vec3(v_uv, float(v_mode_layer.y)));
        out_color = vec4(t.rgb * v_color.rgb, t.a * v_color.a);
    } else {
        out_color = v_color;
    }
}
