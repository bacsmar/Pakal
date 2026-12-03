# Quality levels per game and per platform

Every game has its own quality levels. A light game's `low` can draw everything at full size; a heavy game's `ultra` on
a desktop can use effects that its `ultra` on a phone leaves out. The engine owns the mechanism: it reads the game's
file, lays the platform's keys over it, and picks the level a device starts at. The game owns the data.

Code: `source/QualityProfile.h` (no backend). Tests: `tests/QualityProfileTests.cpp`.

## Using it from a game

```cpp
#include "QualityProfile.h"

Pakal::QualityProfile profile;
std::string error;
if (!profile.read(ResourceMgr.read_text("Assets/mygame/game/quality.json"), &error))
    LOG_WARNING("quality.json: %s", error.c_str());     // the engine's defaults then
engine->graphics_system()->set_quality_profile(profile);
engine->graphics_system()->set_quality_level(savedLevel);   // -1 ("auto"): where the profile says this platform starts
```

Both calls work from any thread and take effect on the next frame. No game casts to the backend (ADR-0017).
The game's own keys, such as a level's `drawScale`, are in `profile.resolved`: the file as read for this platform.

## The file

```json
{
  "start": "high",
  "levels": {
    "low":    { "renderScale": 1, "postQuality": 0.3 },
    "ultra":  { "shadowMap": [0, 2048], "stableSsao": true }
  },
  "governor": { "steps": [60, 30], "thermal": { "stepDown": 3, "loadedStepDown": 2, "load": 0.7 } },
  "ssao": { "divisor": 2, "taps": 0, "boost": 1 },
  "platforms": {
    "android": { "start": "medium", "levels": { "ultra": { "shadowMap": [0, 1024], "stableSsao": false } } },
    "desktop": { "levels": { "ultra": { "fxaa": true } } }
  }
}
```

- **`levels`:** `low`, `medium`, `high`, `ultra`, `extreme`. A level the file does not name keeps the engine's defaults
  (`default_quality_preset`). A key a level leaves out keeps that level's default.
- **`platforms`:** this build's keys, general first: `android`; `desktop` then `windows`, `linux` or `mac`; `ios`. Each one
  that the file has is laid over the whole file. Objects merge key by key; anything else (a number, an array) is
  replaced. So `"platforms": {"android": {...}}` can change levels, `start`, `governor` or `ssao`.
- **`start`:** the level a device starts at when the player picks "auto". If it is left out, the device's own level is
  used (Android: from the system's version; desktop: ultra). `extreme` is never a start: it becomes `ultra`.
  `PAKAL_QUALITY` still wins, for a launch.
- **`governor`** and **`ssao`:** the frame governor's caps and thermal rule, and the screen-space occlusion's cost.

### A level's keys

| Key | Meaning |
|---|---|
| `shadowMap` `[min, max]` | The shadow map's size is kept within these (0: no bound). Also `shadowMapMin`, `shadowMapMax`. |
| `movingOnlyMap` | Under a lightmap, the map holds only what moves, at most this size (0: all of it). |
| `shadowTaps`, `shadowSpacing` | The shadow's filter: taps on each side (1 to 4) and their spacing in texels. |
| `fullCasters` | Characters and trees cast shadows with all their triangles. |
| `postQuality` | The most of the post-process's samples (0 to 1). |
| `fxaa` (or `antialias`), `bloom`, `clouds` | Edge smoothing, glow, the clouds' shadows (when the look has them). |
| `cutoutMsaa`, `stableSsao` | 4x MSAA on cutouts; the stable SSAO. |
| `hexTiling` | Grounds with `detile="a b"` read three times over a hex grid, so their repeats never line up (see below). Off by default. |
| `reflections` | The sky's reflections on shiny and metal surfaces (image-based lighting) and their strength: 0 off (the default), 1 as the sky is (see below). |
| `contactShadows` | Short shadows where things touch (a foot on the floor, a fold), their strength: 0 off (the default), 1 full (see below). |
| `renderScale` | The share of the screen the level draws at while it upscales, and the most the governor goes back up to. 0 or absent: the platform's own. |

`renderScale` is what keeps a light game sharp. Without it, a phone's lowest level starts at 40% of the screen (the
start meant for heavy games on old GPUs such as a Mali-T880). A game that says `"renderScale": 1` on its lowest level
is drawn at full size, and the governor still lowers the frame cap first if the device can't keep up.

## Examples

**A light game** (2D fighters, a card table): every device runs it at 60 fps.

```json
{ "start": "high",
  "levels": { "low": { "renderScale": 1 }, "medium": { "renderScale": 1 }, "high": { "renderScale": 1 } } }
```

**A heavy game:** the same `ultra` costs 0.2 ms on a desktop GPU and 10 fps on a tablet's Adreno 730, so each platform
gets its own `ultra`.

```json
{ "levels": { "ultra": { "shadowMap": [0, 2048], "stableSsao": true } },
  "platforms": { "android": { "levels": { "ultra": { "shadowMap": [0, 1024], "stableSsao": false } } } } }
```

## Hex-tiling

A ground material that already has `detile="a b"` in its `materials.xml` (`a`: how much the second read breaks the
tiling, `b`: the slow light and dark variation) is drawn with hex-tiling at the levels whose `hexTiling` is on. The
texture is read three times over a triangle grid; each grid vertex moves its read by a random offset and, if asked,
turns it. The reads are blended so the seams don't show as a soft cross-fade. The `b` variation still applies.

- The ground's mix layers (`mix="..."` and `mix2="..."`, the patches and the detail layer) are hex-tiled too, on any
  ground, detiled or not. A material with only mix layers can ask for turned tiles with `detile="0 0 1"`.
- `detile="a b turn"`: the third number (0 to 1) is how far each tile turns. It defaults to 0 (offsets only), which
  suits textures with a direction (bricks, paving, planks). Dirt, grass, sand and asphalt look best with 1.
- Cost: the weights are sharpened to the 15th power, so one tile carries more than 99% of the weight on about three
  quarters of the ground and only it is read; elsewhere three, blended. All at one mip level worked out once (`texture2DLod`, isotropic), no gradients, no trigonometry. On an
  Adreno 650 (a ground filling a 2160 px wide picture, extreme): +3.3 ms a frame (+8%) with offsets only, +4.4 ms
  (+11%) turned, measured with the original exponent 7 (half the ground blended; 15 halves that and looks the same, its
  phone cost is not measured yet); bgfx's example as it was cost +5.4 ms. On a desktop GPU it is within noise. Turn it on where the
  camera shows the ground's repeats; a game whose grass and camera hide them should leave it off on phones.
- Shader: `source/bgfx/shaders/pakal_hextile.sh`, ported from bgfx's example 49 (BSD 2-Clause) and Morten S.
  Mikkelsen's hextile-demo (MIT); both notices are in the file.

## Reflections

At the levels whose `reflections` is above 0, shiny and metal surfaces reflect the sky and the ground's light.

- **The cube.** The engine draws its sky (the same shader as on screen, clouds and sun included) into a cube, the
  ground's ambient color below the horizon, then blurs it down the mips: mip 0 is a mirror, the last one roughness 1
  (GGX importance sampling, 32 samples a texel). One frame draws the raw sky, the next frames one mip each. It is made
  again when the sky's colors, the sun or the clouds move, so a day cycle keeps it current. 64 px a face on GLES, 128
  on a computer; half floats where the GPU can draw into them. Nothing is made for a game that never asks for it.
- **The materials.** `fs_pbr` reads the cube in the reflected direction at its roughness's mip, weighed by Karis's
  analytic BRDF for phones (no lookup table). The reflection dims where the baked light (probes, lightmaps) says the
  sky is hidden, under an awning or in a room, and where a normal map bends it into the surface. `fs_mesh`'s plastic
  sheen (`u_style`) shows the cube too. Water keeps its own reflection.
- **Metal and roughness come from the model.** A glTF's metallic-roughness texture (G roughness, B metalness, times
  their factors), or its factors alone; the red channel is the occlusion only when the material's `occlusionTexture`
  is the same image. Only models with a normal map draw with `fs_pbr`; a model without one has no metal or roughness.
  Without reflections a metal shows the ambient's two colors (sky above, ground below).
- **Cost:** one cube read per lit pixel, plus the capture when the sky changes (a few tiny draws a frame for 6 or 7
  frames). Not yet measured on a phone.
- `PAKAL_REFLECTIONS=<strength>` (0: off) forces it for a launch, also in a tool that never sets a quality level.
- Code: `source/bgfx/BgfxEnvironment.*`, `EnvironmentRules.h`, `shaders/pakal_env.sh`, `fs_env_sky.sc`,
  `fs_env_filter.sc`; glTF's metal and roughness: `source/bgfx/GltfPbr.h`.

## Contact shadows

At the levels whose `contactShadows` is above 0, the ambient occlusion's pass also marches each pixel eight steps toward
the sun over the frame's depth, at half the picture's size, from a little off its surface; a surface in the way, closer to
the camera by less than a thickness, puts the pixel in its shadow, softer the farther along the ray. The look's post
settings say how far (`contactReach`, 0.6 m) and how thick (`contactThickness`, 0.8 m): a camera from above wants a
thicker one (a body seen from overhead is deep), a close one a thinner one (0.4 m). They catch what the shadow map is too coarse
for: feet on the floor, a character against a wall, props on a table. The occlusion's blur smooths them.

- They darken the pixel in the post-process, as the occlusion does, so they need the post-process on (a game's look);
  the pass runs for them even with the occlusion off.
- Their code is only in the pass's variant (`fs_ao_contact`): with them off, `fs_ao` carries none of it.
- `PAKAL_CONTACT_SHADOWS=<strength>` (0: off) forces them for a launch; `PAKAL_AO_VIEW=2` shows the pass's raw output.
- Cost: not yet measured on a phone.

## Live tuning

The MCP's `get_settings` lists every level's preset in this file's form. `set_settings {"preset": {...}}` (or
`pakal_device.py set preset.shadowMap ...`) changes the current level live, with the same reader.

## Later

A GPU tier key (for example `mali-t8xx` or `adreno-7xx`) will slot into the same chain after the platform's keys.
`UpscalerChoice.h` already tells a phone's GPU from a computer's.
