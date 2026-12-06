//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Clip.h.
//
//===========================================================================//
#include "Clip.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>

#include "map/Brushes.h"
#include "map/Faces.h"

namespace vt::map
{

namespace
{

constexpr double ON_PLANE = 0.01; // how far from a plane a corner may be and still be on it
// How far a face's normal may lean off square to an axis and the face still run along it: a
// saved map's cylinder has its planes through rounded corners, which lean them by a few
// millionths (0.02 units over a side 192 high at this).
constexpr double ALONG = 1e-4;
constexpr double SLIVER = 8.0;    // a carved piece thinner than this (Thickness) is a sliver

//-----------------------------------------------------------------------------
// Purpose: Where the solid's corners are relative to the plane: any in front, any behind.
//-----------------------------------------------------------------------------
std::pair<bool, bool> Straddles( const SolidGeometry_t &shape, const Plane_t &plane )
{
	bool bFront = false, bBack = false;
	for ( const FaceGeometry_t &face : shape.m_Faces )
	{
		for ( const Point_t &p : face.m_Points )
		{
			const double fl = plane.Distance( p );
			bFront = bFront || fl > ON_PLANE;
			bBack = bBack || fl < -ON_PLANE;
		}
	}
	return { bFront, bBack };
}

//-----------------------------------------------------------------------------
// Purpose: The solid's sides that still have a face, Hammer++'s corners dropped (the planes
//          are what stand), as a solid of its own; nullopt when nothing is left.
//-----------------------------------------------------------------------------
std::optional<Solid_t> Trim( Solid_t solid )
{
	for ( Side_t &side : solid.m_Sides )
	{
		side.m_PlusVertices.clear();
	}
	const SolidGeometry_t shape = BuildSolid( solid );
	if ( ( shape.m_nProblems & ( SOLID_PROBLEM_EMPTY | SOLID_PROBLEM_OPEN ) ) != 0 || shape.m_Faces.size() < 4 )
	{
		return std::nullopt;
	}
	std::vector<Side_t> kept;
	for ( std::uint32_t nSide = 0; nSide < solid.m_Sides.size(); nSide++ )
	{
		if ( shape.FindFace( nSide ) )
		{
			kept.push_back( std::move( solid.m_Sides[ nSide ] ) );
		}
	}
	solid.m_Sides = std::move( kept );
	solid.m_bChanged = true;
	return BuildSolid( solid ).IsValid() ? std::optional{ std::move( solid ) } : std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Plane_t Flipped( const Plane_t &plane )
{
	return { Scale( plane.m_Normal, -1.0 ), -plane.m_flDistance };
}

//-----------------------------------------------------------------------------
// Purpose: The same plane, moved flBy along its normal.
//-----------------------------------------------------------------------------
Plane_t Shifted( const Plane_t &plane, double flBy )
{
	return { plane.m_Normal, plane.m_flDistance + flBy };
}

//-----------------------------------------------------------------------------
// Purpose: The world axis a plane is square to, if it is.
//-----------------------------------------------------------------------------
std::optional<std::size_t> SquareAxis( const Plane_t &plane )
{
	const Point_t &n = plane.m_Normal;
	const auto nAxis = static_cast<std::size_t>( std::ranges::max_element( n, {}, []( double fl ) { return std::abs( fl ); } ) - n.begin() );
	if ( std::abs( n[ nAxis ] ) < 1.0 - 1e-9 )
	{
		return std::nullopt;
	}
	return nAxis;
}

//-----------------------------------------------------------------------------
// Purpose: Whether a carver is a block: six faces, each square to an axis.
//-----------------------------------------------------------------------------
bool IsBlock( const SolidGeometry_t &carver )
{
	return carver.m_Faces.size() == 6 && std::ranges::all_of( carver.m_Faces, []( const FaceGeometry_t &face ) { return SquareAxis( face.m_Plane ).has_value(); } );
}

//-----------------------------------------------------------------------------
// Purpose: A convex solid's volume, by tetrahedra from the average of its corners.
//-----------------------------------------------------------------------------
double Volume( const SolidGeometry_t &shape )
{
	Point_t centre{};
	std::size_t nPoints = 0;
	for ( const FaceGeometry_t &face : shape.m_Faces )
	{
		for ( const Point_t &p : face.m_Points )
		{
			centre = Add( centre, p );
			nPoints++;
		}
	}
	centre = Scale( centre, 1.0 / static_cast<double>( std::max<std::size_t>( nPoints, 1 ) ) );
	double flVolume = 0.0;
	for ( const FaceGeometry_t &face : shape.m_Faces )
	{
		for ( std::size_t i = 1; i + 1 < face.m_Points.size(); i++ )
		{
			const Point_t &a = face.m_Points[ 0 ];
			flVolume += std::abs( Dot( Subtract( a, centre ), Cross( Subtract( face.m_Points[ i ], a ), Subtract( face.m_Points[ i + 1 ], a ) ) ) ) / 6.0;
		}
	}
	return flVolume;
}

//-----------------------------------------------------------------------------
// Purpose: A convex solid's thickness: three times its volume over its area (a slab's is its
//          depth, near enough, for one much wider than deep).
//-----------------------------------------------------------------------------
double Thickness( const SolidGeometry_t &shape )
{
	double flArea = 0.0;
	for ( const FaceGeometry_t &face : shape.m_Faces )
	{
		for ( std::size_t i = 1; i + 1 < face.m_Points.size(); i++ )
		{
			const Point_t &a = face.m_Points[ 0 ];
			flArea += Length( Cross( Subtract( face.m_Points[ i ], a ), Subtract( face.m_Points[ i + 1 ], a ) ) ) / 2.0;
		}
	}
	return flArea > 0.0 ? 3.0 * Volume( shape ) / flArea : 0.0;
}

//-----------------------------------------------------------------------------
// Purpose: The volume of what shape and carver have in common, each plane moved in by
//          flInset first; 0 when they don't overlap. One pass over both sets of planes, which
//          a sphere's many faces make far cheaper than clipping the solid by each in turn.
//-----------------------------------------------------------------------------
double OverlapVolume( const SolidGeometry_t &shape, const SolidGeometry_t &carver, double flInset = 0.0 )
{
	std::vector<Plane_t> planes;
	for ( const SolidGeometry_t *pShape : { &shape, &carver } )
	{
		for ( const FaceGeometry_t &face : pShape->m_Faces )
		{
			// A plane the two share (a layer cut on the carver's own end) once only: twice, it
			// would give the common solid two faces there.
			const bool bSame = std::ranges::any_of( planes, [ & ]( const Plane_t &plane ) { return Dot( plane.m_Normal, face.m_Plane.m_Normal ) > 1.0 - 1e-9 && std::abs( plane.m_flDistance + flInset - face.m_Plane.m_flDistance ) < ON_PLANE; } );
			if ( !bSame )
			{
				planes.push_back( Shifted( face.m_Plane, -flInset ) );
			}
		}
	}
	const std::optional<std::vector<Polygon_t>> common = IntersectHalfSpaces( planes, 65536.0, 1e-6 );
	if ( !common )
	{
		return 0.0;
	}
	SolidGeometry_t overlap;
	for ( const Polygon_t &polygon : *common )
	{
		FaceGeometry_t face;
		face.m_Points = polygon.m_Points;
		overlap.m_Faces.push_back( std::move( face ) );
	}
	return Volume( overlap );
}

//-----------------------------------------------------------------------------
// Purpose: Whether the carver takes anything out of the solid: they overlap by more than a
//          touch. A solid with a displacement isn't cut.
//-----------------------------------------------------------------------------
bool Cuts( const Solid_t &solid, const SolidGeometry_t &shape, const SolidGeometry_t &carver )
{
	if ( std::ranges::any_of( solid.m_Sides, []( const Side_t &side ) { return static_cast<bool>( side.m_pDisp ); } ) || !shape.IsValid() || !shape.m_Bounds.Intersects( carver.m_Bounds ) )
	{
		return false;
	}
	return OverlapVolume( shape, carver, ON_PLANE ) > 0.0;
}

//-----------------------------------------------------------------------------
// Purpose: A convex solid's thickness across an axis: twice its volume over the area of its
//          faces that aren't square to the axis (a prism's is its cross-section's, whatever
//          its height), so a thin layer of a sphere isn't taken for a sliver.
//-----------------------------------------------------------------------------
double ThicknessAcross( const SolidGeometry_t &shape, const Point_t &axis )
{
	double flArea = 0.0;
	for ( const FaceGeometry_t &face : shape.m_Faces )
	{
		if ( std::abs( Dot( face.m_Plane.m_Normal, axis ) ) > 1.0 - 1e-6 )
		{
			continue;
		}
		for ( std::size_t i = 1; i + 1 < face.m_Points.size(); i++ )
		{
			const Point_t &a = face.m_Points[ 0 ];
			flArea += Length( Cross( Subtract( face.m_Points[ i ], a ), Subtract( face.m_Points[ i + 1 ], a ) ) ) / 2.0;
		}
	}
	return flArea > 0.0 ? 2.0 * Volume( shape ) / flArea : 0.0;
}

//-----------------------------------------------------------------------------
// Purpose: fl moved down to the grid; a grid of 0 is whole units.
//-----------------------------------------------------------------------------
double FloorToGrid( double fl, double flGrid )
{
	flGrid = flGrid > 0.0 ? flGrid : 1.0;
	return std::floor( fl / flGrid + 1e-9 ) * flGrid;
}

//-----------------------------------------------------------------------------
// Purpose: fl moved up to the grid; a grid of 0 is whole units.
//-----------------------------------------------------------------------------
double CeilToGrid( double fl, double flGrid )
{
	flGrid = flGrid > 0.0 ? flGrid : 1.0;
	return std::ceil( fl / flGrid - 1e-9 ) * flGrid;
}

// A carver in layers along an axis, as a mapper builds a round hole by hand: every corner lies
// on one of a few levels square to the axis, and every face lies on the first or last level
// (an end) or runs from one level to the next. Between two levels the faces go round the axis
// in a ring, as a cylinder's sides do: a cylinder is one layer, a spike one from its base to its
// tip, a sphere one a band.
struct Layers_t
{
	Point_t m_Axis{};
	std::vector<double> m_Levels; // along the axis, rising
	bool m_bLowEnd = false;       // a face lies on the first level (else a point: a pole, a tip)
	bool m_bHighEnd = false;
	std::vector<std::vector<std::size_t>> m_Rings; // the faces between level k and k + 1, in order round the axis
};

//-----------------------------------------------------------------------------
// Purpose: The carver's layers along axis; nullopt when its faces don't lie in layers there.
//-----------------------------------------------------------------------------
std::optional<Layers_t> LayersAlong( const SolidGeometry_t &carver, const Point_t &axis )
{
	constexpr double SAME_LEVEL = 0.05;
	Layers_t layers;
	layers.m_Axis = axis;
	std::vector<double> along;
	for ( const FaceGeometry_t &face : carver.m_Faces )
	{
		for ( const Point_t &p : face.m_Points )
		{
			along.push_back( Dot( p, axis ) );
		}
	}
	std::ranges::sort( along );
	for ( const double fl : along )
	{
		if ( layers.m_Levels.empty() || fl - layers.m_Levels.back() > SAME_LEVEL )
		{
			layers.m_Levels.push_back( fl );
		}
	}
	if ( layers.m_Levels.size() < 2 )
	{
		return std::nullopt;
	}
	auto level = [ & ]( const Point_t &p ) {
		const double fl = Dot( p, axis );
		const auto it = std::ranges::lower_bound( layers.m_Levels, fl - SAME_LEVEL );
		return static_cast<std::size_t>( it - layers.m_Levels.begin() );
	};
	layers.m_Rings.resize( layers.m_Levels.size() - 1 );
	for ( std::size_t i = 0; i < carver.m_Faces.size(); i++ )
	{
		std::size_t nLow = layers.m_Levels.size(), nHigh = 0;
		for ( const Point_t &p : carver.m_Faces[ i ].m_Points )
		{
			nLow = std::min( nLow, level( p ) );
			nHigh = std::max( nHigh, level( p ) );
		}
		if ( nLow == nHigh && nLow == 0 )
		{
			layers.m_bLowEnd = true;
		}
		else if ( nLow == nHigh && nLow + 1 == layers.m_Levels.size() )
		{
			layers.m_bHighEnd = true;
		}
		else if ( nHigh == nLow + 1 )
		{
			layers.m_Rings[ nLow ].push_back( i );
		}
		else
		{
			return std::nullopt;
		}
	}
	const auto [ u, v ] = FaceAxes( axis );
	for ( std::vector<std::size_t> &ring : layers.m_Rings )
	{
		if ( ring.size() < 3 )
		{
			return std::nullopt;
		}
		std::ranges::sort( ring, {}, [ & ]( std::size_t i ) {
			const Point_t &n = carver.m_Faces[ i ].m_Plane.m_Normal;
			return std::atan2( Dot( n, v ), Dot( n, u ) );
		} );
	}
	return layers;
}

//-----------------------------------------------------------------------------
// Purpose: The axis the carver lies in fewest layers along: the world's axes (a primitive
//          drawn in any view), its faces' normals (a turned cylinder), and from its middle to
//          each corner where four faces or more meet (a turned sphere's poles).
//-----------------------------------------------------------------------------
std::optional<Layers_t> FindLayers( const SolidGeometry_t &carver )
{
	std::vector<Point_t> candidates{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	for ( const FaceGeometry_t &face : carver.m_Faces )
	{
		candidates.push_back( face.m_Plane.m_Normal );
	}
	const Point_t centre = carver.m_Bounds.GetCenter();
	std::vector<std::pair<Point_t, int>> corners;
	for ( const FaceGeometry_t &face : carver.m_Faces )
	{
		for ( const Point_t &p : face.m_Points )
		{
			auto it = std::ranges::find_if( corners, [ & ]( const auto &corner ) { return Length( Subtract( corner.first, p ) ) < ON_PLANE; } );
			if ( it == corners.end() )
			{
				corners.emplace_back( p, 1 );
			}
			else
			{
				it->second++;
			}
		}
	}
	for ( const auto &[ p, nFaces ] : corners )
	{
		if ( nFaces >= 4 && Length( Subtract( p, centre ) ) > ON_PLANE )
		{
			candidates.push_back( Normalized( Subtract( p, centre ) ) );
		}
	}
	std::optional<Layers_t> best;
	std::vector<Point_t> tried;
	for ( const Point_t &axis : candidates )
	{
		if ( std::ranges::any_of( tried, [ & ]( const Point_t &other ) { return std::abs( Dot( other, axis ) ) > 1.0 - 1e-9; } ) )
		{
			continue;
		}
		tried.push_back( axis );
		std::optional<Layers_t> layers = LayersAlong( carver, axis );
		if ( layers && ( !best || layers->m_Levels.size() < best->m_Levels.size() ) )
		{
			best = std::move( layers );
		}
	}
	return best;
}

//-----------------------------------------------------------------------------
// Purpose: The seam between faces a and b: the plane where they are equally far, facing b, so
//          a's share is behind it. It runs through the edge the two faces share.
//-----------------------------------------------------------------------------
std::optional<Plane_t> Seam( const Plane_t &a, const Plane_t &b )
{
	const Point_t normal = Subtract( b.m_Normal, a.m_Normal );
	const double flLength = Length( normal );
	if ( flLength < 1e-9 )
	{
		return std::nullopt;
	}
	return Plane_t{ Scale( normal, 1.0 / flLength ), ( b.m_flDistance - a.m_flDistance ) / flLength };
}

//-----------------------------------------------------------------------------
// Purpose: The seam between two neighbours in a layer's ring: the plane through their edge
//          that runs along the axis, so every layer of a sphere is split on the same planes
//          (its meridians) and the layers' pieces meet face to face. Where that plane would
//          leave the space outside both faces (a lopsided shape), or the two share no edge,
//          the even seam (Seam).
//-----------------------------------------------------------------------------
std::optional<Plane_t> LayerSeam( const FaceGeometry_t &a, const FaceGeometry_t &b, const Point_t &axis )
{
	std::vector<Point_t> shared;
	for ( const Point_t &p : a.m_Points )
	{
		if ( shared.size() < 2 && std::ranges::any_of( b.m_Points, [ & ]( const Point_t &q ) { return Length( Subtract( p, q ) ) < 0.05; } ) )
		{
			shared.push_back( p );
		}
	}
	if ( shared.size() < 2 )
	{
		return Seam( a.m_Plane, b.m_Plane );
	}
	const Point_t edge = Subtract( shared[ 1 ], shared[ 0 ] );
	Point_t normal = Cross( axis, edge );
	// An edge along the axis, give or take a corner rounded in the saved map: the plane through
	// it along the axis would face wherever that rounding leans it, the even seam runs along it.
	if ( Length( normal ) < 0.05 )
	{
		return Seam( a.m_Plane, b.m_Plane );
	}
	normal = Normalized( normal );
	if ( Dot( normal, Subtract( b.m_Plane.m_Normal, a.m_Plane.m_Normal ) ) < 0.0 )
	{
		normal = Scale( normal, -1.0 );
	}
	const Plane_t seam{ normal, Dot( normal, shared[ 0 ] ) };
	// Out from the edge along the seam, the space must be in front of both faces, and each face
	// on its own side.
	Point_t out = Normalized( Cross( normal, edge ) );
	if ( Dot( out, Add( a.m_Plane.m_Normal, b.m_Plane.m_Normal ) ) < 0.0 )
	{
		out = Scale( out, -1.0 );
	}
	const bool bApart = std::ranges::all_of( a.m_Points, [ & ]( const Point_t &p ) { return seam.Distance( p ) < 0.05; } ) && std::ranges::all_of( b.m_Points, [ & ]( const Point_t &p ) { return seam.Distance( p ) > -0.05; } );
	if ( !bApart || Dot( out, a.m_Plane.m_Normal ) < -1e-6 || Dot( out, b.m_Plane.m_Normal ) < -1e-6 )
	{
		return Seam( a.m_Plane, b.m_Plane );
	}
	return seam;
}

//-----------------------------------------------------------------------------
// Purpose: A seam along the axis (a cylinder's) turned about the edge it runs through: onto a
//          corner of the solid close by, so the corner isn't cut off as a sliver, or else so
//          that it meets the solid's side on the grid. Only places outside both faces are taken
//          (the seam stays out of the carver); nullopt when it stays. A tie (two corners as
//          near, a side met half way between grid lines) goes to the place farther from the
//          carver's middle, and with none farther the seam stays: either way a carver set
//          symmetrically in the solid is cut symmetrically, whatever the last bits of the
//          numbers say.
//-----------------------------------------------------------------------------
std::optional<Plane_t> SnapSeam( const Plane_t &seam, const Plane_t &a, const Plane_t &b, const Point_t &axis, const Point_t &centre, const SolidGeometry_t &solid, double flGrid )
{
	constexpr double SNAP = 8.0; // how close a corner must be to the seam to take it
	constexpr double TIE = 1e-6;
	constexpr double SAME = 0.05; // distances this close are one: a saved map's corners are rounded
	// A point on the edge: where the two faces' planes meet the plane through the origin square
	// to the axis.
	const double flDet = Dot( a.m_Normal, Cross( b.m_Normal, axis ) );
	if ( std::abs( flDet ) < 1e-9 )
	{
		return std::nullopt;
	}
	const Point_t edge = Scale( Add( Scale( Cross( b.m_Normal, axis ), a.m_flDistance ), Scale( Cross( axis, a.m_Normal ), b.m_flDistance ) ), 1.0 / flDet );
	auto through = [ & ]( const Point_t &p ) -> std::optional<Plane_t> {
		Point_t normal = Normalized( Cross( axis, Subtract( p, edge ) ) );
		if ( Length( normal ) < 0.5 || a.Distance( p ) < ON_PLANE || b.Distance( p ) < ON_PLANE )
		{
			return std::nullopt;
		}
		normal = Dot( normal, seam.m_Normal ) < 0.0 ? Scale( normal, -1.0 ) : normal;
		return Plane_t{ normal, Dot( normal, edge ) };
	};
	// How far from the carver's middle, across the axis.
	auto fromCentre = [ & ]( const Point_t &p ) {
		const Point_t d = Subtract( p, centre );
		return Length( Subtract( d, Scale( axis, Dot( d, axis ) ) ) );
	};
	std::optional<Plane_t> best;
	double flBest = SNAP + TIE;
	double flBestFar = 0.0;
	bool bTied = false;
	for ( const FaceGeometry_t &face : solid.m_Faces )
	{
		for ( const Point_t &p : face.m_Points )
		{
			const double flOff = std::abs( seam.Distance( p ) );
			if ( flOff > flBest + SAME || flOff < ON_PLANE )
			{
				continue;
			}
			const std::optional<Plane_t> plane = through( p );
			if ( !plane )
			{
				continue;
			}
			const double flFar = fromCentre( p );
			if ( best && flOff > flBest - SAME )
			{
				// As near as the best: a corner shared by two faces is the same corner, else
				// the farther one wins.
				if ( std::abs( Dot( plane->m_Normal, best->m_Normal ) ) > 1.0 - 1e-9 )
				{
					continue;
				}
				if ( std::abs( flFar - flBestFar ) < SAME )
				{
					bTied = true;
					continue;
				}
				if ( flFar < flBestFar )
				{
					continue;
				}
			}
			bTied = false;
			best = plane;
			flBest = std::min( flOff, flBest );
			flBestFar = flFar;
		}
	}
	if ( bTied )
	{
		return std::nullopt;
	}
	if ( best || flGrid <= 0.0 )
	{
		return best;
	}
	// Where the seam leaves the solid, out from the edge: on a side square to a world axis, slid
	// along it to the grid. The solid's sides along the axis are all that count: across the
	// axis it is the same everywhere.
	const auto nAxis = static_cast<std::size_t>( std::ranges::max_element( axis, {}, []( double fl ) { return std::abs( fl ); } ) - axis.begin() );
	if ( std::abs( axis[ nAxis ] ) < 1.0 - 1e-9 )
	{
		return std::nullopt;
	}
	Point_t out = Normalized( Cross( seam.m_Normal, axis ) );
	if ( Dot( out, Add( a.m_Normal, b.m_Normal ) ) < 0.0 )
	{
		out = Scale( out, -1.0 );
	}
	double flExit = std::numeric_limits<double>::infinity();
	const FaceGeometry_t *pExit = nullptr;
	for ( const FaceGeometry_t &face : solid.m_Faces )
	{
		const double flOut = Dot( face.m_Plane.m_Normal, out );
		if ( std::abs( Dot( face.m_Plane.m_Normal, axis ) ) > ALONG || flOut < 1e-9 )
		{
			continue;
		}
		const double fl = -face.m_Plane.Distance( edge ) / flOut;
		if ( fl > 0.0 && fl < flExit )
		{
			flExit = fl;
			pExit = &face;
		}
	}
	if ( !pExit )
	{
		return std::nullopt;
	}
	const Point_t &n = pExit->m_Plane.m_Normal;
	const auto nSide = static_cast<std::size_t>( std::ranges::max_element( n, {}, []( double fl ) { return std::abs( fl ); } ) - n.begin() );
	if ( std::abs( n[ nSide ] ) < 1.0 - 1e-9 )
	{
		return std::nullopt;
	}
	const std::size_t nAlong = 3 - nAxis - nSide; // the world axis the side runs along, across the carver's
	Point_t hit = Add( edge, Scale( out, flExit ) );
	const double flLow = std::floor( hit[ nAlong ] / flGrid + TIE ) * flGrid;
	const double flHigh = flLow + flGrid;
	double flOnGrid = hit[ nAlong ] - flLow < flHigh - hit[ nAlong ] ? flLow : flHigh;
	if ( std::abs( ( hit[ nAlong ] - flLow ) - ( flHigh - hit[ nAlong ] ) ) < SAME )
	{
		const double flLowFar = std::abs( flLow - centre[ nAlong ] );
		const double flHighFar = std::abs( flHigh - centre[ nAlong ] );
		if ( std::abs( flLowFar - flHighFar ) < SAME )
		{
			return std::nullopt;
		}
		flOnGrid = flLowFar > flHighFar ? flLow : flHigh;
	}
	if ( std::abs( flOnGrid - hit[ nAlong ] ) < TIE )
	{
		return std::nullopt;
	}
	hit[ nAlong ] = flOnGrid;
	return through( hit );
}

// A ring of faces round an axis sharing out a solid between them.
struct Ring_t
{
	std::vector<const FaceGeometry_t *> m_Faces; // the carver's (or carvers'), in order round the axis
	Point_t m_Axis{};
	Point_t m_Centre{};   // the carver's middle, which ties in snapping go away from
	bool m_bTurn = false; // its seams may turn (snapping, a sliver's side leaving): it is the carver's only layer
};

//-----------------------------------------------------------------------------
// Purpose: The pieces of solid outside the carver, shared out between the ring's faces: each
//          face takes the part in front of it between the seams through its edges. Seams along
//          the axis turn onto the solid's corners or the grid where they can; a side that only
//          grazes the solid (a long thin strip along its edge) leaves the ring, keeping only
//          the cap over its face. Every change is kept only when the shares still add up to
//          everything outside the carver.
//-----------------------------------------------------------------------------
std::vector<Solid_t> ShareRing( const CMap &map, const Solid_t &solid, std::span<const SolidGeometry_t *const> carvers, double flTaken, const Ring_t &ring, double flGrid )
{
	const std::size_t nFanned = ring.m_Faces.size();
	auto face = [ & ]( std::size_t i ) -> const FaceGeometry_t & { return *ring.m_Faces[ i % nFanned ]; };
	auto plane = [ & ]( std::size_t i ) -> const Plane_t & { return face( i ).m_Plane; };
	using Bounds_t = std::vector<std::vector<Plane_t>>;
	auto share = [ & ]( std::size_t i, const Bounds_t &bounds ) {
		std::optional<Solid_t> part = ClipSolid( map, solid, plane( i ) ).m_Front;
		for ( std::size_t j = 0; j < bounds[ i ].size() && part; j++ )
		{
			part = ClipSolid( map, *part, bounds[ i ][ j ] ).m_Back;
		}
		return part;
	};
	const SolidGeometry_t shape = BuildSolid( solid );
	double flOutside = Volume( shape ) - flTaken;
	for ( const SolidGeometry_t *pCarver : carvers )
	{
		flOutside -= OverlapVolume( shape, *pCarver );
	}
	// Each face's share, or nullopt where they overlap or leave a gap (turned seams that cross
	// inside the solid), which their volumes show.
	auto shareOut = [ & ]( const Bounds_t &bounds ) -> std::optional<std::vector<std::optional<Solid_t>>> {
		std::vector<std::optional<Solid_t>> parts;
		double flShared = 0.0;
		for ( std::size_t i = 0; i < nFanned; i++ )
		{
			parts.push_back( share( i, bounds ) );
			flShared += parts.back() ? Volume( BuildSolid( *parts.back() ) ) : 0.0;
		}
		if ( std::abs( flShared - flOutside ) > 1e-6 * std::max( flOutside, 1.0 ) + 1e-3 )
		{
			return std::nullopt;
		}
		return parts;
	};
	// The sides in the ring meet their neighbours on one seam each (seams[ i ] between side i and
	// the next one); a side out of the ring keeps the cap over its face, behind both neighbours'
	// planes, and the sides either side of it meet each other instead.
	auto ringBounds = [ & ]( const std::vector<std::optional<Plane_t>> &seams, const std::vector<bool> &out ) {
		Bounds_t bounds( nFanned );
		for ( std::size_t i = 0; i < nFanned; i++ )
		{
			if ( out[ i ] )
			{
				bounds[ i ] = { plane( i + 1 ), plane( i + nFanned - 1 ) };
				continue;
			}
			std::size_t nNext = ( i + 1 ) % nFanned;
			while ( out[ nNext ] )
			{
				nNext = ( nNext + 1 ) % nFanned;
			}
			const std::optional<Plane_t> seam = nNext == ( i + 1 ) % nFanned ? seams[ i ] : Seam( plane( i ), plane( nNext ) );
			if ( seam && nNext != i )
			{
				bounds[ i ].push_back( *seam );
				bounds[ nNext ].push_back( Flipped( *seam ) );
			}
		}
		return bounds;
	};
	const std::vector<bool> none( nFanned, false );
	std::vector<std::optional<Plane_t>> seams;
	for ( std::size_t i = 0; i < nFanned; i++ )
	{
		seams.push_back( LayerSeam( face( i ), face( i + 1 ), ring.m_Axis ) );
	}
	std::optional<std::vector<std::optional<Solid_t>>> parts;
	std::vector<std::optional<Plane_t>> chosen = seams;
	if ( ring.m_bTurn )
	{
		std::vector<std::optional<Plane_t>> snapped = seams;
		for ( std::size_t i = 0; i < nFanned; i++ )
		{
			const bool bAlong = std::abs( Dot( plane( i ).m_Normal, ring.m_Axis ) ) < ALONG && std::abs( Dot( plane( i + 1 ).m_Normal, ring.m_Axis ) ) < ALONG;
			if ( seams[ i ] && bAlong )
			{
				if ( const std::optional<Plane_t> moved = SnapSeam( *seams[ i ], plane( i ), plane( i + 1 ), ring.m_Axis, ring.m_Centre, shape, flGrid ) )
				{
					snapped[ i ] = moved;
				}
			}
		}
		if ( ( parts = shareOut( ringBounds( snapped, none ) ) ) )
		{
			chosen = std::move( snapped );
		}
	}
	if ( !parts )
	{
		parts = shareOut( ringBounds( seams, none ) );
	}
	if ( !parts )
	{
		// A lopsided carver whose ring seams cross: every face against every other.
		Bounds_t bounds( nFanned );
		for ( std::size_t i = 0; i < nFanned; i++ )
		{
			for ( std::size_t j = 0; j < nFanned; j++ )
			{
				if ( const std::optional<Plane_t> seam = j != i ? Seam( plane( i ), plane( j ) ) : std::nullopt )
				{
					bounds[ i ].push_back( *seam );
				}
			}
		}
		parts = shareOut( bounds );
		if ( !parts )
		{
			parts.emplace();
			for ( std::size_t i = 0; i < nFanned; i++ )
			{
				parts->push_back( share( i, bounds ) );
			}
		}
	}
	else if ( ring.m_bTurn && nFanned >= 4 )
	{
		// Thin pieces side by side both stay: which of them would go is a matter of where
		// the ring starts counting, and the cut should be the same whichever face that is.
		std::vector<bool> thin( nFanned, false );
		for ( std::size_t i = 0; i < nFanned; i++ )
		{
			thin[ i ] = ( *parts )[ i ] && ThicknessAcross( BuildSolid( *( *parts )[ i ] ), ring.m_Axis ) < SLIVER;
		}
		std::vector<bool> out( nFanned, false );
		bool bOut = false;
		for ( std::size_t i = 0; i < nFanned; i++ )
		{
			if ( thin[ i ] && !thin[ ( i + nFanned - 1 ) % nFanned ] && !thin[ ( i + 1 ) % nFanned ] )
			{
				out[ i ] = bOut = true;
			}
		}
		if ( bOut )
		{
			if ( std::optional<std::vector<std::optional<Solid_t>>> better = shareOut( ringBounds( chosen, out ) ) )
			{
				parts = std::move( better );
			}
		}
	}
	std::vector<Solid_t> pieces;
	for ( std::optional<Solid_t> &part : *parts )
	{
		if ( part )
		{
			pieces.push_back( std::move( *part ) );
		}
	}
	return pieces;
}

//-----------------------------------------------------------------------------
// Purpose: The frame round a carver's box, as the planes to cut slabs off by: on the world's
//          axes across its layers (all three for a turned carver, or one not in layers), top
//          and bottom first, as Make Hollow's walls; the box grown by a quarter of its width
//          and out to the grid, so the cut stays near the hole and the rest is kept in plain
//          blocks.
//-----------------------------------------------------------------------------
std::vector<Plane_t> FramePlanes( const Box_t &bounds, const std::optional<Point_t> &axis, double flGrid )
{
	std::vector<std::size_t> frameAxes;
	for ( const std::size_t nAxis : { std::size_t{ 2 }, std::size_t{ 0 }, std::size_t{ 1 } } )
	{
		if ( !axis || std::abs( ( *axis )[ nAxis ] ) < 1.0 - 1e-9 )
		{
			frameAxes.push_back( nAxis );
		}
	}
	const Point_t size = bounds.GetSize();
	double flMargin = std::numeric_limits<double>::infinity();
	for ( const std::size_t nAxis : frameAxes )
	{
		flMargin = std::min( flMargin, size[ nAxis ] / 4.0 );
	}
	std::vector<Plane_t> planes;
	for ( const std::size_t nAxis : frameAxes )
	{
		Point_t normal{};
		normal[ nAxis ] = 1.0;
		planes.push_back( { normal, CeilToGrid( bounds.m_Maxs[ nAxis ] + flMargin, flGrid ) } );
		normal[ nAxis ] = -1.0;
		planes.push_back( { normal, -FloorToGrid( bounds.m_Mins[ nAxis ] - flMargin, flGrid ) } );
	}
	return planes;
}

//-----------------------------------------------------------------------------
// Purpose: The fan, as a mapper rebuilds a round hole by hand. A carver in layers (a cylinder,
//          a spike, a sphere): its flat ends cut first, as slabs right across; then a frame
//          round it, its box grown by a quarter of its width and out to the grid, so the cut
//          stays near the hole and the rest of the solid is kept in plain blocks; then each
//          layer inside the frame is shared out round its ring, the layers meeting on the
//          planes of the carver's rings. A cylinder through a wall leaves arch segments, as
//          Verd wants, where Hammer's slabs run across the wall. Any other shape: the frame on
//          every axis, and inside it each face takes the part nearer its plane than any other's.
//          The pieces never overlap and together are everything outside the carver.
//-----------------------------------------------------------------------------
std::vector<Solid_t> FanPieces( const CMap &map, const Solid_t &piece, const SolidGeometry_t &carver, double flGrid )
{
	const std::optional<Layers_t> layers = FindLayers( carver );
	std::vector<Solid_t> pieces;
	std::optional<Solid_t> rest = piece;
	auto slab = [ & ]( const Plane_t &plane ) {
		if ( !rest )
		{
			return;
		}
		ClipResult_t cut = ClipSolid( map, *rest, plane );
		if ( cut.m_Front )
		{
			pieces.push_back( std::move( *cut.m_Front ) );
		}
		rest = std::move( cut.m_Back );
	};
	if ( layers && layers->m_bLowEnd )
	{
		slab( { Scale( layers->m_Axis, -1.0 ), -layers->m_Levels.front() } );
	}
	if ( layers && layers->m_bHighEnd )
	{
		slab( { layers->m_Axis, layers->m_Levels.back() } );
	}
	for ( const Plane_t &plane : FramePlanes( carver.m_Bounds, layers ? std::optional<Point_t>{ layers->m_Axis } : std::nullopt, flGrid ) )
	{
		slab( plane );
	}
	if ( !rest )
	{
		return pieces;
	}
	if ( layers )
	{
		// Layer by layer up the axis; the first and last run on past a pole or a tip.
		const std::size_t nLayers = layers->m_Rings.size();
		for ( std::size_t k = 0; k < nLayers && rest; k++ )
		{
			std::optional<Solid_t> layer;
			if ( k + 1 < nLayers )
			{
				ClipResult_t cut = ClipSolid( map, *rest, { layers->m_Axis, layers->m_Levels[ k + 1 ] } );
				layer = std::move( cut.m_Back );
				rest = std::move( cut.m_Front );
			}
			else
			{
				layer = std::move( rest );
				rest.reset();
			}
			if ( !layer )
			{
				continue;
			}
			if ( !Cuts( *layer, BuildSolid( *layer ), carver ) )
			{
				pieces.push_back( std::move( *layer ) ); // the carver doesn't reach into this layer of the solid
				continue;
			}
			Ring_t ring{ {}, layers->m_Axis, carver.m_Bounds.GetCenter(), nLayers == 1 };
			for ( const std::size_t nFace : layers->m_Rings[ k ] )
			{
				ring.m_Faces.push_back( &carver.m_Faces[ nFace ] );
			}
			const SolidGeometry_t *const pCarver = &carver;
			for ( Solid_t &part : ShareRing( map, *layer, std::span{ &pCarver, 1 }, 0.0, ring, flGrid ) )
			{
				pieces.push_back( std::move( part ) );
			}
		}
		return pieces;
	}
	const std::size_t nFaces = carver.m_Faces.size();
	std::vector<std::vector<Plane_t>> bounds( nFaces );
	for ( std::size_t i = 0; i < nFaces; i++ )
	{
		for ( std::size_t j = 0; j < nFaces; j++ )
		{
			if ( const std::optional<Plane_t> seam = j != i ? Seam( carver.m_Faces[ i ].m_Plane, carver.m_Faces[ j ].m_Plane ) : std::nullopt )
			{
				bounds[ i ].push_back( *seam );
			}
		}
	}
	for ( std::size_t i = 0; i < nFaces; i++ )
	{
		std::optional<Solid_t> part = ClipSolid( map, *rest, carver.m_Faces[ i ].m_Plane ).m_Front;
		for ( std::size_t j = 0; j < bounds[ i ].size() && part; j++ )
		{
			part = ClipSolid( map, *part, bounds[ i ][ j ] ).m_Back;
		}
		if ( part )
		{
			pieces.push_back( std::move( *part ) );
		}
	}
	return pieces;
}

//-----------------------------------------------------------------------------
// Purpose: Whether two faces lie on one plane facing each other with some area in common: the
//          two solids meet there, face to face (a torus's pieces, a wall split in two).
//-----------------------------------------------------------------------------
bool FacesMeet( const FaceGeometry_t &a, const FaceGeometry_t &b )
{
	if ( Dot( a.m_Plane.m_Normal, b.m_Plane.m_Normal ) > -1.0 + 1e-6 || std::abs( a.m_Plane.m_flDistance + b.m_Plane.m_flDistance ) > ON_PLANE || b.m_Points.size() < 3 )
	{
		return false;
	}
	// a's polygon cut down to b's, edge by edge.
	Point_t middle{};
	for ( const Point_t &p : b.m_Points )
	{
		middle = Add( middle, Scale( p, 1.0 / static_cast<double>( b.m_Points.size() ) ) );
	}
	std::vector<Point_t> polygon = a.m_Points;
	for ( std::size_t i = 0; i < b.m_Points.size() && polygon.size() >= 3; i++ )
	{
		const Point_t &q = b.m_Points[ i ];
		Point_t inward = Normalized( Cross( Subtract( b.m_Points[ ( i + 1 ) % b.m_Points.size() ], q ), b.m_Plane.m_Normal ) );
		if ( Dot( inward, Subtract( middle, q ) ) < 0.0 )
		{
			inward = Scale( inward, -1.0 );
		}
		std::vector<Point_t> kept;
		for ( std::size_t j = 0; j < polygon.size(); j++ )
		{
			const Point_t &p0 = polygon[ j ];
			const Point_t &p1 = polygon[ ( j + 1 ) % polygon.size() ];
			const double fl0 = Dot( inward, Subtract( p0, q ) );
			const double fl1 = Dot( inward, Subtract( p1, q ) );
			if ( fl0 >= 0.0 )
			{
				kept.push_back( p0 );
			}
			if ( ( fl0 < 0.0 ) != ( fl1 < 0.0 ) )
			{
				kept.push_back( Add( p0, Scale( Subtract( p1, p0 ), fl0 / ( fl0 - fl1 ) ) ) );
			}
		}
		polygon = std::move( kept );
	}
	Point_t area{};
	for ( std::size_t j = 0; j + 2 < polygon.size(); j++ )
	{
		area = Add( area, Cross( Subtract( polygon[ j + 1 ], polygon[ 0 ] ), Subtract( polygon[ j + 2 ], polygon[ 0 ] ) ) );
	}
	return Length( area ) / 2.0 > 1.0;
}

//-----------------------------------------------------------------------------
// Purpose: Whether two solids meet face to face.
//-----------------------------------------------------------------------------
bool SolidsMeet( const SolidGeometry_t &a, const SolidGeometry_t &b )
{
	Box_t grown = a.m_Bounds;
	grown.m_Mins = Subtract( grown.m_Mins, { ON_PLANE, ON_PLANE, ON_PLANE } );
	grown.m_Maxs = Add( grown.m_Maxs, { ON_PLANE, ON_PLANE, ON_PLANE } );
	if ( !grown.Intersects( b.m_Bounds ) )
	{
		return false;
	}
	return std::ranges::any_of( a.m_Faces, [ & ]( const FaceGeometry_t &fa ) { return std::ranges::any_of( b.m_Faces, [ & ]( const FaceGeometry_t &fb ) { return FacesMeet( fa, fb ); } ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Solids that meet face to face, gathered: each set is one shape made of convex
//          pieces (a torus, an arch), in the order the first of each came.
//-----------------------------------------------------------------------------
std::vector<std::vector<std::size_t>> MeetingSets( std::span<const SolidGeometry_t *const> shapes )
{
	std::vector<std::size_t> root( shapes.size() );
	std::iota( root.begin(), root.end(), std::size_t{ 0 } );
	auto find = [ & ]( std::size_t i ) {
		while ( root[ i ] != i )
		{
			i = root[ i ] = root[ root[ i ] ];
		}
		return i;
	};
	for ( std::size_t i = 0; i < shapes.size(); i++ )
	{
		for ( std::size_t j = i + 1; j < shapes.size(); j++ )
		{
			if ( find( i ) != find( j ) && SolidsMeet( *shapes[ i ], *shapes[ j ] ) )
			{
				root[ std::max( find( i ), find( j ) ) ] = std::min( find( i ), find( j ) );
			}
		}
	}
	std::vector<std::vector<std::size_t>> sets;
	std::vector<std::size_t> setOf( shapes.size(), shapes.size() );
	for ( std::size_t i = 0; i < shapes.size(); i++ )
	{
		const std::size_t r = find( i );
		if ( setOf[ r ] == shapes.size() )
		{
			setOf[ r ] = sets.size();
			sets.emplace_back();
		}
		sets[ setOf[ r ] ].push_back( i );
	}
	return sets;
}

std::optional<std::vector<Solid_t>> CompoundAlong( const CMap &map, const Solid_t &piece, std::span<const SolidGeometry_t *const> parts, const Box_t &bounds, const Point_t &axis, const std::vector<double> &levels,
	const std::vector<std::vector<const FaceGeometry_t *>> &layerFaces, double flGrid );

//-----------------------------------------------------------------------------
// Purpose: The hole a shape of several convex carvers (a torus's pieces) leaves, rebuilt as a
//          mapper builds it, as one shape and not piece by piece: slabs off where the shape
//          starts and ends along its axis, the frame round it, then layer by layer between
//          the heights its corners lie at: the ring of faces facing out shared round as a
//          cylinder's (the carvers' faces against each other left out), and what the faces
//          facing in close round (a torus's middle) one solid. nullopt when the carvers don't
//          lie in layers together, or the pieces wouldn't add up to everything outside them.
//-----------------------------------------------------------------------------
std::optional<std::vector<Solid_t>> CompoundPieces( const CMap &map, const Solid_t &piece, std::span<const SolidGeometry_t *const> parts, double flGrid )
{
	constexpr double SAME_LEVEL = 0.05;
	// The faces against another carver's, which aren't the hole's.
	std::vector<const FaceGeometry_t *> faces;
	Box_t bounds;
	for ( std::size_t i = 0; i < parts.size(); i++ )
	{
		bounds.Add( parts[ i ]->m_Bounds.m_Mins );
		bounds.Add( parts[ i ]->m_Bounds.m_Maxs );
		for ( const FaceGeometry_t &face : parts[ i ]->m_Faces )
		{
			bool bInside = false;
			for ( std::size_t j = 0; j < parts.size() && !bInside; j++ )
			{
				bInside = j != i && std::ranges::any_of( parts[ j ]->m_Faces, [ & ]( const FaceGeometry_t &other ) { return FacesMeet( face, other ); } );
			}
			if ( !bInside )
			{
				faces.push_back( &face );
			}
		}
	}
	// The axis they lie in fewest layers along: the levels their corners are at. Which of them
	// cut by it is left to the shares adding up.
	struct Stack_t
	{
		Point_t m_Axis{};
		std::vector<double> m_Levels;
		std::vector<std::vector<const FaceGeometry_t *>> m_Layers;
	};
	std::vector<Stack_t> stacks;
	std::vector<Point_t> candidates{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	for ( const FaceGeometry_t *pFace : faces )
	{
		if ( std::ranges::none_of( candidates, [ & ]( const Point_t &axis ) { return std::abs( Dot( axis, pFace->m_Plane.m_Normal ) ) > 1.0 - 1e-9; } ) )
		{
			candidates.push_back( pFace->m_Plane.m_Normal );
		}
	}
	for ( const Point_t &axis : candidates )
	{
		Stack_t stack;
		stack.m_Axis = axis;
		std::vector<double> along;
		for ( const SolidGeometry_t *pPart : parts )
		{
			for ( const FaceGeometry_t &face : pPart->m_Faces )
			{
				for ( const Point_t &p : face.m_Points )
				{
					along.push_back( Dot( p, axis ) );
				}
			}
		}
		std::ranges::sort( along );
		for ( const double fl : along )
		{
			if ( stack.m_Levels.empty() || fl - stack.m_Levels.back() > SAME_LEVEL )
			{
				stack.m_Levels.push_back( fl );
			}
		}
		if ( stack.m_Levels.size() < 2 )
		{
			continue;
		}
		auto level = [ & ]( const Point_t &p ) { return static_cast<std::size_t>( std::ranges::lower_bound( stack.m_Levels, Dot( p, axis ) - SAME_LEVEL ) - stack.m_Levels.begin() ); };
		stack.m_Layers.resize( stack.m_Levels.size() - 1 );
		for ( const FaceGeometry_t *pFace : faces )
		{
			std::size_t nLow = stack.m_Levels.size(), nHigh = 0;
			for ( const Point_t &p : pFace->m_Points )
			{
				nLow = std::min( nLow, level( p ) );
				nHigh = std::max( nHigh, level( p ) );
			}
			// A face through several layers (a triangular tube's outside) is in each.
			for ( std::size_t k = nLow; k < nHigh && k < stack.m_Layers.size(); k++ )
			{
				stack.m_Layers[ k ].push_back( pFace );
			}
		}
		stacks.push_back( std::move( stack ) );
	}
	std::ranges::stable_sort( stacks, {}, []( const Stack_t &stack ) { return stack.m_Levels.size(); } );
	for ( const Stack_t &stack : stacks )
	{
		if ( std::optional<std::vector<Solid_t>> pieces = CompoundAlong( map, piece, parts, bounds, stack.m_Axis, stack.m_Levels, stack.m_Layers, flGrid ) )
		{
			return pieces;
		}
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: CompoundPieces along one axis, its levels and each layer's faces given.
//-----------------------------------------------------------------------------
std::optional<std::vector<Solid_t>> CompoundAlong( const CMap &map, const Solid_t &piece, std::span<const SolidGeometry_t *const> parts, const Box_t &bounds, const Point_t &axis, const std::vector<double> &levels,
	const std::vector<std::vector<const FaceGeometry_t *>> &layerFaces, double flGrid )
{
	const Point_t centre = bounds.GetCenter();
	const auto [ u, v ] = FaceAxes( axis );
	std::vector<Solid_t> pieces;
	std::optional<Solid_t> rest = piece;
	auto slab = [ & ]( const Plane_t &plane ) {
		if ( !rest )
		{
			return;
		}
		ClipResult_t cut = ClipSolid( map, *rest, plane );
		if ( cut.m_Front )
		{
			pieces.push_back( std::move( *cut.m_Front ) );
		}
		rest = std::move( cut.m_Back );
	};
	// Its ends as slabs right across, whether it ends in a face or an edge.
	slab( { Scale( axis, -1.0 ), -levels.front() } );
	slab( { axis, levels.back() } );
	for ( const Plane_t &plane : FramePlanes( bounds, axis, flGrid ) )
	{
		slab( plane );
	}
	const std::size_t nLayers = layerFaces.size();
	for ( std::size_t k = 0; k < nLayers && rest; k++ )
	{
		std::optional<Solid_t> layer;
		if ( k + 1 < nLayers )
		{
			ClipResult_t cut = ClipSolid( map, *rest, { axis, levels[ k + 1 ] } );
			layer = std::move( cut.m_Back );
			rest = std::move( cut.m_Front );
		}
		else
		{
			layer = std::move( rest );
			rest.reset();
		}
		if ( !layer )
		{
			continue;
		}
		const SolidGeometry_t layerShape = BuildSolid( *layer );
		if ( std::ranges::none_of( parts, [ & ]( const SolidGeometry_t *pPart ) { return Cuts( *layer, layerShape, *pPart ); } ) )
		{
			pieces.push_back( std::move( *layer ) );
			continue;
		}
		// Facing out or in: from the axis through the middle, which way the face looks.
		auto outward = [ & ]( const FaceGeometry_t &face ) {
			Point_t middle{};
			for ( const Point_t &p : face.m_Points )
			{
				middle = Add( middle, Scale( p, 1.0 / static_cast<double>( face.m_Points.size() ) ) );
			}
			Point_t across = Subtract( middle, centre );
			across = Subtract( across, Scale( axis, Dot( across, axis ) ) );
			return std::pair{ Dot( face.m_Plane.m_Normal, across ) > 0.0, std::atan2( Dot( across, v ), Dot( across, u ) ) };
		};
		Ring_t ring{ {}, axis, centre, nLayers == 1 };
		std::vector<std::pair<double, const FaceGeometry_t *>> around;
		std::optional<Solid_t> core;
		bool bCore = false;
		for ( const FaceGeometry_t *pFace : layerFaces[ k ] )
		{
			const auto [ bOut, flAngle ] = outward( *pFace );
			if ( bOut )
			{
				around.emplace_back( flAngle, pFace );
				continue;
			}
			// The middle: in front of every face facing in.
			if ( !bCore )
			{
				core = *layer;
				bCore = true;
			}
			if ( core )
			{
				core = ClipSolid( map, *core, pFace->m_Plane ).m_Front;
			}
		}
		if ( around.size() < 3 )
		{
			return std::nullopt;
		}
		std::ranges::sort( around, {}, &std::pair<double, const FaceGeometry_t *>::first );
		for ( const auto &[ flAngle, pFace ] : around )
		{
			ring.m_Faces.push_back( pFace );
		}
		const double flCore = core ? Volume( BuildSolid( *core ) ) : 0.0;
		std::vector<Solid_t> shares = ShareRing( map, *layer, parts, flCore, ring, flGrid );
		// Everything outside the carvers, once: the shares and the middle.
		double flShared = flCore;
		for ( const Solid_t &share : shares )
		{
			flShared += Volume( BuildSolid( share ) );
		}
		double flOutside = Volume( layerShape );
		for ( const SolidGeometry_t *pPart : parts )
		{
			flOutside -= OverlapVolume( layerShape, *pPart );
		}
		if ( std::abs( flShared - flOutside ) > 1e-6 * std::max( flOutside, 1.0 ) + 1e-2 )
		{
			return std::nullopt;
		}
		for ( Solid_t &share : shares )
		{
			pieces.push_back( std::move( share ) );
		}
		if ( core )
		{
			pieces.push_back( std::move( *core ) );
		}
	}
	return pieces;
}

//-----------------------------------------------------------------------------
// Purpose: The planes a carver cuts by, facing out of it. Box first: the six sides of its
//          box, top and bottom first (as Make Hollow's walls), then its own faces, which then
//          only cut what is inside the box; everything outside the box is outside the carver,
//          so the hole is the same.
//-----------------------------------------------------------------------------
std::vector<Plane_t> CarvingPlanes( const SolidGeometry_t &carver, CarveStyle_t nStyle )
{
	std::vector<Plane_t> planes;
	if ( nStyle == CarveStyle_t::CARVE_STYLE_BOX_FIRST )
	{
		for ( const std::size_t nAxis : { std::size_t{ 2 }, std::size_t{ 0 }, std::size_t{ 1 } } )
		{
			Point_t normal{};
			normal[ nAxis ] = 1.0;
			planes.push_back( { normal, carver.m_Bounds.m_Maxs[ nAxis ] } );
			normal[ nAxis ] = -1.0;
			planes.push_back( { normal, -carver.m_Bounds.m_Mins[ nAxis ] } );
		}
	}
	for ( const FaceGeometry_t &face : carver.m_Faces )
	{
		// A face on one of the box's sides cuts nothing more.
		const bool bOnBox = std::ranges::any_of( planes, [ & ]( const Plane_t &plane ) { return Dot( plane.m_Normal, face.m_Plane.m_Normal ) > 1.0 - 1e-9 && std::abs( plane.m_flDistance - face.m_Plane.m_flDistance ) < ON_PLANE; } );
		if ( !bOnBox )
		{
			planes.push_back( face.m_Plane );
		}
	}
	return planes;
}

//-----------------------------------------------------------------------------
// Purpose: a and b as one convex solid, when they make one: the sides of each that the other
//          lies behind, which drops the side they meet on; nullopt when the two together
//          aren't convex (what those sides bound is more than both).
//-----------------------------------------------------------------------------
std::optional<Solid_t> Merged( const Solid_t &a, const SolidGeometry_t &shapeA, const Solid_t &b, const SolidGeometry_t &shapeB )
{
	auto behind = []( const SolidGeometry_t &shape, const Plane_t &plane ) {
		return std::ranges::all_of( shape.m_Faces, [ & ]( const FaceGeometry_t &face ) { return std::ranges::all_of( face.m_Points, [ & ]( const Point_t &p ) { return plane.Distance( p ) < ON_PLANE; } ); } );
	};
	Solid_t merged = a;
	merged.m_Sides.clear();
	std::vector<Plane_t> planes;
	auto take = [ & ]( const Solid_t &from, const SolidGeometry_t &shape, const SolidGeometry_t &other ) {
		for ( const FaceGeometry_t &face : shape.m_Faces )
		{
			const bool bSame = std::ranges::any_of( planes, [ & ]( const Plane_t &plane ) { return Dot( plane.m_Normal, face.m_Plane.m_Normal ) > 1.0 - 1e-9 && std::abs( plane.m_flDistance - face.m_Plane.m_flDistance ) < ON_PLANE; } );
			if ( !bSame && face.m_nSide < from.m_Sides.size() && behind( other, face.m_Plane ) )
			{
				merged.m_Sides.push_back( from.m_Sides[ face.m_nSide ] );
				planes.push_back( face.m_Plane );
			}
		}
	};
	take( a, shapeA, shapeB );
	take( b, shapeB, shapeA );
	std::optional<Solid_t> trimmed = Trim( std::move( merged ) );
	if ( !trimmed )
	{
		return std::nullopt;
	}
	const double flBoth = Volume( shapeA ) + Volume( shapeB );
	if ( std::abs( Volume( BuildSolid( *trimmed ) ) - flBoth ) > 1e-6 * flBoth + 1e-3 )
	{
		return std::nullopt;
	}
	return trimmed;
}

//-----------------------------------------------------------------------------
// Purpose: Slivers (a carver face whose plane only grazes the solid leaves a long thin piece
//          along its edge) merged into a neighbour they make one convex solid with, the
//          merge with the fewest sides first; a sliver that merges with none stays.
//-----------------------------------------------------------------------------
void MergeSlivers( std::vector<Solid_t> &pieces )
{
	std::vector<SolidGeometry_t> shapes;
	for ( const Solid_t &piece : pieces )
	{
		shapes.push_back( BuildSolid( piece ) );
	}
	for ( bool bMerged = true; bMerged; )
	{
		bMerged = false;
		for ( std::size_t i = 0; i < pieces.size() && !bMerged; i++ )
		{
			if ( Thickness( shapes[ i ] ) >= SLIVER )
			{
				continue;
			}
			std::optional<Solid_t> best;
			std::size_t nWith = 0;
			for ( std::size_t j = 0; j < pieces.size(); j++ )
			{
				if ( j == i || !shapes[ i ].m_Bounds.Intersects( shapes[ j ].m_Bounds ) )
				{
					continue;
				}
				std::optional<Solid_t> merged = Merged( pieces[ i ], shapes[ i ], pieces[ j ], shapes[ j ] );
				if ( merged && ( !best || merged->m_Sides.size() < best->m_Sides.size() ) )
				{
					best = std::move( merged );
					nWith = j;
				}
			}
			if ( best )
			{
				// The merged piece keeps the lower place, so the first piece stays first.
				const std::size_t nKeep = std::min( i, nWith ), nDrop = std::max( i, nWith );
				pieces[ nKeep ] = std::move( *best );
				shapes[ nKeep ] = BuildSolid( pieces[ nKeep ] );
				pieces.erase( pieces.begin() + static_cast<std::ptrdiff_t>( nDrop ) );
				shapes.erase( shapes.begin() + static_cast<std::ptrdiff_t>( nDrop ) );
				bMerged = true;
			}
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: One carver's pieces of a solid it cuts into, cut as nStyle says. Auto cuts a block
//          and a wedge (one slanted face at most) by slabs, anything rounder by the fan.
//-----------------------------------------------------------------------------
std::vector<Solid_t> CarveByOne( const CMap &map, const Solid_t &piece, const SolidGeometry_t &carver, CarveStyle_t nStyle, double flGrid )
{
	std::vector<Plane_t> planes;
	if ( nStyle == CarveStyle_t::CARVE_STYLE_AUTO )
	{
		const auto nSlanted = std::ranges::count_if( carver.m_Faces, []( const FaceGeometry_t &face ) { return !SquareAxis( face.m_Plane ); } );
		if ( IsBlock( carver ) )
		{
			nStyle = CarveStyle_t::CARVE_STYLE_HAMMER;
		}
		else if ( nSlanted <= 1 )
		{
			// A wedge: as a mapper cuts one, the square faces as slabs, top and bottom first
			// (as Make Hollow's walls), then the one slanted cut across what is left. A fan
			// round its three sides would turn every piece by the slope.
			for ( const std::size_t nAxis : { std::size_t{ 2 }, std::size_t{ 0 }, std::size_t{ 1 } } )
			{
				for ( const double flSign : { 1.0, -1.0 } )
				{
					for ( const FaceGeometry_t &face : carver.m_Faces )
					{
						if ( SquareAxis( face.m_Plane ) == nAxis && face.m_Plane.m_Normal[ nAxis ] * flSign > 0.0 )
						{
							planes.push_back( face.m_Plane );
						}
					}
				}
			}
			for ( const FaceGeometry_t &face : carver.m_Faces )
			{
				if ( !SquareAxis( face.m_Plane ) )
				{
					planes.push_back( face.m_Plane );
				}
			}
		}
		else
		{
			nStyle = CarveStyle_t::CARVE_STYLE_FAN;
		}
	}
	if ( nStyle == CarveStyle_t::CARVE_STYLE_FAN )
	{
		return FanPieces( map, piece, carver, flGrid );
	}
	if ( planes.empty() )
	{
		planes = CarvingPlanes( carver, nStyle );
	}
	std::vector<Solid_t> pieces;
	std::optional<Solid_t> rest = piece;
	for ( const Plane_t &plane : planes )
	{
		if ( !rest )
		{
			break;
		}
		ClipResult_t cut = ClipSolid( map, *rest, plane );
		if ( cut.m_Front )
		{
			pieces.push_back( std::move( *cut.m_Front ) );
		}
		rest = std::move( cut.m_Back );
	}
	return pieces;
}

//-----------------------------------------------------------------------------
// Purpose: The widest gap between the carvers' boxes along an axis, as the plane through its
//          middle (on the grid, else a whole unit, where the gap holds one) and which boxes
//          lie below it; nullopt when every axis has the boxes overlapping.
//-----------------------------------------------------------------------------
std::optional<std::pair<Plane_t, std::vector<bool>>> GapBetween( const std::vector<Box_t> &boxes, double flGrid )
{
	std::optional<std::pair<Plane_t, std::vector<bool>>> best;
	double flWidest = ON_PLANE;
	for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
	{
		std::vector<std::size_t> sorted( boxes.size() );
		std::iota( sorted.begin(), sorted.end(), std::size_t{ 0 } );
		std::ranges::sort( sorted, {}, [ & ]( std::size_t i ) { return boxes[ i ].m_Mins[ nAxis ]; } );
		double flReach = -std::numeric_limits<double>::infinity();
		for ( std::size_t i = 0; i + 1 < sorted.size(); i++ )
		{
			flReach = std::max( flReach, boxes[ sorted[ i ] ].m_Maxs[ nAxis ] );
			const double flNext = boxes[ sorted[ i + 1 ] ].m_Mins[ nAxis ];
			if ( flNext - flReach <= flWidest )
			{
				continue;
			}
			flWidest = flNext - flReach;
			double flAt = ( flReach + flNext ) / 2.0;
			for ( const double flStep : { flGrid, 1.0 } )
			{
				if ( const double flOnGrid = flStep > 0.0 ? std::round( flAt / flStep ) * flStep : flAt; flOnGrid >= flReach && flOnGrid <= flNext )
				{
					flAt = flOnGrid;
					break;
				}
			}
			Point_t normal{};
			normal[ nAxis ] = 1.0;
			std::vector<bool> below( boxes.size(), false );
			for ( std::size_t j = 0; j <= i; j++ )
			{
				below[ sorted[ j ] ] = true;
			}
			best.emplace( Plane_t{ normal, flAt }, std::move( below ) );
		}
	}
	return best;
}

// A carver as Carve sees it: one solid, or several meeting face to face (a torus's pieces).
using Carver_t = std::vector<const SolidGeometry_t *>;

//-----------------------------------------------------------------------------
// Purpose: Whether any of the carver's solids cuts into the solid.
//-----------------------------------------------------------------------------
bool CarverCuts( const Solid_t &solid, const SolidGeometry_t &shape, const Carver_t &carver )
{
	return std::ranges::any_of( carver, [ & ]( const SolidGeometry_t *pPart ) { return Cuts( solid, shape, *pPart ); } );
}

//-----------------------------------------------------------------------------
// Purpose: The pieces of a solid with the carvers that cut it taken out. Carvers apart from
//          each other first split the solid down the middle of the gap between them, so each
//          one's pieces stay on its own side and none is cut again by another's seams (as two
//          holes through one slab); carvers that overlap carve in turn. A carver of several
//          solids is cut round as one shape where it lies in layers (CompoundPieces), else
//          solid by solid.
//-----------------------------------------------------------------------------
std::vector<Solid_t> CarveSolid( const CMap &map, const Solid_t &solid, const std::vector<Carver_t> &carvers, CarveStyle_t nStyle, double flGrid )
{
	if ( carvers.size() >= 2 && nStyle != CarveStyle_t::CARVE_STYLE_HAMMER )
	{
		std::vector<Box_t> boxes;
		for ( const Carver_t &carver : carvers )
		{
			Box_t box;
			for ( const SolidGeometry_t *pPart : carver )
			{
				box.Add( pPart->m_Bounds.m_Mins );
				box.Add( pPart->m_Bounds.m_Maxs );
			}
			boxes.push_back( box );
		}
		if ( const auto gap = GapBetween( boxes, flGrid ) )
		{
			const auto &[ plane, below ] = *gap;
			ClipResult_t cut = ClipSolid( map, solid, plane );
			std::vector<Solid_t> pieces;
			const std::pair<std::optional<Solid_t> *, bool> sides[] = { { &cut.m_Back, true }, { &cut.m_Front, false } };
			for ( const auto &[ pPart, bBelow ] : sides )
			{
				if ( !*pPart )
				{
					continue;
				}
				const SolidGeometry_t shape = BuildSolid( **pPart );
				std::vector<Carver_t> cutting;
				for ( std::size_t i = 0; i < carvers.size(); i++ )
				{
					if ( below[ i ] == bBelow && CarverCuts( **pPart, shape, carvers[ i ] ) )
					{
						cutting.push_back( carvers[ i ] );
					}
				}
				if ( cutting.empty() )
				{
					pieces.push_back( std::move( **pPart ) );
					continue;
				}
				for ( Solid_t &piece : CarveSolid( map, **pPart, cutting, nStyle, flGrid ) )
				{
					pieces.push_back( std::move( piece ) );
				}
			}
			return pieces;
		}
	}
	std::vector<Solid_t> pieces{ solid };
	for ( const Carver_t &carver : carvers )
	{
		std::vector<Solid_t> next;
		for ( Solid_t &piece : pieces )
		{
			const SolidGeometry_t shape = BuildSolid( piece );
			if ( !CarverCuts( piece, shape, carver ) )
			{
				next.push_back( std::move( piece ) );
				continue;
			}
			if ( carver.size() > 1 && nStyle != CarveStyle_t::CARVE_STYLE_HAMMER && nStyle != CarveStyle_t::CARVE_STYLE_BOX_FIRST )
			{
				if ( std::optional<std::vector<Solid_t>> parts = CompoundPieces( map, piece, carver, flGrid ) )
				{
					for ( Solid_t &part : *parts )
					{
						next.push_back( std::move( part ) );
					}
					continue;
				}
			}
			// Solid by solid: each cuts what the ones before left.
			std::vector<Solid_t> left{ std::move( piece ) };
			for ( const SolidGeometry_t *pPart : carver )
			{
				std::vector<Solid_t> after;
				for ( Solid_t &part : left )
				{
					if ( !Cuts( part, BuildSolid( part ), *pPart ) )
					{
						after.push_back( std::move( part ) );
						continue;
					}
					for ( Solid_t &cut : CarveByOne( map, part, *pPart, nStyle, flGrid ) )
					{
						after.push_back( std::move( cut ) );
					}
				}
				left = std::move( after );
			}
			for ( Solid_t &part : left )
			{
				next.push_back( std::move( part ) );
			}
		}
		pieces = std::move( next );
	}
	return pieces;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: A new solid for the map: ids of its own, no span, no old owner.
//-----------------------------------------------------------------------------
Solid_t AsNew( Solid_t solid, int &nNextId, int &nNextSide )
{
	solid.m_Span = {};
	solid.m_nId = nNextId++;
	solid.m_nReadEntity = -2;
	solid.m_bChanged = false;
	solid.m_bDeleted = false;
	for ( Side_t &side : solid.m_Sides )
	{
		side.m_Span = {};
		side.m_nId = nNextSide++;
	}
	return solid;
}

//-----------------------------------------------------------------------------
// Purpose: The plane's own axes give the three points; the texture is world-aligned on the new
//          face, at the scale of the side it is like, as Hammer's clip leaves it.
//-----------------------------------------------------------------------------
Side_t SideOnPlane( const CMap &map, const Plane_t &plane, const Side_t &like )
{
	const Point_t n = Normalized( plane.m_Normal );
	const Point_t p1 = Scale( n, plane.m_flDistance );
	const auto [ u, v ] = FaceAxes( n );
	// (p0 - p1) x (p2 - p1) must run along the normal: u x v does when v = u x n... use u and -v.
	const Point_t a = Scale( u, 64.0 );
	const Point_t b = Scale( v, -64.0 );
	Side_t side;
	side.m_Plane = { Add( p1, a ), p1, Add( p1, b ) };
	if ( const std::optional<Plane_t> check = PlaneFromPoints( side.m_Plane ); check && Dot( check->m_Normal, n ) < 0.0 )
	{
		std::swap( side.m_Plane[ 0 ], side.m_Plane[ 2 ] );
	}
	side.m_bPlaneRead = true;
	side.m_szMaterial = like.m_szMaterial;
	side.m_nMaterial = like.m_nMaterial;
	const auto [ wu, wv ] = WorldAxes( n );
	side.m_UAxis = { wu, 0.0, like.m_UAxis.m_flScale };
	side.m_VAxis = { wv, 0.0, like.m_VAxis.m_flScale };
	side.m_nLightmapScale = like.m_nLightmapScale;
	side.m_nSmoothingGroups = 0;
	static_cast<void>( map );
	return side;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
ClipResult_t ClipSolid( const CMap &map, const Solid_t &solid, const Plane_t &plane )
{
	ClipResult_t result;
	if ( solid.m_Sides.empty() || std::ranges::any_of( solid.m_Sides, []( const Side_t &side ) { return static_cast<bool>( side.m_pDisp ); } ) )
	{
		return result;
	}
	const SolidGeometry_t shape = BuildSolid( solid );
	if ( !shape.IsValid() )
	{
		return result;
	}
	const auto [ bFront, bBack ] = Straddles( shape, plane );
	if ( !bFront || !bBack )
	{
		// Wholly on one side: that part is the solid as it is.
		( bFront ? result.m_Front : result.m_Back ) = solid;
		return result;
	}
	// In front: the part the plane's back side closes off (a side faces out of its solid, so
	// the new side's normal points into the plane's front... away from the kept part).
	Solid_t front = solid;
	front.m_Sides.push_back( SideOnPlane( map, Flipped( plane ), solid.m_Sides.front() ) );
	Solid_t back = solid;
	back.m_Sides.push_back( SideOnPlane( map, plane, solid.m_Sides.front() ) );
	result.m_Front = Trim( std::move( front ) );
	result.m_Back = Trim( std::move( back ) );
	return result;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
MapEdit_t ClipObjects( const CScene &scene, const std::vector<std::uint32_t> &objects, const Plane_t &plane, ClipKeep_t nKeep, std::vector<std::uint32_t> *pAdded )
{
	MapEdit_t edit;
	const CMap &map = scene.m_Map;
	int nNextId = scene.m_nNextObjectId;
	int nNextSide = scene.m_nNextSideId;
	std::uint32_t nObject = scene.GetObjectCount();
	auto nNewIndex = static_cast<std::uint32_t>( map.m_Solids.size() );
	for ( const std::uint32_t nSolid : ObjectsOf( scene, objects ).m_Solids )
	{
		const Solid_t &solid = map.m_Solids[ nSolid ];
		ClipResult_t cut = ClipSolid( map, solid, plane );
		if ( !cut.m_Front || !cut.m_Back )
		{
			continue; // the plane misses it (or it can't be cut)
		}
		std::optional<Solid_t> &kept = nKeep == ClipKeep_t::CLIP_KEEP_BACK ? cut.m_Back : cut.m_Front;
		std::optional<Solid_t> &other = nKeep == ClipKeep_t::CLIP_KEEP_BACK ? cut.m_Front : cut.m_Back;
		kept->m_bChanged = true;
		for ( Side_t &side : kept->m_Sides )
		{
			side.m_nId = side.m_nId == 0 ? nNextSide++ : side.m_nId;
		}
		edit.m_Solids.emplace_back( nSolid, std::move( *kept ) );
		if ( nKeep == ClipKeep_t::CLIP_KEEP_BOTH )
		{
			Solid_t added = AsNew( std::move( *other ), nNextId, nNextSide );
			added.m_nEntity = solid.m_nEntity;
			edit.m_Solids.emplace_back( nNewIndex++, std::move( added ) );
			if ( pAdded )
			{
				pAdded->push_back( nObject++ );
			}
		}
	}
	return edit;
}

//-----------------------------------------------------------------------------
// Purpose: Each solid the carvers cut into is replaced by its pieces outside them (CarveSolid);
//          the first piece takes the solid's place. Solids cut that make one convex solid
//          together are merged first, the first of them taking the place.
//-----------------------------------------------------------------------------
MapEdit_t CarveObjects( const CScene &scene, const std::vector<std::uint32_t> &carvers, std::vector<std::uint32_t> *pAdded, const CarveOptions_t &options )
{
	MapEdit_t edit;
	const CMap &map = scene.m_Map;
	int nNextId = scene.m_nNextObjectId;
	int nNextSide = scene.m_nNextSideId;
	std::uint32_t nObject = scene.GetObjectCount();
	auto nNewIndex = static_cast<std::uint32_t>( map.m_Solids.size() );
	const std::vector<std::uint32_t> carving = ObjectsOf( scene, carvers ).m_Solids;
	// Carvers meeting face to face are one shape (a torus's pieces), but only outside Hammer's
	// own style, which cuts by each in turn.
	std::vector<const SolidGeometry_t *> shapes;
	for ( const std::uint32_t nCarver : carving )
	{
		if ( scene.m_Solids[ nCarver ].IsValid() )
		{
			shapes.push_back( &scene.m_Solids[ nCarver ] );
		}
	}
	std::vector<Carver_t> carverSets;
	if ( options.m_nStyle == CarveStyle_t::CARVE_STYLE_HAMMER )
	{
		for ( const SolidGeometry_t *pShape : shapes )
		{
			carverSets.push_back( { pShape } );
		}
	}
	else
	{
		for ( const std::vector<std::size_t> &set : MeetingSets( shapes ) )
		{
			Carver_t &carver = carverSets.emplace_back();
			for ( const std::size_t i : set )
			{
				carver.push_back( shapes[ i ] );
			}
		}
	}
	// The solids cut, as a mapper would rebuild them: those that make one convex solid together
	// (a block left in pieces by an earlier carve, a wall built of two) merged first, so the
	// hole is cut round once and the old seams don't run through the new pieces. Hammer's
	// style cuts each as it is.
	struct Target_t
	{
		Solid_t m_Solid;
		SolidGeometry_t m_Shape;
		std::vector<std::uint32_t> m_Sources; // the map's solids it is made of, the first taking its place
	};
	std::vector<Target_t> targets;
	for ( std::uint32_t nSolid = 0; nSolid < map.m_Solids.size(); nSolid++ )
	{
		const Solid_t &target = map.m_Solids[ nSolid ];
		if ( target.m_bDeleted || std::ranges::find( carving, nSolid ) != carving.end() )
		{
			continue;
		}
		if ( std::ranges::any_of( carverSets, [ & ]( const Carver_t &carver ) { return CarverCuts( target, scene.m_Solids[ nSolid ], carver ); } ) )
		{
			targets.push_back( { target, scene.m_Solids[ nSolid ], { nSolid } } );
		}
	}
	if ( options.m_nStyle != CarveStyle_t::CARVE_STYLE_HAMMER )
	{
		for ( bool bMerged = true; bMerged; )
		{
			bMerged = false;
			for ( std::size_t i = 0; i < targets.size() && !bMerged; i++ )
			{
				for ( std::size_t j = i + 1; j < targets.size() && !bMerged; j++ )
				{
					Target_t &a = targets[ i ];
					const Target_t &b = targets[ j ];
					if ( a.m_Solid.m_nEntity != b.m_Solid.m_nEntity || !SolidsMeet( a.m_Shape, b.m_Shape ) )
					{
						continue;
					}
					if ( std::optional<Solid_t> merged = Merged( a.m_Solid, a.m_Shape, b.m_Solid, b.m_Shape ) )
					{
						a.m_Solid = std::move( *merged );
						// Its sides come from more than one solid's text: written afresh.
						for ( Side_t &side : a.m_Solid.m_Sides )
						{
							side.m_Span = {};
						}
						a.m_Shape = BuildSolid( a.m_Solid );
						a.m_Sources.insert( a.m_Sources.end(), b.m_Sources.begin(), b.m_Sources.end() );
						targets.erase( targets.begin() + static_cast<std::ptrdiff_t>( j ) );
						bMerged = true;
					}
				}
			}
		}
	}
	for ( Target_t &merged : targets )
	{
		const std::uint32_t nSolid = merged.m_Sources.front();
		const Solid_t &target = merged.m_Solid;
		for ( std::size_t n = 1; n < merged.m_Sources.size(); n++ )
		{
			Solid_t gone = map.m_Solids[ merged.m_Sources[ n ] ];
			gone.m_bDeleted = true;
			edit.m_Solids.emplace_back( merged.m_Sources[ n ], std::move( gone ) );
		}
		std::vector<Carver_t> cutting;
		for ( const Carver_t &carver : carverSets )
		{
			if ( CarverCuts( target, merged.m_Shape, carver ) )
			{
				cutting.push_back( carver );
			}
		}
		std::vector<Solid_t> pieces = CarveSolid( map, target, cutting, options.m_nStyle, options.m_flGrid );
		if ( options.m_nStyle != CarveStyle_t::CARVE_STYLE_HAMMER )
		{
			MergeSlivers( pieces );
		}
		if ( pieces.empty() )
		{
			Solid_t gone = target;
			gone.m_bDeleted = true;
			edit.m_Solids.emplace_back( nSolid, std::move( gone ) );
			continue;
		}
		if ( options.m_bGroup && pieces.size() > 1 )
		{
			// The new group sits inside the one the solid was in.
			Group_t group;
			group.m_nId = nNextId++;
			group.m_Editor.m_Color = { 220, 220, 220 };
			group.m_Editor.m_bHasColor = true;
			group.m_Editor.m_nGroup = target.m_Editor.m_nGroup;
			for ( Solid_t &piece : pieces )
			{
				piece.m_Editor.m_nGroup = group.m_nId;
				piece.m_Editor.m_bChanged = true;
			}
			edit.m_Groups.push_back( group );
		}
		for ( std::size_t i = 0; i < pieces.size(); i++ )
		{
			if ( i == 0 )
			{
				pieces[ i ].m_bChanged = true;
				for ( Side_t &side : pieces[ i ].m_Sides )
				{
					side.m_nId = side.m_nId == 0 ? nNextSide++ : side.m_nId;
				}
				edit.m_Solids.emplace_back( nSolid, std::move( pieces[ i ] ) );
				continue;
			}
			Solid_t added = AsNew( std::move( pieces[ i ] ), nNextId, nNextSide );
			added.m_nEntity = target.m_nEntity;
			edit.m_Solids.emplace_back( nNewIndex++, std::move( added ) );
			if ( pAdded )
			{
				pAdded->push_back( nObject++ );
			}
		}
	}
	return edit;
}

//-----------------------------------------------------------------------------
// Purpose: Wall i is the solid cut to the slab between face i's plane and that plane moved in
//          by the width, and cut back by the earlier walls' inner planes so walls don't
//          overlap; the walls share a new group, as Hammer's do. A negative width grows the
//          solid outward first and builds the slabs outside the faces. Solids meeting face to
//          face (a torus's pieces) are one shape: their walls meet where they do, open to each
//          other, in one group.
//-----------------------------------------------------------------------------
MapEdit_t HollowObjects( const CScene &scene, const std::vector<std::uint32_t> &objects, double flWallWidth, std::vector<std::uint32_t> *pAdded )
{
	MapEdit_t edit;
	const CMap &map = scene.m_Map;
	int nNextId = scene.m_nNextObjectId;
	int nNextSide = scene.m_nNextSideId;
	std::uint32_t nObject = scene.GetObjectCount();
	auto nNewIndex = static_cast<std::uint32_t>( map.m_Solids.size() );
	if ( std::abs( flWallWidth ) < 1.0 )
	{
		return edit;
	}
	// Solids meeting face to face (a torus's pieces) are hollowed as the one shape they make:
	// no wall where they meet, and one group for them all.
	std::vector<std::uint32_t> hollowing;
	std::vector<const SolidGeometry_t *> shapes;
	for ( const std::uint32_t nSolid : ObjectsOf( scene, objects ).m_Solids )
	{
		const Solid_t &solid = map.m_Solids[ nSolid ];
		if ( scene.m_Solids[ nSolid ].IsValid() && std::ranges::none_of( solid.m_Sides, []( const Side_t &side ) { return static_cast<bool>( side.m_pDisp ); } ) )
		{
			hollowing.push_back( nSolid );
			shapes.push_back( &scene.m_Solids[ nSolid ] );
		}
	}
	const std::vector<std::vector<std::size_t>> sets = MeetingSets( shapes );
	std::vector<int> groupOf( hollowing.size(), 0 );
	for ( std::size_t n = 0; n < hollowing.size(); n++ )
	{
		const Solid_t &solid = map.m_Solids[ hollowing[ n ] ];
		const SolidGeometry_t &shape = *shapes[ n ];
		const std::uint32_t nSolid = hollowing[ n ];
		const std::vector<std::size_t> &set = *std::ranges::find_if( sets, [ & ]( const std::vector<std::size_t> &s ) { return std::ranges::find( s, n ) != s.end(); } );
		std::vector<bool> shared( shape.m_Faces.size(), false );
		for ( std::size_t f = 0; f < shape.m_Faces.size(); f++ )
		{
			for ( const std::size_t m : set )
			{
				shared[ f ] = shared[ f ] || ( m != n && std::ranges::any_of( shapes[ m ]->m_Faces, [ & ]( const FaceGeometry_t &other ) { return FacesMeet( shape.m_Faces[ f ], other ); } ) );
			}
		}
		// Outward: the solid every plane of which has moved out, the walls between the old
		// planes and the new.
		Solid_t whole = solid;
		std::vector<Plane_t> outer;
		std::vector<Plane_t> inner;
		for ( std::size_t f = 0; f < shape.m_Faces.size(); f++ )
		{
			const Plane_t &plane = shape.m_Faces[ f ].m_Plane; // facing out of the solid
			if ( shared[ f ] )
			{
				// Against another of the shape's solids: it stays, and holds no wall.
				outer.push_back( plane );
				inner.push_back( plane );
			}
			else if ( flWallWidth > 0.0 )
			{
				outer.push_back( plane );
				inner.push_back( Shifted( plane, -flWallWidth ) );
			}
			else
			{
				outer.push_back( Shifted( plane, -flWallWidth ) );
				inner.push_back( plane );
			}
		}
		if ( flWallWidth < 0.0 )
		{
			whole.m_Sides.clear();
			for ( std::size_t i = 0; i < outer.size(); i++ )
			{
				whole.m_Sides.push_back( SideOnPlane( map, outer[ i ], solid.m_Sides[ shape.m_Faces[ i ].m_nSide ] ) );
				whole.m_Sides.back().m_UAxis = solid.m_Sides[ shape.m_Faces[ i ].m_nSide ].m_UAxis;
				whole.m_Sides.back().m_VAxis = solid.m_Sides[ shape.m_Faces[ i ].m_nSide ].m_VAxis;
			}
		}
		const int nGroup = groupOf[ set.front() ] != 0 ? groupOf[ set.front() ] : nNextId;
		std::vector<Solid_t> walls;
		for ( std::size_t i = 0; i < outer.size(); i++ )
		{
			if ( shared[ i ] )
			{
				continue;
			}
			// Between the outer plane (kept by the solid's own side) and the inner one: the part
			// outside the inner plane (its front, which faces out).
			std::optional<Solid_t> wall = ClipSolid( map, whole, inner[ i ] ).m_Front;
			for ( std::size_t j = 0; j < i && wall; j++ )
			{
				if ( !shared[ j ] )
				{
					wall = ClipSolid( map, *wall, inner[ j ] ).m_Back;
				}
			}
			if ( wall )
			{
				wall->m_Editor.m_nGroup = nGroup;
				wall->m_Editor.m_bChanged = true;
				walls.push_back( std::move( *wall ) );
			}
		}
		if ( walls.empty() )
		{
			continue;
		}
		if ( groupOf[ set.front() ] == 0 )
		{
			Group_t group;
			group.m_nId = nNextId++;
			group.m_Editor.m_Color = { 220, 220, 220 };
			group.m_Editor.m_bHasColor = true;
			edit.m_Groups.push_back( group );
			groupOf[ set.front() ] = group.m_nId;
		}
		for ( std::size_t i = 0; i < walls.size(); i++ )
		{
			if ( i == 0 )
			{
				walls[ i ].m_bChanged = true;
				for ( Side_t &side : walls[ i ].m_Sides )
				{
					side.m_nId = side.m_nId == 0 ? nNextSide++ : side.m_nId;
				}
				edit.m_Solids.emplace_back( nSolid, std::move( walls[ i ] ) );
				continue;
			}
			Solid_t added = AsNew( std::move( walls[ i ] ), nNextId, nNextSide );
			added.m_nEntity = solid.m_nEntity;
			edit.m_Solids.emplace_back( nNewIndex++, std::move( added ) );
			if ( pAdded )
			{
				pAdded->push_back( nObject++ );
			}
		}
	}
	return edit;
}

} // namespace vt::map
