// The body of fs_ao.sc and fs_ao_contact.sc (the same pass with the contact shadows built in: PAKAL_CONTACT_SHADOWS 1)
// Ambient occlusion from the depth, at half the picture's size (BgfxGraphicsSystem::render_ao): samples on a spiral
// around the pixel; each one in front of the surface darkens it by how much it faces it, less the farther it is, nothing
// past the radius (a cable meters above the floor does not darken it). The spiral turns by an ordered 4x4 pattern, which
// the depth-aware blur after it (fs_ao_blur, a box of four texels) cancels. Writes the light left (1: open) in r.

#include <bgfx_shader.sh>
#include "pakal_precision.sh"
#include "pakal_ao_depth.sh"

PAKAL_SAMPLER2D_HIGH(s_aoDepth, 0);   // the frame's depth, full size (point sampled)

uniform vec4 u_ao0;   // x: 1 / the depth's width, y: 1 / its height, z: near plane, w: far plane
uniform vec4 u_ao1;   // x: projection scale x, y: projection scale y, z: radius (meters), w: bias (how much it must face)
uniform vec4 u_ao2;   // x: strength, y: taps (4 to 8), z: stable mode

// The pass thinks of uv as running downward from the top of the picture. Render targets of OpenGL start at the bottom.
vec2 target_uv(vec2 uv)
{
#if BGFX_SHADER_LANGUAGE_GLSL
	return vec2(uv.x, 1.0 - uv.y);
#else
	return uv;
#endif
}

// The occlusion runs at half the size of the depth: the middle of one of its pixels is the edge between two of the depth's, and
// a point sample there picks one row or the other as the rounding falls, from one row to the next. Every read is taken at the
// middle of a depth texel instead (a quarter texel past the edge, so the rounding never ties), and every point is placed at
// the uv it was read at (view_point): a point at one uv with the depth of the texel beside it stands off its surface, by
// meters on a far floor seen edge-on, and darkens the rows that round that way (stripes across the screen).
vec2 depth_texel_center(vec2 uv)
{
	return (floor(uv / u_ao0.xy + 0.25) + 0.5) * u_ao0.xy;
}

float linear_depth(vec2 uv)
{
	float d = texture2D(s_aoDepth, target_uv(depth_texel_center(uv))).x;
	return u_ao0.z * u_ao0.w / (u_ao0.w - d * (u_ao0.w - u_ao0.z));
}

// A point of the view (camera looks down -z; z here is the distance in front of it)
vec3 view_position(vec2 uv, float z)
{
	vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
	return vec3(ndc.x * z / u_ao1.x, ndc.y * z / u_ao1.y, z);
}

// The point of the view a depth texel holds, at the middle of the texel its depth is read from
vec3 view_point(vec2 uv)
{
	vec2 center = depth_texel_center(uv);
	return view_position(center, linear_depth(center));
}

#if PAKAL_CONTACT_SHADOWS
uniform vec4 u_ao3;   // xyz: toward the sun, in the view (normalized), w: the contact shadows' strength
uniform vec4 u_ao4;   // x: how far the ray goes (m), y: how thick a surface in its way counts (m)

// Contact shadows: from the point, eight steps toward the sun over the depth; a surface in front of a step (closer to the
// camera, by less than its thickness) puts the point in its shadow, softer the farther along the ray it was. They catch
// what the shadow map is too coarse for: a foot on the floor, a fold, a bottle on a table. The point's own facing decides
// first: one that faces away from the sun is shaded by the lighting already.
float contact_light(vec3 p, vec3 n)
{
	vec3 l = u_ao3.xyz;
	if (dot(n, l) <= 0.0) return 1.0;
	// the ray leaves the surface a little along its normal first (more farther off, where the depth is coarser): from the
	// surface itself, a curved body (a character's torso, its legs) shaded itself in specks
	vec3 start = p + n * (0.03 + p.z * 0.004);
	float shade = 0.0;
	for (int i = 0; i < 8; ++i)
	{
		float t = (float(i) + 1.0) / 8.0 * u_ao4.x;
		vec3 q = start + l * t;
		if (q.z <= u_ao0.z) break;
		vec2 quv = vec2(q.x * u_ao1.x / q.z * 0.5 + 0.5, 0.5 - q.y * u_ao1.y / q.z * 0.5);
		if (quv.x < 0.0 || quv.x > 1.0 || quv.y < 0.0 || quv.y > 1.0) break;
		float d = q.z - linear_depth(quv);
		if (d > 0.02 + q.z * 0.006 && d < u_ao4.y)
		{
			shade = 1.0 - float(i) / 8.0;
			break;
		}
	}
	return 1.0 - shade * u_ao3.w;
}
#endif

void main()
{
	vec2 uv = v_texcoord0;
	vec3 p = view_point(uv);
	float z = p.z;
	bool stable = u_ao2.z > 0.5;
	if (z > u_ao0.w * 0.98)
	{
		gl_FragColor = stable ? vec4(1.0, ao_encode_depth(z), 1.0) : vec4_splat(1.0); // sky
		return;
	}
	// the surface's orientation from the nearer neighbor on each axis (not across an edge)
	vec2 texel = u_ao0.xy;
	vec3 px = view_point(uv + vec2(texel.x, 0.0));
	vec3 nx = view_point(uv - vec2(texel.x, 0.0));
	vec3 py = view_point(uv + vec2(0.0, texel.y));
	vec3 ny = view_point(uv - vec2(0.0, texel.y));
	vec3 dx = abs(px.z - p.z) < abs(p.z - nx.z) ? px - p : p - nx;
	vec3 dy = abs(py.z - p.z) < abs(p.z - ny.z) ? py - p : p - ny;
	vec3 n = normalize(cross(dy, dx));
	if (n.z > 0.0) n = -n; // facing the camera

	float radius = u_ao1.z;
	// the radius on screen (uv) at this depth, kept to a part of the picture up close
	vec2 reach = vec2(radius * u_ao1.x * 0.5 / z, radius * u_ao1.y * 0.5 / z);
	reach = min(reach, vec2_splat(0.12));
	// Keep sample orientation fixed at high quality. A moving screen-space pattern and the
	// depth-aware blur cannot cancel each other reliably across thin foliage.
	float angle = 0.0;
	float reliability = 1.0;
	if (stable)
	{
		float edge = max(max(abs(px.z - z), abs(nx.z - z)), max(abs(py.z - z), abs(ny.z - z)));
		reliability = 1.0 - smoothstep(radius * 0.35, radius, edge);
	}
	else
	{
		// At lower quality preserve the existing ordered spiral and cheaper composite.
		vec2 cell = mod(floor(gl_FragCoord.xy), 4.0);
		vec2 a2 = mod(cell, 2.0);
		vec2 b2 = floor(cell * 0.5);
		float inner = 2.0 * a2.x + 3.0 * a2.y - 4.0 * a2.x * a2.y;
		float outer = 2.0 * b2.x + 3.0 * b2.y - 4.0 * b2.x * b2.y;
		angle = (4.0 * inner + outer + 0.5) / 16.0 * 6.2831853;
	}
	float taps = u_ao2.y;
	float occlusion = 0.0;
#if PAKAL_CONTACT_SHADOWS
	if (taps > 0.5)   // (0: the pass runs for the contact shadows alone, the occlusion off)
	{
#endif
	for (int i = 0; i < 8; ++i)
	{
		if (float(i) >= taps) break;
		float t = (float(i) + 0.5) / taps;
		float a = angle + float(i) * 2.399963;
		vec2 suv = uv + vec2(cos(a), sin(a)) * reach * sqrt(t);
		vec3 v = view_point(suv) - p;
		float vv = dot(v, v);
		float facing = max(dot(n, v) * inversesqrt(vv + 0.0001) - u_ao1.w, 0.0);
		float falloff = max(1.0 - vv / (radius * radius), 0.0);
		occlusion += facing * falloff;
	}
	occlusion /= taps;
#if PAKAL_CONTACT_SHADOWS
	}
#endif
	float light = 1.0 - clamp(occlusion * reliability * 2.2 * u_ao2.x, 0.0, 0.85);
#if PAKAL_CONTACT_SHADOWS
	light *= contact_light(p, n);
#endif
	gl_FragColor = stable ? vec4(light, ao_encode_depth(z), 1.0) : vec4(light, light, light, 1.0);
}
