#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D upscaled_color;
layout(push_constant) uniform PostPush {
    float time;
    float underwater_amount;
    float hdr_exposure;
    float sharpness;
} pc;

// ACES-inspired filmic curve: preserve HDR highlights while mapping the
// internal RGBA16F scene to the SDR presentation target.
vec3 tone_map_aces(vec3 color) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    color = max(color, vec3(0.0));
    return clamp((color * (a * color + b)) / (color * (c * color + d) + e), 0.0, 1.0);
}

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

    if (pc.sharpness > 0.0) {
        vec2 texel = 1.0 / vec2(textureSize(upscaled_color, 0));
        vec3 n = texture(upscaled_color, clamp(uv + vec2(0.0, texel.y), 0.0, 1.0)).rgb;
        vec3 s = texture(upscaled_color, clamp(uv - vec2(0.0, texel.y), 0.0, 1.0)).rgb;
        vec3 e = texture(upscaled_color, clamp(uv + vec2(texel.x, 0.0), 0.0, 1.0)).rgb;
        vec3 w = texture(upscaled_color, clamp(uv - vec2(texel.x, 0.0), 0.0, 1.0)).rgb;
        vec3 sharpened = scene + pc.sharpness * (scene - (n + s + e + w) * 0.25);
        scene = clamp(sharpened, min(scene, min(min(n,s), min(e,w))), max(scene, max(max(n,s), max(e,w))));
    }

    scene = tone_map_aces(scene * max(pc.hdr_exposure, 0.01));
    out_color = vec4(scene, 1.0);
}
