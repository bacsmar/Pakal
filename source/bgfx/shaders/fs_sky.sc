$input v_dir

#include <bgfx_shader.sh>
#include "pakal_sky.sh"

void main()
{
	gl_FragColor = vec4(sky_color(normalize(v_dir)), 1.0);
}
