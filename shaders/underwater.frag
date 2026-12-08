#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D upscaled_color;
layout(push_constant) uniform PostPush {
    float time;
    float underwater_amount;
} pc;

void main() {
    vec2 uv = v_uv;
    if (pc.underwater_amount > 0.001) {
        vec2 wave = vec2(
            sin(uv.y * 34.0 + pc.time * 1.7),
            cos(uv.x * 27.0 + pc.time * 1.2)
        ) * 0.0018 * pc.underwater_amount;
        uv = clamp(uv + wave, 0.0, 1.0);
    }

    vec3 scene = texture(upscaled_color, uv).rgb;

    if (pc.underwater_amount > 0.001) {
        float lum = dot(scene, vec3(0.299, 0.587, 0.114));
        vec3 muted = mix(vec3(lum), scene, 0.78);
        vec3 uw = muted * vec3(0.48, 0.82, 0.96) + vec3(0.0, 0.035, 0.065);
        scene = mix(scene, uw, pc.underwater_amount);
    }
    out_color = vec4(scene, 1.0);
}
