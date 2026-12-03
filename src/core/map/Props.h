//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's props (prop_static and every entity with a model) as the 3D views draw them:
//          each model placed at its entity, turned and scaled, all in one mesh like the map's
//          own, so both renderers, picking and selection treat them as they treat brushes.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "map/Geometry.h"
#include "map/Instance.h"
#include "map/Mesh.h"
#include "model/Model.h"

namespace vt::map
{

class CScene;

// A model as loaded for the map, with what its materials are in the map's material table.
struct PropModel_t
{
	std::shared_ptr<const model::CModel> m_pModel;  // as the reference has it (the bind pose)
	std::vector<std::uint32_t> m_Materials;         // per model material: its index in the table
	std::vector<std::array<int, 2>> m_TextureSizes; // per model material: its base texture's size
	// As the game and Hammer show it: posed by the entity's DefaultAnim, or the model's first
	// sequence, at its first frame; null where that is the bind pose. The map's meshes draw it.
	std::shared_ptr<const model::CModel> m_pPosed;
};

// Where an entity's model stands: its origin, angles and scale, and the instance it is in.
struct PropPlacement_t
{
	std::uint32_t m_nObject = 0;
	std::uint32_t m_nModel = 0; // into the models
	Transform_t m_Transform;    // model space to the map's
};

// A model an entity shows, by its path and skin, for loading each once.
struct PropKey_t
{
	std::string m_szModel; // "models/props/crate.mdl"
	int m_nSkin = 0;
	int m_nBody = 0;
	std::string m_szSequence; // the entity's DefaultAnim, lower case; empty: the model's first sequence

	friend auto operator<=>( const PropKey_t &, const PropKey_t & ) = default;
};

// The models the scene's entities show, each once, and each entity that shows one (its object
// and the key's index).
struct PropList_t
{
	std::vector<PropKey_t> m_Keys;
	std::vector<std::pair<std::uint32_t, std::uint32_t>> m_Entities;
};

[[nodiscard]] PropList_t ListProps( const CScene &scene );

// Every placement's model in world space, batched by material and by chunks of flChunkSize
// (each prop goes in the chunk of its origin). Placements whose model has no triangles are
// left out.
// pSources, when given, gets each vertex's source: its placement's index and the vertex of
// that placement's model it is (the same model's vertices come out in the same order however
// they are posed, so a posed copy can be written over them).
[[nodiscard]] CMapMesh BuildPropMesh( std::span<const PropModel_t> models, std::span<const PropPlacement_t> placements, double flChunkSize = 1024.0, std::vector<std::pair<std::uint32_t, std::uint32_t>> *pSources = nullptr );

} // namespace vt::map
