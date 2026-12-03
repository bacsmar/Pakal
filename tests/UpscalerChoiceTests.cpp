// Which upscaler each GPU gets (source/bgfx/UpscalerChoice.h): GSR on a phone's GPU, FSR on a computer's, the plain stretch
// when nothing else is there; a launch's PAKAL_UPSCALER picks one only when it is there. (Before it, a phone asking for
// "FSR" got FSR 1's two full-screen passes: on a Mali-T880, 5 FPS where a plain stretch held 60.)
// With the build's compiled shaders (argument: their folder), GSR's program is made on bgfx's Noop renderer and declares
// the uniforms the engine sets (u_gsr0, u_gsr1, s_gsrInput): a name changed on one side only would leave GSR unfed.
#include "bgfx/UpscalerChoice.h"

#include <bgfx/bgfx.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace Pakal;

static int failures = 0;

static void expect(const char* what, UpscalerKind got, UpscalerKind wanted)
{
	if (got != wanted)
	{
		std::printf("FAIL %s: %s, wanted %s\n", what, upscaler_name(got), upscaler_name(wanted));
		++failures;
		return;
	}
	std::printf("ok   %s\n", what);
}

static bgfx::ShaderHandle load_shader(const std::string& path)
{
	std::ifstream in(path, std::ios::binary);
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (bytes.empty()) return BGFX_INVALID_HANDLE;
	return bgfx::createShader(bgfx::copy(bytes.data(), uint32_t(bytes.size())));
}

static void check(bool condition, const char* what)
{
	std::printf("%s %s\n", condition ? "ok  " : "FAIL", what);
	if (!condition) ++failures;
}

// GSR's shaders as the build made them: the program is made and the uniforms are the engine's
static void check_gsr_shaders(const std::string& folder)
{
	bgfx::renderFrame();   // before init: bgfx renders on this thread
	bgfx::Init init;
	init.type = bgfx::RendererType::Noop;
	if (!bgfx::init(init))
	{
		check(false, "bgfx's Noop renderer starts");
		return;
	}
	const bgfx::ShaderHandle vs = load_shader(folder + "/vs_post.bin"), fs = load_shader(folder + "/fs_gsr.bin");
	check(bgfx::isValid(vs) && bgfx::isValid(fs), "vs_post.bin and fs_gsr.bin are built");
	if (bgfx::isValid(fs))
	{
		bgfx::UniformHandle uniforms[16];
		const uint16_t count = bgfx::getShaderUniforms(fs, uniforms, 16);
		bool gsr0 = false, gsr1 = false, input = false;
		for (uint16_t i = 0; i < count && i < 16; ++i)
		{
			bgfx::UniformInfo info;
			bgfx::getUniformInfo(uniforms[i], info);
			gsr0 |= std::strcmp(info.name, "u_gsr0") == 0;
			gsr1 |= std::strcmp(info.name, "u_gsr1") == 0;
			input |= std::strcmp(info.name, "s_gsrInput") == 0;
		}
		check(gsr0 && gsr1, "fs_gsr declares u_gsr0 and u_gsr1");
		check(input, "fs_gsr samples s_gsrInput");
	}
	if (bgfx::isValid(vs) && bgfx::isValid(fs))
	{
		const bgfx::ProgramHandle program = bgfx::createProgram(vs, fs, true);
		check(bgfx::isValid(program), "GSR's program is made");
		if (bgfx::isValid(program)) bgfx::destroy(program);
	}
	bgfx::frame();
	bgfx::shutdown();
}

int main(int argc, char* argv[])
{
	using K = UpscalerKind;
	// by the GPU's kind
	expect("phone: GSR", edge_upscaler(true, true, true), K::Gsr);
	expect("phone without GSR: the plain stretch, never FSR", edge_upscaler(true, false, true), K::Bilinear);
	expect("computer: FSR", edge_upscaler(false, true, true), K::Fsr);
	expect("computer without FSR: GSR", edge_upscaler(false, true, false), K::Gsr);
	expect("computer with neither: the plain stretch", edge_upscaler(false, false, false), K::Bilinear);
	// a launch's switch
	expect("phone, PAKAL_UPSCALER=fsr: GSR, FSR is never used on a phone", edge_upscaler(true, true, true, "fsr"), K::Gsr);
	expect("phone, PAKAL_UPSCALER=fsr, no GSR: the plain stretch", edge_upscaler(true, false, true, "fsr"), K::Bilinear);
	expect("computer, PAKAL_UPSCALER=fsr", edge_upscaler(false, true, true, "fsr"), K::Fsr);
	expect("computer, PAKAL_UPSCALER=gsr", edge_upscaler(false, true, true, "gsr"), K::Gsr);
	expect("PAKAL_UPSCALER=bilinear: no edge upscaler", edge_upscaler(false, true, true, "bilinear"), K::Bilinear);
	expect("PAKAL_UPSCALER=gsr where it is missing: the GPU's own", edge_upscaler(false, false, true, "gsr"), K::Fsr);
	expect("PAKAL_UPSCALER=fsr on a phone without it: GSR", edge_upscaler(true, true, false, "fsr"), K::Gsr);
	expect("PAKAL_UPSCALER=nonsense: the GPU's own", edge_upscaler(true, true, true, "nonsense"), K::Gsr);
	// names
	expect("named gsr", upscaler_named("gsr", K::Bilinear), K::Gsr);
	expect("named fsr", upscaler_named("fsr", K::Bilinear), K::Fsr);
	expect("named nothing", upscaler_named(nullptr, K::Fsr), K::Fsr);
	if (upscaler_allowed(true, K::Fsr) || !upscaler_allowed(true, K::Gsr) || !upscaler_allowed(false, K::Fsr))
	{
		std::printf("FAIL upscaler_allowed\n");
		++failures;
	}
	if (is_edge_upscaler(K::Bilinear) || !is_edge_upscaler(K::Gsr) || !is_edge_upscaler(K::Fsr))
	{
		std::printf("FAIL is_edge_upscaler\n");
		++failures;
	}
	if (argc > 1) check_gsr_shaders(argv[1]);

	std::printf(failures ? "%d failed\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
