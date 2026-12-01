$input v_dir

#include <bgfx_shader.sh>
#include "pakal_sky.sh"

uniform vec4 u_envGround;   // rgb: what the ground sends up (the ambient from below)

// One face of the environment cube the reflections read (BgfxEnvironment): the sky above, the ground's light below the
// horizon, a soft band between (a shiny car shows the horizon's line across its side)
void main()
{
	vec3 dir = normalize(v_dir);
	vec3 color = sky_color(dir);
	if (dir.y < 0.0)
	{
		color = mix(color, u_envGround.rgb, smoothstep(0.0, 0.12, -dir.y));
	}
	gl_FragColor = vec4(color, 1.0);
}
