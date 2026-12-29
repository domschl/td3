#version 450

layout(binding = 0) uniform sampler2D u_tex;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 c = texture(u_tex, v_uv) * v_color;
    if (c.a < 0.01) {
        discard;
    }
    out_color = c;
}
