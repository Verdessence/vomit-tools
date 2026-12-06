//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Map radars (Radar.h).
//
//===========================================================================//
#include "map/Radar.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

#include "map/Brushes.h"
#include "map/Displacement.h"
#include "map/Scene.h"

namespace vt::map
{

namespace
{

// A face facing up at least this much is a floor (ramps and slopes too; walls are left out).
constexpr double FLOOR_NORMAL = 0.05;

//-----------------------------------------------------------------------------
// Purpose: Tool textures (nodraw, the skybox, clips, triggers...) draw nothing in the game.
//-----------------------------------------------------------------------------
bool IsToolSide( const CScene &scene, const Side_t &side )
{
	const std::vector<std::string> &materials = scene.m_Map.m_Materials;
	return side.m_nMaterial < materials.size() && materials[ side.m_nMaterial ].starts_with( "tools/" );
}

//-----------------------------------------------------------------------------
// Purpose: A solid that is drawn: shown, not deleted, with a face that isn't a tool texture or
//          a displacement (or any, with tool textures drawn).
//-----------------------------------------------------------------------------
bool IsDrawnSolid( const CScene &scene, std::size_t nSolid, const std::function<bool( std::uint32_t )> &pfnShown, bool bToolTextures = false )
{
	const Solid_t &solid = scene.m_Map.m_Solids[ nSolid ];
	if ( solid.m_bDeleted || nSolid >= scene.m_Solids.size() || ( pfnShown && !pfnShown( scene.SolidObject( nSolid ) ) ) )
		return false;
	return bToolTextures || std::ranges::any_of( solid.m_Sides, [ & ]( const Side_t &side ) { return side.m_pDisp || !IsToolSide( scene, side ); } );
}

// Pixels as the radar's: x right, y down, a pixel's centre at its index plus a half.
struct Grid_t
{
	const RadarPlace_t &m_Place;
	int m_nSize;

	[[nodiscard]] double X( const Point_t &p ) const { return ( p[ 0 ] - m_Place.m_flPosX ) / m_Place.m_flScale; }
	[[nodiscard]] double Y( const Point_t &p ) const { return ( m_Place.m_flPosY - p[ 1 ] ) / m_Place.m_flScale; }

	// Calls fnPixel( index, a, b, c ) for each pixel centre inside the triangle, with its
	// weights for each corner.
	template <typename Fn>
	void Triangle( const Point_t &a, const Point_t &b, const Point_t &c, Fn &&fnPixel ) const
	{
		const double ax = X( a ), ay = Y( a ), bx = X( b ), by = Y( b ), cx = X( c ), cy = Y( c );
		const double flArea = ( bx - ax ) * ( cy - ay ) - ( cx - ax ) * ( by - ay );
		if ( std::abs( flArea ) < 1e-9 )
			return;
		const int x0 = std::max( 0, static_cast<int>( std::floor( std::min( { ax, bx, cx } ) - 0.5 ) ) );
		const int x1 = std::min( m_nSize - 1, static_cast<int>( std::ceil( std::max( { ax, bx, cx } ) - 0.5 ) ) );
		const int y0 = std::max( 0, static_cast<int>( std::floor( std::min( { ay, by, cy } ) - 0.5 ) ) );
		const int y1 = std::min( m_nSize - 1, static_cast<int>( std::ceil( std::max( { ay, by, cy } ) - 0.5 ) ) );
		for ( int y = y0; y <= y1; y++ )
		{
			const double py = y + 0.5;
			for ( int x = x0; x <= x1; x++ )
			{
				const double px = x + 0.5;
				const double wa = ( ( bx - px ) * ( cy - py ) - ( cx - px ) * ( by - py ) ) / flArea;
				const double wb = ( ( cx - px ) * ( ay - py ) - ( ax - px ) * ( cy - py ) ) / flArea;
				const double wc = 1.0 - wa - wb;
				// A little slack, so two triangles sharing an edge leave no pixel out between them.
				if ( wa < -1e-9 || wb < -1e-9 || wc < -1e-9 )
					continue;
				fnPixel( static_cast<std::size_t>( y ) * static_cast<std::size_t>( m_nSize ) + static_cast<std::size_t>( x ), wa, wb, wc );
			}
		}
	}
};

//-----------------------------------------------------------------------------
// Purpose: The convex polygon a convex solid makes where the plane z = flZ crosses it, in the
//          order round it (a hull of where its faces' edges cross the plane).
//-----------------------------------------------------------------------------
std::vector<Point_t> CrossSection( const SolidGeometry_t &solid, double flZ )
{
	std::vector<Point_t> points;
	for ( const FaceGeometry_t &face : solid.m_Faces )
	{
		for ( std::size_t i = 0; i < face.m_Points.size(); i++ )
		{
			const Point_t &a = face.m_Points[ i ];
			const Point_t &b = face.m_Points[ ( i + 1 ) % face.m_Points.size() ];
			if ( ( a[ 2 ] < flZ ) == ( b[ 2 ] < flZ ) )
				continue;
			const double t = ( flZ - a[ 2 ] ) / ( b[ 2 ] - a[ 2 ] );
			points.push_back( { a[ 0 ] + ( b[ 0 ] - a[ 0 ] ) * t, a[ 1 ] + ( b[ 1 ] - a[ 1 ] ) * t, flZ } );
		}
	}
	if ( points.size() < 3 )
		return {};
	// Andrew's monotone chain on x and y.
	std::ranges::sort( points, []( const Point_t &a, const Point_t &b ) { return a[ 0 ] < b[ 0 ] || ( a[ 0 ] == b[ 0 ] && a[ 1 ] < b[ 1 ] ); } );
	const auto cross = []( const Point_t &o, const Point_t &a, const Point_t &b ) { return ( a[ 0 ] - o[ 0 ] ) * ( b[ 1 ] - o[ 1 ] ) - ( a[ 1 ] - o[ 1 ] ) * ( b[ 0 ] - o[ 0 ] ); };
	std::vector<Point_t> hull( 2 * points.size() );
	std::size_t k = 0;
	for ( const Point_t &p : points )
	{
		while ( k >= 2 && cross( hull[ k - 2 ], hull[ k - 1 ], p ) <= 1e-9 )
			k--;
		hull[ k++ ] = p;
	}
	for ( std::size_t i = points.size() - 1, nLower = k + 1; i-- > 0; )
	{
		while ( k >= nLower && cross( hull[ k - 2 ], hull[ k - 1 ], points[ i ] ) <= 1e-9 )
			k--;
		hull[ k++ ] = points[ i ];
	}
	hull.resize( k > 0 ? k - 1 : 0 );
	return hull;
}

//-----------------------------------------------------------------------------
// Purpose: A colour between two, t from 0 to 1.
//-----------------------------------------------------------------------------
void Mix( std::uint8_t *pPixel, const std::array<std::uint8_t, 3> &a, const std::array<std::uint8_t, 3> &b, double t )
{
	for ( std::size_t i = 0; i < 3; i++ )
		pPixel[ i ] = static_cast<std::uint8_t>( std::lround( a[ i ] + ( b[ i ] - a[ i ] ) * std::clamp( t, 0.0, 1.0 ) ) );
	pPixel[ 3 ] = 255;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
RadarPlace_t PlaceRadar( const Box_t &area, int nSize, double flMargin )
{
	RadarPlace_t place;
	if ( area.IsEmpty() || nSize <= 0 )
		return place;
	const double flSide = std::max( { area.m_Maxs[ 0 ] - area.m_Mins[ 0 ], area.m_Maxs[ 1 ] - area.m_Mins[ 1 ], 1.0 } ) + 2.0 * std::max( 0.0, flMargin );
	place.m_flScale = flSide / nSize;
	const Point_t centre = area.GetCenter();
	place.m_flPosX = centre[ 0 ] - flSide / 2.0;
	place.m_flPosY = centre[ 1 ] + flSide / 2.0;
	return place;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Box_t RadarArea( const CScene &scene, const std::function<bool( std::uint32_t )> &pfnShown )
{
	Box_t area;
	const std::vector<std::uint32_t> *pSky = scene.m_Skybox3D ? &scene.m_Skybox3D->m_Objects : nullptr;
	for ( std::size_t nSolid = 0; nSolid < scene.m_Map.m_Solids.size(); nSolid++ )
	{
		if ( !IsDrawnSolid( scene, nSolid, pfnShown ) || ( pSky && std::ranges::binary_search( *pSky, scene.SolidObject( nSolid ) ) ) )
			continue;
		area.Add( scene.m_Solids[ nSolid ].m_Bounds );
	}
	return area;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
RadarHeights_t RadarHeights( const CScene &scene, const RadarPlace_t &place, int nSize, double flLow, double flHigh, const std::function<bool( std::uint32_t )> &pfnShown, bool bToolTextures )
{
	RadarHeights_t heights;
	heights.m_nSize = std::max( 0, nSize );
	const std::size_t nPixels = static_cast<std::size_t>( heights.m_nSize ) * static_cast<std::size_t>( heights.m_nSize );
	heights.m_Heights.assign( nPixels, std::numeric_limits<float>::quiet_NaN() );
	heights.m_Walls.assign( nPixels, 0 );
	if ( nPixels == 0 || place.m_flScale <= 0.0 )
		return heights;
	const Grid_t grid{ place, heights.m_nSize };
	// A floor exactly at a value counts (a floor at the cut's bottom, a roof at its top).
	constexpr double SLACK = 1e-3;
	const auto floor = [ & ]( const Point_t &a, const Point_t &b, const Point_t &c ) {
		const Point_t normal = Cross( Subtract( b, a ), Subtract( c, a ) );
		const double flLength = Length( normal );
		// Either winding: the faces' own normals already chose which face up.
		if ( flLength <= 0.0 || std::abs( normal[ 2 ] ) / flLength < FLOOR_NORMAL )
			return;
		grid.Triangle( a, b, c, [ & ]( std::size_t n, double wa, double wb, double wc ) {
			const double z = a[ 2 ] * wa + b[ 2 ] * wb + c[ 2 ] * wc;
			if ( z < flLow - SLACK || z > flHigh + SLACK )
				return;
			float &flAt = heights.m_Heights[ n ];
			if ( std::isnan( flAt ) || z > flAt )
				flAt = static_cast<float>( z );
		} );
	};
	for ( std::size_t nSolid = 0; nSolid < scene.m_Map.m_Solids.size(); nSolid++ )
	{
		if ( !IsDrawnSolid( scene, nSolid, pfnShown, bToolTextures ) )
			continue;
		const Solid_t &solid = scene.m_Map.m_Solids[ nSolid ];
		const SolidGeometry_t &geometry = scene.m_Solids[ nSolid ];
		if ( geometry.m_Bounds.IsEmpty() || geometry.m_Bounds.m_Maxs[ 2 ] < flLow - SLACK )
			continue;
		bool bDisplacement = false;
		for ( const FaceGeometry_t &face : geometry.m_Faces )
		{
			if ( face.m_nSide >= solid.m_Sides.size() || face.m_Points.size() < 3 )
				continue;
			const Side_t &side = solid.m_Sides[ face.m_nSide ];
			if ( side.m_pDisp )
			{
				bDisplacement = true;
				// One on a face looking down is a ceiling; a cliff's, on a wall, has its slopes.
				if ( face.m_Plane.m_Normal[ 2 ] <= -FLOOR_NORMAL )
					continue;
				if ( const std::optional<DispMesh_t> mesh = BuildDisplacement( *side.m_pDisp, face ) )
					for ( std::size_t i = 0; i + 2 < mesh->m_Indices.size(); i += 3 )
						floor( mesh->m_Points[ mesh->m_Indices[ i ] ], mesh->m_Points[ mesh->m_Indices[ i + 1 ] ], mesh->m_Points[ mesh->m_Indices[ i + 2 ] ] );
				continue;
			}
			if ( face.m_Plane.m_Normal[ 2 ] < FLOOR_NORMAL || ( !bToolTextures && IsToolSide( scene, side ) ) )
				continue;
			for ( std::size_t k = 1; k + 1 < face.m_Points.size(); k++ )
				floor( face.m_Points[ 0 ], face.m_Points[ k ], face.m_Points[ k + 1 ] );
		}
		// Cut at the top height: its inside there is a wall (a displacement's brush isn't its shape).
		if ( !bDisplacement && geometry.m_Bounds.m_Mins[ 2 ] < flHigh - SLACK && geometry.m_Bounds.m_Maxs[ 2 ] > flHigh + SLACK )
		{
			const std::vector<Point_t> section = CrossSection( geometry, flHigh );
			for ( std::size_t k = 1; k + 1 < section.size(); k++ )
				grid.Triangle( section[ 0 ], section[ k ], section[ k + 1 ], [ & ]( std::size_t n, double, double, double ) { heights.m_Walls[ n ] = 1; } );
		}
	}
	bool bAny = false;
	for ( std::size_t n = 0; n < nPixels; n++ )
	{
		const float flAt = heights.m_Heights[ n ];
		if ( std::isnan( flAt ) || heights.m_Walls[ n ] )
			continue;
		heights.m_flLowest = bAny ? std::min( heights.m_flLowest, flAt ) : flAt;
		heights.m_flHighest = bAny ? std::max( heights.m_flHighest, flAt ) : flAt;
		bAny = true;
	}
	return heights;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
texture::CImage DrawRadarLayout( const RadarHeights_t &heights, const RadarLook_t &look )
{
	texture::CImage image( heights.m_nSize, heights.m_nSize );
	const double flRange = heights.m_flHighest - heights.m_flLowest;
	for ( int y = 0; y < heights.m_nSize; y++ )
	{
		for ( int x = 0; x < heights.m_nSize; x++ )
		{
			const std::size_t n = static_cast<std::size_t>( y ) * static_cast<std::size_t>( heights.m_nSize ) + static_cast<std::size_t>( x );
			std::uint8_t *pPixel = image.Pixel( x, y );
			if ( !heights.m_Walls[ n ] && !std::isnan( heights.m_Heights[ n ] ) )
				Mix( pPixel, look.m_Low, look.m_High, flRange > 0.0 ? ( heights.m_Heights[ n ] - heights.m_flLowest ) / flRange : 0.5 );
		}
	}
	DrawRadarOutlines( image, heights, look );
	return image;
}

//-----------------------------------------------------------------------------
// Purpose: Walls in their colour; then a floor's pixel takes the outline beside nothing, beside
//          a wall, or above a floor lower by more than a step: the edge is drawn on the higher
//          side, so a ledge or a crate keeps its shape.
//-----------------------------------------------------------------------------
void DrawRadarOutlines( texture::CImage &image, const RadarHeights_t &heights, const RadarLook_t &look )
{
	const int nSize = heights.m_nSize;
	if ( image.m_nWidth != nSize || image.m_nHeight != nSize )
		return;
	const auto at = [ nSize ]( int x, int y ) { return static_cast<std::size_t>( y ) * static_cast<std::size_t>( nSize ) + static_cast<std::size_t>( x ); };
	for ( int y = 0; y < nSize; y++ )
		for ( int x = 0; x < nSize; x++ )
			if ( heights.m_Walls[ at( x, y ) ] )
				Mix( image.Pixel( x, y ), look.m_Wall, look.m_Wall, 0.0 );
	if ( !look.m_bOutlines )
		return;
	for ( int y = 0; y < nSize; y++ )
	{
		for ( int x = 0; x < nSize; x++ )
		{
			const std::size_t n = at( x, y );
			const float flHere = heights.m_Heights[ n ];
			if ( std::isnan( flHere ) || heights.m_Walls[ n ] )
				continue;
			bool bEdge = false;
			for ( const auto &[ dx, dy ] : { std::pair{ 1, 0 }, std::pair{ -1, 0 }, std::pair{ 0, 1 }, std::pair{ 0, -1 } } )
			{
				const int nx = x + dx, ny = y + dy;
				if ( nx < 0 || ny < 0 || nx >= nSize || ny >= nSize )
					continue;
				const std::size_t m = at( nx, ny );
				const float flThere = heights.m_Heights[ m ];
				if ( heights.m_Walls[ m ] || std::isnan( flThere ) || flHere - flThere > look.m_flStep )
				{
					bEdge = true;
					break;
				}
			}
			if ( bEdge )
				Mix( image.Pixel( x, y ), look.m_Outline, look.m_Outline, 0.0 );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string RadarOverviewText( std::string_view szMap, const RadarPlace_t &place )
{
	return std::format( "// Overview of {0}.bsp: the radar's picture and where it lies in the world\n\n"
						"\"{0}\"\n{{\n"
						"\t\"material\"\t\"overviews/{0}\"\t// materials/overviews/{0}.vmt, and {0}_radar.vmt for the radar\n"
						"\t\"pos_x\"\t\t\"{1}\"\t// the picture's top-left corner in the world\n"
						"\t\"pos_y\"\t\t\"{2}\"\n"
						"\t\"scale\"\t\t\"{3}\"\t// units a pixel of a 1024 picture covers\n"
						"\t\"rotate\"\t\"0\"\n"
						"\t\"zoom\"\t\t\"1\"\n}}\n",
		szMap, std::lround( place.m_flPosX ), std::lround( place.m_flPosY ), std::format( "{:.4g}", place.m_flScale ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string RadarMaterialText( std::string_view szTexture )
{
	return std::format( "\"UnlitGeneric\"\n{{\n"
						"\t\"$translucent\" \"1\"\n"
						"\t\"$basetexture\" \"overviews/{}\"\n"
						"\t\"$vertexalpha\" \"1\"\n"
						"\t\"$vertexcolor\" \"1\"\n"
						"\t\"$no_fullbright\" \"1\"\n"
						"\t\"$ignorez\" \"1\"\n}}\n",
		szTexture );
}

} // namespace vt::map
