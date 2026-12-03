$input v_normal, v_texcoord0, v_worldpos, v_tangent, v_texcoord1

// fs_pbr_hex_env with the local lights built in (a frame that has a light: BgfxGraphicsSystem::lights_program)
#define PAKAL_LIGHTS 1
#define PAKAL_HEX_TILING 1
#define PAKAL_REFLECTIONS 1
#include "fs_pbr.sh"
