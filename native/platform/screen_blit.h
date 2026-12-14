#pragma once
#include "qol.h"

/* One screen shader for the native and independent desktop presentation
 * paths. The input is an upright landscape LCD texture, bottom-left GL UV. */
#define ALBW_SCREEN_BLIT_VS \
    "#version 330 core\n" \
    "uniform vec4 rect; out vec2 uv;\n" \
    "void main(){ vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); uv = p;\n" \
    "  gl_Position = vec4(rect.xy + p * rect.zw, 0, 1); }\n"
#define ALBW_SCREEN_PIC_GLSL "uniform vec3 pic;\n" QOL_CVD_GLSL \
    "vec3 pic_adjust(vec3 c){\n" \
    "  return cvd_adjust(clamp((c * (1.0 + pic.x) - 0.5) * (1.0 + pic.y) + 0.5, 0.0, 1.0), pic.z); }\n"
#define ALBW_SCREEN_BLIT_FS \
    "#version 330 core\n" \
    "in vec2 uv; out vec4 o; uniform sampler2D tex;\n" ALBW_SCREEN_PIC_GLSL \
    "void main(){ o = texture(tex, uv); o.rgb = pic_adjust(o.rgb); }\n"
