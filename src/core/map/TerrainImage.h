//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Height maps for the Terrain Generator (Verd 2026-12-09: "import noise and try to
//          guess which landform and type it is from said noise"): a greyscale picture read as
//          the ground's heights, and the generator's landform whose ground looks most like
//          it, with the feature size and roughness that bring the generator's own closest.
//          Also the way back (Verd 2026-12-09, "height map converter"): displacements' heights
//          as a picture, and a height map written in another format, size or range.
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

class CScene;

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

// The files a height map is written as, by the name's extension: PNG (16 bits a sample unless
// 8 are asked for; stb writes only 8-bit PNGs, so the 16-bit ones are our own), PGM (8 or 16),
// TGA, BMP and JPEG (8), .r16 (16-bit little-endian, no header) and .raw (16-bit little-endian
// unless 8, no header; it reads back only when square, as there is nothing to say its size).
enum class HeightmapFormat_t
{
	HEIGHTMAP_FORMAT_PNG,
	HEIGHTMAP_FORMAT_PGM,
	HEIGHTMAP_FORMAT_TGA,
	HEIGHTMAP_FORMAT_BMP,
	HEIGHTMAP_FORMAT_JPG,
	HEIGHTMAP_FORMAT_R16,
	HEIGHTMAP_FORMAT_RAW,
};
// The format a name's extension says; empty for one not written.
[[nodiscard]] std::optional<HeightmapFormat_t> HeightmapFormatFor( std::string_view szName );
// Whether a format can keep 16 bits a sample (PNG, PGM, .r16 and .raw).
[[nodiscard]] bool HeightmapFormatHasSixteenBits( HeightmapFormat_t nFormat );
// The file's bytes: nBits 8 or 16 where the format can choose (else its own), heights clamped
// to 0-1. Empty when the map is empty.
[[nodiscard]] std::vector<std::uint8_t> WriteHeightmap( const Heightmap_t &map, HeightmapFormat_t nFormat, int nBits = 16 );
// Written as the name's extension says.
[[nodiscard]] bool WriteHeightmapFile( const std::string &szPath, const Heightmap_t &map, int nBits = 16, std::string *pError = nullptr );

// What the converter does to a height map, in this order.
struct HeightmapConvert_t
{
	int m_nWidth = 0;          // 0 keeps it (or follows m_nHeight's change, keeping the shape)
	int m_nHeight = 0;
	bool m_bNormalise = false; // stretched so its lowest is black and its highest white
	bool m_bInvert = false;    // white low and black high
	bool m_bFlipVertical = false;
	bool m_bFlipHorizontal = false;
};
// Resized bilinearly (averaging down when made smaller, so no detail aliases); sides up to
// MAX_HEIGHTMAP_SIDE * 4.
[[nodiscard]] Heightmap_t ConvertHeightmap( const Heightmap_t &map, const HeightmapConvert_t &convert );

// Displacements as a height map: each solid's displacement triangles seen from above, the
// highest where they overlap.
struct DisplacementHeightmap_t
{
	Heightmap_t m_Map;          // lowest point black, highest white; the top at the greatest y
	Box_t m_Bounds;             // the displacements' bounds: x and y the picture, z its range
	std::size_t m_nDisplacements = 0;
	std::size_t m_nHoles = 0;   // pixels no displacement covers, filled from their neighbours
};
// The objects' displacements (every solid's when empty). nLongSide is the picture's longer
// side; 0 takes the points' own spacing (one pixel a point of the densest displacement), at
// most MAX_HEIGHTMAP_SIDE. Empty, with *pError, when none of them has a displacement.
[[nodiscard]] std::optional<DisplacementHeightmap_t> HeightmapFromDisplacements( const CScene &scene, std::span<const std::uint32_t> objects, int nLongSide = 0, std::string *pError = nullptr );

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
