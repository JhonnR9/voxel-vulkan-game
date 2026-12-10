#version 450

layout(location = 0) in vec2 v_ndc;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec2 out_motion;

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 view_proj;
    mat4 inv_view_proj;
    mat4 light_view_proj;
    mat4 prev_view_proj;
    vec4 jitter_params;
    vec4 camera_pos;
    vec4 sun_dir;       // w = daylight
    vec4 sun_color;     // w = sun_energy
    vec4 moon_dir;      // w = twilight
    vec4 moon_color;    // w = moon_energy
    vec4 ambient_color; // w = ambient_energy
    vec4 fog_color;     // w = fog_start
    vec4 fog_params;    // x = fog_end, y = time, z = underwater_amount, w = aspect
    vec4 ore_layers;    // x = iron, y = diamond, z = torch, w = torch_count
    vec4 shadow_params;
    vec4 rt_params;
    vec4 torch_positions[16];
} ubo;

float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float value_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm_clouds(vec2 p) {
    float v = 0.0;
    float amp = 0.5;
    for (int i = 0; i < 4; ++i) {
        v += amp * value_noise(p);
        p *= 2.03;
        amp *= 0.5;
    }
    return v;
}

void main() {
    vec4 far_p = ubo.inv_view_proj * vec4(v_ndc, 1.0, 1.0);
    vec3 world_far = far_p.xyz / far_p.w;
    vec3 direction = normalize(world_far - ubo.camera_pos.xyz);

    float daylight = ubo.sun_dir.w;
    float twilight = ubo.moon_dir.w;
    float time = ubo.fog_params.y;

    float vertical = clamp(direction.y * 0.5 + 0.5, 0.0, 1.0);
    float horizon = pow(1.0 - abs(direction.y), 4.0);

    // Natural atmospheric sky gradient (brighter bluish night + warm horizon twilight)
    vec3 night_color = mix(vec3(0.045, 0.085, 0.18), vec3(0.075, 0.145, 0.29), vertical);
    vec3 day_color = mix(vec3(0.58, 0.76, 0.94), vec3(0.20, 0.44, 0.78), pow(vertical, 0.85));
    vec3 color = mix(night_color, day_color, daylight);
    color = mix(color, vec3(0.95, 0.42, 0.24), twilight * horizon * 0.65);

    // Soft natural FBM clouds projected onto sky dome plane
    if (direction.y > 0.02) {
        vec2 cloud_plane = direction.xz / (direction.y + 0.18);
        float n = fbm_clouds(cloud_plane * 1.15 + vec2(time * 0.012, time * 0.005));
        float cloud_mask = smoothstep(0.50, 0.78, n) * smoothstep(0.02, 0.22, direction.y);
        vec3 cloud_day = vec3(0.96, 0.98, 1.0);
        vec3 cloud_night = vec3(0.16, 0.24, 0.38);
        vec3 cloud_col = mix(cloud_night, cloud_day, daylight);
        cloud_col = mix(cloud_col, vec3(0.96, 0.58, 0.40), twilight * 0.45);
        color = mix(color, cloud_col, cloud_mask * 0.62);
    }

    // Procedural small square stars
    vec2 star_uv = vec2(atan(direction.x, direction.z) / 6.2831853 + 0.5, direction.y) * vec2(640.0, 280.0);
    vec2 star_cell = floor(star_uv);
    vec2 star_pixel = fract(star_uv);
    float star = step(0.9962, hash21(star_cell));
    float star_size = mix(0.16, 0.28, step(0.985, hash21(star_cell + 7.1)));
    float square_star = step(max(abs(star_pixel.x - 0.5), abs(star_pixel.y - 0.5)), star_size);
    float star_visibility = smoothstep(0.02, 0.18, direction.y) * (1.0 - daylight);
    float twinkle = 0.65 + 0.35 * sin(time * 1.8 + hash21(star_cell) * 6.283);
    color += vec3(0.78, 0.88, 1.0) * star * square_star * star_visibility * twinkle;

    // Moon with craters and soft bluish halo
    vec3 moon_dir = normalize(ubo.moon_dir.xyz);
    vec3 moon_ref = abs(moon_dir.y) > 0.95 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
    vec3 moon_right = normalize(cross(moon_ref, moon_dir));
    vec3 moon_up = normalize(cross(moon_dir, moon_right));
    vec2 moon_uv = vec2(dot(direction, moon_right), dot(direction, moon_up)) / sin(0.048);
    vec2 moon_pixels = floor((moon_uv + 1.0) * 14.0);
    vec2 moon_pixel_center = moon_pixels / 14.0 - 1.0 + vec2(1.0 / 28.0);
    float moon_disk = step(length(moon_pixel_center), 1.0);
    float moon_texture = hash21(moon_pixels + 41.0);
    float moon_crater = step(0.86, hash21(floor(moon_uv * 6.0) + 93.0)) * step(length(fract(moon_uv * 6.0) - 0.5), 0.28);
    vec3 moon_color = mix(vec3(0.68, 0.79, 0.94), vec3(0.94, 0.97, 1.0), step(0.45, moon_texture));
    moon_color = mix(moon_color, vec3(0.42, 0.54, 0.72), moon_crater * 0.65);
    float moon_dot = dot(direction, moon_dir);
    float moon_halo = exp((moon_dot - 1.0) * 220.0) * 0.55;
    float moon_vis = (1.0 - daylight * 0.92) * smoothstep(-0.08, 0.05, direction.y);
    color = mix(color, moon_color, moon_disk * moon_vis);
    color += vec3(0.60, 0.78, 1.0) * moon_halo * moon_vis;

    // Sun with soft glow
    vec3 sun_dir = normalize(ubo.sun_dir.xyz);
    float sun_dot = dot(direction, sun_dir);
    float sun_disk = smoothstep(cos(0.036), cos(0.030), sun_dot);
    float sun_halo = exp((sun_dot - 1.0) * 90.0) * 0.28;
    vec3 sun_col = mix(vec3(1.0, 0.78, 0.42), vec3(1.0, 0.96, 0.80), daylight);
    float sun_vis = max(daylight, twilight * 0.75);
    color = mix(color, sun_col, sun_disk * sun_vis);
    color += vec3(1.0, 0.82, 0.52) * sun_halo * sun_vis;

    out_color = vec4(color, 1.0);
    vec4 prev_clip = ubo.prev_view_proj * vec4(world_far, 1.0);
    vec2 prev_ndc = prev_clip.xy / prev_clip.w;
    vec2 curr_ndc = v_ndc - ubo.jitter_params.xy;
    vec2 motion = vec2(0.0);
    out_motion = motion;
}
