# Local lights

Point lights and spotlights besides the sun: a torch a character carries, a village's lanterns, the player's light at
night, a shot's flash. They light the models, the characters, the ground and the GPU grass.

## The engine

**Each frame.** The game hands the graphics system every light it has, from any thread:

```cpp
std::vector<Pakal::LocalLight> lights;   // LocalLights.h
graphics->set_local_lights(std::move(lights));
```

- A `LocalLight` has a `type` (Point or Spot), a `position`, a `direction` (a spot's axis), a `color` and an `intensity`,
  a `range` in meters where its light ends, and a spot's `innerAngle` and `outerAngle` (half angles, degrees).
- Render space: x east, y up, z south.

**Which are drawn.** The graphics system draws the lights whose light reaches nearest the focus (`set_scatter_focus`:
what the camera looks at). Each frame `pack_local_lights` picks them:

- **At most a limit.** The game sets it per quality level, `kMostLocalLights` at most (8).
- **Within a reach.** A light fades out over the last share of it, so none pops in or out.

```cpp
graphics->set_local_light_limits(most, reach, fade);   // e.g. 4, 40 m, 0.25
```

**In the shaders.** `pakal_local_lights.sh` holds `local_lights(worldPos, normal, wrap)`, used by `fs_pbr`, `fs_mesh` and
`fs_grass`.

- **Falloff.** Each light falls off smoothly to none at its range: a windowed inverse square, with no edge.
- **Spots.** A spot fades between its two cones.
- **Shadows.** Local lights cast no shadows.
- **Cost.** About a dozen operations per light and pixel. Phones take a lower limit.
- **Range and brightness.** The intensity does not scale with the range: a light with a longer range is as bright at its
  center and reaches farther, so it brings more light in all. Raise `range` to light a wider area, `intensity` to light
  it harder.
- **Old GPUs.** The arrays take 25 vec4 of fragment uniforms. A bare GLES 2 device guarantees only 16. Positions are in
  world space, so mediump (fp16) would lose precision far from the origin. Neither matters on the phones the games
  target (GLES 3). If one does, pack the positions relative to the camera and lower `kMostLocalLights`.

## The game's data: `LightSpec`

`game_genres/topdown/view/LightSpec.h` reads a light from JSON and places it at its owner each frame (`at(x, y, floor,
yaw, time, hour, seed)`). Nothing about a light is fixed in code:

```json
{ "type": "point", "color": [1.0, 0.55, 0.22], "intensity": 2.2, "range": 7,
  "height": 1.9, "offset": [0.35, 0.2],
  "flicker": { "amount": 0.25, "speed": 9 },
  "hours": { "from": 18.5, "to": 6.5, "fade": 1 } }
```

| key | what it is |
|---|---|
| `type` | `point` or `spot` |
| `color`, `intensity`, `range` | the light, and the meters where it ends |
| `height` | meters over the floor where it hangs |
| `offset` | `[right, ahead]` of its owner, turned with the owner (a torch held to one side) |
| `inner`, `outer`, `tilt` | a spot's cone (half angles) and its axis, in degrees down from the owner's facing |
| `flicker` | a flame's waver: its share of the intensity, and how fast. Each owner has its own seed, so flames do not waver together |
| `hours` | it shines only between these hours, over midnight too, fading over `fade` hours (needs a day cycle). From 0 to 24, the default, is all day |

## In a game

A game keeps its lights in its own data (a `lights.json`) and gives, for example:
- the player a light at night;
- an enemy type a torch;
- every prop whose model name holds "Lantern" a lantern;
- a shot a flash.

Each quality level's `localLights` (`game/quality.json`) is its limit.

Tests: `LocalLightsTests` (the choice and the packing), `LightSpecTests` (the data, the hours, the placing, the flicker).
