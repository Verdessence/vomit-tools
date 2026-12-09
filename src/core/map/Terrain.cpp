//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Terrain.h.
//
//===========================================================================//
#include "map/Terrain.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <utility>

#include "map/Brushes.h"
#include "map/DispEdit.h"
#include "map/Displacement.h"
#include "map/Edit.h"
#include "map/Spline.h"
#include "map/TerrainImage.h"
#include "map/VmfValues.h"
#include "map/Walk.h"
#include "util/Numbers.h"
#include "util/Parallel.h"

namespace vt::map
{

namespace
{

constexpr std::string_view NODRAW = "TOOLS/TOOLSNODRAW";
// Ground no steeper than this (its normal's height) is stood on: the games' sv_standable_normal,
// 45.57 degrees (the CS:GO Mapper's Reference).
constexpr double STANDABLE_NORMAL = 0.7;
// How far apart the points of suggested displacements are, about.
constexpr double SUGGESTED_SPACING = 64.0;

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
// Purpose: HashPoint for three axes.
//-----------------------------------------------------------------------------
std::uint32_t HashPoint3( std::int64_t x, std::int64_t y, std::int64_t z, std::uint32_t nSeed )
{
	return HashPoint( x, static_cast<std::int64_t>( HashPoint( y, z, nSeed ) ), nSeed ^ 0x5bd1e995u );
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
// Purpose: Control points' own settings (TerrainNodeOptions, in order) where the ground is being
//          worked out, for TerrainOption and Roughness to read on this thread: set by Ground,
//          CaveSystemPoint and the canyons' Shape from the course or network round the point,
//          for that point only.
//-----------------------------------------------------------------------------
struct LocalOptions_t
{
	TerrainKind_t m_nKind{};
	std::array<double, MAX_NODE_OPTIONS> m_Values{};
};
using NodeValues_t = std::array<double, MAX_NODE_OPTIONS>;
thread_local const LocalOptions_t *t_pLocal = nullptr;

class CLocalOptions
{
public:
	CLocalOptions( TerrainKind_t nKind, const NodeValues_t &values )
		: m_pBefore( t_pLocal )
	{
		m_Local.m_nKind = nKind;
		m_Local.m_Values = values;
		t_pLocal = &m_Local;
	}
	~CLocalOptions() { t_pLocal = m_pBefore; }
	CLocalOptions( const CLocalOptions & ) = delete;
	CLocalOptions &operator=( const CLocalOptions & ) = delete;

private:
	LocalOptions_t m_Local;
	const LocalOptions_t *m_pBefore;
};

// None of them while the landform's own are read (a course or network built, a point's
// settings filled in from the landform's).
class CNoLocalOptions
{
public:
	CNoLocalOptions()
		: m_pBefore( std::exchange( t_pLocal, nullptr ) )
	{
	}
	~CNoLocalOptions() { t_pLocal = m_pBefore; }
	CNoLocalOptions( const CNoLocalOptions & ) = delete;
	CNoLocalOptions &operator=( const CNoLocalOptions & ) = delete;

private:
	const LocalOptions_t *m_pBefore;
};

//-----------------------------------------------------------------------------
// Purpose: The noise's roughness: a point's own where one is being read, else the landform's.
//-----------------------------------------------------------------------------
double Roughness( const TerrainParams_t &params )
{
	if ( t_pLocal && t_pLocal->m_nKind == params.m_nKind )
	{
		const std::vector<TerrainOption_t> &options = TerrainNodeOptions( params.m_nKind );
		if ( !options.empty() )
			return t_pLocal->m_Values[ options.size() - 1 ];
	}
	return params.m_flRoughness;
}

//-----------------------------------------------------------------------------
// Purpose: A point's settings, its own where it has them, else the landform's; for none, the
//          landform's all through.
//-----------------------------------------------------------------------------
NodeValues_t NodeValues( const TerrainParams_t &params, const TerrainControlPoint_t *pPoint )
{
	const CNoLocalOptions none;
	NodeValues_t values{};
	const std::vector<TerrainOption_t> &options = TerrainNodeOptions( params.m_nKind );
	for ( std::size_t i = 0; i < options.size() && i < MAX_NODE_OPTIONS; i++ )
	{
		const std::string_view szKey = options[ i ].m_pszKey;
		if ( pPoint )
		{
			if ( const auto own = pPoint->m_Options.find( szKey ); own != pPoint->m_Options.end() )
			{
				values[ i ] = own->second;
				continue;
			}
		}
		values[ i ] = szKey == "roughness" ? params.m_flRoughness : TerrainOption( params, szKey );
	}
	return values;
}

//-----------------------------------------------------------------------------
// Purpose: Whether any control point has a setting of its own (else none are read anywhere,
//          and the ground is the landform's, as quick as ever).
//-----------------------------------------------------------------------------
bool HasNodeValues( const TerrainParams_t &params )
{
	const std::vector<TerrainOption_t> &options = TerrainNodeOptions( params.m_nKind );
	for ( const TerrainControlPoint_t &point : params.m_ControlPoints )
		for ( const TerrainOption_t &option : options )
			if ( point.m_Options.contains( std::string_view{ option.m_pszKey } ) )
				return true;
	return false;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
NodeValues_t LerpValues( const NodeValues_t &a, const NodeValues_t &b, double t )
{
	NodeValues_t out{};
	for ( std::size_t i = 0; i < MAX_NODE_OPTIONS; i++ )
		out[ i ] = std::lerp( a[ i ], b[ i ], t );
	return out;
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
	const double flRoughness = Roughness( params );
	for ( int i = 0; i < std::max( params.m_nOctaves, 1 ); i++ )
	{
		flSum += flAmplitude * Noise( x * flFrequency, y * flFrequency, params.m_nSeed * 131u + nSalt * 7919u + static_cast<std::uint32_t>( i ) );
		flTotal += flAmplitude;
		flAmplitude *= flRoughness;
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
	const double flRoughness = Roughness( params );
	for ( int i = 0; i < std::max( params.m_nOctaves, 1 ); i++ )
	{
		double flRidge = 1.0 - std::abs( Noise( x * flFrequency, y * flFrequency, params.m_nSeed * 131u + 17u + static_cast<std::uint32_t>( i ) ) );
		flRidge *= flRidge;
		flSum += flRidge * flAmplitude * flWeight;
		flTotal += flAmplitude;
		flWeight = std::clamp( flRidge * 1.5, 0.0, 1.0 );
		flAmplitude *= flRoughness;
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
// Purpose: Gradient noise in three axes, about -1 to 1: each lattice point picks one of the
//          twelve edge directions of a cube.
//-----------------------------------------------------------------------------
double Noise3( double x, double y, double z, std::uint32_t nSeed )
{
	static constexpr std::array<std::array<double, 3>, 12> GRADIENTS = { { { 1, 1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { -1, -1, 0 }, { 1, 0, 1 }, { -1, 0, 1 }, { 1, 0, -1 }, { -1, 0, -1 }, { 0, 1, 1 }, { 0, -1, 1 }, { 0, 1, -1 }, { 0, -1, -1 } } };
	const double flX0 = std::floor( x );
	const double flY0 = std::floor( y );
	const double flZ0 = std::floor( z );
	const auto nX = static_cast<std::int64_t>( flX0 );
	const auto nY = static_cast<std::int64_t>( flY0 );
	const auto nZ = static_cast<std::int64_t>( flZ0 );
	const double fx = x - flX0;
	const double fy = y - flY0;
	const double fz = z - flZ0;
	const auto corner = [ & ]( std::int64_t i, std::int64_t j, std::int64_t k ) {
		const std::array<double, 3> &g = GRADIENTS[ HashPoint3( nX + i, nY + j, nZ + k, nSeed ) % GRADIENTS.size() ];
		return g[ 0 ] * ( fx - static_cast<double>( i ) ) + g[ 1 ] * ( fy - static_cast<double>( j ) ) + g[ 2 ] * ( fz - static_cast<double>( k ) );
	};
	const auto fade = []( double t ) { return t * t * t * ( t * ( t * 6.0 - 15.0 ) + 10.0 ); };
	const double u = fade( fx );
	const double v = fade( fy );
	const double w = fade( fz );
	const double a = std::lerp( std::lerp( corner( 0, 0, 0 ), corner( 1, 0, 0 ), u ), std::lerp( corner( 0, 1, 0 ), corner( 1, 1, 0 ), u ), v );
	const double b = std::lerp( std::lerp( corner( 0, 0, 1 ), corner( 1, 0, 1 ), u ), std::lerp( corner( 0, 1, 1 ), corner( 1, 1, 1 ), u ), v );
	return std::clamp( std::lerp( a, b, w ), -1.0, 1.0 );
}

//-----------------------------------------------------------------------------
// Purpose: Fractal for Noise3, up to four layers: a rock face needs no finer.
//-----------------------------------------------------------------------------
double Fractal3( const TerrainParams_t &params, double x, double y, double z, std::uint32_t nSalt )
{
	double flSum = 0.0;
	double flAmplitude = 1.0;
	double flTotal = 0.0;
	double flFrequency = 1.0;
	const double flRoughness = Roughness( params );
	for ( int i = 0; i < std::clamp( params.m_nOctaves, 1, 4 ); i++ )
	{
		flSum += flAmplitude * Noise3( x * flFrequency, y * flFrequency, z * flFrequency, params.m_nSeed * 131u + nSalt * 7919u + static_cast<std::uint32_t>( i ) );
		flTotal += flAmplitude;
		flAmplitude *= flRoughness;
		flFrequency *= 2.0;
	}
	return std::clamp( flSum / flTotal * 1.5, -1.0, 1.0 );
}

//-----------------------------------------------------------------------------
// Purpose: Points scattered one to each unit cell: how far (x, y) is from the nearest and the
//          second nearest. Where the two are close, (x, y) is on a border between cells.
//-----------------------------------------------------------------------------
std::pair<double, double> Cells( double x, double y, std::uint32_t nSeed )
{
	const auto nX = static_cast<std::int64_t>( std::floor( x ) );
	const auto nY = static_cast<std::int64_t>( std::floor( y ) );
	double flFirst = 9.0;
	double flSecond = 9.0;
	for ( std::int64_t j = nY - 1; j <= nY + 1; j++ )
	{
		for ( std::int64_t i = nX - 1; i <= nX + 1; i++ )
		{
			const std::uint32_t nHash = HashPoint( i, j, nSeed );
			const double flPx = static_cast<double>( i ) + static_cast<double>( nHash & 0xffffu ) / 65535.0;
			const double flPy = static_cast<double>( j ) + static_cast<double>( ( nHash >> 16 ) & 0xffffu ) / 65535.0;
			const double fl = std::hypot( x - flPx, y - flPy );
			if ( fl < flFirst )
			{
				flSecond = flFirst;
				flFirst = fl;
			}
			else if ( fl < flSecond )
			{
				flSecond = fl;
			}
		}
	}
	return { flFirst, flSecond };
}

//-----------------------------------------------------------------------------
// Purpose: The heights the ground runs between: the top of the brushes under it, and the
//          box's top (a cave: the bottom of the brushes over it).
//-----------------------------------------------------------------------------
struct Range_t
{
	double m_flFloor = 0.0;
	double m_flTop = 0.0;
};

Range_t RangeOf( const TerrainParams_t &params, const Box_t &box )
{
	Range_t range;
	range.m_flFloor = box.m_Mins[ 2 ] + params.m_flThickness;
	range.m_flTop = IsCaveKind( params.m_nKind ) ? box.m_Maxs[ 2 ] - params.m_flThickness : box.m_Maxs[ 2 ];
	return range;
}

//-----------------------------------------------------------------------------
// Purpose: The box seen along a ravine's or tunnel's path, which runs along its longer side.
//-----------------------------------------------------------------------------
struct PathFrame_t
{
	bool m_bAlongX = true;
	double m_flLength = 0.0; // along the path
	double m_flSpan = 0.0;   // across it
};

PathFrame_t FrameOf( const Box_t &box )
{
	PathFrame_t frame;
	frame.m_bAlongX = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] >= box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	frame.m_flLength = frame.m_bAlongX ? box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] : box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	frame.m_flSpan = frame.m_bAlongX ? box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] : box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	return frame;
}

//-----------------------------------------------------------------------------
// Purpose: A path landform's course through its control points: a smooth curve (Catmull-Rom)
//          along each join, from a point's parent to it, as short straight pieces. A point
//          asks where it lies by the course: how far along (from the first point of its
//          branch), how far across and to which side, and the course's width and height
//          there. An end of the course near a side of the box (or past it) runs on straight
//          out of it, as the seed's path runs the box's whole length.
//-----------------------------------------------------------------------------
// Purpose: A path landform's course through its control points: each path of them
//          (TerrainControlChains) as the spline tool's curve (map/Spline.h: through every
//          point, its handles kept), as short straight pieces. A point asks where it lies by
//          the course: how far along (from the start of its path's first path), how far across
//          and to which side, and the course's width and height there. An end of the course
//          near a side of the box (or past it) runs on straight out of it, as the seed's path
//          runs the box's whole length.
//-----------------------------------------------------------------------------
class CCourse
{
public:
	CCourse( const TerrainParams_t &params, const Box_t &box );

	struct Near_t
	{
		double m_flAlong = 0.0;  // along the course from its start
		double m_flAcross = 0.0; // across it, signed: more is to its left
		double m_flWidth = 0.0;  // its width there
		double m_flZ = 0.0;      // its height there
		double m_flShape = 0.0;  // the landform's own height (Shape) on it there
		NodeValues_t m_Local{};  // the points' own settings there (when HasLocal)
		double m_flRapid = 0.0;  // 0 to 1: how much of a rapid's rocks are on its bed there
	};
	[[nodiscard]] Near_t At( double x, double y ) const;
	// The longest branch's length, from its start to its end.
	[[nodiscard]] double GetLength() const { return m_flLength; }
	// The landform's height along the course, worked out once (it is asked at every sample).
	void FindShapes( const TerrainParams_t &params, const Box_t &box );
	// Whether its points have settings of their own (Near_t::m_Local).
	[[nodiscard]] bool HasLocal() const { return m_bLocal; }

private:
	struct Piece_t
	{
		double m_flAx = 0.0, m_flAy = 0.0, m_flBx = 0.0, m_flBy = 0.0;
		double m_flAlongA = 0.0, m_flAlongB = 0.0;
		double m_flWidthA = 0.0, m_flWidthB = 0.0;
		double m_flZA = 0.0, m_flZB = 0.0;
		double m_flShapeA = 0.0, m_flShapeB = 0.0;
		NodeValues_t m_LocalA{}, m_LocalB{};
		double m_flRapidA = 0.0, m_flRapidB = 0.0;
		bool m_bOpenA = false, m_bOpenB = false; // runs on past this end
	};
	// A piece's reach: an open end carried far past the box, so the grid sees it.
	[[nodiscard]] std::array<double, 4> ReachOf( const Piece_t &piece ) const;
	void BuildGrid( const Box_t &box );
	void Nearest( const Piece_t &piece, double x, double y, double &flBest, Near_t &best ) const;

	std::vector<Piece_t> m_Pieces;
	double m_flLength = 0.0;
	double m_flReach = 0.0;
	bool m_bLocal = false;
	// Pieces that may be nearest to a point in each cell (a cell's list holds every piece that
	// comes closer to some point of it than the farthest any piece need be).
	Point_t m_GridMins{};
	double m_flCell = 1.0;
	int m_nCellsX = 0, m_nCellsY = 0;
	std::vector<std::vector<std::uint32_t>> m_Cells;
	// The last point asked (a sample asks it two or three times over).
	mutable double m_flLastX = std::numeric_limits<double>::quiet_NaN(), m_flLastY = 0.0;
	mutable Near_t m_Last;
};

CCourse::CCourse( const TerrainParams_t &params, const Box_t &box )
{
	const CNoLocalOptions none;
	const std::span<const TerrainControlPoint_t> points = params.m_ControlPoints;
	const double flOwnWidth = std::max( params.m_flWidth, 1.0 );
	const auto widthOf = [ & ]( std::size_t n ) { return points[ n ].m_flWidth > 0.0 ? points[ n ].m_flWidth : flOwnWidth; };
	m_bLocal = HasNodeValues( params );
	std::vector<NodeValues_t> values( points.size() );
	if ( m_bLocal )
		for ( std::size_t n = 0; n < points.size(); n++ )
			values[ n ] = NodeValues( params, &points[ n ] );
	const Range_t range = RangeOf( params, box );
	const double flRoom = std::max( range.m_flTop - range.m_flFloor, 1.0 );
	std::vector<bool> hasChild( points.size(), false );
	for ( std::size_t n = 0; n < points.size(); n++ )
		if ( const int nParent = TerrainControlParent( points, n ); nParent >= 0 )
			hasChild[ static_cast<std::size_t>( nParent ) ] = true;
	// An end within its width of a side, or past it, runs out of the box.
	const auto nearSide = [ & ]( std::size_t n ) {
		const Point_t &p = points[ n ].m_Position;
		const double flReach = std::max( widthOf( n ), 64.0 );
		return std::min( { p[ 0 ] - box.m_Mins[ 0 ], box.m_Maxs[ 0 ] - p[ 0 ], p[ 1 ] - box.m_Mins[ 1 ], box.m_Maxs[ 1 ] - p[ 1 ] } ) <= flReach;
	};
	// How far along each point is, its path's start counting from where it branches off.
	std::vector<double> along( points.size(), 0.0 );
	// Pieces some 48 units long: the curve's samples (every 4 units) taken a dozen at a time.
	// Every sample a piece made a 256 by 256 picture through 33 points a third slower again.
	constexpr double PIECE_LENGTH = 48.0;
	for ( const TerrainChain_t &chain : TerrainControlChains( points ) )
	{
		const std::size_t nFirst = chain.m_Points.front();
		const double flStart = chain.m_bBranch ? along[ nFirst ] : 0.0;
		if ( chain.m_Points.size() < 2 )
		{
			// A point standing alone is a course of its own: a round end all about it.
			const Point_t &p = points[ nFirst ].m_Position;
			Piece_t piece{ p[ 0 ], p[ 1 ], p[ 0 ], p[ 1 ], flStart, flStart, widthOf( nFirst ), widthOf( nFirst ), p[ 2 ], p[ 2 ] };
			piece.m_LocalA = piece.m_LocalB = values[ nFirst ];
			m_Pieces.push_back( piece );
			continue;
		}
		const CSplineCurve curve( TerrainChainSpline( points, chain, flOwnWidth ) );
		if ( !curve.IsValid() )
			continue;
		const std::vector<double> &distances = curve.PointDistances();
		for ( std::size_t k = 1; k < chain.m_Points.size() && k < distances.size(); k++ )
			along[ chain.m_Points[ k ] ] = flStart + distances[ k ];
		const std::size_t nKnown = std::min( chain.m_Points.size(), distances.size() );
		// Which of the path's points are ends of it (an end role means nothing elsewhere).
		const auto isEnd = [ & ]( std::size_t j ) { return ( j == 0 && !chain.m_bBranch ) || ( j + 1 == chain.m_Points.size() && !chain.m_bJoin && !hasChild[ chain.m_Points.back() ] ); };
		// A sample's width, height, settings and rocks: the curve's, then the points' roles
		// round it (Verd 2026-12-09), each over a width or so of the course either side of
		// its point but a drop's, which falls between its point and the next.
		struct Sample_t
		{
			double m_flWidth = 0.0, m_flZ = 0.0, m_flRapid = 0.0;
			NodeValues_t m_Local{};
		};
		const auto sampleAt = [ & ]( const SplineFrame_t &frame ) {
			Sample_t out;
			out.m_flWidth = frame.m_flWidth;
			out.m_flZ = frame.m_Position[ 2 ];
			const double s = frame.m_flDistance;
			std::size_t k = 0;
			while ( k + 2 < nKnown && distances[ k + 1 ] <= s )
				k++;
			if ( m_bLocal )
			{
				const double flSpan = distances[ k + 1 ] - distances[ k ];
				out.m_Local = LerpValues( values[ chain.m_Points[ k ] ], values[ chain.m_Points[ k + 1 ] ], flSpan > 1e-9 ? std::clamp( ( s - distances[ k ] ) / flSpan, 0.0, 1.0 ) : 0.0 );
			}
			for ( std::size_t j = 0; j < nKnown; j++ )
			{
				const TerrainControlPoint_t &point = points[ chain.m_Points[ j ] ];
				if ( point.m_nRole == TerrainRole_t::TERRAIN_ROLE_NONE )
					continue;
				const double flWidth = widthOf( chain.m_Points[ j ] );
				const double flFrom = s - distances[ j ];
				const auto bell = [ & ]( double flReach ) { return std::exp( -( flFrom / flReach ) * ( flFrom / flReach ) ); };
				switch ( point.m_nRole )
				{
					case TerrainRole_t::TERRAIN_ROLE_DROP:
					{
						// The point's height held a little past it, then down at once to the
						// next point's, a plunge pool at the foot.
						if ( j + 1 >= nKnown || flFrom < 0.0 || s > distances[ j + 1 ] )
							break;
						const double flTop = point.m_Position[ 2 ];
						const double flFoot = points[ chain.m_Points[ j + 1 ] ].m_Position[ 2 ];
						const double flFall = std::max( flWidth * 0.15, 16.0 );
						const double flHold = std::max( flWidth * 0.1, 8.0 );
						out.m_flZ = std::lerp( flTop, flFoot, SmoothStep( flHold, flHold + flFall, flFrom ) );
						const double flPoolAt = flHold + flFall + flWidth * 0.4;
						const double flPool = std::min( std::abs( flTop - flFoot ) * 0.2, flWidth * 0.25 );
						out.m_flZ -= flPool * std::exp( -( ( flFrom - flPoolAt ) / ( flWidth * 0.4 ) ) * ( ( flFrom - flPoolAt ) / ( flWidth * 0.4 ) ) );
						break;
					}
					case TerrainRole_t::TERRAIN_ROLE_POOL:
					{
						const double b = bell( flWidth * 0.9 );
						out.m_flWidth *= 1.0 + b;
						out.m_flZ -= flWidth * 0.2 * b;
						break;
					}
					case TerrainRole_t::TERRAIN_ROLE_RAPID:
					{
						const double b = bell( flWidth * 1.5 );
						out.m_flWidth *= 1.0 - 0.35 * b;
						out.m_flRapid = std::max( out.m_flRapid, b );
						break;
					}
					case TerrainRole_t::TERRAIN_ROLE_PEAK: out.m_flZ += flRoom * 0.18 * bell( flWidth * 1.2 ); break;
					case TerrainRole_t::TERRAIN_ROLE_SOURCE:
						// To a third of its width over the last three widths.
						if ( isEnd( j ) )
							out.m_flWidth *= 0.35 + 0.65 * SmoothStep( 0.0, flWidth * 3.0, std::abs( flFrom ) );
						break;
					case TerrainRole_t::TERRAIN_ROLE_MOUTH:
						if ( isEnd( j ) )
							out.m_flWidth *= 1.6 - 0.6 * SmoothStep( 0.0, flWidth * 3.0, std::abs( flFrom ) );
						break;
					case TerrainRole_t::TERRAIN_ROLE_SPUR:
						// Narrower and down by a quarter of the room over the last two widths.
						if ( isEnd( j ) )
						{
							const double flNear = 1.0 - SmoothStep( 0.0, flWidth * 2.0, std::abs( flFrom ) );
							out.m_flWidth *= 1.0 - 0.4 * flNear;
							out.m_flZ -= flRoom * 0.25 * flNear;
						}
						break;
					case TerrainRole_t::TERRAIN_ROLE_PASS:
					{
						const double b = bell( flWidth * 1.2 );
						out.m_flZ -= flRoom * 0.18 * b;
						out.m_flWidth *= 1.0 - 0.2 * b;
						break;
					}
					default: break;
				}
			}
			return out;
		};
		const std::vector<SplineFrame_t> &samples = curve.Samples();
		// A mouth runs out wherever it is; a source or a spur's end never does.
		const auto opens = [ & ]( std::size_t n ) {
			const TerrainRole_t nRole = points[ n ].m_nRole;
			return nRole == TerrainRole_t::TERRAIN_ROLE_MOUTH || ( nRole != TerrainRole_t::TERRAIN_ROLE_SOURCE && nRole != TerrainRole_t::TERRAIN_ROLE_SPUR && nearSide( n ) );
		};
		const bool bOpenStart = !chain.m_bBranch && opens( nFirst );
		const bool bOpenEnd = !chain.m_bJoin && !hasChild[ chain.m_Points.back() ] && opens( chain.m_Points.back() );
		std::size_t nFrom = 0;
		Sample_t from = sampleAt( samples[ 0 ] );
		for ( std::size_t i = 1; i < samples.size(); i++ )
		{
			if ( i + 1 < samples.size() && samples[ i ].m_flDistance - samples[ nFrom ].m_flDistance < PIECE_LENGTH )
				continue;
			const SplineFrame_t &a = samples[ nFrom ];
			const SplineFrame_t &b = samples[ i ];
			const Sample_t to = sampleAt( b );
			Piece_t piece;
			piece.m_flAx = a.m_Position[ 0 ], piece.m_flAy = a.m_Position[ 1 ];
			piece.m_flBx = b.m_Position[ 0 ], piece.m_flBy = b.m_Position[ 1 ];
			piece.m_flAlongA = flStart + a.m_flDistance, piece.m_flAlongB = flStart + b.m_flDistance;
			piece.m_flWidthA = from.m_flWidth, piece.m_flWidthB = to.m_flWidth;
			piece.m_flZA = from.m_flZ, piece.m_flZB = to.m_flZ;
			piece.m_LocalA = from.m_Local, piece.m_LocalB = to.m_Local;
			piece.m_flRapidA = from.m_flRapid, piece.m_flRapidB = to.m_flRapid;
			piece.m_bOpenA = nFrom == 0 && bOpenStart;
			piece.m_bOpenB = i + 1 == samples.size() && bOpenEnd;
			m_Pieces.push_back( piece );
			m_flLength = std::max( m_flLength, piece.m_flAlongB );
			nFrom = i;
			from = to;
		}
	}
	BuildGrid( box );
}

//-----------------------------------------------------------------------------
// Purpose: An open end runs on twice the box's diagonal: further than any point asked.
//-----------------------------------------------------------------------------
std::array<double, 4> CCourse::ReachOf( const Piece_t &piece ) const
{
	std::array<double, 4> reach{ piece.m_flAx, piece.m_flAy, piece.m_flBx, piece.m_flBy };
	const double flDx = piece.m_flBx - piece.m_flAx, flDy = piece.m_flBy - piece.m_flAy;
	const double flLength = std::hypot( flDx, flDy );
	if ( flLength < 1e-9 )
		return reach;
	const double ux = flDx / flLength * m_flReach, uy = flDy / flLength * m_flReach;
	if ( piece.m_bOpenA )
		reach[ 0 ] -= ux, reach[ 1 ] -= uy;
	if ( piece.m_bOpenB )
		reach[ 2 ] += ux, reach[ 3 ] += uy;
	return reach;
}

//-----------------------------------------------------------------------------
// Purpose: Cells some 64 to a side over the box and a cell round it. A point in a cell is no
//          further from its nearest piece than the cell's middle is from the middle's nearest
//          plus half the cell's diagonal, so a piece can be nearest only if the middle is
//          within that plus the whole diagonal of it. A river on a 16384 box through the
//          seed's 33 points: 256 by 256 heights on one thread took 4.2 s looking through every
//          piece (and the landform worked out again on the course), 0.14 s so, next to 0.11 s
//          without points (2026-12-09).
//-----------------------------------------------------------------------------
void CCourse::BuildGrid( const Box_t &box )
{
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ], flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	m_flReach = 2.0 * std::hypot( flWidth, flDepth ) + 1024.0;
	m_flCell = std::max( std::max( flWidth, flDepth ) / 64.0, 32.0 );
	m_GridMins = { box.m_Mins[ 0 ] - m_flCell, box.m_Mins[ 1 ] - m_flCell, 0.0 };
	m_nCellsX = static_cast<int>( std::ceil( flWidth / m_flCell ) ) + 2;
	m_nCellsY = static_cast<int>( std::ceil( flDepth / m_flCell ) ) + 2;
	m_Cells.assign( static_cast<std::size_t>( m_nCellsX ) * static_cast<std::size_t>( m_nCellsY ), {} );
	std::vector<std::array<double, 4>> reaches;
	for ( const Piece_t &piece : m_Pieces )
		reaches.push_back( ReachOf( piece ) );
	const auto squared = []( const std::array<double, 4> &r, double x, double y ) {
		const double flDx = r[ 2 ] - r[ 0 ], flDy = r[ 3 ] - r[ 1 ];
		const double flLengthSq = flDx * flDx + flDy * flDy;
		const double t = flLengthSq > 1e-12 ? std::clamp( ( ( x - r[ 0 ] ) * flDx + ( y - r[ 1 ] ) * flDy ) / flLengthSq, 0.0, 1.0 ) : 0.0;
		const double ex = x - r[ 0 ] - flDx * t, ey = y - r[ 1 ] - flDy * t;
		return ex * ex + ey * ey;
	};
	const double flDiagonal = m_flCell * std::numbers::sqrt2;
	std::vector<double> apart( m_Pieces.size() );
	for ( int j = 0; j < m_nCellsY; j++ )
		for ( int i = 0; i < m_nCellsX; i++ )
		{
			const double x = m_GridMins[ 0 ] + ( i + 0.5 ) * m_flCell, y = m_GridMins[ 1 ] + ( j + 0.5 ) * m_flCell;
			double flNearest = std::numeric_limits<double>::max();
			for ( std::size_t n = 0; n < m_Pieces.size(); n++ )
			{
				apart[ n ] = squared( reaches[ n ], x, y );
				flNearest = std::min( flNearest, apart[ n ] );
			}
			const double flLimit = std::sqrt( flNearest ) + flDiagonal + 1e-6;
			std::vector<std::uint32_t> &cell = m_Cells[ static_cast<std::size_t>( j ) * static_cast<std::size_t>( m_nCellsX ) + static_cast<std::size_t>( i ) ];
			for ( std::size_t n = 0; n < m_Pieces.size(); n++ )
				if ( apart[ n ] <= flLimit * flLimit )
					cell.push_back( static_cast<std::uint32_t>( n ) );
		}
}

//-----------------------------------------------------------------------------
// Purpose: The landform's height at each piece's ends, taken on the course itself.
//-----------------------------------------------------------------------------
double Shape( const TerrainParams_t &params, const Box_t &box, double x, double y );

void CCourse::FindShapes( const TerrainParams_t &params, const Box_t &box )
{
	for ( Piece_t &piece : m_Pieces )
	{
		{
			std::optional<CLocalOptions> local;
			if ( m_bLocal )
				local.emplace( params.m_nKind, piece.m_LocalA );
			piece.m_flShapeA = Shape( params, box, piece.m_flAx, piece.m_flAy );
		}
		std::optional<CLocalOptions> local;
		if ( m_bLocal )
			local.emplace( params.m_nKind, piece.m_LocalB );
		piece.m_flShapeB = Shape( params, box, piece.m_flBx, piece.m_flBy );
	}
	m_flLastX = std::numeric_limits<double>::quiet_NaN();
}

//-----------------------------------------------------------------------------
// Purpose: The point on a piece nearest (x, y), kept when it is nearer than the best so far.
//-----------------------------------------------------------------------------
void CCourse::Nearest( const Piece_t &piece, double x, double y, double &flBest, Near_t &best ) const
{
	const double flDx = piece.m_flBx - piece.m_flAx;
	const double flDy = piece.m_flBy - piece.m_flAy;
	const double flLengthSq = flDx * flDx + flDy * flDy;
	double t = flLengthSq > 1e-9 ? ( ( x - piece.m_flAx ) * flDx + ( y - piece.m_flAy ) * flDy ) / flLengthSq : 0.0;
	t = std::clamp( t, piece.m_bOpenA ? -1e9 : 0.0, piece.m_bOpenB ? 1e9 : 1.0 );
	const double flCx = piece.m_flAx + flDx * t;
	const double flCy = piece.m_flAy + flDy * t;
	const double flDistanceSq = ( x - flCx ) * ( x - flCx ) + ( y - flCy ) * ( y - flCy );
	if ( flDistanceSq >= flBest )
		return;
	flBest = flDistanceSq;
	const double flDistance = std::sqrt( flDistanceSq );
	const double tIn = std::clamp( t, 0.0, 1.0 );
	best.m_flAlong = std::lerp( piece.m_flAlongA, piece.m_flAlongB, t );
	best.m_flAcross = ( flDx * ( y - piece.m_flAy ) - flDy * ( x - piece.m_flAx ) ) >= 0.0 ? flDistance : -flDistance;
	best.m_flWidth = std::lerp( piece.m_flWidthA, piece.m_flWidthB, tIn );
	best.m_flZ = std::lerp( piece.m_flZA, piece.m_flZB, tIn );
	best.m_flShape = std::lerp( piece.m_flShapeA, piece.m_flShapeB, tIn );
	best.m_flRapid = std::lerp( piece.m_flRapidA, piece.m_flRapidB, tIn );
	if ( m_bLocal )
		best.m_Local = LerpValues( piece.m_LocalA, piece.m_LocalB, tIn );
}

//-----------------------------------------------------------------------------
// Purpose: Through the cell's pieces; a point off the grid looks at them all.
//-----------------------------------------------------------------------------
CCourse::Near_t CCourse::At( double x, double y ) const
{
	if ( x == m_flLastX && y == m_flLastY )
		return m_Last;
	Near_t best;
	double flBest = std::numeric_limits<double>::max();
	const int i = static_cast<int>( std::floor( ( x - m_GridMins[ 0 ] ) / m_flCell ) );
	const int j = static_cast<int>( std::floor( ( y - m_GridMins[ 1 ] ) / m_flCell ) );
	if ( i >= 0 && j >= 0 && i < m_nCellsX && j < m_nCellsY )
	{
		for ( const std::uint32_t n : m_Cells[ static_cast<std::size_t>( j ) * static_cast<std::size_t>( m_nCellsX ) + static_cast<std::size_t>( i ) ] )
			Nearest( m_Pieces[ n ], x, y, flBest, best );
	}
	else
	{
		for ( const Piece_t &piece : m_Pieces )
			Nearest( piece, x, y, flBest, best );
	}
	m_flLastX = x, m_flLastY = y, m_Last = best;
	return best;
}

//-----------------------------------------------------------------------------
// Purpose: The course for these points and box, built once while they and the landform stay
//          the same (as NetworkFor: each thread keeps the last it used, one is built for them
//          all); null when the landform follows the seed's path. Each thread looks through its
//          own copy, which remembers the last point asked.
//-----------------------------------------------------------------------------
const CCourse *CourseFor( const TerrainParams_t &params, const Box_t &box )
{
	if ( params.m_ControlPoints.empty() || TerrainControlFor( params.m_nKind ) != TerrainControl_t::TERRAIN_CONTROL_COURSE )
		return nullptr;
	// What the course and the landform's height along it read.
	struct Key_t
	{
		TerrainKind_t m_nKind{};
		std::uint32_t m_nSeed = 0;
		double m_flWidth = 0.0, m_flFeature = 0.0, m_flRoughness = 0.0;
		int m_nOctaves = 0, m_nTerraces = 0;
		bool m_bOpenEnds = false;
		Point_t m_Mins{}, m_Maxs{};
		std::map<std::string, double, std::less<>> m_Options;
		std::vector<TerrainControlPoint_t> m_Points;
		std::shared_ptr<const Heightmap_t> m_pHeightmap; // the course's heights along it are the picture's
		[[nodiscard]] bool Matches( const TerrainParams_t &p, const Box_t &b ) const
		{
			return m_nKind == p.m_nKind && m_nSeed == p.m_nSeed && m_flWidth == p.m_flWidth && m_flFeature == p.m_flFeatureSize && m_flRoughness == p.m_flRoughness && m_nOctaves == p.m_nOctaves && m_nTerraces == p.m_nTerraces && m_bOpenEnds == p.m_bOpenEnds && m_Mins == b.m_Mins && m_Maxs == b.m_Maxs && m_Options == p.m_Options && m_Points == p.m_ControlPoints && m_pHeightmap == p.m_pHeightmap;
		}
	};
	const auto keyOf = [ & ] { return Key_t{ params.m_nKind, params.m_nSeed, params.m_flWidth, params.m_flFeatureSize, params.m_flRoughness, params.m_nOctaves, params.m_nTerraces, params.m_bOpenEnds, box.m_Mins, box.m_Maxs, params.m_Options, params.m_ControlPoints, params.m_pHeightmap }; };
	// While a course works out its shapes, it answers for itself.
	thread_local const CCourse *pBuilding = nullptr;
	if ( pBuilding )
		return pBuilding;
	thread_local Key_t threadKey;
	thread_local std::unique_ptr<CCourse> pThreadCourse;
	if ( pThreadCourse && threadKey.Matches( params, box ) )
		return pThreadCourse.get();
	static std::mutex mutex;
	static Key_t sharedKey;
	static std::shared_ptr<const CCourse> pShared;
	std::shared_ptr<const CCourse> pFound;
	{
		const std::lock_guard lock( mutex );
		if ( pShared && sharedKey.Matches( params, box ) )
			pFound = pShared;
	}
	if ( !pFound )
	{
		auto pBuilt = std::make_shared<CCourse>( params, box );
		pBuilding = pBuilt.get();
		pBuilt->FindShapes( params, box );
		pBuilding = nullptr;
		const std::lock_guard lock( mutex );
		pShared = pBuilt;
		sharedKey = keyOf();
		pFound = pBuilt;
	}
	pThreadCourse = std::make_unique<CCourse>( *pFound );
	threadKey = keyOf();
	return pThreadCourse.get();
}

//-----------------------------------------------------------------------------
// Purpose: Where (x, y) lies by a path landform's path: along it and across it, in the box's
//          frame (across from the box's side, the path at the span's middle where it follows
//          control points), and how far from it, in widths of the landform's own (a course
//          twice as wide there reads half as far).
//-----------------------------------------------------------------------------
struct PathPlace_t
{
	double m_flAlong = 0.0;
	double m_flAcross = 0.0;
	double m_flDistance = 0.0;
};

double PathMiddle( const TerrainParams_t &params, const PathFrame_t &frame, double flAlong );

PathPlace_t PathPlace( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const PathFrame_t frame = FrameOf( box );
	PathPlace_t place;
	if ( const CCourse *pCourse = CourseFor( params, box ) )
	{
		const CCourse::Near_t near = pCourse->At( x, y );
		// Along the course as far along the box: a landform that changes along it (a glacier's
		// fall, a waterfall's step) changes along the course instead.
		place.m_flAlong = near.m_flAlong * frame.m_flLength / std::max( pCourse->GetLength(), 1.0 );
		place.m_flAcross = frame.m_flSpan * 0.5 + near.m_flAcross;
		place.m_flDistance = std::abs( near.m_flAcross ) * std::max( params.m_flWidth, 1.0 ) / std::max( near.m_flWidth, 1.0 );
		return place;
	}
	place.m_flAlong = frame.m_bAlongX ? x - box.m_Mins[ 0 ] : y - box.m_Mins[ 1 ];
	place.m_flAcross = frame.m_bAlongX ? y - box.m_Mins[ 1 ] : x - box.m_Mins[ 0 ];
	place.m_flDistance = std::abs( place.m_flAcross - PathMiddle( params, frame, place.m_flAlong ) );
	return place;
}

//-----------------------------------------------------------------------------
// Purpose: Where the path is across the box at flAlong: swinging a quarter of the span's room
//          each way, slowly.
//-----------------------------------------------------------------------------
double PathMiddle( const TerrainParams_t &params, const PathFrame_t &frame, double flAlong )
{
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double flSwing = std::max( frame.m_flSpan * 0.5 - params.m_flWidth * 0.5, 0.0 ) * 0.5 * TerrainOption( params, "wander", 1.0 );
	return frame.m_flSpan * 0.5 + flSwing * ( 0.7 * Noise( flAlong / ( flFeature * 2.0 ), 0.5, params.m_nSeed * 131u + 29u ) + 0.3 * Noise( flAlong / flFeature, 3.5, params.m_nSeed * 131u + 31u ) );
}

//-----------------------------------------------------------------------------
// Purpose: How far (x, y) is across from the winding path a ravine follows.
//-----------------------------------------------------------------------------
double PathDistance( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	return PathPlace( params, box, x, y ).m_flDistance;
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
// Purpose: A side's ground at t (0 to 1 along it), between the nearest samples that found
//          some; none when the side found none.
//-----------------------------------------------------------------------------
std::optional<double> SideHeight( const std::vector<double> &samples, double t )
{
	if ( samples.empty() )
		return std::nullopt;
	const double flAt = std::clamp( t, 0.0, 1.0 ) * static_cast<double>( samples.size() - 1 );
	const auto nLeft0 = static_cast<std::ptrdiff_t>( std::floor( flAt ) );
	const auto nCount = static_cast<std::ptrdiff_t>( samples.size() );
	std::ptrdiff_t nLeft = nLeft0;
	while ( nLeft >= 0 && std::isnan( samples[ static_cast<std::size_t>( nLeft ) ] ) )
		nLeft--;
	std::ptrdiff_t nRight = std::min( nLeft0 + 1, nCount - 1 );
	while ( nRight < nCount && std::isnan( samples[ static_cast<std::size_t>( nRight ) ] ) )
		nRight++;
	if ( nLeft < 0 && nRight >= nCount )
		return std::nullopt;
	if ( nLeft < 0 )
		return samples[ static_cast<std::size_t>( nRight ) ];
	if ( nRight >= nCount || nRight == nLeft )
		return samples[ static_cast<std::size_t>( nLeft ) ];
	const double f = std::clamp( ( flAt - static_cast<double>( nLeft ) ) / static_cast<double>( nRight - nLeft ), 0.0, 1.0 );
	return std::lerp( samples[ static_cast<std::size_t>( nLeft ) ], samples[ static_cast<std::size_t>( nRight ) ], f );
}

//-----------------------------------------------------------------------------
// Purpose: The ground around the box as felt at (x, y): each side that found ground weighs in
//          by how near it is, so the mix is the side's own at its edge. pBlend gets 0 at a side
//          with ground to 1 a third of the way in from all of them.
//-----------------------------------------------------------------------------
std::optional<double> AroundHeight( const TerrainSite_t &site, const Box_t &box, double x, double y, double *pBlend )
{
	const double flWidth = std::max( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ], 1.0 );
	const double flDepth = std::max( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ], 1.0 );
	const std::array<double, 4> distances = { y - box.m_Mins[ 1 ], box.m_Maxs[ 1 ] - y, x - box.m_Mins[ 0 ], box.m_Maxs[ 0 ] - x };
	const std::array<double, 4> along = { ( x - box.m_Mins[ 0 ] ) / flWidth, ( x - box.m_Mins[ 0 ] ) / flWidth, ( y - box.m_Mins[ 1 ] ) / flDepth, ( y - box.m_Mins[ 1 ] ) / flDepth };
	const std::array<double, 4> halves = { flDepth * 0.5, flDepth * 0.5, flWidth * 0.5, flWidth * 0.5 };
	double flSum = 0.0;
	double flWeights = 0.0;
	double flNearest = 1e30;
	for ( std::size_t e = 0; e < 4; e++ )
	{
		const std::optional<double> height = SideHeight( site.m_Edges[ e ], along[ e ] );
		if ( !height )
			continue;
		const double d = std::max( distances[ e ], 0.0 );
		const double w = 1.0 / ( d * d + 1.0 );
		flSum += *height * w;
		flWeights += w;
		flNearest = std::min( flNearest, d / halves[ e ] );
	}
	if ( flWeights <= 0.0 )
		return std::nullopt;
	if ( pBlend )
		*pBlend = SmoothStep( 0.0, 0.66, flNearest );
	return flSum / flWeights;
}

//-----------------------------------------------------------------------------
// Purpose: What a point of a tunnel network lies by: how far it is from the wall of the hollow
//          round it in plan (less than nothing inside), that hollow's half width and heights
//          there, and the way out from its middle (shorter than one where two hollows pull
//          different ways).
//-----------------------------------------------------------------------------
struct Junction_t
{
	double m_flDistance = 1e9;
	double m_flRadius = 1.0;
	double m_flCentre = 0.0;
	double m_flBelow = 0.0;
	double m_flAbove = 0.0;
	double m_flOutX = 0.0;
	double m_flOutY = 0.0;
	NodeValues_t m_Local{}; // the control points' own settings there (when the network HasLocal)
};

//-----------------------------------------------------------------------------
// Purpose: A cave system's or the canyons' hollows: chambers scattered through the box on a
//          jittered grid, joined by winding tunnels as a tree with a few loops, and with open
//          ends two more tunnels out of the box's ends. Each is a run of capsules (a chamber
//          one capsule with both ends together); a point's hollow is all of them blended, so
//          tunnels open into chambers without a corner.
//-----------------------------------------------------------------------------
class CTunnelNetwork
{
public:
	CTunnelNetwork( const TerrainParams_t &params, const Box_t &box );
	// Read from a grid of samples over the box, far quicker than every part at every point.
	[[nodiscard]] Junction_t At( double x, double y ) const;
	// Its chambers (or control points) and the tree of tunnels between them, as control points.
	[[nodiscard]] const std::vector<TerrainControlPoint_t> &GetLayout() const { return m_Layout; }
	// Whether its control points have settings of their own (Junction_t::m_Local).
	[[nodiscard]] bool HasLocal() const { return m_bLocal; }

private:
	// Among the parts listed (indices into m_Parts, in order), or all of them.
	[[nodiscard]] Junction_t Exactly( double x, double y, std::span<const std::uint32_t> parts = {} ) const;
	struct Part_t
	{
		double m_flAx = 0.0, m_flAy = 0.0, m_flBx = 0.0, m_flBy = 0.0;
		double m_flRadiusA = 0.0, m_flRadiusB = 0.0;
		double m_flCentreA = 0.0, m_flCentreB = 0.0;
		double m_flBelowA = 0.0, m_flBelowB = 0.0;
		double m_flAboveA = 0.0, m_flAboveB = 0.0;
		NodeValues_t m_LocalA{}, m_LocalB{};
		std::size_t m_nHollow = 0; // the chamber or tunnel it is part of
	};
	std::vector<Part_t> m_Parts;
	std::size_t m_nHollows = 0;
	double m_flBlend = 64.0; // how far apart two hollows blend
	double m_flMinX = 0.0, m_flMinY = 0.0, m_flStep = 16.0;
	int m_nSamplesX = 0, m_nSamplesY = 0;
	std::vector<Junction_t> m_Samples;
	std::vector<TerrainControlPoint_t> m_Layout;
	bool m_bLocal = false;
};

CTunnelNetwork::CTunnelNetwork( const TerrainParams_t &params, const Box_t &box )
{
	const CNoLocalOptions none;
	const Range_t range = RangeOf( params, box );
	const double flRoom = std::max( range.m_flTop - range.m_flFloor, 1.0 );
	const double flHalf = std::max( params.m_flWidth * 0.5, 16.0 );
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	// Short of the room, so the rock's noise and the sections' rise have some to use.
	const double flTunnel = std::min( TunnelHeight( params, box ), flRoom * 0.8 );
	m_flBlend = flHalf * 0.35;
	const double flChamberSize = TerrainOption( params, "chamberSize", 1.75 );
	const double flChamberHeight = TerrainOption( params, "chamberHeight", 1.3 );
	const double flLoops = TerrainOption( params, "loops", 0.3 );
	const auto random = [ &params ]( std::int64_t i, std::int64_t j, std::uint32_t nSalt ) { return static_cast<double>( HashPoint( i, j, params.m_nSeed * 977u + nSalt ) & 0xffffu ) / 65535.0; };
	struct Node_t
	{
		double m_flX = 0.0, m_flY = 0.0;
		double m_flRadius = 0.0; // the chamber's; none at an entry
		double m_flCentre = 0.0;
		double m_flHeight = 0.0;
		double m_flTunnel = 0.0; // the height of tunnels leaving it from a chamber (headroom's)
		double m_flShaft = 0.0;  // a shaft's height from its floor (its chamber's), else 0
		int m_nOut = -1;         // an entry's: the axis it runs out of the box along (0 x, 1 y)
		NodeValues_t m_Local{};
		TerrainRole_t m_nRole = TerrainRole_t::TERRAIN_ROLE_NONE;
	};
	// How far a hollow's walls may reach from its middle and stay inside the box's sides (laid
	// round it, they reach no further than its half width and its taller half together).
	// Blending hollows where they meet widens them by up to a blend's length or so.
	const double flReach = std::max( std::min( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ], box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) * 0.5 - 16.0 - m_flBlend * 1.5, 32.0 );
	const auto fitRadius = [ flReach ]( double flRadius, double flHeight ) { return std::max( std::min( flRadius, flReach - flHeight * 0.6 ), 16.0 ); };
	std::vector<Node_t> nodes;
	std::vector<bool> chambers; // per node: a chamber of its own, else only tunnels' ends
	double flWinding = 1.0;     // the tunnels' bends, as a share of the seed's
	// One chamber to a cell about the feature size wide (at least a few tunnels' widths).
	const double flWide = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDeep = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	double flCell = std::max( TerrainOption( params, "chamberSpacing", flFeature ), params.m_flWidth * 2.5 );
	while ( std::round( flWide / flCell ) * std::round( flDeep / flCell ) > 48.0 )
		flCell *= 1.25;
	const int nCellsX = std::max( 1, static_cast<int>( std::round( flWide / flCell ) ) );
	const int nCellsY = std::max( 1, static_cast<int>( std::round( flDeep / flCell ) ) );
	const double flCellX = flWide / nCellsX;
	const double flCellY = flDeep / nCellsY;
	const auto heightsFor = [ & ]( double flHeight, double flPick ) {
		const double flBelow = flHeight * 0.4;
		const double flCentre = range.m_flFloor + flBelow + std::max( flRoom - flHeight, 0.0 ) * flPick;
		return flCentre;
	};
	std::vector<std::pair<std::size_t, std::size_t>> links;
	// Control points' tunnels follow their paths' curves (as the spline tool draws them): per
	// point, the path it is in and the segment that ends at it.
	std::vector<Spline_t> curves;
	std::vector<std::pair<int, std::size_t>> curveTo;
	std::size_t nTreeLinks = 0;
	if ( TerrainControlFor( params.m_nKind ) == TerrainControl_t::TERRAIN_CONTROL_NETWORK && !params.m_ControlPoints.empty() )
	{
		// The mapper's own points: each where it was put (in from the sides as far as its
		// walls need), a chamber where it has a width, and a tunnel to its parent.
		const std::span<const TerrainControlPoint_t> points = params.m_ControlPoints;
		m_bLocal = HasNodeValues( params );
		std::vector<bool> wide; // a chamber of its own, by its width or its role
		for ( std::size_t n = 0; n < points.size(); n++ )
		{
			const TerrainControlPoint_t &point = points[ n ];
			Node_t node;
			node.m_nRole = point.m_nRole;
			node.m_Local = NodeValues( params, &point );
			node.m_flTunnel = flTunnel;
			if ( m_bLocal )
			{
				// Its own headroom gives its own tunnels' height.
				const CLocalOptions local( params.m_nKind, node.m_Local );
				node.m_flTunnel = std::min( TunnelHeight( params, box ), flRoom * 0.8 );
			}
			double flHeight = point.m_flHeight > 0.0 ? point.m_flHeight : node.m_flTunnel;
			double flWidth = point.m_flWidth;
			switch ( point.m_nRole )
			{
				case TerrainRole_t::TERRAIN_ROLE_CHAMBER:
				case TerrainRole_t::TERRAIN_ROLE_BASIN:
					if ( flWidth <= 0.0 )
						flWidth = params.m_flWidth * flChamberSize;
					if ( point.m_flHeight <= 0.0 && IsCaveKind( params.m_nKind ) )
						flHeight = node.m_flTunnel * flChamberHeight;
					break;
				case TerrainRole_t::TERRAIN_ROLE_SHAFT:
					// Up from its floor to just under the rock's top; the tunnels meeting
					// it keep their own height but for their last stretch.
					if ( flWidth <= 0.0 )
						flWidth = params.m_flWidth * 0.8;
					node.m_flShaft = std::clamp( range.m_flTop - 8.0 - point.m_Position[ 2 ], flHeight, flRoom );
					break;
				default: break;
			}
			wide.push_back( flWidth > 0.0 );
			node.m_flHeight = std::min( flHeight, flRoom * 0.85 );
			node.m_flRadius = fitRadius( flWidth > 0.0 ? flWidth * 0.5 : flHalf, std::max( node.m_flHeight, node.m_flShaft ) );
			const double flInset = node.m_flRadius + node.m_flHeight * 0.6 + 16.0;
			const auto keep = [ flInset ]( double fl, double flMin, double flMax ) { return flMax - flMin > flInset * 2.0 ? std::clamp( fl, flMin + flInset, flMax - flInset ) : ( flMin + flMax ) * 0.5; };
			node.m_flX = keep( point.m_Position[ 0 ], box.m_Mins[ 0 ], box.m_Maxs[ 0 ] );
			node.m_flY = keep( point.m_Position[ 1 ], box.m_Mins[ 1 ], box.m_Maxs[ 1 ] );
			node.m_flCentre = point.m_Position[ 2 ] + node.m_flHeight * 0.4;
			nodes.push_back( node );
			if ( const int nParent = TerrainControlParent( points, n ); nParent >= 0 )
				links.emplace_back( static_cast<std::size_t>( nParent ), n );
		}
		nTreeLinks = links.size();
		// The joins beyond the tree: tunnels that may close loops, as the seed's loops do.
		for ( const TerrainChain_t &chain : TerrainControlChains( points ) )
			if ( chain.m_bJoin && chain.m_Points.size() == 2 )
				links.emplace_back( chain.m_Points[ 0 ], chain.m_Points[ 1 ] );
		curveTo.assign( points.size(), { -1, 0 } );
		for ( const TerrainChain_t &chain : TerrainControlChains( points ) )
		{
			if ( chain.m_Points.size() < 2 )
				continue;
			curves.push_back( TerrainChainSpline( points, chain, params.m_flWidth ) );
			for ( std::size_t k = 1; k < chain.m_Points.size(); k++ )
				curveTo[ chain.m_Points[ k ] ] = { static_cast<int>( curves.size() ) - 1, k - 1 };
		}
		for ( std::size_t n = 0; n < points.size(); n++ )
		{
			// An entrance's tunnel out joins it too.
			const bool bJoined = points[ n ].m_nRole == TerrainRole_t::TERRAIN_ROLE_ENTRANCE || std::ranges::any_of( links, [ n ]( const auto &link ) { return link.first == n || link.second == n; } );
			chambers.push_back( wide[ n ] || !bJoined );
		}
		flWinding = std::max( params.m_flControlWinding, 0.0 );
	}
	else
	{
		for ( int j = 0; j < nCellsY; j++ )
		{
			for ( int i = 0; i < nCellsX; i++ )
			{
				Node_t node;
				node.m_flHeight = std::min( flTunnel * ( flChamberHeight - 0.15 + 0.3 * random( i, j, 23 ) ), flRoom * 0.85 );
				node.m_flRadius = fitRadius( flHalf * flChamberSize * ( 0.75 + 0.5 * random( i, j, 7 ) ), node.m_flHeight );
				// Far enough in from the box's sides that the chamber's walls stay in.
				const double flInset = node.m_flRadius + node.m_flHeight * 0.6 + 16.0;
				const auto place = [ & ]( double flMin, double flCellSize, int n, double flSpan, double flRandom ) {
					const double fl = flCellSize * ( n + 0.2 + 0.6 * flRandom );
					return flMin + ( flSpan > flInset * 2.0 ? std::clamp( fl, flInset, flSpan - flInset ) : flSpan * 0.5 );
				};
				node.m_flX = place( box.m_Mins[ 0 ], flCellX, i, flWide, random( i, j, 3 ) );
				node.m_flY = place( box.m_Mins[ 1 ], flCellY, j, flDeep, random( i, j, 5 ) );
				node.m_flCentre = heightsFor( node.m_flHeight, random( i, j, 11 ) );
				node.m_flTunnel = flTunnel;
				nodes.push_back( node );
			}
		}
		// Tunnels: each chamber joined to the nearest one already joined (a tree, Prim's), then a few
		// more to a near one, for loops.
		{
			const std::size_t nChambers = nodes.size();
			std::vector<bool> joined( nChambers, false );
			joined[ 0 ] = true;
			for ( std::size_t nJoined = 1; nJoined < nChambers; nJoined++ )
			{
				double flBest = std::numeric_limits<double>::max();
				std::pair<std::size_t, std::size_t> best{ 0, 0 };
				for ( std::size_t a = 0; a < nChambers; a++ )
					for ( std::size_t b = 0; b < nChambers; b++ )
						if ( joined[ a ] && !joined[ b ] )
							if ( const double fl = std::hypot( nodes[ a ].m_flX - nodes[ b ].m_flX, nodes[ a ].m_flY - nodes[ b ].m_flY ); fl < flBest )
								flBest = fl, best = { a, b };
				joined[ best.second ] = true;
				links.push_back( best );
			}
			nTreeLinks = links.size();
			for ( std::size_t a = 0; a < nChambers; a++ )
			{
				if ( random( static_cast<std::int64_t>( a ), 0, 13 ) >= flLoops )
					continue;
				std::size_t nBest = a;
				double flBest = flCell * 1.6;
				for ( std::size_t b = 0; b < nChambers; b++ )
				{
					const bool bLinked = std::ranges::any_of( links, [ & ]( const auto &link ) { return ( link.first == a && link.second == b ) || ( link.first == b && link.second == a ); } );
					if ( const double fl = std::hypot( nodes[ a ].m_flX - nodes[ b ].m_flX, nodes[ a ].m_flY - nodes[ b ].m_flY ); b != a && !bLinked && fl < flBest )
						flBest = fl, nBest = b;
				}
				if ( nBest != a )
					links.emplace_back( a, nBest );
			}
		}
		chambers.assign( nodes.size(), true );
	}
	const std::size_t nChambers = nodes.size();
	// The layout as control points, to start the mapper's own from: in the order the tree
	// took them in, so the tunnels to them come in the same order (each tunnel's swell and
	// winding are its number's) and the points lay the same ground.
	std::vector<std::size_t> order;
	if ( nChambers > 0 )
		order.push_back( 0 );
	for ( std::size_t nLink = 0; nLink < nTreeLinks; nLink++ )
		order.push_back( links[ nLink ].second );
	std::vector<int> placeOf( nChambers, -1 );
	for ( std::size_t n = 0; n < order.size(); n++ )
		if ( order[ n ] < nChambers && placeOf[ order[ n ] ] < 0 )
			placeOf[ order[ n ] ] = static_cast<int>( n );
	for ( std::size_t n = 0; n < nChambers; n++ )
		if ( placeOf[ n ] < 0 )
		{
			placeOf[ n ] = static_cast<int>( order.size() );
			order.push_back( n );
		}
	m_Layout.resize( order.size() );
	for ( std::size_t n = 0; n < nChambers; n++ )
	{
		TerrainControlPoint_t &point = m_Layout[ static_cast<std::size_t>( placeOf[ n ] ) ];
		point.m_Position = { nodes[ n ].m_flX, nodes[ n ].m_flY, nodes[ n ].m_flCentre - nodes[ n ].m_flHeight * 0.4 };
		point.m_flWidth = chambers[ n ] ? nodes[ n ].m_flRadius * 2.0 : 0.0;
		point.m_flHeight = nodes[ n ].m_flHeight;
	}
	for ( std::size_t nLink = 0; nLink < nTreeLinks; nLink++ )
		m_Layout[ static_cast<std::size_t>( placeOf[ links[ nLink ].second ] ) ].m_nParent = placeOf[ links[ nLink ].first ];
	// Open ends: a tunnel from past each end of the box's longer side to the nearest chamber.
	const PathFrame_t frame = FrameOf( box );
	if ( params.m_bOpenEnds )
	{
		for ( int nEnd = 0; nEnd < 2; nEnd++ )
		{
			const double flAlong = nEnd == 0 ? -flHalf * 2.0 : frame.m_flLength + flHalf * 2.0;
			const double flInset = fitRadius( flHalf, flTunnel ) + flTunnel * 0.6 + 16.0;
			const double flAcross = frame.m_flSpan > flInset * 2.0 ? std::lerp( flInset, frame.m_flSpan - flInset, random( nEnd, 1, 17 ) ) : frame.m_flSpan * 0.5;
			Node_t entry;
			entry.m_flX = box.m_Mins[ 0 ] + ( frame.m_bAlongX ? flAlong : flAcross );
			entry.m_flY = box.m_Mins[ 1 ] + ( frame.m_bAlongX ? flAcross : flAlong );
			entry.m_flCentre = heightsFor( flTunnel, random( nEnd, 1, 19 ) );
			entry.m_flTunnel = flTunnel;
			entry.m_Local = NodeValues( params, nullptr );
			entry.m_nOut = frame.m_bAlongX ? 0 : 1;
			std::size_t nNearest = 0;
			for ( std::size_t b = 1; b < nChambers; b++ )
				if ( std::hypot( nodes[ b ].m_flX - entry.m_flX, nodes[ b ].m_flY - entry.m_flY ) < std::hypot( nodes[ nNearest ].m_flX - entry.m_flX, nodes[ nNearest ].m_flY - entry.m_flY ) )
					nNearest = b;
			nodes.push_back( entry );
			links.emplace_back( nNearest, nodes.size() - 1 );
		}
	}
	// Entrances (Verd 2026-12-09): from the point straight out through the box's nearest side,
	// as far past it as an open end goes, the floor level with the point's.
	if ( TerrainControlFor( params.m_nKind ) == TerrainControl_t::TERRAIN_CONTROL_NETWORK )
	{
		for ( std::size_t n = 0; n < params.m_ControlPoints.size() && n < nChambers; n++ )
		{
			if ( params.m_ControlPoints[ n ].m_nRole != TerrainRole_t::TERRAIN_ROLE_ENTRANCE )
				continue;
			const Node_t &from = nodes[ n ];
			const std::array<double, 4> apart{ from.m_flX - box.m_Mins[ 0 ], box.m_Maxs[ 0 ] - from.m_flX, from.m_flY - box.m_Mins[ 1 ], box.m_Maxs[ 1 ] - from.m_flY };
			const auto nSide = static_cast<std::size_t>( std::ranges::min_element( apart ) - apart.begin() );
			Node_t entry;
			entry.m_flX = from.m_flX;
			entry.m_flY = from.m_flY;
			const double flPast = flHalf * 2.0;
			switch ( nSide )
			{
				case 0: entry.m_flX = box.m_Mins[ 0 ] - flPast; break;
				case 1: entry.m_flX = box.m_Maxs[ 0 ] + flPast; break;
				case 2: entry.m_flY = box.m_Mins[ 1 ] - flPast; break;
				default: entry.m_flY = box.m_Maxs[ 1 ] + flPast; break;
			}
			entry.m_nOut = nSide < 2 ? 0 : 1;
			entry.m_flTunnel = entry.m_flHeight = from.m_flTunnel;
			entry.m_flCentre = params.m_ControlPoints[ n ].m_Position[ 2 ] + from.m_flTunnel * 0.4;
			entry.m_Local = from.m_Local;
			nodes.push_back( entry );
			links.emplace_back( n, nodes.size() - 1 );
		}
	}
	const auto partHeights = [ & ]( Part_t &part, double flHeightA, double flHeightB ) {
		part.m_flBelowA = flHeightA * 0.4;
		part.m_flAboveA = flHeightA * 0.6;
		part.m_flBelowB = flHeightB * 0.4;
		part.m_flAboveB = flHeightB * 0.6;
		part.m_flCentreA = std::clamp( part.m_flCentreA, range.m_flFloor + part.m_flBelowA, std::max( range.m_flFloor + part.m_flBelowA, range.m_flTop - part.m_flAboveA ) );
		part.m_flCentreB = std::clamp( part.m_flCentreB, range.m_flFloor + part.m_flBelowB, std::max( range.m_flFloor + part.m_flBelowB, range.m_flTop - part.m_flAboveB ) );
	};
	for ( std::size_t n = 0; n < nChambers; n++ )
	{
		if ( !chambers[ n ] )
			continue;
		Part_t chamber;
		chamber.m_flAx = chamber.m_flBx = nodes[ n ].m_flX;
		chamber.m_flAy = chamber.m_flBy = nodes[ n ].m_flY;
		chamber.m_flRadiusA = chamber.m_flRadiusB = nodes[ n ].m_flRadius;
		chamber.m_flCentreA = chamber.m_flCentreB = nodes[ n ].m_flCentre;
		double flChamberTall = nodes[ n ].m_flHeight;
		if ( nodes[ n ].m_flShaft > 0.0 )
		{
			// Its floor where the point's is, its middle raised with its height.
			chamber.m_flCentreA = chamber.m_flCentreB = nodes[ n ].m_flCentre + 0.4 * ( nodes[ n ].m_flShaft - nodes[ n ].m_flHeight );
			flChamberTall = nodes[ n ].m_flShaft;
		}
		partHeights( chamber, flChamberTall, flChamberTall );
		chamber.m_LocalA = chamber.m_LocalB = nodes[ n ].m_Local;
		chamber.m_nHollow = m_nHollows++;
		m_Parts.push_back( chamber );
	}
	// Each tunnel a run of short capsules, bending side to side (less near its ends), its width
	// and height swelling and narrowing.
	for ( std::size_t nLink = 0; nLink < links.size(); nLink++ )
	{
		const Node_t &a = nodes[ links[ nLink ].first ];
		const Node_t &b = nodes[ links[ nLink ].second ];
		const double flLength = std::hypot( b.m_flX - a.m_flX, b.m_flY - a.m_flY );
		if ( flLength < 1.0 )
			continue;
		const double flSideX = -( b.m_flY - a.m_flY ) / flLength;
		const double flSideY = ( b.m_flX - a.m_flX ) / flLength;
		const int nPieces = std::clamp( static_cast<int>( std::ceil( flLength / std::max( flHalf, 32.0 ) ) ), 2, 64 );
		const double flBend = std::min( flLength * 0.18, flFeature * 0.3 ) * flWinding;
		const bool bEntry = links[ nLink ].second >= nChambers;
		// A tunnel is as high as the bends at its ends ask (a chamber's end, or an open end's,
		// asks the tunnels' own height).
		const auto endHeight = [ & ]( std::size_t n ) { return n < nChambers ? ( chambers[ n ] ? nodes[ n ].m_flTunnel : nodes[ n ].m_flHeight ) : nodes[ n ].m_flTunnel; };
		// Toward a squeeze, narrower and lower: to under half over four half widths (128
		// units at least) from it.
		const auto squeeze = [ & ]( std::size_t n, double flFrom ) {
			if ( n >= nChambers || nodes[ n ].m_nRole != TerrainRole_t::TERRAIN_ROLE_SQUEEZE )
				return 1.0;
			return 1.0 - 0.55 * ( 1.0 - SmoothStep( 0.0, std::max( flHalf * 4.0, 128.0 ), flFrom ) );
		};
		const double flHeightA = endHeight( links[ nLink ].first );
		const double flHeightB = endHeight( links[ nLink ].second );
		const auto pointAt = [ & ]( double t, double &flX, double &flY, double &flRadius, double &flCentre, double &flHeight ) {
			const double flSwell = Noise( t * flLength / flFeature * 2.0, static_cast<double>( nLink ) * 3.7 + 1.5, params.m_nSeed * 977u + 41u );
			const double flNarrow = squeeze( links[ nLink ].first, t * flLength ) * squeeze( links[ nLink ].second, ( 1.0 - t ) * flLength );
			flHeight = std::min( std::lerp( flHeightA, flHeightB, t ) * ( 1.0 + 0.15 * flSwell ) * flNarrow, flRoom * 0.85 );
			flRadius = fitRadius( flHalf * ( 0.95 + 0.25 * flSwell ) * flNarrow, flHeight );
			flCentre = std::lerp( a.m_flCentre, b.m_flCentre, SmoothStep( 0.0, 1.0, t ) );
			// Into a shaft, up to its height over the shaft's width and a half (96 units at
			// least), the floor kept: the hollows there blend as tall as the shaft.
			for ( const auto [ nEnd, flFrom ] : { std::pair{ links[ nLink ].first, t * flLength }, std::pair{ links[ nLink ].second, ( 1.0 - t ) * flLength } } )
			{
				if ( nEnd >= nChambers || nodes[ nEnd ].m_flShaft <= 0.0 )
					continue;
				const double flExtra = std::max( nodes[ nEnd ].m_flShaft - flHeight, 0.0 ) * ( 1.0 - SmoothStep( 0.0, std::max( nodes[ nEnd ].m_flRadius * 1.5, 96.0 ), flFrom ) );
				flHeight += flExtra;
				flCentre += 0.4 * flExtra;
			}
			const double flInset = flRadius + flHeight * 0.6 + 16.0;
			const double flWave = Noise( t * flLength / flFeature * 1.5, static_cast<double>( nLink ) * 3.7, params.m_nSeed * 977u + 37u );
			flX = std::lerp( a.m_flX, b.m_flX, t ) + flSideX * flBend * std::sin( std::numbers::pi * t ) * flWave;
			flY = std::lerp( a.m_flY, b.m_flY, t ) + flSideY * flBend * std::sin( std::numbers::pi * t ) * flWave;
			// Bent as the path's curve bends off the straight between its points (the ends
			// stay where they were kept in from the sides).
			if ( const std::size_t nTo = links[ nLink ].second; nLink < nTreeLinks && nTo < curveTo.size() && curveTo[ nTo ].first >= 0 && links[ nLink ].first < curveTo.size() )
			{
				const Spline_t &curve = curves[ static_cast<std::size_t>( curveTo[ nTo ].first ) ];
				const std::size_t nSegment = curveTo[ nTo ].second;
				const Point_t on = EvaluateSpline( curve, nSegment, t );
				const Point_t &from = curve.m_Points[ nSegment ].m_Position;
				const Point_t &to = curve.m_Points[ nSegment + 1 ].m_Position;
				flX += on[ 0 ] - std::lerp( from[ 0 ], to[ 0 ], t );
				flY += on[ 1 ] - std::lerp( from[ 1 ], to[ 1 ], t );
			}
			// Inside the box's sides, but for an entry's run out of its end.
			const auto keep = [ & ]( double &fl, double flMin, double flMax, bool bFree ) {
				if ( bFree )
					return;
				fl = flMax - flMin > flInset * 2.0 ? std::clamp( fl, flMin + flInset, flMax - flInset ) : ( flMin + flMax ) * 0.5;
			};
			const int nOut = bEntry ? nodes[ links[ nLink ].second ].m_nOut : -1;
			keep( flX, box.m_Mins[ 0 ], box.m_Maxs[ 0 ], nOut == 0 );
			keep( flY, box.m_Mins[ 1 ], box.m_Maxs[ 1 ], nOut == 1 );
		};
		const std::size_t nHollow = m_nHollows++;
		double flX0 = 0.0, flY0 = 0.0, flR0 = 0.0, flC0 = 0.0, flH0 = 0.0;
		pointAt( 0.0, flX0, flY0, flR0, flC0, flH0 );
		for ( int nPiece = 1; nPiece <= nPieces; nPiece++ )
		{
			double flX1 = 0.0, flY1 = 0.0, flR1 = 0.0, flC1 = 0.0, flH1 = 0.0;
			pointAt( static_cast<double>( nPiece ) / nPieces, flX1, flY1, flR1, flC1, flH1 );
			Part_t part;
			part.m_flAx = flX0, part.m_flAy = flY0, part.m_flBx = flX1, part.m_flBy = flY1;
			part.m_flRadiusA = flR0, part.m_flRadiusB = flR1;
			part.m_flCentreA = flC0, part.m_flCentreB = flC1;
			partHeights( part, flH0, flH1 );
			part.m_nHollow = nHollow;
			if ( m_bLocal )
			{
				part.m_LocalA = LerpValues( a.m_Local, b.m_Local, static_cast<double>( nPiece - 1 ) / nPieces );
				part.m_LocalB = LerpValues( a.m_Local, b.m_Local, static_cast<double>( nPiece ) / nPieces );
			}
			m_Parts.push_back( part );
			flX0 = flX1, flY0 = flY1, flR0 = flR1, flC0 = flC1, flH0 = flH1;
		}
	}
	// Samples every 16 units or so (no more than 512 a side), a step past the box all round.
	m_flStep = std::max( { 8.0, flWide / 512.0, flDeep / 512.0 } );
	m_flMinX = box.m_Mins[ 0 ] - m_flStep;
	m_flMinY = box.m_Mins[ 1 ] - m_flStep;
	m_nSamplesX = static_cast<int>( std::ceil( flWide / m_flStep ) ) + 3;
	m_nSamplesY = static_cast<int>( std::ceil( flDeep / m_flStep ) ) + 3;
	m_Samples.resize( static_cast<std::size_t>( m_nSamplesX ) * m_nSamplesY );
	// Taken a tile at a time, each tile with only the parts that can count anywhere in it:
	// Exactly leaves out a hollow whose wall is twelve blends past the nearest, so a part whose
	// wall is that far past the least any of the tile's samples can have (the tile's middle's
	// nearest wall plus its half diagonal) is left out of all of them, and the samples come
	// out the same. A cave system's lines on a 4096 by 3072 box, with a point dragged: 70 ms
	// through every part, 48 so (2026-12-09).
	constexpr int TILE = 16;
	const int nTilesX = ( m_nSamplesX + TILE - 1 ) / TILE;
	const int nTilesY = ( m_nSamplesY + TILE - 1 ) / TILE;
	vt::ParallelFor( static_cast<std::size_t>( nTilesX ) * nTilesY, 1, [ &, this ]( std::size_t nBegin, std::size_t nEnd ) {
		std::vector<std::uint32_t> candidates;
		std::vector<double> lowest;
		for ( std::size_t nTile = nBegin; nTile < nEnd; nTile++ )
		{
			const int i0 = static_cast<int>( nTile % nTilesX ) * TILE;
			const int j0 = static_cast<int>( nTile / nTilesX ) * TILE;
			const int i1 = std::min( i0 + TILE, m_nSamplesX ) - 1;
			const int j1 = std::min( j0 + TILE, m_nSamplesY ) - 1;
			const double flX0 = m_flMinX + m_flStep * i0, flX1 = m_flMinX + m_flStep * i1;
			const double flY0 = m_flMinY + m_flStep * j0, flY1 = m_flMinY + m_flStep * j1;
			const double flMidX = ( flX0 + flX1 ) * 0.5, flMidY = ( flY0 + flY1 ) * 0.5;
			const double flHalfDiagonal = std::hypot( flX1 - flX0, flY1 - flY0 ) * 0.5;
			// The least wall any sample here can have is under the middle's least plus the
			// half diagonal; each part's wall is over its box's distance from the tile's.
			double flMost = std::numeric_limits<double>::max();
			lowest.resize( m_Parts.size() );
			for ( std::size_t n = 0; n < m_Parts.size(); n++ )
			{
				const Part_t &part = m_Parts[ n ];
				const double flDx = part.m_flBx - part.m_flAx, flDy = part.m_flBy - part.m_flAy;
				const double flLengthSq = flDx * flDx + flDy * flDy;
				const double t = flLengthSq > 1e-9 ? std::clamp( ( ( flMidX - part.m_flAx ) * flDx + ( flMidY - part.m_flAy ) * flDy ) / flLengthSq, 0.0, 1.0 ) : 0.0;
				const double flMid = std::hypot( flMidX - ( part.m_flAx + flDx * t ), flMidY - ( part.m_flAy + flDy * t ) );
				flMost = std::min( flMost, flMid + flHalfDiagonal - std::min( part.m_flRadiusA, part.m_flRadiusB ) );
				const double flGapX = std::max( { std::min( part.m_flAx, part.m_flBx ) - flX1, flX0 - std::max( part.m_flAx, part.m_flBx ), 0.0 } );
				const double flGapY = std::max( { std::min( part.m_flAy, part.m_flBy ) - flY1, flY0 - std::max( part.m_flAy, part.m_flBy ), 0.0 } );
				lowest[ n ] = std::hypot( flGapX, flGapY ) - std::max( part.m_flRadiusA, part.m_flRadiusB );
			}
			// A little over, so rounding can't leave out a part on the line.
			const double flReach = flMost + 12.0 * m_flBlend + 1.0;
			candidates.clear();
			for ( std::size_t n = 0; n < m_Parts.size(); n++ )
				if ( lowest[ n ] <= flReach )
					candidates.push_back( static_cast<std::uint32_t>( n ) );
			for ( int j = j0; j <= j1; j++ )
				for ( int i = i0; i <= i1; i++ )
					m_Samples[ static_cast<std::size_t>( j ) * m_nSamplesX + i ] = Exactly( m_flMinX + m_flStep * static_cast<double>( i ), m_flMinY + m_flStep * static_cast<double>( j ), candidates );
		}
	} );
}

//-----------------------------------------------------------------------------
// Purpose: Each hollow's distance from (x, y) to its wall (a tunnel's from its nearest piece),
//          blended as a smooth least (log-sum-exp) over the hollows, their sizes and ways out
//          weighted alike. Blending the pieces of one tunnel too would widen it at every joint.
//-----------------------------------------------------------------------------
Junction_t CTunnelNetwork::Exactly( double x, double y, std::span<const std::uint32_t> parts ) const
{
	Junction_t out;
	if ( m_Parts.empty() )
		return out;
	struct Near_t
	{
		double m_flWall = std::numeric_limits<double>::max();
		double m_flRadius = 0.0, m_flCentre = 0.0, m_flBelow = 0.0, m_flAbove = 0.0, m_flOutX = 0.0, m_flOutY = 0.0;
		NodeValues_t m_Local{};
	};
	std::vector<Near_t> near( m_nHollows );
	const std::size_t nParts = parts.empty() ? m_Parts.size() : parts.size();
	for ( std::size_t k = 0; k < nParts; k++ )
	{
		const Part_t &part = m_Parts[ parts.empty() ? k : parts[ k ] ];
		const double flDx = part.m_flBx - part.m_flAx;
		const double flDy = part.m_flBy - part.m_flAy;
		const double flLengthSq = flDx * flDx + flDy * flDy;
		const double t = flLengthSq > 1e-9 ? std::clamp( ( ( x - part.m_flAx ) * flDx + ( y - part.m_flAy ) * flDy ) / flLengthSq, 0.0, 1.0 ) : 0.0;
		const double flOutX = x - ( part.m_flAx + flDx * t );
		const double flOutY = y - ( part.m_flAy + flDy * t );
		const double flDistance = std::hypot( flOutX, flOutY );
		const double flRadius = std::lerp( part.m_flRadiusA, part.m_flRadiusB, t );
		Near_t &n = near[ part.m_nHollow ];
		if ( flDistance - flRadius >= n.m_flWall )
			continue;
		n.m_flWall = flDistance - flRadius;
		n.m_flRadius = flRadius;
		n.m_flCentre = std::lerp( part.m_flCentreA, part.m_flCentreB, t );
		n.m_flBelow = std::lerp( part.m_flBelowA, part.m_flBelowB, t );
		n.m_flAbove = std::lerp( part.m_flAboveA, part.m_flAboveB, t );
		n.m_flOutX = flDistance > 1e-9 ? flOutX / flDistance : 0.0;
		n.m_flOutY = flDistance > 1e-9 ? flOutY / flDistance : 0.0;
		if ( m_bLocal )
			n.m_Local = LerpValues( part.m_LocalA, part.m_LocalB, t );
	}
	double flLeast = std::numeric_limits<double>::max();
	for ( const Near_t &n : near )
		flLeast = std::min( flLeast, n.m_flWall );
	double flSum = 0.0;
	Junction_t sum;
	sum.m_flRadius = 0.0;
	for ( const Near_t &n : near )
	{
		const double flGap = ( n.m_flWall - flLeast ) / m_flBlend;
		if ( flGap > 12.0 )
			continue;
		const double w = std::exp( -flGap );
		flSum += w;
		sum.m_flRadius += w * n.m_flRadius;
		sum.m_flCentre += w * n.m_flCentre;
		sum.m_flBelow += w * n.m_flBelow;
		sum.m_flAbove += w * n.m_flAbove;
		sum.m_flOutX += w * n.m_flOutX;
		sum.m_flOutY += w * n.m_flOutY;
		if ( m_bLocal )
			for ( std::size_t i = 0; i < MAX_NODE_OPTIONS; i++ )
				sum.m_Local[ i ] += w * n.m_Local[ i ];
	}
	out.m_flDistance = flLeast - m_flBlend * std::log( flSum );
	out.m_flRadius = sum.m_flRadius / flSum;
	out.m_flCentre = sum.m_flCentre / flSum;
	out.m_flBelow = sum.m_flBelow / flSum;
	out.m_flAbove = sum.m_flAbove / flSum;
	out.m_flOutX = sum.m_flOutX / flSum;
	out.m_flOutY = sum.m_flOutY / flSum;
	for ( std::size_t i = 0; i < MAX_NODE_OPTIONS; i++ )
		out.m_Local[ i ] = sum.m_Local[ i ] / flSum;
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: The four samples round (x, y) mixed by how near each is.
//-----------------------------------------------------------------------------
Junction_t CTunnelNetwork::At( double x, double y ) const
{
	if ( m_Samples.empty() )
		return {};
	const double u = std::clamp( ( x - m_flMinX ) / m_flStep, 0.0, m_nSamplesX - 1.000001 );
	const double v = std::clamp( ( y - m_flMinY ) / m_flStep, 0.0, m_nSamplesY - 1.000001 );
	const int i = static_cast<int>( u );
	const int j = static_cast<int>( v );
	const double fu = u - i;
	const double fv = v - j;
	const Junction_t &a = m_Samples[ static_cast<std::size_t>( j ) * m_nSamplesX + i ];
	const Junction_t &b = m_Samples[ static_cast<std::size_t>( j ) * m_nSamplesX + i + 1 ];
	const Junction_t &c = m_Samples[ static_cast<std::size_t>( j + 1 ) * m_nSamplesX + i ];
	const Junction_t &d = m_Samples[ static_cast<std::size_t>( j + 1 ) * m_nSamplesX + i + 1 ];
	const auto mix = [ & ]( double Junction_t::*pField ) { return std::lerp( std::lerp( a.*pField, b.*pField, fu ), std::lerp( c.*pField, d.*pField, fu ), fv ); };
	Junction_t out;
	out.m_flDistance = mix( &Junction_t::m_flDistance );
	out.m_flRadius = mix( &Junction_t::m_flRadius );
	out.m_flCentre = mix( &Junction_t::m_flCentre );
	out.m_flBelow = mix( &Junction_t::m_flBelow );
	out.m_flAbove = mix( &Junction_t::m_flAbove );
	out.m_flOutX = mix( &Junction_t::m_flOutX );
	out.m_flOutY = mix( &Junction_t::m_flOutY );
	if ( m_bLocal )
		for ( std::size_t n = 0; n < MAX_NODE_OPTIONS; n++ )
			out.m_Local[ n ] = std::lerp( std::lerp( a.m_Local[ n ], b.m_Local[ n ], fu ), std::lerp( c.m_Local[ n ], d.m_Local[ n ], fu ), fv );
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: The network for these numbers and box, built once while they stay the same: every
//          point of a terrain asks for it.
//-----------------------------------------------------------------------------
const CTunnelNetwork &NetworkFor( const TerrainParams_t &params, const Box_t &box )
{
	struct Key_t
	{
		std::uint32_t m_nSeed = 0;
		double m_flWidth = 0.0, m_flFeature = 0.0, m_flThickness = 0.0;
		bool m_bOpenEnds = false;
		bool m_bCave = false;
		Point_t m_Mins{}, m_Maxs{};
		std::map<std::string, double, std::less<>> m_Options;
		std::vector<TerrainControlPoint_t> m_ControlPoints;
		double m_flControlWinding = 0.0;
		bool operator==( const Key_t & ) const = default;
	};
	const bool bCave = IsCaveKind( params.m_nKind );
	const bool bPoints = TerrainControlFor( params.m_nKind ) == TerrainControl_t::TERRAIN_CONTROL_NETWORK;
	const Key_t key{ params.m_nSeed, params.m_flWidth, params.m_flFeatureSize, params.m_flThickness, params.m_bOpenEnds, bCave, box.m_Mins, box.m_Maxs, params.m_Options, bPoints ? params.m_ControlPoints : std::vector<TerrainControlPoint_t>{}, bPoints ? params.m_flControlWinding : 0.0 };
	// Each thread keeps the last it used, so asking costs no lock; one is built for them all.
	thread_local Key_t threadKey;
	thread_local std::shared_ptr<const CTunnelNetwork> pThreadNetwork;
	if ( pThreadNetwork && threadKey == key )
		return *pThreadNetwork;
	static std::mutex mutex;
	static Key_t sharedKey;
	static std::shared_ptr<const CTunnelNetwork> pShared;
	{
		const std::lock_guard lock( mutex );
		if ( !pShared || !( sharedKey == key ) )
		{
			pShared = std::make_shared<const CTunnelNetwork>( params, box );
			sharedKey = key;
		}
		pThreadNetwork = pShared;
	}
	threadKey = key;
	return *pThreadNetwork;
}

//-----------------------------------------------------------------------------
// Purpose: The landforms after the first few, as heights 0 (the top of the brushes) to 1 (the
//          box's top). Those along the box measure from its longer side's winding path (as a
//          ravine does), those round its middle from the middle (an ellipse to the box's sides,
//          ragged), and the coasts have the sea along the side across from the path's start
//          at a quarter of the height.
//-----------------------------------------------------------------------------
double Landform( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double u = ( x - box.m_Mins[ 0 ] ) / flFeature;
	const double v = ( y - box.m_Mins[ 1 ] ) / flFeature;
	const std::uint32_t nSeed = params.m_nSeed * 977u;
	const PathFrame_t frame = FrameOf( box );
	// Along and across the box, or the course where control points lay one.
	const PathPlace_t place = PathPlace( params, box, x, y );
	const double flAlong = place.m_flAlong;
	const double flAcross = place.m_flAcross;
	const double flLength = std::max( frame.m_flLength, 1.0 );
	const double flSpan = std::max( frame.m_flSpan, 1.0 );
	const double flA = flAlong / flLength; // 0 to 1 along
	const double flC = flAcross / flSpan;  // 0 to 1 across
	const double flHalf = std::max( params.m_flWidth * 0.5, 1.0 );
	const auto fractal = [ & ]( double flScale, std::uint32_t nSalt ) { return Fractal( params, u * flScale, v * flScale, nSalt ); };
	const auto path = [ & ] { return place.m_flDistance; };
	const auto option = [ & ]( const char *pszKey, double flFallback ) { return TerrainOption( params, pszKey, flFallback ); };
	// From the box's middle, 1 at its sides, the outline wavering by flJitter.
	const auto radial = [ & ]( double flJitter, std::uint32_t nSalt ) {
		const double flHalfX = std::max( ( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] ) * 0.5, 1.0 );
		const double flHalfY = std::max( ( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) * 0.5, 1.0 );
		const double flDx = ( x - box.m_Mins[ 0 ] - flHalfX ) / flHalfX;
		const double flDy = ( y - box.m_Mins[ 1 ] - flHalfY ) / flHalfY;
		const double r = std::hypot( flDx, flDy );
		if ( r < 1e-9 )
			return 0.0;
		return r * ( 1.0 + flJitter * Noise( flDx / r * 1.5 + 7.0, flDy / r * 1.5 + 3.0, nSeed + nSalt ) );
	};
	// A coast's height t into the land (less than nothing out to sea), in widths of the box: a
	// shelving sea floor, a beach at the water, land rising behind.
	const double flSea = option( "water", 0.25 );
	const double flBeach = option( "beach", 0.06 );
	const auto coast = [ & ]( double t, std::uint32_t nSalt ) {
		if ( t < 0.0 )
			return std::max( 0.03, flSea + t * 1.0 ) + 0.02 * fractal( 2.0, nSalt ) * SmoothStep( 0.0, 0.05, -t );
		return flSea + t * 0.35 + 0.35 * SmoothStep( flBeach, std::max( 0.5, flBeach + 0.1 ), t ) * ( 0.75 + 0.25 * fractal( 1.0, nSalt + 1 ) );
	};
	const auto square = []( double fl ) { return fl * fl; };
	switch ( params.m_nKind )
	{
		// Mountainous
		case TerrainKind_t::TERRAIN_KIND_MOUNTAIN_RANGE:
		{
			const double flCrest = std::exp( -square( path() / ( flSpan * option( "spread", 0.28 ) ) ) );
			return 0.08 + 0.05 * fractal( 1.0, 31 ) + 0.87 * flCrest * ( 0.35 + 0.65 * std::pow( Ridged( params, u, v ), option( "sharpness", 1.3 ) ) );
		}
		case TerrainKind_t::TERRAIN_KIND_RIDGE:
		{
			const double t = std::clamp( path() / std::max( params.m_flWidth, 32.0 ), 0.0, 1.0 );
			const double flAlongCrest = 0.85 + 0.15 * Noise( flAlong / flFeature, 0.5, nSeed + 33 );
			return 0.08 + option( "height", 0.82 ) * std::pow( 1.0 - t, option( "sharpness", 1.6 ) ) * flAlongCrest + 0.04 * fractal( 2.0, 32 );
		}
		case TerrainKind_t::TERRAIN_KIND_SADDLE:
		{
			const double flCrest = std::exp( -square( ( flAcross - flSpan * 0.5 ) / ( flSpan * 0.3 ) ) );
			const double flApart = option( "spacing", 0.56 ) * 0.5;
			const double flPeaks = std::max( std::exp( -square( ( flA - 0.5 + flApart ) / 0.17 ) ), std::exp( -square( ( flA - 0.5 - flApart ) / 0.17 ) ) );
			return 0.06 + 0.88 * flCrest * ( 1.0 - option( "pass", 0.55 ) * ( 1.0 - flPeaks ) ) + 0.05 * fractal( 1.5, 34 );
		}
		case TerrainKind_t::TERRAIN_KIND_VALLEY:
		{
			const double t = std::clamp( ( path() - flHalf ) / std::max( flSpan * 0.5 - flHalf, 32.0 ), 0.0, 1.0 );
			return std::lerp( 0.08 + 0.03 * fractal( 2.0, 35 ), option( "height", 0.85 ) - 0.1 + 0.2 * Ridged( params, u, v ), std::pow( SmoothStep( 0.0, 1.0, t ), option( "steepness", 0.8 ) ) );
		}
		case TerrainKind_t::TERRAIN_KIND_PLATEAU:
		case TerrainKind_t::TERRAIN_KIND_BUTTE:
		{
			// A cliff over a few hundredths of the box's half width, a talus apron at its foot.
			const bool bButte = params.m_nKind == TerrainKind_t::TERRAIN_KIND_BUTTE;
			const double r = radial( bButte ? 0.2 : 0.18, 36 );
			const double flEdge = option( "size", bButte ? 0.27 : 0.74 );
			const double flCliff = option( "cliff", bButte ? 0.07 : 0.12 ) * ( bButte ? 1.0 : flEdge / 0.74 );
			const double flTop = option( "height", bButte ? 0.88 : 0.82 ) + 0.04 * fractal( 1.0, 37 );
			const double flLow = 0.12 + 0.06 * fractal( 1.0, 38 );
			const double flTalus = option( "talus", 0.08 ) * SmoothStep( flEdge - flCliff * 1.5, flEdge, r ) * std::exp( -std::max( 0.0, r - flEdge ) * ( bButte ? 5.0 : 8.0 ) );
			return std::lerp( flTop, flLow, SmoothStep( flEdge - flCliff, flEdge, r ) ) + flTalus;
		}
		// Continental plain
		case TerrainKind_t::TERRAIN_KIND_PLAIN:
			return 0.25 + option( "swell", 0.1 ) * fractal( 0.5, 39 ) + 0.025 * fractal( 3.0, 40 );
		case TerrainKind_t::TERRAIN_KIND_STEPPE:
			return 0.22 + option( "swell", 0.08 ) * fractal( 0.7, 41 ) + option( "hummocks", 0.04 ) * Ridged( params, u * 4.0, v * 4.0 ) + 0.015 * fractal( 10.0, 42 );
		case TerrainKind_t::TERRAIN_KIND_TUNDRA:
		{
			const double flPolygon = std::max( option( "polygon", 170.0 ), 1.0 );
			const auto [ flFirst, flSecond ] = Cells( ( x - box.m_Mins[ 0 ] ) / flPolygon, ( y - box.m_Mins[ 1 ] ) / flPolygon, nSeed + 43 );
			const double flRim = 1.0 - SmoothStep( 0.0, 0.12, flSecond - flFirst );
			const double flPondsFrom = 0.55 - option( "ponds", 0.3 );
			const double flPonds = SmoothStep( flPondsFrom, flPondsFrom + 0.2, fractal( 0.8, 44 ) );
			return 0.18 + 0.06 * fractal( 0.5, 45 ) + option( "rims", 0.05 ) * flRim - 0.08 * flPonds;
		}
		case TerrainKind_t::TERRAIN_KIND_ICE_SHEET:
		{
			const double r = radial( 0.1, 46 );
			const double flSize = option( "size", 0.9 );
			return 0.1 + option( "height", 0.8 ) * std::sqrt( std::max( 0.0, 1.0 - r * r / ( flSize * flSize ) ) ) + 0.015 * fractal( 0.4, 47 );
		}
		// Fluvial
		case TerrainKind_t::TERRAIN_KIND_RIVER:
		{
			const double d = path();
			const double flBanks = option( "banks", 1.4 );
			const double flLand = 0.08 + option( "depth", 0.22 ) + 0.18 * fractal( 1.0, 48 ) * SmoothStep( flHalf * ( flBanks + 0.1 ), flHalf * ( flBanks + 3.6 ), d );
			return std::lerp( 0.08 + 0.02 * fractal( 3.0, 49 ), flLand, SmoothStep( flHalf * 0.3, flHalf * std::max( flBanks, 0.4 ), d ) );
		}
		case TerrainKind_t::TERRAIN_KIND_MEANDER:
		{
			// Loops swinging across a floodplain between bluffs, and one loop cut off as an oxbow.
			const double flSwing = std::max( flSpan * 0.5 - flHalf * 3.0, 0.0 ) * option( "swing", 0.6 );
			const double flWave = std::max( option( "loop", 1200.0 ), params.m_flWidth * 4.0 );
			const double flPhase = 2.0 * std::numbers::pi * flAlong / flWave + 0.8 * Noise( flAlong / flWave * 0.5, 0.5, nSeed + 50 );
			const double flSlope = flSwing * 2.0 * std::numbers::pi / flWave * std::cos( flPhase );
			const double flRiver = std::abs( flAcross - flSpan * 0.5 - flSwing * std::sin( flPhase ) ) / std::sqrt( 1.0 + flSlope * flSlope );
			// The oxbow: a crescent of an old loop out at the floodplain's edge, beyond the river's
			// swing, its open side toward the river.
			const double flLoopR = std::min( flWave * 0.2, flSpan * 0.18 );
			const double flLoopX = flLength * 0.5;
			const double flLoopY = flSpan * 0.5 - flSwing - flLoopR * 0.3;
			const double flToLoop = std::hypot( flAlong - flLoopX, flAcross - flLoopY );
			const double flAway = flToLoop > 1e-6 ? ( flLoopY - flAcross ) / flToLoop : 0.0;
			const double flOld = std::abs( flToLoop - flLoopR );
			const double flCrescent = option( "oxbow", 1.0 ) > 0.5 ? SmoothStep( -0.3, 0.2, flAway ) : 0.0;
			const double flChannel = std::max( 1.0 - SmoothStep( flHalf * 0.3, flHalf, flRiver ), 0.8 * flCrescent * ( 1.0 - SmoothStep( flHalf * 0.25, flHalf * 0.8, flOld ) ) );
			const double flBluff = SmoothStep( flSwing + flHalf * 2.0, flSwing + flHalf * 4.0, std::abs( flAcross - flSpan * 0.5 ) );
			return 0.2 + 0.02 * fractal( 2.0, 51 ) - 0.12 * flChannel + 0.25 * flBluff;
		}
		case TerrainKind_t::TERRAIN_KIND_ALLUVIAL_FAN:
		{
			// The fan's apex at the middle of the box's near end, under a mountain front a gorge
			// cuts through; faint channels run out from it.
			const double flRho = std::hypot( flAlong, flAcross - flSpan * 0.5 ) / flLength;
			const double flFan = 0.15 + option( "slope", 0.55 ) * ( 1.0 - std::pow( std::min( flRho, 1.2 ), 0.7 ) );
			const double flAngle = std::atan2( flAcross - flSpan * 0.5, std::max( flAlong, 1e-6 ) );
			const double flChannels = option( "channels", 0.025 ) * Noise( flAngle * 8.0, flRho * 3.0, nSeed + 52 );
			const double flFront = SmoothStep( 0.12, 0.0, flA );
			const double flGorge = std::exp( -square( ( flAcross - flSpan * 0.5 ) / flHalf ) );
			return flFan + flChannels + flFront * ( 0.95 - flFan ) * ( 1.0 - 0.85 * flGorge );
		}
		case TerrainKind_t::TERRAIN_KIND_WATERFALL:
		{
			const double d = path();
			const double flStep = flA - option( "at", 0.5 ) + 0.5 + 0.04 * Noise( flAcross / flFeature * 2.0, 1.5, nSeed + 53 );
			const double flUpper = SmoothStep( 0.52, 0.48, flStep );
			const double flCut = 1.0 - SmoothStep( flHalf * 0.4, flHalf * 1.3, d );
			const double flPool = std::exp( -square( ( flStep - 0.535 ) / 0.03 ) ) * flCut * ( 1.0 - flUpper );
			const double flLow = std::max( 0.22, 0.12 + option( "pool", 0.08 ) );
			return std::lerp( flLow, flLow + option( "drop", 0.46 ), flUpper ) - 0.1 * flCut - option( "pool", 0.08 ) * flPool + 0.04 * fractal( 1.0, 54 ) * SmoothStep( flHalf, flHalf * 3.0, d );
		}
		case TerrainKind_t::TERRAIN_KIND_LAKE:
		{
			const double r = radial( 0.2, 55 );
			const double flSize = option( "size", 0.8 );
			return std::lerp( 0.42 - option( "depth", 0.37 ) + 0.02 * fractal( 2.0, 56 ), 0.42, SmoothStep( flSize * 0.125, flSize, r ) ) + 0.15 * fractal( 1.0, 57 ) * SmoothStep( flSize * 0.875, flSize * 1.25, r );
		}
		// Glacial
		case TerrainKind_t::TERRAIN_KIND_CIRQUE:
		{
			// The hollow under its headwall toward the box's near end, its outlet a valley down
			// the box with a lip across it.
			const double flRadius = std::max( std::min( flSpan * option( "size", 0.42 ), flLength * 0.35 / 0.42 * option( "size", 0.42 ) ), 1.0 );
			const double flDa = ( flAlong - flLength * 0.42 ) / flRadius;
			const double flDc = ( flAcross - flSpan * 0.5 ) / flRadius;
			const double flRho = std::hypot( std::min( flDa, 0.0 ), flDc * ( 1.0 + 0.3 * std::clamp( flDa, 0.0, 1.0 ) ) );
			const double flFloor = 0.15 + 0.04 * fractal( 2.0, 58 ) - option( "tarn", 0.06 ) * std::exp( -square( std::hypot( flDa, flDc ) / 0.35 ) ) + 0.04 * std::exp( -square( ( flDa - 0.7 ) / 0.15 ) ) - 0.04 * std::clamp( flDa, 0.0, 2.0 );
			return std::lerp( flFloor, option( "headwall", 0.91 ) - 0.06 + 0.12 * Ridged( params, u, v ), SmoothStep( 0.8, 1.05, flRho ) );
		}
		case TerrainKind_t::TERRAIN_KIND_ARETE:
		{
			const double t = std::max( 0.0, 1.0 - path() / ( flSpan * 0.5 ) );
			return 0.12 + ( option( "height", 0.95 ) - 0.12 ) * std::pow( t, option( "sharpness", 2.2 ) ) * ( 0.82 + 0.18 * Ridged( params, flAlong / flFeature * 1.5, 0.5 ) ) + 0.03 * fractal( 2.0, 59 );
		}
		case TerrainKind_t::TERRAIN_KIND_ESKER:
		{
			const double flProfile = 1.0 - SmoothStep( flHalf * 0.25, flHalf, path() );
			const double flKettles = SmoothStep( 0.4, 0.6, fractal( 2.0, 61 ) );
			return 0.12 + 0.04 * fractal( 1.0, 60 ) + option( "height", 0.28 ) * flProfile * ( 0.8 + 0.2 * Noise( flAlong / flFeature * 2.0, 4.5, nSeed + 62 ) ) - option( "kettles", 0.05 ) * flKettles;
		}
		case TerrainKind_t::TERRAIN_KIND_FJORD:
		{
			const double t = std::clamp( ( path() - flHalf * 0.7 ) / ( flHalf * 0.6 ), 0.0, 1.0 );
			return std::lerp( 0.03 + 0.02 * fractal( 2.0, 63 ), option( "height", 0.85 ) + 0.1 * fractal( 1.0, 64 ), std::pow( SmoothStep( 0.0, 1.0, t ), option( "steepness", 0.45 ) ) );
		}
		case TerrainKind_t::TERRAIN_KIND_GLACIER:
		{
			// Smooth ice crowned across its middle and falling along the box, crevassed across
			// its flow; rock walls rising either side.
			const double d = path();
			const double flFall = option( "fall", 0.28 );
			const double flIce = 0.44 + flFall * 0.5 - flFall * flA + 0.05 * std::cos( std::min( d / flHalf, 1.0 ) * std::numbers::pi * 0.5 ) + option( "crevasses", 0.012 ) * Ridged( params, flAlong / ( params.m_flWidth * 0.4 + 1.0 ), flAcross / ( params.m_flWidth * 1.5 + 1.0 ) );
			return flIce + ( 0.86 - flIce ) * std::pow( SmoothStep( flHalf * 0.9, flHalf * 2.5, d ), 0.6 ) + 0.08 * Ridged( params, u, v ) * SmoothStep( flHalf, flHalf * 2.0, d );
		}
		case TerrainKind_t::TERRAIN_KIND_ICE_FIELD:
			return std::max( option( "ice", 0.42 ) + 0.07 * fractal( 0.4, 65 ), 0.95 * std::pow( Ridged( params, u * 1.3, v * 1.3 ), option( "peaks", 3.5 ) ) );
		// Oceanic and coastal
		case TerrainKind_t::TERRAIN_KIND_COAST:
			return coast( flC - ( option( "shore", 0.42 ) + 0.12 * Noise( flAlong / flFeature, 2.5, nSeed + 66 ) ), 67 );
		case TerrainKind_t::TERRAIN_KIND_BAY:
		{
			const double flCove = std::exp( -square( ( flA - 0.5 ) / option( "cove", 0.18 ) ) );
			const double t = flC - ( 0.3 + option( "depth", 0.35 ) * flCove + 0.05 * Noise( flAlong / flFeature, 3.5, nSeed + 69 ) );
			// Cliffs on the headlands, a beach round the cove.
			return coast( t, 70 ) + 0.08 * ( 1.0 - flCove ) * SmoothStep( 0.0, 0.04, t );
		}
		case TerrainKind_t::TERRAIN_KIND_PENINSULA:
		{
			// Narrowing out to a rounded tip four fifths of the way along.
			const double flLand = option( "landWidth", 0.28 );
			const double flHalfWidth = ( flLand * ( 1.0 - 0.43 * flA ) + 0.07 * Noise( flAlong / flFeature * 1.5, 5.5, nSeed + 72 ) ) * flSpan;
			const double flTipAt = flLength * option( "length", 0.8 ) - flHalfWidth;
			const double flOut = std::hypot( std::max( 0.0, flAlong - flTipAt ), flAcross - flSpan * 0.5 );
			const double flMainland = ( flLength * 0.12 - flAlong ) / flSpan;
			return coast( std::max( ( flHalfWidth - flOut ) / flSpan, flMainland ), 73 );
		}
		case TerrainKind_t::TERRAIN_KIND_ISLAND:
			return coast( ( option( "size", 0.62 ) - radial( 0.2, 74 ) ) * 0.5, 75 );
		case TerrainKind_t::TERRAIN_KIND_ISTHMUS:
		{
			const double flNeck = option( "neck", 0.08 ) + 0.42 * square( 2.0 * std::abs( flA - 0.5 ) ) + 0.03 * Noise( flAlong / flFeature * 2.0, 6.5, nSeed + 76 );
			return coast( flNeck - std::abs( flC - 0.5 - 0.06 * Noise( flAlong / flFeature, 7.5, nSeed + 77 ) ), 78 );
		}
		case TerrainKind_t::TERRAIN_KIND_ATOLL:
		{
			const double r = radial( 0.12, 79 );
			const double flSize = option( "size", 0.62 );
			const double flLagoon = flSea - 0.09;
			const double flBase = r < flSize ? flLagoon + 0.02 * fractal( 2.0, 80 ) * SmoothStep( flSize, flSize - 0.12, r ) : std::lerp( flLagoon, 0.02, SmoothStep( flSize, flSize + 0.33, r ) );
			const double flRing = std::exp( -square( ( r - flSize ) / 0.07 ) );
			const double flIsletsFrom = 0.5 - option( "islets", 0.4 );
			const double flIslets = SmoothStep( flIsletsFrom, flIsletsFrom + 0.25, fractal( 2.0, 81 ) );
			return flBase + flRing * ( flSea + 0.015 + 0.05 * flIslets - flBase );
		}
		// Volcanic
		case TerrainKind_t::TERRAIN_KIND_VOLCANO:
		{
			const double r = radial( 0.08, 82 );
			const double flCone = std::pow( std::max( 0.0, 1.0 - r / 0.95 ), option( "concavity", 1.6 ) );
			const double flCrater = option( "crater", 0.14 );
			// Gullies down the flanks: noise round the cone, stretched along its slope.
			const double flAngle = std::atan2( y - ( box.m_Mins[ 1 ] + box.m_Maxs[ 1 ] ) * 0.5, x - ( box.m_Mins[ 0 ] + box.m_Maxs[ 0 ] ) * 0.5 );
			const double flGullies = Noise( std::cos( flAngle ) * 6.0, std::sin( flAngle ) * 6.0 + r * 2.0, nSeed + 83 );
			return 0.06 + 0.9 * flCone - option( "craterDepth", 0.3 ) * SmoothStep( flCrater, flCrater * 0.43, r ) + 0.03 * flGullies * flCone;
		}
		case TerrainKind_t::TERRAIN_KIND_CALDERA:
		{
			const double r = radial( 0.12, 84 );
			const double flRim = 0.7 + 0.08 * fractal( 1.5, 85 );
			const double flSize = option( "size", 0.55 );
			const double flFloor = option( "floor", 0.22 ) + 0.03 * fractal( 2.0, 86 ) + option( "dome", 0.1 ) * std::exp( -square( r / ( flSize * 0.27 ) ) );
			return std::lerp( std::lerp( flRim, 0.25, SmoothStep( flSize, std::max( 1.0, flSize + 0.1 ), r ) ), flFloor, SmoothStep( flSize, flSize - 0.08, r ) );
		}
		case TerrainKind_t::TERRAIN_KIND_LAVA_DOME:
		{
			const double flSize = option( "size", 0.6 );
			const double flDome = SmoothStep( flSize, flSize * 0.53, radial( 0.15, 87 ) );
			return 0.1 + option( "height", 0.72 ) * flDome + 0.06 * Ridged( params, u * 3.0, v * 3.0 ) * flDome + 0.05 * fractal( 1.0, 88 );
		}
		case TerrainKind_t::TERRAIN_KIND_LAVA_FIELD:
		{
			const double flFrom = ( 0.5 - option( "coverage", 0.5 ) ) * 1.2;
			const double flLobe = SmoothStep( flFrom - 0.04, flFrom + 0.04, fractal( 0.6, 89 ) );
			const double flOver = SmoothStep( flFrom - 0.04, flFrom + 0.04, fractal( 1.1, 90 ) );
			const double flThick = option( "thickness", 0.1 );
			return 0.18 + flThick * flLobe + flThick * 0.7 * flOver * flLobe + 0.03 * Ridged( params, u * 5.0, v * 5.0 ) + 0.02 * fractal( 2.0, 91 );
		}
		case TerrainKind_t::TERRAIN_KIND_VOLCANIC_PLUG:
		{
			const double r = radial( 0.2, 92 );
			const double flSize = option( "size", 0.17 );
			return 0.08 + 0.05 * fractal( 1.0, 93 ) + option( "talus", 0.14 ) * SmoothStep( flSize * 3.0, flSize * 0.9, r ) + option( "height", 0.75 ) * SmoothStep( flSize, flSize * 0.65, r ) * ( 0.9 + 0.1 * Ridged( params, u * 4.0, v * 4.0 ) );
		}
		// Aeolian
		case TerrainKind_t::TERRAIN_KIND_SANDHILL:
			return 0.12 + option( "height", 0.55 ) * square( 0.5 + 0.5 * Noise( u * 1.3, v * 1.3, nSeed + 94 ) ) + 0.12 * square( 0.5 + 0.5 * Noise( u * 3.0, v * 3.0, nSeed + 95 ) ) + 0.01 * fractal( 8.0, 96 );
		case TerrainKind_t::TERRAIN_KIND_DRY_LAKE:
		{
			const double r = radial( 0.2, 97 );
			const double flSize = option( "size", 0.55 );
			const double flShore = SmoothStep( flSize, flSize + 0.2, r );
			const auto [ flFirst, flSecond ] = Cells( u * 12.0, v * 12.0, nSeed + 98 );
			const double flCracks = 1.0 - SmoothStep( 0.0, 0.05, flSecond - flFirst );
			return 0.1 - option( "cracks", 0.01 ) * flCracks * ( 1.0 - flShore ) + 0.25 * SmoothStep( flSize, flSize + 0.5, r ) + 0.06 * fractal( 1.0, 99 ) * flShore;
		}
		case TerrainKind_t::TERRAIN_KIND_DESERT:
		{
			const double flFrom = 0.72 - option( "outcrops", 0.45 );
			const double flOutcrops = SmoothStep( flFrom, flFrom + 0.08, fractal( 1.2, 102 ) );
			return 0.15 + 0.05 * fractal( 0.7, 100 ) + flOutcrops * ( option( "outcropHeight", 0.35 ) + 0.15 * fractal( 2.0, 101 ) );
		}
		default:
			return 0.0;
	}
}

//-----------------------------------------------------------------------------
// Purpose: The landform's own height, 0 (the top of the brushes) to 1 (the box's top), before
//          the course's heights and the box's sides have their say.
//-----------------------------------------------------------------------------
double Shape( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	if ( params.m_pHeightmap )
		return params.m_pHeightmap->At( ( x - box.m_Mins[ 0 ] ) / std::max( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ], 1.0 ), ( y - box.m_Mins[ 1 ] ) / std::max( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ], 1.0 ) );
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double u = ( x - box.m_Mins[ 0 ] ) / flFeature;
	const double v = ( y - box.m_Mins[ 1 ] ) / flFeature;
	double h = 0.0;
	switch ( params.m_nKind )
	{
		case TerrainKind_t::TERRAIN_KIND_HILLS:
			h = TerrainOption( params, "height", 1.0 ) * std::pow( std::clamp( 0.5 + 0.5 * Fractal( params, u, v, 1 ), 0.0, 1.0 ), TerrainOption( params, "flatness", 1.0 ) );
			break;
		case TerrainKind_t::TERRAIN_KIND_MOUNTAINS:
			h = TerrainOption( params, "height", 1.0 ) * std::pow( Ridged( params, u, v ), TerrainOption( params, "sharpness", 1.5 ) );
			break;
		case TerrainKind_t::TERRAIN_KIND_RAVINE:
		{
			const double flGround = 0.06 + TerrainOption( params, "depth", 0.72 ) + 0.18 * Fractal( params, u, v, 2 );
			const double flBed = 0.06 + 0.04 * Fractal( params, u * 3.0, v * 3.0, 3 );
			const double flHalf = std::max( params.m_flWidth * 0.5, 1.0 );
			// Steep walls a little rough, a flat bed along the bottom.
			const double flRough = 0.15 * Fractal( params, u * 4.0, v * 4.0, 4 );
			const double flBedWidth = std::min( TerrainOption( params, "bed", 0.3 ), 0.95 );
			const double t = std::clamp( ( PathDistance( params, box, x, y ) / flHalf - flBedWidth ) / ( 1.0 - flBedWidth ) + flRough, 0.0, 1.0 );
			h = std::lerp( flBed, flGround, std::pow( SmoothStep( 0.0, 1.0, t ), 0.7 ) );
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_MESAS:
		{
			const int nLevels = std::max( params.m_nTerraces, 1 );
			const double flLevel = std::clamp( 0.5 + 0.5 * Fractal( params, u, v, 6 ), 0.0, 0.999 ) * nLevels;
			const double flFloor = std::floor( flLevel );
			h = ( flFloor + SmoothStep( 0.95 - TerrainOption( params, "step", 0.25 ), 0.95, flLevel - flFloor ) ) / nLevels;
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_CANYONS:
		{
			// As a ravine's walls, across the nearest of the gorges (or the basins they open into).
			const CTunnelNetwork &network = NetworkFor( params, box );
			const Junction_t near = network.At( x, y );
			std::optional<CLocalOptions> local;
			if ( network.HasLocal() )
				local.emplace( params.m_nKind, near.m_Local );
			const double flGround = 0.06 + TerrainOption( params, "depth", 0.74 ) + 0.16 * Fractal( params, u, v, 2 );
			double flBed = 0.06 + 0.04 * Fractal( params, u * 3.0, v * 3.0, 3 );
			// Control points' heights are the gorges' beds (the seed's sit at 0.06).
			if ( !params.m_ControlPoints.empty() )
			{
				const Range_t range = RangeOf( params, box );
				flBed += ( near.m_flCentre - near.m_flBelow - range.m_flFloor ) / std::max( range.m_flTop - range.m_flFloor, 1.0 ) - 0.06;
			}
			const double flRough = 0.15 * Fractal( params, u * 4.0, v * 4.0, 4 );
			const double flAcross = std::max( near.m_flDistance + near.m_flRadius, 0.0 ) / std::max( near.m_flRadius, 1.0 );
			const double t = std::clamp( ( flAcross - 0.3 ) / 0.7 + flRough, 0.0, 1.0 );
			h = std::lerp( flBed, flGround, std::pow( SmoothStep( 0.0, 1.0, t ), 0.7 ) );
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_DUNES:
		{
			// Ridges across a wind from the seed: up a long windward slope, then down a short
			// steep lee face. The crests wander and rise and fall along their length.
			const double flWind = static_cast<double>( HashPoint( 3, 5, params.m_nSeed * 977u + 13u ) % 6283u ) / 1000.0;
			const double flDownwind = u * std::cos( flWind ) + v * std::sin( flWind );
			const double flAcross = -u * std::sin( flWind ) + v * std::cos( flWind );
			const double flPhase = flDownwind * TerrainOption( params, "spacing", 2.0 ) + 0.45 * Fractal( params, u * 0.7, v * 0.7, 21 );
			const double f = flPhase - std::floor( flPhase );
			const double flWindward = TerrainOption( params, "windward", 0.78 );
			const double flProfile = f < flWindward ? SmoothStep( 0.0, flWindward, f ) : 1.0 - SmoothStep( flWindward, 1.0, f );
			const double flCrest = 0.65 + 0.35 * Noise( flAcross * 1.5, flDownwind * 0.4, params.m_nSeed * 977u + 17u );
			h = 0.12 + TerrainOption( params, "height", 0.6 ) * flProfile * flCrest + 0.08 * ( 0.5 + 0.5 * Fractal( params, u * 3.0, v * 3.0, 22 ) );
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_CRATER:
		{
			// A bowl a little off the middle, its rim higher than the ground round it and ragged.
			const double flHalfX = ( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] ) * 0.5;
			const double flHalfY = ( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) * 0.5;
			const double flCx = box.m_Mins[ 0 ] + flHalfX * ( 1.0 + 0.15 * Noise( 0.5, 1.5, params.m_nSeed * 977u + 23u ) );
			const double flCy = box.m_Mins[ 1 ] + flHalfY * ( 1.0 + 0.15 * Noise( 2.5, 0.5, params.m_nSeed * 977u + 29u ) );
			const double flAngle = std::atan2( y - flCy, x - flCx );
			const double flRadius = std::min( flHalfX, flHalfY ) * TerrainOption( params, "size", 0.62 ) * ( 1.0 + 0.12 * Noise( std::cos( flAngle ) * 2.0 + 7.0, std::sin( flAngle ) * 2.0, params.m_nSeed * 977u + 31u ) );
			const double r = std::hypot( x - flCx, y - flCy ) / std::max( flRadius, 1.0 );
			const double flOutside = 0.3 + 0.1 * Fractal( params, u, v, 24 );
			const double flRim = TerrainOption( params, "rim", 0.8 ) + 0.12 * Fractal( params, u * 2.0, v * 2.0, 25 );
			const double flBottom = TerrainOption( params, "floor", 0.08 ) + 0.05 * Fractal( params, u * 2.0, v * 2.0, 26 );
			if ( r < 1.0 )
				h = std::lerp( flBottom, flRim, std::pow( r, 2.5 ) );
			else
				h = std::lerp( flOutside, flRim, std::exp( -( r - 1.0 ) * 4.0 ) );
			h += 0.05 * Fractal( params, u * 4.0, v * 4.0, 27 );
			break;
		}
		case TerrainKind_t::TERRAIN_KIND_CAVE:
		case TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM:
			return 0.0; // a cave has a shape of its own (CavePoint, CaveSystemPoint)
		default:
			h = Landform( params, box, x, y );
			break;
	}
	return h;
}

//-----------------------------------------------------------------------------
// Purpose: The ground's height, 0 (the top of the brushes) to 1 (the box's top). Along a
//          course laid by control points, the ground is lifted (or lowered) so the course's
//          middle stands at the points' heights, fully within its width and a half, fading
//          out over half a feature or four widths more, whichever is further.
//-----------------------------------------------------------------------------
double Ground( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	if ( IsCaveKind( params.m_nKind ) )
		return 0.0;
	const CCourse *pCourse = CourseFor( params, box );
	// The points' own settings round here, while the landform is read.
	std::optional<CLocalOptions> local;
	if ( pCourse && pCourse->HasLocal() )
		local.emplace( params.m_nKind, pCourse->At( x, y ).m_Local );
	double h = Shape( params, box, x, y );
	if ( pCourse )
	{
		const CCourse::Near_t near = pCourse->At( x, y );
		const Range_t range = RangeOf( params, box );
		const double flRoom = std::max( range.m_flTop - range.m_flFloor, 1.0 );
		const double flWant = ( near.m_flZ - range.m_flFloor ) / flRoom;
		const double flHere = near.m_flShape;
		const double flNear = near.m_flWidth * 0.75;
		const double flFade = std::max( std::max( params.m_flFeatureSize, 1.0 ) * 0.5, near.m_flWidth * 2.0 );
		h += ( flWant - flHere ) * ( 1.0 - SmoothStep( flNear, flNear + flFade, std::abs( near.m_flAcross ) ) );
		// A rapid's rocks: bumps a fifth of its width across and up to a sixth of it high, on
		// its bed only.
		if ( near.m_flRapid > 1e-3 )
		{
			const double flScale = std::max( near.m_flWidth * 0.2, 16.0 );
			const double flRock = 0.5 + 0.5 * Noise( x / flScale, y / flScale, params.m_nSeed * 131u + 211u );
			const double flBed = 1.0 - SmoothStep( near.m_flWidth * 0.25, near.m_flWidth * 0.55, std::abs( near.m_flAcross ) );
			h += near.m_flRapid * flRock * flRock * flBed * near.m_flWidth / 6.0 / flRoom;
		}
	}
	h = std::clamp( h, 0.0, 1.0 );
	switch ( params.m_nEdge )
	{
		case TerrainEdge_t::TERRAIN_EDGE_RISE: h = std::lerp( 1.0, h, EdgeWeight( box, x, y ) ); break;
		case TerrainEdge_t::TERRAIN_EDGE_FALL: h *= EdgeWeight( box, x, y ); break;
		case TerrainEdge_t::TERRAIN_EDGE_MEET:
		{
			double flBlend = 1.0;
			if ( const std::optional<double> around = AroundHeight( params.m_Site, box, x, y, &flBlend ) )
			{
				const Range_t range = RangeOf( params, box );
				const double flAround = std::clamp( ( *around - range.m_flFloor ) / std::max( range.m_flTop - range.m_flFloor, 1.0 ), 0.0, 1.0 );
				h = std::lerp( flAround, h, flBlend );
			}
			break;
		}
		case TerrainEdge_t::TERRAIN_EDGE_NONE: break;
	}
	return h;
}

//-----------------------------------------------------------------------------
// Purpose: A cave's tunnel where it crosses flAlong: its middle across the box, its half
//          width, its middle's height and how far its floor lies under that and its ceiling
//          over it. Chambers come and go along it, and it rises and falls.
//-----------------------------------------------------------------------------
struct Tube_t
{
	double m_flMiddle = 0.0; // across, from the box's side
	double m_flRadius = 0.0; // half its width
	double m_flCentre = 0.0; // the height floor and ceiling meet at
	double m_flBelow = 0.0;
	double m_flAbove = 0.0;
};

Tube_t TubeAt( const TerrainParams_t &params, const Box_t &box, const PathFrame_t &frame, double flAlong )
{
	Tube_t tube;
	const Range_t range = RangeOf( params, box );
	const double flFeature = std::max( params.m_flFeatureSize, 1.0 );
	const double flHalf = std::max( params.m_flWidth * 0.5, 1.0 );
	tube.m_flMiddle = PathMiddle( params, frame, flAlong );
	// Wider in chambers, narrower between: a third either way.
	const double flSwell = 1.0 + TerrainOption( params, "chambers", 0.35 ) * Noise( flAlong / flFeature, 7.5, params.m_nSeed * 131u + 41u );
	double flRadius = flHalf * flSwell;
	if ( !params.m_bOpenEnds )
		flRadius *= SmoothStep( 0.0, flHalf * 2.0, flAlong ) * SmoothStep( 0.0, flHalf * 2.0, frame.m_flLength - flAlong );
	// Inside the box's sides, so the rock around it is closed.
	tube.m_flRadius = std::clamp( flRadius, 0.0, std::max( std::min( tube.m_flMiddle, frame.m_flSpan - tube.m_flMiddle ) - 8.0, 0.0 ) );
	const double flRoom = range.m_flTop - range.m_flFloor;
	const double flHeight = std::min( TunnelHeight( params, box ) * std::clamp( flSwell, 0.7, 1.3 ), flRoom * 0.95 );
	tube.m_flBelow = flHeight * 0.4;
	tube.m_flAbove = flHeight * 0.6;
	const double flFree = std::max( flRoom - flHeight, 0.0 );
	const double flWander = 0.5 + 0.5 * Noise( flAlong / ( flFeature * 1.5 ), 11.5, params.m_nSeed * 131u + 43u );
	tube.m_flCentre = range.m_flFloor + tube.m_flBelow + flFree * flWander;
	return tube;
}

//-----------------------------------------------------------------------------
// Purpose: The angle round a quarter ellipse (half width a, height b, from its lowest point
//          to its side) where the arc has come fraction f of the way; pQuarter gets the
//          quarter's length.
//-----------------------------------------------------------------------------
double AngleAtArc( double a, double b, double f, double *pQuarter = nullptr )
{
	constexpr int STEPS = 24;
	std::array<double, STEPS + 1> lengths{};
	for ( int i = 1; i <= STEPS; i++ )
	{
		const double t0 = ( i - 1 ) * std::numbers::pi * 0.5 / STEPS;
		const double t1 = i * std::numbers::pi * 0.5 / STEPS;
		lengths[ i ] = lengths[ i - 1 ] + std::hypot( a * ( std::sin( t1 ) - std::sin( t0 ) ), b * ( std::cos( t1 ) - std::cos( t0 ) ) );
	}
	if ( pQuarter )
		*pQuarter = lengths[ STEPS ];
	const double flTarget = std::clamp( f, 0.0, 1.0 ) * lengths[ STEPS ];
	const auto found = std::lower_bound( lengths.begin() + 1, lengths.end(), flTarget );
	const auto i = static_cast<int>( std::min<std::ptrdiff_t>( found - lengths.begin(), STEPS ) );
	const double flSpan = lengths[ i ] - lengths[ i - 1 ];
	const double t = flSpan > 1e-12 ? ( flTarget - lengths[ i - 1 ] ) / flSpan : 0.0;
	return ( i - 1 + t ) * std::numbers::pi * 0.5 / STEPS;
}

//-----------------------------------------------------------------------------
// Purpose: Half a tunnel's section (its floor's lower half or its ceiling's upper half, r wide
//          and h high), flat across the middle, rounding as a quarter ellipse flRound wide, and
//          rising the last flStraight to the side upright, where floor and ceiling meet. An
//          ellipse as flat as a wide tunnel's turns at its sides in a few units, a corner where
//          floor and ceiling meet; rounding over no less than the height keeps that join smooth.
//          The upright stretch keeps it smooth once the points are laid on it, a point's spacing
//          apart (SectionStraight).
//-----------------------------------------------------------------------------
struct Section_t
{
	double m_flOut = 0.0; // across, from the middle
	double m_flCos = 1.0; // how far down (up) from the middle height, of h; the section's slope
};

//-----------------------------------------------------------------------------
// Purpose: The half section's length, round from its middle to its side.
//-----------------------------------------------------------------------------
double SectionLength( double r, double h, double flRound, double flStraight )
{
	double flQuarter = 0.0;
	const double a = std::clamp( flRound, 1.0, std::max( r, 1.0 ) );
	const double flUpright = std::clamp( flStraight, 0.0, h * 0.9 );
	(void)AngleAtArc( a, h - flUpright, 0.0, &flQuarter );
	return std::max( r - a, 0.0 ) + flQuarter + flUpright;
}

//-----------------------------------------------------------------------------
// Purpose: Where the share f of the half section's length, from its middle, lies.
//-----------------------------------------------------------------------------
Section_t SectionAt( double r, double h, double flRound, double flStraight, double f )
{
	const double a = std::clamp( flRound, 1.0, std::max( r, 1.0 ) );
	const double flFlat = std::max( r - a, 0.0 );
	const double flUpright = std::clamp( flStraight, 0.0, h * 0.9 );
	const double b = h - flUpright; // the ellipse's height, the upright stretch above it
	double flQuarter = 0.0;
	(void)AngleAtArc( a, b, 0.0, &flQuarter );
	const double flAt = std::clamp( f, 0.0, 1.0 ) * ( flFlat + flQuarter + flUpright );
	if ( flAt <= flFlat )
		return { flAt, 1.0 };
	const double flH = std::max( h, 1e-9 );
	if ( flAt >= flFlat + flQuarter )
		return { flFlat + a, std::max( 0.0, flUpright - ( flAt - flFlat - flQuarter ) ) / flH };
	const double flAngle = AngleAtArc( a, b, ( flAt - flFlat ) / std::max( flQuarter, 1e-9 ) );
	return { flFlat + a * std::sin( flAngle ), ( b * std::cos( flAngle ) + flUpright ) / flH };
}

//-----------------------------------------------------------------------------
// Purpose: About how far apart a displacement's points are, the tile's side over its rows.
//-----------------------------------------------------------------------------
double PointSpacing( const TerrainParams_t &params )
{
	return std::max( params.m_flTileSize, 16.0 ) / static_cast<double>( 1 << std::clamp( params.m_nPower, 2, 4 ) );
}

//-----------------------------------------------------------------------------
// Purpose: How long each half section's upright stretch is: a point's spacing, so the points
//          next to where floor and ceiling meet lie straight below and above it, or less of a
//          low half. On a curve there they fell back from the meeting point, which stood out as
//          a groove along the tunnel's sides (at power 3's 64 units, its neighbours 25 units
//          behind it, the sections' median angle there 47 degrees in a cave system).
//-----------------------------------------------------------------------------
double SectionStraight( const TerrainParams_t &params, double h )
{
	return std::min( PointSpacing( params ), h * 0.5 );
}

//-----------------------------------------------------------------------------
// Purpose: How wide each half of a tunnel's section rounds: the floor over its height (flat
//          underfoot between), the ceiling over at least most of the width, a vault.
//-----------------------------------------------------------------------------
double SectionRound( double r, double h, bool bCeiling )
{
	return bCeiling ? std::max( h, r * 0.7 ) : h;
}

//-----------------------------------------------------------------------------
// Purpose: How much of the rock noise a section's point takes, by its slope (flCos, 1 flat): less
//          on the floor underfoot so it stays walkable, and less toward the sides, where floor
//          and ceiling meet and the rock behind turns away: pushed in there, the join stood out
//          as a lip along the tunnel.
//-----------------------------------------------------------------------------
double RockCalm( bool bCeiling, double flCos )
{
	const double flSide = 0.35 + 0.65 * flCos;
	return bCeiling ? flSide : flSide * ( 1.0 - 0.7 * flCos );
}

//-----------------------------------------------------------------------------
// Purpose: How far a tunnel's section is raised or lowered at (x, y), floor and ceiling alike,
//          so the line they meet along rises and falls rather than running level.
//-----------------------------------------------------------------------------
double SectionRise( const TerrainParams_t &params, double x, double y, double flBelow, double flAbove )
{
	const double flScale = std::max( params.m_flWidth * 1.5, 32.0 );
	return 0.3 * std::min( flBelow, flAbove ) * Noise( x / flScale, y / flScale, params.m_nSeed * 977u + 53u );
}

//-----------------------------------------------------------------------------
// Purpose: A point of the cave's floor or ceiling. The flat points across the tunnel, and a
//          band of the closed rock either side of it, are laid round its half section (the
//          floor's the lower, the ceiling's the upper; SectionAt) evenly by length: its walls
//          get as many points, and as much texture, as their height needs, and floor and
//          ceiling meet at its sides without a corner. Past the band, floor and ceiling are one
//          point at the tunnel's middle height, the rest of the way to the box's side. Rock
//          noise in three axes pushes the surface in or out, less on the floor so it stays
//          walkable, and the whole section rises and falls (SectionRise).
//-----------------------------------------------------------------------------
Point_t CavePoint( const TerrainParams_t &params, const Box_t &box, double x, double y, bool bCeiling )
{
	const PathFrame_t frame = FrameOf( box );
	const double flAlongMin = frame.m_bAlongX ? box.m_Mins[ 0 ] : box.m_Mins[ 1 ];
	const double flAcrossMin = frame.m_bAlongX ? box.m_Mins[ 1 ] : box.m_Mins[ 0 ];
	const double flAlong = ( frame.m_bAlongX ? x : y ) - flAlongMin;
	double flAcross = ( frame.m_bAlongX ? y : x ) - flAcrossMin;
	const Tube_t tube = TubeAt( params, box, frame, flAlong );
	const double d = flAcross - tube.m_flMiddle;
	const double flSign = d < 0.0 ? -1.0 : 1.0;
	double z = tube.m_flCentre;
	double flCos = 0.0;
	double flBand = 0.0;
	if ( tube.m_flRadius >= 1.0 )
	{
		const double r = tube.m_flRadius;
		const double flHeight = bCeiling ? tube.m_flAbove : tube.m_flBelow;
		const double flLower = SectionLength( r, tube.m_flBelow, SectionRound( r, tube.m_flBelow, false ), SectionStraight( params, tube.m_flBelow ) );
		const double flUpper = SectionLength( r, tube.m_flAbove, SectionRound( r, tube.m_flAbove, true ), SectionStraight( params, tube.m_flAbove ) );
		// The side of the box this point is toward: the band stops short of it.
		const double flEdge = d < 0.0 ? tube.m_flMiddle : frame.m_flSpan - tube.m_flMiddle;
		flBand = std::clamp( std::max( flLower, flUpper ), r, std::max( r, flEdge - 1.0 ) );
		// How far out the rock noise and the section's rise are read (and the noise faded): the
		// point's own distance, but the band's for every point held where floor and ceiling
		// meet. Read at each one's own place, the points held there took noise of their own and
		// stepped back past each other.
		double flNoiseAt = std::abs( d );
		if ( std::abs( d ) < flBand )
		{
			const Section_t section = SectionAt( r, flHeight, SectionRound( r, flHeight, bCeiling ), SectionStraight( params, flHeight ), std::abs( d ) / flBand );
			flCos = section.m_flCos;
			flAcross = tube.m_flMiddle + flSign * section.m_flOut;
			z = tube.m_flCentre + ( bCeiling ? flHeight : -flHeight ) * flCos;
		}
		else if ( flEdge > flBand )
		{
			// The points within a spacing past the band stay where floor and ceiling meet, so a
			// point lies there: spread on from the band at once, the first one past it lay up
			// to a spacing out, and floor and ceiling ran level out to it, a fin along the side.
			const double flHold = std::min( PointSpacing( params ), ( flEdge - flBand ) * 0.5 );
			const double flPast = std::max( 0.0, std::abs( d ) - flBand - flHold );
			flAcross = tube.m_flMiddle + flSign * ( r + flPast * ( flEdge - r ) / std::max( flEdge - flBand - flHold, 1e-6 ) );
			flNoiseAt = flBand + flPast;
		}
		// Out from the tunnel's middle; along the floor and ceiling where they meet.
		double flOutA = flAcross - tube.m_flMiddle;
		double flOutZ = z - tube.m_flCentre;
		const double flOut = std::hypot( flOutA, flOutZ );
		if ( flOut < 1e-6 )
		{
			flOutA = 0.0;
			flOutZ = bCeiling ? 1.0 : -1.0;
		}
		else
		{
			flOutA /= flOut;
			flOutZ /= flOut;
		}
		const double flFade = SmoothStep( flBand * 1.4, flBand, flNoiseAt );
		const double flAmplitude = std::min( r, tube.m_flBelow + tube.m_flAbove ) * 0.6 * std::clamp( Roughness( params ), 0.0, 1.0 ) * flFade * RockCalm( bCeiling, flCos );
		const double flScale = std::max( params.m_flWidth * 0.75, 16.0 );
		const double flNoiseAcross = flAcrossMin + tube.m_flMiddle + flSign * flNoiseAt;
		const double flNoiseX = frame.m_bAlongX ? x : flNoiseAcross;
		const double flNoiseY = frame.m_bAlongX ? flNoiseAcross : y;
		const double flPush = flAmplitude * Fractal3( params, flNoiseX / flScale, flNoiseY / flScale, tube.m_flCentre / flScale, 9 );
		flAcross += flOutA * flPush;
		z += flOutZ * flPush + SectionRise( params, flNoiseX, flNoiseY, tube.m_flBelow, tube.m_flAbove );
	}
	const Range_t range = RangeOf( params, box );
	z = std::clamp( z, range.m_flFloor, range.m_flTop );
	flAcross = std::clamp( flAcross, 0.0, frame.m_flSpan );
	const double flWorldAcross = flAcrossMin + flAcross;
	return frame.m_bAlongX ? Point_t{ x, flWorldAcross, z } : Point_t{ flWorldAcross, y, z };
}

//-----------------------------------------------------------------------------
// Purpose: The band laid round a cave system's hollow (flBand, from its middle), drawn in
//          short of a closed side of the box ahead. Points on a side can't move off it, so
//          where a hollow runs by a side without opening onto it, the side's points stayed
//          out at the side while the column inside was still open: a slit from the hollow out
//          to the box's wall, as wide as the rock between (140 units beside a tunnel at power
//          3). Ending the band a little over a point's spacing before the side makes the column
//          next to it the one where floor and ceiling meet. Only near a side (a point's way
//          out reaching it within about two spacings) and only where the side is closed there
//          (its point at least the band from a hollow); in between, in part, so nothing jumps
//          as a hollow comes nearer a side or opens onto it.
//-----------------------------------------------------------------------------
double SideSqueezedBand( const CTunnelNetwork &network, const Box_t &box, double x, double y, double flOutX, double flOutY, double flBand, double r, double flSpacing )
{
	// How far along the way out the box's side lies.
	double t = std::numeric_limits<double>::max();
	for ( int nAxis = 0; nAxis < 2; nAxis++ )
	{
		const double flAt = nAxis == 0 ? x : y;
		const double flWay = nAxis == 0 ? flOutX : flOutY;
		if ( flWay > 1e-6 )
			t = std::min( t, ( box.m_Maxs[ nAxis ] - flAt ) / flWay );
		else if ( flWay < -1e-6 )
			t = std::min( t, ( box.m_Mins[ nAxis ] - flAt ) / flWay );
	}
	if ( t > flSpacing * 2.5 )
		return flBand;
	const Junction_t side = network.At( std::clamp( x + flOutX * t, box.m_Mins[ 0 ], box.m_Maxs[ 0 ] ), std::clamp( y + flOutY * t, box.m_Mins[ 1 ], box.m_Maxs[ 1 ] ) );
	const double flSide = std::max( side.m_flDistance + std::max( side.m_flRadius, 1.0 ), 0.0 );
	const double flSqueezed = std::max( flSide - flSpacing * 1.2, r * 0.5 );
	const double flShare = SmoothStep( flBand - flSpacing, flBand, flSide ) * SmoothStep( flSpacing * 2.5, flSpacing * 1.5, t );
	return std::min( flBand, std::lerp( flBand, flSqueezed, flShare ) );
}

//-----------------------------------------------------------------------------
// Purpose: A point of a cave system's floor or ceiling, laid out as CavePoint lays a tunnel's,
//          across whichever hollow it lies by and along its way out. Past the band laid round
//          a hollow, floor and ceiling are one point at its middle height, drawn in toward it
//          less and less further out, so closed rock never folds back into a hollow.
//-----------------------------------------------------------------------------
Point_t CaveSystemPoint( const TerrainParams_t &params, const Box_t &box, double x, double y, bool bCeiling )
{
	const CTunnelNetwork &network = NetworkFor( params, box );
	const Junction_t near = network.At( x, y );
	std::optional<CLocalOptions> local;
	if ( network.HasLocal() )
		local.emplace( params.m_nKind, near.m_Local );
	const double r = std::max( near.m_flRadius, 1.0 );
	const double d = std::max( near.m_flDistance + r, 0.0 ); // from the hollow's middle
	const double flHeight = bCeiling ? near.m_flAbove : near.m_flBelow;
	const double flLower = SectionLength( r, near.m_flBelow, SectionRound( r, near.m_flBelow, false ), SectionStraight( params, near.m_flBelow ) );
	const double flUpper = SectionLength( r, near.m_flAbove, SectionRound( r, near.m_flAbove, true ), SectionStraight( params, near.m_flAbove ) );
	// Where two hollows pull opposite ways the way out is short: move less there.
	const double flPull = std::hypot( near.m_flOutX, near.m_flOutY );
	const double flOutX = flPull > 1e-9 ? near.m_flOutX / flPull : 0.0;
	const double flOutY = flPull > 1e-9 ? near.m_flOutY / flPull : 0.0;
	const double flBand = SideSqueezedBand( network, box, x, y, flOutX, flOutY, std::max( { flLower, flUpper, r } ), r, PointSpacing( params ) );
	double flOut = d;
	double flNoiseAt = d;
	double z = near.m_flCentre;
	double flCos = 0.0;
	if ( d < flBand )
	{
		const Section_t section = SectionAt( r, flHeight, SectionRound( r, flHeight, bCeiling ), SectionStraight( params, flHeight ), d / flBand );
		flCos = section.m_flCos;
		flOut = section.m_flOut;
		z = near.m_flCentre + ( bCeiling ? flHeight : -flHeight ) * flCos;
	}
	else
	{
		// As a single tunnel's (CavePoint): the points within a spacing past the band stay where
		// floor and ceiling meet, then the closed rock spreads back out to its own place.
		const double flHold = std::min( PointSpacing( params ), flBand * 0.5 );
		const double flPast = d - flBand;
		const double flFrom = flPast <= flHold ? flBand : flPast >= flBand ? d
																		   : flBand + ( flPast - flHold ) * flBand / ( flBand - flHold );
		flOut = flFrom - ( flBand - r ) * std::max( 0.0, 1.0 - ( flFrom - flBand ) / flBand );
		flNoiseAt = flFrom;
	}
	const double flStrength = std::min( 1.0, flPull * 2.0 );
	double flMove = ( flOut - d ) * flStrength;
	// Rock noise along the section's own way out, fading over the closed rock.
	const double flSectionOut = std::hypot( flOut, z - near.m_flCentre );
	const double flAcrossOut = flSectionOut > 1e-6 ? flOut / flSectionOut : 0.0;
	const double flUpOut = flSectionOut > 1e-6 ? ( z - near.m_flCentre ) / flSectionOut : ( bCeiling ? 1.0 : -1.0 );
	// Noise and rise read (and the noise faded) at the point's own distance, but the band's for
	// every point held where floor and ceiling meet, so those stay together (as a tunnel's).
	const double flFade = SmoothStep( flBand * 2.0, flBand, flNoiseAt );
	const double flAmplitude = std::min( r, near.m_flBelow + near.m_flAbove ) * 0.6 * std::clamp( Roughness( params ), 0.0, 1.0 ) * flFade * RockCalm( bCeiling, flCos );
	const double flScale = std::max( params.m_flWidth * 0.75, 16.0 );
	const double flNoiseX = x + flOutX * ( flNoiseAt - d );
	const double flNoiseY = y + flOutY * ( flNoiseAt - d );
	const double flPush = flAmplitude * Fractal3( params, flNoiseX / flScale, flNoiseY / flScale, near.m_flCentre / flScale, 9 );
	flMove += flAcrossOut * flPush * flStrength;
	z += flUpOut * flPush + SectionRise( params, flNoiseX, flNoiseY, near.m_flBelow, near.m_flAbove );
	double flX = x + flOutX * flMove;
	double flY = y + flOutY * flMove;
	// Points on the box's sides stay on them, so the walls there are flat. Along the side they
	// take the whole move while the tunnel crosses it steeply (the way out within 60 degrees of
	// along it), falling to its share along the side as it runs alongside. With only the share,
	// a tunnel running out at a slant left them short of it, the side of its mouth a fin where
	// floor and ceiling met beyond the tunnel. Exactly enough would be the move over the
	// cosine, but that carried points past the hollow and across their neighbours where it
	// bends or ends near the side.
	const bool bOnX = x <= box.m_Mins[ 0 ] + 1e-6 || x >= box.m_Maxs[ 0 ] - 1e-6;
	const bool bOnY = y <= box.m_Mins[ 1 ] + 1e-6 || y >= box.m_Maxs[ 1 ] - 1e-6;
	const auto along = [ flMove ]( double flToward ) { return flMove * std::copysign( std::min( 1.0, std::abs( flToward ) / 0.5 ), flToward ); };
	if ( bOnX )
	{
		flX = x;
		flY = bOnY ? y : y + along( flOutY );
	}
	else if ( bOnY )
	{
		flY = y;
		flX = x + along( flOutX );
	}
	const Range_t range = RangeOf( params, box );
	return { std::clamp( flX, box.m_Mins[ 0 ], box.m_Maxs[ 0 ] ), std::clamp( flY, box.m_Mins[ 1 ], box.m_Maxs[ 1 ] ), std::clamp( z, range.m_flFloor, range.m_flTop ) };
}

//-----------------------------------------------------------------------------
// Purpose: A grid's points (at xs by ys) moved within the box so that each edge between them
//          is about as long on the ground as the rest: a displacement's texture follows its
//          flat points, so a cliff between two of them is one stretched band, and points drawn
//          onto it share it out. Each point goes toward its neighbours weighted by how much
//          each edge stretches (its length on the ground over its length flat), which settles
//          where the lengths on the ground are even; the box's sides keep their points, which
//          only slide along them. Row-major, x fastest; empty where nothing is moved (a cave
//          lays its own points out, and the option may be off).
//-----------------------------------------------------------------------------
std::vector<std::array<double, 2>> SpreadOntoSlopes( const TerrainParams_t &params, const Box_t &box, const std::vector<double> &xs, const std::vector<double> &ys )
{
	std::vector<std::array<double, 2>> moved;
	if ( !params.m_bEvenTexture || IsCaveKind( params.m_nKind ) || xs.size() < 3 || ys.size() < 3 )
		return moved;
	const std::size_t nX = xs.size();
	const std::size_t nY = ys.size();
	moved.resize( nX * nY );
	for ( std::size_t j = 0; j < nY; j++ )
		for ( std::size_t i = 0; i < nX; i++ )
			moved[ j * nX + i ] = { xs[ i ], ys[ j ] };
	std::vector<double> heights( moved.size() );
	std::vector<std::array<double, 2>> next( moved.size() );
	constexpr int ITERATIONS = 100;
	constexpr double MAX_STRETCH = 8.0;
	for ( int nPass = 0; nPass < ITERATIONS; nPass++ )
	{
		ParallelFor( moved.size(), 256, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
			for ( std::size_t n = nBegin; n < nEnd; n++ )
				heights[ n ] = TerrainPoint( params, box, moved[ n ][ 0 ], moved[ n ][ 1 ] )[ 2 ];
		} );
		const auto stretch = [ & ]( std::size_t a, std::size_t b ) {
			const double flFlat = std::hypot( moved[ a ][ 0 ] - moved[ b ][ 0 ], moved[ a ][ 1 ] - moved[ b ][ 1 ] );
			const double flGround = std::hypot( flFlat, heights[ a ] - heights[ b ] );
			return std::clamp( flGround / std::max( flFlat, 1e-3 ), 1.0, MAX_STRETCH );
		};
		for ( std::size_t j = 0; j < nY; j++ )
		{
			for ( std::size_t i = 0; i < nX; i++ )
			{
				const std::size_t n = j * nX + i;
				double flSumX = 0.0;
				double flSumY = 0.0;
				double flWeights = 0.0;
				const auto pull = [ & ]( std::size_t m ) {
					const double w = stretch( n, m );
					flSumX += w * moved[ m ][ 0 ];
					flSumY += w * moved[ m ][ 1 ];
					flWeights += w;
				};
				if ( i > 0 )
					pull( n - 1 );
				if ( i + 1 < nX )
					pull( n + 1 );
				if ( j > 0 )
					pull( n - nX );
				if ( j + 1 < nY )
					pull( n + nX );
				std::array<double, 2> at = moved[ n ];
				at[ 0 ] = std::lerp( at[ 0 ], flSumX / flWeights, 0.5 );
				at[ 1 ] = std::lerp( at[ 1 ], flSumY / flWeights, 0.5 );
				// The box's sides keep theirs.
				if ( i == 0 || i + 1 == nX )
					at[ 0 ] = xs[ i ];
				if ( j == 0 || j + 1 == nY )
					at[ 1 ] = ys[ j ];
				next[ n ] = at;
			}
		}
		moved.swap( next );
	}
	return moved;
}

//-----------------------------------------------------------------------------
// Purpose: Where each flat point of a grid of displacements ends up: the whole box's points as
//          one grid, so tiles that share a point move it alike.
//-----------------------------------------------------------------------------
class CTerrainLayout
{
public:
	CTerrainLayout( const TerrainParams_t &params, const Box_t &box, std::vector<double> xs, std::vector<double> ys )
		: m_Params( params ),
		  m_Box( box ),
		  m_Xs( std::move( xs ) ),
		  m_Ys( std::move( ys ) )
	{
		// A network is built here, on this thread, where it can use them all: built first inside
		// one of the loops below it would be built on one.
		if ( m_Params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM || m_Params.m_nKind == TerrainKind_t::TERRAIN_KIND_CANYONS || ( IsCaveKind( m_Params.m_nKind ) && !m_Params.m_ControlPoints.empty() ) )
			(void)NetworkFor( m_Params, m_Box );
		m_Moved = SpreadOntoSlopes( m_Params, m_Box, m_Xs, m_Ys );
	}

	[[nodiscard]] Point_t At( double x, double y, bool bCeiling ) const
	{
		if ( m_Moved.empty() )
			return TerrainPoint( m_Params, m_Box, x, y, bCeiling );
		const std::array<double, 2> &at = m_Moved[ Nearest( m_Ys, y ) * m_Xs.size() + Nearest( m_Xs, x ) ];
		return TerrainPoint( m_Params, m_Box, at[ 0 ], at[ 1 ], bCeiling );
	}

private:
	[[nodiscard]] static std::size_t Nearest( const std::vector<double> &values, double fl )
	{
		const auto found = std::lower_bound( values.begin(), values.end(), fl );
		if ( found == values.begin() )
			return 0;
		if ( found == values.end() )
			return values.size() - 1;
		const auto n = static_cast<std::size_t>( found - values.begin() );
		return fl - values[ n - 1 ] < values[ n ] - fl ? n - 1 : n;
	}

	const TerrainParams_t &m_Params;
	const Box_t &m_Box;
	std::vector<double> m_Xs;
	std::vector<double> m_Ys;
	std::vector<std::array<double, 2>> m_Moved;
};

//-----------------------------------------------------------------------------
// Purpose: A brush's face (the one facing along facing) given a displacement whose flat points
//          go where point(flat) says, each along its own direction; steep ground gets the
//          second texture.
//-----------------------------------------------------------------------------
template <typename PointOf_t>
bool Displace( Solid_t &solid, const Point_t &facing, const TerrainParams_t &params, const PointOf_t &point )
{
	const SolidGeometry_t geometry = BuildSolid( solid );
	const auto face = std::ranges::find_if( geometry.m_Faces, [ & ]( const FaceGeometry_t &f ) { return Dot( f.m_Plane.m_Normal, facing ) > 0.9; } );
	if ( face == geometry.m_Faces.end() || face->m_nSide >= solid.m_Sides.size() )
		return false;
	std::optional<DispInfo_t> disp = MakeDisplacement( *face, params.m_nPower );
	if ( !disp )
		return false;
	const std::optional<DispMesh_t> flat = BuildDisplacement( *disp, *face );
	if ( !flat || flat->m_Flat.size() != disp->m_Distances.size() )
		return false;
	// The face's two directions, a point's spacing along each.
	const Point_t alongU = Subtract( flat->m_Corners[ 1 ], flat->m_Corners[ 0 ] );
	const Point_t alongV = Subtract( flat->m_Corners[ 3 ], flat->m_Corners[ 0 ] );
	const Point_t u = Scale( alongU, 1.0 / std::max( disp->GetSize() - 1, 1 ) );
	const Point_t v = Scale( alongV, 1.0 / std::max( disp->GetSize() - 1, 1 ) );
	for ( std::size_t i = 0; i < flat->m_Flat.size(); i++ )
	{
		const Point_t &p = flat->m_Flat[ i ];
		const Point_t at = point( p );
		const Point_t offset = Subtract( at, p );
		const double flDistance = Length( offset );
		const Point_t normal = flDistance > 1e-6 ? Scale( offset, 1.0 / flDistance ) : facing;
		disp->m_Normals[ i ] = CVec3{ static_cast<float>( normal[ 0 ] ), static_cast<float>( normal[ 1 ] ), static_cast<float>( normal[ 2 ] ) };
		disp->m_Distances[ i ] = static_cast<float>( flDistance );
		if ( params.m_bSlopeAlpha )
		{
			const Point_t across = Subtract( point( Add( p, u ) ), point( Subtract( p, u ) ) );
			const Point_t up = Subtract( point( Add( p, v ) ), point( Subtract( p, v ) ) );
			const Point_t n = Cross( across, up );
			const double flLength = Length( n );
			const double flUp = flLength > 1e-9 ? std::abs( n[ 2 ] ) / flLength : 1.0;
			const double flTan = std::sqrt( std::max( 0.0, 1.0 - flUp * flUp ) ) / std::max( flUp, 1e-6 );
			// Steeper than about 35 degrees starts to show rock; 50 and up is all rock.
			disp->m_Alphas[ i ] = static_cast<float>( 255.0 * SmoothStep( 0.7, 1.2, flTan ) );
		}
	}
	TagTriangles( *disp, *face );
	solid.m_Sides[ face->m_nSide ].m_pDisp = std::make_unique<DispInfo_t>( std::move( *disp ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The tiles a box splits into along each axis.
//-----------------------------------------------------------------------------
std::pair<std::size_t, std::size_t> TileCounts( const Box_t &box, double flTileSize )
{
	const double flTile = std::max( flTileSize, 16.0 );
	return { static_cast<std::size_t>( std::max( 1.0, std::round( ( box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] ) / flTile ) ) ), static_cast<std::size_t>( std::max( 1.0, std::round( ( box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ) / flTile ) ) ) };
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Every landform, in the template's groups and order (its "Mountainous" first), and
//          within each, the plainest first; each with its own options, defaults as it is drawn
//          without them.
//-----------------------------------------------------------------------------
const std::vector<TerrainKindInfo_t> &TerrainKinds()
{
	static const std::vector<TerrainKindInfo_t> s_Kinds = {
		{ TerrainKind_t::TERRAIN_KIND_HILLS, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Hill", "Rolling hills.",
			{ { "height", "Height", "How high the hills rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 1.0 }, { "flatness", "Flat valleys", "Above 1 the low ground flattens and the tops sharpen; below 1 the hills round off", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.3, 3.0, 1.0 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_MOUNTAINS, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Mountain", "Sharp crests between wide valleys.",
			{ { "height", "Height", "How high the peaks rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 1.0 }, { "sharpness", "Sharpness", "How sharp the crests are against the valleys", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 4.0, 1.5 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_MOUNTAIN_RANGE, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Mountain range", "A chain of peaks along the box's longer side.",
			{ { "spread", "Range width", "How wide the range spreads across the box, of its width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.28 }, { "sharpness", "Sharpness", "How sharp the peaks are", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 4.0, 1.3 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_RIDGE, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Ridge", "One long crest along the box, its base the width wide each side.",
			{ { "width", "Base width", "How far the ridge's flanks reach each side of its crest", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "height", "Height", "How high the crest rises, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.82 }, { "sharpness", "Sharpness", "How sharp the crest is: above 1 its flanks hollow out", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 4.0, 1.6 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_SADDLE, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Saddle", "Two peaks with a pass between them.",
			{ { "pass", "Pass depth", "How far the pass dips between the peaks, of their height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.55 }, { "spacing", "Peak spacing", "How far apart the peaks are, of the box's length", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.9, 0.56 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_VALLEY, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Valley", "A flat floor, the width wide, between mountainsides along the box.",
			{ { "width", "Floor width", "The valley's flat floor", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "steepness", "Wall steepness", "Below 1 the sides rise at once from the floor; above 1 they rise late and steep", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.3, 3.0, 0.8 }, { "height", "Height", "How high the mountainsides rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.85 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_PLATEAU, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Plateau", "High flat ground filling most of the box, an escarpment round it.",
			{ { "size", "Size", "How far the plateau reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.95, 0.74 }, { "cliff", "Cliff width", "How wide the escarpment is, of the plateau's size: less is sheerer", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.4, 0.12 }, { "height", "Height", "How high the top is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.82 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_BUTTE, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Butte", "One steep flat-topped hill on a talus apron.",
			{ { "size", "Size", "How far the butte reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.08, 0.6, 0.27 }, { "cliff", "Cliff width", "How wide its cliffs are, of the box's half width: less is sheerer", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.01, 0.3, 0.07 }, { "height", "Height", "How high the top is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.88 }, { "talus", "Talus", "How high the apron of fallen rock round its foot is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.4, 0.15 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_MESAS, TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS, "Tableland", "Flat terraces with steep steps between.",
			{ { "levels", "Levels", "How many terraces", TerrainOptionKind_t::TERRAIN_OPTION_COUNT, 1.0, 16.0, 4.0 }, { "step", "Step width", "How much of each level the step up to the next takes: less is sheerer", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.03, 0.6, 0.25 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_PLAIN, TerrainCategory_t::TERRAIN_CATEGORY_CONTINENTAL_PLAIN, "Plain", "Nearly flat, long gentle swells.",
			{ { "swell", "Swells", "How high the swells rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.4, 0.1 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_STEPPE, TerrainCategory_t::TERRAIN_CATEGORY_CONTINENTAL_PLAIN, "Steppe", "Flat grassland, hummocky, a few low rises.",
			{ { "swell", "Rises", "How high the low rises are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.4, 0.08 }, { "hummocks", "Hummocks", "How high the hummocks are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.2, 0.04 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_TUNDRA, TerrainCategory_t::TERRAIN_CATEGORY_CONTINENTAL_PLAIN, "Tundra", "Low ground in frost polygons with raised rims, and thaw ponds.",
			{ { "polygon", "Polygon size", "How wide the frost polygons are", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 32.0, 2048.0, 170.0 }, { "rims", "Rims", "How high the polygons' rims stand, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.2, 0.05 }, { "ponds", "Ponds", "How much of the ground is in thaw ponds", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.3 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_ICE_SHEET, TerrainCategory_t::TERRAIN_CATEGORY_CONTINENTAL_PLAIN, "Ice sheet", "A broad smooth dome of ice.",
			{ { "size", "Size", "How far the dome reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 1.4, 0.9 }, { "height", "Height", "How high its crown is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.8 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_RAVINE, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Canyon", "A winding gorge along the box's longer side.",
			{ { "width", "Canyon width", "Across the gorge at its rim", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "depth", "Depth", "How deep the gorge is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.93, 0.72 }, { "bed", "Bed width", "How much of the gorge's width its flat bed takes", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.9, 0.3 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_CANYONS, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Canyon system", "Branching gorges opening into basins.",
			{ { "width", "Gorge width", "Across each gorge", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "depth", "Depth", "How deep the gorges are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.93, 0.74 }, { "chamberSize", "Basin size", "How wide the basins are, in gorges' widths", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 4.0, 1.75 }, { "chamberSpacing", "Basin spacing", "How far apart the basins are", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 128.0, 16384.0, 1024.0 }, { "loops", "Loops", "How many basins get a second way to a neighbour", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.3 } },
			true, false },
		{ TerrainKind_t::TERRAIN_KIND_RIVER, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "River", "A winding channel with low banks along the box.",
			{ { "width", "River width", "Across the channel", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 256.0 }, { "depth", "Depth", "How far the bed lies under the land beside it, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.6, 0.22 }, { "banks", "Bank width", "How far the banks reach out, in half the river's widths", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 6.0, 1.4 }, { "water", "Water level", "The water's level, of the box's height (a water brush's top)", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.17 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_MEANDER, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Meander", "A looping river on a floodplain, a cut-off oxbow, bluffs either side.",
			{ { "width", "River width", "Across the channel", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 192.0 }, { "swing", "Swing", "How far the loops swing across the floodplain", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.6 }, { "loop", "Loop length", "How far along the box one loop runs", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 256.0, 16384.0, 1200.0 }, { "oxbow", "Oxbow lake", "A loop the river left, cut off on the floodplain", TerrainOptionKind_t::TERRAIN_OPTION_CHECK, 0.0, 1.0, 1.0 }, { "water", "Water level", "The water's level, of the box's height (a water brush's top)", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.15 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_ALLUVIAL_FAN, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Alluvial fan", "A fan of gravel spreading from a gorge at the box's near end.",
			{ { "width", "Gorge width", "The gorge the fan spreads from", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 256.0 }, { "slope", "Fan height", "How high the fan's apex is over its toe, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.9, 0.55 }, { "channels", "Channels", "How deep the faint channels down the fan are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.1, 0.025 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_WATERFALL, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Waterfall", "A river dropping over a cliff into a plunge pool.",
			{ { "width", "River width", "Across the channel", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 256.0 }, { "drop", "Drop", "How far the river falls, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.8, 0.46 }, { "at", "Fall at", "Where along the box the cliff stands", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.15, 0.85, 0.5 }, { "pool", "Plunge pool", "How deep the pool at the cliff's foot is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.3, 0.08 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_LAKE, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Lake", "A basin with shelving shores.",
			{ { "size", "Size", "How far the basin reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 1.2, 0.8 }, { "depth", "Depth", "How deep the basin is under its shores, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.05, 0.7, 0.37 }, { "water", "Water level", "The water's level, of the box's height (a water brush's top)", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.32 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_CAVE, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Cave", "A tunnel winding through rock along the box's longer side.",
			{ { "width", "Tunnel width", "Across the tunnel", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "headroom", "Headroom", "How much of the room between floor and ceiling brushes the tunnel may take (it is never taller than wide)", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.95, 0.85 }, { "chambers", "Chambers", "How much wider and taller the tunnel swells in places", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.6, 0.35 }, { "wander", "Wander", "How far the tunnel swings across the box", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 1.0 } },
			true, false },
		{ TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM, TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL, "Cave system", "Tunnels branching between chambers, some looping.",
			{ { "width", "Tunnel width", "Across each tunnel", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "headroom", "Headroom", "How much of the room between floor and ceiling brushes the tunnels may take (never taller than wide)", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.95, 0.85 }, { "chamberSize", "Chamber size", "How wide the chambers are, in tunnels' widths", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 4.0, 1.75 }, { "chamberHeight", "Chamber height", "How tall the chambers are, in tunnels' heights", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 1.0, 2.5, 1.3 }, { "chamberSpacing", "Chamber spacing", "How far apart the chambers are: less makes more of them", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 128.0, 16384.0, 1024.0 }, { "loops", "Loops", "How many chambers get a second tunnel to a neighbour", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.3 } },
			true, false },
		{ TerrainKind_t::TERRAIN_KIND_CIRQUE, TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL, "Cirque", "An armchair hollow under a steep headwall, open down the box.",
			{ { "size", "Size", "How wide the hollow is, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.15, 0.6, 0.42 }, { "headwall", "Headwall", "How high the walls round it rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 1.0, 0.91 }, { "tarn", "Tarn", "How deep the hollow in its floor is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.2, 0.06 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_ARETE, TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL, "Arête", "A knife-edged ridge between two carved hollows.",
			{ { "height", "Height", "How high the crest rises, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.95 }, { "sharpness", "Sharpness", "How sharp the crest is and how hollowed the sides", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 1.0, 5.0, 2.2 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_ESKER, TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL, "Esker", "A long winding gravel ridge across flat ground.",
			{ { "width", "Ridge width", "Across the ridge's foot", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 192.0 }, { "height", "Height", "How high the ridge stands, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.28 }, { "kettles", "Kettle holes", "How deep the pits beside it are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.2, 0.05 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_FJORD, TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL, "Fjord", "A deep sheer-walled trough, the width wide, between high ground.",
			{ { "width", "Trough width", "Across the trough's floor", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 384.0 }, { "steepness", "Wall steepness", "Less is sheerer", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.15, 1.5, 0.45 }, { "height", "Height", "How high the ground beside it is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.85 }, { "water", "Water level", "The water's level, of the box's height (a water brush's top)", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_GLACIER, TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL, "Glacier", "A smooth tongue of ice filling a valley, falling along it.",
			{ { "width", "Ice width", "Across the ice", TerrainOptionKind_t::TERRAIN_OPTION_UNITS, 64.0, 4096.0, 512.0 }, { "fall", "Ice fall", "How far the ice falls along the box, of its height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.6, 0.28 }, { "crevasses", "Crevasses", "How deep the crevasses across the ice are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.08, 0.012 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_ICE_FIELD, TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL, "Ice field", "A sheet of ice with peaks breaking through.",
			{ { "ice", "Ice level", "How high the ice stands, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.9, 0.42 }, { "peaks", "Peak rarity", "More is fewer, sharper peaks through the ice", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 1.5, 8.0, 3.5 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_COAST, TerrainCategory_t::TERRAIN_CATEGORY_COASTAL, "Coast", "Land rising from the sea along one side, a beach between.",
			{ { "shore", "Shoreline", "How far across the box the shore runs", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.9, 0.42 }, { "beach", "Beach width", "How wide the flat beach is, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.3, 0.06 }, { "water", "Water level", "The sea's level, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_BAY, TerrainCategory_t::TERRAIN_CATEGORY_COASTAL, "Bay", "A cove cut into the coast between two headlands.",
			{ { "depth", "Cove depth", "How far the cove cuts into the land, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.05, 0.65, 0.35 }, { "cove", "Cove width", "How wide the cove is, of the box's length", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.05, 0.5, 0.18 }, { "water", "Water level", "The sea's level, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_PENINSULA, TerrainCategory_t::TERRAIN_CATEGORY_COASTAL, "Peninsula", "A tongue of land reaching out into the sea.",
			{ { "landWidth", "Width", "How wide the land is where it leaves the mainland, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.05, 0.45, 0.28 }, { "length", "Length", "How far it reaches, of the box's length", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 0.95, 0.8 }, { "water", "Water level", "The sea's level, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_ISLAND, TerrainCategory_t::TERRAIN_CATEGORY_COASTAL, "Island", "Land rising out of the sea in the box's middle.",
			{ { "size", "Size", "How far the island reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.95, 0.62 }, { "water", "Water level", "The sea's level, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_ISTHMUS, TerrainCategory_t::TERRAIN_CATEGORY_COASTAL, "Isthmus", "Two lands joined by a narrow neck.",
			{ { "neck", "Neck width", "How wide the neck is, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.01, 0.4, 0.08 }, { "water", "Water level", "The sea's level, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_ATOLL, TerrainCategory_t::TERRAIN_CATEGORY_COASTAL, "Atoll", "A ring of reef round a lagoon.",
			{ { "size", "Size", "How far the ring reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 0.9, 0.62 }, { "islets", "Islets", "How much of the reef stands above the water as islets", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.4 }, { "water", "Water level", "The sea's level, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.9, 0.25 } },
			false, true },
		{ TerrainKind_t::TERRAIN_KIND_VOLCANO, TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC, "Volcano", "A cone with a crater at its top.",
			{ { "crater", "Crater size", "How wide the crater is, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.03, 0.4, 0.14 }, { "craterDepth", "Crater depth", "How deep the crater is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.6, 0.3 }, { "concavity", "Flank curve", "Above 1 the flanks hollow and the summit steepens", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.6, 3.0, 1.6 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_CALDERA, TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC, "Caldera", "A wide sunken floor inside a steep rim.",
			{ { "size", "Size", "How far the rim reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.85, 0.55 }, { "floor", "Floor height", "How high the sunken floor is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.05, 0.6, 0.22 }, { "dome", "Central dome", "How high the dome in its middle rises, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.4, 0.1 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_CRATER, TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC, "Volcanic crater", "A bowl ringed by a raised rim.",
			{ { "size", "Size", "How far the rim reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.95, 0.62 }, { "rim", "Rim height", "How high the rim is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 1.0, 0.8 }, { "floor", "Floor height", "How high the bowl's bottom is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.5, 0.08 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_LAVA_DOME, TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC, "Lava dome", "A steep rounded mound of blocky lava.",
			{ { "size", "Size", "How far the dome reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.2, 0.9, 0.6 }, { "height", "Height", "How high the dome rises, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.72 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_LAVA_FIELD, TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC, "Lava field", "Flat ground covered in lobes of flows with steep fronts.",
			{ { "thickness", "Flow thickness", "How thick each flow is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.02, 0.3, 0.1 }, { "coverage", "Coverage", "How much of the ground the flows cover", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.5 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_VOLCANIC_PLUG, TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC, "Volcanic plug", "A steep tower of hard rock left standing.",
			{ { "size", "Size", "How wide the plug is, of the box's width", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.05, 0.4, 0.17 }, { "height", "Height", "How high it stands, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.75 }, { "talus", "Talus", "How high the apron of fallen rock round it is, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.4, 0.14 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_DUNES, TerrainCategory_t::TERRAIN_CATEGORY_AEOLIAN, "Dune", "Sand ridges across the wind: long gentle slopes, steep lee faces.",
			{ { "spacing", "Ridges", "How many ridges to the feature size", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.5, 6.0, 2.0 }, { "windward", "Windward share", "How much of each ridge is its gentle windward slope; the rest is its steep lee face", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.5, 0.95, 0.78 }, { "height", "Height", "How high the crests rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.6 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_SANDHILL, TerrainCategory_t::TERRAIN_CATEGORY_AEOLIAN, "Sandhill", "Smooth rounded hills of sand.",
			{ { "height", "Height", "How high the hills rise, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 1.0, 0.55 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_DRY_LAKE, TerrainCategory_t::TERRAIN_CATEGORY_AEOLIAN, "Dry lake", "A dead-flat lake bed with gentle shores.",
			{ { "size", "Size", "How far the flat bed reaches toward the box's sides", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.3, 0.95, 0.55 }, { "cracks", "Cracks", "How deep the mud cracks are, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 0.04, 0.01 } },
			false, false },
		{ TerrainKind_t::TERRAIN_KIND_DESERT, TerrainCategory_t::TERRAIN_CATEGORY_AEOLIAN, "Desert", "Stony flats with steep rock outcrops.",
			{ { "outcrops", "Outcrops", "How many rock outcrops there are", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.0, 1.0, 0.45 }, { "outcropHeight", "Outcrop height", "How high they stand, of the box's height", TerrainOptionKind_t::TERRAIN_OPTION_SHARE, 0.1, 0.8, 0.35 } },
			false, false },
	};
	return s_Kinds;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const TerrainOption_t *TerrainKindInfo_t::FindOption( std::string_view szKey ) const
{
	const auto found = std::ranges::find_if( m_Options, [ szKey ]( const TerrainOption_t &option ) { return szKey == option.m_pszKey; } );
	return found != m_Options.end() ? &*found : nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double TerrainOption( const TerrainParams_t &params, std::string_view szKey, double flFallback )
{
	// A control point's own where the ground round it is being worked out.
	if ( t_pLocal && t_pLocal->m_nKind == params.m_nKind )
	{
		const std::vector<TerrainOption_t> &options = TerrainNodeOptions( params.m_nKind );
		for ( std::size_t i = 0; i < options.size() && i < MAX_NODE_OPTIONS; i++ )
			if ( szKey == options[ i ].m_pszKey )
				return t_pLocal->m_Values[ i ];
	}
	const TerrainOption_t *pOption = TerrainKindInfo( params.m_nKind ).FindOption( szKey );
	if ( !pOption )
		return flFallback;
	const auto found = params.m_Options.find( szKey );
	return found != params.m_Options.end() ? std::clamp( found->second, pOption->m_flMin, pOption->m_flMax ) : pOption->m_flDefault;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const TerrainKindInfo_t &TerrainKindInfo( TerrainKind_t nKind )
{
	const std::vector<TerrainKindInfo_t> &kinds = TerrainKinds();
	const auto found = std::ranges::find( kinds, nKind, &TerrainKindInfo_t::m_nKind );
	return found != kinds.end() ? *found : kinds.front();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const char *TerrainCategoryName( TerrainCategory_t nCategory )
{
	switch ( nCategory )
	{
		case TerrainCategory_t::TERRAIN_CATEGORY_MOUNTAINOUS: return "Mountainous";
		case TerrainCategory_t::TERRAIN_CATEGORY_CONTINENTAL_PLAIN: return "Continental plain";
		case TerrainCategory_t::TERRAIN_CATEGORY_FLUVIAL: return "Fluvial";
		case TerrainCategory_t::TERRAIN_CATEGORY_GLACIAL: return "Glacial";
		case TerrainCategory_t::TERRAIN_CATEGORY_COASTAL: return "Oceanic and coastal";
		case TerrainCategory_t::TERRAIN_CATEGORY_VOLCANIC: return "Volcanic";
		case TerrainCategory_t::TERRAIN_CATEGORY_AEOLIAN: return "Aeolian";
	}
	return "";
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<double> TerrainWaterLevel( const TerrainParams_t &params, const Box_t &box )
{
	if ( !TerrainKindInfo( params.m_nKind ).m_bWater || params.m_pHeightmap )
		return std::nullopt;
	const double flWater = TerrainOption( params, "water", 0.25 );
	const Range_t range = RangeOf( params, box );
	return range.m_flFloor + flWater * ( range.m_flTop - range.m_flFloor );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool TerrainSite_t::HasGround() const
{
	return std::ranges::any_of( m_Edges, []( const std::vector<double> &edge ) {
		const auto nFound = std::ranges::count_if( edge, []( double fl ) { return !std::isnan( fl ); } );
		return !edge.empty() && static_cast<std::size_t>( nFound ) * 2 >= edge.size();
	} );
}

//-----------------------------------------------------------------------------
// Purpose: From each point joined to none, in the order they are listed, on through first
//          children (by index); the other children of the points passed start branches, taken
//          after it in the same way.
//-----------------------------------------------------------------------------
std::vector<TerrainChain_t> TerrainControlChains( std::span<const TerrainControlPoint_t> points )
{
	std::vector<std::vector<std::size_t>> children( points.size() );
	std::vector<std::size_t> roots;
	for ( std::size_t n = 0; n < points.size(); n++ )
	{
		if ( const int nParent = TerrainControlParent( points, n ); nParent >= 0 )
			children[ static_cast<std::size_t>( nParent ) ].push_back( n );
		else
			roots.push_back( n );
	}
	std::vector<TerrainChain_t> chains;
	// Paths waiting to be followed: where each starts, and whether from a branch point.
	std::vector<std::pair<std::size_t, std::optional<std::size_t>>> waiting;
	for ( auto it = roots.rbegin(); it != roots.rend(); ++it )
		waiting.emplace_back( *it, std::nullopt );
	while ( !waiting.empty() )
	{
		const auto [ nStart, nFrom ] = waiting.back();
		waiting.pop_back();
		TerrainChain_t chain;
		chain.m_bBranch = nFrom.has_value();
		if ( nFrom )
			chain.m_Points.push_back( *nFrom );
		std::vector<std::pair<std::size_t, std::optional<std::size_t>>> branches;
		for ( std::optional<std::size_t> nAt = nStart; nAt; )
		{
			chain.m_Points.push_back( *nAt );
			const std::vector<std::size_t> &next = children[ *nAt ];
			for ( std::size_t k = 1; k < next.size(); k++ )
				branches.emplace_back( next[ k ], *nAt );
			nAt = next.empty() ? std::nullopt : std::optional<std::size_t>{ next.front() };
		}
		chains.push_back( std::move( chain ) );
		for ( auto it = branches.rbegin(); it != branches.rend(); ++it )
			waiting.push_back( *it );
	}
	// The links: each join once, and none the tree already makes.
	std::vector<std::pair<std::size_t, std::size_t>> joined;
	for ( std::size_t n = 0; n < points.size(); n++ )
	{
		for ( const int nLink : points[ n ].m_Links )
		{
			if ( nLink < 0 || static_cast<std::size_t>( nLink ) >= points.size() || static_cast<std::size_t>( nLink ) == n )
				continue;
			const auto other = static_cast<std::size_t>( nLink );
			if ( TerrainControlParent( points, n ) == nLink || TerrainControlParent( points, other ) == static_cast<int>( n ) )
				continue;
			const std::pair<std::size_t, std::size_t> pair{ std::min( n, other ), std::max( n, other ) };
			if ( std::ranges::find( joined, pair ) != joined.end() )
				continue;
			joined.push_back( pair );
			TerrainChain_t chain;
			chain.m_Points = { n, other };
			chain.m_bBranch = true;
			chain.m_bJoin = true;
			chains.push_back( std::move( chain ) );
		}
	}
	return chains;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Spline_t TerrainChainSpline( std::span<const TerrainControlPoint_t> points, const TerrainChain_t &chain, double flWidth )
{
	Spline_t spline;
	spline.m_flWidth = flWidth;
	for ( std::size_t k = 0; k < chain.m_Points.size(); k++ )
	{
		const TerrainControlPoint_t &point = points[ chain.m_Points[ k ] ];
		const bool bOthers = ( k == 0 && chain.m_bBranch ) || ( k + 1 == chain.m_Points.size() && chain.m_bJoin );
		spline.m_Points.push_back( { point.m_Position, point.m_flWidth, bOthers ? std::nullopt : point.m_Handle } );
	}
	return spline;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
TerrainControl_t TerrainControlFor( TerrainKind_t nKind )
{
	switch ( nKind )
	{
		case TerrainKind_t::TERRAIN_KIND_CAVE:
		case TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM:
		case TerrainKind_t::TERRAIN_KIND_CANYONS:
			return TerrainControl_t::TERRAIN_CONTROL_NETWORK;
		case TerrainKind_t::TERRAIN_KIND_RAVINE:
		case TerrainKind_t::TERRAIN_KIND_RIVER:
		case TerrainKind_t::TERRAIN_KIND_WATERFALL:
		case TerrainKind_t::TERRAIN_KIND_VALLEY:
		case TerrainKind_t::TERRAIN_KIND_RIDGE:
		case TerrainKind_t::TERRAIN_KIND_MOUNTAIN_RANGE:
		case TerrainKind_t::TERRAIN_KIND_ARETE:
		case TerrainKind_t::TERRAIN_KIND_ESKER:
		case TerrainKind_t::TERRAIN_KIND_FJORD:
		case TerrainKind_t::TERRAIN_KIND_GLACIER:
			return TerrainControl_t::TERRAIN_CONTROL_COURSE;
		default:
			return TerrainControl_t::TERRAIN_CONTROL_NONE;
	}
}

//-----------------------------------------------------------------------------
// Purpose: A network's from it built without control points (the canyon system's at the
//          seed's bed height); a cave's tunnel sampled every half a tunnel's width or so (at
//          least every half feature) as bends, and a path landform's path from end to end,
//          each joined to the one before.
//-----------------------------------------------------------------------------
std::vector<TerrainControlPoint_t> TerrainControlPointsFor( const TerrainParams_t &params, const Box_t &box )
{
	const TerrainControl_t nControl = TerrainControlFor( params.m_nKind );
	if ( nControl == TerrainControl_t::TERRAIN_CONTROL_NONE )
		return {};
	TerrainParams_t seed = params;
	seed.m_ControlPoints.clear();
	const Range_t range = RangeOf( params, box );
	if ( params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM )
	{
		std::vector<TerrainControlPoint_t> points = NetworkFor( seed, box ).GetLayout();
		for ( TerrainControlPoint_t &point : points )
			if ( point.m_flWidth > 0.0 )
				point.m_nRole = TerrainRole_t::TERRAIN_ROLE_CHAMBER;
		return points;
	}
	if ( params.m_nKind == TerrainKind_t::TERRAIN_KIND_CANYONS )
	{
		// The basins' heights are the gorges' beds, where the seed has them all.
		std::vector<TerrainControlPoint_t> points = NetworkFor( seed, box ).GetLayout();
		for ( TerrainControlPoint_t &point : points )
		{
			point.m_Position[ 2 ] = range.m_flFloor + 0.06 * ( range.m_flTop - range.m_flFloor );
			point.m_flHeight = 0.0;
			if ( point.m_flWidth > 0.0 )
				point.m_nRole = TerrainRole_t::TERRAIN_ROLE_BASIN;
		}
		return points;
	}
	const PathFrame_t frame = FrameOf( box );
	if ( nControl == TerrainControl_t::TERRAIN_CONTROL_COURSE )
	{
		// The seed's path from end to end of the box, a point every two widths or half a
		// feature (whichever is less), each at the ground's height on the path there.
		const double flStep = std::max( std::min( params.m_flWidth * 2.0, params.m_flFeatureSize * 0.5 ), 64.0 );
		const int nSteps = std::clamp( static_cast<int>( std::ceil( frame.m_flLength / flStep ) ), 2, 48 );
		std::vector<TerrainControlPoint_t> points;
		for ( int n = 0; n <= nSteps; n++ )
		{
			const double flAlong = frame.m_flLength * n / nSteps;
			const double flAcross = PathMiddle( seed, frame, flAlong );
			const double x = box.m_Mins[ 0 ] + ( frame.m_bAlongX ? flAlong : flAcross );
			const double y = box.m_Mins[ 1 ] + ( frame.m_bAlongX ? flAcross : flAlong );
			TerrainControlPoint_t point;
			point.m_Position = { x, y, range.m_flFloor + std::clamp( Shape( seed, box, x, y ), 0.0, 1.0 ) * ( range.m_flTop - range.m_flFloor ) };
			point.m_nParent = n - 1;
			points.push_back( point );
		}
		return points;
	}
	const double flStep = std::max( std::min( params.m_flWidth * 0.75, params.m_flFeatureSize * 0.5 ), 32.0 );
	const int nSteps = std::clamp( static_cast<int>( std::ceil( frame.m_flLength / flStep ) ), 2, 64 );
	std::vector<TerrainControlPoint_t> points;
	for ( int n = 0; n <= nSteps; n++ )
	{
		const double flAlong = frame.m_flLength * n / nSteps;
		const Tube_t tube = TubeAt( seed, box, frame, flAlong );
		TerrainControlPoint_t point;
		const double flAcross = tube.m_flMiddle;
		point.m_Position = { box.m_Mins[ 0 ] + ( frame.m_bAlongX ? flAlong : flAcross ), box.m_Mins[ 1 ] + ( frame.m_bAlongX ? flAcross : flAlong ), tube.m_flCentre - tube.m_flBelow };
		point.m_flHeight = tube.m_flBelow + tube.m_flAbove;
		point.m_nParent = n - 1;
		points.push_back( point );
	}
	return points;
}

//-----------------------------------------------------------------------------
// Purpose: Followed up from the point, a parent chain that comes back round to it is cut
//          where it would.
//-----------------------------------------------------------------------------
int TerrainControlParent( std::span<const TerrainControlPoint_t> points, std::size_t nPoint )
{
	if ( nPoint >= points.size() )
		return -1;
	const int nParent = points[ nPoint ].m_nParent;
	if ( nParent < 0 || static_cast<std::size_t>( nParent ) >= points.size() || static_cast<std::size_t>( nParent ) == nPoint )
		return -1;
	// Up the chain: a circle reaches the point again within as many steps as there are points,
	// and is cut at its lowest numbered point, which keeps no parent.
	std::size_t n = static_cast<std::size_t>( nParent );
	std::size_t nLowest = std::min( nPoint, n );
	for ( std::size_t nSteps = 0; nSteps < points.size(); nSteps++ )
	{
		if ( n == nPoint )
			return nLowest == nPoint ? -1 : nParent;
		const int nUp = points[ n ].m_nParent;
		if ( nUp < 0 || static_cast<std::size_t>( nUp ) >= points.size() || static_cast<std::size_t>( nUp ) == n )
			return nParent;
		n = static_cast<std::size_t>( nUp );
		nLowest = std::min( nLowest, n );
	}
	return nParent;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const TerrainRoleInfo_t &TerrainRoleInfo( TerrainRole_t nRole )
{
	static const std::array<TerrainRoleInfo_t, 14> s_Roles = { {
		{ TerrainRole_t::TERRAIN_ROLE_NONE, "none", "None", "The course or tunnels run on through the point" },
		{ TerrainRole_t::TERRAIN_ROLE_DROP, "drop", "Drop", "The course falls at once from this point's height to the next point's, a plunge pool at its foot" },
		{ TerrainRole_t::TERRAIN_ROLE_POOL, "pool", "Pool", "The course widens to twice its width round the point and deepens" },
		{ TerrainRole_t::TERRAIN_ROLE_RAPID, "rapid", "Rapid", "The course narrows round the point, its bed strewn with rocks" },
		{ TerrainRole_t::TERRAIN_ROLE_PEAK, "peak", "Peak", "The crest rises round the point" },
		{ TerrainRole_t::TERRAIN_ROLE_PASS, "pass", "Pass", "The crest dips and narrows round the point" },
		{ TerrainRole_t::TERRAIN_ROLE_CHAMBER, "chamber", "Chamber", "A chamber, the landform's chamber size and height where the point has no width or height of its own" },
		{ TerrainRole_t::TERRAIN_ROLE_SHAFT, "shaft", "Shaft", "A chimney from the point's floor up to the rock over the cave" },
		{ TerrainRole_t::TERRAIN_ROLE_SQUEEZE, "squeeze", "Squeeze", "The tunnels narrow and lower to under half toward the point" },
		{ TerrainRole_t::TERRAIN_ROLE_BASIN, "basin", "Basin", "A basin, the landform's basin size where the point has no width of its own" },
		{ TerrainRole_t::TERRAIN_ROLE_ENTRANCE, "entrance", "Entrance", "A way in: a tunnel from the point straight out through the box's nearest side, its floor level with the point's" },
		{ TerrainRole_t::TERRAIN_ROLE_SOURCE, "source", "Source", "The course begins at this end, narrowing to a spring or a valley's head; it never runs out of the box here. At a path's end only" },
		{ TerrainRole_t::TERRAIN_ROLE_MOUTH, "mouth", "Mouth", "The course runs on out of the box from this end the way it heads, widening as it goes, however far from a side it is. At a path's end only" },
		{ TerrainRole_t::TERRAIN_ROLE_SPUR, "spur", "Spur end", "The crest ends at this end, falling away to the ground round it; it never runs out of the box here. At a path's end only" },
	} };
	for ( const TerrainRoleInfo_t &info : s_Roles )
		if ( info.m_nRole == nRole )
			return info;
	return s_Roles[ 0 ];
}

//-----------------------------------------------------------------------------
// Purpose: Water courses drop, pool and run in rapids; crests rise to peaks and dip to passes;
//          caves open into chambers and shafts or close into squeezes; the canyon system
//          opens into basins; caves and gorges have entrances, courses' ends a source or a
//          mouth, and crests' a spur's end.
//-----------------------------------------------------------------------------
std::vector<TerrainRoleInfo_t> TerrainRolesFor( TerrainKind_t nKind )
{
	std::vector<TerrainRole_t> roles{ TerrainRole_t::TERRAIN_ROLE_NONE };
	switch ( nKind )
	{
		case TerrainKind_t::TERRAIN_KIND_RIVER:
		case TerrainKind_t::TERRAIN_KIND_WATERFALL:
		case TerrainKind_t::TERRAIN_KIND_RAVINE:
		case TerrainKind_t::TERRAIN_KIND_VALLEY:
		case TerrainKind_t::TERRAIN_KIND_FJORD:
		case TerrainKind_t::TERRAIN_KIND_GLACIER:
			roles.insert( roles.end(), { TerrainRole_t::TERRAIN_ROLE_DROP, TerrainRole_t::TERRAIN_ROLE_POOL, TerrainRole_t::TERRAIN_ROLE_RAPID, TerrainRole_t::TERRAIN_ROLE_SOURCE, TerrainRole_t::TERRAIN_ROLE_MOUTH } );
			break;
		case TerrainKind_t::TERRAIN_KIND_RIDGE:
		case TerrainKind_t::TERRAIN_KIND_MOUNTAIN_RANGE:
		case TerrainKind_t::TERRAIN_KIND_ARETE:
		case TerrainKind_t::TERRAIN_KIND_ESKER:
			roles.insert( roles.end(), { TerrainRole_t::TERRAIN_ROLE_PEAK, TerrainRole_t::TERRAIN_ROLE_PASS, TerrainRole_t::TERRAIN_ROLE_SPUR } );
			break;
		case TerrainKind_t::TERRAIN_KIND_CAVE:
		case TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM:
			roles.insert( roles.end(), { TerrainRole_t::TERRAIN_ROLE_CHAMBER, TerrainRole_t::TERRAIN_ROLE_SHAFT, TerrainRole_t::TERRAIN_ROLE_SQUEEZE, TerrainRole_t::TERRAIN_ROLE_ENTRANCE } );
			break;
		case TerrainKind_t::TERRAIN_KIND_CANYONS: roles.insert( roles.end(), { TerrainRole_t::TERRAIN_ROLE_BASIN, TerrainRole_t::TERRAIN_ROLE_ENTRANCE } ); break;
		default: break;
	}
	std::vector<TerrainRoleInfo_t> infos;
	for ( const TerrainRole_t nRole : roles )
		infos.push_back( TerrainRoleInfo( nRole ) );
	return infos;
}

//-----------------------------------------------------------------------------
// Purpose: Worked out once for every kind from TerrainKinds(): those that set the whole (the
//          width, which a point has its own of; levels; the water) or only lay out the seed's
//          network or path are left out.
//-----------------------------------------------------------------------------
const std::vector<TerrainOption_t> &TerrainNodeOptions( TerrainKind_t nKind )
{
	static const std::map<TerrainKind_t, std::vector<TerrainOption_t>> s_Options = [] {
		static constexpr std::array<std::string_view, 10> WHOLE = { "width", "levels", "water", "at", "chamberSize", "chamberHeight", "chamberSpacing", "loops", "wander", "chambers" };
		std::map<TerrainKind_t, std::vector<TerrainOption_t>> options;
		for ( const TerrainKindInfo_t &info : TerrainKinds() )
		{
			std::vector<TerrainOption_t> &own = options[ info.m_nKind ];
			if ( TerrainControlFor( info.m_nKind ) == TerrainControl_t::TERRAIN_CONTROL_NONE )
				continue;
			for ( const TerrainOption_t &option : info.m_Options )
				if ( std::ranges::find( WHOLE, std::string_view{ option.m_pszKey } ) == WHOLE.end() && own.size() + 1 < MAX_NODE_OPTIONS )
					own.push_back( option );
			own.push_back( { "roughness", "Roughness", "How rough the ground is here: each finer layer of noise this strong next to the one before", TerrainOptionKind_t::TERRAIN_OPTION_NUMBER, 0.0, 1.0, 0.5 } );
		}
		return options;
	}();
	static const std::vector<TerrainOption_t> s_None;
	const auto found = s_Options.find( nKind );
	return found != s_Options.end() ? found->second : s_None;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool TerrainPointsJoined( std::span<const TerrainControlPoint_t> points, std::size_t a, std::size_t b )
{
	if ( a >= points.size() || b >= points.size() || a == b )
		return false;
	const auto links = [ & ]( std::size_t from, std::size_t to ) { return std::ranges::find( points[ from ].m_Links, static_cast<int>( to ) ) != points[ from ].m_Links.end(); };
	return TerrainControlParent( points, a ) == static_cast<int>( b ) || TerrainControlParent( points, b ) == static_cast<int>( a ) || links( a, b ) || links( b, a );
}

//-----------------------------------------------------------------------------
// Purpose: A parent is taken only where it closes no circle (a circle's join would be cut
//          where TerrainControlParent cuts it, so it is a link instead).
//-----------------------------------------------------------------------------
void ToggleTerrainJoin( std::vector<TerrainControlPoint_t> &points, std::size_t a, std::size_t b )
{
	if ( a >= points.size() || b >= points.size() || a == b )
		return;
	const int nA = static_cast<int>( a ), nB = static_cast<int>( b );
	if ( TerrainPointsJoined( points, a, b ) )
	{
		if ( TerrainControlParent( points, a ) == nB )
			points[ a ].m_nParent = -1;
		if ( TerrainControlParent( points, b ) == nA )
			points[ b ].m_nParent = -1;
		std::erase( points[ a ].m_Links, nB );
		std::erase( points[ b ].m_Links, nA );
		return;
	}
	// Whether from's line of parents reaches to: a parent to would close a circle there.
	const auto reaches = [ & ]( std::size_t from, std::size_t to ) {
		for ( int n = static_cast<int>( from ), nSteps = 0; n >= 0 && nSteps <= static_cast<int>( points.size() ); n = TerrainControlParent( points, static_cast<std::size_t>( n ) ), nSteps++ )
			if ( n == static_cast<int>( to ) )
				return true;
		return false;
	};
	if ( TerrainControlParent( points, a ) < 0 && !reaches( b, a ) )
		points[ a ].m_nParent = nB;
	else if ( TerrainControlParent( points, b ) < 0 && !reaches( a, b ) )
		points[ b ].m_nParent = nA;
	else
		points[ a ].m_Links.push_back( nB );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void RemoveTerrainControlPoints( std::vector<TerrainControlPoint_t> &points, std::vector<std::size_t> removed )
{
	std::vector<bool> gone( points.size(), false );
	for ( const std::size_t i : removed )
		if ( i < gone.size() )
			gone[ i ] = true;
	const auto keptParent = [ & ]( int nParent ) {
		// Bounded by the number of points, in case of a circle.
		for ( std::size_t nSteps = 0; nParent >= 0 && static_cast<std::size_t>( nParent ) < gone.size() && gone[ static_cast<std::size_t>( nParent ) ] && nSteps <= gone.size(); nSteps++ )
			nParent = points[ static_cast<std::size_t>( nParent ) ].m_nParent;
		return nParent >= 0 && static_cast<std::size_t>( nParent ) < gone.size() && !gone[ static_cast<std::size_t>( nParent ) ] ? nParent : -1;
	};
	std::vector<int> newIndex( gone.size(), -1 );
	int nNext = 0;
	for ( std::size_t i = 0; i < gone.size(); i++ )
		if ( !gone[ i ] )
			newIndex[ i ] = nNext++;
	std::vector<TerrainControlPoint_t> kept;
	for ( std::size_t i = 0; i < gone.size(); i++ )
	{
		if ( gone[ i ] )
			continue;
		TerrainControlPoint_t point = points[ i ];
		const int nParent = keptParent( point.m_nParent );
		point.m_nParent = nParent >= 0 ? newIndex[ static_cast<std::size_t>( nParent ) ] : -1;
		std::vector<int> links;
		for ( const int nLink : point.m_Links )
			if ( nLink >= 0 && static_cast<std::size_t>( nLink ) < gone.size() && !gone[ static_cast<std::size_t>( nLink ) ] )
				links.push_back( newIndex[ static_cast<std::size_t>( nLink ) ] );
		point.m_Links = std::move( links );
		kept.push_back( std::move( point ) );
	}
	points = std::move( kept );
}

//-----------------------------------------------------------------------------
// Purpose: A kind's name in a "vomit_terrain" block (and the panel's saved state): the enum's,
//          which stays when the panel's name for it changes.
//-----------------------------------------------------------------------------
const char *TerrainKindKey( TerrainKind_t nKind )
{
	switch ( nKind )
	{
		case TerrainKind_t::TERRAIN_KIND_ALLUVIAL_FAN: return "alluvial_fan";
		case TerrainKind_t::TERRAIN_KIND_ARETE: return "arete";
		case TerrainKind_t::TERRAIN_KIND_ATOLL: return "atoll";
		case TerrainKind_t::TERRAIN_KIND_BAY: return "bay";
		case TerrainKind_t::TERRAIN_KIND_BUTTE: return "butte";
		case TerrainKind_t::TERRAIN_KIND_CALDERA: return "caldera";
		case TerrainKind_t::TERRAIN_KIND_CANYONS: return "canyons";
		case TerrainKind_t::TERRAIN_KIND_CAVE: return "cave";
		case TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM: return "cave_system";
		case TerrainKind_t::TERRAIN_KIND_CIRQUE: return "cirque";
		case TerrainKind_t::TERRAIN_KIND_COAST: return "coast";
		case TerrainKind_t::TERRAIN_KIND_CRATER: return "crater";
		case TerrainKind_t::TERRAIN_KIND_DESERT: return "desert";
		case TerrainKind_t::TERRAIN_KIND_DRY_LAKE: return "dry_lake";
		case TerrainKind_t::TERRAIN_KIND_DUNES: return "dunes";
		case TerrainKind_t::TERRAIN_KIND_ESKER: return "esker";
		case TerrainKind_t::TERRAIN_KIND_FJORD: return "fjord";
		case TerrainKind_t::TERRAIN_KIND_GLACIER: return "glacier";
		case TerrainKind_t::TERRAIN_KIND_HILLS: return "hills";
		case TerrainKind_t::TERRAIN_KIND_ICE_FIELD: return "ice_field";
		case TerrainKind_t::TERRAIN_KIND_ICE_SHEET: return "ice_sheet";
		case TerrainKind_t::TERRAIN_KIND_ISLAND: return "island";
		case TerrainKind_t::TERRAIN_KIND_ISTHMUS: return "isthmus";
		case TerrainKind_t::TERRAIN_KIND_LAKE: return "lake";
		case TerrainKind_t::TERRAIN_KIND_LAVA_DOME: return "lava_dome";
		case TerrainKind_t::TERRAIN_KIND_LAVA_FIELD: return "lava_field";
		case TerrainKind_t::TERRAIN_KIND_MEANDER: return "meander";
		case TerrainKind_t::TERRAIN_KIND_MESAS: return "mesas";
		case TerrainKind_t::TERRAIN_KIND_MOUNTAIN_RANGE: return "mountain_range";
		case TerrainKind_t::TERRAIN_KIND_MOUNTAINS: return "mountains";
		case TerrainKind_t::TERRAIN_KIND_PENINSULA: return "peninsula";
		case TerrainKind_t::TERRAIN_KIND_PLAIN: return "plain";
		case TerrainKind_t::TERRAIN_KIND_PLATEAU: return "plateau";
		case TerrainKind_t::TERRAIN_KIND_RAVINE: return "ravine";
		case TerrainKind_t::TERRAIN_KIND_RIDGE: return "ridge";
		case TerrainKind_t::TERRAIN_KIND_RIVER: return "river";
		case TerrainKind_t::TERRAIN_KIND_SADDLE: return "saddle";
		case TerrainKind_t::TERRAIN_KIND_SANDHILL: return "sandhill";
		case TerrainKind_t::TERRAIN_KIND_STEPPE: return "steppe";
		case TerrainKind_t::TERRAIN_KIND_TUNDRA: return "tundra";
		case TerrainKind_t::TERRAIN_KIND_VALLEY: return "valley";
		case TerrainKind_t::TERRAIN_KIND_VOLCANIC_PLUG: return "volcanic_plug";
		case TerrainKind_t::TERRAIN_KIND_VOLCANO: return "volcano";
		case TerrainKind_t::TERRAIN_KIND_WATERFALL: return "waterfall";
	}
	return "hills";
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<TerrainKind_t> TerrainKindFromKey( std::string_view szKey )
{
	for ( const TerrainKindInfo_t &info : TerrainKinds() )
		if ( szKey == TerrainKindKey( info.m_nKind ) )
			return info.m_nKind;
	return std::nullopt;
}

namespace
{

const std::array<const char *, 4> EDGE_KEYS = { "none", "rise", "fall", "meet" };

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const char *TerrainEdgeKey( TerrainEdge_t nEdge )
{
	const auto n = static_cast<std::size_t>( nEdge );
	return n < EDGE_KEYS.size() ? EDGE_KEYS[ n ] : EDGE_KEYS[ 0 ];
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<TerrainEdge_t> TerrainEdgeFromKey( std::string_view szKey )
{
	for ( std::size_t n = 0; n < EDGE_KEYS.size(); n++ )
		if ( szKey == EDGE_KEYS[ n ] )
			return static_cast<TerrainEdge_t>( n );
	return std::nullopt;
}

namespace
{

//-----------------------------------------------------------------------------
// Purpose: The words of a value, split at spaces.
//-----------------------------------------------------------------------------
std::vector<std::string_view> Words( std::string_view szText )
{
	std::vector<std::string_view> words;
	std::size_t nAt = 0;
	while ( nAt < szText.size() )
	{
		const std::size_t nEnd = std::min( szText.find( ' ', nAt ), szText.size() );
		if ( nEnd > nAt )
			words.push_back( szText.substr( nAt, nEnd - nAt ) );
		nAt = nEnd + 1;
	}
	return words;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double Number( std::string_view szText, double flDefault )
{
	return vt::ParseNumber<double>( szText ).value_or( flDefault );
}

//-----------------------------------------------------------------------------
// Purpose: The shortest text that reads back as the same number: the terrain made again from
//          its keys must be the one made (FormatNumber rounds as Hammer's text does, and a
//          point's floor from the ground below it, 65.7808..., came back a step off).
//-----------------------------------------------------------------------------
std::string Exact( double flValue )
{
	std::array<char, 32> text{};
	const auto result = std::to_chars( text.data(), text.data() + text.size(), flValue );
	return std::string( text.data(), result.ptr );
}

//-----------------------------------------------------------------------------
// Purpose: "x y z", each exactly.
//-----------------------------------------------------------------------------
std::string ExactPoint( const Point_t &p )
{
	return Exact( p[ 0 ] ) + " " + Exact( p[ 1 ] ) + " " + Exact( p[ 2 ] );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Each point one key: "x y z width height parent", then "handle hx hy", "role key",
//          "links a,b" and "set key=value,key=value" where it has them.
//-----------------------------------------------------------------------------
std::vector<std::pair<std::string, std::string>> TerrainKeys( const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces )
{
	std::vector<std::pair<std::string, std::string>> keys;
	const auto add = [ & ]( const char *pszKey, std::string szValue ) { keys.emplace_back( pszKey, std::move( szValue ) ); };
	const auto flag = []( bool b ) { return std::string{ b ? "1" : "0" }; };
	add( "kind", TerrainKindKey( params.m_nKind ) );
	add( "box", ExactPoint( box.m_Mins ) + " " + ExactPoint( box.m_Maxs ) );
	add( "edge", EDGE_KEYS[ static_cast<std::size_t>( params.m_nEdge ) ] );
	add( "seed", std::to_string( params.m_nSeed ) );
	add( "tile", Exact( params.m_flTileSize ) );
	add( "power", std::to_string( params.m_nPower ) );
	add( "thickness", Exact( params.m_flThickness ) );
	add( "feature", Exact( params.m_flFeatureSize ) );
	add( "octaves", std::to_string( params.m_nOctaves ) );
	add( "roughness", Exact( params.m_flRoughness ) );
	add( "width", Exact( params.m_flWidth ) );
	add( "levels", std::to_string( params.m_nTerraces ) );
	add( "slopealpha", flag( params.m_bSlopeAlpha ) );
	add( "openends", flag( params.m_bOpenEnds ) );
	add( "cavewalls", flag( params.m_bCaveWalls ) );
	add( "eventexture", flag( params.m_bEvenTexture ) );
	add( "winding", Exact( params.m_flControlWinding ) );
	if ( !params.m_szHeightmap.empty() )
		add( "heightmap", params.m_szHeightmap );
	for ( const auto &[ szKey, flValue ] : params.m_Options )
		add( "option", szKey + " " + Exact( flValue ) );
	add( "material", std::string{ faces.m_szMaterial } );
	add( "texturescale", Exact( faces.m_flTextureScale ) );
	add( "lightmapscale", std::to_string( faces.m_nLightmapScale ) );
	for ( const TerrainControlPoint_t &point : params.m_ControlPoints )
	{
		std::string szPoint = ExactPoint( point.m_Position ) + " " + Exact( point.m_flWidth ) + " " + Exact( point.m_flHeight ) + " " + std::to_string( point.m_nParent );
		if ( point.m_Handle )
			szPoint += " handle " + Exact( ( *point.m_Handle )[ 0 ] ) + " " + Exact( ( *point.m_Handle )[ 1 ] );
		if ( point.m_nRole != TerrainRole_t::TERRAIN_ROLE_NONE )
			szPoint += std::string{ " role " } + TerrainRoleInfo( point.m_nRole ).m_pszKey;
		if ( !point.m_Links.empty() )
		{
			szPoint += " links ";
			for ( std::size_t i = 0; i < point.m_Links.size(); i++ )
				szPoint += ( i ? "," : "" ) + std::to_string( point.m_Links[ i ] );
		}
		if ( !point.m_Options.empty() )
		{
			szPoint += " set ";
			bool bFirst = true;
			for ( const auto &[ szKey, flValue ] : point.m_Options )
			{
				szPoint += ( bFirst ? "" : "," ) + szKey + "=" + Exact( flValue );
				bFirst = false;
			}
		}
		add( "point", std::move( szPoint ) );
	}
	return keys;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<TerrainMade_t> TerrainFromKeys( std::span<const std::pair<std::string, std::string>> keys )
{
	TerrainMade_t made;
	TerrainParams_t &params = made.m_Params;
	bool bKind = false;
	bool bBox = false;
	for ( const auto &[ szKey, szValue ] : keys )
	{
		const std::vector<std::string_view> words = Words( szValue );
		if ( szKey == "kind" )
		{
			for ( const TerrainKindInfo_t &info : TerrainKinds() )
				if ( szValue == TerrainKindKey( info.m_nKind ) )
					params.m_nKind = info.m_nKind, bKind = true;
		}
		else if ( szKey == "box" && words.size() == 6 )
		{
			for ( std::size_t i = 0; i < 3; i++ )
			{
				made.m_Box.m_Mins[ i ] = Number( words[ i ], 0.0 );
				made.m_Box.m_Maxs[ i ] = Number( words[ i + 3 ], 0.0 );
			}
			bBox = true;
		}
		else if ( szKey == "edge" )
		{
			for ( std::size_t i = 0; i < EDGE_KEYS.size(); i++ )
				if ( szValue == EDGE_KEYS[ i ] )
					params.m_nEdge = static_cast<TerrainEdge_t>( i );
		}
		else if ( szKey == "seed" )
			params.m_nSeed = vt::ParseNumber<std::uint32_t>( szValue ).value_or( params.m_nSeed );
		else if ( szKey == "tile" )
			params.m_flTileSize = Number( szValue, params.m_flTileSize );
		else if ( szKey == "power" )
			params.m_nPower = vt::ParseNumber<int>( szValue ).value_or( params.m_nPower );
		else if ( szKey == "thickness" )
			params.m_flThickness = Number( szValue, params.m_flThickness );
		else if ( szKey == "feature" )
			params.m_flFeatureSize = Number( szValue, params.m_flFeatureSize );
		else if ( szKey == "octaves" )
			params.m_nOctaves = vt::ParseNumber<int>( szValue ).value_or( params.m_nOctaves );
		else if ( szKey == "roughness" )
			params.m_flRoughness = Number( szValue, params.m_flRoughness );
		else if ( szKey == "width" )
			params.m_flWidth = Number( szValue, params.m_flWidth );
		else if ( szKey == "levels" )
			params.m_nTerraces = vt::ParseNumber<int>( szValue ).value_or( params.m_nTerraces );
		else if ( szKey == "slopealpha" )
			params.m_bSlopeAlpha = szValue != "0";
		else if ( szKey == "openends" )
			params.m_bOpenEnds = szValue != "0";
		else if ( szKey == "cavewalls" )
			params.m_bCaveWalls = szValue != "0";
		else if ( szKey == "eventexture" )
			params.m_bEvenTexture = szValue != "0";
		else if ( szKey == "winding" )
			params.m_flControlWinding = Number( szValue, params.m_flControlWinding );
		else if ( szKey == "heightmap" )
			params.m_szHeightmap = szValue; // the panel reads the picture when it takes the terrain up
		else if ( szKey == "option" && words.size() == 2 )
			params.m_Options[ std::string{ words[ 0 ] } ] = Number( words[ 1 ], 0.0 );
		else if ( szKey == "material" )
			made.m_szMaterial = szValue;
		else if ( szKey == "texturescale" )
			made.m_flTextureScale = Number( szValue, made.m_flTextureScale );
		else if ( szKey == "lightmapscale" )
			made.m_nLightmapScale = vt::ParseNumber<int>( szValue ).value_or( made.m_nLightmapScale );
		else if ( szKey == "point" && words.size() >= 6 )
		{
			TerrainControlPoint_t point;
			point.m_Position = { Number( words[ 0 ], 0.0 ), Number( words[ 1 ], 0.0 ), Number( words[ 2 ], 0.0 ) };
			point.m_flWidth = Number( words[ 3 ], 0.0 );
			point.m_flHeight = Number( words[ 4 ], 0.0 );
			point.m_nParent = vt::ParseNumber<int>( words[ 5 ] ).value_or( -1 );
			for ( std::size_t i = 6; i < words.size(); i++ )
			{
				if ( words[ i ] == "handle" && i + 2 < words.size() )
				{
					point.m_Handle = Point_t{ Number( words[ i + 1 ], 0.0 ), Number( words[ i + 2 ], 0.0 ), 0.0 };
					i += 2;
				}
				else if ( words[ i ] == "role" && i + 1 < words.size() )
				{
					for ( const TerrainRoleInfo_t &role : TerrainRolesFor( params.m_nKind ) )
						if ( words[ i + 1 ] == role.m_pszKey )
							point.m_nRole = role.m_nRole;
					i++;
				}
				else if ( words[ i ] == "links" && i + 1 < words.size() )
				{
					for ( std::string_view szRest = words[ ++i ]; !szRest.empty(); )
					{
						const std::size_t nComma = std::min( szRest.find( ',' ), szRest.size() );
						if ( const auto nLink = vt::ParseNumber<int>( szRest.substr( 0, nComma ) ) )
							point.m_Links.push_back( *nLink );
						szRest = nComma < szRest.size() ? szRest.substr( nComma + 1 ) : std::string_view{};
					}
				}
				else if ( words[ i ] == "set" && i + 1 < words.size() )
				{
					for ( std::string_view szRest = words[ ++i ]; !szRest.empty(); )
					{
						const std::size_t nComma = std::min( szRest.find( ',' ), szRest.size() );
						const std::string_view szPair = szRest.substr( 0, nComma );
						if ( const std::size_t nEquals = szPair.find( '=' ); nEquals != std::string_view::npos )
							point.m_Options[ std::string{ szPair.substr( 0, nEquals ) } ] = Number( szPair.substr( nEquals + 1 ), 0.0 );
						szRest = nComma < szRest.size() ? szRest.substr( nComma + 1 ) : std::string_view{};
					}
				}
			}
			params.m_ControlPoints.push_back( std::move( point ) );
		}
	}
	if ( !bKind || !bBox )
		return std::nullopt;
	return made;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const TerrainRecord_t *FindTerrain( const CMap &map, int nId )
{
	const auto found = std::ranges::find( map.m_Terrains, nId, &TerrainRecord_t::m_nId );
	return found == map.m_Terrains.end() ? nullptr : &*found;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const TerrainRecord_t *TerrainOfSolid( const CMap &map, int nSolidId )
{
	for ( const TerrainRecord_t &terrain : map.m_Terrains )
		if ( std::ranges::find( terrain.m_Pieces, nSolidId ) != terrain.m_Pieces.end() )
			return &terrain;
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: The pieces in one group (the terrain's own when it is still there, else a new one
//          numbered past every object, as AddObjects numbers them); the pieces made before
//          deleted when they are still there.
//-----------------------------------------------------------------------------
std::optional<MapEdit_t> AddTerrain( const CScene &scene, const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces, std::vector<std::uint32_t> *pAdded, std::string *pError, int nReplace, int *pId )
{
	std::vector<Solid_t> solids = GenerateTerrain( scene.m_Map, box, params, faces, pError );
	if ( solids.empty() )
		return std::nullopt;
	MapEdit_t edit = AddObjects( scene, std::move( solids ), {}, pAdded );
	std::vector<TerrainRecord_t> terrains = scene.m_Map.m_Terrains;
	auto found = nReplace != 0 ? std::ranges::find( terrains, nReplace, &TerrainRecord_t::m_nId ) : terrains.end();
	TerrainRecord_t record;
	if ( found != terrains.end() )
		record = *found;
	else
	{
		for ( const TerrainRecord_t &terrain : terrains )
			record.m_nId = std::max( record.m_nId, terrain.m_nId );
		record.m_nId++;
	}
	record.m_Keys = TerrainKeys( box, params, faces );
	const std::vector<int> before = record.m_Pieces;
	record.m_Pieces.clear();
	for ( const auto &[ nIndex, solid ] : edit.m_Solids )
		record.m_Pieces.push_back( solid.m_nId );
	if ( record.m_Pieces.size() > 1 )
	{
		if ( record.m_nGroup == 0 || std::ranges::find( scene.m_Map.m_Groups, record.m_nGroup, &Group_t::m_nId ) == scene.m_Map.m_Groups.end() )
		{
			int nId = scene.m_nNextObjectId;
			for ( const auto &[ nIndex, solid ] : edit.m_Solids )
				nId = std::max( nId, solid.m_nId + 1 );
			Group_t group;
			group.m_nId = nId;
			group.m_Editor.m_Color = { 220, 220, 220 };
			group.m_Editor.m_bHasColor = true;
			edit.m_Groups.push_back( group );
			record.m_nGroup = nId;
		}
		for ( auto &[ nIndex, solid ] : edit.m_Solids )
		{
			solid.m_Editor.m_nGroup = record.m_nGroup;
			solid.m_Editor.m_bChanged = true;
		}
	}
	if ( found != terrains.end() )
	{
		std::unordered_map<int, std::uint32_t> byId;
		for ( std::uint32_t i = 0; i < scene.m_Map.m_Solids.size(); i++ )
			if ( !scene.m_Map.m_Solids[ i ].m_bDeleted )
				byId[ scene.m_Map.m_Solids[ i ].m_nId ] = i;
		std::vector<std::pair<std::uint32_t, Solid_t>> deletions;
		for ( const int nId : before )
		{
			if ( const auto solid = byId.find( nId ); solid != byId.end() )
			{
				Solid_t gone = scene.m_Map.m_Solids[ solid->second ];
				gone.m_bDeleted = true;
				deletions.emplace_back( solid->second, std::move( gone ) );
			}
		}
		edit.m_Solids.insert( edit.m_Solids.begin(), std::make_move_iterator( deletions.begin() ), std::make_move_iterator( deletions.end() ) );
		*found = record;
	}
	else
		terrains.push_back( record );
	if ( pId )
		*pId = record.m_nId;
	edit.m_Terrains = std::move( terrains );
	return edit;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t TerrainPoint( const TerrainParams_t &params, const Box_t &box, double x, double y, bool bCeiling )
{
	// A cave laid through control points is a network of them, whichever kind it is.
	if ( params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE && params.m_ControlPoints.empty() )
		return CavePoint( params, box, x, y, bCeiling );
	if ( IsCaveKind( params.m_nKind ) )
		return CaveSystemPoint( params, box, x, y, bCeiling );
	const Range_t range = RangeOf( params, box );
	return { x, y, range.m_flFloor + Ground( params, box, x, y ) * ( range.m_flTop - range.m_flFloor ) };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double TerrainHeight( const TerrainParams_t &params, const Box_t &box, double x, double y )
{
	return TerrainPoint( params, box, x, y )[ 2 ];
}

//-----------------------------------------------------------------------------
// Purpose: Most of the room between the brushes, but no taller than it is wide (and some 80
//          units at least where there is room: a player is 72 tall).
//-----------------------------------------------------------------------------
double TunnelHeight( const TerrainParams_t &params, const Box_t &box )
{
	const double flRoom = std::max( box.m_Maxs[ 2 ] - box.m_Mins[ 2 ] - 2.0 * params.m_flThickness, 0.0 );
	return std::min( flRoom * TerrainOption( params, "headroom", 0.85 ), std::max( params.m_flWidth * 0.9, 80.0 ) );
}

//-----------------------------------------------------------------------------
// Purpose: The box's size against the brushes' thickness, and the tiles it splits into.
//-----------------------------------------------------------------------------
std::string TerrainProblem( const Box_t &box, const TerrainParams_t &params, std::size_t *pDisplacements )
{
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	const bool bCave = IsCaveKind( params.m_nKind );
	const auto [ nX, nY ] = TileCounts( box, params.m_flTileSize );
	const std::size_t nCount = nX * nY * ( bCave ? 2 : 1 ) + ( bCave && params.m_bCaveWalls ? ( nX + nY ) * 4 : 0 );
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
	const bool bCave = IsCaveKind( params.m_nKind );
	const auto [ nX, nY ] = TileCounts( box, params.m_flTileSize );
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
	// Every tile's flat points along each axis: its edges, evenly between.
	const std::size_t nPer = std::size_t{ 1 } << std::clamp( params.m_nPower, 2, 4 );
	const auto points = [ nPer ]( const std::vector<double> &tiles ) {
		std::vector<double> out;
		for ( std::size_t i = 0; i + 1 < tiles.size(); i++ )
			for ( std::size_t k = 0; k < nPer; k++ )
				out.push_back( std::lerp( tiles[ i ], tiles[ i + 1 ], static_cast<double>( k ) / static_cast<double>( nPer ) ) );
		out.push_back( tiles.back() );
		return out;
	};
	const CTerrainLayout layout( params, box, points( xs ), points( ys ) );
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
	const double flFloor = box.m_Mins[ 2 ] + params.m_flThickness;
	const double flCeiling = box.m_Maxs[ 2 ] - params.m_flThickness;
	std::vector<Solid_t> solids;
	for ( std::size_t j = 0; j < nY; j++ )
	{
		for ( std::size_t i = 0; i < nX; i++ )
		{
			Solid_t floor = MakeBlock( map, Box_t{ { xs[ i ], ys[ j ], box.m_Mins[ 2 ] }, { xs[ i + 1 ], ys[ j + 1 ], flFloor } }, faces );
			if ( !Displace( floor, Point_t{ 0, 0, 1 }, params, [ & ]( const Point_t &p ) { return layout.At( p[ 0 ], p[ 1 ], false ); } ) )
				return fail( "A tile's displacement couldn't be made." );
			nodrawExcept( floor );
			solids.push_back( std::move( floor ) );
			if ( bCave )
			{
				Solid_t ceiling = MakeBlock( map, Box_t{ { xs[ i ], ys[ j ], flCeiling }, { xs[ i + 1 ], ys[ j + 1 ], box.m_Maxs[ 2 ] } }, faces );
				if ( !Displace( ceiling, Point_t{ 0, 0, -1 }, params, [ & ]( const Point_t &p ) { return layout.At( p[ 0 ], p[ 1 ], true ); } ) )
					return fail( "A tile's displacement couldn't be made." );
				nodrawExcept( ceiling );
				solids.push_back( std::move( ceiling ) );
			}
		}
	}
	if ( bCave && params.m_bCaveWalls )
	{
		// Walls round the box facing out of it, a lower one up to the floor's edge and an upper one
		// down from the ceiling's: where the rock is closed they meet, and where a tunnel runs out
		// they leave its opening. They face out because they are only ever seen from outside the
		// box, at a tunnel's mouth; inside, behind them, is rock. Their slabs lie just inside the
		// box, behind them; a brush with a displacement blocks neither players nor sight, so the
		// slabs don't shut the openings.
		const double flMiddle = ( box.m_Mins[ 2 ] + box.m_Maxs[ 2 ] ) * 0.5;
		const double flThick = params.m_flThickness;
		for ( int nSide = 0; nSide < 4; nSide++ )
		{
			const bool bAlongX = nSide < 2; // the sides at the least and greatest y run along x
			const int nAxis = bAlongX ? 1 : 0;
			const bool bMax = nSide % 2 == 1;
			const double flPlane = bMax ? box.m_Maxs[ nAxis ] : box.m_Mins[ nAxis ];
			const std::vector<double> &edges = bAlongX ? xs : ys;
			Point_t outward{};
			outward[ nAxis ] = bMax ? 1.0 : -1.0;
			for ( std::size_t i = 0; i + 1 < edges.size(); i++ )
			{
				for ( const bool bUpper : { false, true } )
				{
					Box_t slab;
					slab.m_Mins[ 2 ] = bUpper ? flMiddle : box.m_Mins[ 2 ];
					slab.m_Maxs[ 2 ] = bUpper ? box.m_Maxs[ 2 ] : flMiddle;
					slab.m_Mins[ 1 - nAxis ] = edges[ i ];
					slab.m_Maxs[ 1 - nAxis ] = edges[ i + 1 ];
					slab.m_Mins[ nAxis ] = bMax ? flPlane - flThick : flPlane;
					slab.m_Maxs[ nAxis ] = bMax ? flPlane : flPlane + flThick;
					Solid_t wall = MakeBlock( map, slab, faces );
					const auto point = [ & ]( const Point_t &p ) {
						Point_t edge = p;
						edge[ nAxis ] = flPlane;
						const Point_t rim = layout.At( edge[ 0 ], edge[ 1 ], bUpper );
						const Point_t end{ rim[ 0 ], rim[ 1 ], bUpper ? box.m_Maxs[ 2 ] : box.m_Mins[ 2 ] };
						const double t = std::clamp( bUpper ? ( p[ 2 ] - flMiddle ) / std::max( box.m_Maxs[ 2 ] - flMiddle, 1.0 ) : ( p[ 2 ] - box.m_Mins[ 2 ] ) / std::max( flMiddle - box.m_Mins[ 2 ], 1.0 ), 0.0, 1.0 );
						return bUpper ? Add( rim, Scale( Subtract( end, rim ), t ) ) : Add( end, Scale( Subtract( rim, end ), t ) );
					};
					if ( !Displace( wall, outward, params, point ) )
						return fail( "A wall's displacement couldn't be made." );
					nodrawExcept( wall );
					solids.push_back( std::move( wall ) );
				}
			}
		}
	}
	return solids;
}

//-----------------------------------------------------------------------------
// Purpose: The displacements' own points where there are few enough of them, else an even grid
//          over the box.
//-----------------------------------------------------------------------------
std::vector<std::pair<Point_t, Point_t>> TerrainWireframe( const TerrainParams_t &params, const Box_t &box, int nCells )
{
	std::vector<std::pair<Point_t, Point_t>> lines;
	if ( !TerrainProblem( box, params ).empty() )
		return lines;
	const auto [ nTilesX, nTilesY ] = TileCounts( box, params.m_flTileSize );
	const std::size_t nPer = std::size_t{ 1 } << std::clamp( params.m_nPower, 2, 4 );
	const std::size_t nCellsX = std::clamp<std::size_t>( nTilesX * nPer, 1, static_cast<std::size_t>( std::max( nCells, 1 ) ) );
	const std::size_t nCellsY = std::clamp<std::size_t>( nTilesY * nPer, 1, static_cast<std::size_t>( std::max( nCells, 1 ) ) );
	const bool bCave = IsCaveKind( params.m_nKind );
	std::vector<double> xs( nCellsX + 1 );
	std::vector<double> ys( nCellsY + 1 );
	for ( std::size_t i = 0; i <= nCellsX; i++ )
		xs[ i ] = std::lerp( box.m_Mins[ 0 ], box.m_Maxs[ 0 ], static_cast<double>( i ) / static_cast<double>( nCellsX ) );
	for ( std::size_t j = 0; j <= nCellsY; j++ )
		ys[ j ] = std::lerp( box.m_Mins[ 1 ], box.m_Maxs[ 1 ], static_cast<double>( j ) / static_cast<double>( nCellsY ) );
	const CTerrainLayout layout( params, box, xs, ys );
	for ( const bool bCeiling : { false, true } )
	{
		if ( bCeiling && !bCave )
			break;
		std::vector<Point_t> grid( ( nCellsX + 1 ) * ( nCellsY + 1 ) );
		std::vector<bool> apart( grid.size(), true );
		for ( std::size_t j = 0; j <= nCellsY; j++ )
		{
			for ( std::size_t i = 0; i <= nCellsX; i++ )
			{
				const std::size_t n = j * ( nCellsX + 1 ) + i;
				grid[ n ] = layout.At( xs[ i ], ys[ j ], bCeiling );
				if ( bCeiling )
					apart[ n ] = Length( Subtract( grid[ n ], layout.At( xs[ i ], ys[ j ], false ) ) ) > 0.5;
			}
		}
		for ( std::size_t j = 0; j <= nCellsY; j++ )
		{
			for ( std::size_t i = 0; i <= nCellsX; i++ )
			{
				const std::size_t n = j * ( nCellsX + 1 ) + i;
				// A ceiling's line only where it is apart from the floor: closed rock is drawn once.
				if ( i < nCellsX && ( apart[ n ] || apart[ n + 1 ] ) )
					lines.emplace_back( grid[ n ], grid[ n + 1 ] );
				if ( j < nCellsY && ( apart[ n ] || apart[ n + nCellsX + 1 ] ) )
					lines.emplace_back( grid[ n ], grid[ n + nCellsX + 1 ] );
				// A cave's walls: down from the floor's edge, up from the ceiling's.
				if ( bCave && params.m_bCaveWalls && ( i == 0 || j == 0 || i == nCellsX || j == nCellsY ) )
					lines.emplace_back( grid[ n ], Point_t{ grid[ n ][ 0 ], grid[ n ][ 1 ], bCeiling ? box.m_Maxs[ 2 ] : box.m_Mins[ 2 ] } );
			}
		}
	}
	return lines;
}

//-----------------------------------------------------------------------------
// Purpose: The floor's triangles on a 40 by 40 grid, counted by how upright they face.
//-----------------------------------------------------------------------------
double SteepShare( const TerrainParams_t &params, const Box_t &box )
{
	constexpr std::size_t CELLS = 40;
	std::vector<Point_t> grid( ( CELLS + 1 ) * ( CELLS + 1 ) );
	for ( std::size_t j = 0; j <= CELLS; j++ )
		for ( std::size_t i = 0; i <= CELLS; i++ )
			grid[ j * ( CELLS + 1 ) + i ] = TerrainPoint( params, box, std::lerp( box.m_Mins[ 0 ], box.m_Maxs[ 0 ], static_cast<double>( i ) / CELLS ), std::lerp( box.m_Mins[ 1 ], box.m_Maxs[ 1 ], static_cast<double>( j ) / CELLS ) );
	std::size_t nSteep = 0;
	std::size_t nAll = 0;
	const auto count = [ & ]( const Point_t &a, const Point_t &b, const Point_t &c ) {
		const Point_t n = Cross( Subtract( b, a ), Subtract( c, a ) );
		const double flLength = Length( n );
		if ( flLength < 1e-9 )
			return;
		nAll++;
		nSteep += std::abs( n[ 2 ] ) / flLength < STANDABLE_NORMAL ? 1 : 0;
	};
	for ( std::size_t j = 0; j < CELLS; j++ )
	{
		for ( std::size_t i = 0; i < CELLS; i++ )
		{
			const std::size_t n = j * ( CELLS + 1 ) + i;
			count( grid[ n ], grid[ n + 1 ], grid[ n + CELLS + 2 ] );
			count( grid[ n ], grid[ n + CELLS + 2 ], grid[ n + CELLS + 1 ] );
		}
	}
	return nAll ? static_cast<double>( nSteep ) / static_cast<double>( nAll ) : 0.0;
}

//-----------------------------------------------------------------------------
// Purpose: A thin box dropped just outside each side every 32 units, from the box's top to its
//          bottom: where it lands is the ground there; one that starts in something is beside
//          a wall. Nine points in the box looked up from: six or more covered within 1024 units
//          is a roof.
//-----------------------------------------------------------------------------
TerrainSite_t ProbeTerrainSite( const CWalkWorld &world, const Box_t &box )
{
	TerrainSite_t site;
	const Point_t mins{ -0.25, -0.25, 0.0 };
	const Point_t maxs{ 0.25, 0.25, 0.5 };
	const double flTop = box.m_Maxs[ 2 ] - 1.0;
	const double flBottom = box.m_Mins[ 2 ] - 1.0;
	const auto drop = [ & ]( double x, double y ) {
		const HullTrace_t trace = world.Trace( { x, y, flTop }, { x, y, flBottom }, mins, maxs );
		if ( trace.m_bStartSolid || trace.m_flFraction >= 1.0 )
			return std::numeric_limits<double>::quiet_NaN();
		return trace.m_End[ 2 ];
	};
	constexpr double OUT = 1.0;
	for ( std::size_t e = 0; e < 4; e++ )
	{
		const bool bAlongX = e < 2;
		const double flFrom = bAlongX ? box.m_Mins[ 0 ] : box.m_Mins[ 1 ];
		const double flTo = bAlongX ? box.m_Maxs[ 0 ] : box.m_Maxs[ 1 ];
		const double flFixed = e == 0 ? box.m_Mins[ 1 ] - OUT : e == 1 ? box.m_Maxs[ 1 ] + OUT
			: e == 2                                                   ? box.m_Mins[ 0 ] - OUT
																	   : box.m_Maxs[ 0 ] + OUT;
		const auto nSteps = static_cast<std::size_t>( std::clamp( std::round( ( flTo - flFrom ) / 32.0 ), 1.0, 256.0 ) );
		site.m_Edges[ e ].resize( nSteps + 1 );
		for ( std::size_t i = 0; i <= nSteps; i++ )
		{
			const double flAt = std::lerp( flFrom, flTo, static_cast<double>( i ) / static_cast<double>( nSteps ) );
			site.m_Edges[ e ][ i ] = bAlongX ? drop( flAt, flFixed ) : drop( flFixed, flAt );
		}
	}
	int nCovered = 0;
	for ( const double fx : { 1.0 / 6.0, 0.5, 5.0 / 6.0 } )
	{
		for ( const double fy : { 1.0 / 6.0, 0.5, 5.0 / 6.0 } )
		{
			const Point_t from{ std::lerp( box.m_Mins[ 0 ], box.m_Maxs[ 0 ], fx ), std::lerp( box.m_Mins[ 1 ], box.m_Maxs[ 1 ], fy ), box.m_Maxs[ 2 ] - 1.0 };
			const HullTrace_t trace = world.Trace( from, Add( from, Point_t{ 0, 0, 1024 } ), mins, maxs );
			nCovered += trace.m_bStartSolid || trace.m_flFraction < 1.0 ? 1 : 0;
		}
	}
	site.m_bRoofed = nCovered >= 6;
	return site;
}

//-----------------------------------------------------------------------------
// Purpose: The kind by the box's shape and site, then tiles, widths and levels by its size,
//          then the feature size: the closest the kind's ground can be and stay as walkable as
//          it should (hills nearly all, mesas but for their steps, mountains about half).
//-----------------------------------------------------------------------------
TerrainSuggestion_t SuggestTerrain( const Box_t &box, const TerrainSite_t &site, const TerrainParams_t &current )
{
	TerrainSuggestion_t out;
	TerrainParams_t &params = out.m_Params;
	params = current;
	params.m_Site = site;
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	const double flLong = std::max( flWidth, flDepth );
	const double flShort = std::max( std::min( flWidth, flDepth ), 1.0 );
	const double flHeight = box.m_Maxs[ 2 ] - box.m_Mins[ 2 ] - params.m_flThickness;
	const char *pszAlong = flWidth >= flDepth ? "x" : "y";
	const auto snap = []( double fl, double flStep ) { return std::max( flStep, std::round( fl / flStep ) * flStep ); };
	std::string szWhy;
	if ( site.m_bRoofed && flHeight >= 160.0 && flShort >= 1536.0 )
	{
		params.m_nKind = TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM;
		szWhy = "Under a roof and wide: a cave system, chambers joined by tunnels.";
	}
	else if ( site.m_bRoofed && flHeight >= 160.0 )
	{
		params.m_nKind = TerrainKind_t::TERRAIN_KIND_CAVE;
		szWhy = std::string{ "Under a roof: a cave, its tunnel along " } + pszAlong + ".";
	}
	else if ( flLong >= flShort * 2.5 && flShort >= 384.0 )
	{
		params.m_nKind = TerrainKind_t::TERRAIN_KIND_RAVINE;
		szWhy = std::string{ "Long and narrow: a canyon along " } + pszAlong + ".";
	}
	else if ( flHeight / flShort >= 0.4 )
	{
		params.m_nKind = TerrainKind_t::TERRAIN_KIND_MOUNTAINS;
		szWhy = "Tall for its width: mountains.";
	}
	else if ( flHeight / flShort >= 0.2 && flShort >= 1536.0 )
	{
		params.m_nKind = TerrainKind_t::TERRAIN_KIND_MESAS;
		szWhy = "Room for steps between levels: a tableland.";
	}
	else
	{
		params.m_nKind = TerrainKind_t::TERRAIN_KIND_HILLS;
		szWhy = "Low for its width: hills.";
	}
	const bool bCave = IsCaveKind( params.m_nKind );
	if ( !bCave && site.HasGround() )
	{
		params.m_nEdge = TerrainEdge_t::TERRAIN_EDGE_MEET;
		szWhy += " Its sides meet the ground around it.";
	}
	else if ( params.m_nKind == TerrainKind_t::TERRAIN_KIND_MOUNTAINS && flShort >= 2048.0 )
	{
		params.m_nEdge = TerrainEdge_t::TERRAIN_EDGE_RISE;
		szWhy += " Big enough for a play area ringed by them: the sides rise.";
	}
	else
	{
		params.m_nEdge = TerrainEdge_t::TERRAIN_EDGE_NONE;
	}
	// Tiles a point every 64 units or so, no more than 256 of them, and never power 4: a physics
	// object rolling onto a power 4 displacement crashes the game (Verd, 2026-12-08), so a big
	// box gets bigger power 3 tiles, a point further apart, rather than finer ones.
	const auto countFor = [ & ]( double flTile ) {
		TerrainParams_t trial = params;
		trial.m_flTileSize = flTile;
		std::size_t nCount = 0;
		(void)TerrainProblem( box, trial, &nCount );
		return nCount;
	};
	if ( flShort < 512.0 )
	{
		params.m_flTileSize = std::max( 128.0, snap( flShort, 128.0 ) );
		params.m_nPower = std::clamp( static_cast<int>( std::round( std::log2( params.m_flTileSize / SUGGESTED_SPACING ) ) ), 2, 3 );
	}
	else
	{
		params.m_flTileSize = 512.0;
		params.m_nPower = 3;
		while ( countFor( params.m_flTileSize ) > 256 && params.m_flTileSize < 4096.0 )
			params.m_flTileSize += 128.0;
	}
	params.m_flTileSize = std::min( params.m_flTileSize, 4096.0 );
	const double flSpacing = params.m_flTileSize / static_cast<double>( 1 << params.m_nPower );
	switch ( params.m_nKind )
	{
		case TerrainKind_t::TERRAIN_KIND_RAVINE:
			params.m_flWidth = std::clamp( snap( flShort * 0.3, 32.0 ), 256.0, std::max( 256.0, flShort * 0.6 ) );
			break;
		case TerrainKind_t::TERRAIN_KIND_CAVE:
			params.m_flWidth = std::clamp( snap( flShort * 0.45, 32.0 ), 160.0, 768.0 );
			break;
		case TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM:
		case TerrainKind_t::TERRAIN_KIND_CANYONS:
			params.m_flWidth = std::clamp( snap( flShort * 0.12, 32.0 ), 160.0, 512.0 );
			break;
		case TerrainKind_t::TERRAIN_KIND_MESAS:
			params.m_nTerraces = std::clamp( static_cast<int>( std::round( flHeight / 128.0 ) ), 2, 8 );
			break;
		default:
			// The kind's own starting width, as the panel offers it.
			if ( const TerrainOption_t *pWidth = TerrainKindInfo( params.m_nKind ).FindOption( "width" ) )
				params.m_flWidth = pWidth->m_flDefault;
			break;
	}
	params.m_flRoughness = params.m_nKind == TerrainKind_t::TERRAIN_KIND_MOUNTAINS ? 0.55 : params.m_nKind == TerrainKind_t::TERRAIN_KIND_MESAS ? 0.4
																																				: 0.45;
	const auto octavesFor = [ flSpacing ]( double flFeature ) { return std::clamp( static_cast<int>( std::floor( std::log2( flFeature / ( flSpacing * 2.0 ) ) ) ) + 1, 1, 8 ); };
	if ( params.m_nKind == TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM || params.m_nKind == TerrainKind_t::TERRAIN_KIND_CANYONS )
	{
		// Chambers (or basins) a few tunnels' widths apart, two or three across the box.
		params.m_flFeatureSize = std::clamp( snap( std::max( flShort / 2.5, params.m_flWidth * 3.0 ), 64.0 ), 64.0, 65536.0 );
		params.m_Options[ "chamberSpacing" ] = params.m_flFeatureSize;
		params.m_nOctaves = octavesFor( params.m_flFeatureSize );
	}
	else if ( params.m_nKind == TerrainKind_t::TERRAIN_KIND_RAVINE || bCave )
	{
		// The path's bends: a few along the box.
		params.m_flFeatureSize = std::clamp( snap( std::max( flLong / 3.0, params.m_flWidth * 2.5 ), 64.0 ), 64.0, 65536.0 );
		params.m_nOctaves = octavesFor( params.m_flFeatureSize );
	}
	else
	{
		const double flTarget = params.m_nKind == TerrainKind_t::TERRAIN_KIND_HILLS ? 0.03 : params.m_nKind == TerrainKind_t::TERRAIN_KIND_MESAS ? 0.25
																																				 : 0.45;
		double flBest = 0.0;
		double flBestShare = 1.0;
		for ( double flFeature = std::max( flShort / 8.0, 128.0 ); flFeature <= std::max( flShort * 2.0, 256.0 ); flFeature *= 1.3 )
		{
			TerrainParams_t trial = params;
			trial.m_flFeatureSize = snap( flFeature, 64.0 );
			trial.m_nOctaves = octavesFor( trial.m_flFeatureSize );
			const double flShare = SteepShare( trial, box );
			flBest = trial.m_flFeatureSize;
			flBestShare = flShare;
			if ( flShare <= flTarget )
				break;
		}
		params.m_flFeatureSize = std::clamp( flBest, 64.0, 65536.0 );
		params.m_nOctaves = octavesFor( params.m_flFeatureSize );
		szWhy += " Features " + std::to_string( static_cast<int>( params.m_flFeatureSize ) ) + " apart leave " + std::to_string( static_cast<int>( std::round( flBestShare * 100.0 ) ) ) + "% of it too steep to stand on.";
	}
	std::size_t nCount = 0;
	(void)TerrainProblem( box, params, &nCount );
	szWhy += " Tiles of " + std::to_string( static_cast<int>( params.m_flTileSize ) ) + " at power " + std::to_string( params.m_nPower ) + ": a point every " + std::to_string( static_cast<int>( flSpacing ) ) + " units, " + std::to_string( nCount ) + ( nCount == 1 ? " displacement." : " displacements." );
	if ( bCave )
	{
		const double flTunnel = TunnelHeight( params, box );
		szWhy += " The tunnel is about " + std::to_string( static_cast<int>( flTunnel ) ) + " high";
		szWhy += flTunnel < 73.0 ? ": too low to stand in (a player is 72); make the box taller." : ".";
	}
	out.m_szWhy = std::move( szWhy );
	return out;
}

} // namespace vt::map
