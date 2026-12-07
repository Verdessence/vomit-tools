//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The terrain generator: a box filled with displacements (hills, mountains, a ravine,
//          mesas, a cave) from one height field, so neighbouring tiles meet edge to edge,
//          ready for AddObjects.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "map/Geometry.h"
#include "map/Map.h"
#include "map/Primitives.h"

namespace vt::map
{

enum class TerrainKind_t
{
	TERRAIN_KIND_HILLS,     // rolling noise
	TERRAIN_KIND_MOUNTAINS, // ridged noise: sharp crests, wide valleys
	TERRAIN_KIND_RAVINE,    // gentle ground cut by a winding gorge along the box's longer side
	TERRAIN_KIND_MESAS,     // noise in flat terraces with steep steps between
	TERRAIN_KIND_CAVE,      // a floor and a ceiling that close in on each other but for a winding tunnel
};

// What the box's sides do to the ground.
enum class TerrainEdge_t
{
	TERRAIN_EDGE_NONE,
	TERRAIN_EDGE_RISE, // up to the top at the sides: a bowl, mountains around a play area
	TERRAIN_EDGE_FALL, // down to the bottom at the sides: an island
};

struct TerrainParams_t
{
	TerrainKind_t m_nKind = TerrainKind_t::TERRAIN_KIND_HILLS;
	TerrainEdge_t m_nEdge = TerrainEdge_t::TERRAIN_EDGE_NONE;
	std::uint32_t m_nSeed = 1;
	double m_flTileSize = 512.0;  // each displacement's side, about (the box is split evenly)
	int m_nPower = 3;             // 2-4: 5, 9 or 17 points a side
	double m_flThickness = 16.0;  // the brushes under the displacements
	double m_flFeatureSize = 1024.0; // the noise's widest bumps
	int m_nOctaves = 5;           // finer noise layered over them
	double m_flRoughness = 0.5;   // how strong each finer layer is next to the one before
	double m_flWidth = 384.0;     // the ravine's or the tunnel's width
	int m_nTerraces = 4;          // mesas' levels
	bool m_bSlopeAlpha = true;    // steep ground painted with the second texture (alpha 255)
};

// Where the ground (or the cave's floor) is at (x, y), in world units, between the top of the
// brushes under it and the box's top (the cave's floor: up to its middle).
[[nodiscard]] double TerrainHeight( const TerrainParams_t &params, const Box_t &box, double x, double y );
// The cave's ceiling at (x, y): from the box's middle up to the bottom of the brushes over it.
[[nodiscard]] double CaveCeiling( const TerrainParams_t &params, const Box_t &box, double x, double y );

// Why a box and numbers make no terrain (empty when they do), and how many displacements
// they make.
[[nodiscard]] std::string TerrainProblem( const Box_t &box, const TerrainParams_t &params, std::size_t *pDisplacements = nullptr );

// The terrain's brushes, each with a displacement on its top face (and for a cave, a second
// row over them with one on its bottom face), materials from faces. Empty with pError when the
// box is too thin for the brushes, or would need too many tiles.
[[nodiscard]] std::vector<Solid_t> GenerateTerrain( const CMap &map, const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces, std::string *pError = nullptr );

// The most tiles one terrain may have.
constexpr std::size_t MAX_TERRAIN_TILES = 1024;

} // namespace vt::map
