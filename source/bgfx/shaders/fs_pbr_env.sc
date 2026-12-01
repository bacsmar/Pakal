$input v_normal, v_texcoord0, v_worldpos, v_tangent, v_texcoord1

// fs_pbr with the sky's reflections built in (a quality level's "reflections" on: BgfxGraphicsSystem::lit_program)
#define PAKAL_REFLECTIONS 1
#include "fs_pbr.sh"
