// Hex-tiling: a texture read three times over a triangle grid, each grid vertex with its own random offset and turn, the
// three reads blended by their barycentric weights sharpened (and by their brightness), so its repeats never line up.
// What a quality level's hexTiling turns on for a ground material with detile="a b" (QualityProfile.h, docs/QUALITY.md).
//
// Ported from bgfx's example 49-hextile:
//   Copyright 2022 Preetish Kakkar. All rights reserved.
//   License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE (BSD 2-Clause)
// which is ported from Morten S. Mikkelsen's hextile-demo (shader_lighting.hlsl), under this licence:
//
//   MIT License
//
//   Copyright (c) 2022 mmikk
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy
//   of this software and associated documentation files (the "Software"), to deal
//   in the Software without restriction, including without limitation the rights
//   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
//   copies of the Software, and to permit persons to whom the Software is
//   furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all
//   copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
//   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
//   SOFTWARE.
//
// Changes from the example, for a phone's GPU (an Adreno 650 paid 5.4 ms a frame for the example's version on a ground
// filling a 2160 px wide picture): the reads are the caller's (a function cannot take a sampler on every backend bgfx
// builds for); the reads are at one mip level worked out once from the texture's size and the uv's derivatives
// (texture2DLod), not with gradients (texture2DGrad is several times slower on Adreno and Mali; a turn does not change a
// gradient's length, so the level is the same for the three; the filtering is isotropic); the hash uses no sin();
// a tile's turn is a direction from the same hash, normalized, not a cos and a sin of a random angle, and with no turn
// asked there is none to compute; where one tile carries more than 99% of the weight (about half the ground) only that
// one is read; the contrast gain is left out. The sharpening exponent is 15, not the original's 7: one tile then carries
// over 99% of the weight on about 76% of the ground instead of 52%, so a quarter of the ground, not half, pays the three
// reads, and the seams between tiles still do not show.

#ifndef PAKAL_HEXTILE_SH
#define PAKAL_HEXTILE_SH

// two values in 0..1 from a grid vertex (integer coordinates), without sin()
vec2 hex_hash(vec2 p)
{
	vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.xx + p3.yz) * p3.zy);
}

// a grid vertex's read: 'uv' moved by its random offset and, by 'strength', turned about the vertex's center
vec2 hex_place(vec2 uv, vec2 vertex, float strength)
{
	vec2 h = hex_hash(vertex);
	if (strength <= 0.0) return uv + h;
	vec2 d = fract(h * vec2(7.13, 3.71)) * 2.0 - 1.0;   // a direction from the same hash
	d = mix(vec2(1.0, 0.0), d, strength) + vec2(1e-4, 0.0);
	d *= inversesqrt(dot(d, d));
	vec2 c = mul(mat2(1.0, 0.5, 0.0, 1.0 / 1.15470054), vertex) / (2.0 * 1.73205081);
	vec2 p = uv - c;
	return vec2(p.x * d.x + p.y * d.y, p.y * d.x - p.x * d.y) + c + h;
}

// The three places to read 'uv' at and their weights sharpened (^15, normalized). 'strength' (0..1): how far each grid
// vertex turns its read (0: offsets only, nothing turned).
void hex_tiles(vec2 uv, float strength, out vec2 uv1, out vec2 uv2, out vec2 uv3, out vec3 weights)
{
	vec2 skewed = mul(mat2(1.0, -0.57735027, 0.0, 1.15470054), uv * (2.0 * 1.73205081));
	vec2 base = floor(skewed);
	vec3 f = vec3(fract(skewed), 0.0);
	f.z = 1.0 - f.x - f.y;
	float s = step(0.0, -f.z);
	float s2 = 2.0 * s - 1.0;
	vec3 w = vec3(-f.z * s2, s - f.y * s2, s - f.x * s2);
	vec3 w2 = w * w;
	vec3 w4 = w2 * w2;
	vec3 w15 = w4 * w4 * w4 * w2 * w;
	weights = w15 / max(w15.x + w15.y + w15.z, 1e-6);
	uv1 = hex_place(uv, base + vec2(s, s), strength);
	uv2 = hex_place(uv, base + vec2(s, 1.0 - s), strength);
	uv3 = hex_place(uv, base + vec2(1.0 - s, s), strength);
}

// The three reads blended by the sharpened weights leaning to the brighter read, so the seams between the tiles do
// not show as a soft cross-fade
vec4 hex_blend(vec4 c1, vec4 c2, vec4 c3, vec3 weights)
{
	vec3 luma = vec3(0.299, 0.587, 0.114);
	vec3 w = weights * mix(vec3_splat(1.0), vec3(dot(c1.rgb, luma), dot(c2.rgb, luma), dot(c3.rgb, luma)), 0.6);
	w /= max(w.x + w.y + w.z, 1e-5);
	return w.x * c1 + w.y * c2 + w.z * c3;
}

// The whole read, for a shader with its sampler at hand:
//   HEX_TILE(texel, s_texColor, uv, strength)
// Where one tile carries more than 99% of the weight, only it is read (the others would change the color by less than
// a percent).
#define HEX_TILE(_out, _sampler, _uv, _strength) 	{ 		vec2 hexSize = vec2(textureSize(_sampler, 0)); 		vec2 hexDx = dFdx(_uv) * hexSize; 		vec2 hexDy = dFdy(_uv) * hexSize; 		float hexLod = 0.5 * log2(max(max(dot(hexDx, hexDx), dot(hexDy, hexDy)), 1e-8)); 		vec2 hexUv1, hexUv2, hexUv3; 		vec3 hexW; 		hex_tiles(_uv, _strength, hexUv1, hexUv2, hexUv3, hexW); 		if (hexW.x > 0.99) 			_out = texture2DLod(_sampler, hexUv1, hexLod); 		else if (hexW.y > 0.99) 			_out = texture2DLod(_sampler, hexUv2, hexLod); 		else if (hexW.z > 0.99) 			_out = texture2DLod(_sampler, hexUv3, hexLod); 		else 			_out = hex_blend(texture2DLod(_sampler, hexUv1, hexLod), texture2DLod(_sampler, hexUv2, hexLod), 				texture2DLod(_sampler, hexUv3, hexLod), hexW); 	}

#endif // PAKAL_HEXTILE_SH
