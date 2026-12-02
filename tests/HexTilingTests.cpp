// Hex-tiling on the detiled grounds: what a material's u_ground carries (MeshComponent3D_Bgfx::ground_uniform) and the
// quality level's key (QualityProfile.h). The shader itself: source/bgfx/shaders/pakal_hextile.sh. No GPU.

#include "QualityProfile.h"
#include "bgfx/MeshComponent3D_Bgfx.h"

#include <cstdio>
#include <fstream>
#include <string>

using namespace Pakal;

static int failures = 0;

static void check(const char* what, bool ok)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++failures;
}

// The compiled shaders (argument: their folder): the plain fs_pbr and fs_mesh carry none of hex-tiling's code, the _hex
// variants do. With it in the plain shaders (behind a uniform) every lit pixel paid its registers: an Adreno 650 drew a
// frame 8 ms slower with hex-tiling off.
static long file_size(const std::string& path)
{
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	return in ? long(in.tellg()) : -1;
}

static void check_variants(const std::string& folder)
{
	for (const char* name : { "fs_pbr", "fs_mesh" })
	{
		const long plain = file_size(folder + "/" + name + ".bin");
		const long hex = file_size(folder + "/" + name + "_hex.bin");
		char what[200];
		std::snprintf(what, sizeof(what), "%s_hex.bin is built and %s.bin is much smaller (%ld against %ld bytes): no hex code in it",
			name, name, plain, hex);
		check(what, plain > 0 && hex > 0 && double(hex) > double(plain) * 1.15);
	}
	// the plasticine the same way: only in fs_mesh_clay (in fs_mesh it cost an Adreno 650 over 2 ms a frame, clay or not)
	const long mesh = file_size(folder + "/fs_mesh.bin");
	const long clay = file_size(folder + "/fs_mesh_clay.bin");
	char what[200];
	std::snprintf(what, sizeof(what), "fs_mesh_clay.bin is built and fs_mesh.bin is much smaller (%ld against %ld bytes): no plasticine in it",
		mesh, clay);
	check(what, mesh > 0 && clay > 0 && double(clay) > double(mesh) * 1.3);
}

int main(int argc, char* argv[])
{
	float out[4];
	const float cobble[3] = { 0.5f, 0.12f, 0.0f };
	MeshComponent3D_Bgfx::ground_uniform(cobble, false, out);
	check("hex-tiling off: the plain detile (z 0, w 0)", out[0] == 0.5f && out[1] == 0.12f && out[2] == 0.0f && out[3] == 0.0f);
	MeshComponent3D_Bgfx::ground_uniform(cobble, true, out);
	check("on, no turn given: offsets only (z 1, the mix layers too)", out[2] == 1.0f && out[3] == 1.0f && out[0] == 0.5f && out[1] == 0.12f);
	const float dirt[3] = { 0.7f, 0.15f, 1.0f };
	MeshComponent3D_Bgfx::ground_uniform(dirt, true, out);
	check("on, turned all the way (z 2)", out[2] == 2.0f);
	const float wild[3] = { 0.7f, 0.15f, 9.0f };
	MeshComponent3D_Bgfx::ground_uniform(wild, true, out);
	check("the turn is clamped to 1", out[2] == 2.0f);
	const float macroOnly[3] = { 0.0f, 0.2f, 1.0f };
	MeshComponent3D_Bgfx::ground_uniform(macroOnly, true, out);
	check("a material with only the macro variation is not hex-tiled", out[2] == 0.0f && out[1] == 0.2f);
	const float none[3] = { 0.0f, 0.0f, 0.0f };
	MeshComponent3D_Bgfx::ground_uniform(none, true, out);
	check("a material that is not detiled: its texture plain, its mix layers hex-tiled", out[0] == 0.0f && out[1] == 0.0f
		&& out[2] == 0.0f && out[3] == 1.0f);
	const float mixTurned[3] = { 0.0f, 0.0f, 1.0f };
	MeshComponent3D_Bgfx::ground_uniform(mixTurned, true, out);
	check("detile=\"0 0 1\": turned mix layers, no detile of the texture", out[2] == 0.0f && out[3] == 2.0f);
	MeshComponent3D_Bgfx::ground_uniform(mixTurned, false, out);
	check("off: the mix layers read once", out[3] == 0.0f);

	QualityProfile profile;
	profile.read(R"({ "levels": { "ultra": { "hexTiling": true } },
		"platforms": { "android": { "levels": { "ultra": { "hexTiling": false } } } } })", { "desktop", "windows" });
	check("a level's hexTiling", profile.presets[size_t(Quality::Ultra)].hexTiling);
	check("off by default", !profile.presets[size_t(Quality::High)].hexTiling);
	QualityProfile phone;
	phone.read(R"({ "levels": { "ultra": { "hexTiling": true } },
		"platforms": { "android": { "levels": { "ultra": { "hexTiling": false } } } } })", { "android" });
	check("a phone can leave it off", !phone.presets[size_t(Quality::Ultra)].hexTiling);
	QualityPreset round;
	QualityPreset on;
	on.hexTiling = true;
	check("the preset's JSON carries it", read_quality_preset(quality_preset_json(on), round) && round.hexTiling);

	if (argc > 1) check_variants(argv[1]);

	if (failures) std::printf("%d failed\n", failures);
	else std::printf("all passed\n");
	return failures ? 1 : 0;
}
