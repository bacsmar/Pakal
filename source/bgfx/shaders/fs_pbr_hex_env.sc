$input v_normal, v_texcoord0, v_worldpos, v_tangent, v_texcoord1

// fs_pbr with both hex-tiling and the reflections built in (a hex-tiled ground at a level with both)
#define PAKAL_HEX_TILING 1
#define PAKAL_REFLECTIONS 1
#include "fs_pbr.sh"
