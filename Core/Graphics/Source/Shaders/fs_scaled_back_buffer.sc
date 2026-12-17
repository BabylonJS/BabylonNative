$input v_texcoord0

#include <bgfx_shader.sh>

SAMPLER2D(s_scaledBackBuffer, 0);

void main()
{
    gl_FragColor = texture2D(s_scaledBackBuffer, v_texcoord0);
}
