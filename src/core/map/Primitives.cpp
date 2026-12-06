//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Primitives.h.
//
//===========================================================================//
#include "Primitives.h"

#include <algorithm>
#include <array>
#include <vector>
#include <numbers>
#include <cmath>
#include <cctype>
#include <map>
#include <optional>
#include <string>

#include "map/Edit.h"
#include "map/Entities.h"
#include "map/VmfValues.h"
#include "util/Numbers.h"

namespace vt::map
{

//-----------------------------------------------------------------------------
// Purpose: Each side's plane points go p0, p1, p2 with (p0 - p1) x (p2 - p1) facing out of the
//          solid, as the VMF wants them: from a corner p1 along two of the face's edges a and b,
//          where a x b is the outward normal.
//-----------------------------------------------------------------------------
Solid_t MakeBlock( const CMap &map, const Box_t &box, const FaceDefaults_t &faces )
{
	const std::string_view szMaterial = map.Store( std::string{ faces.m_szMaterial } );
	const Point_t &n = box.m_Mins;
	const Point_t &x = box.m_Maxs;
	const Point_t size = Subtract( x, n );
	struct Face_t
	{
		Point_t m_Corner;
		Point_t m_A; // edges from the corner
		Point_t m_B;
		Point_t m_U; // texture axes
		Point_t m_V;
	};
	const std::array<Face_t, 6> sides = { {
		{ { n[ 0 ], n[ 1 ], x[ 2 ] }, { size[ 0 ], 0, 0 }, { 0, size[ 1 ], 0 }, { 1, 0, 0 }, { 0, -1, 0 } }, // top
		{ { n[ 0 ], n[ 1 ], n[ 2 ] }, { 0, size[ 1 ], 0 }, { size[ 0 ], 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 } }, // bottom
		{ { n[ 0 ], n[ 1 ], n[ 2 ] }, { 0, 0, size[ 2 ] }, { 0, size[ 1 ], 0 }, { 0, 1, 0 }, { 0, 0, -1 } }, // -x
		{ { x[ 0 ], n[ 1 ], n[ 2 ] }, { 0, size[ 1 ], 0 }, { 0, 0, size[ 2 ] }, { 0, 1, 0 }, { 0, 0, -1 } }, // +x
		{ { n[ 0 ], x[ 1 ], n[ 2 ] }, { 0, 0, size[ 2 ] }, { size[ 0 ], 0, 0 }, { 1, 0, 0 }, { 0, 0, -1 } }, // +y
		{ { n[ 0 ], n[ 1 ], n[ 2 ] }, { size[ 0 ], 0, 0 }, { 0, 0, size[ 2 ] }, { 1, 0, 0 }, { 0, 0, -1 } }, // -y
	} };
	Solid_t solid;
	for ( const Face_t &face : sides )
	{
		Side_t side;
		side.m_Plane = { Add( face.m_Corner, face.m_A ), face.m_Corner, Add( face.m_Corner, face.m_B ) };
		side.m_bPlaneRead = true;
		side.m_szMaterial = szMaterial;
		side.m_nMaterial = NEW_MATERIAL;
		side.m_UAxis = { face.m_U, 0.0, faces.m_flTextureScale };
		side.m_VAxis = { face.m_V, 0.0, faces.m_flTextureScale };
		side.m_nLightmapScale = faces.m_nLightmapScale;
		solid.m_Sides.push_back( std::move( side ) );
	}
	solid.m_Editor.m_Color = faces.m_Color;
	solid.m_Editor.m_bHasColor = true;
	return solid;
}

//-----------------------------------------------------------------------------
// Purpose: Each polygon's plane, its three points put so (p0 - p1) x (p2 - p1) points away
//          from the solid's middle, and the texture aligned to the world for its normal.
//-----------------------------------------------------------------------------
Solid_t SolidFromFaces( const CMap &map, const std::vector<std::vector<Point_t>> &polygons, const FaceDefaults_t &faces )
{
	const std::string_view szMaterial = map.Store( std::string{ faces.m_szMaterial } );
	Point_t centre{};
	std::size_t nPoints = 0;
	for ( const std::vector<Point_t> &polygon : polygons )
	{
		for ( const Point_t &p : polygon )
		{
			centre = Add( centre, p );
			nPoints++;
		}
	}
	centre = Scale( centre, nPoints ? 1.0 / static_cast<double>( nPoints ) : 0.0 );
	Solid_t solid;
	for ( const std::vector<Point_t> &polygon : polygons )
	{
		if ( polygon.size() < 3 )
		{
			continue;
		}
		// Three corners that aren't in a line.
		std::array<Point_t, 3> points{ polygon[ 0 ], polygon[ 1 ], polygon[ 2 ] };
		Point_t normal = Cross( Subtract( points[ 0 ], points[ 1 ] ), Subtract( points[ 2 ], points[ 1 ] ) );
		for ( std::size_t k = 3; k < polygon.size() && Length( normal ) < 1e-6; k++ )
		{
			points[ 2 ] = polygon[ k ];
			normal = Cross( Subtract( points[ 0 ], points[ 1 ] ), Subtract( points[ 2 ], points[ 1 ] ) );
		}
		if ( Length( normal ) < 1e-6 )
		{
			continue;
		}
		if ( Dot( normal, Subtract( points[ 1 ], centre ) ) < 0.0 )
		{
			std::swap( points[ 0 ], points[ 2 ] );
			normal = Scale( normal, -1.0 );
		}
		Side_t side;
		side.m_Plane = points;
		side.m_bPlaneRead = true;
		side.m_szMaterial = szMaterial;
		side.m_nMaterial = NEW_MATERIAL;
		const Point_t n = Normalized( normal );
		std::size_t nMajor = 0;
		for ( std::size_t a = 1; a < 3; a++ )
		{
			nMajor = std::abs( n[ a ] ) > std::abs( n[ nMajor ] ) ? a : nMajor;
		}
		const Point_t u = nMajor == 0 ? Point_t{ 0, 1, 0 } : Point_t{ 1, 0, 0 };
		const Point_t v = nMajor == 2 ? Point_t{ 0, -1, 0 } : Point_t{ 0, 0, -1 };
		side.m_UAxis = { u, 0.0, faces.m_flTextureScale };
		side.m_VAxis = { v, 0.0, faces.m_flTextureScale };
		side.m_nLightmapScale = faces.m_nLightmapScale;
		solid.m_Sides.push_back( std::move( side ) );
	}
	solid.m_Editor.m_Color = faces.m_Color;
	solid.m_Editor.m_bHasColor = true;
	return solid;
}

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A primitive's faces in the view's frame (x right, y up, z at the viewer).
//-----------------------------------------------------------------------------
std::vector<std::vector<Point_t>> PrimitivePolygons( Primitive_t nKind, const Box_t &box, int nSides )
{
	const Point_t &n = box.m_Mins;
	const Point_t &x = box.m_Maxs;
	const Point_t centre = box.GetCenter();
	const double flRx = ( x[ 0 ] - n[ 0 ] ) / 2.0;
	const double flRy = ( x[ 1 ] - n[ 1 ] ) / 2.0;
	const double flRz = ( x[ 2 ] - n[ 2 ] ) / 2.0;
	nSides = std::clamp( nSides, 3, 64 );
	auto ring = [ & ]( double z, double flScale = 1.0 ) {
		std::vector<Point_t> points;
		for ( int i = 0; i < nSides; i++ )
		{
			const double flAngle = std::numbers::pi / 2.0 - 2.0 * std::numbers::pi * i / nSides;
			points.push_back( { centre[ 0 ] + flRx * flScale * std::cos( flAngle ), centre[ 1 ] + flRy * flScale * std::sin( flAngle ), z } );
		}
		return points;
	};
	std::vector<std::vector<Point_t>> polygons;
	switch ( nKind )
	{
		case Primitive_t::PRIMITIVE_BLOCK:
			polygons.push_back( { { n[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], n[ 2 ] }, { n[ 0 ], x[ 1 ], n[ 2 ] } } );
			polygons.push_back( { { n[ 0 ], n[ 1 ], x[ 2 ] }, { x[ 0 ], n[ 1 ], x[ 2 ] }, { x[ 0 ], x[ 1 ], x[ 2 ] }, { n[ 0 ], x[ 1 ], x[ 2 ] } } );
			polygons.push_back( { { n[ 0 ], n[ 1 ], n[ 2 ] }, { n[ 0 ], x[ 1 ], n[ 2 ] }, { n[ 0 ], x[ 1 ], x[ 2 ] }, { n[ 0 ], n[ 1 ], x[ 2 ] } } );
			polygons.push_back( { { x[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], x[ 2 ] }, { x[ 0 ], n[ 1 ], x[ 2 ] } } );
			polygons.push_back( { { n[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], n[ 1 ], x[ 2 ] }, { n[ 0 ], n[ 1 ], x[ 2 ] } } );
			polygons.push_back( { { n[ 0 ], x[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], x[ 2 ] }, { n[ 0 ], x[ 1 ], x[ 2 ] } } );
			break;
		case Primitive_t::PRIMITIVE_WEDGE:
		{
			// A triangle in the view, its right angle at the bottom right, through the depth.
			const std::array<std::array<double, 2>, 3> corners{ { { x[ 0 ], x[ 1 ] }, { x[ 0 ], n[ 1 ] }, { n[ 0 ], n[ 1 ] } } };
			for ( const double z : { n[ 2 ], x[ 2 ] } )
			{
				polygons.push_back( { { corners[ 0 ][ 0 ], corners[ 0 ][ 1 ], z }, { corners[ 1 ][ 0 ], corners[ 1 ][ 1 ], z }, { corners[ 2 ][ 0 ], corners[ 2 ][ 1 ], z } } );
			}
			for ( std::size_t i = 0; i < corners.size(); i++ )
			{
				const auto &a = corners[ i ];
				const auto &b = corners[ ( i + 1 ) % corners.size() ];
				polygons.push_back( { { a[ 0 ], a[ 1 ], n[ 2 ] }, { b[ 0 ], b[ 1 ], n[ 2 ] }, { b[ 0 ], b[ 1 ], x[ 2 ] }, { a[ 0 ], a[ 1 ], x[ 2 ] } } );
			}
			break;
		}
		case Primitive_t::PRIMITIVE_CYLINDER:
		{
			const std::vector<Point_t> bottom = ring( n[ 2 ] );
			const std::vector<Point_t> top = ring( x[ 2 ] );
			polygons.push_back( bottom );
			polygons.push_back( top );
			for ( int i = 0; i < nSides; i++ )
			{
				const std::size_t k = static_cast<std::size_t>( ( i + 1 ) % nSides );
				polygons.push_back( { bottom[ static_cast<std::size_t>( i ) ], bottom[ k ], top[ k ], top[ static_cast<std::size_t>( i ) ] } );
			}
			break;
		}
		case Primitive_t::PRIMITIVE_SPIKE:
		{
			const std::vector<Point_t> bottom = ring( n[ 2 ] );
			const Point_t apex{ centre[ 0 ], centre[ 1 ], x[ 2 ] };
			polygons.push_back( bottom );
			for ( int i = 0; i < nSides; i++ )
			{
				const std::size_t k = static_cast<std::size_t>( ( i + 1 ) % nSides );
				polygons.push_back( { bottom[ static_cast<std::size_t>( i ) ], bottom[ k ], apex } );
			}
			break;
		}
		case Primitive_t::PRIMITIVE_SPHERE:
		{
			// Bands of quads between rings, triangles to the poles; a quad between two rings at
			// the same two slices is flat. As many bands as slices, as Hammer++ makes it.
			const int nBands = nSides;
			std::vector<std::vector<Point_t>> rings;
			for ( int b = 1; b < nBands; b++ )
			{
				const double flLatitude = std::numbers::pi * b / nBands;
				rings.push_back( ring( centre[ 2 ] + flRz * std::cos( flLatitude ), std::sin( flLatitude ) ) );
			}
			const Point_t north{ centre[ 0 ], centre[ 1 ], x[ 2 ] };
			const Point_t south{ centre[ 0 ], centre[ 1 ], n[ 2 ] };
			for ( int i = 0; i < nSides; i++ )
			{
				const auto a = static_cast<std::size_t>( i );
				const auto k = static_cast<std::size_t>( ( i + 1 ) % nSides );
				polygons.push_back( { north, rings.front()[ a ], rings.front()[ k ] } );
				for ( std::size_t r = 0; r + 1 < rings.size(); r++ )
				{
					polygons.push_back( { rings[ r ][ a ], rings[ r ][ k ], rings[ r + 1 ][ k ], rings[ r + 1 ][ a ] } );
				}
				polygons.push_back( { rings.back()[ a ], rings.back()[ k ], south } );
			}
			break;
		}
		case Primitive_t::PRIMITIVE_TORUS: break; // pieces of its own: TorusPolygons
	}
	return polygons;
}

//-----------------------------------------------------------------------------
// Purpose: A torus's pieces in the view's frame (x right, y up, z at the viewer): one a step
//          round the ring, each the tube's polygon at the step's two ends joined up. Worked
//          out round a circle and then stretched to the box, which keeps every face flat and
//          every piece convex. The ring's corners start at the top going clockwise, as a
//          cylinder's; the tube's polygon is turned half a side, so it has a flat top, bottom,
//          inside and outside whenever its sides are a multiple of four.
//-----------------------------------------------------------------------------
std::vector<std::vector<std::vector<Point_t>>> TorusPolygons( const Box_t &box, int nSides )
{
	nSides = std::clamp( nSides, 3, 64 );
	const Point_t centre = box.GetCenter();
	const double flRx = ( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] ) / 2.0;
	const double flRy = ( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) / 2.0;
	const double flRz = ( box.m_Maxs[ 2 ] - box.m_Mins[ 2 ] ) / 2.0;
	// The tube's half width across the ring, as a part of the ring's radius: round where the
	// ring is narrowest, but leaving a hole a fifth of the ring across at least.
	const double flTube = std::clamp( flRz / std::max( std::min( flRx, flRy ), 1e-6 ), 0.05, 0.4 );
	// The tube's polygon, stretched to fill [-1, 1] each way (an odd one reaches further one
	// way than the other before it is).
	std::vector<std::array<double, 2>> tube;
	std::array<double, 2> low{ 1.0, 1.0 }, high{ -1.0, -1.0 };
	for ( int j = 0; j < nSides; j++ )
	{
		const double flAngle = std::numbers::pi / nSides + 2.0 * std::numbers::pi * j / nSides;
		tube.push_back( { std::cos( flAngle ), std::sin( flAngle ) } );
		for ( std::size_t a = 0; a < 2; a++ )
		{
			low[ a ] = std::min( low[ a ], tube.back()[ a ] );
			high[ a ] = std::max( high[ a ], tube.back()[ a ] );
		}
	}
	for ( auto &p : tube )
	{
		for ( std::size_t a = 0; a < 2; a++ )
		{
			p[ a ] = 2.0 * ( p[ a ] - low[ a ] ) / ( high[ a ] - low[ a ] ) - 1.0;
		}
	}
	// The tube's polygon where the ring is at an angle: its outermost corners on the box's ellipse.
	auto section = [ & ]( int i ) {
		const double flAngle = std::numbers::pi / 2.0 - 2.0 * std::numbers::pi * i / nSides;
		std::vector<Point_t> points;
		for ( const auto &p : tube )
		{
			const double flRadius = 1.0 - flTube + flTube * p[ 0 ];
			points.push_back( { centre[ 0 ] + flRx * flRadius * std::cos( flAngle ), centre[ 1 ] + flRy * flRadius * std::sin( flAngle ), centre[ 2 ] + flRz * p[ 1 ] } );
		}
		return points;
	};
	std::vector<std::vector<std::vector<Point_t>>> pieces;
	for ( int i = 0; i < nSides; i++ )
	{
		const std::vector<Point_t> from = section( i );
		const std::vector<Point_t> to = section( i + 1 );
		std::vector<std::vector<Point_t>> polygons{ from, to };
		for ( std::size_t j = 0; j < from.size(); j++ )
		{
			const std::size_t k = ( j + 1 ) % from.size();
			polygons.push_back( { from[ j ], from[ k ], to[ k ], to[ j ] } );
		}
		pieces.push_back( std::move( polygons ) );
	}
	return pieces;
}

//-----------------------------------------------------------------------------
// Purpose: The view's frame for a box drawn in it: the box in the frame, and the turn from the
//          frame back to the world's axes.
//-----------------------------------------------------------------------------
struct ViewFrame_t
{
	std::size_t m_nRight = 0;
	std::size_t m_nUp = 1;
	std::size_t m_nDepth = 2;
	double m_flDepthSign = 1.0;

	explicit ViewFrame_t( const PrimitiveView_t &view )
	{
		m_nRight = static_cast<std::size_t>( std::clamp( view.m_nRight, 0, 2 ) );
		m_nUp = static_cast<std::size_t>( std::clamp( view.m_nUp, 0, 2 ) );
		if ( m_nUp == m_nRight )
		{
			m_nUp = ( m_nRight + 1 ) % 3;
		}
		m_nDepth = 3 - m_nRight - m_nUp;
		// Right x up is the depth axis or its opposite: the frame turns, it never mirrors.
		m_flDepthSign = ( m_nRight + 1 ) % 3 == m_nUp ? 1.0 : -1.0;
	}

	[[nodiscard]] Box_t Local( const Box_t &box ) const
	{
		Box_t local;
		local.m_Mins = { box.m_Mins[ m_nRight ], box.m_Mins[ m_nUp ], m_flDepthSign > 0.0 ? box.m_Mins[ m_nDepth ] : -box.m_Maxs[ m_nDepth ] };
		local.m_Maxs = { box.m_Maxs[ m_nRight ], box.m_Maxs[ m_nUp ], m_flDepthSign > 0.0 ? box.m_Maxs[ m_nDepth ] : -box.m_Mins[ m_nDepth ] };
		return local;
	}

	void ToWorld( std::vector<std::vector<Point_t>> &polygons ) const
	{
		for ( std::vector<Point_t> &polygon : polygons )
		{
			for ( Point_t &p : polygon )
			{
				Point_t world{};
				world[ m_nRight ] = p[ 0 ];
				world[ m_nUp ] = p[ 1 ];
				world[ m_nDepth ] = m_flDepthSign * p[ 2 ];
				p = world;
			}
		}
	}
};

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The shapes as Hammer++ makes them in the dragged box, worked out in the view's own
//          frame (x right, y up, z at the viewer) and turned into the world's. The round ones
//          start a corner at the top of the view, going round clockwise as the viewer sees it.
//-----------------------------------------------------------------------------
Solid_t MakePrimitive( const CMap &map, Primitive_t nKind, const Box_t &box, const FaceDefaults_t &faces, int nSides, const PrimitiveView_t &view )
{
	if ( nKind == Primitive_t::PRIMITIVE_BLOCK )
	{
		return MakeBlock( map, box, faces );
	}
	if ( nKind == Primitive_t::PRIMITIVE_TORUS )
	{
		return MakePrimitiveSolids( map, nKind, box, faces, nSides, view ).front();
	}
	const ViewFrame_t frame( view );
	std::vector<std::vector<Point_t>> polygons = PrimitivePolygons( nKind, frame.Local( box ), nSides );
	frame.ToWorld( polygons );
	return SolidFromFaces( map, polygons, faces );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<Solid_t> MakePrimitiveSolids( const CMap &map, Primitive_t nKind, const Box_t &box, const FaceDefaults_t &faces, int nSides, const PrimitiveView_t &view )
{
	if ( nKind != Primitive_t::PRIMITIVE_TORUS )
	{
		return { MakePrimitive( map, nKind, box, faces, nSides, view ) };
	}
	const ViewFrame_t frame( view );
	std::vector<Solid_t> solids;
	for ( std::vector<std::vector<Point_t>> &polygons : TorusPolygons( frame.Local( box ), nSides ) )
	{
		frame.ToWorld( polygons );
		solids.push_back( SolidFromFaces( map, polygons, faces ) );
	}
	return solids;
}

namespace
{

//-----------------------------------------------------------------------------
// Purpose: Hammer++ gives each new entity a place in its logical view, "[0 N]", N 500 past the
//          last; in a map that has some already, past the highest of them (as Verd's maps
//          show), else from 0.
//-----------------------------------------------------------------------------
std::string NextLogicalPos( const CMap &map )
{
	std::optional<long long> highest;
	const auto take = [ &highest ]( std::string_view szValue ) {
		// "[x y]": the second number.
		const std::size_t nSpace = szValue.find( ' ' );
		if ( nSpace == std::string_view::npos )
			return;
		std::string_view szY = szValue.substr( nSpace + 1 );
		if ( const std::size_t nEnd = szY.find( ']' ); nEnd != std::string_view::npos )
			szY = szY.substr( 0, nEnd );
		if ( const std::optional<long long> n = ParseNumber<long long>( szY ) )
			highest = std::max( highest.value_or( *n ), *n );
	};
	static constexpr std::string_view KEY = "\"logicalpos\"";
	const std::string_view szText = map.GetText();
	for ( std::size_t nAt = szText.find( KEY ); nAt != std::string_view::npos; nAt = szText.find( KEY, nAt + KEY.size() ) )
	{
		const std::size_t nOpen = szText.find( '"', nAt + KEY.size() );
		const std::size_t nClose = nOpen == std::string_view::npos ? nOpen : szText.find( '"', nOpen + 1 );
		if ( nClose == std::string_view::npos )
			break;
		take( szText.substr( nOpen + 1, nClose - nOpen - 1 ) );
	}
	for ( const Entity_t &entity : map.m_Entities )
	{
		if ( !entity.m_Editor.m_szLogicalPos.empty() )
			take( entity.m_Editor.m_szLogicalPos );
	}
	return "[0 " + std::to_string( highest ? *highest + 500 : 0 ) + "]";
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Hammer writes a new entity's keys sorted by name, whatever order the FGD gives them
//          in, with the origin after them all (as the maps it saved show). Keys whose default
//          is empty or 0 are left out, the flags too when none is ticked (Verd: Hammer++ skips
//          a light's "_constant_attn" and "style").
//-----------------------------------------------------------------------------
Entity_t MakePointEntity( const CMap &map, const CFgd *pFgd, std::string_view szClass, const Point_t &origin )
{
	Entity_t entity;
	entity.m_Editor.m_Color = ENTITY_COLOR;
	entity.m_Editor.m_bHasColor = true;
	const FgdClass_t *pClass = pFgd ? pFgd->Find( szClass ) : nullptr;
	entity.m_Keys.push_back( { "classname", map.Store( std::string{ pClass ? std::string_view{ pClass->m_szName } : szClass } ), {} } );
	if ( pClass )
	{
		// By lower-case name: a class that gives a base's key again gives its own default.
		std::map<std::string, std::pair<std::string_view, std::string>> defaults;
		for ( const FgdKey_t &key : pClass->m_Keys )
		{
			std::string szValue = key.m_szDefault;
			if ( key.m_szType == "flags" )
			{
				long long nFlags = 0;
				for ( const FgdChoice_t &choice : key.m_Choices )
				{
					nFlags += choice.m_bDefault ? ParseNumber<long long>( choice.m_szValue ).value_or( 0 ) : 0;
				}
				szValue = std::to_string( nFlags );
			}
			std::string szLower = key.m_szName;
			std::ranges::transform( szLower, szLower.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
			if ( szValue.empty() || szValue == "0" || szLower == "classname" || szLower == "origin" )
			{
				continue;
			}
			defaults[ std::move( szLower ) ] = { key.m_szName, std::move( szValue ) };
		}
		for ( auto &[ szLower, value ] : defaults )
		{
			entity.m_Keys.push_back( { map.Store( std::string{ value.first } ), map.Store( std::move( value.second ) ), {} } );
		}
		if ( const FgdHelper_t *pColor = pClass->FindHelper( "color" ); pColor && !pColor->m_Arguments.empty() )
		{
			entity.m_Editor.m_Color = ParseColor( pColor->m_Arguments[ 0 ] ).value_or( ENTITY_COLOR );
		}
	}
	entity.m_Keys.push_back( { "origin", map.Store( FormatPoint( origin ) ), {} } );
	entity.m_Editor.m_szLogicalPos = map.Store( NextLogicalPos( map ) );
	return entity;
}

//-----------------------------------------------------------------------------
// Purpose: Decals are ordinary point entities; their origin picks the surface at compile time.
//-----------------------------------------------------------------------------
Entity_t MakeDecal( const CMap &map, Point_t origin, std::string_view szMaterial )
{
	Entity_t entity = MakePointEntity( map, nullptr, "infodecal", origin );
	SetKeyValue( map, entity, "texture", szMaterial );
	return entity;
}

//-----------------------------------------------------------------------------
// Purpose: Place a projection with readable wall/floor orientation and explicit face IDs.
//-----------------------------------------------------------------------------
Entity_t MakeOverlay( const CMap &map, Point_t origin, Point_t normal, int nSide, std::string_view szMaterial, std::array<double, 2> halfSize, bool bTransition )
{
	Entity_t entity = MakePointEntity( map, nullptr, bTransition ? "info_overlay_transition" : "info_overlay", origin );
	normal = Normalized( normal );
	const bool bFloor = std::abs( normal[ 2 ] ) > 0.999;
	const Point_t u = bFloor ? Point_t{ 1, 0, 0 } : Normalized( Cross( normal, { 0, 0, 1 } ) );
	const Point_t v = Normalized( Cross( normal, u ) );
	SetKeyValue( map, entity, "angles", "0 0 0" );
	SetKeyValue( map, entity, "BasisOrigin", FormatPoint( origin ) );
	SetKeyValue( map, entity, "BasisNormal", FormatPoint( normal ) );
	SetKeyValue( map, entity, "BasisU", FormatPoint( u ) );
	SetKeyValue( map, entity, "BasisV", FormatPoint( v ) );
	SetKeyValue( map, entity, "material", szMaterial );
	SetKeyValue( map, entity, "sides", std::to_string( nSide ) );
	SetKeyValue( map, entity, "StartU", bFloor ? "0" : "1" );
	SetKeyValue( map, entity, "EndU", bFloor ? "1" : "0" );
	SetKeyValue( map, entity, "StartV", bFloor ? "1" : "0" );
	SetKeyValue( map, entity, "EndV", bFloor ? "0" : "1" );
	SetKeyValue( map, entity, "fademindist", "-1" );
	const std::array<Point_t, 4> corners{ Point_t{ -halfSize[ 0 ], -halfSize[ 1 ], 0 }, { -halfSize[ 0 ], halfSize[ 1 ], 0 }, { halfSize[ 0 ], halfSize[ 1 ], 0 }, { halfSize[ 0 ], -halfSize[ 1 ], 0 } };
	for ( int n = 0; n < 4; ++n )
		SetKeyValue( map, entity, "uv" + std::to_string( n ), FormatPoint( corners[ n ] ) );
	if ( bTransition )
	{
		SetKeyValue( map, entity, "sides2", "" );
		for ( const auto szKey : { "LengthTexcoordStart", "WidthTexcoordStart" } )
			SetKeyValue( map, entity, szKey, "0" );
		for ( const auto szKey : { "LengthTexcoordEnd", "WidthTexcoordEnd" } )
			SetKeyValue( map, entity, szKey, "1" );
		SetKeyValue( map, entity, "Width1", std::to_string( halfSize[ 1 ] ) );
		SetKeyValue( map, entity, "Width2", std::to_string( halfSize[ 1 ] ) );
	}
	return entity;
}

} // namespace vt::map
