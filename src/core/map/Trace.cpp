//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Trace.h. The mesh's areas (1024-unit chunks) are tested first, so a ray only
//          looks at the triangles of the areas it passes through.
//
//===========================================================================//
#include "Trace.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <limits>
#include <optional>
#include <unordered_map>

namespace vt::map
{

namespace
{

//-----------------------------------------------------------------------------
// Purpose: Where the ray enters the box, if it does within flMax.
//-----------------------------------------------------------------------------
bool HitsBox( const Box_t &box, Point_t from, Point_t dir, double flMax )
{
	double flNear = 0.0;
	double flFar = flMax;
	for ( std::size_t a = 0; a < 3; a++ )
	{
		if ( std::abs( dir[ a ] ) < 1e-12 )
		{
			if ( from[ a ] < box.m_Mins[ a ] || from[ a ] > box.m_Maxs[ a ] )
			{
				return false;
			}
			continue;
		}
		double t0 = ( box.m_Mins[ a ] - from[ a ] ) / dir[ a ];
		double t1 = ( box.m_Maxs[ a ] - from[ a ] ) / dir[ a ];
		if ( t0 > t1 )
		{
			std::swap( t0, t1 );
		}
		flNear = std::max( flNear, t0 );
		flFar = std::min( flFar, t1 );
		if ( flNear > flFar )
		{
			return false;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The ray's distance to a triangle (Möller and Trumbore's test), both sides counting.
//-----------------------------------------------------------------------------
std::optional<double> HitsTriangle( Point_t a, Point_t b, Point_t c, Point_t from, Point_t dir )
{
	const Point_t e1 = Subtract( b, a );
	const Point_t e2 = Subtract( c, a );
	const Point_t p = Cross( dir, e2 );
	const double flDet = Dot( e1, p );
	if ( std::abs( flDet ) < 1e-12 )
	{
		return std::nullopt;
	}
	const double flInv = 1.0 / flDet;
	const Point_t s = Subtract( from, a );
	const double u = Dot( s, p ) * flInv;
	if ( u < 0.0 || u > 1.0 )
	{
		return std::nullopt;
	}
	const Point_t q = Cross( s, e1 );
	const double v = Dot( dir, q ) * flInv;
	if ( v < 0.0 || u + v > 1.0 )
	{
		return std::nullopt;
	}
	const double t = Dot( e2, q ) * flInv;
	return t > 0.0 ? std::optional<double>{ t } : std::nullopt;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<TraceHit_t> TraceScene( const RasterScene_t &scene, bool bToolTextures, bool bNodraw, Point_t from, Point_t dir, double flMax )
{
	std::unordered_map<std::uint32_t, TraceHit_t> nearest;
	for ( std::uint32_t nMesh = 0; nMesh < scene.m_Meshes.size(); nMesh++ )
	{
		const CMapMesh &mesh = *scene.m_Meshes[ nMesh ];
		std::vector<std::uint8_t> chunkHit( mesh.m_Chunks.size(), 2 ); // 2: not tested yet
		for ( const MeshBatch_t &batch : mesh.m_Batches )
		{
			if ( batch.m_nChunk < mesh.m_Chunks.size() )
			{
				std::uint8_t &nHit = chunkHit[ batch.m_nChunk ];
				if ( nHit == 2 )
				{
					nHit = HitsBox( mesh.m_Chunks[ batch.m_nChunk ].m_Bounds, from, dir, flMax ) ? 1 : 0;
				}
				if ( nHit == 0 )
				{
					continue;
				}
			}
			if ( batch.m_nMaterial < scene.m_Materials.size() && IsToggledOff( scene.m_Materials[ batch.m_nMaterial ], bToolTextures, bNodraw ) )
			{
				continue;
			}
			const bool bBothSides = batch.m_nMaterial < scene.m_Materials.size() && scene.m_Materials[ batch.m_nMaterial ].m_bNoCull;
			for ( std::uint32_t i = batch.m_nFirstIndex; i < batch.m_nFirstIndex + batch.m_nIndexCount; i += 3 )
			{
				const MeshVertex_t &a = mesh.m_Vertices[ mesh.m_Indices[ i ] ];
				if ( a.m_nObject < scene.m_ObjectFlags.size() && !IsDrawn( scene, &mesh, scene.m_ObjectFlags[ a.m_nObject ] ) )
				{
					continue;
				}
				const Point_t pa = ToPoint( a.m_vecPosition );
				const Point_t pb = ToPoint( mesh.m_Vertices[ mesh.m_Indices[ i + 1 ] ].m_vecPosition );
				const Point_t pc = ToPoint( mesh.m_Vertices[ mesh.m_Indices[ i + 2 ] ].m_vecPosition );
				// As drawn: a face seen from behind isn't there (from inside a brush, its own
				// faces), unless its material draws both sides. Wound clockwise seen from outside.
				if ( !bBothSides && Dot( Cross( Subtract( pc, pa ), Subtract( pb, pa ) ), dir ) >= 0.0 )
				{
					continue;
				}
				const auto t = HitsTriangle( pa, pb, pc, from, dir );
				if ( !t || *t > flMax )
				{
					continue;
				}
				auto [ it, bNew ] = nearest.try_emplace( a.m_nObject, TraceHit_t{ a.m_nObject, nMesh, i / 3, *t } );
				if ( !bNew && *t < it->second.m_flDistance )
				{
					it->second = TraceHit_t{ a.m_nObject, nMesh, i / 3, *t };
				}
			}
		}
	}
	std::vector<TraceHit_t> hits;
	hits.reserve( nearest.size() );
	for ( const auto &[ nObject, hit ] : nearest )
	{
		hits.push_back( hit );
	}
	std::ranges::sort( hits, {}, &TraceHit_t::m_flDistance );
	return hits;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool TraceBlocked( const RasterScene_t &scene, bool bToolTextures, bool bNodraw, Point_t from, Point_t dir, double flMax, std::span<const CMapMesh *const> occluders, std::uint32_t nSkip )
{
	for ( const CMapMesh *pMesh : scene.m_Meshes )
	{
		if ( std::ranges::find( occluders, pMesh ) == occluders.end() )
			continue;
		const CMapMesh &mesh = *pMesh;
		std::vector<std::uint8_t> chunkHit( mesh.m_Chunks.size(), 2 ); // 2: not tested yet
		for ( const MeshBatch_t &batch : mesh.m_Batches )
		{
			if ( batch.m_nChunk < mesh.m_Chunks.size() )
			{
				std::uint8_t &nHit = chunkHit[ batch.m_nChunk ];
				if ( nHit == 2 )
					nHit = HitsBox( mesh.m_Chunks[ batch.m_nChunk ].m_Bounds, from, dir, flMax ) ? 1 : 0;
				if ( nHit == 0 )
					continue;
			}
			if ( batch.m_nMaterial < scene.m_Materials.size() && IsToggledOff( scene.m_Materials[ batch.m_nMaterial ], bToolTextures, bNodraw ) )
				continue;
			for ( std::uint32_t i = batch.m_nFirstIndex; i < batch.m_nFirstIndex + batch.m_nIndexCount; i += 3 )
			{
				const MeshVertex_t &a = mesh.m_Vertices[ mesh.m_Indices[ i ] ];
				if ( a.m_nObject == nSkip || ( a.m_nObject < scene.m_ObjectFlags.size() && !IsDrawn( scene, &mesh, scene.m_ObjectFlags[ a.m_nObject ] ) ) )
					continue;
				const auto t = HitsTriangle( ToPoint( a.m_vecPosition ), ToPoint( mesh.m_Vertices[ mesh.m_Indices[ i + 1 ] ].m_vecPosition ), ToPoint( mesh.m_Vertices[ mesh.m_Indices[ i + 2 ] ].m_vecPosition ), from, dir );
				if ( t && *t <= flMax )
					return true;
			}
		}
	}
	return false;
}

namespace
{

// A grid over part of the image's plane: the triangles whose images may cover each cell,
// gathered as (cell, triangle) pairs and then sorted by cell.
struct ImageGrid_t
{
	double m_flX = 0.0, m_flY = 0.0, m_flCell = 16.0;
	int m_nColumns = 0, m_nRows = 0;
	std::vector<std::pair<std::uint32_t, std::uint32_t>> m_Pairs;
	std::vector<std::uint32_t> m_Starts;    // each cell's first in m_Triangles, and one past the last
	std::vector<std::uint32_t> m_Triangles; // m_Pairs' triangles, cell by cell
	std::vector<std::uint32_t> m_Everywhere;

	void Size( double flX0, double flY0, double flX1, double flY1, double flCell, int nMost )
	{
		m_flCell = std::max( { flCell, ( flX1 - flX0 ) / nMost, ( flY1 - flY0 ) / nMost } );
		m_flX = flX0;
		m_flY = flY0;
		m_nColumns = std::max( 1, static_cast<int>( std::ceil( ( flX1 - flX0 ) / m_flCell ) ) );
		m_nRows = std::max( 1, static_cast<int>( std::ceil( ( flY1 - flY0 ) / m_flCell ) ) );
	}
	void Add( std::uint32_t nTriangle, double flX0, double flY0, double flX1, double flY1 )
	{
		constexpr int MOST_CELLS = 64; // a triangle over more is tried by every ray
		// A pixel's worth of slack either side, for the rounding of both projections.
		const double flC0 = std::floor( ( flX0 - 1.0 - m_flX ) / m_flCell ), flC1 = std::floor( ( flX1 + 1.0 - m_flX ) / m_flCell );
		const double flR0 = std::floor( ( flY0 - 1.0 - m_flY ) / m_flCell ), flR1 = std::floor( ( flY1 + 1.0 - m_flY ) / m_flCell );
		if ( flC1 < 0.0 || flR1 < 0.0 || flC0 >= m_nColumns || flR0 >= m_nRows )
		{
			return; // its image misses the grid, where this grid's rays go
		}
		const int nCol0 = static_cast<int>( std::max( flC0, 0.0 ) ), nCol1 = static_cast<int>( std::min<double>( flC1, m_nColumns - 1 ) );
		const int nRow0 = static_cast<int>( std::max( flR0, 0.0 ) ), nRow1 = static_cast<int>( std::min<double>( flR1, m_nRows - 1 ) );
		if ( ( nCol1 - nCol0 + 1 ) * ( nRow1 - nRow0 + 1 ) > MOST_CELLS )
		{
			m_Everywhere.push_back( nTriangle );
			return;
		}
		for ( int nRow = nRow0; nRow <= nRow1; nRow++ )
		{
			for ( int nColumn = nCol0; nColumn <= nCol1; nColumn++ )
			{
				m_Pairs.emplace_back( static_cast<std::uint32_t>( nRow * m_nColumns + nColumn ), nTriangle );
			}
		}
	}
	void Finish()
	{
		// Counted into place: the pairs come in triangle order, and each cell keeps it.
		m_Starts.assign( static_cast<std::size_t>( m_nColumns ) * m_nRows + 1, 0 );
		for ( const auto &pair : m_Pairs )
		{
			m_Starts[ pair.first + 1 ]++;
		}
		for ( std::size_t i = 1; i < m_Starts.size(); i++ )
		{
			m_Starts[ i ] += m_Starts[ i - 1 ];
		}
		std::vector<std::uint32_t> next( m_Starts.begin(), m_Starts.end() - 1 );
		m_Triangles.resize( m_Pairs.size() );
		for ( const auto &pair : m_Pairs )
		{
			m_Triangles[ next[ pair.first ]++ ] = pair.second;
		}
		m_Pairs.clear();
		m_Pairs.shrink_to_fit();
	}
	template <typename Fn_t>
	[[nodiscard]] bool AnyAt( double flX, double flY, Fn_t &&fnHit ) const
	{
		if ( std::ranges::any_of( m_Everywhere, fnHit ) )
		{
			return true;
		}
		const int nColumn = std::clamp( static_cast<int>( std::floor( ( flX - m_flX ) / m_flCell ) ), 0, m_nColumns - 1 );
		const int nRow = std::clamp( static_cast<int>( std::floor( ( flY - m_flY ) / m_flCell ) ), 0, m_nRows - 1 );
		const std::size_t nCell = static_cast<std::size_t>( nRow ) * m_nColumns + nColumn;
		for ( std::uint32_t n = m_Starts[ nCell ]; n < m_Starts[ nCell + 1 ]; n++ )
		{
			if ( fnHit( m_Triangles[ n ] ) )
			{
				return true;
			}
		}
		return false;
	}
};

} // namespace

//-----------------------------------------------------------------------------
// Purpose: See Trace.h. A ray through pixel (x, y) can only hit a triangle in front of the
//          eye whose image covers that pixel, so a triangle is tried only by the rays in the
//          cells its image's box covers: a fine grid over the image, a coarse one over the rest
//          for points out of it. A triangle reaching behind the eye is cut off just in front
//          of it first (what lies in the last thousandth of a unit before the eye is too near
//          for any ray to find); one whose image spans most of a grid is tried by every ray.
//-----------------------------------------------------------------------------
std::vector<bool> TraceBlockedFromCamera( const RasterScene_t &scene, bool bToolTextures, bool bNodraw, const CViewCamera &camera, std::span<const Point_t> points, std::span<const std::uint32_t> skips,
	std::span<const CMapMesh *const> occluders, double flShort )
{
	std::vector<bool> blocked( points.size(), false );
	struct Ray_t
	{
		Point_t m_From, m_Dir;
		double m_flMax = 0.0;
		double m_flX = 0.0, m_flY = 0.0; // the pixel's middle the ray goes through
		bool m_bInside = false;          // in the image
	};
	std::vector<std::optional<Ray_t>> rays( points.size() );
	Box_t outside; // the outer points' pixels, x and y
	for ( std::size_t i = 0; i < points.size(); i++ )
	{
		const auto screen = camera.Project( points[ i ] );
		if ( !screen )
		{
			continue; // behind the camera: no ray through the view reaches it
		}
		const auto [ from, dir ] = camera.Ray( ( *screen )[ 0 ], ( *screen )[ 1 ] );
		const double flMax = Dot( Subtract( points[ i ], from ), dir ) - flShort;
		if ( flMax <= 0.0 )
		{
			continue;
		}
		const double flX = ( *screen )[ 0 ] + 0.5, flY = ( *screen )[ 1 ] + 0.5;
		const bool bInside = flX >= 0.0 && flY >= 0.0 && flX < camera.m_nWidth && flY < camera.m_nHeight;
		if ( !bInside )
		{
			outside.Add( Point_t{ flX, flY, 0.0 } );
		}
		rays[ i ] = Ray_t{ from, dir, flMax, flX, flY, bInside };
	}
	// A few rays (one brush's handles) cost less one by one than the sorting would.
	constexpr std::size_t ONE_BY_ONE = 24;
	if ( std::ranges::count_if( rays, []( const std::optional<Ray_t> &ray ) { return ray.has_value(); } ) <= static_cast<std::ptrdiff_t>( ONE_BY_ONE ) )
	{
		for ( std::size_t i = 0; i < rays.size(); i++ )
		{
			if ( rays[ i ] )
			{
				blocked[ i ] = TraceBlocked( scene, bToolTextures, bNodraw, rays[ i ]->m_From, rays[ i ]->m_Dir, rays[ i ]->m_flMax, occluders, skips[ i ] );
			}
		}
		return blocked;
	}
	ImageGrid_t inner;
	inner.Size( 0.0, 0.0, camera.m_nWidth, camera.m_nHeight, 32.0, 128 );
	ImageGrid_t outer;
	const bool bOutside = !outside.IsEmpty();
	if ( bOutside )
	{
		outer.Size( outside.m_Mins[ 0 ] - 1.0, outside.m_Mins[ 1 ] - 1.0, outside.m_Maxs[ 0 ] + 1.0, outside.m_Maxs[ 1 ] + 1.0, 64.0, 64 );
	}
	// Triangles are placed by a camera that images anything in front of the eye: the view's own
	// stops at its near plane, and the rays start at the eye.
	constexpr double FRONT = 1e-3;
	CViewCamera imaging = camera;
	imaging.m_flNear = FRONT / 2.0;
	const Point_t forward = camera.GetForward();
	const CViewFrustum frustum = camera.GetFrustum();
	struct Triangle_t
	{
		Point_t m_A, m_B, m_C;
		std::uint32_t m_nObject = 0;
	};
	std::vector<Triangle_t> triangles;
	for ( const CMapMesh *pMesh : scene.m_Meshes )
	{
		if ( std::ranges::find( occluders, pMesh ) == occluders.end() )
		{
			continue;
		}
		const CMapMesh &mesh = *pMesh;
		std::vector<std::uint8_t> chunkSeen( mesh.m_Chunks.size(), 2 ); // 2: not looked at yet
		for ( const MeshBatch_t &batch : mesh.m_Batches )
		{
			// Out of view, a chunk can only stand in the way of points out of the image.
			if ( !bOutside && batch.m_nChunk < mesh.m_Chunks.size() )
			{
				std::uint8_t &nSeen = chunkSeen[ batch.m_nChunk ];
				if ( nSeen == 2 )
				{
					nSeen = frustum.CanSee( mesh.m_Chunks[ batch.m_nChunk ].m_Bounds ) ? 1 : 0;
				}
				if ( nSeen == 0 )
				{
					continue;
				}
			}
			if ( batch.m_nMaterial < scene.m_Materials.size() && IsToggledOff( scene.m_Materials[ batch.m_nMaterial ], bToolTextures, bNodraw ) )
			{
				continue;
			}
			for ( std::uint32_t i = batch.m_nFirstIndex; i < batch.m_nFirstIndex + batch.m_nIndexCount; i += 3 )
			{
				const MeshVertex_t &a = mesh.m_Vertices[ mesh.m_Indices[ i ] ];
				if ( a.m_nObject < scene.m_ObjectFlags.size() && !IsDrawn( scene, &mesh, scene.m_ObjectFlags[ a.m_nObject ] ) )
				{
					continue;
				}
				const Triangle_t triangle{ ToPoint( a.m_vecPosition ), ToPoint( mesh.m_Vertices[ mesh.m_Indices[ i + 1 ] ].m_vecPosition ), ToPoint( mesh.m_Vertices[ mesh.m_Indices[ i + 2 ] ].m_vecPosition ), a.m_nObject };
				const std::array<Point_t, 3> corners{ triangle.m_A, triangle.m_B, triangle.m_C };
				std::array<double, 3> depths{};
				for ( std::size_t c = 0; c < 3; c++ )
				{
					depths[ c ] = Dot( Subtract( corners[ c ], camera.m_Eye ), forward ) - FRONT;
				}
				if ( std::ranges::all_of( depths, []( double fl ) { return fl < 0.0; } ) )
				{
					continue; // behind the eye, or too near it to stop a ray
				}
				// The part in front: the corners there, and where the edges cross.
				std::array<Point_t, 4> front{};
				std::size_t nFront = 0;
				for ( std::size_t c = 0; c < 3; c++ )
				{
					const std::size_t d = ( c + 1 ) % 3;
					if ( depths[ c ] >= 0.0 )
					{
						front[ nFront++ ] = corners[ c ];
					}
					if ( ( depths[ c ] >= 0.0 ) != ( depths[ d ] >= 0.0 ) )
					{
						const double t = depths[ c ] / ( depths[ c ] - depths[ d ] );
						front[ nFront++ ] = Add( corners[ c ], Scale( Subtract( corners[ d ], corners[ c ] ), t ) );
					}
				}
				double flX0 = std::numeric_limits<double>::infinity(), flY0 = flX0, flX1 = -flX0, flY1 = -flX0;
				for ( std::size_t c = 0; c < nFront; c++ )
				{
					const auto screen = imaging.Project( front[ c ] );
					if ( !screen )
					{
						continue; // a crossing a rounding short of the cut, as good as on it
					}
					flX0 = std::min( flX0, ( *screen )[ 0 ] );
					flX1 = std::max( flX1, ( *screen )[ 0 ] );
					flY0 = std::min( flY0, ( *screen )[ 1 ] );
					flY1 = std::max( flY1, ( *screen )[ 1 ] );
				}
				if ( flX0 > flX1 )
				{
					continue;
				}
				const auto nIndex = static_cast<std::uint32_t>( triangles.size() );
				triangles.push_back( triangle );
				inner.Add( nIndex, flX0, flY0, flX1, flY1 );
				if ( bOutside )
				{
					outer.Add( nIndex, flX0, flY0, flX1, flY1 );
				}
			}
		}
	}
	inner.Finish();
	if ( bOutside )
	{
		outer.Finish();
	}
	for ( std::size_t i = 0; i < rays.size(); i++ )
	{
		if ( !rays[ i ] )
		{
			continue;
		}
		const Ray_t &ray = *rays[ i ];
		const std::uint32_t nSkip = skips[ i ];
		blocked[ i ] = ( ray.m_bInside ? inner : outer ).AnyAt( ray.m_flX, ray.m_flY, [ & ]( std::uint32_t n ) {
			const Triangle_t &triangle = triangles[ n ];
			if ( triangle.m_nObject == nSkip )
			{
				return false;
			}
			const auto t = HitsTriangle( triangle.m_A, triangle.m_B, triangle.m_C, ray.m_From, ray.m_Dir );
			return t && *t <= ray.m_flMax;
		} );
	}
	return blocked;
}

} // namespace vt::map
