# Modular characters

A character made of parts: the player picks a body, a head, hair and gear, and the game draws the result as one
skinned model in one draw call. The parts are skinned to the same skeleton, matched by bone names. Assembly happens
once, when the character is made or changed, so nothing of the assembly costs anything per frame.

## The recipe

`Pakal::CharacterRecipe` (`source/CharacterRecipe.h`) is plain data with no backend. A game builds it in its
customization menu, saves it with the profile and sends it over the network instead of a mesh.

```json
{
  "skeleton": "characters/base_rig.glb",
  "parts": [
    { "slot": "body",  "file": "characters/body_female.glb" },
    { "slot": "head",  "file": "characters/heads.glb", "mesh": "Head_03" },
    { "slot": "hair",  "file": "characters/hair_long.glb" },
    { "slot": "torso", "file": "characters/jacket.glb" }
  ],
  "shapes": { "masculineFeminine": 1.0, "defaultHeavy": 0.3 },
  "foldBones": ["hair_dyn_"],
  "textures": { "T_Atlas.png": "palettes/T_Atlas_3.png" }
}
```

| Field | Meaning |
|---|---|
| `skeleton` | The file whose bones (hierarchy and rest pose) and animation clips the character takes. Empty means the first part's. It may be a whole character with its own skinned mesh (its mesh is left out): the parts are then bound at the pose its skin was bound in, which may not be its rest pose (below). |
| `parts` | One per slot. `file` is a model skinned to the skeleton. `mesh` takes only the meshes of that name, for a file that holds every variant. A part with no bones (a hat, a rigid shield) follows the bone named like the node it hangs from in its own file. |
| `shapes` | Blend shapes baked into the vertices at assembly, by name (body build, a face's expression). A part without that shape is left as it is. The assembled model has no blend shapes left, so they cost nothing at run time. |
| `foldBones` | Bone name prefixes whose weights go to the nearest bone above them. Use them for a rig over the skinning limit of 64 bones, for example dynamic hair bones, or fingers that a top-down camera never shows. |
| `textures` | Textures put in place of the parts' own, by the file name a part's material names: `{"T_Atlas.png": "palettes/T_Atlas_3.png"}`. A variant painted with its own palette over parts every variant shares. A texture embedded in the parts (a pack's atlas in every `.glb`) is named by its glTF image `name`, with no extension: `{"T_HumanSpecies_01ColorMap": "palettes/enclave_p1.png"}`. The parts then ship once and each recipe colours them. The swap is made as each part is read, so the parts still share one material and draw in one call. An embedded texture that was replaced is left out of the model. |

Relative files are taken from the recipe's folder (`from_json(text, baseDir, error)`). `to_json()` writes it back.

## Assembling

`MeshComponent3D_Bgfx::load_character(recipe)` assembles the parts (`CharacterAssembly`) into one Assimp scene and
loads it the same way a model file is loaded: textures, materials, clips, the pose workers and attachments all work as
for any skinned model. The assembly does these things:

- **Bones:** each part's bones are matched to the skeleton's by name. Bones that no vertex uses are left out, and the
  folded bones are merged into their parent. More than 64 bones left is refused, with the count.
- **Materials and textures:** materials that are the same (texture, color, blend mode) are kept once, and so are
  embedded textures with the same bytes. Parts painted from one atlas, as a pack's are, draw in one call. The log line
  says how many materials are drawn.
- **Shapes:** baked as `vertex + weight x (shape vertex - vertex)`, positions and normals.
- **Clips:** they come from the skeleton file, and any clips borrowed onto the model afterwards work as before. They
  are not copied into each character: the model borrows them from the skeleton's file (`AssembledCharacter::clipsFrom`),
  read once and shared by every character on that skeleton. The skeleton files read are kept for the next characters
  (the last four; `forget_character_skeletons()` lets them go).
- **Bind pose:** a part's bones get offsets against the skeleton's rest pose. A skeleton file that has a skinned mesh of
  its own gives the bind pose instead: each joint where its skin's inverse bind matrix puts it, in the space of the
  parent of its top joint (the one nearest the scene's root, when a skin reduced under the limit has several). An
  exported character often stands in its first frame's pose, not its bind pose, and its bones may carry scales its
  clips never animate (a caricature's big head and hands); the parts then wear that skeleton as its own mesh does,
  with no separate rig file at the bind pose.

`MeshComponent3D_Bgfx::decode_character(recipe)` is the same in two halves, as `decode(path)` is for a model file: it
assembles and builds the model on any thread, and `upload()` makes its GPU resources on the graphics thread. A level
with many recipes assembles them side by side (a recipe of 20 parts is about a quarter second of one core on a phone).

The log reports what was assembled, for example
`character assembled: 3 parts, 3 meshes, 19 bones, 1 materials drawn, 1 textures, 27 clips`.

## In a TopDown look

A character's look (`CharacterViewComponent::Look`) takes a recipe where it takes a model file:

```json
{ "recipe": "characters/onlooker_a.json", "recipes": [ "characters/onlooker_b.json", { "parts": [ ... ] } ],
  "height": 1.75, "clips": { "idle": ["Idle"], "move": ["Walk"] } }
```

- `recipe` is one recipe: inline, or a recipe file's path, whose parts' relative files are taken from the file's
  folder. `recipes` adds more, one variant each, after `recipe`, as `variants` does for model files. When a look has
  recipes, they stand for `model` and `variants`. A recipe that does not read is logged and left out.
- The look's other fields (`clips`, `height`, `actions`, `weapons`, `held`, `marks`) work as they do for a model. The
  clips are the recipe skeleton's.
- `LevelRuntime::add_view(actor, look, defaults, onMark, clay, dents, variant)` draws the recipe `variant` (modulo how
  many there are). `LevelRuntime::character_model(look, variant)` gives the model alone, for a game's own pool.
- Each recipe is assembled once per level (`LevelRuntime::character`): its copies share it, as a model file's copies
  share its prototype, until `end()`. A crowd of many people drawn from a few recipes costs a few assemblies, and the
  package carries only the parts.

## Trying it

- `tools/modular/split_character.py` (Blender) cuts a skinned character into head, torso and legs. It gives the
  torso and the legs a `defaultHeavy` shape. The free kits' characters share one skeleton and one atlas, so parts of
  two of them make one character:

  ```
  blender -b -P tools/modular/split_character.py -- Characters_Lis_SingleWeapon_UAL.glb out Lis
  blender -b -P tools/modular/split_character.py -- Characters_Matt_SingleWeapon_UAL.glb out Matt
  ```
- `PakalMeshViewer <recipe>.json` shows a recipe: a `.json` model is read as one. With Lis's torso and legs, Matt's
  head and Lis's skeleton, it plays Lis's clips in one draw.
- `CharacterAssemblyTests` writes two tiny glTF parts and checks the merge, the shared material, the baked shape, the
  folded bone, the texture swap, a skeleton whose rest pose is not its bind pose, and the limits.

## Not yet

- **Colors by slot:** recoloring by slot (skin, hair, cloth) by writing a palette texture at assembly. A whole texture can be swapped already (`textures`): a game paints each variant's palette offline.
- **Packs that ship FBX only** (some commercial modular packs): an offline converter to glTF that keeps the blend shapes and bone
  names. Their files are licensed to their buyer and never enter the engine's repository.
- **Recipes over the network.**
- **A cache of the parts read.** `decode_character` assembles on any thread, the skeleton is read once and its clips
  shared; each recipe still reads its parts' files again, and recipes sharing a part each upload its textures. Measured
  on a level's 28 character recipes, only a quarter of the part reads are repeats: a cache of them would save little.
- **Random recipes:** a look built from slots and choices ("any of these heads") instead of a list of whole recipes.
