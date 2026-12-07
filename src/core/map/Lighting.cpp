//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Lighting.h. The light entities' keys and what vrad does with them come from the
//          VDC articles (light, light_spot, light_environment, Constant-Linear-Quadratic
//          Falloff, Lighting) and vrad's behaviour; the tracing and gathering are our own.
//
//===========================================================================//
#include "Lighting.h"

#include <algorithm>
#include <chrono>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "map/Entities.h"
#include "map/Properties.h"
#include "map/Scene.h"
#include "util/Numbers.h"
#include "util/Parallel.h"

#include "vt_lighting.h"

namespace vt::map
{

namespace
{

// Light below this (in vrad's units, of 255) isn't worth a ray. vrad cuts no light off (but at
// its _distance), and many faint lights add up: dozens across a hall, each under one unit, light
// it as VRAD++ does only from about this low.
constexpr double LIGHT_THRESHOLD = 0.02;
// A light that changed lights a luxel again where it gives this much (in the lightmap's units,
// 255 fully lit) and this share of what the luxel had: less doesn't show.
constexpr double LIGHT_CHANGE = 0.03;
constexpr double LIGHT_CHANGE_SHARE = 0.02;
// Where a changed light's light lands is counted by rays (Landing_t), which is rough: a place
// counts as lit by it from this share of what is worth telling.
constexpr double LANDING_SHARE = 0.5;
// More lights changed at once than this (a wide face that gives light off, moved): everything
// is baked.
constexpr std::size_t MAX_CHANGED_LIGHTS = 256;
// Rays leave a face this far along its normal, past the face and its coplanar neighbours.
constexpr double RAY_OFFSET = 0.5;
// As far as any ray goes: across the largest map there can be.
constexpr double RAY_LENGTH = 65536.0;
// vrad leaves a falloff's distance at least this.
constexpr double MIN_DISTANCE = 1.0;
// The sun's rays when it has a size (SunSpreadAngle).
constexpr int SUN_SPREAD_SAMPLES = 8;
// How many gathers each way the sky's ambient and bounced light are averaged over (GatherSparse).
constexpr int SKY_BLUR = 1;
constexpr int BOUNCE_BLUR = 1;

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double KeyNumber( const Entity_t &entity, std::string_view szKey, double flDefault = 0.0 )
{
	const std::string_view szValue = entity.GetValue( szKey );
	if ( szValue.empty() )
	{
		return flDefault;
	}
	// vrad reads keys as atof does: the leading number, 0 for none.
	std::size_t nEnd = 0;
	while ( nEnd < szValue.size() && szValue[ nEnd ] != ' ' && szValue[ nEnd ] != '\t' )
	{
		nEnd++;
	}
	return ParseNumber<double>( szValue.substr( 0, nEnd ) ).value_or( 0.0 );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The way a light points, from its keys as vrad reads them: "angle" (-1 up, -2 down)
//          or the yaw of "angles", and "pitch" unless it is 0, else the pitch of "angles", where
//          a positive pitch points up.
//-----------------------------------------------------------------------------
Point_t LightDirection( const Entity_t &entity )
{
	const std::array<double, 3> angles = ParseTriple( entity.GetValue( "angles" ) ).value_or( std::array<double, 3>{} );
	double flAngle = KeyNumber( entity, "angle" );
	double flPitch = KeyNumber( entity, "pitch" );
	Point_t dir{};
	if ( flAngle == -1.0 )
	{
		dir = { 0, 0, 1 };
	}
	else if ( flAngle == -2.0 )
	{
		dir = { 0, 0, -1 };
	}
	else
	{
		if ( flAngle == 0.0 )
		{
			flAngle = angles[ 1 ];
		}
		const double flYaw = flAngle * std::numbers::pi / 180.0;
		dir = { std::cos( flYaw ), std::sin( flYaw ), 0.0 };
	}
	if ( flPitch == 0.0 )
	{
		flPitch = angles[ 0 ];
	}
	const double flRadians = flPitch * std::numbers::pi / 180.0;
	dir[ 2 ] = std::sin( flRadians );
	dir[ 0 ] *= std::cos( flRadians );
	dir[ 1 ] *= std::cos( flRadians );
	return Normalized( dir );
}

namespace
{

//-----------------------------------------------------------------------------
// Purpose: The light's brightness, from _lightHDR (times _lightscaleHDR) in an HDR compile when
//          it is set, else _light.
//-----------------------------------------------------------------------------
CVec3 LightIntensity( const Entity_t &entity, bool bHdr, std::string_view szKey, std::string_view szHdrKey, std::string_view szHdrScale, bool &bFound )
{
	bFound = false;
	if ( bHdr )
	{
		if ( const auto hdr = ParseLightValue( entity.GetValue( szHdrKey ) ) )
		{
			bFound = true;
			return *hdr * static_cast<float>( KeyNumber( entity, szHdrScale, 1.0 ) );
		}
	}
	if ( const auto ldr = ParseLightValue( entity.GetValue( szKey ) ) )
	{
		bFound = true;
		return bHdr ? *ldr * static_cast<float>( KeyNumber( entity, szHdrScale, 1.0 ) ) : *ldr;
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: A point or spot light's falloff from its keys: _fifty_percent_distance and
//          _zero_percent_distance when the first is set, else constant, linear and quadratic
//          with the light scaled so it is as bright as asked at 100 units.
//-----------------------------------------------------------------------------
void ReadFalloff( const Entity_t &entity, Light_t &light )
{
	const double d50 = KeyNumber( entity, "_fifty_percent_distance" );
	if ( d50 != 0.0 )
	{
		double d0 = KeyNumber( entity, "_zero_percent_distance" );
		if ( d0 < d50 )
		{
			d0 = 2.0 * d50;
		}
		const std::array<double, 3> falloff = FalloffForDistances( d50, d0 );
		light.m_flConstant = falloff[ 0 ];
		light.m_flLinear = falloff[ 1 ];
		light.m_flQuadratic = falloff[ 2 ];
		if ( KeyNumber( entity, "_hardfalloff" ) != 0.0 )
		{
			// Gone at the 0% distance, fading from three quarters of the way there from 50%.
			light.m_flFadeEnd = d0;
			light.m_flFadeStart = 0.75 * d0 + 0.25 * d50;
		}
		else if ( light.m_flQuadratic < 0.0 )
		{
			// A falloff that would brighten again past its turn stops there and fades out by ten
			// times as far.
			const double flTurn = light.m_flLinear / ( -2.0 * light.m_flQuadratic );
			if ( flTurn > 0.0 )
			{
				light.m_flCapDistance = flTurn;
				light.m_flFadeStart = flTurn;
				light.m_flFadeEnd = 10.0 * flTurn;
			}
		}
		return;
	}
	const auto positive = []( double fl ) { return fl < 1.0e-5 ? 0.0 : fl; };
	light.m_flConstant = positive( KeyNumber( entity, "_constant_attn" ) );
	light.m_flLinear = positive( KeyNumber( entity, "_linear_attn" ) );
	light.m_flQuadratic = positive( KeyNumber( entity, "_quadratic_attn" ) );
	if ( light.m_flConstant == 0.0 && light.m_flLinear == 0.0 && light.m_flQuadratic == 0.0 )
	{
		light.m_flConstant = 1.0;
	}
	light.m_vecIntensity *= static_cast<float>( light.m_flConstant + 100.0 * light.m_flLinear + 10000.0 * light.m_flQuadratic );
}

//-----------------------------------------------------------------------------
// Purpose: How far a point or spot light reaches before it adds less than LIGHT_THRESHOLD.
//-----------------------------------------------------------------------------
double LightReach( const Light_t &light )
{
	const double flBrightest = std::max( { light.m_vecIntensity.m_flX, light.m_vecIntensity.m_flY, light.m_vecIntensity.m_flZ } );
	if ( flBrightest <= 0.0 )
	{
		return 0.0;
	}
	// Falloffs with a cap aren't always decreasing, so step out and keep the last bright one.
	double flReach = MIN_DISTANCE;
	for ( double d = MIN_DISTANCE; d < RAY_LENGTH; d *= 1.05 )
	{
		if ( flBrightest * LightFalloff( light, d ) >= LIGHT_THRESHOLD )
		{
			flReach = d * 1.05;
		}
	}
	return flReach;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
float Brightest( CVec3 vec )
{
	return std::max( { vec.m_flX, vec.m_flY, vec.m_flZ } );
}

// A triangle for tracing: a corner, two edges, the face it belongs to and its corners' luxels.
struct TraceTriangle_t
{
	std::array<float, 3> m_V0{};
	std::array<float, 3> m_E1{};
	std::array<float, 3> m_E2{};
	std::uint32_t m_nFace = 0;
	std::array<std::array<float, 2>, 3> m_Luxels{};
};

struct BvhNode_t
{
	std::array<float, 3> m_Mins{};
	std::uint32_t m_nFirst = 0; // the left child (the right follows it), or the first triangle
	std::array<float, 3> m_Maxs{};
	std::uint16_t m_nCount = 0; // triangles in a leaf; 0 for a branch
	std::uint16_t m_nAxis = 0;  // a branch's: the axis its children were split along
};

struct TraceHit_t
{
	std::uint32_t m_nTriangle = 0;
	float m_flDistance = 0.0f;
	float m_flU = 0.0f; // barycentric weights of the second and third corners
	float m_flV = 0.0f;
	bool m_bFront = false; // the ray met the side the face's normal points out of
};

struct Ray_t
{
	std::array<float, 3> m_Origin{};
	std::array<float, 3> m_Dir{};
	std::array<float, 3> m_InvDir{};
	float m_flMax = 0.0f;
};

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Ray_t MakeRay( Point_t origin, Point_t dir, double flMax )
{
	Ray_t ray;
	for ( std::size_t i = 0; i < 3; i++ )
	{
		ray.m_Origin[ i ] = static_cast<float>( origin[ i ] );
		ray.m_Dir[ i ] = static_cast<float>( dir[ i ] );
		// Huge rather than infinite along an axis it doesn't move on, so slab tests stay finite.
		ray.m_InvDir[ i ] = std::abs( ray.m_Dir[ i ] ) > 1.0e-20f ? 1.0f / ray.m_Dir[ i ] : std::copysign( 1.0e30f, ray.m_Dir[ i ] );
	}
	ray.m_flMax = static_cast<float>( flMax );
	return ray;
}

// One bin of the tracer's split search: the triangles whose centres fall in it and their box. Out
// here rather than in Build: MSVC can't make a default constructor for a local class whose member
// initializers use the function's own constants.
struct TraceBin_t
{
	std::array<float, 3> m_Lo{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
	std::array<float, 3> m_Hi{ -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
	std::uint32_t m_nCount = 0;
};

// The faces that stop light, as a bounding volume hierarchy for rays.
class CTracer
{
public:
	void Build( std::vector<TraceTriangle_t> triangles );
	// Whether anything is in the way within the ray's length. pHint, when given, is a triangle
	// to try first (NO_HINT for none), and gets the one that blocked: neighbouring rays toward
	// one light are mostly blocked by the same triangle, which skips the walk down the tree.
	[[nodiscard]] bool IsBlocked( const Ray_t &ray, std::uint32_t *pHint = nullptr ) const;
	static constexpr std::uint32_t NO_HINT = std::numeric_limits<std::uint32_t>::max();
	// The nearest triangle along the ray, if any.
	[[nodiscard]] std::optional<TraceHit_t> Nearest( const Ray_t &ray ) const;
	[[nodiscard]] const TraceTriangle_t &GetTriangle( std::uint32_t n ) const { return m_Triangles[ n ]; }

private:
	// Where the ray enters the node's box within flMax; nullopt when it misses.
	[[nodiscard]] static std::optional<float> EntersBox( const BvhNode_t &node, const Ray_t &ray, float flMax );
	[[nodiscard]] static bool HitsTriangle( const TraceTriangle_t &triangle, const Ray_t &ray, float flMax, TraceHit_t &hit );

	std::vector<TraceTriangle_t> m_Triangles;
	std::vector<BvhNode_t> m_Nodes;
};

//-----------------------------------------------------------------------------
// Purpose: Splits each node where the triangles' centres divide the cheapest, over a few bins
//          along its longest axis (the surface area heuristic), until a leaf holds four or fewer.
//-----------------------------------------------------------------------------
void CTracer::Build( std::vector<TraceTriangle_t> triangles )
{
	// Long triangles (a map's big floors and walls) overlap every box near them, so no split
	// separates them: halved along their longest edge until none is longer than this.
	constexpr float LONGEST = 256.0f;
	m_Triangles.clear();
	m_Triangles.reserve( triangles.size() );
	while ( !triangles.empty() )
	{
		const TraceTriangle_t t = triangles.back();
		triangles.pop_back();
		std::array<std::array<float, 3>, 3> p{ t.m_V0, t.m_V0, t.m_V0 };
		for ( std::size_t k = 0; k < 3; k++ )
		{
			p[ 1 ][ k ] += t.m_E1[ k ];
			p[ 2 ][ k ] += t.m_E2[ k ];
		}
		auto length = [ & ]( std::size_t a, std::size_t b ) {
			const float x = p[ b ][ 0 ] - p[ a ][ 0 ], y = p[ b ][ 1 ] - p[ a ][ 1 ], z = p[ b ][ 2 ] - p[ a ][ 2 ];
			return x * x + y * y + z * z;
		};
		const std::array<float, 3> edges{ length( 0, 1 ), length( 1, 2 ), length( 2, 0 ) };
		const std::size_t e = static_cast<std::size_t>( std::max_element( edges.begin(), edges.end() ) - edges.begin() );
		if ( edges[ e ] <= LONGEST * LONGEST || m_Triangles.size() + triangles.size() > 64u << 20 )
		{
			m_Triangles.push_back( t );
			continue;
		}
		// Corners a, b (the long edge) and c, in the triangle's winding; m halfway along a-b.
		const std::size_t a = e, b = ( e + 1 ) % 3, c = ( e + 2 ) % 3;
		std::array<float, 3> m{};
		for ( std::size_t k = 0; k < 3; k++ )
		{
			m[ k ] = ( p[ a ][ k ] + p[ b ][ k ] ) * 0.5f;
		}
		const std::array<float, 2> luxel{ ( t.m_Luxels[ a ][ 0 ] + t.m_Luxels[ b ][ 0 ] ) * 0.5f, ( t.m_Luxels[ a ][ 1 ] + t.m_Luxels[ b ][ 1 ] ) * 0.5f };
		auto make = [ & ]( const std::array<float, 3> &q0, const std::array<float, 2> &l0, const std::array<float, 3> &q1, const std::array<float, 2> &l1, const std::array<float, 3> &q2, const std::array<float, 2> &l2 ) {
			TraceTriangle_t half;
			half.m_nFace = t.m_nFace;
			half.m_V0 = q0;
			for ( std::size_t k = 0; k < 3; k++ )
			{
				half.m_E1[ k ] = q1[ k ] - q0[ k ];
				half.m_E2[ k ] = q2[ k ] - q0[ k ];
			}
			half.m_Luxels = { l0, l1, l2 };
			return half;
		};
		triangles.push_back( make( p[ a ], t.m_Luxels[ a ], m, luxel, p[ c ], t.m_Luxels[ c ] ) );
		triangles.push_back( make( m, luxel, p[ b ], t.m_Luxels[ b ], p[ c ], t.m_Luxels[ c ] ) );
	}
	m_Nodes.clear();
	if ( m_Triangles.empty() )
	{
		return;
	}
	const std::size_t nCount = m_Triangles.size();
	std::vector<std::array<float, 3>> centres( nCount );
	std::vector<std::array<float, 3>> mins( nCount );
	std::vector<std::array<float, 3>> maxs( nCount );
	for ( std::size_t i = 0; i < nCount; i++ )
	{
		const TraceTriangle_t &t = m_Triangles[ i ];
		for ( std::size_t k = 0; k < 3; k++ )
		{
			const float a = t.m_V0[ k ];
			const float b = a + t.m_E1[ k ];
			const float c = a + t.m_E2[ k ];
			mins[ i ][ k ] = std::min( { a, b, c } );
			maxs[ i ][ k ] = std::max( { a, b, c } );
			centres[ i ][ k ] = ( a + b + c ) / 3.0f;
		}
	}
	std::vector<std::uint32_t> order( nCount );
	for ( std::size_t i = 0; i < nCount; i++ )
	{
		order[ i ] = static_cast<std::uint32_t>( i );
	}
	m_Nodes.reserve( nCount * 2 / 3 + 1 );
	m_Nodes.emplace_back();
	struct Pending_t
	{
		std::uint32_t m_nNode;
		std::uint32_t m_nBegin;
		std::uint32_t m_nEnd;
	};
	std::vector<Pending_t> stack{ { 0, 0, static_cast<std::uint32_t>( nCount ) } };
	constexpr int BINS = 12;
	constexpr std::uint32_t LEAF = 4;
	const auto area = []( const std::array<float, 3> &lo, const std::array<float, 3> &hi ) {
		const float x = std::max( 0.0f, hi[ 0 ] - lo[ 0 ] );
		const float y = std::max( 0.0f, hi[ 1 ] - lo[ 1 ] );
		const float z = std::max( 0.0f, hi[ 2 ] - lo[ 2 ] );
		return x * y + y * z + z * x;
	};
	constexpr float BIG = std::numeric_limits<float>::max();
	while ( !stack.empty() )
	{
		const Pending_t pending = stack.back();
		stack.pop_back();
		std::array<float, 3> lo{ BIG, BIG, BIG }, hi{ -BIG, -BIG, -BIG };
		std::array<float, 3> centreLo{ BIG, BIG, BIG }, centreHi{ -BIG, -BIG, -BIG };
		for ( std::uint32_t i = pending.m_nBegin; i < pending.m_nEnd; i++ )
		{
			const std::uint32_t n = order[ i ];
			for ( std::size_t k = 0; k < 3; k++ )
			{
				lo[ k ] = std::min( lo[ k ], mins[ n ][ k ] );
				hi[ k ] = std::max( hi[ k ], maxs[ n ][ k ] );
				centreLo[ k ] = std::min( centreLo[ k ], centres[ n ][ k ] );
				centreHi[ k ] = std::max( centreHi[ k ], centres[ n ][ k ] );
			}
		}
		BvhNode_t &node = m_Nodes[ pending.m_nNode ];
		node.m_Mins = lo;
		node.m_Maxs = hi;
		const std::uint32_t nHere = pending.m_nEnd - pending.m_nBegin;
		std::size_t nAxis = 0;
		for ( std::size_t k = 1; k < 3; k++ )
		{
			if ( centreHi[ k ] - centreLo[ k ] > centreHi[ nAxis ] - centreLo[ nAxis ] )
			{
				nAxis = k;
			}
		}
		const float flExtent = centreHi[ nAxis ] - centreLo[ nAxis ];
		std::uint32_t nMid = pending.m_nBegin;
		if ( nHere > LEAF && flExtent > 0.0f )
		{
			std::array<TraceBin_t, BINS> bins{};
			const auto binOf = [ & ]( std::uint32_t n ) {
				const int b = static_cast<int>( ( centres[ n ][ nAxis ] - centreLo[ nAxis ] ) / flExtent * BINS );
				return std::clamp( b, 0, BINS - 1 );
			};
			for ( std::uint32_t i = pending.m_nBegin; i < pending.m_nEnd; i++ )
			{
				const std::uint32_t n = order[ i ];
				TraceBin_t &bin = bins[ static_cast<std::size_t>( binOf( n ) ) ];
				bin.m_nCount++;
				for ( std::size_t k = 0; k < 3; k++ )
				{
					bin.m_Lo[ k ] = std::min( bin.m_Lo[ k ], mins[ n ][ k ] );
					bin.m_Hi[ k ] = std::max( bin.m_Hi[ k ], maxs[ n ][ k ] );
				}
			}
			// The cost of each split: the triangles on each side times their box's area.
			std::array<float, BINS - 1> costs{};
			TraceBin_t left;
			for ( std::size_t b = 0; b + 1 < BINS; b++ )
			{
				left.m_nCount += bins[ b ].m_nCount;
				for ( std::size_t k = 0; k < 3; k++ )
				{
					left.m_Lo[ k ] = std::min( left.m_Lo[ k ], bins[ b ].m_Lo[ k ] );
					left.m_Hi[ k ] = std::max( left.m_Hi[ k ], bins[ b ].m_Hi[ k ] );
				}
				costs[ b ] = left.m_nCount > 0 ? area( left.m_Lo, left.m_Hi ) * static_cast<float>( left.m_nCount ) : 0.0f;
			}
			TraceBin_t right;
			for ( std::size_t b = BINS - 1; b > 0; b-- )
			{
				right.m_nCount += bins[ b ].m_nCount;
				for ( std::size_t k = 0; k < 3; k++ )
				{
					right.m_Lo[ k ] = std::min( right.m_Lo[ k ], bins[ b ].m_Lo[ k ] );
					right.m_Hi[ k ] = std::max( right.m_Hi[ k ], bins[ b ].m_Hi[ k ] );
				}
				costs[ b - 1 ] += right.m_nCount > 0 ? area( right.m_Lo, right.m_Hi ) * static_cast<float>( right.m_nCount ) : 0.0f;
			}
			std::size_t nBest = 0;
			for ( std::size_t b = 1; b + 1 < BINS; b++ )
			{
				if ( costs[ b ] < costs[ nBest ] )
				{
					nBest = b;
				}
			}
			const auto it = std::partition( order.begin() + pending.m_nBegin, order.begin() + pending.m_nEnd, [ & ]( std::uint32_t n ) { return static_cast<std::size_t>( binOf( n ) ) <= nBest; } );
			nMid = static_cast<std::uint32_t>( it - order.begin() );
			if ( nMid == pending.m_nBegin || nMid == pending.m_nEnd )
			{
				nMid = pending.m_nBegin + nHere / 2;
				std::nth_element( order.begin() + pending.m_nBegin, order.begin() + nMid, order.begin() + pending.m_nEnd, [ & ]( std::uint32_t a, std::uint32_t b ) { return centres[ a ][ nAxis ] < centres[ b ][ nAxis ]; } );
			}
		}
		if ( nHere > LEAF && flExtent <= 0.0f && nHere > 1024 )
		{
			// Very many with one centre: halved as they come, to keep leaves small.
			nMid = pending.m_nBegin + nHere / 2;
		}
		else if ( nHere <= LEAF || flExtent <= 0.0f )
		{
			node.m_nFirst = pending.m_nBegin;
			node.m_nCount = static_cast<std::uint16_t>( nHere );
			continue;
		}
		const auto nLeft = static_cast<std::uint32_t>( m_Nodes.size() );
		m_Nodes[ pending.m_nNode ].m_nFirst = nLeft;
		m_Nodes[ pending.m_nNode ].m_nCount = 0;
		m_Nodes[ pending.m_nNode ].m_nAxis = static_cast<std::uint16_t>( nAxis );
		m_Nodes.emplace_back();
		m_Nodes.emplace_back();
		stack.push_back( { nLeft, pending.m_nBegin, nMid } );
		stack.push_back( { nLeft + 1, nMid, pending.m_nEnd } );
	}
	// Leaves point into the triangles in the order the build left them.
	std::vector<TraceTriangle_t> sorted( nCount );
	for ( std::size_t i = 0; i < nCount; i++ )
	{
		sorted[ i ] = m_Triangles[ order[ i ] ];
	}
	m_Triangles = std::move( sorted );
}

//-----------------------------------------------------------------------------
// Purpose: The slab test.
//-----------------------------------------------------------------------------
std::optional<float> CTracer::EntersBox( const BvhNode_t &node, const Ray_t &ray, float flMax )
{
	float flNear = 0.0f;
	float flFar = flMax;
	for ( std::size_t k = 0; k < 3; k++ )
	{
		const float t0 = ( node.m_Mins[ k ] - ray.m_Origin[ k ] ) * ray.m_InvDir[ k ];
		const float t1 = ( node.m_Maxs[ k ] - ray.m_Origin[ k ] ) * ray.m_InvDir[ k ];
		flNear = std::max( flNear, std::min( t0, t1 ) );
		flFar = std::min( flFar, std::max( t0, t1 ) );
	}
	if ( flNear > flFar )
	{
		return std::nullopt;
	}
	return flNear;
}

//-----------------------------------------------------------------------------
// Purpose: Either side of the triangle counts.
//-----------------------------------------------------------------------------
bool CTracer::HitsTriangle( const TraceTriangle_t &triangle, const Ray_t &ray, float flMax, TraceHit_t &hit )
{
	const auto cross = []( const std::array<float, 3> &a, const std::array<float, 3> &b ) {
		return std::array<float, 3>{ a[ 1 ] * b[ 2 ] - a[ 2 ] * b[ 1 ], a[ 2 ] * b[ 0 ] - a[ 0 ] * b[ 2 ], a[ 0 ] * b[ 1 ] - a[ 1 ] * b[ 0 ] };
	};
	const auto dot = []( const std::array<float, 3> &a, const std::array<float, 3> &b ) { return a[ 0 ] * b[ 0 ] + a[ 1 ] * b[ 1 ] + a[ 2 ] * b[ 2 ]; };
	const std::array<float, 3> p = cross( ray.m_Dir, triangle.m_E2 );
	const float flDet = dot( triangle.m_E1, p );
	if ( std::abs( flDet ) < 1.0e-12f )
	{
		return false;
	}
	const float flInv = 1.0f / flDet;
	const std::array<float, 3> s{ ray.m_Origin[ 0 ] - triangle.m_V0[ 0 ], ray.m_Origin[ 1 ] - triangle.m_V0[ 1 ], ray.m_Origin[ 2 ] - triangle.m_V0[ 2 ] };
	// A little past the edges: a ray down the seam between two triangles would otherwise slip
	// through both now and then, by float rounding (specks of shadow in the sun).
	constexpr float EDGE = 1.0e-4f;
	const float u = dot( s, p ) * flInv;
	if ( u < -EDGE || u > 1.0f + EDGE )
	{
		return false;
	}
	const std::array<float, 3> q = cross( s, triangle.m_E1 );
	const float v = dot( ray.m_Dir, q ) * flInv;
	if ( v < -EDGE || u + v > 1.0f + EDGE )
	{
		return false;
	}
	const float t = dot( triangle.m_E2, q ) * flInv;
	if ( t <= 0.0f || t >= flMax )
	{
		return false;
	}
	hit.m_flDistance = t;
	hit.m_flU = u;
	hit.m_flV = v;
	// The mesh winds faces clockwise seen from outside, so e2 × e1 points out of the front, and
	// a ray meeting the front runs against it: the determinant, dir · (e2 × e1), is negative.
	hit.m_bFront = flDet < 0.0f;
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Both children's boxes are tested at their parent: the walk goes into the one the
//          ray enters first (a blocker near the start is found sooner) and keeps the other.
//-----------------------------------------------------------------------------
bool CTracer::IsBlocked( const Ray_t &ray, std::uint32_t *pHint ) const
{
	TraceHit_t hit;
	if ( pHint && *pHint < m_Triangles.size() && HitsTriangle( m_Triangles[ *pHint ], ray, ray.m_flMax, hit ) )
	{
		return true;
	}
	if ( m_Nodes.empty() || !EntersBox( m_Nodes[ 0 ], ray, ray.m_flMax ) )
	{
		return false;
	}
	std::array<std::uint32_t, 128> stack{};
	std::size_t nTop = 0;
	std::uint32_t nNode = 0;
	for ( ;; )
	{
		const BvhNode_t &node = m_Nodes[ nNode ];
		if ( node.m_nCount > 0 )
		{
			for ( std::uint32_t i = 0; i < node.m_nCount; i++ )
			{
				if ( HitsTriangle( m_Triangles[ node.m_nFirst + i ], ray, ray.m_flMax, hit ) )
				{
					if ( pHint )
					{
						*pHint = node.m_nFirst + i;
					}
					return true;
				}
			}
		}
		else
		{
			const std::optional<float> left = EntersBox( m_Nodes[ node.m_nFirst ], ray, ray.m_flMax );
			const std::optional<float> right = EntersBox( m_Nodes[ node.m_nFirst + 1 ], ray, ray.m_flMax );
			if ( left && right )
			{
				const bool bLeftFirst = *left <= *right;
				if ( nTop == stack.size() )
				{
					return false;
				}
				stack[ nTop++ ] = bLeftFirst ? node.m_nFirst + 1 : node.m_nFirst;
				nNode = bLeftFirst ? node.m_nFirst : node.m_nFirst + 1;
				continue;
			}
			if ( left || right )
			{
				nNode = left ? node.m_nFirst : node.m_nFirst + 1;
				continue;
			}
		}
		if ( nTop == 0 )
		{
			return false;
		}
		nNode = stack[ --nTop ];
	}
}

//-----------------------------------------------------------------------------
// Purpose: Visits the nearer child first; the other waits with where the ray enters it, and is
//          skipped when something nearer than that has been hit meanwhile.
//-----------------------------------------------------------------------------
std::optional<TraceHit_t> CTracer::Nearest( const Ray_t &ray ) const
{
	if ( m_Nodes.empty() || !EntersBox( m_Nodes[ 0 ], ray, ray.m_flMax ) )
	{
		return std::nullopt;
	}
	struct Waiting_t
	{
		std::uint32_t m_nNode;
		float m_flEnter;
	};
	std::array<Waiting_t, 128> stack{};
	std::size_t nTop = 0;
	std::uint32_t nNode = 0;
	TraceHit_t best;
	bool bFound = false;
	float flMax = ray.m_flMax;
	TraceHit_t hit;
	for ( ;; )
	{
		const BvhNode_t &node = m_Nodes[ nNode ];
		bool bDescended = false;
		if ( node.m_nCount > 0 )
		{
			for ( std::uint32_t i = 0; i < node.m_nCount; i++ )
			{
				if ( HitsTriangle( m_Triangles[ node.m_nFirst + i ], ray, flMax, hit ) )
				{
					hit.m_nTriangle = node.m_nFirst + i;
					best = hit;
					flMax = hit.m_flDistance;
					bFound = true;
				}
			}
		}
		else
		{
			const std::optional<float> left = EntersBox( m_Nodes[ node.m_nFirst ], ray, flMax );
			const std::optional<float> right = EntersBox( m_Nodes[ node.m_nFirst + 1 ], ray, flMax );
			if ( left && right && nTop < stack.size() )
			{
				const bool bLeftFirst = *left <= *right;
				stack[ nTop++ ] = bLeftFirst ? Waiting_t{ node.m_nFirst + 1, *right } : Waiting_t{ node.m_nFirst, *left };
				nNode = bLeftFirst ? node.m_nFirst : node.m_nFirst + 1;
				bDescended = true;
			}
			else if ( left || right )
			{
				nNode = left ? node.m_nFirst : node.m_nFirst + 1;
				bDescended = true;
			}
		}
		if ( bDescended )
		{
			continue;
		}
		while ( nTop > 0 && stack[ nTop - 1 ].m_flEnter > flMax )
		{
			nTop--;
		}
		if ( nTop == 0 )
		{
			break;
		}
		nNode = stack[ --nTop ].m_nNode;
	}
	if ( !bFound )
	{
		return std::nullopt;
	}
	return best;
}

// A luxel's point on its face.
struct LuxelSample_t
{
	Point_t m_Position{};
	Point_t m_Normal{};
	bool m_bBuried = false; // inside a solid next door: the face as written runs on under it
	bool m_bSkyPossible = true;
};

// A face being lit.
struct BakeFace_t
{
	const CMapMesh *m_pMesh = nullptr;
	std::uint32_t m_nFace = 0;      // in that mesh
	bool m_bInstance = false;
	std::uint32_t m_nMaterial = 0;
	bool m_bLit = false;
	bool m_bKept = false;           // lit, with the light of the bake before: no samples of its own
	const LightmapRect_t *m_pBefore = nullptr; // lit again, but the same face as in the bake before, here: its luxels the edit can't have changed keep their light
	bool m_bStale = false;          // with m_pBefore: that light is older than the bake before's map, so every luxel is lit again
	bool m_bIdle = false;           // lit again, but not in the chunk being lit now: the passes leave it alone
	bool m_bPending = false;        // lit again, in a chunk not reached yet
	bool m_bBlocks = false;
	bool m_bSky = false;
	CVec3 m_vecReflectivity;
	std::vector<std::uint32_t> m_Triangles; // into the mesh's triangles
	Box_t m_Bounds;
	std::optional<Plane_t> m_Plane;         // flat faces
	float m_flMinU = 0.0f, m_flMinV = 0.0f, m_flMaxU = 0.0f, m_flMaxV = 0.0f;
	int m_nWidth = 0;
	int m_nHeight = 0;
	int m_nX = 0;                            // in the atlas
	int m_nY = 0;
	std::vector<LuxelSample_t> m_Samples;    // m_nWidth by m_nHeight
	std::vector<std::uint32_t> m_Lights;     // the point and spot lights that may reach it
	float m_flMinLight = 0.0f;               // its entity's _minlight, in vrad's units
	std::array<double, 2> m_TexelsPerUnit{ 4.0, 4.0 }; // the texture's, for a texture light's brightness
	Point_t m_AxisU{};                       // a luxel step across it in the world, along u and v
	Point_t m_AxisV{};
};

//-----------------------------------------------------------------------------
// Purpose: A face's luxel span at a step: luxels from the floor of its least to past its most.
//-----------------------------------------------------------------------------
int LuxelSpan( float flMin, float flMax, int nStep )
{
	return static_cast<int>( std::ceil( ( flMax - flMin ) / static_cast<float>( nStep ) - 1.0e-4f ) ) + 1;
}

//-----------------------------------------------------------------------------
// Purpose: Where a point in a triangle's luxel space is, as weights of its corners: inside it,
//          or the nearest point of its edges.
//-----------------------------------------------------------------------------
std::array<double, 3> LuxelWeights( const std::array<std::array<double, 2>, 3> &t, double u, double v, double &flOutside )
{
	const double flArea = ( t[ 1 ][ 0 ] - t[ 0 ][ 0 ] ) * ( t[ 2 ][ 1 ] - t[ 0 ][ 1 ] ) - ( t[ 2 ][ 0 ] - t[ 0 ][ 0 ] ) * ( t[ 1 ][ 1 ] - t[ 0 ][ 1 ] );
	if ( std::abs( flArea ) > 1.0e-12 )
	{
		const double w1 = ( ( u - t[ 0 ][ 0 ] ) * ( t[ 2 ][ 1 ] - t[ 0 ][ 1 ] ) - ( t[ 2 ][ 0 ] - t[ 0 ][ 0 ] ) * ( v - t[ 0 ][ 1 ] ) ) / flArea;
		const double w2 = ( ( t[ 1 ][ 0 ] - t[ 0 ][ 0 ] ) * ( v - t[ 0 ][ 1 ] ) - ( u - t[ 0 ][ 0 ] ) * ( t[ 1 ][ 1 ] - t[ 0 ][ 1 ] ) ) / flArea;
		const double w0 = 1.0 - w1 - w2;
		if ( w0 >= -1.0e-9 && w1 >= -1.0e-9 && w2 >= -1.0e-9 )
		{
			flOutside = 0.0;
			return { w0, w1, w2 };
		}
	}
	// Outside: the nearest point on the three edges.
	flOutside = std::numeric_limits<double>::infinity();
	std::array<double, 3> best{ 1.0, 0.0, 0.0 };
	for ( std::size_t e = 0; e < 3; e++ )
	{
		const std::size_t a = e;
		const std::size_t b = ( e + 1 ) % 3;
		const double dx = t[ b ][ 0 ] - t[ a ][ 0 ];
		const double dy = t[ b ][ 1 ] - t[ a ][ 1 ];
		const double flLength = dx * dx + dy * dy;
		const double s = flLength > 0.0 ? std::clamp( ( ( u - t[ a ][ 0 ] ) * dx + ( v - t[ a ][ 1 ] ) * dy ) / flLength, 0.0, 1.0 ) : 0.0;
		const double px = t[ a ][ 0 ] + dx * s - u;
		const double py = t[ a ][ 1 ] + dy * s - v;
		const double flDistance = px * px + py * py;
		if ( flDistance < flOutside )
		{
			flOutside = flDistance;
			best = { 0.0, 0.0, 0.0 };
			best[ a ] = 1.0 - s;
			best[ b ] = s;
		}
	}
	return best;
}

//-----------------------------------------------------------------------------
// Purpose: Where each luxel of a face is in the world: the face's triangles laid out in luxel
//          space, each luxel's point found in one of them (or the nearest edge, for luxels past
//          the face's outline) and placed in 3D, displaced like the triangle.
//-----------------------------------------------------------------------------
void PlaceSamples( BakeFace_t &face, int nStep )
{
	const CMapMesh &mesh = *face.m_pMesh;
	face.m_Samples.assign( static_cast<std::size_t>( face.m_nWidth ) * static_cast<std::size_t>( face.m_nHeight ), {} );
	std::vector<std::array<std::array<double, 2>, 3>> luxels( face.m_Triangles.size() );
	for ( std::size_t t = 0; t < face.m_Triangles.size(); t++ )
	{
		for ( std::size_t k = 0; k < 3; k++ )
		{
			const MeshVertex_t &vertex = mesh.m_Vertices[ mesh.m_Indices[ face.m_Triangles[ t ] * 3 + k ] ];
			luxels[ t ][ k ] = { vertex.m_Luxel[ 0 ], vertex.m_Luxel[ 1 ] };
		}
	}
	// The world's step for a luxel step, from the first triangle (the luxels are linear over a
	// flat face; near enough over a displacement's).
	if ( !luxels.empty() )
	{
		std::array<Point_t, 3> corners;
		for ( std::size_t k = 0; k < 3; k++ )
		{
			corners[ k ] = ToPoint( mesh.m_Vertices[ mesh.m_Indices[ face.m_Triangles[ 0 ] * 3 + k ] ].m_vecPosition );
		}
		const auto &t = luxels[ 0 ];
		const double a = t[ 1 ][ 0 ] - t[ 0 ][ 0 ], b = t[ 2 ][ 0 ] - t[ 0 ][ 0 ];
		const double c = t[ 1 ][ 1 ] - t[ 0 ][ 1 ], d = t[ 2 ][ 1 ] - t[ 0 ][ 1 ];
		const double flDet = a * d - b * c;
		if ( std::abs( flDet ) > 1.0e-12 )
		{
			const Point_t e1 = Subtract( corners[ 1 ], corners[ 0 ] );
			const Point_t e2 = Subtract( corners[ 2 ], corners[ 0 ] );
			face.m_AxisU = Scale( Add( Scale( e1, d ), Scale( e2, -c ) ), static_cast<double>( nStep ) / flDet );
			face.m_AxisV = Scale( Add( Scale( e1, -b ), Scale( e2, a ) ), static_cast<double>( nStep ) / flDet );
		}
	}
	Point_t centre = face.m_Bounds.GetCenter();
	for ( int j = 0; j < face.m_nHeight; j++ )
	{
		for ( int i = 0; i < face.m_nWidth; i++ )
		{
			const double u = face.m_flMinU + static_cast<double>( i * nStep );
			const double v = face.m_flMinV + static_cast<double>( j * nStep );
			double flBest = std::numeric_limits<double>::infinity();
			std::size_t nBest = 0;
			std::array<double, 3> weights{ 1.0, 0.0, 0.0 };
			for ( std::size_t t = 0; t < luxels.size(); t++ )
			{
				double flOutside = 0.0;
				const std::array<double, 3> w = LuxelWeights( luxels[ t ], u, v, flOutside );
				if ( flOutside < flBest )
				{
					flBest = flOutside;
					nBest = t;
					weights = w;
					if ( flOutside == 0.0 )
					{
						break;
					}
				}
			}
			LuxelSample_t &sample = face.m_Samples[ static_cast<std::size_t>( j ) * static_cast<std::size_t>( face.m_nWidth ) + static_cast<std::size_t>( i ) ];
			if ( luxels.empty() )
			{
				continue;
			}
			Point_t position{};
			Point_t normal{};
			for ( std::size_t k = 0; k < 3; k++ )
			{
				const MeshVertex_t &vertex = mesh.m_Vertices[ mesh.m_Indices[ face.m_Triangles[ nBest ] * 3 + k ] ];
				position = Add( position, Scale( ToPoint( vertex.m_vecPosition ), weights[ k ] ) );
				normal = Add( normal, Scale( ToPoint( vertex.m_vecNormal ), weights[ k ] ) );
			}
			if ( flBest > 0.0 )
			{
				// A luxel past the outline sits on its edge; drawn in a little, so rays from it
				// don't start inside the solid next door.
				const Point_t inward = Subtract( centre, position );
				const double flLength = Length( inward );
				if ( flLength > 1.0e-6 )
				{
					position = Add( position, Scale( inward, std::min( 0.25, flLength * 0.5 ) / flLength ) );
				}
			}
			sample.m_Position = position;
			sample.m_Normal = Length( normal ) > 1.0e-9 ? Normalized( normal ) : Point_t{ 0, 0, 1 };
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: A small hash, so each luxel turns the same set of directions by its own angle and
//          a bake comes out the same every time.
//-----------------------------------------------------------------------------
std::uint32_t Hash( std::uint32_t n )
{
	n ^= n >> 16;
	n *= 0x7feb352du;
	n ^= n >> 15;
	n *= 0x846ca68bu;
	n ^= n >> 16;
	return n;
}

// Directions spread evenly over a hemisphere around +z, more of them toward the top as the
// cosine law weights them (so averaging what they see weights it by the cosine).
std::vector<Point_t> CosineDirections( int nCount )
{
	std::vector<Point_t> dirs;
	dirs.reserve( static_cast<std::size_t>( nCount ) );
	const double flGolden = std::numbers::pi * ( 3.0 - std::sqrt( 5.0 ) );
	for ( int i = 0; i < nCount; i++ )
	{
		const double r = std::sqrt( ( static_cast<double>( i ) + 0.5 ) / static_cast<double>( nCount ) );
		const double flAngle = flGolden * static_cast<double>( i );
		const double x = r * std::cos( flAngle );
		const double y = r * std::sin( flAngle );
		dirs.push_back( { x, y, std::sqrt( std::max( 0.0, 1.0 - r * r ) ) } );
	}
	return dirs;
}

//-----------------------------------------------------------------------------
// Purpose: Two axes across a normal.
//-----------------------------------------------------------------------------
void Basis( Point_t normal, Point_t &tangent, Point_t &bitangent )
{
	const Point_t up = std::abs( normal[ 2 ] ) < 0.9 ? Point_t{ 0, 0, 1 } : Point_t{ 1, 0, 0 };
	tangent = Normalized( Cross( up, normal ) );
	bitangent = Cross( normal, tangent );
}

//-----------------------------------------------------------------------------
// Purpose: One of the hemisphere's directions around a normal, turned by an angle.
//-----------------------------------------------------------------------------
Point_t AroundNormal( Point_t local, Point_t normal, Point_t tangent, Point_t bitangent, double flCos, double flSin )
{
	const double x = local[ 0 ] * flCos - local[ 1 ] * flSin;
	const double y = local[ 0 ] * flSin + local[ 1 ] * flCos;
	return Normalized( Add( Add( Scale( tangent, x ), Scale( bitangent, y ) ), Scale( normal, local[ 2 ] ) ) );
}

using Rgb_t = std::array<float, 3>;

// Everything the passes share.
} // namespace

// A bake's tracers, kept with its result: a later bake whose faces are in the way of light
// just as they were then (the same triangles, by m_nHash) takes them as they are.
struct BakeTracers_t
{
	CTracer m_World;
	CTracer m_Sky; // the sky faces alone, for SeesSky
	std::uint64_t m_nHash = 0;
};

namespace
{

struct Bake_t
{
	const LightingOptions_t *m_pOptions = nullptr;
	std::vector<Light_t> m_Lights;
	std::vector<BakeFace_t> m_Faces;
	std::shared_ptr<const BakeTracers_t> m_pTracers;
	const CTracer *m_pTracer = nullptr; // m_pTracers' world and sky
	const CTracer *m_pSkyTracer = nullptr;
	Box_t m_SkyBounds;
	std::vector<bool> m_Unlit; // by the scene's materials: no lightmap by design
	std::vector<CLighting::BakedFace_t> m_Baked; // what was read of the map's faces, for the next bake
	std::shared_ptr<const std::vector<std::array<float, 9>>> m_pBakedTriangles;
	std::uint64_t m_nLightsHash = 0;
	std::uint64_t m_nSettingsHash = 0; // of the options a result depends on
	std::uint64_t m_nInstanceHash = 0; // of the instances' faces
	CTracer m_Changed;         // starting from a bake before: the faces that changed, as they were and as they are
	bool m_bChanged = false;   // it has any
	int m_nStep = 1;
	int m_nWidth = 0;
	int m_nHeight = 0;

	[[nodiscard]] bool IsCancelled() const { return m_pOptions->m_pCancel && m_pOptions->m_pCancel->load( std::memory_order_relaxed ); }
	void Progress( int nPercent, std::string_view szStage ) const
	{
		if ( m_pOptions->m_pfnProgress )
		{
			m_pOptions->m_pfnProgress( nPercent, szStage );
		}
	}
	[[nodiscard]] std::size_t TexelIndex( const BakeFace_t &face, int i, int j ) const
	{
		return static_cast<std::size_t>( face.m_nY + j ) * static_cast<std::size_t>( m_nWidth ) + static_cast<std::size_t>( face.m_nX + i );
	}
	// Whether a ray along dir from a point reaches a sky face first: the nearest sky along it,
	// then anything at all short of that. The second stops at the first thing in the way, which
	// is much quicker than finding the nearest of everything out to the map's edge.
	[[nodiscard]] bool SeesSky( Point_t from, Point_t dir ) const
	{
		Ray_t ray = MakeRay( from, dir, RAY_LENGTH );
		const std::optional<TraceHit_t> sky = m_pSkyTracer->Nearest( ray );
		if ( !sky )
		{
			return false;
		}
		ray.m_flMax = sky->m_flDistance * 0.9999f;
		return !m_pTracer->IsBlocked( ray );
	}
	// A face's light in a buffer at a luxel position, bilinear between its luxels.
	[[nodiscard]] Rgb_t SampleFace( const std::vector<Rgb_t> &buffer, const BakeFace_t &face, float u, float v ) const
	{
		const float x = std::clamp( ( u - face.m_flMinU ) / static_cast<float>( m_nStep ), 0.0f, static_cast<float>( face.m_nWidth - 1 ) );
		const float y = std::clamp( ( v - face.m_flMinV ) / static_cast<float>( m_nStep ), 0.0f, static_cast<float>( face.m_nHeight - 1 ) );
		const int x0 = static_cast<int>( x );
		const int y0 = static_cast<int>( y );
		const int x1 = std::min( x0 + 1, face.m_nWidth - 1 );
		const int y1 = std::min( y0 + 1, face.m_nHeight - 1 );
		const float fx = x - static_cast<float>( x0 );
		const float fy = y - static_cast<float>( y0 );
		Rgb_t out{};
		const Rgb_t &a = buffer[ TexelIndex( face, x0, y0 ) ];
		const Rgb_t &b = buffer[ TexelIndex( face, x1, y0 ) ];
		const Rgb_t &c = buffer[ TexelIndex( face, x0, y1 ) ];
		const Rgb_t &d = buffer[ TexelIndex( face, x1, y1 ) ];
		for ( std::size_t k = 0; k < 3; k++ )
		{
			out[ k ] = ( a[ k ] * ( 1.0f - fx ) + b[ k ] * fx ) * ( 1.0f - fy ) + ( c[ k ] * ( 1.0f - fx ) + d[ k ] * fx ) * fy;
		}
		return out;
	}
};

//-----------------------------------------------------------------------------
// Purpose: The light that reaches one luxel straight from the lights: each point and spot
//          light that isn't blocked, and the sun where the sky is in its direction.
//-----------------------------------------------------------------------------
Rgb_t DirectLight( const Bake_t &bake, std::span<const std::uint32_t> lights, const LuxelSample_t &sample, std::uint32_t nSeed, Rgb_t *pBounces = nullptr, bool bNamed = true, std::span<std::uint32_t> hints = {}, std::span<std::uint64_t> visibility = {}, std::span<const std::uint64_t> known = {}, std::span<const std::uint64_t> changed = {} )
{
	const auto seen = []( std::span<const std::uint64_t> bits, std::size_t n ) { return n / 64 < bits.size() && ( bits[ n / 64 ] & ( std::uint64_t{ 1 } << ( n % 64 ) ) ) != 0; };
	const auto record = [ & ]( std::size_t n ) { if ( n / 64 < visibility.size() ) visibility[ n / 64 ] |= std::uint64_t{ 1 } << ( n % 64 ); };
	Rgb_t total{};
	Rgb_t bounces{};
	const Point_t from = Add( sample.m_Position, Scale( sample.m_Normal, RAY_OFFSET ) );
	const Light_t *pCurrent = nullptr;
	const auto add = [ &total, &bounces, &pCurrent ]( CVec3 vec, double flScale ) {
		const std::array<float, 3> value{ static_cast<float>( vec.m_flX * flScale ), static_cast<float>( vec.m_flY * flScale ), static_cast<float>( vec.m_flZ * flScale ) };
		for ( std::size_t k = 0; k < 3; k++ )
		{
			total[ k ] += value[ k ];
			// Named lights' light doesn't bounce (vrad gives it a page of its own).
			bounces[ k ] += pCurrent->m_bNamed ? 0.0f : value[ k ];
		}
	};
	for ( std::size_t n = 0; n < lights.size(); n++ )
	{
		const Light_t &light = bake.m_Lights[ lights[ n ] ];
		pCurrent = &light;
		if ( light.m_bNamed && !bNamed )
		{
			continue;
		}
		const CVec3 vecLight = PointLightAt( light, sample.m_Position, sample.m_Normal );
		if ( Brightest( vecLight ) < LIGHT_THRESHOLD )
		{
			continue;
		}
		const Point_t toLight = Subtract( light.m_Origin, from );
		const double flDistance = Length( toLight );
		if ( !known.empty() && !seen( changed, n ) )
		{
			if ( !seen( known, n ) )
				continue;
		}
		else if ( flDistance > 1.0e-6 && bake.m_pTracer->IsBlocked( MakeRay( from, Scale( toLight, 1.0 / flDistance ), flDistance ), n < hints.size() ? &hints[ n ] : nullptr ) )
		{
			continue;
		}
		record( n );
		add( vecLight, 1.0 );
	}
	const double flTurn = static_cast<double>( Hash( nSeed ) ) / 4294967296.0 * 2.0 * std::numbers::pi;
	std::size_t nSunBit = lights.size();
	for ( const Light_t &light : bake.m_Lights )
	{
		const std::size_t nBit = nSunBit;
		if ( light.m_nType == LightType_t::LIGHT_TYPE_SUN )
			nSunBit += SUN_SPREAD_SAMPLES;
		pCurrent = &light;
		if ( light.m_nType == LightType_t::LIGHT_TYPE_SUN && ( bNamed || !light.m_bNamed ) )
		{
			const Point_t toSun = Scale( light.m_Direction, -1.0 );
			const double flDot = Dot( toSun, sample.m_Normal );
			if ( flDot <= 0.0 )
			{
				continue;
			}
			if ( light.m_flSunSpread <= 0.0 )
			{
				if ( !known.empty() && !seen( changed, nBit ) ? seen( known, nBit ) : bake.SeesSky( from, toSun ) )
				{
					record( nBit );
					add( light.m_vecIntensity, flDot );
				}
				continue;
			}
			// A sun with a size: rays spread over its disc, the share that see sky.
			Point_t sunTangent{}, sunBitangent{};
			Basis( toSun, sunTangent, sunBitangent );
			int nSeen = 0;
			for ( int s = 0; s < SUN_SPREAD_SAMPLES; s++ )
			{
				const double r = std::sqrt( ( s + 0.5 ) / SUN_SPREAD_SAMPLES ) * light.m_flSunSpread;
				const double a = flTurn + s * 2.399963229728653;
				const Point_t dir = Normalized( Add( toSun, Add( Scale( sunTangent, r * std::cos( a ) ), Scale( sunBitangent, r * std::sin( a ) ) ) ) );
				const bool bSeen = !known.empty() && !seen( changed, nBit + s ) ? seen( known, nBit + s ) : bake.SeesSky( from, dir );
				if ( bSeen )
				{
					nSeen++;
					record( nBit + s );
				}
			}
			add( light.m_vecIntensity, flDot * nSeen / SUN_SPREAD_SAMPLES );
		}
	}
	if ( pBounces )
	{
		*pBounces = bounces;
	}
	return total;
}

//-----------------------------------------------------------------------------
// Purpose: The sky's ambient light at a point: the share of rays over its hemisphere (weighted
//          by the cosine law) that reach a sky face.
//-----------------------------------------------------------------------------
Rgb_t SkyAmbient( const Bake_t &bake, const LuxelSample_t &sample, std::uint32_t nSeed, const std::vector<Point_t> &dirs )
{
	const auto ambient = std::ranges::find( bake.m_Lights, LightType_t::LIGHT_TYPE_SKY_AMBIENT, &Light_t::m_nType );
	if ( !sample.m_bSkyPossible || ambient == bake.m_Lights.end() || dirs.empty() || bake.m_SkyBounds.IsEmpty() )
	{
		return {};
	}
	const Point_t from = Add( sample.m_Position, Scale( sample.m_Normal, RAY_OFFSET ) );
	Point_t furthest{};
	for ( std::size_t k = 0; k < 3; k++ )
		furthest[ k ] = sample.m_Normal[ k ] >= 0.0 ? bake.m_SkyBounds.m_Maxs[ k ] : bake.m_SkyBounds.m_Mins[ k ];
	if ( Dot( Subtract( furthest, from ), sample.m_Normal ) <= 0.0 )
		return {};
	Point_t tangent{}, bitangent{};
	Basis( sample.m_Normal, tangent, bitangent );
	const double flTurn = static_cast<double>( Hash( nSeed ) ) / 4294967296.0 * 2.0 * std::numbers::pi;
	const double flCos = std::cos( flTurn );
	const double flSin = std::sin( flTurn );
	int nSeen = 0;
	for ( const Point_t &local : dirs )
	{
		nSeen += bake.SeesSky( from, AroundNormal( local, sample.m_Normal, tangent, bitangent, flCos, flSin ) ) ? 1 : 0;
	}
	const float flShare = static_cast<float>( nSeen ) / static_cast<float>( dirs.size() );
	return { ambient->m_vecIntensity.m_flX * flShare, ambient->m_vecIntensity.m_flY * flShare, ambient->m_vecIntensity.m_flZ * flShare };
}

//-----------------------------------------------------------------------------
// Purpose: The solids that block light, as the planes their faces lie in, to tell which luxels
//          are buried. The faces aren't cut where brushes meet (vbsp does that), so a wall's
//          face runs on inside the wall next to it, and a ceiling's over the tops of the walls
//          and out past them; light gathered there would bleed along the edges.
//-----------------------------------------------------------------------------
class CSolids
{
public:
	explicit CSolids( const Bake_t &bake )
	{
		std::map<std::pair<const CMapMesh *, std::uint32_t>, std::size_t> found;
		std::vector<bool> skip;
		for ( const BakeFace_t &face : bake.m_Faces )
		{
			if ( !face.m_pMesh || face.m_nFace >= face.m_pMesh->m_Faces.size() )
			{
				continue;
			}
			const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
			const auto [ it, bNew ] = found.try_emplace( { face.m_pMesh, meshFace.m_nSolid }, m_Solids.size() );
			if ( bNew )
			{
				m_Solids.emplace_back();
				skip.push_back( false );
			}
			Volume_t &solid = m_Solids[ it->second ];
			// A displacement's solid isn't one any more; a solid of faces that let light
			// through (clips, triggers) doesn't count.
			if ( meshFace.m_bDisplacement || meshFace.m_nVertexCount < 3 )
			{
				skip[ it->second ] = true;
				continue;
			}
			solid.m_bBlocks = solid.m_bBlocks || face.m_bBlocks;
			const MeshVertex_t &vertex = face.m_pMesh->m_Vertices[ meshFace.m_nFirstVertex ];
			solid.m_Planes.push_back( { ToPoint( vertex.m_vecPosition ), ToPoint( vertex.m_vecNormal ) } );
			solid.m_Bounds.Add( face.m_Bounds );
		}
		for ( std::size_t n = 0; n < m_Solids.size(); n++ )
		{
			const Volume_t &solid = m_Solids[ n ];
			if ( skip[ n ] || !solid.m_bBlocks || solid.m_Planes.size() < 4 || solid.m_Bounds.IsEmpty() )
			{
				continue;
			}
			m_Used.push_back( static_cast<std::uint32_t>( n ) );
			for ( long long x = Cell( solid.m_Bounds.m_Mins[ 0 ] ); x <= Cell( solid.m_Bounds.m_Maxs[ 0 ] ); x++ )
				for ( long long y = Cell( solid.m_Bounds.m_Mins[ 1 ] ); y <= Cell( solid.m_Bounds.m_Maxs[ 1 ] ); y++ )
					for ( long long z = Cell( solid.m_Bounds.m_Mins[ 2 ] ); z <= Cell( solid.m_Bounds.m_Maxs[ 2 ] ); z++ )
						m_Cells[ Key( x, y, z ) ].push_back( static_cast<std::uint32_t>( n ) );
		}
	}

	// Inside a solid, or on its surface (a luxel's point lies off its own face, so a point
	// on another's is where the faces meet, inside the corner).
	[[nodiscard]] bool Contains( Point_t point ) const
	{
		const auto cell = m_Cells.find( Key( Cell( point[ 0 ] ), Cell( point[ 1 ] ), Cell( point[ 2 ] ) ) );
		if ( cell == m_Cells.end() )
		{
			return false;
		}
		for ( const std::uint32_t n : cell->second )
		{
			const Volume_t &solid = m_Solids[ n ];
			if ( std::ranges::all_of( solid.m_Planes, [ & ]( const auto &plane ) { return Dot( Subtract( point, plane.first ), plane.second ) <= 0.01; } ) )
			{
				return true;
			}
		}
		return false;
	}

	// The solids Contains looks in, each its box and its planes (a point on each and its
	// normal, out), in the order they were found.
	template <typename Visit>
	void ForEachUsed( Visit &&visit ) const
	{
		for ( const std::uint32_t n : m_Used )
		{
			visit( m_Solids[ n ].m_Bounds, std::span<const std::pair<Point_t, Point_t>>{ m_Solids[ n ].m_Planes } );
		}
	}

private:
	struct Volume_t
	{
		std::vector<std::pair<Point_t, Point_t>> m_Planes; // a point on each face, and its normal (out)
		Box_t m_Bounds;
		bool m_bBlocks = false;
	};
	static constexpr double CELL = 512.0;
	[[nodiscard]] static long long Cell( double fl ) { return static_cast<long long>( std::floor( fl / CELL ) ); }
	[[nodiscard]] static std::uint64_t Key( long long x, long long y, long long z )
	{
		return ( static_cast<std::uint64_t>( x & 0x1fffff ) << 42 ) | ( static_cast<std::uint64_t>( y & 0x1fffff ) << 21 ) | static_cast<std::uint64_t>( z & 0x1fffff );
	}

	std::vector<Volume_t> m_Solids;
	std::vector<std::uint32_t> m_Used;
	std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> m_Cells;
};

//-----------------------------------------------------------------------------
// Purpose: Gives buried luxels the light of the nearest ones that aren't, a ring at a time,
//          so the edges a graphics card filters toward see the face's own light. Where a face
//          runs on under a wall (a floor through two rooms) its luxels there have neighbours on
//          both sides: the darker side wins, as a little shade at a wall's foot looks like the
//          game and light under a wall looks like a leak.
//-----------------------------------------------------------------------------
void FillBuried( const Bake_t &bake, std::vector<Rgb_t> &buffer )
{
	ParallelFor( bake.m_Faces.size(), 64, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		std::vector<std::uint8_t> known;
		std::vector<int> ring;
		std::vector<int> next;
		for ( std::size_t f = nBegin; f < nEnd; f++ )
		{
			const BakeFace_t &face = bake.m_Faces[ f ];
			if ( !face.m_bLit || face.m_bKept || face.m_bIdle || face.m_nWidth == 0 )
			{
				continue;
			}
			const int nCount = face.m_nWidth * face.m_nHeight;
			known.assign( static_cast<std::size_t>( nCount ), 0 );
			ring.clear();
			bool bAny = false;
			for ( int n = 0; n < nCount; n++ )
			{
				known[ static_cast<std::size_t>( n ) ] = face.m_Samples[ static_cast<std::size_t>( n ) ].m_bBuried ? 0 : 1;
				bAny = bAny || known[ static_cast<std::size_t>( n ) ] == 0;
			}
			if ( !bAny )
			{
				continue;
			}
			const auto neighbours = [ & ]( int n, auto &&visit ) {
				const int i = n % face.m_nWidth;
				const int j = n / face.m_nWidth;
				for ( const auto [ di, dj ] : { std::pair{ -1, 0 }, std::pair{ 1, 0 }, std::pair{ 0, -1 }, std::pair{ 0, 1 } } )
				{
					if ( i + di >= 0 && i + di < face.m_nWidth && j + dj >= 0 && j + dj < face.m_nHeight )
					{
						visit( ( j + dj ) * face.m_nWidth + i + di );
					}
				}
			};
			for ( int n = 0; n < nCount; n++ )
			{
				if ( known[ static_cast<std::size_t>( n ) ] == 0 )
				{
					bool bNext = false;
					neighbours( n, [ & ]( int m ) { bNext = bNext || known[ static_cast<std::size_t>( m ) ] != 0; } );
					if ( bNext )
					{
						ring.push_back( n );
					}
				}
			}
			while ( !ring.empty() )
			{
				next.clear();
				for ( const int n : ring )
				{
					constexpr float NONE = std::numeric_limits<float>::max();
					Rgb_t least{ NONE, NONE, NONE };
					neighbours( n, [ & ]( int m ) {
						if ( known[ static_cast<std::size_t>( m ) ] == 1 )
						{
							const Rgb_t &value = buffer[ bake.TexelIndex( face, m % face.m_nWidth, m / face.m_nWidth ) ];
							for ( std::size_t k = 0; k < 3; k++ )
							{
								least[ k ] = std::min( least[ k ], value[ k ] );
							}
						}
					} );
					Rgb_t &texel = buffer[ bake.TexelIndex( face, n % face.m_nWidth, n / face.m_nWidth ) ];
					for ( std::size_t k = 0; k < 3; k++ )
					{
						texel[ k ] = least[ k ] == NONE ? 0.0f : least[ k ];
					}
				}
				// The ring done, it lights the next.
				for ( const int n : ring )
				{
					known[ static_cast<std::size_t>( n ) ] = 1;
				}
				for ( const int n : ring )
				{
					neighbours( n, [ & ]( int m ) {
						if ( known[ static_cast<std::size_t>( m ) ] == 0 )
						{
							known[ static_cast<std::size_t>( m ) ] = 2;
							next.push_back( m );
						}
					} );
				}
				for ( const int n : next )
				{
					known[ static_cast<std::size_t>( n ) ] = 0;
				}
				std::swap( ring, next );
			}
		}
	} );
}

//-----------------------------------------------------------------------------
// Purpose: Luxels whose direct light is far from a neighbour's sit on a shadow's edge: lit again
//          as the mean of nine points across them, so the edge steps through the luxel's
//          shades (vrad's -final supersamples the same luxels) instead of the luxel's middle
//          deciding all of it.
//-----------------------------------------------------------------------------
void SmoothShadowEdges( const Bake_t &bake, const BakeFace_t &face, std::span<const std::uint64_t> visibility, std::size_t nWords, std::vector<Rgb_t> &direct, std::vector<Rgb_t> &source, std::span<const std::uint8_t> kept = {} )
{
	if ( !face.m_bLit || Length( face.m_AxisU ) <= 0.0 || Length( face.m_AxisV ) <= 0.0 )
		return;
	std::vector<Rgb_t> before( face.m_Samples.size() );
	for ( int j = 0; j < face.m_nHeight; j++ )
		for ( int i = 0; i < face.m_nWidth; i++ )
			before[ static_cast<std::size_t>( j * face.m_nWidth + i ) ] = direct[ bake.TexelIndex( face, i, j ) ];
	std::vector<std::uint64_t> changed( nWords );
	const auto bright = [ & ]( int i, int j ) {
		const Rgb_t &texel = before[ static_cast<std::size_t>( j * face.m_nWidth + i ) ];
		return std::max( { texel[ 0 ], texel[ 1 ], texel[ 2 ] } );
	};
	std::vector<std::uint32_t> hints( face.m_Lights.size(), CTracer::NO_HINT );
	for ( int j = 0; j < face.m_nHeight; j++ )
	{
		for ( int i = 0; i < face.m_nWidth; i++ )
		{
			const LuxelSample_t &sample = face.m_Samples[ static_cast<std::size_t>( j * face.m_nWidth + i ) ];
			// A luxel that keeps the light of the bake before has all of it already (its edges
			// smoothed then); nothing was traced for it here.
			if ( sample.m_bBuried || ( !kept.empty() && kept[ bake.TexelIndex( face, i, j ) ] ) )
			{
				continue;
			}
			const float flHere = bright( i, j );
			bool bEdge = false;
			std::fill( changed.begin(), changed.end(), 0 );
			const auto known = visibility.subspan( static_cast<std::size_t>( j * face.m_nWidth + i ) * nWords, nWords );
			for ( const auto [ di, dj ] : { std::pair{ -1, 0 }, std::pair{ 1, 0 }, std::pair{ 0, -1 }, std::pair{ 0, 1 } } )
			{
				const int x = i + di;
				const int y = j + dj;
				if ( x < 0 || y < 0 || x >= face.m_nWidth || y >= face.m_nHeight || face.m_Samples[ static_cast<std::size_t>( y * face.m_nWidth + x ) ].m_bBuried )
				{
					continue;
				}
				// A kept neighbour tells nothing: what it holds is all its light, bounces too, and
				// which lights reach it wasn't looked at.
				if ( !kept.empty() && kept[ bake.TexelIndex( face, x, y ) ] )
				{
					continue;
				}
				const auto there = visibility.subspan( static_cast<std::size_t>( y * face.m_nWidth + x ) * nWords, nWords );
				for ( std::size_t w = 0; w < nWords; w++ )
					changed[ w ] |= known[ w ] ^ there[ w ];
				const float flThere = bright( x, y );
				bEdge = bEdge || ( std::max( flHere, flThere ) > 2.0f && std::abs( flHere - flThere ) > 0.25f * std::max( flHere, flThere ) );
			}
			if ( !bEdge )
			{
				continue;
			}
			for ( std::size_t n = face.m_Lights.size(); n + SUN_SPREAD_SAMPLES <= nWords * 64; n += SUN_SPREAD_SAMPLES )
			{
				bool bSunChanged = false;
				for ( int s = 0; s < SUN_SPREAD_SAMPLES; s++ )
					bSunChanged = bSunChanged || ( changed[ ( n + s ) / 64 ] & ( std::uint64_t{ 1 } << ( ( n + s ) % 64 ) ) );
				if ( bSunChanged )
					for ( int s = 0; s < SUN_SPREAD_SAMPLES; s++ )
						changed[ ( n + s ) / 64 ] |= std::uint64_t{ 1 } << ( ( n + s ) % 64 );
			}
			const std::size_t nTexel = bake.TexelIndex( face, i, j );
			Rgb_t total{};
			Rgb_t bounces{};
			for ( int b = -1; b <= 1; b++ )
			{
				for ( int a = -1; a <= 1; a++ )
				{
					// The middle is the luxel's own light, already worked out.
					if ( a == 0 && b == 0 )
					{
						for ( std::size_t k = 0; k < 3; k++ )
						{
							total[ k ] += before[ static_cast<std::size_t>( j * face.m_nWidth + i ) ][ k ] / 9.0f;
							bounces[ k ] += source[ nTexel ][ k ] / 9.0f;
						}
						continue;
					}
					LuxelSample_t at = sample;
					at.m_Position = Add( sample.m_Position, Add( Scale( face.m_AxisU, a / 3.0 ), Scale( face.m_AxisV, b / 3.0 ) ) );
					Rgb_t bounce{};
					const Rgb_t light = DirectLight( bake, face.m_Lights, at, static_cast<std::uint32_t>( nTexel * 9 + static_cast<std::size_t>( ( b + 1 ) * 3 + a + 1 ) ), &bounce, true, hints, {}, known, changed );
					for ( std::size_t k = 0; k < 3; k++ )
					{
						total[ k ] += light[ k ] / 9.0f;
						bounces[ k ] += bounce[ k ] / 9.0f;
					}
				}
			}
			direct[ nTexel ] = total;
			source[ nTexel ] = bounces;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: Whether a luxel and another of its face are on the same side of every solid that
//          its face runs on under: no buried luxel on the line between them.
//-----------------------------------------------------------------------------
bool Reaches( const BakeFace_t &face, int i, int j, std::array<int, 2> to )
{
	const int nSteps = std::max( std::abs( to[ 0 ] - i ), std::abs( to[ 1 ] - j ) );
	for ( int n = 1; n < nSteps; n++ )
	{
		const int x = i + static_cast<int>( std::lround( static_cast<double>( ( to[ 0 ] - i ) * n ) / nSteps ) );
		const int y = j + static_cast<int>( std::lround( static_cast<double>( ( to[ 1 ] - j ) * n ) / nSteps ) );
		if ( face.m_Samples[ static_cast<std::size_t>( y * face.m_nWidth + x ) ].m_bBuried )
		{
			return false;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Light that changes slowly across a face, gathered on every nSpacing-th luxel (and the
//          last row and column) by gather(sample, seed), each averaged with the gathers up to
//          nBlur steps around it, then smoothed back over every luxel between the four gathered
//          around it, and added to out.
//-----------------------------------------------------------------------------
template <typename Gather>
void GatherSparse( const Bake_t &bake, int nSpacing, int nBlur, std::vector<Rgb_t> &out, Gather &&gather, const std::vector<std::uint8_t> *pSkip = nullptr )
{
	ParallelFor( bake.m_Faces.size(), 16, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		std::vector<Rgb_t> coarse;
		std::vector<Rgb_t> blurred;
		std::vector<bool> valid;
		std::vector<std::array<int, 2>> where; // the luxel each gather was made at
		std::vector<std::uint8_t> wanted;      // with pSkip: the gathers some luxel that isn't skipped takes from
		std::vector<std::uint8_t> spread;
		for ( std::size_t f = nBegin; f < nEnd && !bake.IsCancelled(); f++ )
		{
			const BakeFace_t &face = bake.m_Faces[ f ];
			if ( !face.m_bLit || face.m_bKept || face.m_bIdle )
			{
				continue;
			}
			// A face no wider than the spacing gets one gather across, in its middle.
			const auto count = [ nSpacing ]( int nSize ) { return nSize <= nSpacing ? 1 : ( nSize - 1 + nSpacing - 1 ) / nSpacing + 1; };
			const int nCoarseW = count( face.m_nWidth );
			const int nCoarseH = count( face.m_nHeight );
			const auto at = [ nSpacing ]( int n, int nSize ) { return nSize <= nSpacing ? nSize / 2 : std::min( n * nSpacing, nSize - 1 ); };
			coarse.assign( static_cast<std::size_t>( nCoarseW * nCoarseH ), Rgb_t{} );
			valid.assign( coarse.size(), false );
			where.assign( coarse.size(), {} );
			if ( pSkip )
			{
				// The gathers around each luxel that isn't skipped, and those averaged into them.
				wanted.assign( coarse.size(), 0 );
				for ( int j = 0; j < face.m_nHeight; j++ )
				{
					for ( int i = 0; i < face.m_nWidth; i++ )
					{
						if ( ( *pSkip )[ bake.TexelIndex( face, i, j ) ] )
						{
							continue;
						}
						const int ci0 = std::min( i / nSpacing, nCoarseW - 1 );
						const int cj0 = std::min( j / nSpacing, nCoarseH - 1 );
						for ( const int cj : { cj0, std::min( cj0 + 1, nCoarseH - 1 ) } )
						{
							for ( const int ci : { ci0, std::min( ci0 + 1, nCoarseW - 1 ) } )
							{
								wanted[ static_cast<std::size_t>( cj * nCoarseW + ci ) ] = 1;
							}
						}
					}
				}
				if ( nBlur > 0 )
				{
					spread = wanted;
					for ( int cj = 0; cj < nCoarseH; cj++ )
					{
						for ( int ci = 0; ci < nCoarseW; ci++ )
						{
							if ( !wanted[ static_cast<std::size_t>( cj * nCoarseW + ci ) ] )
							{
								continue;
							}
							for ( int nj = std::max( cj - nBlur, 0 ); nj <= std::min( cj + nBlur, nCoarseH - 1 ); nj++ )
							{
								for ( int ni = std::max( ci - nBlur, 0 ); ni <= std::min( ci + nBlur, nCoarseW - 1 ); ni++ )
								{
									spread[ static_cast<std::size_t>( nj * nCoarseW + ni ) ] = 1;
								}
							}
						}
					}
					std::swap( wanted, spread );
				}
			}
			for ( int cj = 0; cj < nCoarseH; cj++ )
			{
				for ( int ci = 0; ci < nCoarseW; ci++ )
				{
					if ( pSkip && !wanted[ static_cast<std::size_t>( cj * nCoarseW + ci ) ] )
					{
						continue;
					}
					// A buried point gathers from where it can't be seen: the nearest luxel of its
					// cell that isn't buried stands in, or none.
					const int i0 = at( ci, face.m_nWidth );
					const int j0 = at( cj, face.m_nHeight );
					int nBest = -1;
					int nBestDistance = std::numeric_limits<int>::max();
					for ( int dj = -nSpacing / 2; dj <= nSpacing / 2; dj++ )
					{
						for ( int di = -nSpacing / 2; di <= nSpacing / 2; di++ )
						{
							const int i = i0 + di;
							const int j = j0 + dj;
							const int nDistance = di * di + dj * dj;
							if ( i < 0 || j < 0 || i >= face.m_nWidth || j >= face.m_nHeight || nDistance >= nBestDistance || face.m_Samples[ static_cast<std::size_t>( j * face.m_nWidth + i ) ].m_bBuried )
							{
								continue;
							}
							nBest = j * face.m_nWidth + i;
							nBestDistance = nDistance;
						}
					}
					if ( nBest < 0 )
					{
						continue;
					}
					const int i = nBest % face.m_nWidth;
					const int j = nBest / face.m_nWidth;
					coarse[ static_cast<std::size_t>( cj * nCoarseW + ci ) ] = gather( face.m_Samples[ static_cast<std::size_t>( nBest ) ], static_cast<std::uint32_t>( bake.TexelIndex( face, i, j ) ) );
					valid[ static_cast<std::size_t>( cj * nCoarseW + ci ) ] = true;
					where[ static_cast<std::size_t>( cj * nCoarseW + ci ) ] = { i, j };
				}
			}
			// A few dozen rays leave each gather noticeably off when a small bright patch is in
			// or out of view; spread over the luxels between gathers, that shows as blotches.
			// Light that changes this slowly loses nothing averaged over its neighbours.
			if ( nBlur > 0 )
			{
				blurred = coarse;
				for ( int cj = 0; cj < nCoarseH; cj++ )
				{
					for ( int ci = 0; ci < nCoarseW; ci++ )
					{
						const std::size_t c = static_cast<std::size_t>( cj * nCoarseW + ci );
						if ( !valid[ c ] )
						{
							continue;
						}
						Rgb_t sum{};
						int nCount = 0;
						for ( int nj = std::max( cj - nBlur, 0 ); nj <= std::min( cj + nBlur, nCoarseH - 1 ); nj++ )
						{
							for ( int ni = std::max( ci - nBlur, 0 ); ni <= std::min( ci + nBlur, nCoarseW - 1 ); ni++ )
							{
								const std::size_t n = static_cast<std::size_t>( nj * nCoarseW + ni );
								if ( !valid[ n ] || ( n != c && !Reaches( face, where[ c ][ 0 ], where[ c ][ 1 ], where[ n ] ) ) )
								{
									continue;
								}
								for ( std::size_t k = 0; k < 3; k++ )
								{
									sum[ k ] += coarse[ n ][ k ];
								}
								nCount++;
							}
						}
						for ( std::size_t k = 0; k < 3; k++ )
						{
							blurred[ c ][ k ] = sum[ k ] / static_cast<float>( nCount );
						}
					}
				}
				std::swap( coarse, blurred );
			}
			for ( int j = 0; j < face.m_nHeight; j++ )
			{
				const int cj0 = std::min( j / nSpacing, nCoarseH - 1 );
				const int cj1 = std::min( cj0 + 1, nCoarseH - 1 );
				const int j0 = at( cj0, face.m_nHeight );
				const int j1 = at( cj1, face.m_nHeight );
				const float ty = j1 > j0 ? static_cast<float>( j - j0 ) / static_cast<float>( j1 - j0 ) : 0.0f;
				for ( int i = 0; i < face.m_nWidth; i++ )
				{
					const int ci0 = std::min( i / nSpacing, nCoarseW - 1 );
					const int ci1 = std::min( ci0 + 1, nCoarseW - 1 );
					const int i0 = at( ci0, face.m_nWidth );
					const int i1 = at( ci1, face.m_nWidth );
					const float tx = i1 > i0 ? static_cast<float>( i - i0 ) / static_cast<float>( i1 - i0 ) : 0.0f;
					if ( pSkip && ( *pSkip )[ bake.TexelIndex( face, i, j ) ] )
					{
						continue;
					}
					// Between the gathers around it that weren't buried (buried luxels are filled
					// from their neighbours afterwards, FillBuried).
					const std::array<std::size_t, 4> corners{ static_cast<std::size_t>( cj0 * nCoarseW + ci0 ), static_cast<std::size_t>( cj0 * nCoarseW + ci1 ), static_cast<std::size_t>( cj1 * nCoarseW + ci0 ), static_cast<std::size_t>( cj1 * nCoarseW + ci1 ) };
					const std::array<float, 4> weights{ ( 1.0f - tx ) * ( 1.0f - ty ), tx * ( 1.0f - ty ), ( 1.0f - tx ) * ty, tx * ty };
					Rgb_t sum{};
					float flWeight = 0.0f;
					for ( std::size_t n = 0; n < 4; n++ )
					{
						if ( valid[ corners[ n ] ] && Reaches( face, i, j, where[ corners[ n ] ] ) )
						{
							for ( std::size_t k = 0; k < 3; k++ )
							{
								sum[ k ] += coarse[ corners[ n ] ][ k ] * weights[ n ];
							}
							flWeight += weights[ n ];
						}
					}
					const LuxelSample_t &sample = face.m_Samples[ static_cast<std::size_t>( j * face.m_nWidth + i ) ];
					if ( flWeight <= 1.0e-6f )
					{
						// Walled off from every gather around it: one of its own.
						if ( !sample.m_bBuried )
						{
							const std::size_t nTexel = bake.TexelIndex( face, i, j );
							const Rgb_t own = gather( sample, static_cast<std::uint32_t>( nTexel ) );
							for ( std::size_t k = 0; k < 3; k++ )
							{
								out[ nTexel ][ k ] += own[ k ];
							}
						}
						continue;
					}
					Rgb_t &texel = out[ bake.TexelIndex( face, i, j ) ];
					for ( std::size_t k = 0; k < 3; k++ )
					{
						texel[ k ] += sum[ k ] / flWeight;
					}
				}
			}
		}
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The light one bounce brings to a point: rays over its hemisphere, each adding what
//          the face it meets reflects of the light that face holds in last.
//-----------------------------------------------------------------------------
Rgb_t GatherBounce( const Bake_t &bake, const std::vector<Rgb_t> &last, const LuxelSample_t &sample, std::uint32_t nSeed, const std::vector<Point_t> &dirs )
{
	Rgb_t total{};
	const Point_t from = Add( sample.m_Position, Scale( sample.m_Normal, RAY_OFFSET ) );
	Point_t tangent{}, bitangent{};
	Basis( sample.m_Normal, tangent, bitangent );
	const double flTurn = static_cast<double>( Hash( nSeed ) ) / 4294967296.0 * 2.0 * std::numbers::pi;
	const double flCos = std::cos( flTurn );
	const double flSin = std::sin( flTurn );
	for ( const Point_t &local : dirs )
	{
		const std::optional<TraceHit_t> hit = bake.m_pTracer->Nearest( MakeRay( from, AroundNormal( local, sample.m_Normal, tangent, bitangent, flCos, flSin ), RAY_LENGTH ) );
		if ( !hit || !hit->m_bFront )
		{
			continue;
		}
		const TraceTriangle_t &triangle = bake.m_pTracer->GetTriangle( hit->m_nTriangle );
		const BakeFace_t &face = bake.m_Faces[ triangle.m_nFace ];
		if ( !face.m_bLit || face.m_nWidth == 0 )
		{
			continue;
		}
		const float w0 = 1.0f - hit->m_flU - hit->m_flV;
		const float u = triangle.m_Luxels[ 0 ][ 0 ] * w0 + triangle.m_Luxels[ 1 ][ 0 ] * hit->m_flU + triangle.m_Luxels[ 2 ][ 0 ] * hit->m_flV;
		const float v = triangle.m_Luxels[ 0 ][ 1 ] * w0 + triangle.m_Luxels[ 1 ][ 1 ] * hit->m_flU + triangle.m_Luxels[ 2 ][ 1 ] * hit->m_flV;
		const Rgb_t there = bake.SampleFace( last, face, u, v );
		total[ 0 ] += there[ 0 ] * face.m_vecReflectivity.m_flX;
		total[ 1 ] += there[ 1 ] * face.m_vecReflectivity.m_flY;
		total[ 2 ] += there[ 2 ] * face.m_vecReflectivity.m_flZ;
	}
	const float flShare = dirs.empty() ? 0.0f : 1.0f / static_cast<float>( dirs.size() );
	return { total[ 0 ] * flShare, total[ 1 ] * flShare, total[ 2 ] * flShare };
}

//-----------------------------------------------------------------------------
// Purpose: The faces to light, from the map's solids as they stand and the instances' mesh.
//          Blocking follows vrad: the world's opaque solids (func_detail is the world's to
//          vrad) and brush entities with vrad_brush_cast_shadows; displacements too.
//-----------------------------------------------------------------------------
void CollectFaces( const CScene &scene, const CMapMesh &live, std::span<const LightMaterial_t> materials, Bake_t &bake )
{
	const auto add = [ & ]( const CMapMesh &mesh, bool bInstance ) {
		std::vector<std::vector<std::uint32_t>> triangles( mesh.m_Faces.size() );
		for ( std::size_t t = 0; t < mesh.m_TriangleFaces.size(); t++ )
		{
			triangles[ mesh.m_TriangleFaces[ t ] ].push_back( static_cast<std::uint32_t>( t ) );
		}
		for ( std::size_t f = 0; f < mesh.m_Faces.size(); f++ )
		{
			const MeshFace_t &meshFace = mesh.m_Faces[ f ];
			BakeFace_t face;
			face.m_pMesh = &mesh;
			face.m_nFace = static_cast<std::uint32_t>( f );
			face.m_bInstance = bInstance;
			face.m_nMaterial = meshFace.m_nMaterial;
			const LightMaterial_t material = meshFace.m_nMaterial < materials.size() ? materials[ meshFace.m_nMaterial ] : LightMaterial_t{};
			face.m_bLit = material.m_bLit;
			face.m_bSky = material.m_bSky;
			face.m_vecReflectivity = material.m_vecReflectivity;
			bool bCasts = true;
			// _minlight: the world's for its solids and those vbsp folds into it, else the entity's.
			const Entity_t *pMinLightFrom = &scene.m_Map.m_World;
			if ( !bInstance && meshFace.m_nSolid < scene.m_Map.m_Solids.size() )
			{
				const Solid_t &solid = std::as_const( scene.m_Map.m_Solids )[ meshFace.m_nSolid ];
				const int nEntity = solid.m_nEntity;
				if ( nEntity >= 0 && static_cast<std::size_t>( nEntity ) < scene.m_Map.m_Entities.size() )
				{
					const Entity_t &entity = std::as_const( scene.m_Map.m_Entities )[ static_cast<std::size_t>( nEntity ) ];
					// vbsp folds these into the world, so they block light in the game.
					const std::string_view szClass = entity.GetClassname();
					const bool bFolded = szClass.starts_with( "func_detail" ) || szClass == "func_group" || szClass == "func_nobevel";
					bCasts = bFolded || KeyNumber( entity, "vrad_brush_cast_shadows" ) != 0.0;
					pMinLightFrom = bFolded ? &scene.m_Map.m_World : &entity;
				}
				if ( meshFace.m_nSide < solid.m_Sides.size() )
				{
					const Side_t &side = solid.m_Sides[ meshFace.m_nSide ];
					face.m_TexelsPerUnit = { 1.0 / std::max( std::abs( side.m_UAxis.m_flScale ), 1.0e-6 ), 1.0 / std::max( std::abs( side.m_VAxis.m_flScale ), 1.0e-6 ) };
				}
			}
			face.m_flMinLight = static_cast<float>( std::max( 0.0, KeyNumber( *pMinLightFrom, "_minlight" ) ) * 128.0 );
			face.m_bBlocks = material.m_bBlocks && bCasts;
			face.m_Triangles = std::move( triangles[ f ] );
			for ( std::uint32_t v = 0; v < meshFace.m_nVertexCount; v++ )
			{
				const MeshVertex_t &vertex = mesh.m_Vertices[ meshFace.m_nFirstVertex + v ];
				face.m_Bounds.Add( ToPoint( vertex.m_vecPosition ) );
				if ( v == 0 )
				{
					face.m_flMinU = face.m_flMaxU = vertex.m_Luxel[ 0 ];
					face.m_flMinV = face.m_flMaxV = vertex.m_Luxel[ 1 ];
				}
				face.m_flMinU = std::min( face.m_flMinU, vertex.m_Luxel[ 0 ] );
				face.m_flMaxU = std::max( face.m_flMaxU, vertex.m_Luxel[ 0 ] );
				face.m_flMinV = std::min( face.m_flMinV, vertex.m_Luxel[ 1 ] );
				face.m_flMaxV = std::max( face.m_flMaxV, vertex.m_Luxel[ 1 ] );
			}
			if ( meshFace.m_nVertexCount > 0 && !meshFace.m_bDisplacement )
			{
				const MeshVertex_t &first = mesh.m_Vertices[ meshFace.m_nFirstVertex ];
				const Point_t normal = ToPoint( first.m_vecNormal );
				face.m_Plane = Plane_t{ normal, Dot( normal, ToPoint( first.m_vecPosition ) ) };
			}
			face.m_flMinU = std::floor( face.m_flMinU );
			face.m_flMinV = std::floor( face.m_flMinV );
			if ( !face.m_bLit && !face.m_bBlocks )
			{
				continue;
			}
			bake.m_Faces.push_back( std::move( face ) );
		}
	};
	add( live, false );
	add( scene.GetInstanceMesh(), true );
}

//-----------------------------------------------------------------------------
// Purpose: Rows of rectangles, tallest first, in an atlas as wide as asked; false when it would
//          be taller than nMaxHeight.
//-----------------------------------------------------------------------------
bool PackAtlas( std::vector<BakeFace_t> &faces, int nStep, int nWidth, int nMaxHeight, int &nHeight )
{
	std::vector<std::size_t> order;
	for ( std::size_t i = 0; i < faces.size(); i++ )
	{
		if ( faces[ i ].m_bLit )
		{
			faces[ i ].m_nWidth = LuxelSpan( faces[ i ].m_flMinU, faces[ i ].m_flMaxU, nStep );
			faces[ i ].m_nHeight = LuxelSpan( faces[ i ].m_flMinV, faces[ i ].m_flMaxV, nStep );
			if ( faces[ i ].m_nWidth > nWidth || faces[ i ].m_nHeight > nMaxHeight )
			{
				return false;
			}
			order.push_back( i );
		}
	}
	std::ranges::sort( order, [ & ]( std::size_t a, std::size_t b ) { return faces[ a ].m_nHeight != faces[ b ].m_nHeight ? faces[ a ].m_nHeight > faces[ b ].m_nHeight : a < b; } );
	int x = 0;
	int y = 0;
	int nRow = 0;
	for ( const std::size_t i : order )
	{
		BakeFace_t &face = faces[ i ];
		if ( x + face.m_nWidth > nWidth )
		{
			y += nRow;
			x = 0;
			nRow = 0;
		}
		face.m_nX = x;
		face.m_nY = y;
		x += face.m_nWidth;
		nRow = std::max( nRow, face.m_nHeight );
		if ( y + nRow > nMaxHeight )
		{
			return false;
		}
	}
	nHeight = std::max( 1, y + nRow );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Whether a box is where the bake lights (all of the map, or within its radius).
//-----------------------------------------------------------------------------
bool InRadius( const LightingOptions_t &options, const Box_t &bounds )
{
	if ( options.m_flRadius <= 0.0 )
	{
		return true;
	}
	double flOutside = 0.0;
	for ( std::size_t k = 0; k < 3; k++ )
	{
		const double flGap = std::max( { bounds.m_Mins[ k ] - options.m_Centre[ k ], 0.0, options.m_Centre[ k ] - bounds.m_Maxs[ k ] } );
		flOutside += flGap * flGap;
	}
	return flOutside <= options.m_flRadius * options.m_flRadius;
}

//-----------------------------------------------------------------------------
// Purpose: The point and spot lights that may reach a box.
//-----------------------------------------------------------------------------
std::vector<std::uint32_t> LightsReaching( const Bake_t &bake, const Box_t &bounds )
{
	std::vector<std::uint32_t> lights;
	for ( std::uint32_t l = 0; l < bake.m_Lights.size(); l++ )
	{
		const Light_t &light = bake.m_Lights[ l ];
		if ( light.m_nType != LightType_t::LIGHT_TYPE_POINT && light.m_nType != LightType_t::LIGHT_TYPE_SPOT && light.m_nType != LightType_t::LIGHT_TYPE_SURFACE )
		{
			continue;
		}
		double flOutside = 0.0;
		for ( std::size_t k = 0; k < 3; k++ )
		{
			const double flGap = std::max( { bounds.m_Mins[ k ] - light.m_Origin[ k ], 0.0, light.m_Origin[ k ] - bounds.m_Maxs[ k ] } );
			flOutside += flGap * flGap;
		}
		if ( flOutside <= light.m_flReach * light.m_flReach )
		{
			lights.push_back( l );
		}
	}
	return lights;
}

//-----------------------------------------------------------------------------
// Purpose: All the light at a point facing a way, as a face's luxel there would get it: straight
//          from the lights, the sky's ambient, and one gather of what the faces around hold in
//          total (which has every bounce in it).
//-----------------------------------------------------------------------------
Rgb_t LightPoint( const Bake_t &bake, const std::vector<Rgb_t> &total, std::span<const std::uint32_t> lights, const LuxelSample_t &sample, std::uint32_t nSeed, const std::vector<Point_t> &skyDirs, const std::vector<Point_t> &bounceDirs )
{
	Rgb_t light = DirectLight( bake, lights, sample, nSeed );
	const Rgb_t sky = SkyAmbient( bake, sample, nSeed, skyDirs );
	const Rgb_t bounced = GatherBounce( bake, total, sample, nSeed ^ 0x51ed270bu, bounceDirs );
	for ( std::size_t k = 0; k < 3; k++ )
	{
		light[ k ] += sky[ k ] + bounced[ k ];
	}
	return light;
}

//-----------------------------------------------------------------------------
// Purpose: Each prop's vertices lit where they are, facing their normals (vrad's static prop
//          lighting does much the same per vertex).
//-----------------------------------------------------------------------------
std::vector<LightVertex_t> LightPropVertices( const Bake_t &bake, const std::vector<Rgb_t> &total, const CMapMesh &mesh )
{
	std::vector<LightVertex_t> out( mesh.m_Vertices.size(), LIGHT_VERTEX_NONE );
	const std::vector<Point_t> skyDirs = CosineDirections( 16 );
	const std::vector<Point_t> bounceDirs = CosineDirections( 12 );
	// Vertices close together and facing about the same way share a sample: direct light (its
	// shadows sharp) every 8 units, the sky's and bounced light (soft) every 32. Models repeat
	// vertices along their seams and pack many into a few units, and light hardly changes there.
	struct Clusters_t
	{
		double m_flCell = 8.0;
		std::unordered_map<std::uint64_t, std::uint32_t> m_Index;
		std::vector<Point_t> m_Positions;
		std::vector<Point_t> m_Normals;
		std::vector<std::uint32_t> m_Counts;
		std::vector<std::uint32_t> m_OfVertex;
	};
	std::array<Clusters_t, 2> clusters;
	clusters[ 1 ].m_flCell = 32.0;
	for ( Clusters_t &set : clusters )
	{
		set.m_OfVertex.resize( mesh.m_Vertices.size() );
	}
	for ( std::size_t v = 0; v < mesh.m_Vertices.size(); v++ )
	{
		const MeshVertex_t &vertex = mesh.m_Vertices[ v ];
		const Point_t position = ToPoint( vertex.m_vecPosition );
		Point_t normal = ToPoint( vertex.m_vecNormal );
		normal = Length( normal ) > 1.0e-6 ? Normalized( normal ) : Point_t{ 0, 0, 1 };
		for ( Clusters_t &set : clusters )
		{
			std::uint64_t nKey = 0;
			for ( std::size_t k = 0; k < 3; k++ )
			{
				nKey = nKey * 0x10000u + ( static_cast<std::uint64_t>( static_cast<std::int64_t>( std::floor( position[ k ] / set.m_flCell ) ) ) & 0xffffu );
			}
			for ( std::size_t k = 0; k < 3; k++ )
			{
				// The normal in one of 5 steps a component: about 30 degrees apart.
				nKey = nKey * 5u + static_cast<std::uint64_t>( std::lround( ( normal[ k ] + 1.0 ) * 2.0 ) );
			}
			const auto [ it, bNew ] = set.m_Index.try_emplace( nKey, static_cast<std::uint32_t>( set.m_Positions.size() ) );
			if ( bNew )
			{
				set.m_Positions.push_back( {} );
				set.m_Normals.push_back( {} );
				set.m_Counts.push_back( 0 );
			}
			const std::uint32_t nCluster = it->second;
			set.m_Positions[ nCluster ] = Add( set.m_Positions[ nCluster ], position );
			set.m_Normals[ nCluster ] = Add( set.m_Normals[ nCluster ], normal );
			set.m_Counts[ nCluster ]++;
			set.m_OfVertex[ v ] = nCluster;
		}
	}
	auto sampleOf = []( const Clusters_t &set, std::size_t c ) {
		const Point_t normal = set.m_Normals[ c ];
		return LuxelSample_t{ Scale( set.m_Positions[ c ], 1.0 / set.m_Counts[ c ] ), Length( normal ) > 1.0e-6 ? Normalized( normal ) : Point_t{ 0, 0, 1 } };
	};
	auto outside = [ & ]( const Clusters_t &set, std::size_t c ) {
		Box_t at;
		at.Add( Scale( set.m_Positions[ c ], 1.0 / set.m_Counts[ c ] ) );
		return !InRadius( *bake.m_pOptions, at );
	};
	// Only occupied cells need light lists; large or unbounded reaches never fill empty space.
	using Cell_t = std::array<int, 3>;
	std::map<Cell_t, std::vector<std::size_t>> cells;
	constexpr double CELL_SIZE = 128.0;
	for ( std::size_t c = 0; c < clusters[ 0 ].m_Positions.size(); c++ )
	{
		const Point_t position = sampleOf( clusters[ 0 ], c ).m_Position;
		Cell_t cell{};
		for ( std::size_t k = 0; k < 3; k++ )
			cell[ k ] = static_cast<int>( std::floor( position[ k ] / CELL_SIZE ) );
		cells[ cell ].push_back( c );
	}
	std::vector<std::vector<std::uint32_t>> cellLights;
	std::vector<std::pair<std::size_t, std::size_t>> ordered;
	for ( const auto &[ cell, members ] : cells )
	{
		Box_t box;
		for ( std::size_t k = 0; k < 3; k++ )
		{
			box.m_Mins[ k ] = cell[ k ] * CELL_SIZE;
			box.m_Maxs[ k ] = ( cell[ k ] + 1 ) * CELL_SIZE;
		}
		const std::size_t nCell = cellLights.size();
		cellLights.push_back( LightsReaching( bake, box ) );
		for ( std::size_t c : members )
			ordered.emplace_back( nCell, c );
	}
	std::vector<Rgb_t> direct( clusters[ 0 ].m_Positions.size() );
	ParallelFor( ordered.size(), 64, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		std::vector<std::uint32_t> hints( bake.m_Lights.size(), CTracer::NO_HINT );
		std::vector<std::uint32_t> localHints;
		for ( std::size_t n = nBegin; n < nEnd && !bake.IsCancelled(); n++ )
		{
			const auto [ nCell, c ] = ordered[ n ];
			if ( !outside( clusters[ 0 ], c ) )
			{
				const auto &lights = cellLights[ nCell ];
				localHints.resize( lights.size() );
				for ( std::size_t l = 0; l < lights.size(); l++ )
					localHints[ l ] = hints[ lights[ l ] ];
				// Seeds follow the original cluster index, so scheduling cannot change sun noise.
				direct[ c ] = DirectLight( bake, lights, sampleOf( clusters[ 0 ], c ), static_cast<std::uint32_t>( c ) * 2654435761u, nullptr, false, localHints );
				for ( std::size_t l = 0; l < lights.size(); l++ )
					hints[ lights[ l ] ] = localHints[ l ];
			}
		}
	} );
	std::vector<Rgb_t> soft( clusters[ 1 ].m_Positions.size() );
	ParallelFor( soft.size(), 16, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		for ( std::size_t c = nBegin; c < nEnd && !bake.IsCancelled(); c++ )
		{
			if ( outside( clusters[ 1 ], c ) )
			{
				continue;
			}
			const LuxelSample_t sample = sampleOf( clusters[ 1 ], c );
			const std::uint32_t nSeed = static_cast<std::uint32_t>( c ) * 2654435761u;
			const Rgb_t sky = SkyAmbient( bake, sample, nSeed, skyDirs );
			const Rgb_t bounced = GatherBounce( bake, total, sample, nSeed ^ 0x51ed270bu, bounceDirs );
			soft[ c ] = { sky[ 0 ] + bounced[ 0 ], sky[ 1 ] + bounced[ 1 ], sky[ 2 ] + bounced[ 2 ] };
		}
	} );
	for ( std::size_t v = 0; v < out.size(); v++ )
	{
		if ( outside( clusters[ 0 ], clusters[ 0 ].m_OfVertex[ v ] ) )
		{
			continue;
		}
		const Rgb_t &a = direct[ clusters[ 0 ].m_OfVertex[ v ] ];
		const Rgb_t &b = soft[ clusters[ 1 ].m_OfVertex[ v ] ];
		out[ v ] = { ( a[ 0 ] + b[ 0 ] ) / 255.0f, ( a[ 1 ] + b[ 1 ] ) / 255.0f, ( a[ 2 ] + b[ 2 ] ) / 255.0f, LIGHT_KIND_VERTEX };
	}
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: Overlays and decals take the light of the face they lie on, from its lightmap, so
//          a shadow's edge crosses them as it crosses the face. Each triangle finds its face
//          below its middle; on a flat face its corners' luxels follow the face's (they are
//          linear across its plane), clamped to the face's luxels. Elsewhere (a displacement,
//          or no face found) each corner takes the light where it is.
//-----------------------------------------------------------------------------
std::vector<LightVertex_t> LightOverlayVertices( const Bake_t &bake, const CTracer &surfaces, const std::vector<Rgb_t> &total, const CMapMesh &mesh )
{
	std::vector<LightVertex_t> out( mesh.m_Vertices.size(), LIGHT_VERTEX_NONE );
	const float flStep = static_cast<float>( bake.m_nStep );
	auto down = [ & ]( Point_t at, Point_t normal ) { return surfaces.Nearest( MakeRay( Add( at, Scale( normal, 2.0 ) ), Scale( normal, -1.0 ), 6.0 ) ); };
	auto luxelOf = []( const TraceTriangle_t &triangle, Point_t p ) {
		// Barycentric weights of p in the triangle's plane (outside it too).
		const Point_t v0{ triangle.m_V0[ 0 ], triangle.m_V0[ 1 ], triangle.m_V0[ 2 ] };
		const Point_t e1{ triangle.m_E1[ 0 ], triangle.m_E1[ 1 ], triangle.m_E1[ 2 ] };
		const Point_t e2{ triangle.m_E2[ 0 ], triangle.m_E2[ 1 ], triangle.m_E2[ 2 ] };
		const Point_t d = Subtract( p, v0 );
		const double a = Dot( e1, e1 ), b = Dot( e1, e2 ), c = Dot( e2, e2 ), d1 = Dot( d, e1 ), d2 = Dot( d, e2 );
		const double flDet = a * c - b * b;
		const double u = flDet != 0.0 ? ( c * d1 - b * d2 ) / flDet : 0.0;
		const double v = flDet != 0.0 ? ( a * d2 - b * d1 ) / flDet : 0.0;
		const double w = 1.0 - u - v;
		return std::array<float, 2>{ static_cast<float>( triangle.m_Luxels[ 0 ][ 0 ] * w + triangle.m_Luxels[ 1 ][ 0 ] * u + triangle.m_Luxels[ 2 ][ 0 ] * v ), static_cast<float>( triangle.m_Luxels[ 0 ][ 1 ] * w + triangle.m_Luxels[ 1 ][ 1 ] * u + triangle.m_Luxels[ 2 ][ 1 ] * v ) };
	};
	auto lightHere = [ & ]( Point_t at, Point_t normal ) -> LightVertex_t {
		if ( const auto hit = down( at, normal ) )
		{
			const TraceTriangle_t &triangle = surfaces.GetTriangle( hit->m_nTriangle );
			const BakeFace_t &face = bake.m_Faces[ triangle.m_nFace ];
			const std::array<float, 2> luxel = luxelOf( triangle, Add( Add( at, Scale( normal, 2.0 ) ), Scale( normal, -hit->m_flDistance ) ) );
			const Rgb_t light = bake.SampleFace( total, face, luxel[ 0 ], luxel[ 1 ] );
			return { light[ 0 ] / 255.0f, light[ 1 ] / 255.0f, light[ 2 ] / 255.0f, LIGHT_KIND_VERTEX };
		}
		return LIGHT_VERTEX_NONE;
	};
	const std::size_t nTriangles = mesh.m_Indices.size() / 3;
	ParallelFor( nTriangles, 64, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		for ( std::size_t t = nBegin; t < nEnd && !bake.IsCancelled(); t++ )
		{
			std::array<Point_t, 3> corners;
			std::array<std::uint32_t, 3> indices{};
			Point_t centre{};
			for ( std::size_t k = 0; k < 3; k++ )
			{
				indices[ k ] = mesh.m_Indices[ t * 3 + k ];
				corners[ k ] = ToPoint( mesh.m_Vertices[ indices[ k ] ].m_vecPosition );
				centre = Add( centre, Scale( corners[ k ], 1.0 / 3.0 ) );
			}
			Point_t normal = ToPoint( mesh.m_Vertices[ indices[ 0 ] ].m_vecNormal );
			normal = Length( normal ) > 1.0e-6 ? Normalized( normal ) : Point_t{ 0, 0, 1 };
			const auto hit = down( centre, normal );
			const BakeFace_t *pFace = hit ? &bake.m_Faces[ surfaces.GetTriangle( hit->m_nTriangle ).m_nFace ] : nullptr;
			if ( pFace && pFace->m_Plane )
			{
				const TraceTriangle_t &triangle = surfaces.GetTriangle( hit->m_nTriangle );
				for ( std::size_t k = 0; k < 3; k++ )
				{
					// Onto the face's plane, then its luxels, then the atlas.
					const Point_t onFace = Subtract( corners[ k ], Scale( pFace->m_Plane->m_Normal, pFace->m_Plane->Distance( corners[ k ] ) ) );
					const std::array<float, 2> luxel = luxelOf( triangle, onFace );
					const float x = std::clamp( static_cast<float>( pFace->m_nX ) + ( luxel[ 0 ] - pFace->m_flMinU ) / flStep + 0.5f, static_cast<float>( pFace->m_nX ) + 0.5f, static_cast<float>( pFace->m_nX + pFace->m_nWidth ) - 0.5f );
					const float y = std::clamp( static_cast<float>( pFace->m_nY ) + ( luxel[ 1 ] - pFace->m_flMinV ) / flStep + 0.5f, static_cast<float>( pFace->m_nY ) + 0.5f, static_cast<float>( pFace->m_nY + pFace->m_nHeight ) - 0.5f );
					out[ indices[ k ] ] = { x, y, 0.0f, LIGHT_KIND_LIGHTMAP };
				}
				continue;
			}
			for ( std::size_t k = 0; k < 3; k++ )
			{
				out[ indices[ k ] ] = lightHere( corners[ k ], normal );
			}
		}
	} );
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: Every face with luxels, blocking light or not, for overlays to find theirs.
//-----------------------------------------------------------------------------
CTracer LitSurfaces( const Bake_t &bake )
{
	std::vector<TraceTriangle_t> lit;
	for ( std::size_t f = 0; f < bake.m_Faces.size(); f++ )
	{
		const BakeFace_t &face = bake.m_Faces[ f ];
		if ( !face.m_bLit || face.m_nWidth == 0 )
		{
			continue;
		}
		for ( const std::uint32_t t : face.m_Triangles )
		{
			TraceTriangle_t triangle;
			triangle.m_nFace = static_cast<std::uint32_t>( f );
			std::array<CVec3, 3> corners;
			for ( std::size_t k = 0; k < 3; k++ )
			{
				const MeshVertex_t &vertex = face.m_pMesh->m_Vertices[ face.m_pMesh->m_Indices[ t * 3 + k ] ];
				corners[ k ] = vertex.m_vecPosition;
				triangle.m_Luxels[ k ] = vertex.m_Luxel;
			}
			triangle.m_V0 = { corners[ 0 ].m_flX, corners[ 0 ].m_flY, corners[ 0 ].m_flZ };
			triangle.m_E1 = { corners[ 1 ].m_flX - corners[ 0 ].m_flX, corners[ 1 ].m_flY - corners[ 0 ].m_flY, corners[ 1 ].m_flZ - corners[ 0 ].m_flZ };
			triangle.m_E2 = { corners[ 2 ].m_flX - corners[ 0 ].m_flX, corners[ 2 ].m_flY - corners[ 0 ].m_flY, corners[ 2 ].m_flZ - corners[ 0 ].m_flZ };
			lit.push_back( triangle );
		}
	}
	CTracer surfaces;
	surfaces.Build( std::move( lit ) );
	return surfaces;
}

//-----------------------------------------------------------------------------
// Purpose: Texture lights (RAD files): each face with such a material gives off light from
//          pieces of it about four luxels across, each as bright as vrad makes a patch: the
//          value times its area and the texture's texels per unit each way, over the
//          texture's size, times 100 squared. Out of the face only, and not onto it.
//-----------------------------------------------------------------------------
void AddTextureLights( const CScene &scene, std::span<const LightMaterial_t> materials, std::span<const std::string> names, const LightingOptions_t &options, Bake_t &bake )
{
	if ( options.m_Rad.m_TexLights.empty() )
	{
		return;
	}
	for ( std::size_t f = 0; f < bake.m_Faces.size(); f++ )
	{
		const BakeFace_t &face = bake.m_Faces[ f ];
		if ( face.m_nMaterial >= names.size() )
		{
			continue;
		}
		const auto rule = options.m_Rad.m_TexLights.find( names[ face.m_nMaterial ] );
		if ( rule == options.m_Rad.m_TexLights.end() )
		{
			continue;
		}
		const CVec3 vecValue = options.m_bHdr && rule->second.m_Hdr ? *rule->second.m_Hdr : rule->second.m_vecLdr;
		const std::array<int, 2> size = materials[ face.m_nMaterial ].m_TextureSize;
		// A texture not read yet: Source's usual 512 square, so the light is about right.
		const double flTexels = static_cast<double>( size[ 0 ] > 0 ? size[ 0 ] : 512 ) * static_cast<double>( size[ 1 ] > 0 ? size[ 1 ] : 512 );
		const double flPerArea = face.m_TexelsPerUnit[ 0 ] * face.m_TexelsPerUnit[ 1 ] / flTexels * 10000.0;
		const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
		const Side_t *pSide = !face.m_bInstance && meshFace.m_nSolid < scene.m_Map.m_Solids.size() ? &std::as_const( scene.m_Map.m_Solids )[ meshFace.m_nSolid ].m_Sides[ meshFace.m_nSide ] : nullptr;
		const double flPiece = 4.0 * ( pSide ? std::max( pSide->m_nLightmapScale, 1 ) : 16 );
		// Each triangle halved along its longest edge until its pieces are about that big.
		std::vector<std::array<Point_t, 3>> todo;
		for ( const std::uint32_t t : face.m_Triangles )
		{
			std::array<Point_t, 3> corners;
			for ( std::size_t k = 0; k < 3; k++ )
			{
				corners[ k ] = ToPoint( face.m_pMesh->m_Vertices[ face.m_pMesh->m_Indices[ t * 3 + k ] ].m_vecPosition );
			}
			todo.push_back( corners );
		}
		while ( !todo.empty() && bake.m_Lights.size() < 65536 )
		{
			const std::array<Point_t, 3> tri = todo.back();
			todo.pop_back();
			const Point_t cross = Cross( Subtract( tri[ 1 ], tri[ 0 ] ), Subtract( tri[ 2 ], tri[ 0 ] ) );
			const double flArea = Length( cross ) * 0.5;
			if ( flArea < 1.0e-6 )
			{
				continue;
			}
			if ( flArea > flPiece * flPiece )
			{
				std::size_t e = 0;
				double flLongest = 0.0;
				for ( std::size_t k = 0; k < 3; k++ )
				{
					const double flLength = Length( Subtract( tri[ ( k + 1 ) % 3 ], tri[ k ] ) );
					if ( flLength > flLongest )
					{
						flLongest = flLength;
						e = k;
					}
				}
				const Point_t mid = Scale( Add( tri[ e ], tri[ ( e + 1 ) % 3 ] ), 0.5 );
				todo.push_back( { tri[ e ], mid, tri[ ( e + 2 ) % 3 ] } );
				todo.push_back( { mid, tri[ ( e + 1 ) % 3 ], tri[ ( e + 2 ) % 3 ] } );
				continue;
			}
			// Faces are wound clockwise seen from outside: (b - a) x (c - a) points in.
			const Point_t normal = Scale( Normalized( cross ), -1.0 );
			Light_t light;
			light.m_nType = LightType_t::LIGHT_TYPE_SURFACE;
			light.m_Origin = Add( Scale( Add( Add( tri[ 0 ], tri[ 1 ] ), tri[ 2 ] ), 1.0 / 3.0 ), Scale( normal, RAY_OFFSET ) );
			light.m_Direction = normal;
			light.m_vecIntensity = vecValue * static_cast<float>( flArea * flPerArea );
			light.m_flConstant = 0.0;
			light.m_flLinear = 0.0;
			light.m_flQuadratic = 1.0;
			light.m_nFace = static_cast<std::uint32_t>( f );
			light.m_flReach = LightReach( light );
			if ( light.m_flReach > 0.0 )
			{
				bake.m_Lights.push_back( light );
			}
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: FNV-1a over a value's bytes, carried on from nHash.
//-----------------------------------------------------------------------------
template <typename T>
void HashValue( std::uint64_t &nHash, const T &value )
{
	static_assert( std::is_trivially_copyable_v<T> );
	std::array<unsigned char, sizeof( T )> bytes;
	std::memcpy( bytes.data(), &value, sizeof( T ) );
	for ( const unsigned char ch : bytes )
	{
		nHash = ( nHash ^ ch ) * 0x100000001b3ull;
	}
}

//-----------------------------------------------------------------------------
// Purpose: A face as a bake reads it: where its corners are (and their luxels), and what its
//          material and entity make of it. The same for a face no edit touched.
//-----------------------------------------------------------------------------
std::uint64_t HashFace( const BakeFace_t &face )
{
	std::uint64_t nHash = 0xcbf29ce484222325ull;
	const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
	for ( std::uint32_t v = 0; v < meshFace.m_nVertexCount; v++ )
	{
		const MeshVertex_t &vertex = face.m_pMesh->m_Vertices[ meshFace.m_nFirstVertex + v ];
		HashValue( nHash, vertex.m_vecPosition.m_flX );
		HashValue( nHash, vertex.m_vecPosition.m_flY );
		HashValue( nHash, vertex.m_vecPosition.m_flZ );
		HashValue( nHash, vertex.m_Luxel );
	}
	HashValue( nHash, static_cast<std::uint32_t>( face.m_Triangles.size() ) );
	// Which material it is can change by number alone (another material added before it): what
	// lighting takes from it is what counts.
	HashValue( nHash, static_cast<std::uint8_t>( ( face.m_bLit ? 1 : 0 ) | ( face.m_bBlocks ? 2 : 0 ) | ( face.m_bSky ? 4 : 0 ) ) );
	HashValue( nHash, face.m_vecReflectivity.m_flX );
	HashValue( nHash, face.m_vecReflectivity.m_flY );
	HashValue( nHash, face.m_vecReflectivity.m_flZ );
	HashValue( nHash, face.m_flMinLight );
	return nHash;
}

//-----------------------------------------------------------------------------
// Purpose: A light as read, but for which face or entity it is: the same when no edit changed
//          it (or the face that gives it off).
//-----------------------------------------------------------------------------
std::uint64_t HashLight( const Light_t &light )
{
	std::uint64_t nHash = 0xcbf29ce484222325ull;
	HashValue( nHash, static_cast<int>( light.m_nType ) );
	HashValue( nHash, light.m_Origin );
	HashValue( nHash, light.m_Direction );
	HashValue( nHash, light.m_vecIntensity.m_flX );
	HashValue( nHash, light.m_vecIntensity.m_flY );
	HashValue( nHash, light.m_vecIntensity.m_flZ );
	for ( const double fl : { light.m_flConstant, light.m_flLinear, light.m_flQuadratic, light.m_flCapDistance, light.m_flFadeStart, light.m_flFadeEnd, light.m_flInnerCos, light.m_flOuterCos, light.m_flExponent, light.m_flSunSpread, light.m_flReach } )
	{
		HashValue( nHash, fl );
	}
	HashValue( nHash, static_cast<std::uint8_t>( light.m_bNamed ? 1 : 0 ) );
	return nHash;
}

//-----------------------------------------------------------------------------
// Purpose: All the lights, in their order.
//-----------------------------------------------------------------------------
std::uint64_t HashLights( std::span<const Light_t> lights )
{
	std::uint64_t nHash = 0xcbf29ce484222325ull;
	for ( const Light_t &light : lights )
	{
		HashValue( nHash, HashLight( light ) );
	}
	return nHash;
}

// How the light of the lights that changed lands, as they are less as they were: how much it
// changed at each cell of a grid over the map, straight from them and after one bounce. Rays are
// sent out of each light and on from what they meet, enough of them that light worth telling
// is seldom missed (AddLightLanding). A light that moved a little lands about where it did, so
// its two versions cancel out away from it: only where its light changed counts.
struct Landing_t
{
	static constexpr double CELL = 128.0;
	std::unordered_map<std::uint64_t, std::array<float, 2>> m_Cells; // by cell: the change landing straight, bounced once

	[[nodiscard]] static std::int64_t CellOf( double fl ) { return static_cast<std::int64_t>( std::floor( fl / CELL ) ); }
	[[nodiscard]] static std::uint64_t Key( std::int64_t x, std::int64_t y, std::int64_t z )
	{
		constexpr std::int64_t HALF = 1 << 20;
		return ( static_cast<std::uint64_t>( x + HALF ) << 42 ) | ( static_cast<std::uint64_t>( y + HALF ) << 21 ) | static_cast<std::uint64_t>( z + HALF );
	}
	void Add( Point_t at, std::size_t nWhich, double flLight )
	{
		m_Cells[ Key( CellOf( at[ 0 ] ), CellOf( at[ 1 ] ), CellOf( at[ 2 ] ) ) ][ nWhich ] += static_cast<float>( flLight );
	}

	// The most change of light over an area that any cell at a box, or next to it, holds (in
	// the lightmap's units): bBounced, what came by a bounce alone.
	[[nodiscard]] double Most( const Box_t &bounds, bool bBounced ) const
	{
		if ( m_Cells.empty() || bounds.IsEmpty() )
		{
			return 0.0;
		}
		std::array<std::int64_t, 3> from{};
		std::array<std::int64_t, 3> to{};
		double flCells = 1.0;
		for ( std::size_t k = 0; k < 3; k++ )
		{
			from[ k ] = CellOf( bounds.m_Mins[ k ] ) - 1;
			to[ k ] = CellOf( bounds.m_Maxs[ k ] ) + 1;
			flCells *= static_cast<double>( to[ k ] - from[ k ] + 1 );
		}
		float flMost = 0.0f;
		const auto take = [ & ]( const std::array<float, 2> &cell ) { flMost = std::max( flMost, std::abs( bBounced ? cell[ 1 ] : cell[ 0 ] + cell[ 1 ] ) ); };
		if ( flCells > static_cast<double>( m_Cells.size() ) )
		{
			// A wide box: the cells that hold anything are fewer than those it covers.
			constexpr std::int64_t HALF = 1 << 20;
			for ( const auto &[ nKey, cell ] : m_Cells )
			{
				const std::array<std::int64_t, 3> at{ static_cast<std::int64_t>( nKey >> 42 ) - HALF, static_cast<std::int64_t>( ( nKey >> 21 ) & 0x1fffff ) - HALF, static_cast<std::int64_t>( nKey & 0x1fffff ) - HALF };
				if ( at[ 0 ] >= from[ 0 ] && at[ 0 ] <= to[ 0 ] && at[ 1 ] >= from[ 1 ] && at[ 1 ] <= to[ 1 ] && at[ 2 ] >= from[ 2 ] && at[ 2 ] <= to[ 2 ] )
				{
					take( cell );
				}
			}
		}
		else
		{
			for ( std::int64_t z = from[ 2 ]; z <= to[ 2 ]; z++ )
			{
				for ( std::int64_t y = from[ 1 ]; y <= to[ 1 ]; y++ )
				{
					for ( std::int64_t x = from[ 0 ]; x <= to[ 0 ]; x++ )
					{
						if ( const auto found = m_Cells.find( Key( x, y, z ) ); found != m_Cells.end() )
						{
							take( found->second );
						}
					}
				}
			}
		}
		return static_cast<double>( flMost ) / ( CELL * CELL );
	}
};

// What an edit changed, for a bake that starts from the one before: boxes around the faces that
// moved, came or went, and the lights that did (as they were and as they are) with where their
// light lands.
struct Dirty_t
{
	std::vector<Box_t> m_Boxes;
	std::vector<Light_t> m_Lights;
	std::vector<float> m_LightSigns; // by light: 1 as it is now, -1 as it was
	Landing_t m_Landing;

	// Boxes that touch are one; past a few dozen, the rest go into the last (a wider box only
	// lights more again).
	void Add( const Box_t &box )
	{
		if ( box.IsEmpty() )
		{
			return;
		}
		for ( Box_t &mine : m_Boxes )
		{
			if ( mine.Intersects( box ) )
			{
				mine.Add( box );
				return;
			}
		}
		if ( m_Boxes.size() >= 48 )
		{
			m_Boxes.back().Add( box );
			return;
		}
		m_Boxes.push_back( box );
	}
};

// Rays a changed light's landing starts with, to learn how much light there is to follow, and
// the most it takes.
constexpr std::size_t LANDING_FIRST_RAYS = 4096;
constexpr std::size_t LANDING_MOST_RAYS = std::size_t{ 1 } << 19;

//-----------------------------------------------------------------------------
// Purpose: Where a changed light's light lands: rays every way from it, each standing for its
//          share of the sphere, leave what the light gives there at the first face they meet,
//          and (unless the light is named: those don't bounce) what that face reflects at the
//          next face a ray on from it meets, times flSign (-1 for the light as it was).
//          nRays: how many, 0 for as many as it takes for one ray's light, over a cell, to be
//          a fraction of what is worth telling (a brighter light gets more). Gives that
//          count; bCountOnly, only that, nothing added. The two versions of a light that
//          moved go by the same count, so that their rays go the same ways and cancel out
//          where its light is as it was.
//-----------------------------------------------------------------------------
std::size_t AddLightLanding( const Bake_t &bake, const Light_t &light, float flSign, Landing_t &landing, std::size_t nRays = 0, bool bCountOnly = false )
{
	constexpr std::size_t FIRST_RAYS = LANDING_FIRST_RAYS;
	constexpr std::size_t MOST_RAYS = LANDING_MOST_RAYS;
	if ( light.m_nType != LightType_t::LIGHT_TYPE_POINT && light.m_nType != LightType_t::LIGHT_TYPE_SPOT && light.m_nType != LightType_t::LIGHT_TYPE_SURFACE )
	{
		return 0;
	}
	// A surface light sits on its face: from just off it.
	const Point_t from = light.m_nType == LightType_t::LIGHT_TYPE_SURFACE ? Add( light.m_Origin, Scale( light.m_Direction, RAY_OFFSET ) ) : light.m_Origin;
	struct Hit_t
	{
		Point_t m_At{};
		float m_flLight = 0.0f;
		std::uint8_t m_nWhich = 0;
	};
	// One ray of nRays, and the one on from where it lands.
	const auto send = [ & ]( std::size_t n, std::size_t nRays, std::vector<Hit_t> &hits ) {
		// Evenly over the sphere, along a spiral.
		const double z = 1.0 - ( 2.0 * static_cast<double>( n ) + 1.0 ) / static_cast<double>( nRays );
		const double flRing = std::sqrt( std::max( 0.0, 1.0 - z * z ) );
		const double flTurn = static_cast<double>( n ) * std::numbers::pi * ( 3.0 - std::sqrt( 5.0 ) );
		const Point_t dir{ flRing * std::cos( flTurn ), flRing * std::sin( flTurn ), z };
		const std::optional<TraceHit_t> hit = bake.m_pTracer->Nearest( MakeRay( from, dir, RAY_LENGTH ) );
		if ( !hit )
		{
			return;
		}
		const TraceTriangle_t &triangle = bake.m_pTracer->GetTriangle( hit->m_nTriangle );
		if ( triangle.m_nFace >= bake.m_Faces.size() || bake.m_Faces[ triangle.m_nFace ].m_bSky )
		{
			return;
		}
		Point_t normal = Cross( Point_t{ triangle.m_E1[ 0 ], triangle.m_E1[ 1 ], triangle.m_E1[ 2 ] }, Point_t{ triangle.m_E2[ 0 ], triangle.m_E2[ 1 ], triangle.m_E2[ 2 ] } );
		const double flLength = Length( normal );
		if ( flLength < 1.0e-12 )
		{
			return;
		}
		normal = Scale( normal, ( Dot( normal, dir ) > 0.0 ? -1.0 : 1.0 ) / flLength );
		const Point_t at = Add( Add( from, Scale( dir, hit->m_flDistance ) ), Scale( normal, RAY_OFFSET ) );
		const double flLands = Brightest( PointLightAt( light, at, normal ) );
		if ( flLands <= 0.0 )
		{
			return;
		}
		// The patch the ray stands for: its share of the sphere, at this distance and slant.
		const double flSlant = std::max( -Dot( normal, dir ), 0.2 );
		const double flLight = flLands * 4.0 * std::numbers::pi / static_cast<double>( nRays ) * hit->m_flDistance * hit->m_flDistance / flSlant;
		hits.push_back( { at, static_cast<float>( flLight ), 0 } );
		if ( light.m_bNamed )
		{
			return;
		}
		// On from there, any way out of the face (more often straight out, as it reflects).
		const std::uint32_t nSeed = Hash( static_cast<std::uint32_t>( n ) );
		const double flOut = std::sqrt( ( nSeed & 0xffff ) / 65536.0 );
		const double flAround = ( nSeed >> 16 ) / 65536.0 * 2.0 * std::numbers::pi;
		Point_t tangent{}, bitangent{};
		Basis( normal, tangent, bitangent );
		const Point_t on = Add( Add( Scale( tangent, flOut * std::cos( flAround ) ), Scale( bitangent, flOut * std::sin( flAround ) ) ), Scale( normal, std::sqrt( std::max( 0.0, 1.0 - flOut * flOut ) ) ) );
		if ( const std::optional<TraceHit_t> next = bake.m_pTracer->Nearest( MakeRay( at, on, RAY_LENGTH ) ) )
		{
			hits.push_back( { Add( at, Scale( on, next->m_flDistance ) ), static_cast<float>( flLight * Brightest( bake.m_Faces[ triangle.m_nFace ].m_vecReflectivity ) ), 1 } );
		}
	};
	// A first few, to learn how much light there is to follow.
	std::vector<Hit_t> first;
	if ( nRays == 0 || nRays == FIRST_RAYS )
	{
		for ( std::size_t n = 0; n < FIRST_RAYS; n++ )
		{
			send( n, FIRST_RAYS, first );
		}
	}
	if ( nRays == 0 )
	{
		double flAll = 0.0;
		for ( const Hit_t &hit : first )
		{
			flAll += hit.m_nWhich == 0 ? hit.m_flLight : 0.0;
		}
		const double flWorthARay = LIGHT_CHANGE * LANDING_SHARE * Landing_t::CELL * Landing_t::CELL / 4.0;
		nRays = std::clamp( static_cast<std::size_t>( flAll / flWorthARay ), FIRST_RAYS, MOST_RAYS );
	}
	if ( bCountOnly )
	{
		return nRays;
	}
	std::vector<Hit_t> all;
	if ( nRays == FIRST_RAYS )
	{
		all = std::move( first );
	}
	else
	{
		std::mutex lock;
		ParallelFor( nRays, 4096, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
			std::vector<Hit_t> mine;
			for ( std::size_t n = nBegin; n < nEnd && !bake.IsCancelled(); n++ )
			{
				send( n, nRays, mine );
			}
			const std::lock_guard guard( lock );
			all.insert( all.end(), mine.begin(), mine.end() );
		} );
	}
	for ( const Hit_t &hit : all )
	{
		landing.Add( hit.m_At, hit.m_nWhich, hit.m_flLight * flSign );
	}
	return nRays;
}

//-----------------------------------------------------------------------------
// Purpose: The gap between two boxes, squared.
//-----------------------------------------------------------------------------
double GapSquared( const Box_t &a, const Box_t &b )
{
	double flSquared = 0.0;
	for ( std::size_t k = 0; k < 3; k++ )
	{
		const double flGap = std::max( { a.m_Mins[ k ] - b.m_Maxs[ k ], 0.0, b.m_Mins[ k ] - a.m_Maxs[ k ] } );
		flSquared += flGap * flGap;
	}
	return flSquared;
}

//-----------------------------------------------------------------------------
// Purpose: Whether what changed can have changed the light on something in bounds. Each box
//          is taken as the ball around it, which only errs toward lighting again.
//          Near a changed box: the sky's ambient and bounced light differ there. Else a
//          shadow: a changed box between a light that reaches bounds and bounds (in the box
//          around the two, inside the cone from the light around bounds, and no further than
//          them), or up the sun's way from bounds, within its spread.
//          A changed light: where enough of its light lands, straight or by its first
//          bounce (Landing_t).
//-----------------------------------------------------------------------------
bool IsAffected( const Bake_t &bake, const Dirty_t &dirty, const Box_t &bounds )
{
	// How far from a change the soft light is taken to differ: a few times the change's size,
	// and this at least.
	constexpr double NEAR = 256.0;
	const Point_t centre = bounds.GetCenter();
	const double flRadius = Length( Subtract( bounds.m_Maxs, centre ) );
	if ( dirty.m_Landing.Most( bounds, false ) >= LIGHT_CHANGE * LANDING_SHARE )
	{
		return true;
	}
	// Close to a changed light the cells can't tell: a light moved a little sends a cell about
	// as much light as before, but spread another way across it. What is that near is looked
	// at luxel by luxel.
	constexpr double NEAR_LIGHT = 4.0 * Landing_t::CELL;
	for ( const Light_t &light : dirty.m_Lights )
	{
		if ( GapSquared( bounds, Box_t{ light.m_Origin, light.m_Origin } ) <= NEAR_LIGHT * NEAR_LIGHT )
		{
			return true;
		}
	}
	for ( const Box_t &box : dirty.m_Boxes )
	{
		const Point_t boxCentre = box.GetCenter();
		const double flBoxRadius = Length( Subtract( box.m_Maxs, boxCentre ) );
		const double flNear = std::max( NEAR, flBoxRadius * 2.0 );
		if ( GapSquared( bounds, box ) <= flNear * flNear )
		{
			return true;
		}
		for ( const Light_t &light : bake.m_Lights )
		{
			if ( light.m_nType == LightType_t::LIGHT_TYPE_SKY_AMBIENT )
			{
				continue;
			}
			if ( light.m_nType == LightType_t::LIGHT_TYPE_SUN )
			{
				// From the changed box along the way the sun's light travels.
				const Point_t to = Subtract( centre, boxCentre );
				const double flAlong = Dot( to, light.m_Direction );
				const double flAcross = Length( Subtract( to, Scale( light.m_Direction, flAlong ) ) );
				if ( flAlong >= -( flRadius + flBoxRadius ) && flAcross <= flRadius + flBoxRadius + light.m_flSunSpread * std::max( flAlong, 0.0 ) )
				{
					return true;
				}
				continue;
			}
			double flOutside = 0.0;
			for ( std::size_t k = 0; k < 3; k++ )
			{
				const double flGap = std::max( { bounds.m_Mins[ k ] - light.m_Origin[ k ], 0.0, light.m_Origin[ k ] - bounds.m_Maxs[ k ] } );
				flOutside += flGap * flGap;
			}
			if ( flOutside > light.m_flReach * light.m_flReach )
			{
				continue;
			}
			// Every ray from the light to bounds stays in the box around the two.
			Box_t lit = bounds;
			lit.Add( light.m_Origin );
			if ( !lit.Intersects( box ) )
			{
				continue;
			}
			const Point_t toBox = Subtract( boxCentre, light.m_Origin );
			const Point_t toBounds = Subtract( centre, light.m_Origin );
			const double flBoxDistance = Length( toBox );
			const double flDistance = Length( toBounds );
			if ( flBoxDistance <= flBoxRadius || flDistance <= flRadius )
			{
				return true; // the light is inside one of the balls: no cone to speak of
			}
			if ( flDistance + flRadius < flBoxDistance - flBoxRadius )
			{
				continue; // wholly nearer the light than the change
			}
			const double flAngle = std::acos( std::clamp( Dot( toBox, toBounds ) / ( flBoxDistance * flDistance ), -1.0, 1.0 ) );
			if ( flAngle <= std::asin( flBoxRadius / flBoxDistance ) + std::asin( flRadius / flDistance ) )
			{
				return true;
			}
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: Whether the line from one point to another passes through a box grown by flMargin.
//-----------------------------------------------------------------------------
bool SegmentMeetsBox( Point_t from, Point_t to, const Box_t &box, double flMargin )
{
	double flEnter = 0.0;
	double flLeave = 1.0;
	for ( std::size_t k = 0; k < 3; k++ )
	{
		const double flAlong = to[ k ] - from[ k ];
		const double flLow = box.m_Mins[ k ] - flMargin - from[ k ];
		const double flHigh = box.m_Maxs[ k ] + flMargin - from[ k ];
		if ( std::abs( flAlong ) < 1.0e-12 )
		{
			if ( flLow > 0.0 || flHigh < 0.0 )
			{
				return false;
			}
			continue;
		}
		const double t0 = flLow / flAlong;
		const double t1 = flHigh / flAlong;
		flEnter = std::max( flEnter, std::min( t0, t1 ) );
		flLeave = std::min( flLeave, std::max( t0, t1 ) );
		if ( flEnter > flLeave )
		{
			return false;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The lights reaching a face that have a changed box in the box around the face and
//          the light, where every line between the two runs: the only ones whose shadows on
//          it can have moved.
//-----------------------------------------------------------------------------
std::vector<std::uint32_t> LightsPastChanges( const Bake_t &bake, const Dirty_t &dirty, const BakeFace_t &face )
{
	const double flMargin = 2.0 * std::max( { Length( face.m_AxisU ), Length( face.m_AxisV ), 16.0 * bake.m_nStep } );
	std::vector<std::uint32_t> lights;
	for ( const std::uint32_t l : face.m_Lights )
	{
		Box_t between = face.m_Bounds;
		between.Add( bake.m_Lights[ l ].m_Origin );
		for ( std::size_t k = 0; k < 3; k++ )
		{
			between.m_Mins[ k ] -= flMargin;
			between.m_Maxs[ k ] += flMargin;
		}
		if ( std::ranges::any_of( dirty.m_Boxes, [ & ]( const Box_t &box ) { return between.Intersects( box ); } ) )
		{
			lights.push_back( l );
		}
	}
	return lights;
}

//-----------------------------------------------------------------------------
// Purpose: IsAffected for one luxel of a face that is. Near a changed box, the soft light
//          differs. Further off only a shadow can: a line from the luxel to a light that
//          reaches its face, or to the sun, that one of the changed faces is on (as it was or
//          as it is; every other face is where it was, so the rest of the line is as before).
//          The lines are tried from the luxels around it too: a luxel's light is gathered
//          across it, and a shadow's edge smoothed over its neighbours. The boxes, grown by
//          that much, only save trying lines that pass nowhere near a change. A sun with a
//          size is taken by the boxes alone, grown by its spread. lights: those of the face's
//          with a changed box anywhere between them and the face (LightsPastChanges).
//          flBefore: its light in the bake before (a change is told against it). bBounces:
//          whether any of the changed lights' bounced light lands at its face at all.
//          i, j: the luxel's place on its face. seen: by the face's luxels and the changed
//          lights, whether each luxel's own line to each is clear (-1 not tried yet), shared
//          by the luxels around it, whose lines start there (empty: each tried here).
//-----------------------------------------------------------------------------
bool IsLuxelAffected( const Bake_t &bake, const Dirty_t &dirty, const BakeFace_t &face, const LuxelSample_t &sample, std::span<const std::uint32_t> lights, float flBefore, bool bBounces, int i = 0, int j = 0, std::span<std::atomic<std::int8_t>> seen = {} )
{
	constexpr double NEAR = 256.0;
	const Point_t point = sample.m_Position;
	const double flMargin = 2.0 * std::max( { Length( face.m_AxisU ), Length( face.m_AxisV ), 16.0 * bake.m_nStep } );
	Box_t at;
	at.Add( point );
	// The changed lights: where their light changed enough to tell, straight (each as it is
	// less as it was, at the luxel or at any of the points around it its light is gathered and
	// a shadow's edge smoothed over) or by the first bounce. A light moved a little changes
	// little away from it, though it gives much there.
	const double flEnough = LIGHT_CHANGE + LIGHT_CHANGE_SHARE * flBefore;
	std::array<std::array<double, 3>, 9> change{};
	for ( std::size_t l = 0; l < dirty.m_Lights.size(); l++ )
	{
		const Light_t &light = dirty.m_Lights[ l ];
		const CVec3 vecLight = PointLightAt( light, point, sample.m_Normal );
		if ( Brightest( vecLight ) < LIGHT_CHANGE )
		{
			continue;
		}
		for ( int n = 0; n < 9; n++ )
		{
			const int du = n % 3 - 1;
			const int dv = n / 3 - 1;
			const Point_t from = Add( Add( point, Scale( sample.m_Normal, RAY_OFFSET ) ), Add( Scale( face.m_AxisU, du ), Scale( face.m_AxisV, dv ) ) );
			// The luxel whose own line starts there (most do, inside a face) has the answer.
			std::atomic<std::int8_t> *pKnown = nullptr;
			const int x = i + du;
			const int y = j + dv;
			if ( !seen.empty() && x >= 0 && y >= 0 && x < face.m_nWidth && y < face.m_nHeight )
			{
				const LuxelSample_t &there = face.m_Samples[ static_cast<std::size_t>( y * face.m_nWidth + x ) ];
				const Point_t gap = Subtract( Add( there.m_Position, Scale( there.m_Normal, RAY_OFFSET ) ), from );
				if ( Dot( gap, gap ) < 0.25 )
				{
					pKnown = &seen[ static_cast<std::size_t>( y * face.m_nWidth + x ) * dirty.m_Lights.size() + l ];
					if ( const std::int8_t nKnown = pKnown->load( std::memory_order_relaxed ); nKnown >= 0 )
					{
						if ( nKnown > 0 )
						{
							change[ n ][ 0 ] += vecLight.m_flX * dirty.m_LightSigns[ l ];
							change[ n ][ 1 ] += vecLight.m_flY * dirty.m_LightSigns[ l ];
							change[ n ][ 2 ] += vecLight.m_flZ * dirty.m_LightSigns[ l ];
						}
						continue;
					}
				}
			}
			const Point_t toLight = Subtract( light.m_Origin, from );
			const double flDistance = Length( toLight );
			const bool bSeen = flDistance <= 1.0e-6 || !bake.m_pTracer->IsBlocked( MakeRay( from, Scale( toLight, 1.0 / flDistance ), flDistance ) );
			if ( pKnown )
			{
				pKnown->store( bSeen ? 1 : 0, std::memory_order_relaxed );
			}
			if ( bSeen )
			{
				change[ n ][ 0 ] += vecLight.m_flX * dirty.m_LightSigns[ l ];
				change[ n ][ 1 ] += vecLight.m_flY * dirty.m_LightSigns[ l ];
				change[ n ][ 2 ] += vecLight.m_flZ * dirty.m_LightSigns[ l ];
			}
		}
	}
	for ( const std::array<double, 3> &at : change )
	{
		if ( std::max( { std::abs( at[ 0 ] ), std::abs( at[ 1 ] ), std::abs( at[ 2 ] ) } ) >= flEnough )
		{
			return true;
		}
	}
	if ( bBounces && dirty.m_Landing.Most( at, true ) >= flEnough * LANDING_SHARE )
	{
		return true;
	}
	for ( const Box_t &box : dirty.m_Boxes )
	{
		const Point_t boxCentre = box.GetCenter();
		const double flBoxRadius = Length( Subtract( box.m_Maxs, boxCentre ) );
		const double flNear = std::max( NEAR, flBoxRadius * 2.0 );
		if ( GapSquared( at, box ) <= flNear * flNear )
		{
			return true;
		}
	}
	if ( !bake.m_bChanged )
	{
		return false; // nothing that changed is in the way of light
	}
	// Whether a changed face is on the way from the luxel, or one of those around it, to a
	// light at to (or toward the sun, to its direction).
	const auto crossed = [ & ]( Point_t to, bool bSun ) {
		for ( int v = -1; v <= 1; v++ )
		{
			for ( int u = -1; u <= 1; u++ )
			{
				const Point_t from = Add( Add( point, Scale( sample.m_Normal, RAY_OFFSET ) ), Add( Scale( face.m_AxisU, u ), Scale( face.m_AxisV, v ) ) );
				if ( bSun )
				{
					if ( bake.m_Changed.IsBlocked( MakeRay( from, to, RAY_LENGTH ) ) )
					{
						return true;
					}
					continue;
				}
				const Point_t toLight = Subtract( to, from );
				const double flDistance = Length( toLight );
				if ( flDistance > 1.0e-6 && bake.m_Changed.IsBlocked( MakeRay( from, Scale( toLight, 1.0 / flDistance ), flDistance ) ) )
				{
					return true;
				}
			}
		}
		return false;
	};
	for ( const std::uint32_t l : lights )
	{
		const Point_t origin = bake.m_Lights[ l ].m_Origin;
		if ( std::ranges::any_of( dirty.m_Boxes, [ & ]( const Box_t &box ) { return SegmentMeetsBox( point, origin, box, flMargin ); } ) && crossed( origin, false ) )
		{
			return true;
		}
	}
	for ( const Light_t &light : bake.m_Lights )
	{
		if ( light.m_nType != LightType_t::LIGHT_TYPE_SUN )
		{
			continue;
		}
		for ( const Box_t &box : dirty.m_Boxes )
		{
			const Point_t boxCentre = box.GetCenter();
			const double flAway = Length( Subtract( boxCentre, point ) ) + Length( Subtract( box.m_Maxs, boxCentre ) );
			if ( !SegmentMeetsBox( point, Subtract( point, Scale( light.m_Direction, flAway ) ), box, flMargin + light.m_flSunSpread * flAway ) )
			{
				continue;
			}
			if ( light.m_flSunSpread > 0.0 || crossed( Scale( light.m_Direction, -1.0 ), true ) )
			{
				return true;
			}
			break; // the line toward the sun is the same whichever box it passes
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: The triangles of the props that cast shadows: prop_static's models, as vrad's do
//          (unless disableshadows).
//-----------------------------------------------------------------------------
std::vector<TraceTriangle_t> PropTriangles( const CScene &scene, const LightingExtras_t &extras )
{
	std::vector<TraceTriangle_t> triangles;
	if ( !extras.m_bPropShadows )
	{
		return triangles;
	}
	std::map<std::uint32_t, bool> casts;
	auto castsShadow = [ & ]( std::uint32_t nObject ) {
		const auto [ it, bNew ] = casts.try_emplace( nObject, false );
		if ( bNew && nObject < scene.GetObjectCount() && !scene.IsSolidObject( nObject ) && !scene.IsDeleted( nObject ) )
		{
			const Entity_t &entity = std::as_const( scene.m_Map.m_Entities )[ scene.GetIndex( nObject ) ];
			it->second = entity.GetClassname() == "prop_static" && KeyNumber( entity, "disableshadows" ) == 0.0;
		}
		return it->second;
	};
	for ( const std::shared_ptr<const CMapMesh> &pMesh : extras.m_Props )
	{
		for ( std::size_t t = 0; pMesh && t + 2 < pMesh->m_Indices.size(); t += 3 )
		{
			const MeshVertex_t &a = pMesh->m_Vertices[ pMesh->m_Indices[ t ] ];
			if ( !castsShadow( a.m_nObject ) )
			{
				continue;
			}
			const CVec3 b = pMesh->m_Vertices[ pMesh->m_Indices[ t + 1 ] ].m_vecPosition;
			const CVec3 c = pMesh->m_Vertices[ pMesh->m_Indices[ t + 2 ] ].m_vecPosition;
			TraceTriangle_t triangle;
			triangle.m_nFace = a.m_nObject; // the bake gives them a face of their own after
			triangle.m_V0 = { a.m_vecPosition.m_flX, a.m_vecPosition.m_flY, a.m_vecPosition.m_flZ };
			triangle.m_E1 = { b.m_flX - a.m_vecPosition.m_flX, b.m_flY - a.m_vecPosition.m_flY, b.m_flZ - a.m_vecPosition.m_flZ };
			triangle.m_E2 = { c.m_flX - a.m_vecPosition.m_flX, c.m_flY - a.m_vecPosition.m_flY, c.m_flZ - a.m_vecPosition.m_flZ };
			triangles.push_back( triangle );
		}
	}
	return triangles;
}

//-----------------------------------------------------------------------------
// Purpose: What a bake's result depends on beside the faces, the props' shadows and the
//          lights: the options that change it. Two bakes with the same faces, props, lights
//          and this come out the same.
//-----------------------------------------------------------------------------
std::uint64_t HashSettings( const LightingOptions_t &options, bool bPropShadows )
{
	std::uint64_t nHash = 0xcbf29ce484222325ull;
	for ( const int n : { options.m_bHdr ? 1 : 0, options.m_nBounces, options.m_bConverge ? 1 : 0, options.m_bSmoothShadows ? 1 : 0, options.m_nSkySamples, options.m_nSkySpacing, options.m_nBounceSamples, options.m_nBounceSpacing, bPropShadows ? 1 : 0 } )
	{
		HashValue( nHash, n );
	}
	HashValue( nHash, static_cast<std::uint64_t>( options.m_nMaxLuxels ) );
	// Only when set, so bakes kept from before it was an option still match.
	if ( options.m_nMinLuxelStep > 1 )
	{
		HashValue( nHash, options.m_nMinLuxelStep );
	}
	HashValue( nHash, options.m_flRadius );
	if ( options.m_flRadius > 0.0 )
	{
		HashValue( nHash, options.m_Centre );
	}
	return nHash;
}

//-----------------------------------------------------------------------------
// Purpose: A bake read from a file, its faces named as this bake names them: by what was read
//          of each (solids are numbered again when a map is saved and opened). Those this
//          bake has no like of keep a name no face has, so they count as gone.
//-----------------------------------------------------------------------------
std::shared_ptr<const CLighting> RenameLoaded( const CLighting &loaded, std::span<const CLighting::BakedFace_t> baked )
{
	auto pRenamed = std::make_shared<CLighting>( loaded );
	pRenamed->m_bLoaded = false;
	std::unordered_multimap<std::uint64_t, FaceRef_t> now;
	for ( const CLighting::BakedFace_t &face : baked )
	{
		now.emplace( face.m_nHash, face.m_Face );
	}
	std::map<FaceRef_t, LightmapRect_t> rects;
	std::uint32_t nGone = 0;
	for ( CLighting::BakedFace_t &face : pRenamed->m_Baked )
	{
		const FaceRef_t was = face.m_Face;
		if ( const auto it = now.find( face.m_nHash ); it != now.end() )
		{
			face.m_Face = it->second;
			now.erase( it );
		}
		else
		{
			face.m_Face = FaceRef_t{ std::numeric_limits<std::uint32_t>::max(), nGone++ };
		}
		if ( const auto rect = loaded.m_Faces.find( was ); rect != loaded.m_Faces.end() )
		{
			rects[ face.m_Face ] = rect->second;
		}
	}
	pRenamed->m_Faces = std::move( rects );
	std::ranges::sort( pRenamed->m_Baked, {}, &CLighting::BakedFace_t::m_Face );
	return pRenamed;
}

//-----------------------------------------------------------------------------
// Purpose: The bake's record of a face, in a list sorted by face; null when it has none.
//-----------------------------------------------------------------------------
const CLighting::BakedFace_t *FindBaked( std::span<const CLighting::BakedFace_t> baked, FaceRef_t face )
{
	const auto it = std::ranges::lower_bound( baked, face, {}, &CLighting::BakedFace_t::m_Face );
	return it != baked.end() && it->m_Face == face ? &*it : nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: The atlas from the light gathered (bounced may be empty), with where each face is.
//          Faces a bake by chunks hasn't reached (m_bPending) are marked for the next bake.
//-----------------------------------------------------------------------------
std::shared_ptr<CLighting> MakeResult( const CScene &scene, const Bake_t &bake, const std::vector<Rgb_t> &direct, const std::vector<Rgb_t> &bounced )
{
	auto pLighting = std::make_shared<CLighting>();
	pLighting->m_nWidth = bake.m_nWidth;
	pLighting->m_nHeight = bake.m_nHeight;
	pLighting->m_nStep = bake.m_nStep;
	pLighting->m_nLights = bake.m_Lights.size();
	pLighting->m_nRevision = scene.m_nRevision;
	pLighting->m_pInstanceMesh = scene.m_pInstanceMesh;
	pLighting->m_InstanceFaces.assign( scene.GetInstanceMesh().m_Faces.size(), LightmapRect_t{} );
	pLighting->m_Unlit = bake.m_Unlit;
	pLighting->m_Baked = bake.m_Baked;
	pLighting->m_pBakedTriangles = bake.m_pBakedTriangles;
	pLighting->m_pTracers = bake.m_pTracers;
	pLighting->m_nLightsHash = bake.m_nLightsHash;
	pLighting->m_BakedLights = bake.m_Lights;
	pLighting->m_nSettingsHash = bake.m_nSettingsHash;
	pLighting->m_nInstanceHash = bake.m_nInstanceHash;
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		if ( face.m_bLit && face.m_nWidth > 0 )
		{
			( face.m_bKept ? pLighting->m_nKeptFaces : pLighting->m_nRelitFaces )++;
		}
	}
	std::vector<Rgb_t> final( direct.size() );
	for ( std::size_t n = 0; n < direct.size(); n++ )
	{
		for ( std::size_t k = 0; k < 3; k++ )
		{
			final[ n ][ k ] = direct[ n ][ k ] + ( bounced.empty() ? 0.0f : bounced[ n ][ k ] );
		}
	}
	// _minlight: no luxel of its faces darker than that, channel by channel.
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		if ( !face.m_bLit || face.m_nWidth == 0 )
		{
			continue;
		}
		for ( int j = 0; j < face.m_nHeight; j++ )
		{
			for ( int i = 0; i < face.m_nWidth; i++ )
			{
				Rgb_t &texel = final[ bake.TexelIndex( face, i, j ) ];
				for ( float &flChannel : texel )
				{
					flChannel = std::max( flChannel, face.m_flMinLight );
				}
			}
		}
	}
	pLighting->m_Texels.assign( direct.size() * 4, 0 );
	for ( std::size_t n = 0; n < direct.size(); n++ )
	{
		for ( std::size_t k = 0; k < 3; k++ )
		{
			pLighting->m_Texels[ n * 4 + k ] = FloatToHalf( final[ n ][ k ] / 255.0f );
		}
		pLighting->m_Texels[ n * 4 + 3 ] = FloatToHalf( 1.0f );
	}
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		if ( !face.m_bLit || face.m_nWidth == 0 )
		{
			continue;
		}
		const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
		if ( face.m_bPending )
		{
			// Not reached yet: its light, if it has any, is the bake before's. A bake starting
			// from this one lights it; an instance's face has no record to say so in, so it
			// goes without a place.
			if ( !face.m_bInstance )
			{
				const auto baked = std::ranges::lower_bound( pLighting->m_Baked, FaceRef_t{ meshFace.m_nSolid, meshFace.m_nSide }, {}, &CLighting::BakedFace_t::m_Face );
				if ( baked != pLighting->m_Baked.end() && baked->m_Face == FaceRef_t{ meshFace.m_nSolid, meshFace.m_nSide } )
				{
					baked->m_bStale = true;
				}
			}
			if ( !face.m_pBefore || face.m_bInstance )
			{
				continue;
			}
		}
		const CVec3 vecFirst = meshFace.m_nVertexCount > 0 ? face.m_pMesh->m_Vertices[ meshFace.m_nFirstVertex ].m_vecPosition : CVec3{};
		LightmapRect_t rect{ face.m_nX, face.m_nY, face.m_nWidth, face.m_nHeight, face.m_flMinU, face.m_flMinV, face.m_flMaxU, face.m_flMaxV, vecFirst };
		if ( face.m_bInstance )
		{
			pLighting->m_InstanceFaces[ face.m_nFace ] = rect;
		}
		else
		{
			pLighting->m_Faces[ FaceRef_t{ meshFace.m_nSolid, meshFace.m_nSide } ] = rect;
		}
	}
	return pLighting;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<CVec3> ParseLightValue( std::string_view szValue )
{
	std::array<double, 4> values{};
	int nCount = 0;
	std::size_t nAt = 0;
	while ( nAt < szValue.size() && nCount < 4 )
	{
		while ( nAt < szValue.size() && ( szValue[ nAt ] == ' ' || szValue[ nAt ] == '\t' ) )
		{
			nAt++;
		}
		std::size_t nEnd = nAt;
		while ( nEnd < szValue.size() && szValue[ nEnd ] != ' ' && szValue[ nEnd ] != '\t' )
		{
			nEnd++;
		}
		if ( nEnd == nAt )
		{
			break;
		}
		const std::optional<double> value = ParseNumber<double>( szValue.substr( nAt, nEnd - nAt ) );
		if ( !value )
		{
			return std::nullopt;
		}
		values[ static_cast<std::size_t>( nCount++ ) ] = *value;
		nAt = nEnd;
	}
	if ( nCount != 1 && nCount != 3 && nCount != 4 )
	{
		return std::nullopt;
	}
	if ( values[ 0 ] < 0.0 || values[ 1 ] < 0.0 || values[ 2 ] < 0.0 || values[ 3 ] < 0.0 )
	{
		// What vrad does with a negative value: no light (and how HDR's "-1 -1 -1 1" says unset).
		return std::nullopt;
	}
	const auto linear = []( double fl ) { return std::pow( fl / 255.0, 2.2 ) * 255.0; };
	CVec3 vec;
	vec.m_flX = static_cast<float>( linear( values[ 0 ] ) );
	vec.m_flY = nCount == 1 ? vec.m_flX : static_cast<float>( linear( values[ 1 ] ) );
	vec.m_flZ = nCount == 1 ? vec.m_flX : static_cast<float>( linear( values[ 2 ] ) );
	if ( nCount == 4 )
	{
		vec *= static_cast<float>( values[ 3 ] / 255.0 );
	}
	return vec;
}

//-----------------------------------------------------------------------------
// Purpose: The quadratic c + b d + a d² through 1 at the light, 2 at d50 and 256 at d0. A
//          quadratic through those that starts out falling isn't wanted (the light would get
//          brighter going away), so the middle point is eased toward the straight line until
//          it rises from the start; then it is scaled to give exactly 2 at d50. One that turns
//          back further out is capped there by ReadFalloff.
//-----------------------------------------------------------------------------
std::array<double, 3> FalloffForDistances( double d50, double d0 )
{
	double a = 0.0;
	double b = 1.0;
	double c = 0.0;
	if ( d50 <= 0.0 || d0 <= d50 )
	{
		return { c, b, a };
	}
	const double flLine = 1.0 + 255.0 * d50 / d0;
	for ( double flEase = 0.0; flEase <= 1.0 + 1.0e-9; flEase += 0.05 )
	{
		const double y50 = 2.0 + ( flLine - 2.0 ) * flEase;
		// c = 1; b d50 + a d50² = y50 - 1; b d0 + a d0² = 255.
		const double flDet = d50 * d0 * d0 - d0 * d50 * d50;
		if ( std::abs( flDet ) < 1.0e-12 )
		{
			break;
		}
		const double r1 = y50 - 1.0;
		const double r2 = 255.0;
		c = 1.0;
		b = ( r1 * d0 * d0 - r2 * d50 * d50 ) / flDet;
		a = ( d50 * r2 - d0 * r1 ) / flDet;
		if ( b + 2.0 * a >= 0.0 )
		{
			break;
		}
	}
	const double v50 = c + d50 * ( b + d50 * a );
	if ( v50 > 0.0 )
	{
		const double flScale = 2.0 / v50;
		a *= flScale;
		b *= flScale;
		c *= flScale;
	}
	return { c, b, a };
}

//-----------------------------------------------------------------------------
// Purpose: The quintic fade vrad eases a hard falloff with.
//-----------------------------------------------------------------------------
double LightFalloff( const Light_t &light, double flDistance )
{
	const bool bFades = light.m_flFadeEnd > light.m_flFadeStart;
	if ( bFades && flDistance > light.m_flFadeEnd )
	{
		return 0.0;
	}
	const double d = std::max( flDistance, MIN_DISTANCE );
	const double e = std::min( d, light.m_flCapDistance );
	const double flDivisor = light.m_flConstant + light.m_flLinear * e + light.m_flQuadratic * e * e;
	double flFalloff = flDivisor > 0.0 ? 1.0 / flDivisor : 0.0;
	if ( bFades )
	{
		double t = std::clamp( ( d - light.m_flFadeStart ) / ( light.m_flFadeEnd - light.m_flFadeStart ), 0.0, 1.0 );
		t = 1.0 - t;
		flFalloff *= t * t * t * ( t * ( t * 6.0 - 15.0 ) + 10.0 );
	}
	return flFalloff;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CVec3 PointLightAt( const Light_t &light, Point_t point, Point_t normal )
{
	const Point_t delta = Subtract( light.m_Origin, point );
	const double flDistance = Length( delta );
	if ( flDistance < 1.0e-9 )
	{
		return {};
	}
	const Point_t toLight = Scale( delta, 1.0 / flDistance );
	const double flDot = Dot( toLight, normal );
	if ( flDot <= 0.0 )
	{
		return {};
	}
	double flFalloff = LightFalloff( light, flDistance );
	if ( light.m_nType == LightType_t::LIGHT_TYPE_SURFACE )
	{
		// Only out of the face it is on, by the angle it leaves at.
		const double flOut = -Dot( toLight, light.m_Direction );
		if ( flOut <= 0.0 )
		{
			return {};
		}
		flFalloff *= flOut;
	}
	if ( light.m_nType == LightType_t::LIGHT_TYPE_SPOT )
	{
		const double flAlong = -Dot( toLight, light.m_Direction );
		if ( flAlong <= light.m_flOuterCos )
		{
			return {};
		}
		flFalloff *= flAlong;
		if ( flAlong <= light.m_flInnerCos )
		{
			const double flSpan = light.m_flInnerCos - light.m_flOuterCos;
			double flEdge = flSpan > 0.0 ? std::clamp( ( flAlong - light.m_flOuterCos ) / flSpan, 0.0, 1.0 ) : 1.0;
			if ( light.m_flExponent != 0.0 && light.m_flExponent != 1.0 )
			{
				flEdge = std::pow( flEdge, light.m_flExponent );
			}
			flFalloff *= flEdge;
		}
	}
	return light.m_vecIntensity * static_cast<float>( flFalloff * flDot );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<Light_t> ReadLights( const CMap &map, bool bHdr )
{
	std::vector<Light_t> lights;
	bool bEnvironment = false;
	const auto &entities = std::as_const( map.m_Entities );
	for ( std::size_t e = 0; e < entities.size(); e++ )
	{
		const Entity_t &entity = entities[ e ];
		if ( entity.m_bDeleted )
		{
			continue;
		}
		const std::string_view szClass = entity.GetClassname();
		const bool bPoint = szClass == "light";
		const bool bSpot = szClass == "light_spot" || szClass == "light_glspot";
		const bool bSun = szClass == "light_environment";
		if ( !bPoint && !bSpot && !bSun )
		{
			continue;
		}
		// A named light flagged to start dark lights nothing until it is turned on.
		if ( !entity.GetValue( "targetname" ).empty() && ( static_cast<int>( KeyNumber( entity, "spawnflags" ) ) & 1 ) != 0 )
		{
			continue;
		}
		Light_t light;
		light.m_nEntity = static_cast<std::uint32_t>( e );
		// Setting a style counts as naming it (the Naming Lights article).
		light.m_bNamed = !entity.GetValue( "targetname" ).empty() || KeyNumber( entity, "style" ) != 0.0;
		light.m_Origin = ParseTriple( entity.GetValue( "origin" ) ).value_or( Point_t{} );
		bool bFound = false;
		light.m_vecIntensity = LightIntensity( entity, bHdr, "_light", "_lightHDR", "_lightscaleHDR", bFound );
		const std::string_view szTarget = entity.GetValue( "target" );
		bool bAimed = false;
		if ( !szTarget.empty() )
		{
			for ( const Entity_t &other : entities )
			{
				if ( !other.m_bDeleted && other.GetValue( "targetname" ) == szTarget )
				{
					if ( const auto origin = ParseTriple( other.GetValue( "origin" ) ) )
					{
						const Point_t delta = Subtract( *origin, light.m_Origin );
						if ( Length( delta ) > 1.0e-9 )
						{
							light.m_Direction = Normalized( delta );
							bAimed = true;
						}
					}
					break;
				}
			}
		}
		if ( !bAimed )
		{
			light.m_Direction = LightDirection( entity );
		}
		if ( bSun )
		{
			// Only the first light_environment lights the map.
			if ( bEnvironment )
			{
				continue;
			}
			bEnvironment = true;
			light.m_nType = LightType_t::LIGHT_TYPE_SUN;
			const double flSpread = KeyNumber( entity, "SunSpreadAngle" );
			light.m_flSunSpread = flSpread > 0.0 ? std::sin( flSpread * std::numbers::pi / 180.0 ) : 0.0;
			Light_t ambient = light;
			ambient.m_nType = LightType_t::LIGHT_TYPE_SKY_AMBIENT;
			bool bAmbient = false;
			ambient.m_vecIntensity = LightIntensity( entity, bHdr, "_ambient", "_ambientHDR", "_AmbientScaleHDR", bAmbient );
			if ( !bAmbient )
			{
				ambient.m_vecIntensity = light.m_vecIntensity * 0.5f;
			}
			lights.push_back( light );
			lights.push_back( ambient );
			continue;
		}
		light.m_nType = LightType_t::LIGHT_TYPE_POINT;
		if ( bSpot )
		{
			double flInner = KeyNumber( entity, "_inner_cone" );
			if ( flInner == 0.0 )
			{
				flInner = 10.0;
			}
			double flOuter = KeyNumber( entity, "_cone" );
			if ( flOuter == 0.0 )
			{
				flOuter = flInner;
			}
			flOuter = std::max( flOuter, flInner );
			if ( !( flInner == 180.0 && flOuter == 180.0 ) )
			{
				// Cones wider than 90 degrees are clamped to 90.
				flInner = std::min( flInner, 90.0 );
				flOuter = std::min( flOuter, 90.0 );
				light.m_nType = LightType_t::LIGHT_TYPE_SPOT;
				light.m_flInnerCos = std::cos( flInner * std::numbers::pi / 180.0 );
				light.m_flOuterCos = std::cos( flOuter * std::numbers::pi / 180.0 );
				light.m_flExponent = KeyNumber( entity, "_exponent" );
			}
		}
		ReadFalloff( entity, light );
		light.m_flReach = LightReach( light );
		if ( light.m_flReach > 0.0 )
		{
			lights.push_back( light );
		}
	}
	return lights;
}

//-----------------------------------------------------------------------------
// Purpose: Tool textures and the sky get no lightmap, nor do unlit shaders and water. What
//          stops light is what vrad counts as opaque: solid, and not see-through.
//-----------------------------------------------------------------------------
LightMaterial_t DescribeLightMaterial( const MaterialInfo_t &info, std::array<float, 3> reflectivity, std::array<int, 2> textureSize )
{
	LightMaterial_t material;
	material.m_bSky = info.IsSky();
	const std::string_view szShader = info.m_szShader;
	const bool bUnlit = szShader == "unlitgeneric" || szShader == "unlittwotexture" || szShader == "water" || szShader == "sprite" || szShader == "modulate";
	const bool bWater = ( info.m_nCompile & MATERIAL_COMPILE_WATER ) != 0;
	material.m_bLit = !info.IsTool() && !material.m_bSky && !bUnlit && !bWater && ( info.m_nCompile & MATERIAL_COMPILE_NOLIGHT ) == 0;
	material.m_TextureSize = textureSize;
	constexpr std::uint32_t PASSES = MATERIAL_COMPILE_CLIP | MATERIAL_COMPILE_PLAYERCLIP | MATERIAL_COMPILE_NPCCLIP | MATERIAL_COMPILE_TRIGGER | MATERIAL_COMPILE_HINT | MATERIAL_COMPILE_SKIP | MATERIAL_COMPILE_AREAPORTAL | MATERIAL_COMPILE_ORIGIN | MATERIAL_COMPILE_INVISIBLE | MATERIAL_COMPILE_OCCLUDER | MATERIAL_COMPILE_FOG | MATERIAL_COMPILE_LADDER | MATERIAL_COMPILE_WATER;
	// %compilenonsolid makes a brush opaque (vbsp), which vrad's shadows stop at: toolsblocklight.
	material.m_bBlocks = material.m_bSky || ( info.m_nCompile & MATERIAL_COMPILE_BLOCKLIGHT ) != 0 || ( ( info.m_nCompile & PASSES ) == 0 && !info.m_bTranslucent && !info.m_bAdditive );
	if ( info.m_Reflectivity )
	{
		// The VMT's $reflectivity overrides the VTF's.
		material.m_vecReflectivity = *info.m_Reflectivity;
	}
	else if ( reflectivity[ 0 ] > 0.0f || reflectivity[ 1 ] > 0.0f || reflectivity[ 2 ] > 0.0f )
	{
		material.m_vecReflectivity = { reflectivity[ 0 ], reflectivity[ 1 ], reflectivity[ 2 ] };
	}
	material.m_bKnown = true;
	return material;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
LightMaterial_t GuessLightMaterial( std::string_view szName )
{
	std::string szLower( szName );
	std::ranges::transform( szLower, szLower.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
	std::ranges::replace( szLower, '\\', '/' );
	LightMaterial_t material;
	if ( !szLower.starts_with( "tools/" ) )
	{
		return material;
	}
	material.m_bLit = false;
	material.m_bSky = szLower == "tools/toolsskybox" || szLower == "tools/toolsskybox2d";
	material.m_bBlocks = material.m_bSky || szLower == "tools/toolsnodraw" || szLower == "tools/toolsblocklight" || szLower == "tools/toolsblack";
	return material;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::uint16_t FloatToHalf( float fl )
{
	const std::uint32_t n = std::bit_cast<std::uint32_t>( fl );
	const std::uint32_t nSign = ( n >> 16 ) & 0x8000u;
	const std::uint32_t nAbs = n & 0x7fffffffu;
	if ( nAbs >= 0x7f800000u )
	{
		return static_cast<std::uint16_t>( nSign | 0x7c00u | ( nAbs > 0x7f800000u ? 0x200u : 0u ) );
	}
	if ( nAbs >= 0x477ff000u )
	{
		// Past the largest half (65504 rounded): infinity.
		return static_cast<std::uint16_t>( nSign | 0x7c00u );
	}
	if ( nAbs < 0x38800000u )
	{
		// Below the smallest normal half: subnormal, rounded to nearest even.
		const float flAbs = std::bit_cast<float>( nAbs );
		const auto nSub = static_cast<std::uint32_t>( std::nearbyint( flAbs * 16777216.0f ) );
		return static_cast<std::uint16_t>( nSign | nSub );
	}
	// Normal: rebias the exponent and round the mantissa to nearest even.
	const std::uint32_t nRounded = nAbs + 0xfffu + ( ( nAbs >> 13 ) & 1u );
	return static_cast<std::uint16_t>( nSign | ( ( nRounded - 0x38000000u ) >> 13 ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
float HalfToFloat( std::uint16_t nHalf )
{
	const std::uint32_t nSign = static_cast<std::uint32_t>( nHalf & 0x8000u ) << 16;
	const std::uint32_t nExponent = ( nHalf >> 10 ) & 0x1fu;
	const std::uint32_t nMantissa = nHalf & 0x3ffu;
	if ( nExponent == 0 )
	{
		const float fl = static_cast<float>( nMantissa ) / 16777216.0f;
		return nSign ? -fl : fl;
	}
	if ( nExponent == 31 )
	{
		return std::bit_cast<float>( nSign | 0x7f800000u | ( nMantissa << 13 ) );
	}
	return std::bit_cast<float>( nSign | ( ( nExponent + 112u ) << 23 ) | ( nMantissa << 13 ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::array<float, 3> CLighting::GetTexel( int x, int y ) const
{
	if ( x < 0 || y < 0 || x >= m_nWidth || y >= m_nHeight )
	{
		return {};
	}
	const std::size_t n = ( static_cast<std::size_t>( y ) * static_cast<std::size_t>( m_nWidth ) + static_cast<std::size_t>( x ) ) * 4;
	return { HalfToFloat( m_Texels[ n ] ), HalfToFloat( m_Texels[ n + 1 ] ), HalfToFloat( m_Texels[ n + 2 ] ) };
}

//-----------------------------------------------------------------------------
// Purpose: As a graphics card filters a texture linearly with clamping at its edges.
//-----------------------------------------------------------------------------
std::array<float, 3> CLighting::Sample( float x, float y ) const
{
	if ( m_nWidth <= 0 || m_nHeight <= 0 )
	{
		return {};
	}
	const float fx = x - 0.5f;
	const float fy = y - 0.5f;
	const float x0f = std::floor( fx );
	const float y0f = std::floor( fy );
	const float tx = fx - x0f;
	const float ty = fy - y0f;
	const int x0 = std::clamp( static_cast<int>( x0f ), 0, m_nWidth - 1 );
	const int y0 = std::clamp( static_cast<int>( y0f ), 0, m_nHeight - 1 );
	const int x1 = std::clamp( static_cast<int>( x0f ) + 1, 0, m_nWidth - 1 );
	const int y1 = std::clamp( static_cast<int>( y0f ) + 1, 0, m_nHeight - 1 );
	const std::array<float, 3> a = GetTexel( x0, y0 );
	const std::array<float, 3> b = GetTexel( x1, y0 );
	const std::array<float, 3> c = GetTexel( x0, y1 );
	const std::array<float, 3> d = GetTexel( x1, y1 );
	std::array<float, 3> out{};
	for ( std::size_t k = 0; k < 3; k++ )
	{
		out[ k ] = ( a[ k ] * ( 1.0f - tx ) + b[ k ] * tx ) * ( 1.0f - ty ) + ( c[ k ] * ( 1.0f - tx ) + d[ k ] * tx ) * ty;
	}
	return out;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<LightVertex_t> CLighting::MeshVertices( const CScene &scene, const CMapMesh &mesh ) const
{
	if ( const auto extra = m_Extras.find( &mesh ); extra != m_Extras.end() && extra->second && extra->second->size() == mesh.m_Vertices.size() )
	{
		return *extra->second;
	}
	std::vector<LightVertex_t> out( mesh.m_Vertices.size(), LIGHT_VERTEX_NONE );
	const bool bInstance = m_pInstanceMesh && &mesh == m_pInstanceMesh.get() && &mesh == &scene.GetInstanceMesh();
	const float flStep = static_cast<float>( m_nStep );
	for ( std::size_t f = 0; f < mesh.m_Faces.size(); f++ )
	{
		const MeshFace_t &face = mesh.m_Faces[ f ];
		const LightmapRect_t *pRect = nullptr;
		if ( bInstance )
		{
			pRect = f < m_InstanceFaces.size() && m_InstanceFaces[ f ].m_nWidth > 0 ? &m_InstanceFaces[ f ] : nullptr;
		}
		else if ( const auto it = m_Faces.find( FaceRef_t{ face.m_nSolid, face.m_nSide } ); it != m_Faces.end() )
		{
			pRect = &it->second;
		}
		if ( !pRect )
		{
			if ( face.m_nMaterial < m_Unlit.size() && m_Unlit[ face.m_nMaterial ] )
			{
				std::fill_n( out.begin() + face.m_nFirstVertex, face.m_nVertexCount, LightVertex_t{ 0.0f, 0.0f, 0.0f, LIGHT_KIND_FULLBRIGHT } );
			}
			continue;
		}
		constexpr float SLACK = 0.01f;
		const CVec3 vecFirst = face.m_nVertexCount > 0 ? mesh.m_Vertices[ face.m_nFirstVertex ].m_vecPosition : CVec3{};
		bool bFits = Length( vecFirst - pRect->m_vecFirst ) <= SLACK;
		for ( std::uint32_t v = 0; v < face.m_nVertexCount && bFits; v++ )
		{
			const MeshVertex_t &vertex = mesh.m_Vertices[ face.m_nFirstVertex + v ];
			bFits = vertex.m_Luxel[ 0 ] >= pRect->m_flMinU - SLACK && vertex.m_Luxel[ 0 ] <= pRect->m_flMaxU + SLACK && vertex.m_Luxel[ 1 ] >= pRect->m_flMinV - SLACK && vertex.m_Luxel[ 1 ] <= pRect->m_flMaxV + SLACK;
		}
		if ( !bFits )
		{
			continue;
		}
		for ( std::uint32_t v = 0; v < face.m_nVertexCount; v++ )
		{
			const MeshVertex_t &vertex = mesh.m_Vertices[ face.m_nFirstVertex + v ];
			out[ face.m_nFirstVertex + v ] = { static_cast<float>( pRect->m_nX ) + ( vertex.m_Luxel[ 0 ] - pRect->m_flMinU ) / flStep + 0.5f, static_cast<float>( pRect->m_nY ) + ( vertex.m_Luxel[ 1 ] - pRect->m_flMinV ) / flStep + 0.5f, 0.0f, LIGHT_KIND_LIGHTMAP };
		}
	}
	return out;
}

namespace
{

static_assert( sizeof( TraceTriangle_t ) == 64, "vt_lighting's Triangle is laid out as TraceTriangle_t" );

//-----------------------------------------------------------------------------
// Purpose: A whole bake made in Rust (src/rust/vt_lighting) from what this bake read: its faces
//          with their places in the atlas, the triangles in the way of light, the solids for
//          buried luxels and the lights. Its light comes back and is made into the result here,
//          as the C++ bake's is; the props and sprites are lit through it, the overlays here
//          (they only read the faces' light). nullptr when cancelled.
//-----------------------------------------------------------------------------
std::shared_ptr<const CLighting> BakeInRust( const CScene &scene, const Bake_t &bake, const std::vector<TraceTriangle_t> &triangles, std::size_t nTriangles, const LightingExtras_t &extras, std::vector<BakeStage_t> stages )
{
	const LightingOptions_t &options = *bake.m_pOptions;
	const auto toArray = []( Point_t p, double *pOut ) { std::copy( p.begin(), p.end(), pOut ); };
	std::vector<VtRsLightingFace_t> faces( bake.m_Faces.size() );
	std::vector<VtRsLightingCorner_t> corners;
	for ( std::size_t f = 0; f < bake.m_Faces.size(); f++ )
	{
		const BakeFace_t &face = bake.m_Faces[ f ];
		VtRsLightingFace_t &out = faces[ f ];
		out = VtRsLightingFace_t{};
		out.m_nX = face.m_nX;
		out.m_nY = face.m_nY;
		out.m_nWidth = face.m_nWidth;
		out.m_nHeight = face.m_nHeight;
		out.m_flMinU = face.m_flMinU;
		out.m_flMinV = face.m_flMinV;
		out.m_Reflectivity[ 0 ] = face.m_vecReflectivity.m_flX;
		out.m_Reflectivity[ 1 ] = face.m_vecReflectivity.m_flY;
		out.m_Reflectivity[ 2 ] = face.m_vecReflectivity.m_flZ;
		toArray( face.m_Bounds.m_Mins, out.m_BoundsMin );
		toArray( face.m_Bounds.m_Maxs, out.m_BoundsMax );
		if ( face.m_Plane )
		{
			toArray( face.m_Plane->m_Normal, out.m_PlaneNormal );
			out.m_flPlaneDistance = face.m_Plane->m_flDistance;
			out.m_bHasPlane = 1;
		}
		out.m_bLit = face.m_bLit ? 1 : 0;
		out.m_bSky = face.m_bSky ? 1 : 0;
		out.m_nFirstCorner = static_cast<std::uint32_t>( corners.size() );
		const bool bCorners = face.m_bLit && face.m_pMesh;
		for ( const std::uint32_t t : bCorners ? std::span<const std::uint32_t>{ face.m_Triangles } : std::span<const std::uint32_t>{} )
		{
			for ( std::size_t k = 0; k < 3; k++ )
			{
				const MeshVertex_t &vertex = face.m_pMesh->m_Vertices[ face.m_pMesh->m_Indices[ t * 3 + k ] ];
				corners.push_back( { { vertex.m_vecPosition.m_flX, vertex.m_vecPosition.m_flY, vertex.m_vecPosition.m_flZ }, { vertex.m_vecNormal.m_flX, vertex.m_vecNormal.m_flY, vertex.m_vecNormal.m_flZ }, { vertex.m_Luxel[ 0 ], vertex.m_Luxel[ 1 ] } } );
			}
		}
		out.m_nCornerCount = static_cast<std::uint32_t>( corners.size() ) - out.m_nFirstCorner;
	}
	std::vector<VtRsLightingVolume_t> volumes;
	std::vector<VtRsLightingPlane_t> planes;
	CSolids( bake ).ForEachUsed( [ & ]( const Box_t &bounds, std::span<const std::pair<Point_t, Point_t>> on ) {
		VtRsLightingVolume_t &volume = volumes.emplace_back();
		toArray( bounds.m_Mins, volume.m_BoundsMin );
		toArray( bounds.m_Maxs, volume.m_BoundsMax );
		volume.m_nFirstPlane = static_cast<std::uint32_t>( planes.size() );
		volume.m_nPlaneCount = static_cast<std::uint32_t>( on.size() );
		for ( const auto &[ point, normal ] : on )
		{
			VtRsLightingPlane_t &plane = planes.emplace_back();
			toArray( point, plane.m_Point );
			toArray( normal, plane.m_Normal );
		}
	} );
	std::vector<VtRsLightingLight_t> lights( bake.m_Lights.size() );
	for ( std::size_t l = 0; l < lights.size(); l++ )
	{
		const Light_t &light = bake.m_Lights[ l ];
		VtRsLightingLight_t &out = lights[ l ];
		out = VtRsLightingLight_t{};
		out.m_nKind = static_cast<std::uint32_t>( light.m_nType );
		out.m_nFace = light.m_nFace;
		toArray( light.m_Origin, out.m_Origin );
		toArray( light.m_Direction, out.m_Direction );
		out.m_flConstant = light.m_flConstant;
		out.m_flLinear = light.m_flLinear;
		out.m_flQuadratic = light.m_flQuadratic;
		out.m_flCapDistance = light.m_flCapDistance;
		out.m_flFadeStart = light.m_flFadeStart;
		out.m_flFadeEnd = light.m_flFadeEnd;
		out.m_flInnerCos = light.m_flInnerCos;
		out.m_flOuterCos = light.m_flOuterCos;
		out.m_flExponent = light.m_flExponent;
		out.m_flSunSpread = light.m_flSunSpread;
		out.m_flReach = light.m_flReach;
		out.m_Intensity[ 0 ] = light.m_vecIntensity.m_flX;
		out.m_Intensity[ 1 ] = light.m_vecIntensity.m_flY;
		out.m_Intensity[ 2 ] = light.m_vecIntensity.m_flZ;
		out.m_bNamed = light.m_bNamed ? 1 : 0;
	}
	struct Context_t
	{
		const CScene *m_pScene;
		const Bake_t *m_pBake;
	} context{ &scene, &bake };
	VtRsLightingIn_t in{};
	in.m_Options.m_nBounces = options.m_nBounces;
	in.m_Options.m_nSkySamples = options.m_nSkySamples;
	in.m_Options.m_nSkySpacing = options.m_nSkySpacing;
	in.m_Options.m_nBounceSamples = options.m_nBounceSamples;
	in.m_Options.m_nBounceSpacing = options.m_nBounceSpacing;
	in.m_Options.m_nStep = bake.m_nStep;
	in.m_Options.m_nWidth = bake.m_nWidth;
	in.m_Options.m_nHeight = bake.m_nHeight;
	in.m_Options.m_flRadius = options.m_flRadius;
	toArray( options.m_Centre, in.m_Options.m_Centre );
	in.m_Options.m_bConverge = options.m_bConverge ? 1 : 0;
	in.m_Options.m_bSmoothShadows = options.m_bSmoothShadows ? 1 : 0;
	in.m_pFaces = faces.data();
	in.m_nFaces = faces.size();
	in.m_pCorners = corners.data();
	in.m_nCorners = corners.size();
	in.m_pTriangles = triangles.data();
	in.m_nTriangles = triangles.size();
	in.m_pVolumes = volumes.data();
	in.m_nVolumes = volumes.size();
	in.m_pPlanes = planes.data();
	in.m_nPlanes = planes.size();
	in.m_pLights = lights.data();
	in.m_nLights = lights.size();
	in.m_pCancel = options.m_pCancel;
	in.m_pContext = &context;
	in.m_pfnProgress = []( void *pContext, std::int32_t nPercent, const std::uint8_t *pStage, std::size_t nStage ) {
		static_cast<Context_t *>( pContext )->m_pBake->Progress( nPercent, std::string_view( reinterpret_cast<const char *>( pStage ), nStage ) );
	};
	if ( options.m_pfnPartial )
	{
		in.m_pfnPartial = []( void *pContext, const float *pDirect, std::size_t nTexels ) {
			const Context_t &here = *static_cast<Context_t *>( pContext );
			std::vector<Rgb_t> direct( nTexels );
			std::memcpy( direct.data(), pDirect, nTexels * sizeof( Rgb_t ) );
			here.m_pBake->m_pOptions->m_pfnPartial( MakeResult( *here.m_pScene, *here.m_pBake, direct, {} ) );
		};
	}
	const std::unique_ptr<VtRsLighting_t, void ( * )( VtRsLighting_t * )> pRust( vt_rs_lighting_bake( &in ), &vt_rs_lighting_free );
	if ( !pRust )
	{
		return nullptr;
	}
	auto stageStart = std::chrono::steady_clock::now();
	for ( std::size_t n = 0; n < vt_rs_lighting_stage_count( pRust.get() ); n++ )
	{
		const std::uint8_t *pName = nullptr;
		std::size_t nName = 0;
		const double flMs = vt_rs_lighting_stage( pRust.get(), n, &pName, &nName );
		stages.push_back( { std::string( reinterpret_cast<const char *>( pName ), nName ), flMs } );
	}
	const auto endStage = [ & ]( std::string szName ) {
		const auto now = std::chrono::steady_clock::now();
		stages.push_back( { std::move( szName ), std::chrono::duration<double, std::milli>( now - stageStart ).count() } );
		stageStart = now;
	};
	const auto copyLight = [ & ]( bool bBounced ) {
		std::size_t nTexels = 0;
		const float *pLight = vt_rs_lighting_light( pRust.get(), bBounced, &nTexels );
		std::vector<Rgb_t> light( nTexels );
		std::memcpy( light.data(), pLight, nTexels * sizeof( Rgb_t ) );
		return light;
	};
	std::vector<Rgb_t> direct = copyLight( false );
	std::vector<Rgb_t> bounced = copyLight( true );
	std::shared_ptr<CLighting> pLighting = MakeResult( scene, bake, direct, bounced );
	endStage( "The atlas" );
	if ( !extras.m_Props.empty() || !extras.m_Overlays.empty() || !extras.m_Points.empty() )
	{
		bake.Progress( 95, "Props and overlays" );
		for ( const std::shared_ptr<const CMapMesh> &pMesh : extras.m_Props )
		{
			if ( !pMesh || pLighting->m_Extras.contains( pMesh.get() ) )
			{
				continue;
			}
			std::vector<std::array<float, 3>> positions( pMesh->m_Vertices.size() );
			std::vector<std::array<float, 3>> normals( pMesh->m_Vertices.size() );
			for ( std::size_t v = 0; v < positions.size(); v++ )
			{
				const MeshVertex_t &vertex = pMesh->m_Vertices[ v ];
				positions[ v ] = { vertex.m_vecPosition.m_flX, vertex.m_vecPosition.m_flY, vertex.m_vecPosition.m_flZ };
				normals[ v ] = { vertex.m_vecNormal.m_flX, vertex.m_vecNormal.m_flY, vertex.m_vecNormal.m_flZ };
			}
			auto pVertices = std::make_shared<std::vector<LightVertex_t>>( positions.size() );
			vt_rs_lighting_prop_vertices( pRust.get(), reinterpret_cast<const float *>( positions.data() ), reinterpret_cast<const float *>( normals.data() ), positions.size(), reinterpret_cast<float *>( pVertices->data() ) );
			pLighting->m_Extras[ pMesh.get() ] = std::move( pVertices );
			pLighting->m_ExtraMeshes.push_back( pMesh );
		}
		if ( !extras.m_Overlays.empty() )
		{
			std::vector<Rgb_t> total = direct;
			for ( std::size_t n = 0; n < total.size(); n++ )
			{
				for ( std::size_t k = 0; k < 3; k++ )
				{
					total[ n ][ k ] += bounced[ n ][ k ];
				}
			}
			const CTracer surfaces = LitSurfaces( bake );
			for ( const std::shared_ptr<const CMapMesh> &pMesh : extras.m_Overlays )
			{
				if ( pMesh && !pLighting->m_Extras.contains( pMesh.get() ) )
				{
					pLighting->m_Extras[ pMesh.get() ] = std::make_shared<const std::vector<LightVertex_t>>( LightOverlayVertices( bake, surfaces, total, *pMesh ) );
					pLighting->m_ExtraMeshes.push_back( pMesh );
				}
			}
		}
		for ( const auto &[ nObject, origin ] : extras.m_Points )
		{
			std::array<float, 3> light{};
			vt_rs_lighting_point( pRust.get(), origin.data(), nObject, light.data() );
			pLighting->m_Points[ nObject ] = light;
		}
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		endStage( "Props, overlays and sprites" );
	}
	pLighting->m_Stages = std::move( stages );
	pLighting->m_nTriangles = nTriangles;
	pLighting->m_bBakedInRust = true;
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		if ( face.m_bLit )
		{
			pLighting->m_nLuxels += static_cast<std::size_t>( face.m_nWidth ) * static_cast<std::size_t>( face.m_nHeight );
		}
	}
	bake.Progress( 100, "Done" );
	return pLighting;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Places every lit face's luxels in an atlas (coarser when there are too many),
//          builds the tracer from the faces that block light, then lights each luxel straight
//          from the lights, and bounces that light between faces pass by pass. Bounced light
//          is gathered on a sparser grid and smoothed back over the luxels, as it changes
//          slowly across a face. A whole bake is handed to Rust (BakeInRust) once the faces and
//          triangles are gathered; a bake after an edit lights again here what the edit changed.
//-----------------------------------------------------------------------------
std::shared_ptr<const CLighting> BakeLighting( const CScene &scene, std::span<const LightMaterial_t> materials, const LightingOptions_t &options, const LightingExtras_t &extras )
{
	Bake_t bake;
	bake.m_pOptions = &options;
	// Each stage's time, from the end of the one before.
	std::vector<BakeStage_t> stages;
	auto stageStart = std::chrono::steady_clock::now();
	const auto endStage = [ & ]( std::string szName ) {
		const auto now = std::chrono::steady_clock::now();
		stages.push_back( { std::move( szName ), std::chrono::duration<double, std::milli>( now - stageStart ).count() } );
		stageStart = now;
	};
	bake.Progress( 0, "Reading lights" );
	bake.m_Lights = ReadLights( scene.m_Map, options.m_bHdr );

	// The solids as they stand now (not the meshes as read with edits beside them).
	std::vector<MeshSolid_t> solids;
	const auto &mapSolids = std::as_const( scene.m_Map.m_Solids );
	for ( std::size_t i = 0; i < mapSolids.size() && i < scene.m_Solids.size(); i++ )
	{
		if ( !mapSolids[ i ].m_bDeleted )
		{
			solids.push_back( { static_cast<std::uint32_t>( i ), static_cast<std::uint32_t>( i ), &std::as_const( scene.m_Solids )[ i ] } );
		}
	}
	const CMapMesh live = BuildMesh( scene.m_Map, std::span<const MeshSolid_t>{ solids } );
	if ( bake.IsCancelled() )
	{
		return nullptr;
	}
	std::vector<LightMaterial_t> known( scene.m_Materials.size() );
	std::vector<std::string> names( scene.m_Materials.size() );
	for ( std::size_t i = 0; i < known.size(); i++ )
	{
		known[ i ] = i < materials.size() && materials[ i ].m_bKnown ? materials[ i ] : GuessLightMaterial( scene.m_Materials[ i ] );
		names[ i ] = scene.m_Materials[ i ];
		std::ranges::transform( names[ i ], names[ i ].begin(), []( unsigned char ch ) { return static_cast<char>( ch == '\\' ? '/' : std::tolower( ch ) ); } );
		if ( options.m_Rad.m_NoShadow.contains( names[ i ] ) )
		{
			known[ i ].m_bBlocks = false;
		}
	}
	CollectFaces( scene, live, known, bake );
	AddTextureLights( scene, known, names, options, bake );
	// What this bake reads of each face, for the next one; and against the bake before, what
	// changed since: the faces that differ, where they are and where they were.
	bake.m_nLightsHash = HashLights( bake.m_Lights );
	std::vector<TraceTriangle_t> propTriangles = PropTriangles( scene, extras );
	bake.m_nSettingsHash = HashSettings( options, extras.m_bPropShadows );
	Dirty_t dirty;
	const auto pBakedTriangles = std::make_shared<std::vector<std::array<float, 9>>>();
	std::vector<std::uint64_t> hashes( bake.m_Faces.size(), 0 );
	for ( std::size_t f = 0; f < bake.m_Faces.size(); f++ )
	{
		const BakeFace_t &face = bake.m_Faces[ f ];
		if ( face.m_bInstance )
		{
			HashValue( bake.m_nInstanceHash, HashFace( face ) );
			continue;
		}
		const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
		hashes[ f ] = HashFace( face );
		CLighting::BakedFace_t baked{ FaceRef_t{ meshFace.m_nSolid, meshFace.m_nSide }, face.m_Bounds, hashes[ f ] };
		if ( face.m_bBlocks )
		{
			baked.m_nFirstTriangle = static_cast<std::uint32_t>( pBakedTriangles->size() );
			baked.m_nTriangles = static_cast<std::uint32_t>( face.m_Triangles.size() );
			for ( const std::uint32_t t : face.m_Triangles )
			{
				std::array<float, 9> corners{};
				for ( std::size_t k = 0; k < 3; k++ )
				{
					const CVec3 vecCorner = face.m_pMesh->m_Vertices[ face.m_pMesh->m_Indices[ t * 3 + k ] ].m_vecPosition;
					corners[ k * 3 ] = vecCorner.m_flX;
					corners[ k * 3 + 1 ] = vecCorner.m_flY;
					corners[ k * 3 + 2 ] = vecCorner.m_flZ;
				}
				pBakedTriangles->push_back( corners );
			}
		}
		bake.m_Baked.push_back( baked );
	}
	// Each prop that casts a shadow is read as a face of its own (PROP_SOLID, its object), so
	// that one moved, come or gone changes the light only where its shadow falls, as a solid's
	// face does.
	{
		std::map<std::uint32_t, std::vector<const TraceTriangle_t *>> byObject;
		for ( const TraceTriangle_t &triangle : propTriangles )
		{
			byObject[ triangle.m_nFace ].push_back( &triangle );
		}
		for ( const auto &[ nObject, triangles ] : byObject )
		{
			CLighting::BakedFace_t baked{ FaceRef_t{ CLighting::PROP_SOLID, nObject }, {}, 0xcbf29ce484222325ull };
			baked.m_nFirstTriangle = static_cast<std::uint32_t>( pBakedTriangles->size() );
			baked.m_nTriangles = static_cast<std::uint32_t>( triangles.size() );
			for ( const TraceTriangle_t *pTriangle : triangles )
			{
				const TraceTriangle_t &triangle = *pTriangle;
				std::array<float, 9> corners{};
				for ( std::size_t k = 0; k < 3; k++ )
				{
					corners[ k ] = triangle.m_V0[ k ];
					corners[ 3 + k ] = triangle.m_V0[ k ] + triangle.m_E1[ k ];
					corners[ 6 + k ] = triangle.m_V0[ k ] + triangle.m_E2[ k ];
				}
				for ( std::size_t c = 0; c < 3; c++ )
				{
					baked.m_Bounds.Add( Point_t{ corners[ c * 3 ], corners[ c * 3 + 1 ], corners[ c * 3 + 2 ] } );
				}
				HashValue( baked.m_nHash, triangle.m_V0 );
				HashValue( baked.m_nHash, triangle.m_E1 );
				HashValue( baked.m_nHash, triangle.m_E2 );
				pBakedTriangles->push_back( corners );
			}
			bake.m_Baked.push_back( baked );
		}
	}
	bake.m_pBakedTriangles = pBakedTriangles;
	std::ranges::sort( bake.m_Baked, {}, &CLighting::BakedFace_t::m_Face );
	// Where this bake starts from: the bake before, or one of the earlier bakes handed along
	// that read more nearly what this one reads (an undo, a setting put back, the map opened
	// again). One that read just the same is the answer as it stands.
	const auto usable = [ & ]( const CLighting *pCandidate ) {
		return pCandidate && pCandidate->m_nWidth > 0 && pCandidate->m_pBakedTriangles && pCandidate->m_nInstanceHash == bake.m_nInstanceHash;
	};
	const auto differences = [ & ]( const CLighting &candidate ) {
		std::size_t nDifferent = candidate.m_nLightsHash != bake.m_nLightsHash ? 1 : 0;
		std::size_t i = 0;
		std::size_t j = 0;
		while ( i < bake.m_Baked.size() && j < candidate.m_Baked.size() )
		{
			const CLighting::BakedFace_t &now = bake.m_Baked[ i ];
			const CLighting::BakedFace_t &before = candidate.m_Baked[ j ];
			if ( now.m_Face == before.m_Face )
			{
				nDifferent += now.m_nHash != before.m_nHash || before.m_bStale ? 1 : 0;
				i++;
				j++;
			}
			else
			{
				nDifferent++;
				( now.m_Face < before.m_Face ? i : j )++;
			}
		}
		return nDifferent + ( bake.m_Baked.size() - i ) + ( candidate.m_Baked.size() - j );
	};
	std::vector<std::shared_ptr<const CLighting>> renamed;
	const CLighting *pPrevious = usable( options.m_pPrevious.get() ) ? options.m_pPrevious.get() : nullptr;
	std::size_t nDifferences = pPrevious ? differences( *pPrevious ) : std::numeric_limits<std::size_t>::max();
	for ( const std::shared_ptr<const CLighting> &pEarlier : options.m_Cache )
	{
		if ( !usable( pEarlier.get() ) || pEarlier->m_bUnfinished || pEarlier->m_nSettingsHash != bake.m_nSettingsHash )
		{
			continue;
		}
		const CLighting *pCandidate = pEarlier.get();
		if ( pCandidate->m_bLoaded )
		{
			renamed.push_back( RenameLoaded( *pCandidate, bake.m_Baked ) );
			pCandidate = renamed.back().get();
		}
		// Too unlike this map (a tenth of its faces differ, on a map of any size) is no start:
		// lighting again what each difference can have changed would come to more than a
		// whole bake.
		const std::size_t nDifferent = differences( *pCandidate );
		if ( nDifferent < nDifferences && nDifferent <= std::max<std::size_t>( bake.m_Baked.size() / 10, 64 ) )
		{
			pPrevious = pCandidate;
			nDifferences = nDifferent;
		}
	}
	if ( pPrevious && nDifferences == 0 && !pPrevious->m_bUnfinished && pPrevious->m_nSettingsHash == bake.m_nSettingsHash )
	{
		const auto lit = [ & ]( const std::shared_ptr<const CMapMesh> &pMesh ) {
			const auto found = pMesh ? pPrevious->m_Extras.find( pMesh.get() ) : pPrevious->m_Extras.end();
			return !pMesh || ( found != pPrevious->m_Extras.end() && found->second && found->second->size() == pMesh->m_Vertices.size() );
		};
		if ( std::ranges::all_of( extras.m_Props, lit ) && std::ranges::all_of( extras.m_Overlays, lit ) && std::ranges::all_of( extras.m_Points, [ & ]( const auto &point ) { return pPrevious->m_Points.contains( point.first ); } ) )
		{
			auto pSame = std::make_shared<CLighting>( *pPrevious );
			pSame->m_nRevision = scene.m_nRevision;
			pSame->m_pInstanceMesh = scene.m_pInstanceMesh;
			pSame->m_Unlit.resize( known.size() );
			for ( std::size_t i = 0; i < known.size(); i++ )
			{
				pSame->m_Unlit[ i ] = !known[ i ].m_bLit;
			}
			pSame->m_nKeptFaces = pPrevious->m_nKeptFaces + pPrevious->m_nRelitFaces;
			pSame->m_nRelitFaces = 0;
			pSame->m_nLuxels = 0;
			pSame->m_bFromEarlier = true;
			pSame->m_Extras.clear();
			pSame->m_ExtraMeshes.clear();
			for ( const auto *pMeshes : { &extras.m_Props, &extras.m_Overlays } )
			{
				for ( const std::shared_ptr<const CMapMesh> &pMesh : *pMeshes )
				{
					if ( pMesh && !pSame->m_Extras.contains( pMesh.get() ) )
					{
						pSame->m_Extras[ pMesh.get() ] = pPrevious->m_Extras.at( pMesh.get() );
						pSame->m_ExtraMeshes.push_back( pMesh );
					}
				}
			}
			endStage( "The same as an earlier bake" );
			pSame->m_Stages = std::move( stages );
			bake.Progress( 100, "Done" );
			return pSame;
		}
	}
	if ( pPrevious && pPrevious->m_nLightsHash != bake.m_nLightsHash )
	{
		// Lights changed: those the bake before doesn't have as they are now, and those of
		// its own that are no more. Each lights again what its light lands on. The sun and the
		// sky's ambient reach everything.
		std::unordered_map<std::uint64_t, int> before;
		for ( const Light_t &light : pPrevious->m_BakedLights )
		{
			before[ HashLight( light ) ]++;
		}
		bool bEverywhere = false;
		const auto changed = [ & ]( const Light_t &light, float flSign ) {
			bEverywhere = bEverywhere || light.m_nType == LightType_t::LIGHT_TYPE_SUN || light.m_nType == LightType_t::LIGHT_TYPE_SKY_AMBIENT;
			dirty.m_Lights.push_back( light );
			dirty.m_LightSigns.push_back( flSign );
		};
		for ( const Light_t &light : bake.m_Lights )
		{
			if ( const auto it = before.find( HashLight( light ) ); it != before.end() && it->second > 0 )
			{
				it->second--;
			}
			else
			{
				changed( light, 1.0f );
			}
		}
		for ( const Light_t &light : pPrevious->m_BakedLights )
		{
			if ( int &nLeft = before[ HashLight( light ) ]; nLeft > 0 )
			{
				nLeft--;
				changed( light, -1.0f );
			}
		}
		if ( bEverywhere || dirty.m_Lights.size() > MAX_CHANGED_LIGHTS )
		{
			pPrevious = nullptr;
			dirty.m_Lights.clear();
			dirty.m_LightSigns.clear();
		}
	}
	if ( pPrevious )
	{
		// The changed faces themselves, as they were and as they are, for the lines of light
		// they are on.
		std::vector<TraceTriangle_t> changed;
		const auto addChanged = [ &changed ]( const CLighting::BakedFace_t &baked, const std::vector<std::array<float, 9>> &from ) {
			for ( std::uint32_t t = 0; t < baked.m_nTriangles && baked.m_nFirstTriangle + t < from.size(); t++ )
			{
				const std::array<float, 9> &corners = from[ baked.m_nFirstTriangle + t ];
				TraceTriangle_t triangle;
				triangle.m_nFace = 0;
				triangle.m_V0 = { corners[ 0 ], corners[ 1 ], corners[ 2 ] };
				triangle.m_E1 = { corners[ 3 ] - corners[ 0 ], corners[ 4 ] - corners[ 1 ], corners[ 5 ] - corners[ 2 ] };
				triangle.m_E2 = { corners[ 6 ] - corners[ 0 ], corners[ 7 ] - corners[ 1 ], corners[ 8 ] - corners[ 2 ] };
				changed.push_back( triangle );
			}
		};
		for ( const CLighting::BakedFace_t &now : bake.m_Baked )
		{
			const CLighting::BakedFace_t *pBefore = FindBaked( pPrevious->m_Baked, now.m_Face );
			if ( !pBefore || pBefore->m_nHash != now.m_nHash )
			{
				dirty.Add( now.m_Bounds );
				addChanged( now, *pBakedTriangles );
				if ( pBefore )
				{
					dirty.Add( pBefore->m_Bounds );
					addChanged( *pBefore, *pPrevious->m_pBakedTriangles );
				}
			}
		}
		for ( const CLighting::BakedFace_t &before : pPrevious->m_Baked )
		{
			if ( !FindBaked( bake.m_Baked, before.m_Face ) )
			{
				dirty.Add( before.m_Bounds );
				addChanged( before, *pPrevious->m_pBakedTriangles );
			}
		}
		if ( !changed.empty() )
		{
			bake.m_Changed.Build( std::move( changed ) );
			bake.m_bChanged = true;
		}
	}
	// The bake before's place for a face, when it has one for it as it is now.
	const auto previousRect = [ & ]( const BakeFace_t &face ) -> const LightmapRect_t * {
		if ( !pPrevious )
		{
			return nullptr;
		}
		if ( face.m_bInstance )
		{
			return face.m_nFace < pPrevious->m_InstanceFaces.size() && pPrevious->m_InstanceFaces[ face.m_nFace ].m_nWidth > 0 ? &pPrevious->m_InstanceFaces[ face.m_nFace ] : nullptr;
		}
		const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
		const auto it = pPrevious->m_Faces.find( FaceRef_t{ meshFace.m_nSolid, meshFace.m_nSide } );
		return it != pPrevious->m_Faces.end() ? &it->second : nullptr;
	};
	for ( BakeFace_t &face : bake.m_Faces )
	{
		// Outside the radius: no luxels, but still in the way of light. One the bake before lit
		// stays lit.
		face.m_bLit = face.m_bLit && ( InRadius( options, face.m_Bounds ) || previousRect( face ) );
	}
	bake.m_Unlit.resize( known.size() );
	for ( std::size_t i = 0; i < known.size(); i++ )
	{
		bake.m_Unlit[ i ] = !known[ i ].m_bLit;
	}

	// The atlas: a step that keeps the luxels under the limit, and rows that fit.
	std::size_t nLuxels = 0;
	int nStep = std::max( options.m_nMinLuxelStep, 1 );
	for ( ;; nStep *= 2 )
	{
		nLuxels = 0;
		for ( const BakeFace_t &face : bake.m_Faces )
		{
			if ( face.m_bLit )
			{
				nLuxels += static_cast<std::size_t>( LuxelSpan( face.m_flMinU, face.m_flMaxU, nStep ) ) * static_cast<std::size_t>( LuxelSpan( face.m_flMinV, face.m_flMaxV, nStep ) );
			}
		}
		if ( nLuxels <= options.m_nMaxLuxels || nStep >= 64 )
		{
			break;
		}
	}
	constexpr int MAX_SIZE = 16384;
	int nWidth = 256;
	while ( nWidth < MAX_SIZE && static_cast<double>( nWidth ) * nWidth < static_cast<double>( nLuxels ) * 1.3 )
	{
		nWidth *= 2;
	}
	int nHeight = 1;
	while ( !PackAtlas( bake.m_Faces, nStep, nWidth, MAX_SIZE, nHeight ) )
	{
		if ( nWidth < MAX_SIZE )
		{
			nWidth *= 2;
		}
		else if ( nStep < 1024 )
		{
			nStep *= 2;
		}
		else
		{
			return nullptr;
		}
	}
	bake.m_nStep = nStep;
	bake.m_nWidth = nWidth;
	bake.m_nHeight = nHeight;
	// Luxels of another size can't be kept.
	if ( pPrevious && pPrevious->m_nStep != nStep )
	{
		pPrevious = nullptr;
	}
	endStage( "Faces and the atlas" );

	bake.Progress( 5, "Building the tracer" );
	std::vector<TraceTriangle_t> triangles;
	for ( std::size_t f = 0; f < bake.m_Faces.size(); f++ )
	{
		const BakeFace_t &face = bake.m_Faces[ f ];
		if ( !face.m_bBlocks )
		{
			continue;
		}
		const CMapMesh &mesh = *face.m_pMesh;
		for ( const std::uint32_t t : face.m_Triangles )
		{
			TraceTriangle_t triangle;
			triangle.m_nFace = static_cast<std::uint32_t>( f );
			std::array<CVec3, 3> corners;
			for ( std::size_t k = 0; k < 3; k++ )
			{
				const MeshVertex_t &vertex = mesh.m_Vertices[ mesh.m_Indices[ t * 3 + k ] ];
				corners[ k ] = vertex.m_vecPosition;
				triangle.m_Luxels[ k ] = vertex.m_Luxel;
			}
			triangle.m_V0 = { corners[ 0 ].m_flX, corners[ 0 ].m_flY, corners[ 0 ].m_flZ };
			triangle.m_E1 = { corners[ 1 ].m_flX - corners[ 0 ].m_flX, corners[ 1 ].m_flY - corners[ 0 ].m_flY, corners[ 1 ].m_flZ - corners[ 0 ].m_flZ };
			triangle.m_E2 = { corners[ 2 ].m_flX - corners[ 0 ].m_flX, corners[ 2 ].m_flY - corners[ 0 ].m_flY, corners[ 2 ].m_flZ - corners[ 0 ].m_flZ };
			triangles.push_back( triangle );
		}
	}
	// prop_static's models cast shadows: one face stands for them all, lit by nothing and
	// bouncing nothing.
	if ( !propTriangles.empty() )
	{
		const auto nPropFace = static_cast<std::uint32_t>( bake.m_Faces.size() );
		bake.m_Faces.emplace_back();
		for ( TraceTriangle_t &triangle : propTriangles )
		{
			triangle.m_nFace = nPropFace;
		}
		triangles.insert( triangles.end(), propTriangles.begin(), propTriangles.end() );
		std::vector<TraceTriangle_t>().swap( propTriangles );
	}
	const std::size_t nTriangles = triangles.size();
	// Nothing to start from: a whole bake, made in Rust. A bake after an edit goes on here.
	if ( !pPrevious )
	{
		if ( !options.m_bDraftFirst || !options.m_pfnPartial || nLuxels < options.m_nDraftMinLuxels )
		{
			return BakeInRust( scene, bake, triangles, nTriangles, extras, std::move( stages ) );
		}
		// The draft: the same map, a coarser atlas (each halving of the step quarters the
		// luxels, so this is two steps or more), fewer rays and bounces. Converging still
		// estimates the bounces not made, so it is about as bright as the bake that follows.
		LightingOptions_t draft = options;
		draft.m_bDraftFirst = false;
		draft.m_pPrevious.reset();
		draft.m_Cache.clear();
		draft.m_pfnPartial = nullptr;
		// The step doubled twice, not a luxel budget: every face keeps a few luxels however
		// coarse the step, so on a map of many small faces a budget runs the step to its end.
		draft.m_nMinLuxelStep = bake.m_nStep * 4;
		draft.m_nBounces = std::min( options.m_nBounces, 2 );
		draft.m_bSmoothShadows = false;
		draft.m_nSkySamples = std::min( options.m_nSkySamples, 12 );
		draft.m_nBounceSamples = std::min( options.m_nBounceSamples, 8 );
		draft.m_nSkySpacing = std::max( options.m_nSkySpacing, 2 );
		draft.m_nBounceSpacing = std::max( options.m_nBounceSpacing, 4 );
		if ( options.m_pfnProgress )
		{
			draft.m_pfnProgress = [ &options ]( int nPercent, std::string_view szStage ) { options.m_pfnProgress( nPercent, "Draft: " + std::string{ szStage } ); };
		}
		const auto draftStart = std::chrono::steady_clock::now();
		std::shared_ptr<const CLighting> pDraft = BakeLighting( scene, materials, draft, extras );
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		if ( pDraft )
		{
			options.m_pfnPartial( pDraft );
		}
		stageStart = draftStart;
		endStage( "The draft" );
		LightingOptions_t whole = options;
		whole.m_pfnPartial = nullptr;
		bake.m_pOptions = &whole;
		return BakeInRust( scene, bake, triangles, nTriangles, extras, std::move( stages ) );
	}
	std::vector<TraceTriangle_t> skyTriangles;
	for ( const TraceTriangle_t &triangle : triangles )
	{
		if ( triangle.m_nFace < bake.m_Faces.size() && bake.m_Faces[ triangle.m_nFace ].m_bSky )
		{
			skyTriangles.push_back( triangle );
		}
	}
	for ( const TraceTriangle_t &triangle : skyTriangles )
	{
		Point_t origin{}, edge1{}, edge2{};
		for ( std::size_t k = 0; k < 3; k++ )
		{
			origin[ k ] = triangle.m_V0[ k ];
			edge1[ k ] = triangle.m_E1[ k ];
			edge2[ k ] = triangle.m_E2[ k ];
		}
		bake.m_SkyBounds.Add( origin );
		bake.m_SkyBounds.Add( Add( origin, edge1 ) );
		bake.m_SkyBounds.Add( Add( origin, edge2 ) );
	}
	// The bake before's tracers when its faces are in the way just as these are (an edit of
	// lights or settings alone), else built.
	std::uint64_t nTracerHash = 0xcbf29ce484222325ull;
	HashValue( nTracerHash, static_cast<std::uint64_t>( triangles.size() ) );
	for ( const TraceTriangle_t &triangle : triangles )
	{
		HashValue( nTracerHash, triangle );
	}
	HashValue( nTracerHash, static_cast<std::uint64_t>( skyTriangles.size() ) );
	for ( const TraceTriangle_t &triangle : skyTriangles )
	{
		HashValue( nTracerHash, triangle.m_nFace );
	}
	std::shared_ptr<const BakeTracers_t> pTracers;
	const auto take = [ & ]( const std::shared_ptr<const CLighting> &pEarlier ) {
		if ( !pTracers && pEarlier && pEarlier->m_pTracers && pEarlier->m_pTracers->m_nHash == nTracerHash )
		{
			pTracers = pEarlier->m_pTracers;
		}
	};
	take( options.m_pPrevious );
	std::ranges::for_each( options.m_Cache, take );
	const bool bTracersKept = pTracers != nullptr;
	if ( !pTracers )
	{
		auto pBuilt = std::make_shared<BakeTracers_t>();
		pBuilt->m_Sky.Build( skyTriangles );
		pBuilt->m_World.Build( std::move( triangles ) );
		pBuilt->m_nHash = nTracerHash;
		pTracers = std::move( pBuilt );
	}
	std::vector<TraceTriangle_t>().swap( triangles );
	bake.m_pTracers = pTracers;
	bake.m_pTracer = &pTracers->m_World;
	bake.m_pSkyTracer = &pTracers->m_Sky;
	endStage( bTracersKept ? "The tracer (the bake before's)" : "The tracer" );
	if ( bake.IsCancelled() )
	{
		return nullptr;
	}
	if ( pPrevious && !dirty.m_Lights.empty() )
	{
		// A few changed lights (one moved: as it was and as it is) all go by the most rays any
		// of them takes, so that the versions of one light cancel out. Many go by their own.
		constexpr std::size_t SHARED_RAYS = 16;
		std::size_t nRays = 0;
		if ( dirty.m_Lights.size() <= SHARED_RAYS )
		{
			Landing_t ignored;
			for ( const Light_t &light : dirty.m_Lights )
			{
				nRays = std::max( nRays, AddLightLanding( bake, light, 1.0f, ignored, 0, true ) );
			}
		}
		for ( std::size_t l = 0; l < dirty.m_Lights.size(); l++ )
		{
			AddLightLanding( bake, dirty.m_Lights[ l ], dirty.m_LightSigns[ l ], dirty.m_Landing, nRays );
		}
		endStage( "Where the changed lights land" );
	}

	ParallelFor( bake.m_Faces.size(), 64, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		for ( std::size_t f = nBegin; f < nEnd && !bake.IsCancelled(); f++ )
		{
			BakeFace_t &face = bake.m_Faces[ f ];
			if ( !face.m_bLit )
			{
				continue;
			}
			// Kept: the bake before has it as it is now, luxel for luxel, and nothing that changed
			// can have changed its light.
			if ( const LightmapRect_t *pRect = previousRect( face ); pRect && pRect->m_nWidth == face.m_nWidth && pRect->m_nHeight == face.m_nHeight && pRect->m_flMinU == face.m_flMinU && pRect->m_flMinV == face.m_flMinV )
			{
				const MeshFace_t &meshFace = face.m_pMesh->m_Faces[ face.m_nFace ];
				const CLighting::BakedFace_t *pBefore = face.m_bInstance ? nullptr : FindBaked( pPrevious->m_Baked, FaceRef_t{ meshFace.m_nSolid, meshFace.m_nSide } );
				if ( face.m_bInstance || ( pBefore && pBefore->m_nHash == hashes[ f ] ) )
				{
					// One an unfinished bake hadn't reached is lit whatever this edit changed.
					const bool bStale = pBefore && pBefore->m_bStale;
					if ( !bStale && !IsAffected( bake, dirty, face.m_Bounds ) )
					{
						face.m_bKept = true;
						continue;
					}
					face.m_pBefore = pRect;
					face.m_bStale = bStale;
				}
			}
			PlaceSamples( face, nStep );
			for ( std::uint32_t l = 0; l < bake.m_Lights.size(); l++ )
			{
				const Light_t &light = bake.m_Lights[ l ];
				if ( ( light.m_nType != LightType_t::LIGHT_TYPE_POINT && light.m_nType != LightType_t::LIGHT_TYPE_SPOT && light.m_nType != LightType_t::LIGHT_TYPE_SURFACE ) || light.m_nFace == f )
				{
					continue;
				}
				// Within reach of its box, and (for a flat face) in front of it.
				double flOutside = 0.0;
				for ( std::size_t k = 0; k < 3; k++ )
				{
					const double flGap = std::max( { face.m_Bounds.m_Mins[ k ] - light.m_Origin[ k ], 0.0, light.m_Origin[ k ] - face.m_Bounds.m_Maxs[ k ] } );
					flOutside += flGap * flGap;
				}
				if ( flOutside > light.m_flReach * light.m_flReach )
				{
					continue;
				}
				if ( face.m_Plane && face.m_Plane->Distance( light.m_Origin ) <= 0.0 )
				{
					continue;
				}
				face.m_Lights.push_back( l );
			}
		}
	} );
	if ( bake.IsCancelled() )
	{
		return nullptr;
	}

	endStage( "Samples and the lights reaching them" );
	// A flat face's hemisphere is the same at each luxel. Testing actual sky vertices can
	// reject ceilings even when the sky's bounding box reaches in front of their plane.
	for ( BakeFace_t &face : bake.m_Faces )
	{
		if ( !face.m_Plane || face.m_Samples.empty() )
			continue;
		const LuxelSample_t &sample = face.m_Samples.front();
		const Point_t from = Add( sample.m_Position, Scale( sample.m_Normal, RAY_OFFSET ) );
		bool bPossible = false;
		for ( const TraceTriangle_t &triangle : skyTriangles )
		{
			Point_t origin{}, edge1{}, edge2{};
			for ( std::size_t k = 0; k < 3; k++ )
			{
				origin[ k ] = triangle.m_V0[ k ];
				edge1[ k ] = triangle.m_E1[ k ];
				edge2[ k ] = triangle.m_E2[ k ];
			}
			if ( Dot( Subtract( origin, from ), sample.m_Normal ) > 0.0 ||
				Dot( Subtract( Add( origin, edge1 ), from ), sample.m_Normal ) > 0.0 ||
				Dot( Subtract( Add( origin, edge2 ), from ), sample.m_Normal ) > 0.0 )
			{
				bPossible = true;
				break;
			}
		}
		if ( !bPossible )
			for ( LuxelSample_t &at : face.m_Samples )
				at.m_bSkyPossible = false;
	}
	std::vector<TraceTriangle_t>().swap( skyTriangles );
	endStage( "Faces that can see the sky" );
	{
		const CSolids solids( bake );
		ParallelFor( bake.m_Faces.size(), 16, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
			for ( std::size_t f = nBegin; f < nEnd && !bake.IsCancelled(); f++ )
			{
				for ( LuxelSample_t &sample : bake.m_Faces[ f ].m_Samples )
				{
					sample.m_bBuried = solids.Contains( Add( sample.m_Position, Scale( sample.m_Normal, RAY_OFFSET ) ) );
				}
			}
		} );
	}

	endStage( "Luxels inside solids" );
	const std::size_t nTexels = static_cast<std::size_t>( nWidth ) * static_cast<std::size_t>( nHeight );
	std::vector<Rgb_t> direct( nTexels, Rgb_t{} );
	std::vector<Rgb_t> source( nTexels, Rgb_t{} ); // what bounces: all but named lights' light
	// Starting from a bake before: the faces that keep its light, whole or (a wide floor with
	// the edit at one end of it) in the luxels the edit can't have changed.
	std::size_t nKept = 0;
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		nKept += face.m_bKept || face.m_pBefore ? 1 : 0;
	}
	// 1: the luxel isn't lit now (it keeps the bake before's light, or its chunk isn't the one
	// being lit).
	std::vector<std::uint8_t> keptTexels( nKept > 0 ? nTexels : 0, 1 );
	const auto lightBefore = [ & ]( const LightmapRect_t &rect, int i, int j ) {
		const std::size_t nFrom = ( static_cast<std::size_t>( rect.m_nY + j ) * static_cast<std::size_t>( pPrevious->m_nWidth ) + static_cast<std::size_t>( rect.m_nX + i ) ) * 4;
		return Rgb_t{ HalfToFloat( pPrevious->m_Texels[ nFrom ] ) * 255.0f, HalfToFloat( pPrevious->m_Texels[ nFrom + 1 ] ) * 255.0f, HalfToFloat( pPrevious->m_Texels[ nFrom + 2 ] ) * 255.0f };
	};
	// The direct light of some rows of a face's luxels. With a bake before, the luxels the edit
	// can't have changed are left as they are (that bake's light, put there first):
	// pastChanges is the face's LightsPastChanges. visibility: the whole face's, for its
	// shadows' edges afterwards (empty when they aren't smoothed).
	const std::size_t nSuns = static_cast<std::size_t>( std::ranges::count( bake.m_Lights, LightType_t::LIGHT_TYPE_SUN, &Light_t::m_nType ) );
	const auto visibilityWords = [ & ]( const BakeFace_t &face ) { return ( face.m_Lights.size() + nSuns * SUN_SPREAD_SAMPLES + 63 ) / 64; };
	const auto lightRows = [ & ]( std::size_t f, int nFromRow, int nToRow, std::span<std::uint64_t> visibility, std::span<const std::uint32_t> pastChanges, std::span<std::atomic<std::int8_t>> seen ) {
		const BakeFace_t &face = bake.m_Faces[ f ];
		const std::size_t nWords = visibilityWords( face );
		// What blocked each light last, tried first for the next luxel.
		std::vector<std::uint32_t> hints( face.m_Lights.size(), CTracer::NO_HINT );
		const bool bKeeps = face.m_pBefore && !face.m_bStale;
		const bool bBounces = bKeeps && dirty.m_Landing.Most( face.m_Bounds, true ) >= LIGHT_CHANGE * LANDING_SHARE;
		for ( int j = nFromRow; j < nToRow; j++ )
		{
			for ( int i = 0; i < face.m_nWidth; i++ )
			{
				const std::size_t nTexel = bake.TexelIndex( face, i, j );
				const LuxelSample_t &sample = face.m_Samples[ static_cast<std::size_t>( j * face.m_nWidth + i ) ];
				if ( bKeeps && !IsLuxelAffected( bake, dirty, face, sample, pastChanges, std::ranges::max( lightBefore( *face.m_pBefore, i, j ) ), bBounces, i, j, seen ) )
				{
					continue;
				}
				if ( !keptTexels.empty() )
				{
					keptTexels[ nTexel ] = 0;
				}
				if ( !sample.m_bBuried )
				{
					direct[ nTexel ] = DirectLight( bake, face.m_Lights, sample, static_cast<std::uint32_t>( nTexel ), &source[ nTexel ], true, hints, visibility.empty() ? std::span<std::uint64_t>{} : visibility.subspan( static_cast<std::size_t>( j * face.m_nWidth + i ) * nWords, nWords ) );
				}
			}
		}
	};
	const auto smoothFace = [ & ]( std::size_t f, std::span<const std::uint64_t> visibility ) {
		const BakeFace_t &face = bake.m_Faces[ f ];
		SmoothShadowEdges( bake, face, visibility, visibilityWords( face ), direct, source, face.m_pBefore ? std::span<const std::uint8_t>{ keptTexels } : std::span<const std::uint8_t>{} );
	};
	const std::vector<Point_t> skyDirs = CosineDirections( std::max( options.m_nSkySamples, 1 ) );
	const std::vector<Point_t> bounceDirs = CosineDirections( std::max( options.m_nBounceSamples, 1 ) );
	const auto ambient = std::ranges::find( bake.m_Lights, LightType_t::LIGHT_TYPE_SKY_AMBIENT, &Light_t::m_nType );
	const bool bSkyBounces = ambient != bake.m_Lights.end() && !ambient->m_bNamed;
	std::vector<Rgb_t> bounced( nTexels, Rgb_t{} );
	int nFirstPass = 0;
	if ( nKept > 0 )
	{
		// From the bake before: what it lit keeps that light to begin with, and what the edit
		// can have changed is lit again chunk by chunk, each one through (its direct light,
		// the sky's, and one gather of what bounces off everything as it stands) before the
		// next, so that what is seen first is done first and a bake cut short has whole chunks
		// to show for it. What bounces is source: a kept luxel's is all its light.
		ParallelFor( bake.m_Faces.size(), 64, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
			for ( std::size_t f = nBegin; f < nEnd; f++ )
			{
				const BakeFace_t &face = bake.m_Faces[ f ];
				const LightmapRect_t *pRect = !face.m_bLit ? nullptr : face.m_bKept ? previousRect( face )
																					: face.m_pBefore;
				for ( int j = 0; pRect && j < face.m_nHeight; j++ )
				{
					for ( int i = 0; i < face.m_nWidth; i++ )
					{
						const std::size_t nTexel = bake.TexelIndex( face, i, j );
						direct[ nTexel ] = source[ nTexel ] = lightBefore( *pRect, i, j );
					}
				}
			}
		} );
		endStage( "Light kept from the bake before" );
		// The faces with no light at all first (the ones the edit made or moved: until lit
		// they are drawn without any), then the nearest to where the map is looked at from.
		std::vector<std::uint32_t> todo;
		for ( std::size_t f = 0; f < bake.m_Faces.size(); f++ )
		{
			BakeFace_t &face = bake.m_Faces[ f ];
			if ( face.m_bLit && !face.m_bKept && !face.m_Samples.empty() )
			{
				face.m_bIdle = face.m_bPending = true;
				todo.push_back( static_cast<std::uint32_t>( f ) );
			}
		}
		std::vector<double> distance( bake.m_Faces.size(), 0.0 );
		if ( options.m_ViewPoint )
		{
			const Box_t eye{ *options.m_ViewPoint, *options.m_ViewPoint };
			for ( const std::uint32_t f : todo )
			{
				distance[ f ] = GapSquared( eye, bake.m_Faces[ f ].m_Bounds );
			}
		}
		std::ranges::stable_sort( todo, [ & ]( std::uint32_t a, std::uint32_t b ) {
			const bool bLitA = bake.m_Faces[ a ].m_pBefore != nullptr;
			const bool bLitB = bake.m_Faces[ b ].m_pBefore != nullptr;
			return bLitA != bLitB ? bLitB : distance[ a ] < distance[ b ];
		} );
		const auto eachTexel = [ & ]( std::span<const std::uint32_t> faces, auto &&visit ) {
			for ( const std::uint32_t f : faces )
			{
				const BakeFace_t &face = bake.m_Faces[ f ];
				for ( int j = 0; j < face.m_nHeight; j++ )
				{
					for ( int i = 0; i < face.m_nWidth; i++ )
					{
						visit( face, bake.TexelIndex( face, i, j ), i, j );
					}
				}
			}
		};
		// What a bake cut short leaves for the next: the chunks done, the rest marked, and the
		// bake before's props, overlays and points with those the edit can have changed named.
		std::optional<std::pair<std::set<const CMapMesh *>, std::set<std::uint32_t>>> stale;
		const auto show = [ & ] {
			if ( !stale )
			{
				stale.emplace( pPrevious->m_StaleExtras, pPrevious->m_StalePoints );
				for ( const std::shared_ptr<const CMapMesh> &pMesh : pPrevious->m_ExtraMeshes )
				{
					Box_t bounds;
					for ( const MeshVertex_t &vertex : pMesh->m_Vertices )
					{
						bounds.Add( ToPoint( vertex.m_vecPosition ) );
					}
					if ( IsAffected( bake, dirty, bounds ) )
					{
						stale->first.insert( pMesh.get() );
					}
				}
				for ( const auto &[ nObject, origin ] : extras.m_Points )
				{
					if ( IsAffected( bake, dirty, Box_t{ origin, origin } ) )
					{
						stale->second.insert( nObject );
					}
				}
			}
			const std::shared_ptr<CLighting> pPartial = MakeResult( scene, bake, direct, bounced );
			pPartial->m_bUnfinished = true;
			pPartial->m_Extras = pPrevious->m_Extras;
			pPartial->m_ExtraMeshes = pPrevious->m_ExtraMeshes;
			pPartial->m_Points = pPrevious->m_Points;
			pPartial->m_StaleExtras = stale->first;
			pPartial->m_StalePoints = stale->second;
			pPartial->m_nTriangles = nTriangles;
			options.m_pfnPartial( pPartial );
		};
		std::vector<Rgb_t> gathered( nTexels, Rgb_t{} );
		std::vector<std::uint8_t> relit( nTexels, 0 );
		std::array<double, 3> spent{}; // direct, sky, bounce
		auto lapStart = std::chrono::steady_clock::now();
		const auto lap = [ & ]( std::size_t nStage ) {
			const auto now = std::chrono::steady_clock::now();
			spent[ nStage ] += std::chrono::duration<double, std::milli>( now - lapStart ).count();
			lapStart = now;
		};
		auto shown = lapStart;
		std::size_t nChunks = 0;
		for ( std::size_t nFrom = 0; nFrom < todo.size(); nChunks++ )
		{
			std::size_t nTo = nFrom;
			for ( std::size_t nLuxels = 0; nTo < todo.size() && ( nTo == nFrom || nLuxels < options.m_nChunkLuxels ); nTo++ )
			{
				nLuxels += bake.m_Faces[ todo[ nTo ] ].m_Samples.size();
			}
			const std::span<const std::uint32_t> chunk{ todo.data() + nFrom, nTo - nFrom };
			bake.Progress( 10 + static_cast<int>( nFrom * 60 / todo.size() ), "Lighting what changed" );
			for ( const std::uint32_t f : chunk )
			{
				bake.m_Faces[ f ].m_bIdle = false;
			}
			// A wide face is as much work as a hundred small ones: its rows go in bands, lit
			// side by side like the faces.
			struct Band_t
			{
				std::uint32_t m_nSlot = 0; // in the chunk
				int m_nFromRow = 0;
				int m_nToRow = 0;
			};
			std::vector<Band_t> bands;
			std::vector<std::vector<std::uint64_t>> visibility( chunk.size() );
			std::vector<std::vector<std::uint32_t>> pastChanges( chunk.size() );
			// Whether each luxel's line to each changed light is clear, shared by its band and
			// the luxels next to it (IsLuxelAffected).
			std::vector<std::unique_ptr<std::atomic<std::int8_t>[]>> seen( chunk.size() );
			std::vector<std::size_t> seenSizes( chunk.size(), 0 );
			for ( std::uint32_t n = 0; n < chunk.size(); n++ )
			{
				const BakeFace_t &face = bake.m_Faces[ chunk[ n ] ];
				if ( options.m_bSmoothShadows )
				{
					visibility[ n ].assign( face.m_Samples.size() * visibilityWords( face ), 0 );
				}
				if ( face.m_pBefore && !face.m_bStale )
				{
					pastChanges[ n ] = LightsPastChanges( bake, dirty, face );
					if ( !dirty.m_Lights.empty() )
					{
						seenSizes[ n ] = face.m_Samples.size() * dirty.m_Lights.size();
						seen[ n ] = std::make_unique<std::atomic<std::int8_t>[]>( seenSizes[ n ] );
						for ( std::size_t k = 0; k < seenSizes[ n ]; k++ )
						{
							seen[ n ][ k ].store( -1, std::memory_order_relaxed );
						}
					}
				}
				const int nRows = std::max( 1, 256 / std::max( face.m_nWidth, 1 ) );
				for ( int j = 0; j < face.m_nHeight; j += nRows )
				{
					bands.push_back( { n, j, std::min( j + nRows, face.m_nHeight ) } );
				}
			}
			ParallelFor( bands.size(), 1, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
				for ( std::size_t n = nBegin; n < nEnd && !bake.IsCancelled(); n++ )
				{
					const Band_t &band = bands[ n ];
					lightRows( chunk[ band.m_nSlot ], band.m_nFromRow, band.m_nToRow, visibility[ band.m_nSlot ], pastChanges[ band.m_nSlot ], { seen[ band.m_nSlot ].get(), seenSizes[ band.m_nSlot ] } );
				}
			} );
			// A buried luxel takes its light from the luxels around it (FillBuried): once any
			// of its face's is lit again, so is it.
			for ( const std::uint32_t f : chunk )
			{
				const BakeFace_t &face = bake.m_Faces[ f ];
				if ( !face.m_pBefore || keptTexels.empty() )
				{
					continue;
				}
				bool bAny = false;
				for ( int j = 0; j < face.m_nHeight && !bAny; j++ )
				{
					for ( int i = 0; i < face.m_nWidth && !bAny; i++ )
					{
						bAny = !face.m_Samples[ static_cast<std::size_t>( j * face.m_nWidth + i ) ].m_bBuried && !keptTexels[ bake.TexelIndex( face, i, j ) ];
					}
				}
				for ( int j = 0; j < face.m_nHeight && bAny; j++ )
				{
					for ( int i = 0; i < face.m_nWidth; i++ )
					{
						if ( face.m_Samples[ static_cast<std::size_t>( j * face.m_nWidth + i ) ].m_bBuried )
						{
							keptTexels[ bake.TexelIndex( face, i, j ) ] = 0;
						}
					}
				}
			}
			if ( options.m_bSmoothShadows )
			{
				ParallelFor( chunk.size(), 4, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
					for ( std::size_t n = nBegin; n < nEnd && !bake.IsCancelled(); n++ )
					{
						smoothFace( chunk[ n ], visibility[ n ] );
					}
				} );
			}
			if ( bake.IsCancelled() )
			{
				return nullptr;
			}
			FillBuried( bake, direct );
			FillBuried( bake, source );
			// The fills go over the buried luxels that keep their light too.
			eachTexel( chunk, [ & ]( const BakeFace_t &face, std::size_t nTexel, int i, int j ) {
				if ( face.m_pBefore && keptTexels[ nTexel ] )
				{
					direct[ nTexel ] = source[ nTexel ] = lightBefore( *face.m_pBefore, i, j );
				}
			} );
			lap( 0 );
			GatherSparse( bake, std::max( 1, options.m_nSkySpacing ), SKY_BLUR, gathered, [ & ]( const LuxelSample_t &sample, std::uint32_t nSeed ) { return SkyAmbient( bake, sample, nSeed, skyDirs ); }, &keptTexels );
			FillBuried( bake, gathered );
			eachTexel( chunk, [ & ]( const BakeFace_t &, std::size_t nTexel, int, int ) {
				for ( std::size_t k = 0; k < 3 && !keptTexels[ nTexel ]; k++ )
				{
					direct[ nTexel ][ k ] += gathered[ nTexel ][ k ];
					source[ nTexel ][ k ] += bSkyBounces ? gathered[ nTexel ][ k ] : 0.0f;
				}
				gathered[ nTexel ] = {};
			} );
			lap( 1 );
			if ( bake.IsCancelled() )
			{
				return nullptr;
			}
			if ( options.m_nBounces > 0 )
			{
				GatherSparse( bake, std::max( 1, options.m_nBounceSpacing ), BOUNCE_BLUR, gathered, [ & ]( const LuxelSample_t &sample, std::uint32_t nSeed ) { return GatherBounce( bake, source, sample, nSeed ^ 0x9e3779b9u, bounceDirs ); }, &keptTexels );
				FillBuried( bake, gathered );
				if ( bake.IsCancelled() )
				{
					return nullptr;
				}
				eachTexel( chunk, [ & ]( const BakeFace_t &, std::size_t nTexel, int, int ) {
					for ( std::size_t k = 0; k < 3 && !keptTexels[ nTexel ]; k++ )
					{
						source[ nTexel ][ k ] += gathered[ nTexel ][ k ];
						bounced[ nTexel ][ k ] = gathered[ nTexel ][ k ];
					}
					gathered[ nTexel ] = {};
				} );
			}
			lap( 2 );
			// Done: the chunks after this one leave it alone, and see its light.
			eachTexel( chunk, [ & ]( const BakeFace_t &, std::size_t nTexel, int, int ) {
				relit[ nTexel ] = keptTexels[ nTexel ] ? 0 : 1;
				keptTexels[ nTexel ] = 1;
			} );
			for ( const std::uint32_t f : chunk )
			{
				bake.m_Faces[ f ].m_bIdle = true;
				bake.m_Faces[ f ].m_bPending = false;
			}
			nFrom = nTo;
			if ( options.m_pfnPartial && nFrom < todo.size() && std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - shown ).count() >= options.m_nPartialMs )
			{
				show();
				shown = lapStart = std::chrono::steady_clock::now();
			}
		}
		// Every chunk has its light: the passes that follow settle what they bounce onto each
		// other, over all of them at once.
		eachTexel( todo, [ & ]( const BakeFace_t &, std::size_t nTexel, int, int ) { keptTexels[ nTexel ] = relit[ nTexel ] ? 0 : 1; } );
		for ( const std::uint32_t f : todo )
		{
			bake.m_Faces[ f ].m_bIdle = false;
		}
		const std::string szChunks = " (" + std::to_string( nChunks ) + ( nChunks == 1 ? " chunk)" : " chunks)" );
		stages.push_back( { ( options.m_bSmoothShadows ? "Direct light and shadow edges" : "Direct light" ) + szChunks, spent[ 0 ] } );
		stages.push_back( { "Sky light" + szChunks, spent[ 1 ] } );
		stages.push_back( { "Bounce onto the faces lit again, pass 1" + szChunks, spent[ 2 ] } );
		stageStart = std::chrono::steady_clock::now();
		nFirstPass = 1;
	}
	else
	{
		std::atomic<std::size_t> nDone{ 0 };
		const std::size_t nFaces = bake.m_Faces.size();
		bake.Progress( 10, "Direct light" );
		ParallelFor( nFaces, 16, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
			for ( std::size_t f = nBegin; f < nEnd && !bake.IsCancelled(); f++ )
			{
				const BakeFace_t &face = bake.m_Faces[ f ];
				if ( !face.m_bLit )
				{
					continue;
				}
				std::vector<std::uint64_t> visibility( options.m_bSmoothShadows ? face.m_Samples.size() * visibilityWords( face ) : 0 );
				lightRows( f, 0, face.m_nHeight, visibility, {}, {} );
				if ( options.m_bSmoothShadows )
				{
					smoothFace( f, visibility );
				}
			}
			const std::size_t n = nDone.fetch_add( nEnd - nBegin ) + ( nEnd - nBegin );
			bake.Progress( 10 + static_cast<int>( n * 40 / std::max<std::size_t>( nFaces, 1 ) ), "Direct light" );
		} );
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		endStage( options.m_bSmoothShadows ? "Direct light and shadow edges" : "Direct light" );
		FillBuried( bake, direct );
		FillBuried( bake, source );
		endStage( "Buried luxels" );
		// The sky's ambient is soft: gathered on a sparser grid.
		bake.Progress( 50, "Sky light" );
		std::vector<Rgb_t> sky( nTexels, Rgb_t{} );
		GatherSparse( bake, std::max( 1, options.m_nSkySpacing ), SKY_BLUR, sky, [ & ]( const LuxelSample_t &sample, std::uint32_t nSeed ) { return SkyAmbient( bake, sample, nSeed, skyDirs ); } );
		FillBuried( bake, sky );
		for ( std::size_t n = 0; n < nTexels; n++ )
		{
			for ( std::size_t k = 0; k < 3; k++ )
			{
				direct[ n ][ k ] += sky[ n ][ k ];
				source[ n ][ k ] += bSkyBounces ? sky[ n ][ k ] : 0.0f;
			}
		}
		endStage( "Sky light" );
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		if ( options.m_pfnPartial && options.m_nBounces > 0 )
		{
			options.m_pfnPartial( MakeResult( scene, bake, direct, {} ) );
		}
	}

	// Bounces: each pass gathers what the last one left on the faces.
	std::vector<Rgb_t> last = std::move( source );
	std::array<double, 3> lastTotal{};
	std::array<double, 3> ratio{};
	std::array<double, 3> accumulated{};
	for ( const Rgb_t &value : direct )
		for ( std::size_t k = 0; k < 3; k++ )
			accumulated[ k ] += value[ k ];
	int nPasses = 0;
	// With faces kept, their light has every bounce in it already: what the faces lit again get
	// from all the faces is one gather of what those hold, made again as their own share of it
	// settles (each pass takes the last one's place, where a whole bake's passes add up). The
	// first was made chunk by chunk.
	for ( int nPass = nFirstPass; nKept > 0 && nPass < std::min( options.m_nBounces, 3 ); nPass++ )
	{
		bake.Progress( 60 + 40 * nPass / 3, "Bounced light" );
		std::vector<Rgb_t> next( nTexels, Rgb_t{} );
		const std::uint32_t nSalt = static_cast<std::uint32_t>( nPass + 1 ) * 0x9e3779b9u;
		GatherSparse( bake, std::max( 1, options.m_nBounceSpacing ), BOUNCE_BLUR, next, [ & ]( const LuxelSample_t &sample, std::uint32_t nSeed ) { return GatherBounce( bake, last, sample, nSeed ^ nSalt, bounceDirs ); }, &keptTexels );
		FillBuried( bake, next );
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		for ( const BakeFace_t &face : bake.m_Faces )
		{
			if ( !face.m_bLit || face.m_bKept )
			{
				continue;
			}
			for ( int j = 0; j < face.m_nHeight; j++ )
			{
				for ( int i = 0; i < face.m_nWidth; i++ )
				{
					const std::size_t nTexel = bake.TexelIndex( face, i, j );
					if ( keptTexels[ nTexel ] )
					{
						continue;
					}
					for ( std::size_t k = 0; k < 3; k++ )
					{
						last[ nTexel ][ k ] += next[ nTexel ][ k ] - bounced[ nTexel ][ k ];
						bounced[ nTexel ][ k ] = next[ nTexel ][ k ];
					}
				}
			}
		}
		endStage( "Bounce onto the faces lit again, pass " + std::to_string( nPass + 1 ) );
	}
	for ( int nBounce = 0; nKept == 0 && nBounce < options.m_nBounces; nBounce++ )
	{
		bake.Progress( 60 + 40 * nBounce / std::max( options.m_nBounces, 1 ), "Bounced light" );
		std::vector<Rgb_t> next( nTexels, Rgb_t{} );
		const std::uint32_t nSalt = static_cast<std::uint32_t>( nBounce + 1 ) * 0x9e3779b9u;
		GatherSparse( bake, std::max( 1, options.m_nBounceSpacing ), BOUNCE_BLUR, next, [ & ]( const LuxelSample_t &sample, std::uint32_t nSeed ) { return GatherBounce( bake, last, sample, nSeed ^ nSalt, bounceDirs ); } );
		FillBuried( bake, next );
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		std::array<double, 3> total{};
		for ( std::size_t n = 0; n < nTexels; n++ )
		{
			for ( std::size_t k = 0; k < 3; k++ )
			{
				bounced[ n ][ k ] += next[ n ][ k ];
				total[ k ] += next[ n ][ k ];
			}
		}
		for ( std::size_t k = 0; k < 3; k++ )
		{
			ratio[ k ] = lastTotal[ k ] > 0.0 ? total[ k ] / lastTotal[ k ] : 0.0;
		}
		bool bSettled = true;
		for ( std::size_t k = 0; k < 3; k++ )
		{
			accumulated[ k ] += total[ k ];
			bSettled = bSettled && total[ k ] <= accumulated[ k ] * 0.01;
		}
		nPasses++;
		lastTotal = total;
		last = std::move( next );
		endStage( "Bounce " + std::to_string( nBounce + 1 ) );
		if ( options.m_bConverge && nPasses >= 2 && bSettled )
			break;
	}
	if ( nKept == 0 && nPasses >= 2 && options.m_bConverge )
	{
		// vrad bounces until the light stops changing. Each pass here brought about the same
		// share of the one before, so the passes not made add up to the last one times
		// r + r² + ... = r / (1 - r).
		for ( std::size_t k = 0; k < 3; k++ )
		{
			const double r = std::clamp( ratio[ k ], 0.0, 0.9 );
			const auto flRest = static_cast<float>( r / ( 1.0 - r ) );
			for ( std::size_t n = 0; n < nTexels; n++ )
			{
				bounced[ n ][ k ] += last[ n ][ k ] * flRest;
			}
		}
	}
	std::vector<Rgb_t>().swap( last );
	std::shared_ptr<CLighting> pLighting = MakeResult( scene, bake, direct, bounced );
	endStage( "The atlas" );

	// The extras, lit from what the faces hold in the end.
	if ( !extras.m_Props.empty() || !extras.m_Overlays.empty() || !extras.m_Points.empty() )
	{
		bake.Progress( 95, "Props and overlays" );
		std::vector<Rgb_t> total = std::move( direct );
		for ( std::size_t n = 0; n < nTexels; n++ )
		{
			for ( std::size_t k = 0; k < 3; k++ )
			{
				total[ n ][ k ] += bounced[ n ][ k ];
			}
		}
		std::vector<Rgb_t>().swap( bounced );
		// With faces kept, a prop, overlay or sprite keeps the bake before's light too when
		// nothing that changed can have changed it.
		const auto keptExtra = [ & ]( const std::shared_ptr<const CMapMesh> &pMesh ) {
			if ( nKept == 0 || pPrevious->m_StaleExtras.contains( pMesh.get() ) )
			{
				return false;
			}
			const auto before = pPrevious->m_Extras.find( pMesh.get() );
			if ( before == pPrevious->m_Extras.end() || !before->second || before->second->size() != pMesh->m_Vertices.size() )
			{
				return false;
			}
			Box_t bounds;
			for ( const MeshVertex_t &vertex : pMesh->m_Vertices )
			{
				bounds.Add( ToPoint( vertex.m_vecPosition ) );
			}
			if ( IsAffected( bake, dirty, bounds ) )
			{
				return false;
			}
			pLighting->m_Extras[ pMesh.get() ] = before->second;
			pLighting->m_ExtraMeshes.push_back( pMesh );
			return true;
		};
		for ( const std::shared_ptr<const CMapMesh> &pMesh : extras.m_Props )
		{
			if ( pMesh && !pLighting->m_Extras.contains( pMesh.get() ) && !keptExtra( pMesh ) )
			{
				pLighting->m_Extras[ pMesh.get() ] = std::make_shared<const std::vector<LightVertex_t>>( LightPropVertices( bake, total, *pMesh ) );
				pLighting->m_ExtraMeshes.push_back( pMesh );
			}
		}
		if ( !extras.m_Overlays.empty() )
		{
			const CTracer surfaces = LitSurfaces( bake );
			for ( const std::shared_ptr<const CMapMesh> &pMesh : extras.m_Overlays )
			{
				if ( pMesh && !pLighting->m_Extras.contains( pMesh.get() ) && !keptExtra( pMesh ) )
				{
					pLighting->m_Extras[ pMesh.get() ] = std::make_shared<const std::vector<LightVertex_t>>( LightOverlayVertices( bake, surfaces, total, *pMesh ) );
					pLighting->m_ExtraMeshes.push_back( pMesh );
				}
			}
		}
		// Points (sprites) face every way: the six axes' light, averaged.
		const std::vector<Point_t> skyDirs = CosineDirections( 24 );
		const std::vector<Point_t> bounceDirs = CosineDirections( 16 );
		for ( const auto &[ nObject, origin ] : extras.m_Points )
		{
			Box_t at;
			at.Add( origin );
			if ( nKept > 0 )
			{
				if ( const auto before = pPrevious->m_Points.find( nObject ); before != pPrevious->m_Points.end() && !pPrevious->m_StalePoints.contains( nObject ) && !IsAffected( bake, dirty, at ) )
				{
					pLighting->m_Points[ nObject ] = before->second;
					continue;
				}
			}
			const std::vector<std::uint32_t> lights = LightsReaching( bake, at );
			Rgb_t sum{};
			for ( const Point_t &normal : { Point_t{ 1, 0, 0 }, Point_t{ -1, 0, 0 }, Point_t{ 0, 1, 0 }, Point_t{ 0, -1, 0 }, Point_t{ 0, 0, 1 }, Point_t{ 0, 0, -1 } } )
			{
				const Rgb_t light = LightPoint( bake, total, lights, LuxelSample_t{ origin, normal }, nObject, skyDirs, bounceDirs );
				for ( std::size_t k = 0; k < 3; k++ )
				{
					sum[ k ] += light[ k ] / 6.0f;
				}
			}
			pLighting->m_Points[ nObject ] = { sum[ 0 ] / 255.0f, sum[ 1 ] / 255.0f, sum[ 2 ] / 255.0f };
		}
		if ( bake.IsCancelled() )
		{
			return nullptr;
		}
		endStage( "Props, overlays and sprites" );
	}
	pLighting->m_Stages = std::move( stages );
	pLighting->m_nTriangles = nTriangles;
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		if ( face.m_bLit )
		{
			pLighting->m_nLuxels += face.m_Samples.size();
		}
	}
	// Not those that kept their light in a face lit again.
	for ( const BakeFace_t &face : bake.m_Faces )
	{
		for ( int j = 0; face.m_pBefore && j < face.m_nHeight; j++ )
		{
			for ( int i = 0; i < face.m_nWidth; i++ )
			{
				pLighting->m_nLuxels -= keptTexels[ bake.TexelIndex( face, i, j ) ] ? 1 : 0;
			}
		}
	}
	bake.Progress( 100, "Done" );
	return pLighting;
}

namespace
{

// The file's first bytes, and the version of what follows. A change to what a bake makes of the
// same map (or to what is written here) takes a new version, so files from before are left
// unread.
constexpr std::array<char, 4> LIGHTING_MAGIC{ 'X', 'V', 'L', 'T' };
constexpr std::uint32_t LIGHTING_VERSION = 2;

//-----------------------------------------------------------------------------
// Purpose: A value's bytes, appended.
//-----------------------------------------------------------------------------
template <typename T>
void Put( std::vector<std::uint8_t> &out, const T &value )
{
	static_assert( std::is_trivially_copyable_v<T> );
	const std::size_t nAt = out.size();
	out.resize( nAt + sizeof( T ) );
	std::memcpy( out.data() + nAt, &value, sizeof( T ) );
}

// Reads values back in the order Put wrote them; m_bOk goes false past the end.
struct LightingReader_t
{
	std::span<const std::uint8_t> m_Bytes;
	std::size_t m_nAt = 0;
	bool m_bOk = true;

	template <typename T>
	[[nodiscard]] T Get()
	{
		static_assert( std::is_trivially_copyable_v<T> );
		T value{};
		if ( !m_bOk || m_Bytes.size() - m_nAt < sizeof( T ) )
		{
			m_bOk = false;
			return value;
		}
		std::memcpy( &value, m_Bytes.data() + m_nAt, sizeof( T ) );
		m_nAt += sizeof( T );
		return value;
	}

	// A count of things nBytes each: 0 (and not ok) when the file hasn't that many left.
	[[nodiscard]] std::size_t GetCount( std::size_t nBytes )
	{
		const auto nCount = Get<std::uint64_t>();
		if ( !m_bOk || nCount > ( m_Bytes.size() - m_nAt ) / std::max<std::size_t>( nBytes, 1 ) )
		{
			m_bOk = false;
			return 0;
		}
		return static_cast<std::size_t>( nCount );
	}
};

//-----------------------------------------------------------------------------
// Purpose: A face's place in the atlas, field by field (the struct has gaps).
//-----------------------------------------------------------------------------
void PutRect( std::vector<std::uint8_t> &out, const LightmapRect_t &rect )
{
	for ( const int n : { rect.m_nX, rect.m_nY, rect.m_nWidth, rect.m_nHeight } )
	{
		Put( out, static_cast<std::int32_t>( n ) );
	}
	for ( const float fl : { rect.m_flMinU, rect.m_flMinV, rect.m_flMaxU, rect.m_flMaxV, rect.m_vecFirst.m_flX, rect.m_vecFirst.m_flY, rect.m_vecFirst.m_flZ } )
	{
		Put( out, fl );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
LightmapRect_t GetRect( LightingReader_t &in )
{
	LightmapRect_t rect;
	rect.m_nX = in.Get<std::int32_t>();
	rect.m_nY = in.Get<std::int32_t>();
	rect.m_nWidth = in.Get<std::int32_t>();
	rect.m_nHeight = in.Get<std::int32_t>();
	rect.m_flMinU = in.Get<float>();
	rect.m_flMinV = in.Get<float>();
	rect.m_flMaxU = in.Get<float>();
	rect.m_flMaxV = in.Get<float>();
	rect.m_vecFirst.m_flX = in.Get<float>();
	rect.m_vecFirst.m_flY = in.Get<float>();
	rect.m_vecFirst.m_flZ = in.Get<float>();
	return rect;
}

constexpr std::size_t RECT_BYTES = 4 * sizeof( std::int32_t ) + 7 * sizeof( float );
constexpr std::size_t LIGHT_BYTES = sizeof( std::int32_t ) + 6 * sizeof( double ) + 3 * sizeof( float ) + 11 * sizeof( double ) + sizeof( std::uint8_t );
constexpr std::size_t BAKED_BYTES = 2 * sizeof( std::uint32_t ) + 6 * sizeof( double ) + sizeof( std::uint64_t ) + 2 * sizeof( std::uint32_t );

} // namespace

//-----------------------------------------------------------------------------
// Purpose: See the header. The atlas goes without its fourth channel, which is always 1.
//-----------------------------------------------------------------------------
std::vector<std::uint8_t> WriteLighting( const CLighting &lighting )
{
	std::vector<std::uint8_t> out;
	out.reserve( 256 + lighting.m_Texels.size() / 4 * 3 * sizeof( std::uint16_t ) );
	Put( out, LIGHTING_MAGIC );
	Put( out, LIGHTING_VERSION );
	Put( out, lighting.m_nSettingsHash );
	Put( out, lighting.m_nLightsHash );
	Put( out, lighting.m_nInstanceHash );
	Put( out, static_cast<std::int32_t>( lighting.m_nWidth ) );
	Put( out, static_cast<std::int32_t>( lighting.m_nHeight ) );
	Put( out, static_cast<std::int32_t>( lighting.m_nStep ) );
	Put( out, static_cast<std::uint64_t>( lighting.m_nKeptFaces + lighting.m_nRelitFaces ) );
	Put( out, static_cast<std::uint64_t>( lighting.m_nTriangles ) );

	Put( out, static_cast<std::uint64_t>( lighting.m_BakedLights.size() ) );
	for ( const Light_t &light : lighting.m_BakedLights )
	{
		Put( out, static_cast<std::int32_t>( light.m_nType ) );
		Put( out, light.m_Origin );
		Put( out, light.m_Direction );
		Put( out, light.m_vecIntensity.m_flX );
		Put( out, light.m_vecIntensity.m_flY );
		Put( out, light.m_vecIntensity.m_flZ );
		for ( const double fl : { light.m_flConstant, light.m_flLinear, light.m_flQuadratic, light.m_flCapDistance, light.m_flFadeStart, light.m_flFadeEnd, light.m_flInnerCos, light.m_flOuterCos, light.m_flExponent, light.m_flSunSpread, light.m_flReach } )
		{
			Put( out, fl );
		}
		Put( out, static_cast<std::uint8_t>( light.m_bNamed ? 1 : 0 ) );
	}

	Put( out, static_cast<std::uint64_t>( lighting.m_Faces.size() ) );
	for ( const auto &[ face, rect ] : lighting.m_Faces )
	{
		Put( out, face.m_nSolid );
		Put( out, face.m_nSide );
		PutRect( out, rect );
	}
	Put( out, static_cast<std::uint64_t>( lighting.m_InstanceFaces.size() ) );
	for ( const LightmapRect_t &rect : lighting.m_InstanceFaces )
	{
		PutRect( out, rect );
	}

	const std::size_t nTriangles = lighting.m_pBakedTriangles ? lighting.m_pBakedTriangles->size() : 0;
	Put( out, static_cast<std::uint64_t>( lighting.m_Baked.size() ) );
	for ( const CLighting::BakedFace_t &baked : lighting.m_Baked )
	{
		Put( out, baked.m_Face.m_nSolid );
		Put( out, baked.m_Face.m_nSide );
		Put( out, baked.m_Bounds.m_Mins );
		Put( out, baked.m_Bounds.m_Maxs );
		Put( out, baked.m_nHash );
		Put( out, baked.m_nFirstTriangle );
		Put( out, baked.m_nTriangles );
	}
	Put( out, static_cast<std::uint64_t>( nTriangles ) );
	if ( nTriangles > 0 )
	{
		const std::size_t nAt = out.size();
		out.resize( nAt + nTriangles * sizeof( std::array<float, 9> ) );
		std::memcpy( out.data() + nAt, lighting.m_pBakedTriangles->data(), nTriangles * sizeof( std::array<float, 9> ) );
	}

	const std::size_t nTexels = lighting.m_Texels.size() / 4;
	Put( out, static_cast<std::uint64_t>( nTexels ) );
	const std::size_t nAt = out.size();
	out.resize( nAt + nTexels * 3 * sizeof( std::uint16_t ) );
	std::uint8_t *pTo = out.data() + nAt;
	for ( std::size_t n = 0; n < nTexels; n++, pTo += 3 * sizeof( std::uint16_t ) )
	{
		std::memcpy( pTo, &lighting.m_Texels[ n * 4 ], 3 * sizeof( std::uint16_t ) );
	}
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: See the header. Everything read is checked against the file's length and the
//          atlas' size before it is believed.
//-----------------------------------------------------------------------------
std::shared_ptr<const CLighting> ReadLighting( std::span<const std::uint8_t> bytes )
{
	LightingReader_t in{ bytes };
	if ( in.Get<std::array<char, 4>>() != LIGHTING_MAGIC || in.Get<std::uint32_t>() != LIGHTING_VERSION || !in.m_bOk )
	{
		return nullptr;
	}
	auto pLighting = std::make_shared<CLighting>();
	pLighting->m_bLoaded = true;
	pLighting->m_nSettingsHash = in.Get<std::uint64_t>();
	pLighting->m_nLightsHash = in.Get<std::uint64_t>();
	pLighting->m_nInstanceHash = in.Get<std::uint64_t>();
	pLighting->m_nWidth = in.Get<std::int32_t>();
	pLighting->m_nHeight = in.Get<std::int32_t>();
	pLighting->m_nStep = in.Get<std::int32_t>();
	pLighting->m_nRelitFaces = static_cast<std::size_t>( in.Get<std::uint64_t>() );
	pLighting->m_nTriangles = static_cast<std::size_t>( in.Get<std::uint64_t>() );
	if ( !in.m_bOk || pLighting->m_nWidth <= 0 || pLighting->m_nHeight <= 0 || pLighting->m_nWidth > 16384 || pLighting->m_nHeight > 16384 || pLighting->m_nStep < 1 )
	{
		return nullptr;
	}
	const auto fits = [ & ]( const LightmapRect_t &rect ) {
		return rect.m_nWidth == 0 || ( rect.m_nX >= 0 && rect.m_nY >= 0 && rect.m_nWidth > 0 && rect.m_nHeight > 0 && rect.m_nX <= pLighting->m_nWidth - rect.m_nWidth && rect.m_nY <= pLighting->m_nHeight - rect.m_nHeight );
	};

	pLighting->m_BakedLights.resize( in.GetCount( LIGHT_BYTES ) );
	for ( Light_t &light : pLighting->m_BakedLights )
	{
		const auto nType = in.Get<std::int32_t>();
		if ( nType < 0 || nType > static_cast<std::int32_t>( LightType_t::LIGHT_TYPE_SURFACE ) )
		{
			return nullptr;
		}
		light.m_nType = static_cast<LightType_t>( nType );
		light.m_Origin = in.Get<Point_t>();
		light.m_Direction = in.Get<Point_t>();
		light.m_vecIntensity.m_flX = in.Get<float>();
		light.m_vecIntensity.m_flY = in.Get<float>();
		light.m_vecIntensity.m_flZ = in.Get<float>();
		for ( double *pfl : { &light.m_flConstant, &light.m_flLinear, &light.m_flQuadratic, &light.m_flCapDistance, &light.m_flFadeStart, &light.m_flFadeEnd, &light.m_flInnerCos, &light.m_flOuterCos, &light.m_flExponent, &light.m_flSunSpread, &light.m_flReach } )
		{
			*pfl = in.Get<double>();
		}
		light.m_bNamed = in.Get<std::uint8_t>() != 0;
	}
	pLighting->m_nLights = pLighting->m_BakedLights.size();

	const std::size_t nFaces = in.GetCount( 2 * sizeof( std::uint32_t ) + RECT_BYTES );
	for ( std::size_t n = 0; n < nFaces; n++ )
	{
		FaceRef_t face;
		face.m_nSolid = in.Get<std::uint32_t>();
		face.m_nSide = in.Get<std::uint32_t>();
		const LightmapRect_t rect = GetRect( in );
		if ( !fits( rect ) )
		{
			return nullptr;
		}
		pLighting->m_Faces[ face ] = rect;
	}
	pLighting->m_InstanceFaces.resize( in.GetCount( RECT_BYTES ) );
	for ( LightmapRect_t &rect : pLighting->m_InstanceFaces )
	{
		rect = GetRect( in );
		if ( !fits( rect ) )
		{
			return nullptr;
		}
	}

	pLighting->m_Baked.resize( in.GetCount( BAKED_BYTES ) );
	for ( CLighting::BakedFace_t &baked : pLighting->m_Baked )
	{
		baked.m_Face.m_nSolid = in.Get<std::uint32_t>();
		baked.m_Face.m_nSide = in.Get<std::uint32_t>();
		baked.m_Bounds.m_Mins = in.Get<Point_t>();
		baked.m_Bounds.m_Maxs = in.Get<Point_t>();
		baked.m_nHash = in.Get<std::uint64_t>();
		baked.m_nFirstTriangle = in.Get<std::uint32_t>();
		baked.m_nTriangles = in.Get<std::uint32_t>();
	}
	if ( !std::ranges::is_sorted( pLighting->m_Baked, {}, &CLighting::BakedFace_t::m_Face ) )
	{
		return nullptr;
	}
	auto pTriangles = std::make_shared<std::vector<std::array<float, 9>>>( in.GetCount( sizeof( std::array<float, 9> ) ) );
	if ( in.m_bOk && !pTriangles->empty() )
	{
		std::memcpy( pTriangles->data(), bytes.data() + in.m_nAt, pTriangles->size() * sizeof( std::array<float, 9> ) );
		in.m_nAt += pTriangles->size() * sizeof( std::array<float, 9> );
	}
	pLighting->m_pBakedTriangles = pTriangles;

	const std::size_t nTexels = in.GetCount( 3 * sizeof( std::uint16_t ) );
	if ( !in.m_bOk || nTexels != static_cast<std::size_t>( pLighting->m_nWidth ) * static_cast<std::size_t>( pLighting->m_nHeight ) )
	{
		return nullptr;
	}
	const std::uint16_t nOne = FloatToHalf( 1.0f );
	pLighting->m_Texels.resize( nTexels * 4 );
	const std::uint8_t *pFrom = bytes.data() + in.m_nAt;
	for ( std::size_t n = 0; n < nTexels; n++, pFrom += 3 * sizeof( std::uint16_t ) )
	{
		std::memcpy( &pLighting->m_Texels[ n * 4 ], pFrom, 3 * sizeof( std::uint16_t ) );
		pLighting->m_Texels[ n * 4 + 3 ] = nOne;
	}
	return pLighting;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void ParseRadFile( std::string_view szText, RadRules_t &rules )
{
	std::size_t nAt = 0;
	while ( nAt < szText.size() )
	{
		std::size_t nEnd = szText.find( '\n', nAt );
		if ( nEnd == std::string_view::npos )
		{
			nEnd = szText.size();
		}
		std::string_view szLine = szText.substr( nAt, nEnd - nAt );
		nAt = nEnd + 1;
		if ( const std::size_t nComment = szLine.find( "//" ); nComment != std::string_view::npos )
		{
			szLine = szLine.substr( 0, nComment );
		}
		std::vector<std::string_view> words;
		std::size_t i = 0;
		while ( i < szLine.size() )
		{
			while ( i < szLine.size() && std::isspace( static_cast<unsigned char>( szLine[ i ] ) ) )
			{
				i++;
			}
			std::size_t j = i;
			while ( j < szLine.size() && !std::isspace( static_cast<unsigned char>( szLine[ j ] ) ) )
			{
				j++;
			}
			if ( j > i )
			{
				words.push_back( szLine.substr( i, j - i ) );
			}
			i = j;
		}
		if ( words.empty() )
		{
			continue;
		}
		// "hdr:ldr:" lines are always ignored; "ldr:" and "hdr:" lines are this preview's when
		// it is that kind; both kinds are read, the HDR value kept beside the LDR one.
		std::string_view szFirst = words[ 0 ];
		bool bHdrOnly = false;
		if ( szFirst.starts_with( "hdr:ldr:" ) )
		{
			continue;
		}
		if ( szFirst.starts_with( "ldr:" ) )
		{
			szFirst.remove_prefix( 4 );
		}
		else if ( szFirst.starts_with( "hdr:" ) )
		{
			szFirst.remove_prefix( 4 );
			bHdrOnly = true;
		}
		if ( szFirst.empty() && words.size() > 1 )
		{
			words.erase( words.begin() );
			szFirst = words[ 0 ];
		}
		words[ 0 ] = szFirst;
		auto lower = []( std::string_view sz ) {
			std::string szOut( sz );
			std::ranges::transform( szOut, szOut.begin(), []( unsigned char ch ) { return static_cast<char>( ch == '\\' ? '/' : std::tolower( ch ) ); } );
			// "Materials that aren't in a folder must have a slash before their name."
			while ( szOut.starts_with( '/' ) )
			{
				szOut.erase( 0, 1 );
			}
			return szOut;
		};
		if ( words[ 0 ] == "noshadow" && words.size() > 1 )
		{
			rules.m_NoShadow.insert( lower( words[ 1 ] ) );
			continue;
		}
		if ( words[ 0 ] == "forcetextureshadow" || words.size() < 2 )
		{
			continue;
		}
		auto value = [ & ]( std::size_t nFirst, std::size_t nCount ) -> std::optional<CVec3> {
			std::string szValue;
			for ( std::size_t k = nFirst; k < nFirst + nCount && k < words.size(); k++ )
			{
				szValue += std::string( words[ k ] ) + " ";
			}
			return ParseLightValue( szValue );
		};
		const std::size_t nNumbers = words.size() - 1;
		const std::size_t nLdr = nNumbers >= 4 ? 4 : nNumbers;
		const std::optional<CVec3> ldr = value( 1, nLdr );
		if ( !ldr )
		{
			continue;
		}
		TexLight_t &light = rules.m_TexLights[ lower( words[ 0 ] ) ];
		if ( bHdrOnly )
		{
			light.m_Hdr = ldr;
			continue;
		}
		light.m_vecLdr = *ldr;
		if ( nNumbers >= 8 )
		{
			light.m_Hdr = value( 5, 4 );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<FogController_t> ReadFogControllers( const CMap &map )
{
	std::vector<FogController_t> controllers;
	for ( std::size_t e = 0; e < map.m_Entities.size(); e++ )
	{
		const Entity_t &entity = map.m_Entities[ e ];
		if ( entity.m_bDeleted || entity.GetClassname() != "env_fog_controller" )
		{
			continue;
		}
		FogController_t controller;
		controller.m_nEntity = e;
		controller.m_nId = entity.m_nId;
		controller.m_szName = entity.GetValue( "targetname" );
		controller.m_bEnabled = KeyNumber( entity, "fogenable" ) != 0.0;
		Fog_t &fog = controller.m_Fog;
		const auto color = []( std::string_view szValue ) {
			const auto rgb = ParseTriple( szValue ).value_or( std::array<double, 3>{ 255, 255, 255 } );
			return CVec3{ static_cast<float>( rgb[ 0 ] / 255.0 ), static_cast<float>( rgb[ 1 ] / 255.0 ), static_cast<float>( rgb[ 2 ] / 255.0 ) };
		};
		fog.m_vecColor = color( entity.GetValue( "fogcolor" ) );
		fog.m_vecColor2 = entity.HasKey( "fogcolor2" ) ? color( entity.GetValue( "fogcolor2" ) ) : fog.m_vecColor;
		fog.m_bBlend = KeyNumber( entity, "fogblend" ) != 0.0;
		fog.m_Direction = ParseTriple( entity.GetValue( "fogdir" ) ).value_or( Point_t{ 1, 0, 0 } );
		fog.m_Direction = Length( fog.m_Direction ) > 1.0e-9 ? Normalized( fog.m_Direction ) : Point_t{ 1, 0, 0 };
		fog.m_flStart = KeyNumber( entity, "fogstart" );
		fog.m_flEnd = KeyNumber( entity, "fogend", 1.0 );
		fog.m_flMaxDensity = entity.HasKey( "fogmaxdensity" ) ? KeyNumber( entity, "fogmaxdensity" ) : 1.0;
		fog.m_bRadial = KeyNumber( entity, "fogradial" ) != 0.0;
		controllers.push_back( std::move( controller ) );
	}
	return controllers;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<Fog_t> ReadFog( const CMap &map, int nId )
{
	const std::vector<FogController_t> controllers = ReadFogControllers( map );
	if ( nId != 0 )
	{
		if ( const auto found = std::ranges::find( controllers, nId, &FogController_t::m_nId ); found != controllers.end() )
			return found->m_Fog;
	}
	if ( const auto found = std::ranges::find_if( controllers, &FogController_t::m_bEnabled ); found != controllers.end() )
		return found->m_Fog;
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: The first env_tonemap_controller with a name, and the values logic_auto sends it
//          at the map's start (an output's parameter that isn't a number is left out, as the
//          game reads it as 0 and the clamp would hide that).
//-----------------------------------------------------------------------------
Tonemap_t ReadTonemap( const CMap &map )
{
	const auto sameText = []( std::string_view a, std::string_view b ) {
		return std::ranges::equal( a, b, []( char x, char y ) { return std::tolower( static_cast<unsigned char>( x ) ) == std::tolower( static_cast<unsigned char>( y ) ); } );
	};
	Tonemap_t tonemap;
	std::vector<std::string_view> names;
	for ( const Entity_t &entity : map.m_Entities )
	{
		if ( !entity.m_bDeleted && sameText( entity.GetClassname(), "env_tonemap_controller" ) )
		{
			tonemap.m_bController = true;
			if ( const std::string_view szName = entity.GetValue( "targetname" ); !szName.empty() )
				names.push_back( szName );
		}
	}
	if ( names.empty() )
		return tonemap;
	for ( const Entity_t &entity : map.m_Entities )
	{
		if ( entity.m_bDeleted || !sameText( entity.GetClassname(), "logic_auto" ) )
			continue;
		for ( const Connection_t &connection : entity.m_Connections )
		{
			if ( !sameText( connection.m_szOutput, "OnMapSpawn" ) || std::ranges::none_of( names, [ & ]( std::string_view szName ) { return TargetMatches( connection.m_szTarget, szName ); } ) )
				continue;
			const std::optional<double> flValue = ParseNumber<double>( connection.m_szParameter );
			if ( !flValue )
				continue;
			if ( sameText( connection.m_szInput, "SetAutoExposureMin" ) )
				tonemap.m_flExposureMin = static_cast<float>( *flValue );
			else if ( sameText( connection.m_szInput, "SetAutoExposureMax" ) )
				tonemap.m_flExposureMax = static_cast<float>( *flValue );
			else if ( sameText( connection.m_szInput, "SetBloomScale" ) )
				tonemap.m_flBloomScale = static_cast<float>( *flValue );
		}
	}
	tonemap.m_flExposureMax = std::max( tonemap.m_flExposureMax, tonemap.m_flExposureMin );
	return tonemap;
}

} // namespace vt::map
