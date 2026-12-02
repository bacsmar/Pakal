$input v_texcoord0

// Snapdragon Game Super Resolution 1 (SGSR): the picture drawn at a lower resolution, scaled up to the screen and sharpened
// in one pass. Each output pixel takes the bilinear color, then looks at the green of its 4 nearest input pixels (one
// gather): a flat area stops there. On an edge it gathers the 12 pixels around, weighs their green with a Lanczos-like lobe
// stretched by the local contrast, and moves the bilinear color toward that sharper value (no more than its 4 nearest
// allow, and never by more than 23/255: no halos).
// Port of Qualcomm's sgsr1_shader_mobile.frag, operation mode RGBA (the luma is the green), no edge direction.
// Copyright (c) 2023-2025, Qualcomm Innovation Center, Inc. All rights reserved. SPDX-License-Identifier: BSD-3-Clause
// (the full license: docs/licenses/snapdragon-gsr.txt).
// Needs texture gather: Direct3D 11, Vulkan, Metal, OpenGL 4 and OpenGL ES 3.1 (built with the ESSL 3.10 profile).

#include <bgfx_shader.sh>

#if BGFX_SHADER_LANGUAGE_GLSL
	#define HALF mediump float
	#define HALF2 mediump vec2
	#define HALF3 mediump vec3
	#define HALF4 mediump vec4
	uniform mediump sampler2D s_gsrInput;
#else
	#define HALF float
	#define HALF2 vec2
	#define HALF3 vec3
	#define HALF4 vec4
	SAMPLER2D(s_gsrInput, 0);
#endif

uniform vec4 u_gsr0; // xy: 1 / input size, zw: input size
uniform vec4 u_gsr1; // xy: 1 / output size, z: the edge threshold (8/255), w: the edge sharpness (1..2)

HALF fast_lanczos2(HALF x)
{
	HALF wA = x - 4.0;
	HALF wB = x * wA - wA;
	wA *= wA;
	return wB * wA;
}

// One tap: its weight, and its weight times its (centered) green
HALF2 weight_y(HALF dx, HALF dy, HALF c, HALF std)
{
	HALF x = (dx * dx + dy * dy) * 0.55 + clamp(abs(c) * std, 0.0, 1.0);
	HALF w = fast_lanczos2(x);
	return vec2(w, w * c);
}

void main()
{
	// the output pixel's center in the input's texture coordinates (the same corner as the frame's: what EASU does)
	vec2 uv = (floor(gl_FragCoord.xy) + 0.5) * u_gsr1.xy;
	HALF3 color = texture2DLod(s_gsrInput, uv, 0.0).rgb;
	HALF edgeThreshold = u_gsr1.z;
	HALF edgeSharpness = u_gsr1.w;

	vec2 imgCoord = uv * u_gsr0.zw + vec2(-0.5, 0.5);
	vec2 imgCoordPixel = floor(imgCoord);
	vec2 coord = imgCoordPixel * u_gsr0.xy;
	HALF2 pl = imgCoord - imgCoordPixel;
	HALF4 left = textureGather(s_gsrInput, coord, 1);

	HALF edgeVote = abs(left.z - left.y) + abs(color.g - left.y) + abs(color.g - left.z);
	if (edgeVote > edgeThreshold)
	{
		coord.x += u_gsr0.x;
		HALF4 right = textureGather(s_gsrInput, coord + vec2(u_gsr0.x, 0.0), 1);
		HALF4 upDown;
		upDown.xy = textureGather(s_gsrInput, coord + vec2(0.0, -u_gsr0.y), 1).wz;
		upDown.zw = textureGather(s_gsrInput, coord + vec2(0.0, u_gsr0.y), 1).yx;

		HALF mean = (left.y + left.z + right.x + right.w) * 0.25;
		left = left - vec4_splat(mean);
		right = right - vec4_splat(mean);
		upDown = upDown - vec4_splat(mean);
		HALF centerY = color.g - mean;

		HALF sum = abs(left.x) + abs(left.y) + abs(left.z) + abs(left.w)
			+ abs(right.x) + abs(right.y) + abs(right.z) + abs(right.w)
			+ abs(upDown.x) + abs(upDown.y) + abs(upDown.z) + abs(upDown.w);
		HALF std = 2.181818 / sum;

		HALF2 aWY = weight_y(pl.x, pl.y + 1.0, upDown.x, std);
		aWY += weight_y(pl.x - 1.0, pl.y + 1.0, upDown.y, std);
		aWY += weight_y(pl.x - 1.0, pl.y - 2.0, upDown.z, std);
		aWY += weight_y(pl.x, pl.y - 2.0, upDown.w, std);
		aWY += weight_y(pl.x + 1.0, pl.y - 1.0, left.x, std);
		aWY += weight_y(pl.x, pl.y - 1.0, left.y, std);
		aWY += weight_y(pl.x, pl.y, left.z, std);
		aWY += weight_y(pl.x + 1.0, pl.y, left.w, std);
		aWY += weight_y(pl.x - 1.0, pl.y - 1.0, right.x, std);
		aWY += weight_y(pl.x - 2.0, pl.y - 1.0, right.y, std);
		aWY += weight_y(pl.x - 2.0, pl.y, right.z, std);
		aWY += weight_y(pl.x - 1.0, pl.y, right.w, std);

		HALF finalY = aWY.y / aWY.x;
		HALF maxY = max(max(left.y, left.z), max(right.x, right.w));
		HALF minY = min(min(left.y, left.z), min(right.x, right.w));
		finalY = clamp(edgeSharpness * finalY, minY, maxY);
		// smooth a high-contrast input
		HALF deltaY = clamp(finalY - centerY, -23.0 / 255.0, 23.0 / 255.0);
		color = clamp(color + vec3_splat(deltaY), 0.0, 1.0);
	}
	gl_FragColor = vec4(color, 1.0);
}
