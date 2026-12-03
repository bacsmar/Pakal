// The environment cube the reflections read (source/bgfx/EnvironmentRules.h, BgfxEnvironment): each face drawn where the
// cube's lookup reads it (checked against the cube map's face selection, which a shader's textureCube follows), the
// roughness down the mips, when the sky has moved enough to capture it again. With the build's compiled shaders (argument:
// their folder), the capture's programs are made on bgfx's Noop renderer and the lit materials declare the uniforms the
// engine sets (s_envMap, u_env, u_pbr): a name changed on one side only would leave the reflections unfed.
#include "bgfx/EnvironmentRules.h"

#include <bgfx/bgfx.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace Pakal;

static int failures = 0;

static void check(bool condition, const char* what)
{
	std::printf("%s %s\n", condition ? "ok  " : "FAIL", what);
	if (!condition) ++failures;
}

// The cube map's face selection (the GL and D3D specifications' table): the face a direction reads and its (s, t) in 0..1,
// t growing down the face's picture
static void cube_lookup(const float d[3], int& face, float& s, float& t)
{
	const float ax = std::fabs(d[0]), ay = std::fabs(d[1]), az = std::fabs(d[2]);
	float sc, tc, ma;
	if (ax >= ay && ax >= az)
	{
		face = d[0] > 0 ? 0 : 1;
		sc = d[0] > 0 ? -d[2] : d[2];
		tc = -d[1];
		ma = ax;
	}
	else if (ay >= az)
	{
		face = d[1] > 0 ? 2 : 3;
		sc = d[0];
		tc = d[1] > 0 ? d[2] : -d[2];
		ma = ay;
	}
	else
	{
		face = d[2] > 0 ? 4 : 5;
		sc = d[2] > 0 ? d[0] : -d[0];
		tc = -d[1];
		ma = az;
	}
	s = 0.5f * (sc / ma + 1.0f);
	t = 0.5f * (tc / ma + 1.0f);
}

// A face drawn with a left-handed look-at along 'forward' with 'up': its picture's right is cross(up, forward), its top
// is up. The direction through a point right of the center must read the same face right of its center, and one above
// it above.
static void check_faces()
{
	for (int f = 0; f < 6; ++f)
	{
		float forward[3], up[3];
		environment_face(f, forward, up);
		const float right[3] = { up[1] * forward[2] - up[2] * forward[1], up[2] * forward[0] - up[0] * forward[2],
			up[0] * forward[1] - up[1] * forward[0] };
		int face;
		float s, t;
		cube_lookup(forward, face, s, t);
		const bool center = face == f && std::fabs(s - 0.5f) < 1e-4f && std::fabs(t - 0.5f) < 1e-4f;
		const float toRight[3] = { forward[0] + 0.5f * right[0], forward[1] + 0.5f * right[1], forward[2] + 0.5f * right[2] };
		int faceR;
		float sR, tR;
		cube_lookup(toRight, faceR, sR, tR);
		const float toUp[3] = { forward[0] + 0.5f * up[0], forward[1] + 0.5f * up[1], forward[2] + 0.5f * up[2] };
		int faceU;
		float sU, tU;
		cube_lookup(toUp, faceU, sU, tU);
		const bool oriented = faceR == f && sR > 0.6f && std::fabs(tR - 0.5f) < 1e-4f && faceU == f && tU < 0.4f && std::fabs(sU - 0.5f) < 1e-4f;
		char what[96];
		std::snprintf(what, sizeof(what), "face %d looks at its own center, its right and top where the lookup reads them", f);
		check(center && oriented, what);
	}
}

static EnvironmentInputs a_sky()
{
	EnvironmentInputs in;
	const float top[3] = { 0.25f, 0.45f, 0.75f }, horizon[3] = { 0.75f, 0.82f, 0.9f }, ground[3] = { 0.16f, 0.15f, 0.14f };
	for (int i = 0; i < 3; ++i)
	{
		in.skyTop[i] = top[i];
		in.skyHorizon[i] = horizon[i];
		in.ground[i] = ground[i];
		in.sunColor[i] = 1.0f;
	}
	in.sunDir[1] = 1.0f;
	in.clouds = 0.5f;
	return in;
}

static void check_rules()
{
	check(environment_mips(64) == 5 && environment_mips(128) == 6, "a 64 px cube has 5 mips, a 128 px one 6 (down to 4 px)");
	check(environment_roughness(0, 6) == 0.0f && environment_roughness(5, 6) == 1.0f && std::fabs(environment_roughness(2, 5) - 0.5f) < 1e-6f,
		"the roughness runs from 0 at the top mip to 1 at the last");
	const EnvironmentInputs sky = a_sky();
	check(!environment_changed(sky, sky), "the same sky: no new capture");
	EnvironmentInputs dusk = sky;
	dusk.skyHorizon[0] += 0.05f;
	check(environment_changed(sky, dusk), "the horizon reddens: a new capture");
	EnvironmentInputs tiny = sky;
	tiny.skyTop[2] += 0.004f;
	check(!environment_changed(sky, tiny), "a color moved by less than the tolerance: none");
	EnvironmentInputs sun = sky;
	sun.sunDir[0] = std::sin(0.05f);   // about 3 degrees
	sun.sunDir[1] = std::cos(0.05f);
	check(environment_changed(sky, sun), "the sun moves 3 degrees: a new capture");
	EnvironmentInputs clouds = sky;
	clouds.clouds = 0.8f;
	check(environment_changed(sky, clouds), "the clouds thicken: a new capture");
}

static bgfx::ShaderHandle load_shader(const std::string& path)
{
	std::ifstream in(path, std::ios::binary);
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (bytes.empty()) return BGFX_INVALID_HANDLE;
	return bgfx::createShader(bgfx::copy(bytes.data(), uint32_t(bytes.size())));
}

static bool declares(bgfx::ShaderHandle shader, const char* name)
{
	bgfx::UniformHandle uniforms[64];
	const uint16_t count = bgfx::getShaderUniforms(shader, uniforms, 64);
	for (uint16_t i = 0; i < count && i < 64; ++i)
	{
		bgfx::UniformInfo info;
		bgfx::getUniformInfo(uniforms[i], info);
		if (std::strcmp(info.name, name) == 0) return true;
	}
	return false;
}

static void check_shaders(const std::string& folder)
{
	bgfx::renderFrame();   // before init: bgfx renders on this thread
	bgfx::Init init;
	init.type = bgfx::RendererType::Noop;
	if (!bgfx::init(init))
	{
		check(false, "bgfx's Noop renderer starts");
		return;
	}
	const bgfx::ShaderHandle vs = load_shader(folder + "/vs_sky.bin");
	const bgfx::ShaderHandle sky = load_shader(folder + "/fs_env_sky.bin");
	const bgfx::ShaderHandle filter = load_shader(folder + "/fs_env_filter.bin");
	// the plain lit shaders carry none of the reflections (with their code in them, behind a uniform, every lit pixel paid for
	// it on an Adreno 650 with the reflections off); the _env variants have it
	const bgfx::ShaderHandle pbr = load_shader(folder + "/fs_pbr.bin");
	const bgfx::ShaderHandle mesh = load_shader(folder + "/fs_mesh.bin");
	const bgfx::ShaderHandle pbrEnv = load_shader(folder + "/fs_pbr_env.bin");
	const bgfx::ShaderHandle meshEnv = load_shader(folder + "/fs_mesh_env.bin");
	// the contact shadows: only in the occlusion pass's variant (the plain pass carries none of their code)
	const bgfx::ShaderHandle ao = load_shader(folder + "/fs_ao.bin");
	const bgfx::ShaderHandle aoContact = load_shader(folder + "/fs_ao_contact.bin");
	check(bgfx::isValid(ao) && declares(ao, "u_ao0") && !declares(ao, "u_ao3") && !declares(ao, "u_ao4"), "fs_ao reads none of the contact shadows");
	check(bgfx::isValid(aoContact) && declares(aoContact, "u_ao3") && declares(aoContact, "u_ao4"), "fs_ao_contact reads u_ao3 and u_ao4");
	check(bgfx::isValid(vs) && bgfx::isValid(sky) && bgfx::isValid(filter), "vs_sky, fs_env_sky and fs_env_filter are built");
	if (bgfx::isValid(sky)) check(declares(sky, "u_envGround") && declares(sky, "u_skyTop"), "fs_env_sky reads u_envGround and the sky's uniforms");
	if (bgfx::isValid(filter)) check(declares(filter, "u_envFilter") && declares(filter, "s_envSource"), "fs_env_filter reads u_envFilter and s_envSource");
	check(bgfx::isValid(pbr) && declares(pbr, "u_pbr") && !declares(pbr, "s_envMap") && !declares(pbr, "u_env"),
		"fs_pbr reads u_pbr and none of the reflections");
	check(bgfx::isValid(mesh) && !declares(mesh, "s_envMap") && !declares(mesh, "u_env"), "fs_mesh reads none of the reflections");
	check(bgfx::isValid(pbrEnv) && declares(pbrEnv, "s_envMap") && declares(pbrEnv, "u_env") && declares(pbrEnv, "u_pbr"),
		"fs_pbr_env reads s_envMap, u_env and u_pbr");
	check(bgfx::isValid(meshEnv) && declares(meshEnv, "s_envMap") && declares(meshEnv, "u_env"), "fs_mesh_env reads s_envMap and u_env");
	// the local lights the same way: only in the _lights variants. In the plain lit shaders every lit pixel walked their
	// loop and every draw sent their 24 vec4, in a game with no light too.
	for (const char* name : { "fs_pbr", "fs_pbr_hex", "fs_pbr_env", "fs_pbr_hex_env", "fs_mesh", "fs_mesh_hex", "fs_mesh_clay",
		"fs_mesh_env", "fs_mesh_hex_env", "fs_grass" })
	{
		const bgfx::ShaderHandle plain = load_shader(folder + "/" + name + ".bin");
		const bgfx::ShaderHandle lights = load_shader(folder + "/" + name + "_lights.bin");
		const std::string plainSays = std::string(name) + " reads none of the local lights";
		const std::string lightsSays = std::string(name) + "_lights reads u_localLights and u_localLightCount";
		check(bgfx::isValid(plain) && !declares(plain, "u_localLights") && !declares(plain, "u_localLightCount"), plainSays.c_str());
		check(bgfx::isValid(lights) && declares(lights, "u_localLights") && declares(lights, "u_localLightCount"), lightsSays.c_str());
		if (bgfx::isValid(plain)) bgfx::destroy(plain);
		if (bgfx::isValid(lights)) bgfx::destroy(lights);
	}
	if (bgfx::isValid(vs) && bgfx::isValid(sky) && bgfx::isValid(filter))
	{
		const bgfx::ProgramHandle a = bgfx::createProgram(vs, sky, false);
		const bgfx::ProgramHandle b = bgfx::createProgram(vs, filter, false);
		check(bgfx::isValid(a) && bgfx::isValid(b), "the capture's two programs are made");
		if (bgfx::isValid(a)) bgfx::destroy(a);
		if (bgfx::isValid(b)) bgfx::destroy(b);
	}
	for (bgfx::ShaderHandle h : { vs, sky, filter, pbr, mesh, pbrEnv, meshEnv, ao, aoContact })
	{
		if (bgfx::isValid(h)) bgfx::destroy(h);
	}
	bgfx::frame();
	bgfx::shutdown();
}

// fs_pbr's source (argument 2: the shaders' source folder): outside the reflections' blocks (#if PAKAL_REFLECTIONS ... its
// #else or #endif) nothing calls the reflections' functions. A metal's fallback there (a reflected direction, a smoothstep,
// env_brdf's exp2) cost an Adreno 650 3 ms a frame on every lit pixel, metal or not.
static void check_plain_source(const std::string& folder)
{
	std::ifstream in(folder + "/fs_pbr.sh");
	check(bool(in), "fs_pbr.sh is read");
	std::string line;
	int depth = 0;           // #if nesting
	int reflections = -1;    // the depth of the open #if PAKAL_REFLECTIONS, while in its first branch
	int number = 0;
	bool clean = true;
	while (std::getline(in, line))
	{
		++number;
		const size_t first = line.find_first_not_of(" \t");
		const std::string text = first == std::string::npos ? std::string() : line.substr(first);
		if (text.rfind("#if", 0) == 0)
		{
			++depth;
			if (reflections < 0 && text.find("PAKAL_REFLECTIONS") != std::string::npos) reflections = depth;
			continue;
		}
		if (text.rfind("#else", 0) == 0 || text.rfind("#elif", 0) == 0)
		{
			if (reflections == depth) reflections = -1;
			continue;
		}
		if (text.rfind("#endif", 0) == 0)
		{
			if (reflections == depth) reflections = -1;
			--depth;
			continue;
		}
		if (reflections < 0 && (text.find("env_brdf(") != std::string::npos || text.find("env_horizon(") != std::string::npos
			|| text.find("env_sample(") != std::string::npos))
		{
			std::printf("     fs_pbr.sh:%d: %s\n", number, text.c_str());
			clean = false;
		}
	}
	check(clean, "fs_pbr's plain path calls none of the reflections' functions");
}

int main(int argc, char* argv[])
{
	check_faces();
	check_rules();
	if (argc > 1) check_shaders(argv[1]);
	if (argc > 2) check_plain_source(argv[2]);
	std::printf(failures ? "%d failed\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
