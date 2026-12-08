#version 450

layout(location = 0) in vec4 v_curr_clip;
layout(location = 1) in vec4 v_prev_clip;
layout(location = 2) in vec4 v_color;

layout(location = 0) out vec4 out_color;
layout(location = 1) out vec2 out_motion;

void main() {
    out_color = v_color;
    vec2 curr_ndc = v_curr_clip.xy / v_curr_clip.w;
    vec2 prev_ndc = v_prev_clip.xy / v_prev_clip.w;
    out_motion = (prev_ndc - curr_ndc) * 0.5;
}
