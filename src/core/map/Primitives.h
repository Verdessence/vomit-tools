//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: New objects as Hammer makes them, ready to add to a map with AddObjects (which gives
//          them ids): the block tool's primitives (block, wedge, cylinder, spike, sphere) and
//          the entity tool's point entities.
//
//===========================================================================//
#pragma once

#include <string_view>
#include <vector>

#include "map/Fgd.h"
#include "map/Geometry.h"
#include "map/Map.h"

namespace vt::map
{

// What a new solid's faces get.
struct FaceDefaults_t
{
	std::string_view m_szMaterial = "DEV/DEV_MEASUREGENERIC01";
	double m_flTextureScale = 0.25;
	int m_nLightmapScale = 16;
	Color_t m_Color{ 0, 128, 255 }; // the editor colour Hammer gives each new solid
};

// A box filling box, its textures aligned to the world as Hammer aligns a new block's: floors
// and ceilings along x and -y, walls along their horizontal axis and -z. Its text is kept in
// map's store.
[[nodiscard]] Solid_t MakeBlock( const CMap &map, const Box_t &box, const FaceDefaults_t &faces );

// Hammer's other single-brush primitives, filling box. As Hammer++ makes them, each takes the
// view it was drawn in for its axis: a cylinder's round side and a wedge's triangle show in that
// view, a spike points at whoever looks through it. In the top view a cylinder's ring starts at
// the top (+y) going clockwise, and the wedge's right angle is at the bottom right (max x, min y).
// nSides is Hammer's Faces box: a cylinder's and spike's sides, a sphere's slices round (as many
// bands up), a torus's pieces round and the sides of its tube. A torus is no convex solid: it is
// made of one solid a piece round its ring (MakePrimitiveSolids).
enum class Primitive_t
{
	PRIMITIVE_BLOCK,
	PRIMITIVE_WEDGE,
	PRIMITIVE_CYLINDER,
	PRIMITIVE_SPIKE,
	PRIMITIVE_SPHERE,
	PRIMITIVE_TORUS,
};
// The view's axes, as world axes (0 x, 1 y, 2 z) that run right and up its screen; the third
// points at the viewer. The top view's is the default.
struct PrimitiveView_t
{
	int m_nRight = 0;
	int m_nUp = 1;
	bool operator==( const PrimitiveView_t & ) const = default;
};
// A torus gives its first piece here; MakePrimitiveSolids gives them all.
[[nodiscard]] Solid_t MakePrimitive( const CMap &map, Primitive_t nKind, const Box_t &box, const FaceDefaults_t &faces, int nSides, const PrimitiveView_t &view = {} );
// The primitive's solids: one for every kind but the torus, whose ring lies in the view (its
// outside touching the box as a cylinder's does) and whose tube is as thick as the box is deep,
// made thinner where it would close the hole in the middle.
[[nodiscard]] std::vector<Solid_t> MakePrimitiveSolids( const CMap &map, Primitive_t nKind, const Box_t &box, const FaceDefaults_t &faces, int nSides, const PrimitiveView_t &view = {} );
// A convex solid from its faces (each wound either way): planes through them, the sides facing
// out, textures world-aligned.
[[nodiscard]] Solid_t SolidFromFaces( const CMap &map, const std::vector<std::vector<Point_t>> &polygons, const FaceDefaults_t &faces );

// A point entity of szClass at origin, with the keys Hammer writes for a new one: the classname,
// then every key the game data gives a default (spawnflags: the flags ticked by default) in name
// order, then the origin; in the editor, the class's colour. Without the class in pFgd, only the
// classname and origin. Its text is kept in map's store.
[[nodiscard]] Entity_t MakePointEntity( const CMap &map, const CFgd *pFgd, std::string_view szClass, const Point_t &origin );

// A surface decal at the picked point, using the texture toolbar's current material.
[[nodiscard]] Entity_t MakeDecal( const CMap &map, Point_t origin, std::string_view szMaterial );

// An overlay's frame and U/V ranges match Hammer's wall and floor orientation. Half extents
// are world units in its projection plane. A transition also gets its water-side list/defaults.
[[nodiscard]] Entity_t MakeOverlay( const CMap &map, Point_t origin, Point_t normal, int nSide, std::string_view szMaterial, std::array<double, 2> halfSize = { 64, 64 }, bool bTransition = false );

} // namespace vt::map
