//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Cutting solids by planes, as Hammer's clipping tool, Carve and Make Hollow do: a
//          solid split into the parts in front of and behind a plane (each a convex solid with
//          the plane as a new side), a carver's shape taken out of the solids it meets (the
//          rest in convex pieces), and a solid made into walls round a hollow.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "map/Edit.h"
#include "map/Geometry.h"
#include "map/Map.h"
#include "map/Scene.h"

namespace vt::map
{

// A side on plane, as a VMF writes one: three points with (p0 - p1) x (p2 - p1) along the
// normal, the material and alignment taken from szLike (a side of the solid being cut).
[[nodiscard]] Side_t SideOnPlane( const CMap &map, const Plane_t &plane, const Side_t &like );
// solid as a new one for the map: ids of its own (from the counters), no span, no old owner.
[[nodiscard]] Solid_t AsNew( Solid_t solid, int &nNextId, int &nNextSide );

// The parts of solid in front of plane (where Distance is above zero) and behind it; nullopt
// where there is nothing. Sides the cut leaves without a face are dropped; Hammer++'s exact
// corners go, the planes stand. A solid with a displacement isn't cut.
struct ClipResult_t
{
	std::optional<Solid_t> m_Front;
	std::optional<Solid_t> m_Back;
};
[[nodiscard]] ClipResult_t ClipSolid( const CMap &map, const Solid_t &solid, const Plane_t &plane );

// Hammer's clipping tool: which part stays.
enum class ClipKeep_t
{
	CLIP_KEEP_FRONT,
	CLIP_KEEP_BACK,
	CLIP_KEEP_BOTH, // split: the back part becomes a solid of its own
};
// The objects' solids cut by plane; a solid the plane misses is left as it is. pAdded gets the
// new solids' object numbers (splitting).
[[nodiscard]] MapEdit_t ClipObjects( const CScene &scene, const std::vector<std::uint32_t> &objects, const Plane_t &plane, ClipKeep_t nKeep, std::vector<std::uint32_t> *pAdded );

// How Carve cuts a solid it meets.
enum class CarveStyle_t
{
	CARVE_STYLE_AUTO,      // slabs for a block or a wedge (the slanted face cut last), the fan for anything else
	CARVE_STYLE_HAMMER,    // by the carver's faces in turn, as Hammer does: a slanted face's cut runs right across the solid
	CARVE_STYLE_BOX_FIRST, // by the carver's box first, then its faces: no cut reaches past the carver's box
	CARVE_STYLE_FAN,       // as a round hole is built by hand: ends as slabs, a frame on the grid, then each layer as a ring of pieces, one a face: a cylinder leaves arch segments
};
struct CarveOptions_t
{
	CarveStyle_t m_nStyle = CarveStyle_t::CARVE_STYLE_AUTO;
	bool m_bGroup = false; // each carved solid's pieces in a group of their own (Hammer++'s GroupCarve)
	double m_flGrid = 0.0; // the editor's grid, which the fan's frame, the split between carvers and a cylinder's seams keep to (0: whole units)
};

// Carve: the carvers' shapes taken out of every other solid they overlap (hidden ones too):
// each such solid is cut by the carver's planes, the parts outside kept as solids of their
// own (the first in the solid's place, the rest new), the part inside gone. Outside Hammer's
// style the cut is rebuilt as a mapper would build it: the solids cut that make one convex
// solid together are merged first (a block left in pieces by an earlier carve), carvers
// meeting face to face are one shape (a torus's pieces, cut round in layers), carvers apart
// from each other first split a solid they share down the gap between them, on the grid where
// it can, and the fan's thin slivers are merged into a neighbour where the two make one convex
// solid. The carvers themselves stay. pAdded as above.
[[nodiscard]] MapEdit_t CarveObjects( const CScene &scene, const std::vector<std::uint32_t> &carvers, std::vector<std::uint32_t> *pAdded, const CarveOptions_t &options = {} );

// Make Hollow: each selected solid replaced by walls flWallWidth thick inside its faces (a
// negative width builds them outside), one solid a face, grouped; pAdded as above (the first
// wall takes the solid's place). Selected solids meeting face to face are one shape (a torus's
// pieces): no walls where they meet, one group for them all.
[[nodiscard]] MapEdit_t HollowObjects( const CScene &scene, const std::vector<std::uint32_t> &objects, double flWallWidth, std::vector<std::uint32_t> *pAdded );

} // namespace vt::map
