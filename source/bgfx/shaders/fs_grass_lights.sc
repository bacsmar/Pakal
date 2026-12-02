$input v_normal, v_color0, v_worldpos, v_texcoord0

// fs_grass with the local lights built in (a frame that has a light: BgfxGrass::set_lights_program)
#define PAKAL_LIGHTS 1
#include "fs_grass.sh"
