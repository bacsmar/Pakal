// What the engine reads of a glTF material's metal and roughness (source/bgfx/GltfPbr.h), through the assimp it builds
// with: the metallic-roughness texture (assimp 6 moved it off aiTextureType_UNKNOWN, where the engine looked: no model had
// its metal or roughness), whether its red channel is the occlusion, and the two factors.
#include "bgfx/GltfPbr.h"

#include <assimp/Importer.hpp>
#include <assimp/scene.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

using namespace Pakal;

static int failures = 0;

static void check(bool condition, const char* what)
{
	std::printf("%s %s\n", condition ? "ok  " : "FAIL", what);
	if (!condition) ++failures;
}

// A triangle and four materials: an ORM texture that is also the occlusion; a metallic-roughness texture alone; factors
// alone; nothing
static const char* kGltf = R"({
 "asset": {"version": "2.0"},
 "buffers": [{"byteLength": 36, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
 "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
 "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
 "images": [{"uri": "orm.png"}, {"uri": "mr.png"}],
 "textures": [{"source": 0}, {"source": 1}],
 "materials": [
  {"name": "packed", "pbrMetallicRoughness": {"metallicRoughnessTexture": {"index": 0}, "metallicFactor": 0.5, "roughnessFactor": 0.8}, "occlusionTexture": {"index": 0}},
  {"name": "alone", "pbrMetallicRoughness": {"metallicRoughnessTexture": {"index": 1}}},
  {"name": "factors", "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.4}},
  {"name": "nothing"}
 ],
 "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}, {"primitives": [{"attributes": {"POSITION": 0}, "material": 1}]},
            {"primitives": [{"attributes": {"POSITION": 0}, "material": 2}]}, {"primitives": [{"attributes": {"POSITION": 0}, "material": 3}]}],
 "nodes": [{"mesh": 0}, {"mesh": 1}, {"mesh": 2}, {"mesh": 3}],
 "scenes": [{"nodes": [0, 1, 2, 3]}],
 "scene": 0
})";

static const aiMaterial* material_named(const aiScene* scene, const char* name)
{
	for (unsigned i = 0; i < scene->mNumMaterials; ++i)
	{
		aiString n;
		if (scene->mMaterials[i]->Get(AI_MATKEY_NAME, n) == AI_SUCCESS && std::strcmp(n.C_Str(), name) == 0) return scene->mMaterials[i];
	}
	return nullptr;
}

static bool near(float a, float b)
{
	return std::fabs(a - b) < 1e-4f;
}

int main()
{
	Assimp::Importer importer;
	const aiScene* scene = importer.ReadFileFromMemory(kGltf, std::strlen(kGltf), 0, "gltf");
	check(scene != nullptr, "assimp reads the glTF");
	if (!scene)
	{
		std::printf("  %s\n", importer.GetErrorString());
		std::printf("%d failed\n", failures);
		return 1;
	}
	const aiMaterial* packed = material_named(scene, "packed");
	const aiMaterial* alone = material_named(scene, "alone");
	const aiMaterial* factors = material_named(scene, "factors");
	const aiMaterial* nothing = material_named(scene, "nothing");
	check(packed && alone && factors && nothing, "its four materials are there");
	if (!(packed && alone && factors && nothing))
	{
		std::printf("%d failed\n", failures);
		return 1;
	}

	const GltfPbr p = read_gltf_pbr(*packed);
	check(p.metallicRoughness == "orm.png", "packed: the metallic-roughness texture is found");
	check(p.redIsOcclusion, "packed: its red is the occlusion (the occlusionTexture is the same image)");
	check(near(p.metallic, 0.5f) && near(p.roughness, 0.8f), "packed: its factors");

	const GltfPbr a = read_gltf_pbr(*alone);
	check(a.metallicRoughness == "mr.png", "alone: the metallic-roughness texture is found");
	check(!a.redIsOcclusion, "alone: its red is not the occlusion (glTF leaves it unused)");
	check(near(a.metallic, 1.0f) && near(a.roughness, 1.0f), "alone: glTF's default factors (1, 1)");

	const GltfPbr f = read_gltf_pbr(*factors);
	check(f.metallicRoughness.empty(), "factors: no texture");
	check(near(f.metallic, 0.0f) && near(f.roughness, 0.4f), "factors: not metal, roughness 0.4");

	const GltfPbr n = read_gltf_pbr(*nothing);
	check(n.metallicRoughness.empty() && !n.redIsOcclusion, "nothing: no texture");

	std::printf(failures ? "%d failed\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
