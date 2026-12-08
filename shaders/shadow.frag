#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in int v_layer;

layout(set = 0, binding = 1) uniform sampler2DArray albedo_array;

void main() {
    vec2 block_uv = v_uv;
    if (v_layer == 0) {
        block_uv = fract(v_uv);
        block_uv.y = mix(1.5 / 32.0, 31.5 / 32.0, block_uv.y);
        block_uv.x = mix(0.5 / 32.0, 31.5 / 32.0, block_uv.x);
    }
    float a = texture(albedo_array, vec3(block_uv, float(v_layer))).a;
    if (a < 0.5) discard;
}
