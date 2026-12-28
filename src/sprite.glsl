@module sprite

@vs vs
layout(binding=0) uniform vs_params {
    vec2 viewport;
    vec2 cam_pos;
    float cam_zoom;
    float _pad;
};

layout(location=0) in vec2 quad_pos;
layout(location=1) in vec4 inst_pos_size;
layout(location=2) in vec4 inst_uv;
layout(location=3) in vec4 inst_color;

out vec2 v_uv;
out vec4 v_color;

void main() {
    vec2 world_px = inst_pos_size.xy + quad_pos * inst_pos_size.zw;
    vec2 screen_px = (world_px - cam_pos) * cam_zoom + viewport * 0.5;
    vec2 ndc = (screen_px / viewport) * 2.0 - 1.0;
    ndc.y = -ndc.y;
    gl_Position = vec4(ndc, 0.0, 1.0);
    v_uv = mix(inst_uv.xy, inst_uv.zw, quad_pos);
    v_color = inst_color;
}
@end

@fs fs
layout(binding=0) uniform texture2D tex;
layout(binding=0) uniform sampler smp;

in vec2 v_uv;
in vec4 v_color;

out vec4 frag_color;

void main() {
    vec4 c = texture(sampler2D(tex, smp), v_uv) * v_color;
    if (c.a < 0.01) discard;
    frag_color = c;
}
@end

@program sprite vs fs
