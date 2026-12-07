//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Terrain.h.
//
//===========================================================================//
#include "map/Terrain.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>

#include "map/Brushes.h"
#include "map/DispEdit.h"
#include "map/Displacement.h"
#include "map/Edit.h"

namespace vt::map
{

namespace
{

constexpr std::string_view NODRAW = "TOOLS/TOOLSNODRAW";

//-----------------------------------------------------------------------------
// Purpose: A lattice point's hash, mixed so neighbouring points and seeds share nothing.
//-----------------------------------------------------------------------------
std::uint32_t HashPoint( std::int64_t x, std::int64_t y, std::uint32_t nSeed )
{
	std::uint64_t h = static_cast<std::uint64_t>( x ) * 0x9e3779b97f4a7c15ull ^ static_cast<std::uint64_t>( y ) * 0xc2b2ae3d27d4eb4full ^ static_cast<std::uint64_t>( nSeed ) * 0x165667b19e3779f9ull;
	h ^= h >> 31;
	h *= 0xbf58476d1ce4e5b9ull;
	h ^= h >> 29;
	return static_cast<std::uint32_t>( h );
}

//-----------------------------------------------------------------------------
// Purpose: Gradient noise: each lattice point's own direction, blended smoothly between
//          them; about -1 to 1, 0 at the lattice points.
//-----------------------------------------------------------------------------
double Noise( double x, double y, std::uint32_t nSeed )
{
	const double flX0 = std::floor( x );
	const double flY0 = std::floor( y );
	const auto nX = static_cast<std::int64_t>( flX0 );
	const auto nY = static_cast<std::int64_t>( flY0 );
	const double fx = x - flX0;
	const double fy = y - flY0;
	const auto corner = [ & ]( std::int64_t i, std::int64_t j, double dx, double dy ) {
		const double flAngle = static_cast<double>( HashPoint( nX + i, nY + j, nSeed ) & 0xffffu ) / 65536.0 * 2.0 * std::numbers::pi;
		return std::cos( flAngle ) * dx + std::sin( flAngle ) * dy;
	};
	const auto fade = []( double t ) { return t * t * t * ( t * ( t * 6.0 - 15.0 ) + 10.0 ); };
	const double u = fade( fx );
	const double v = fade( fy );
	const double a = std::lerp( corner( 0, 0, fx, fy ), corner( 1, 0, fx - 1.0, fy ), u );
	const double b = std::lerp( corner( 0, 1, fx, fy - 1.0 ), corner( 1, 1, fx - 1.0, fy - 1.0 ), u );
	return std::lerp( a, b, v ) * std::numbers::sqrt2;
}

//-----------------------------------------------------------------------------
// Purpose: Layers of noise, each twice as fine and m_flRoughness as strong as the one before,
//          about -1 to 1. Each layer has a seed of its own, so they don't line up.
//-----------------------------------------------------------------------------
double Fractal( const TerrainParams_t &params, double x, double y, std::uint32_t nSalt )
{
	double flSum = 0.0;
	double flAmplitude = 1.0;
	double flTotal = 0.0;
	double flFrequency = 1.0;
	for ( int i = 0; i < std::max( params.m_nOctaves, 1 ); i++ )
	{
		flSum += flAmplitude * Noise( x * flFrequency, y * flFrequency, params.m_nSeed * 131u + nSalt * 7919u + static_cast<std::uint32_t>( i ) );
		flTotal += flAmplitude;
		flAmplitude *= params.m_flRoughness;
		flFrequency *= 2.0;
	}
	return std::clamp( flSum / flTotal * 1.5, -1.0, 1.0 );
}

//-----------------------------------------------------------------------------
// Purpose: Ridged noise, 0 to 1: each layer folded at zero into a crest, finer layers
//          weighted by the coarser ones so they gather on the crests, as eroded ranges look.
//-----------------------------------------------------------------------------
double Ridged( const TerrainParams_t &params, double x, double y )
{
	double flSum = 0.0;
	double flAmplitude = 1.0;
	double flTotal = 0.0;
	double flFrequency = 1.0;
	double flWeight = 1.0;
	for ( int i = 0; i < std::max( params.m_nOctaves, 1 ); i++ )
	{
		double flRidge = 1.0 - std::abs( Noise( x * flFrequency, y * flFrequency, params.m_nSeed * 131u + 17u + static_cast<std::uint32_t>( i ) ) );
		flRidge *= flRidge;
		flSum += flRidge * flAmplitude * flWeight;
		flTotal += flAmplitude;
		flWeight = std::clamp( flRidge * 1.5, 0.0, 1.0 );
		flAmplitude *= params.m_flRoughness;
		flFrequency *= 2.0;
	}
	return std::clamp( flSum / flTotal * 1.3, 0.0, 1.0 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double SmoothStep( double a, double b, double x )
{
	const double t = std::clamp( ( x - a ) / ( b - a ), 0.0, 1.0 );
	return t * t * ( 3.0 - 2.0 * t );
}

//-----------------------------------------------------------------------------
// Purpose: How far (x, y) is across from the winding path a ravine or tunnel follows: it runs
//          along the box's longer side, swinging a quarter of the shorter side each way.
//-----------------------------------------------------------------------------
double PathDistance( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const bool bAlongX = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] >= box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	const double flAlong = bAlongX ? x - box.m_Mins[ 0 ] : y - box.m_Mins[ 1 ];
	const double flAcross = bAlongX ? y - box.m_Mins[ 1 ] : x - box.m_Mins[ 0 ];
	const double flSpan = bAlongX ? box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] : box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double flSwing = std::max( flSpan * 0.5 - params.m_flWidth * 0.5, 0.0 ) * 0.5;
	const double flMiddle = flSpan * 0.5 + flSwing * ( 0.7 * Noise( flAlong / ( flFeature * 2.0 ), 0.5, params.m_nSeed * 131u + 29u ) + 0.3 * Noise( flAlong / flFeature, 3.5, params.m_nSeed * 131u + 31u ) );
	return std::abs( flAcross - flMiddle );
}

//-----------------------------------------------------------------------------
// Purpose: The box's sides as 0 at the edge to 1 a third of the way in.
//-----------------------------------------------------------------------------
double EdgeWeight( const Box_t &box, double x, double y )
{
	const double flHalfX = ( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] ) * 0.5;
	const double flHalfY = ( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) * 0.5;
	const double flIn = std::min( std::min( x - box.m_Mins[ 0 ], box.m_Maxs[ 0 ] - x ) / std::max( flHalfX, 1.0 ), std::min( y - box.m_Mins[ 1 ], box.m_Maxs[ 1 ] - y ) / std::max( flHalfY, 1.0 ) );
	return SmoothStep( 0.0, 0.66, flIn );
}

//-----------------------------------------------------------------------------
// Purpose: The cave's floor and ceiling, each 0 (as far from the middle as they go: the
//          tunnel) to 1 (at the middle, closed).
//-----------------------------------------------------------------------------
double CaveClosed( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const double flHalf = std::max( params.m_flWidth * 0.5, 1.0 );
	const double flWobble = 0.25 * Fractal( params, ( x - box.m_Mins[ 0 ] ) / std::max( params.m_flFeatureSize * 0.5, 1.0 ), ( y - box.m_Mins[ 1 ] ) / std::max( params.m_flFeatureSize * 0.5, 1.0 ), 5 );
	return SmoothStep( 0.55, 1.0, PathDistance( params, box, x, y ) / flHalf + flWobble );
}

//-----------------------------------------------------------------------------
// Purpose: The ground's height, 0 (the top of the brushes) to 1 (the box's top).
//-----------------------------------------------------------------------------
double Ground( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double u = ( x - box.m_Mins[ 0 ] ) / flFeature;
	const double v = ( y - box.m_Mins[ 1 ] ) / flFeature;
	double h = 0.0;
	switch ( params.m_nKind )
	{
		case TerrainKind_t::TERRAIN_KIND_HILLS:
			h = 0.5 + 0.5 * Fractal( params, u, v, 1 );
			break;
		case TerrainKind_t::TERRAIN_KIND_MOUNTAINS:
			h = std::pow( Ridged( params, u, v ), 1.5 );
			break;
		case TerrainKind_t::TERRAIN_KIND_RAVINE:
		{
			const double flGround = 0.78 + 0.18 * Fractal( params, u, v, 2 );
			const double flBed = 0.06 + 0.04 * Fractal( params, u * 3.0, v * 3.0, 3 );
			const double flHalf = std::max( params.m_flWidth * 0.5, 1.0 );
			// Steep walls a little rough, a flat bed along the bottom.
			const double flRough = 0.15 * Fractal( params, u * 4.0, v * 4.0, 4 );
			const double t = std::clamp( ( PathDistance( params, box, x, y ) / flHalf - 0.3 ) / 0.7 + flRough, 0.0, 1.0 );
			h = std::lerp( flBed, flGround, std::pow( SmoothStep( 0.0, 1.0, t ), 0.7 ) );
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_MESAS:
		{
			const int nLevels = std::max( params.m_nTerraces, 1 );
			const double flLevel = std::clamp( 0.5 + 0.5 * Fractal( params, u, v, 6 ), 0.0, 0.999 ) * nLevels;
			const double flFloor = std::floor( flLevel );
			h = ( flFloor + SmoothStep( 0.7, 0.95, flLevel - flFloor ) ) / nLevels;
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_CAVE:
			return 0.04 + 0.04 * Fractal( params, u * 2.0, v * 2.0, 7 ) + 0.92 * CaveClosed( params, box, x, y );
	}
	h = std::clamp( h, 0.0, 1.0 );
	switch ( params.m_nEdge )
	{
		case TerrainEdge_t::TERRAIN_EDGE_RISE: h = std::lerp( 1.0, h, EdgeWeight( box, x, y ) ); break;
		case TerrainEdge_t::TERRAIN_EDGE_FALL: h *= EdgeWeight( box, x, y ); break;
		case TerrainEdge_t::TERRAIN_EDGE_NONE: break;
	}
	return h;
}

//-----------------------------------------------------------------------------
// Purpose: The heights the floor and the cave's ceiling run between.
//-----------------------------------------------------------------------------
struct Range_t
{
	double m_flFloor = 0.0;   // the top of the brushes under the terrain
	double m_flTop = 0.0;     // the box's top, or the cave's middle
	double m_flCeiling = 0.0; // the bottom of the cave's top brushes
};

Range_t RangeOf( const TerrainParams_t &params, const Box_t &box )
{
	Range_t range;
	range.m_flFloor = box.m_Mins[ 2 ] + params.m_flThickness;
	range.m_flCeiling = box.m_Maxs[ 2 ] - params.m_flThickness;
	range.m_flTop = params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE ? ( range.m_flFloor + range.m_flCeiling ) * 0.5 : box.m_Maxs[ 2 ];
	return range;
}

//-----------------------------------------------------------------------------
// Purpose: A brush's face given a displacement following height, which says where along the
//          face's normal (up or down) each point ends up; steep ground gets the second texture.
//-----------------------------------------------------------------------------
template <typename Height_t>
bool Displace( Solid_t &solid, double flNormalZ, const TerrainParams_t &params, const Height_t &height )
{
	const SolidGeometry_t geometry = BuildSolid( solid );
	const auto face = std::ranges::find_if( geometry.m_Faces, [ flNormalZ ]( const FaceGeometry_t &f ) { return f.m_Plane.m_Normal[ 2 ] * flNormalZ > 0.9; } );
	if ( face == geometry.m_Faces.end() || face->m_nSide >= solid.m_Sides.size() )
		return false;
	std::optional<DispInfo_t> disp = MakeDisplacement( *face, params.m_nPower );
	if ( !disp )
		return false;
	const std::optional<DispMesh_t> flat = BuildDisplacement( *disp, *face );
	if ( !flat || flat->m_Flat.size() != disp->m_Distances.size() )
		return false;
	const double flStep = std::max( Length( Subtract( flat->m_Corners[ 1 ], flat->m_Corners[ 0 ] ) ) / ( disp->GetSize() - 1 ), 1.0 );
	for ( std::size_t i = 0; i < flat->m_Flat.size(); i++ )
	{
		const Point_t &p = flat->m_Flat[ i ];
		// Along the face's normal: up for a floor, down for a ceiling. A negative distance is
		// written as the opposite normal, as Hammer keeps them.
		const double flDistance = ( height( p[ 0 ], p[ 1 ] ) - p[ 2 ] ) * flNormalZ;
		disp->m_Normals[ i ] = CVec3{ 0.0f, 0.0f, static_cast<float>( flDistance >= 0.0 ? flNormalZ : -flNormalZ ) };
		disp->m_Distances[ i ] = static_cast<float>( std::abs( flDistance ) );
		if ( params.m_bSlopeAlpha )
		{
			const double dx = ( height( p[ 0 ] + flStep, p[ 1 ] ) - height( p[ 0 ] - flStep, p[ 1 ] ) ) / ( 2.0 * flStep );
			const double dy = ( height( p[ 0 ], p[ 1 ] + flStep ) - height( p[ 0 ], p[ 1 ] - flStep ) ) / ( 2.0 * flStep );
			// Steeper than about 35 degrees starts to show rock; 50 and up is all rock.
			disp->m_Alphas[ i ] = static_cast<float>( 255.0 * SmoothStep( 0.7, 1.2, std::hypot( dx, dy ) ) );
		}
	}
	TagTriangles( *disp, *face );
	solid.m_Sides[ face->m_nSide ].m_pDisp = std::make_unique<DispInfo_t>( std::move( *disp ) );
	return true;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double TerrainHeight( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const Range_t range = RangeOf( params, box );
	return range.m_flFloor + Ground( params, box, x, y ) * ( range.m_flTop - range.m_flFloor );
}

//-----------------------------------------------------------------------------
// Purpose: Its own noise, closing on the floor's middle where the floor rises to it.
//-----------------------------------------------------------------------------
double CaveCeiling( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const Range_t range = RangeOf( params, box );
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double flDrop = 0.06 + 0.06 * Fractal( params, ( x - box.m_Mins[ 0 ] ) / flFeature * 2.0, ( y - box.m_Mins[ 1 ] ) / flFeature * 2.0, 8 );
	const double flClosed = std::clamp( flDrop + 0.94 * CaveClosed( params, box, x, y ), 0.0, 1.0 );
	return range.m_flCeiling - flClosed * ( range.m_flCeiling - range.m_flTop );
}

//-----------------------------------------------------------------------------
// Purpose: The box's size against the brushes' thickness, and the tiles it splits into.
//-----------------------------------------------------------------------------
std::string TerrainProblem( const Box_t &box, const TerrainParams_t &params, std::size_t *pDisplacements )
{
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	const bool bCave = params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE;
	const double flTile = std::max( params.m_flTileSize, 16.0 );
	const std::size_t nCount = static_cast<std::size_t>( std::max( 1.0, std::round( flWidth / flTile ) ) ) * static_cast<std::size_t>( std::max( 1.0, std::round( flDepth / flTile ) ) ) * ( bCave ? 2 : 1 );
	if ( pDisplacements )
		*pDisplacements = nCount;
	if ( flWidth < 1.0 || flDepth < 1.0 )
		return "The box needs some width and depth.";
	if ( params.m_nPower < 2 || params.m_nPower > 4 )
		return "Displacements' power is 2, 3 or 4.";
	if ( params.m_flThickness < 1.0 || box.m_Maxs[ 2 ] - box.m_Mins[ 2 ] < params.m_flThickness * ( bCave ? 2.0 : 1.0 ) + 8.0 )
		return bCave ? "The box is too low for a floor and a ceiling with room between." : "The box is too low for the brushes under the terrain.";
	if ( nCount > MAX_TERRAIN_TILES )
		return "That would be " + std::to_string( nCount ) + " displacements, over " + std::to_string( MAX_TERRAIN_TILES ) + ": make the tiles bigger or the box smaller.";
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: The box split into whole-unit tiles about m_flTileSize wide; each a brush of
//          m_flThickness on the box's floor (and for a cave, under its top), nodraw but for
//          the face the displacement is on.
//-----------------------------------------------------------------------------
std::vector<Solid_t> GenerateTerrain( const CMap &map, const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces, std::string *pError )
{
	const auto fail = [ pError ]( std::string szWhy ) {
		if ( pError )
			*pError = std::move( szWhy );
		return std::vector<Solid_t>{};
	};
	if ( std::string szProblem = TerrainProblem( box, params ); !szProblem.empty() )
		return fail( std::move( szProblem ) );
	const bool bCave = params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE;
	const double flTile = std::max( params.m_flTileSize, 16.0 );
	const auto nX = static_cast<std::size_t>( std::max( 1.0, std::round( ( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] ) / flTile ) ) );
	const auto nY = static_cast<std::size_t>( std::max( 1.0, std::round( ( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) / flTile ) ) );
	// Edges on whole units, the box's own where it has them, so tiles meet exactly.
	const auto edges = []( double flMin, double flMax, std::size_t nCount ) {
		std::vector<double> out( nCount + 1 );
		for ( std::size_t i = 0; i <= nCount; i++ )
			out[ i ] = i == 0 ? flMin : i == nCount ? flMax
													: std::round( flMin + ( flMax - flMin ) * static_cast<double>( i ) / static_cast<double>( nCount ) );
		return out;
	};
	const std::vector<double> xs = edges( box.m_Mins[ 0 ], box.m_Maxs[ 0 ], nX );
	const std::vector<double> ys = edges( box.m_Mins[ 1 ], box.m_Maxs[ 1 ], nY );
	const std::string_view szNodraw = map.Store( std::string{ NODRAW } );
	const auto nodrawExcept = [ & ]( Solid_t &solid ) {
		for ( Side_t &side : solid.m_Sides )
		{
			if ( !side.m_pDisp )
			{
				side.m_szMaterial = szNodraw;
				side.m_nMaterial = NEW_MATERIAL;
			}
		}
	};
	const Range_t range = RangeOf( params, box );
	std::vector<Solid_t> solids;
	for ( std::size_t j = 0; j < nY; j++ )
	{
		for ( std::size_t i = 0; i < nX; i++ )
		{
			Solid_t floor = MakeBlock( map, Box_t{ { xs[ i ], ys[ j ], box.m_Mins[ 2 ] }, { xs[ i + 1 ], ys[ j + 1 ], range.m_flFloor } }, faces );
			if ( !Displace( floor, 1.0, params, [ & ]( double x, double y ) { return TerrainHeight( params, box, x, y ); } ) )
				return fail( "A tile's displacement couldn't be made." );
			nodrawExcept( floor );
			solids.push_back( std::move( floor ) );
			if ( bCave )
			{
				Solid_t ceiling = MakeBlock( map, Box_t{ { xs[ i ], ys[ j ], range.m_flCeiling }, { xs[ i + 1 ], ys[ j + 1 ], box.m_Maxs[ 2 ] } }, faces );
				if ( !Displace( ceiling, -1.0, params, [ & ]( double x, double y ) { return CaveCeiling( params, box, x, y ); } ) )
					return fail( "A tile's displacement couldn't be made." );
				nodrawExcept( ceiling );
				solids.push_back( std::move( ceiling ) );
			}
		}
	}
	return solids;
}

} // namespace vt::map
