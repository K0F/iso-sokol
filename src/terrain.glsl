@module terrain

@vs vs
layout(binding=0) uniform vs_params {
    vec2 viewport;
    vec2 cam_pos;
    float cam_zoom;
    float _pad;
};

layout(location=0) in vec2 pos;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 color;

out vec2 v_uv;
out vec4 v_color;

void main() {
    vec2 screen_px = (pos - cam_pos) * cam_zoom + viewport * 0.5;
    vec2 ndc = (screen_px / viewport) * 2.0 - 1.0;
    ndc.y = -ndc.y;
    gl_Position = vec4(ndc, 0.0, 1.0);
    v_uv = uv;
    v_color = color;
}
@end

@fs fs
layout(binding=0) uniform texture2D tex;
layout(binding=0) uniform sampler smp;

in vec2 v_uv;
in vec4 v_color;

out vec4 frag_color;

void main() {
    frag_color = texture(sampler2D(tex, smp), v_uv) * v_color;
}
@end

@program terrain vs fs
