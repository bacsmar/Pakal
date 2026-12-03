///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: GltfPbr.h
// Purpose: What a glTF material says about its metal and roughness, read from assimp's material: the
//          metallic-roughness texture, whether its red channel is the occlusion, the two factors
///////////////////////////////////////////////////////////////////////////////////////////////////////
#pragma once

#include <assimp/GltfMaterial.h>
#include <assimp/material.h>

#include <string>

namespace Pakal
{
	struct GltfPbr
	{
		std::string metallicRoughness;   // the texture's reference ("" none): roughness in G, metalness in B
		bool redIsOcclusion = false;     // its red channel is the occlusion (the material's occlusionTexture is the same image)
		float metallic = 1.0f;           // the factors the texture is multiplied by (glTF's defaults: 1, 1)
		float roughness = 1.0f;
	};

	// assimp 6 keeps the metallic-roughness texture under its own type (aiTextureType_GLTF_METALLIC_ROUGHNESS); older
	// versions kept it under aiTextureType_UNKNOWN, where the engine looked for it (and found nothing since assimp 6: no
	// model had its metal or roughness). The occlusion is glTF's occlusionTexture (assimp's lightmap slot).
	inline GltfPbr read_gltf_pbr(const aiMaterial& material)
	{
		GltfPbr pbr;
		aiString reference;
		if (material.GetTexture(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_METALLICROUGHNESS_TEXTURE, &reference) == AI_SUCCESS
			|| material.GetTexture(aiTextureType_UNKNOWN, 0, &reference) == AI_SUCCESS)
		{
			pbr.metallicRoughness = reference.C_Str();
		}
		aiString occlusion;
		if (!pbr.metallicRoughness.empty() && material.GetTexture(aiTextureType_LIGHTMAP, 0, &occlusion) == AI_SUCCESS)
		{
			pbr.redIsOcclusion = pbr.metallicRoughness == occlusion.C_Str();
		}
		ai_real value = 0;
		if (material.Get(AI_MATKEY_METALLIC_FACTOR, value) == AI_SUCCESS) pbr.metallic = float(value);
		if (material.Get(AI_MATKEY_ROUGHNESS_FACTOR, value) == AI_SUCCESS) pbr.roughness = float(value);
		return pbr;
	}
}
