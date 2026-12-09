//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Height maps for the Terrain Generator (Verd 2026-12-09: "import noise and try to
//          guess which landform and type it is from said noise"): a greyscale picture read as
//          the ground's heights, and the generator's landform whose ground looks most like
//          it, with the feature size and roughness that bring the generator's own closest.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "map/Terrain.h"

namespace vt::map
{

// A picture's brightness as heights, 0 black to 1 white.
struct Heightmap_t
{
	int m_nWidth = 0;
	int m_nHeight = 0;
	int m_nBits = 8;               // as the file stores a sample: 8 or 16
	int m_nSourceWidth = 0;        // as the file has it, before a big picture is made smaller
	int m_nSourceHeight = 0;
	std::vector<float> m_Heights;  // row by row from the picture's top
	// Between the samples: u across the picture (0 its left edge, 1 its right) and v up it
	// (0 its bottom, 1 its top), as the box's x and y run in the top view.
	[[nodiscard]] double At( double u, double v ) const;
};

// The biggest side kept: a picture past it is averaged down by a whole factor (a 16384 square
// would take a gigabyte as heights, and the displacements' points are far fewer).
constexpr int MAX_HEIGHTMAP_SIDE = 4096;

// A picture as heights: PNG (8 or 16 bits a sample), TGA, BMP, PSD, JPEG, GIF and PGM, colour
// taken by its luminance; or raw little-endian samples (.r16, and .raw whose size is a square
// of 16-bit samples, else of bytes), as terrain tools export them. Empty, with *pError, when
// it can't be read.
[[nodiscard]] std::optional<Heightmap_t> ReadHeightmap( std::span<const std::uint8_t> data, std::string_view szName, std::string *pError = nullptr );
[[nodiscard]] std::optional<Heightmap_t> ReadHeightmapFile( const std::string &szPath, std::string *pError = nullptr );

// The landform the generator makes that looks most like a picture's ground.
struct TerrainGuess_t
{
	TerrainKind_t m_nKind = TerrainKind_t::TERRAIN_KIND_HILLS;
	double m_flFeatureSize = 1024.0;
	double m_flRoughness = 0.5;
	// Every landform but the caves, closest first, with how far each is (0 the same).
	std::vector<std::pair<TerrainKind_t, double>> m_Ranked;
	std::string m_szWhy; // a sentence for the panel: the closest landforms, and what says so
};
// The picture stretched over the box and the generator's landforms (caves left out: a picture
// is one surface) measured alike: how its heights spread, its slopes, how far one way its
// shapes run, its rings round the middle, a slope across it, its levels, how craggy it is and
// how far its shapes reach. The closest landform is the one with a seed's ground nearest (two
// seeds, three feature sizes each, sampled once per box), then the feature size and roughness
// whose ground comes nearest, so the seed's ground without the picture is like it. current
// gives the rest (detail layers, the brushes' thickness).
[[nodiscard]] TerrainGuess_t GuessTerrain( const Heightmap_t &image, const Box_t &box, const TerrainParams_t &current );

} // namespace vt::map
