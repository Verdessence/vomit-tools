//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See TerrainImage.h.
//
//===========================================================================//
#include "map/TerrainImage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>

#include "stb_image.h"
#include "util/Parallel.h"
#include "vfs/Vfs.h"

namespace vt::map
{

//-----------------------------------------------------------------------------
// Purpose: Bilinear between the four samples round the point; the picture's edge past it.
//-----------------------------------------------------------------------------
double Heightmap_t::At( double u, double v ) const
{
	if ( m_nWidth <= 0 || m_nHeight <= 0 || m_Heights.empty() )
		return 0.0;
	const double x = std::clamp( u, 0.0, 1.0 ) * ( m_nWidth - 1 );
	const double y = ( 1.0 - std::clamp( v, 0.0, 1.0 ) ) * ( m_nHeight - 1 );
	const int i = std::min( static_cast<int>( x ), m_nWidth - 1 );
	const int j = std::min( static_cast<int>( y ), m_nHeight - 1 );
	const int i1 = std::min( i + 1, m_nWidth - 1 );
	const int j1 = std::min( j + 1, m_nHeight - 1 );
	const double fx = x - i;
	const double fy = y - j;
	const auto at = [ this ]( int a, int b ) { return static_cast<double>( m_Heights[ static_cast<std::size_t>( b ) * static_cast<std::size_t>( m_nWidth ) + static_cast<std::size_t>( a ) ] ); };
	return std::lerp( std::lerp( at( i, j ), at( i1, j ), fx ), std::lerp( at( i, j1 ), at( i1, j1 ), fx ), fy );
}

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A side past MAX_HEIGHTMAP_SIDE averaged down by the smallest whole factor that
//          brings it within.
//-----------------------------------------------------------------------------
void Shrink( Heightmap_t &map )
{
	const int nFactor = ( std::max( map.m_nWidth, map.m_nHeight ) + MAX_HEIGHTMAP_SIDE - 1 ) / MAX_HEIGHTMAP_SIDE;
	if ( nFactor <= 1 )
		return;
	const int nWidth = std::max( 1, map.m_nWidth / nFactor );
	const int nHeight = std::max( 1, map.m_nHeight / nFactor );
	std::vector<float> heights( static_cast<std::size_t>( nWidth ) * static_cast<std::size_t>( nHeight ) );
	for ( int j = 0; j < nHeight; j++ )
	{
		for ( int i = 0; i < nWidth; i++ )
		{
			double flSum = 0.0;
			for ( int b = 0; b < nFactor; b++ )
				for ( int a = 0; a < nFactor; a++ )
					flSum += map.m_Heights[ static_cast<std::size_t>( j * nFactor + b ) * static_cast<std::size_t>( map.m_nWidth ) + static_cast<std::size_t>( i * nFactor + a ) ];
			heights[ static_cast<std::size_t>( j ) * static_cast<std::size_t>( nWidth ) + static_cast<std::size_t>( i ) ] = static_cast<float>( flSum / ( nFactor * nFactor ) );
		}
	}
	map.m_nWidth = nWidth;
	map.m_nHeight = nHeight;
	map.m_Heights = std::move( heights );
}

//-----------------------------------------------------------------------------
// Purpose: The name's extension, lower case, without its dot.
//-----------------------------------------------------------------------------
std::string ExtensionOf( std::string_view szName )
{
	const std::size_t nDot = szName.find_last_of( '.' );
	if ( nDot == std::string_view::npos || szName.find_first_of( "/\\", nDot ) != std::string_view::npos )
		return {};
	std::string szExtension{ szName.substr( nDot + 1 ) };
	std::ranges::transform( szExtension, szExtension.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
	return szExtension;
}

//-----------------------------------------------------------------------------
// Purpose: Raw samples, as terrain tools export them: no header, a square of little-endian
//          16-bit samples (.r16 always; .raw when its size is one), else of bytes.
//-----------------------------------------------------------------------------
std::optional<Heightmap_t> ReadRaw( std::span<const std::uint8_t> data, bool bSixteen, std::string *pError )
{
	const auto side = []( std::size_t nSamples ) -> int {
		const auto n = static_cast<std::size_t>( std::llround( std::sqrt( static_cast<double>( nSamples ) ) ) );
		return n > 1 && n * n == nSamples ? static_cast<int>( n ) : 0;
	};
	int nSide = 0;
	int nBits = 16;
	if ( data.size() % 2 == 0 )
		nSide = side( data.size() / 2 );
	if ( nSide == 0 && !bSixteen )
	{
		nSide = side( data.size() );
		nBits = 8;
	}
	if ( nSide == 0 )
	{
		if ( pError )
			*pError = "a raw height map has no header, so it must be square: " + std::to_string( data.size() ) + " bytes is no square of " + ( bSixteen ? "16-bit samples" : "16-bit samples or of bytes" );
		return std::nullopt;
	}
	if ( nSide > MAX_HEIGHTMAP_SIDE * 4 )
	{
		if ( pError )
			*pError = "the height map is too big (" + std::to_string( nSide ) + " samples a side)";
		return std::nullopt;
	}
	Heightmap_t map;
	map.m_nWidth = map.m_nSourceWidth = nSide;
	map.m_nHeight = map.m_nSourceHeight = nSide;
	map.m_nBits = nBits;
	map.m_Heights.resize( static_cast<std::size_t>( nSide ) * static_cast<std::size_t>( nSide ) );
	for ( std::size_t n = 0; n < map.m_Heights.size(); n++ )
	{
		map.m_Heights[ n ] = nBits == 16 ? static_cast<float>( static_cast<unsigned>( data[ n * 2 ] ) | ( static_cast<unsigned>( data[ n * 2 + 1 ] ) << 8 ) ) / 65535.0f
										 : static_cast<float>( data[ n ] ) / 255.0f;
	}
	Shrink( map );
	return map;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: stb reads the pictures; 16-bit ones (PNG, PGM, PSD, TGA) are read at 16 bits.
//-----------------------------------------------------------------------------
std::optional<Heightmap_t> ReadHeightmap( std::span<const std::uint8_t> data, std::string_view szName, std::string *pError )
{
	const std::string szExtension = ExtensionOf( szName );
	if ( szExtension == "r16" || szExtension == "raw" )
		return ReadRaw( data, szExtension == "r16", pError );
	if ( data.empty() || data.size() > static_cast<std::size_t>( std::numeric_limits<int>::max() ) )
	{
		if ( pError )
			*pError = data.empty() ? "the file is empty" : "the file is too big";
		return std::nullopt;
	}
	const auto *pBytes = reinterpret_cast<const stbi_uc *>( data.data() );
	const int nBytes = static_cast<int>( data.size() );
	int nWidth = 0;
	int nHeight = 0;
	int nChannels = 0;
	if ( !stbi_info_from_memory( pBytes, nBytes, &nWidth, &nHeight, &nChannels ) || nWidth <= 0 || nHeight <= 0 )
	{
		if ( pError )
			*pError = std::string{ "not a picture this reads (" } + ( stbi_failure_reason() ? stbi_failure_reason() : "unknown format" ) + ")";
		return std::nullopt;
	}
	const bool bSixteen = stbi_is_16_bit_from_memory( pBytes, nBytes ) != 0;
	Heightmap_t map;
	map.m_nBits = bSixteen ? 16 : 8;
	// A grey picture keeps one channel, colour three (its alpha left out).
	const int nWant = nChannels <= 2 ? 1 : 3;
	std::unique_ptr<void, decltype( &stbi_image_free )> pPixels{ nullptr, &stbi_image_free };
	if ( bSixteen )
		pPixels.reset( stbi_load_16_from_memory( pBytes, nBytes, &nWidth, &nHeight, &nChannels, nWant ) );
	else
		pPixels.reset( stbi_load_from_memory( pBytes, nBytes, &nWidth, &nHeight, &nChannels, nWant ) );
	if ( !pPixels )
	{
		if ( pError )
			*pError = std::string{ "the picture could not be read (" } + ( stbi_failure_reason() ? stbi_failure_reason() : "unknown" ) + ")";
		return std::nullopt;
	}
	map.m_nWidth = map.m_nSourceWidth = nWidth;
	map.m_nHeight = map.m_nSourceHeight = nHeight;
	const std::size_t nCount = static_cast<std::size_t>( nWidth ) * static_cast<std::size_t>( nHeight );
	// stb hands 16-bit PNM samples on in the machine's order, but PGM and PPM store them
	// big-endian: swapped back on a little-endian machine, or a 16-bit PGM from GIMP or
	// ImageMagick reads as noise.
	if ( bSixteen && std::endian::native == std::endian::little && data.size() >= 2 && data[ 0 ] == 'P' && ( data[ 1 ] == '5' || data[ 1 ] == '6' ) )
	{
		auto *pSamples = static_cast<std::uint16_t *>( pPixels.get() );
		for ( std::size_t n = 0; n < nCount * static_cast<std::size_t>( nWant ); n++ )
			pSamples[ n ] = static_cast<std::uint16_t>( ( pSamples[ n ] >> 8 ) | ( pSamples[ n ] << 8 ) );
	}
	map.m_Heights.resize( nCount );
	const double flMax = bSixteen ? 65535.0 : 255.0;
	for ( std::size_t n = 0; n < nCount; n++ )
	{
		const auto sample = [ & ]( std::size_t c ) -> double {
			const std::size_t nAt = n * static_cast<std::size_t>( nWant ) + c;
			return bSixteen ? static_cast<const std::uint16_t *>( pPixels.get() )[ nAt ] : static_cast<const std::uint8_t *>( pPixels.get() )[ nAt ];
		};
		// Colour as its luminance (Rec. 709's weights); a grey picture saved as colour has
		// all three the same.
		const double flValue = nWant == 1 ? sample( 0 ) : 0.2126 * sample( 0 ) + 0.7152 * sample( 1 ) + 0.0722 * sample( 2 );
		map.m_Heights[ n ] = static_cast<float>( flValue / flMax );
	}
	Shrink( map );
	return map;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<Heightmap_t> ReadHeightmapFile( const std::string &szPath, std::string *pError )
{
	std::ifstream in( vfs::FromUtf8( szPath ), std::ios::binary );
	if ( !in )
	{
		if ( pError )
			*pError = "could not open " + szPath;
		return std::nullopt;
	}
	const std::vector<std::uint8_t> data{ std::istreambuf_iterator<char>( in ), std::istreambuf_iterator<char>() };
	return ReadHeightmap( data, szPath, pError );
}

namespace
{

// What the guess measures of a ground, each on heights stretched to 0 (lowest) to 1 (highest)
// over a GRID by GRID grid, so a picture and the generator's heights compare whatever their
// range.
enum Feature_t : std::size_t
{
	FEATURE_MEAN,           // the average height
	FEATURE_SPREAD,         // how far heights stray from it
	FEATURE_SKEW,           // peaks over low ground (more) or hollows in high ground (less)
	FEATURE_SLOPE,          // the average slope, the box's longer side a unit
	FEATURE_CLIFFS,         // the steepest tenth's slope over the average: cliffs between gentler ground
	FEATURE_FLAT,           // the share with a quarter of the average slope or less
	FEATURE_ONE_WAY,        // how much the whole's slopes face one way (long ridges and channels)
	FEATURE_LOCAL_ONE_WAY,  // the same over patches a sixth across, which a winding course keeps
	FEATURE_RADIAL,         // how heights follow the distance from the middle (more: rising outward)
	FEATURE_RING_0,         // each ring's average over the whole's, the middle out to the corners
	FEATURE_RING_1,
	FEATURE_RING_2,
	FEATURE_RING_3,
	FEATURE_RING_4,
	FEATURE_TILT,           // the share of the heights a slope across the box explains
	FEATURE_LEVELS,         // how evenly heights spread over their range (less: a few levels)
	FEATURE_CRAGGY,         // the heights' difference from their 3 by 3 average, over their spread
	FEATURE_REACH,          // how far shapes reach before the heights stop following each other
	FEATURE_PEAKS,          // separate tops, per hundred samples
	FEATURE_LOW,            // the share in the lowest seventh (sea, lake beds, a dry lake's pan)
	FEATURE_MIDDLE_DIP,     // a band along the middle lower (more) or higher (less) than its sides
	FEATURE_COUNT,
};
using Features_t = std::array<double, FEATURE_COUNT>;

// 48 by 48 samples: the landforms' kinds told apart 99 times in a 100 for seeds the references
// didn't use, at a sixth of a second for all of them on a 16-thread machine.
constexpr int GRID = 48;

//-----------------------------------------------------------------------------
// Purpose: Heights at the middles of a GRID by GRID grid over the box, the first row at its
//          least y.
//-----------------------------------------------------------------------------
template <typename Height>
std::vector<double> SampleGrid( Height &&height )
{
	std::vector<double> grid( static_cast<std::size_t>( GRID * GRID ) );
	for ( int j = 0; j < GRID; j++ )
		for ( int i = 0; i < GRID; i++ )
			grid[ static_cast<std::size_t>( j * GRID + i ) ] = height( ( i + 0.5 ) / GRID, ( j + 0.5 ) / GRID );
	return grid;
}

//-----------------------------------------------------------------------------
// Purpose: The two eigenvalues' difference over their sum of a slopes' structure tensor: 1
//          when every slope faces one way (or its back), 0 when they face all ways alike.
//-----------------------------------------------------------------------------
double OneWay( double flXX, double flYY, double flXY )
{
	const double flTrace = flXX + flYY;
	return flTrace > 1e-12 ? std::sqrt( ( flXX - flYY ) * ( flXX - flYY ) + 4.0 * flXY * flXY ) / flTrace : 0.0;
}

//-----------------------------------------------------------------------------
// Purpose: What Feature_t lists, of a grid; flSideX and flSideY are the box's sides over its
//          longer one, so slopes are the same whichever way a box is long. Empty (all 0) for
//          a flat grid.
//-----------------------------------------------------------------------------
Features_t Measure( std::vector<double> h, double flSideX, double flSideY )
{
	Features_t f{};
	const auto [ pLow, pHigh ] = std::ranges::minmax_element( h );
	const double flLow = *pLow;
	const double flRange = *pHigh - *pLow;
	if ( flRange < 1e-9 )
		return f;
	for ( double &flHeight : h )
		flHeight = ( flHeight - flLow ) / flRange;
	const auto at = [ &h ]( int i, int j ) { return h[ static_cast<std::size_t>( std::clamp( j, 0, GRID - 1 ) * GRID + std::clamp( i, 0, GRID - 1 ) ) ]; };
	const double flCount = GRID * GRID;
	const double flMean = std::accumulate( h.begin(), h.end(), 0.0 ) / flCount;
	double flVariance = 0.0;
	double flThird = 0.0;
	for ( const double flHeight : h )
	{
		flVariance += ( flHeight - flMean ) * ( flHeight - flMean );
		flThird += ( flHeight - flMean ) * ( flHeight - flMean ) * ( flHeight - flMean );
	}
	flVariance /= flCount;
	flThird /= flCount;
	const double flSpread = std::sqrt( flVariance );
	f[ FEATURE_MEAN ] = flMean;
	f[ FEATURE_SPREAD ] = flSpread;
	f[ FEATURE_SKEW ] = flSpread > 1e-9 ? flThird / ( flSpread * flSpread * flSpread ) : 0.0;

	// Slopes by central differences (one-sided at the edges).
	const double dx = flSideX / GRID;
	const double dy = flSideY / GRID;
	std::vector<double> gx( h.size() ), gy( h.size() ), gm( h.size() );
	for ( int j = 0; j < GRID; j++ )
	{
		for ( int i = 0; i < GRID; i++ )
		{
			const auto n = static_cast<std::size_t>( j * GRID + i );
			gx[ n ] = ( at( i + 1, j ) - at( i - 1, j ) ) / ( ( std::min( i + 1, GRID - 1 ) - std::max( i - 1, 0 ) ) * dx );
			gy[ n ] = ( at( i, j + 1 ) - at( i, j - 1 ) ) / ( ( std::min( j + 1, GRID - 1 ) - std::max( j - 1, 0 ) ) * dy );
			gm[ n ] = std::hypot( gx[ n ], gy[ n ] );
		}
	}
	const double flSlope = std::accumulate( gm.begin(), gm.end(), 0.0 ) / flCount;
	std::vector<double> sorted = gm;
	const auto nTenth = static_cast<std::ptrdiff_t>( flCount * 0.9 );
	std::ranges::nth_element( sorted, sorted.begin() + nTenth );
	f[ FEATURE_SLOPE ] = flSlope;
	f[ FEATURE_CLIFFS ] = flSlope > 1e-9 ? sorted[ static_cast<std::size_t>( nTenth ) ] / flSlope : 0.0;
	f[ FEATURE_FLAT ] = static_cast<double>( std::ranges::count_if( gm, [ flSlope ]( double g ) { return g < 0.25 * flSlope; } ) ) / flCount;
	double flXX = 0.0;
	double flYY = 0.0;
	double flXY = 0.0;
	for ( std::size_t n = 0; n < h.size(); n++ )
	{
		flXX += gx[ n ] * gx[ n ];
		flYY += gy[ n ] * gy[ n ];
		flXY += gx[ n ] * gy[ n ];
	}
	f[ FEATURE_ONE_WAY ] = OneWay( flXX, flYY, flXY );
	double flLocal = 0.0;
	double flWeight = 0.0;
	for ( int j = 0; j < GRID; j += 2 )
	{
		for ( int i = 0; i < GRID; i += 2 )
		{
			double a = 0.0, b = 0.0, c = 0.0;
			for ( int q = -3; q <= 3; q++ )
			{
				for ( int p = -3; p <= 3; p++ )
				{
					const auto n = static_cast<std::size_t>( std::clamp( j + q, 0, GRID - 1 ) * GRID + std::clamp( i + p, 0, GRID - 1 ) );
					a += gx[ n ] * gx[ n ];
					b += gy[ n ] * gy[ n ];
					c += gx[ n ] * gy[ n ];
				}
			}
			flLocal += OneWay( a, b, c ) * ( a + b );
			flWeight += a + b;
		}
	}
	f[ FEATURE_LOCAL_ONE_WAY ] = flWeight > 0.0 ? flLocal / flWeight : 0.0;

	// Round the middle: r is 1 at the middle of each side, the corners past it.
	std::array<double, 5> rings{};
	std::array<double, 5> ringCounts{};
	double flSumR = 0.0, flSumRR = 0.0, flSumRH = 0.0;
	for ( int j = 0; j < GRID; j++ )
	{
		for ( int i = 0; i < GRID; i++ )
		{
			const double r = std::hypot( ( i + 0.5 ) / GRID * 2.0 - 1.0, ( j + 0.5 ) / GRID * 2.0 - 1.0 );
			const double flHeight = at( i, j );
			flSumR += r;
			flSumRR += r * r;
			flSumRH += r * flHeight;
			const auto nRing = static_cast<std::size_t>( std::min( 4, static_cast<int>( r / 0.25 ) ) );
			rings[ nRing ] += flHeight;
			ringCounts[ nRing ] += 1.0;
		}
	}
	const double flMeanR = flSumR / flCount;
	const double flVarianceR = flSumRR / flCount - flMeanR * flMeanR;
	f[ FEATURE_RADIAL ] = flSpread > 1e-9 && flVarianceR > 1e-12 ? ( flSumRH / flCount - flMeanR * flMean ) / std::sqrt( flVarianceR ) / flSpread : 0.0;
	for ( std::size_t n = 0; n < rings.size(); n++ )
		f[ FEATURE_RING_0 + n ] = ringCounts[ n ] > 0.0 ? rings[ n ] / ringCounts[ n ] - flMean : 0.0;

	// A plane through the heights, least squares about the middle.
	{
		double flXX2 = 0.0, flYY2 = 0.0, flXH = 0.0, flYH = 0.0;
		for ( int j = 0; j < GRID; j++ )
		{
			for ( int i = 0; i < GRID; i++ )
			{
				const double x = ( i + 0.5 ) / GRID - 0.5;
				const double y = ( j + 0.5 ) / GRID - 0.5;
				const double flHeight = at( i, j ) - flMean;
				flXX2 += x * x;
				flYY2 += y * y;
				flXH += x * flHeight;
				flYH += y * flHeight;
			}
		}
		const double b = flXH / flXX2;
		const double c = flYH / flYY2;
		double flLeft = 0.0;
		for ( int j = 0; j < GRID; j++ )
		{
			for ( int i = 0; i < GRID; i++ )
			{
				const double e = at( i, j ) - flMean - b * ( ( i + 0.5 ) / GRID - 0.5 ) - c * ( ( j + 0.5 ) / GRID - 0.5 );
				flLeft += e * e;
			}
		}
		f[ FEATURE_TILT ] = flVariance > 1e-12 ? 1.0 - flLeft / flCount / flVariance : 0.0;
	}
	{
		std::array<double, 32> histogram{};
		for ( const double flHeight : h )
			histogram[ static_cast<std::size_t>( std::min( 31, static_cast<int>( flHeight * 32.0 ) ) ) ] += 1.0;
		double flEntropy = 0.0;
		for ( const double flIn : histogram )
			if ( flIn > 0.0 )
				flEntropy -= flIn / flCount * std::log( flIn / flCount );
		f[ FEATURE_LEVELS ] = flEntropy / std::log( 32.0 );
	}
	{
		double flSquares = 0.0;
		for ( int j = 0; j < GRID; j++ )
		{
			for ( int i = 0; i < GRID; i++ )
			{
				double flAround = 0.0;
				for ( int q = -1; q <= 1; q++ )
					for ( int p = -1; p <= 1; p++ )
						flAround += at( i + p, j + q );
				const double e = at( i, j ) - flAround / 9.0;
				flSquares += e * e;
			}
		}
		f[ FEATURE_CRAGGY ] = flSpread > 1e-9 ? std::sqrt( flSquares / flCount ) / flSpread : 0.0;
	}
	{
		// The first step (across or along) at which the heights' correlation with themselves
		// falls under a half.
		int nReach = GRID / 2;
		for ( int nLag = 1; nLag < GRID / 2; nLag++ )
		{
			double flSum = 0.0;
			double flPairs = 0.0;
			for ( int j = 0; j < GRID; j++ )
			{
				for ( int i = 0; i < GRID; i++ )
				{
					if ( i + nLag < GRID )
					{
						flSum += ( at( i, j ) - flMean ) * ( at( i + nLag, j ) - flMean );
						flPairs += 1.0;
					}
					if ( j + nLag < GRID )
					{
						flSum += ( at( i, j ) - flMean ) * ( at( i, j + nLag ) - flMean );
						flPairs += 1.0;
					}
				}
			}
			if ( flSum / flPairs / flVariance < 0.5 )
			{
				nReach = nLag;
				break;
			}
		}
		f[ FEATURE_REACH ] = static_cast<double>( nReach ) / GRID;
	}
	{
		int nPeaks = 0;
		for ( int j = 1; j < GRID - 1; j++ )
		{
			for ( int i = 1; i < GRID - 1; i++ )
			{
				bool bTop = true;
				for ( int q = -1; q <= 1 && bTop; q++ )
					for ( int p = -1; p <= 1 && bTop; p++ )
						bTop = ( p == 0 && q == 0 ) || at( i + p, j + q ) < at( i, j );
				nPeaks += bTop ? 1 : 0;
			}
		}
		f[ FEATURE_PEAKS ] = nPeaks / flCount * 100.0;
	}
	f[ FEATURE_LOW ] = static_cast<double>( std::ranges::count_if( h, []( double flHeight ) { return flHeight < 0.15; } ) ) / flCount;
	{
		// Averaged along each axis in turn: the band across the middle half against the
		// quarters either side; the axis with the bigger difference counts.
		double flDip = 0.0;
		for ( int nAxis = 0; nAxis < 2; nAxis++ )
		{
			std::array<double, GRID> profile{};
			for ( int j = 0; j < GRID; j++ )
				for ( int i = 0; i < GRID; i++ )
					profile[ static_cast<std::size_t>( nAxis ? i : j ) ] += at( i, j ) / GRID;
			double flSides = 0.0;
			double flMiddle = 0.0;
			for ( int k = 0; k < GRID; k++ )
				( k < GRID / 4 || k >= GRID - GRID / 4 ? flSides : flMiddle ) += profile[ static_cast<std::size_t>( k ) ];
			const double flHere = flSides / static_cast<double>( GRID / 2 ) - flMiddle / static_cast<double>( GRID - GRID / 2 );
			if ( std::abs( flHere ) > std::abs( flDip ) )
				flDip = flHere;
		}
		f[ FEATURE_MIDDLE_DIP ] = flDip;
	}
	return f;
}

//-----------------------------------------------------------------------------
// Purpose: The generator's own heights for a landform, over a box at the origin as big as
//          the one given.
//-----------------------------------------------------------------------------
Features_t MeasureLandform( const TerrainParams_t &params, const Box_t &box )
{
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	const double flLonger = std::max( { flWidth, flDepth, 1.0 } );
	return Measure( SampleGrid( [ & ]( double u, double v ) { return TerrainHeight( params, box, box.m_Mins[ 0 ] + u * flWidth, box.m_Mins[ 1 ] + v * flDepth ); } ), flWidth / flLonger, flDepth / flLonger );
}

// Every landform but the caves measured for a box's size, and how far each feature strays
// among them (what a difference is measured against).
struct References_t
{
	Point_t m_Size{};
	int m_nOctaves = 0;
	double m_flThickness = 0.0;
	std::vector<std::pair<TerrainKind_t, Features_t>> m_Landforms;
	Features_t m_Spread{};
};

//-----------------------------------------------------------------------------
// Purpose: The numbers the references stand for: the current ones but for the landform and
//          what the guess varies, the rest at their defaults.
//-----------------------------------------------------------------------------
TerrainParams_t ReferenceParams( const TerrainParams_t &current, TerrainKind_t nKind, std::uint32_t nSeed, double flFeature, double flRoughness )
{
	TerrainParams_t params;
	params.m_nKind = nKind;
	params.m_nSeed = nSeed;
	params.m_flFeatureSize = flFeature;
	params.m_flRoughness = flRoughness;
	params.m_nOctaves = current.m_nOctaves;
	params.m_flThickness = current.m_flThickness;
	return params;
}

//-----------------------------------------------------------------------------
// Purpose: Two seeds and three feature sizes (a sixth, a third and two thirds of the longer
//          side) of each landform, built once for a box's size: another picture over the same
//          box uses them again. The canyon system's networks are built one at a time (each
//          costs ~0.2 s on a 4096 box), most of the time it takes.
//-----------------------------------------------------------------------------
std::shared_ptr<const References_t> ReferencesFor( const Box_t &box, const TerrainParams_t &current )
{
	const Point_t size = Subtract( box.m_Maxs, box.m_Mins );
	static std::mutex mutex;
	static std::shared_ptr<const References_t> pLast;
	const std::lock_guard lock( mutex );
	if ( pLast && pLast->m_Size == size && pLast->m_nOctaves == current.m_nOctaves && pLast->m_flThickness == current.m_flThickness )
		return pLast;
	auto pReferences = std::make_shared<References_t>();
	pReferences->m_Size = size;
	pReferences->m_nOctaves = current.m_nOctaves;
	pReferences->m_flThickness = current.m_flThickness;
	const Box_t origin{ {}, size };
	const double flLonger = std::max( { size[ 0 ], size[ 1 ], 1.0 } );
	struct Job_t
	{
		TerrainKind_t m_nKind;
		std::uint32_t m_nSeed;
		double m_flFeature;
	};
	std::vector<Job_t> jobs;
	for ( const TerrainKindInfo_t &info : TerrainKinds() )
	{
		if ( IsCaveKind( info.m_nKind ) )
			continue;
		for ( const std::uint32_t nSeed : { 1u, 2u } )
			for ( const double flShare : { 1.0 / 6.0, 1.0 / 3.0, 2.0 / 3.0 } )
				jobs.push_back( { info.m_nKind, nSeed, flLonger * flShare } );
	}
	pReferences->m_Landforms.resize( jobs.size() );
	ParallelFor( jobs.size(), 1, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		for ( std::size_t n = nBegin; n < nEnd; n++ )
		{
			const TerrainParams_t params = ReferenceParams( current, jobs[ n ].m_nKind, jobs[ n ].m_nSeed, jobs[ n ].m_flFeature, 0.5 );
			pReferences->m_Landforms[ n ] = { jobs[ n ].m_nKind, MeasureLandform( params, origin ) };
		}
	} );
	Features_t mean{};
	for ( const auto &[ nKind, features ] : pReferences->m_Landforms )
		for ( std::size_t k = 0; k < FEATURE_COUNT; k++ )
			mean[ k ] += features[ k ] / static_cast<double>( jobs.size() );
	for ( const auto &[ nKind, features ] : pReferences->m_Landforms )
		for ( std::size_t k = 0; k < FEATURE_COUNT; k++ )
			pReferences->m_Spread[ k ] += ( features[ k ] - mean[ k ] ) * ( features[ k ] - mean[ k ] ) / static_cast<double>( jobs.size() );
	for ( double &flSpread : pReferences->m_Spread )
		flSpread = std::sqrt( flSpread ) + 1e-9;
	pLast = std::move( pReferences );
	return pLast;
}

//-----------------------------------------------------------------------------
// Purpose: Each feature's difference in units of how far it strays among the landforms,
//          squared and summed.
//-----------------------------------------------------------------------------
double Distance( const Features_t &a, const Features_t &b, const Features_t &spread )
{
	double flSum = 0.0;
	for ( std::size_t k = 0; k < FEATURE_COUNT; k++ )
		flSum += ( a[ k ] - b[ k ] ) * ( a[ k ] - b[ k ] ) / ( spread[ k ] * spread[ k ] );
	return flSum;
}

//-----------------------------------------------------------------------------
// Purpose: What about the picture says so, in words: up to three of what stands out most,
//          each by how far past its mark it is in units of how far it strays among the
//          landforms. The marks were set from the landforms' own values (a volcano's middle
//          stands 0.68 over its average, a dune field's slopes face one way 0.84, tundra has
//          9.6 tops in a hundred samples), so each phrase is said of a few landforms only.
//-----------------------------------------------------------------------------
std::vector<std::string> Describe( const Features_t &f, const Features_t &spread )
{
	std::vector<std::pair<double, std::string>> said;
	const auto past = [ & ]( Feature_t nFeature, double flMark ) { return ( f[ nFeature ] - flMark ) / spread[ nFeature ]; };
	const auto below = [ & ]( Feature_t nFeature, double flMark ) { return ( flMark - f[ nFeature ] ) / spread[ nFeature ]; };
	// Round the middle first: it says the most, and a cone's crest across the middle is the
	// same thing said again.
	const double flRing = std::max( f[ FEATURE_RING_1 ], f[ FEATURE_RING_2 ] );
	bool bRound = true;
	if ( f[ FEATURE_RADIAL ] < -0.6 && f[ FEATURE_RING_0 ] > 0.3 )
		said.emplace_back( 1.0 + below( FEATURE_RADIAL, -0.6 ), "high in the middle, falling away to the sides" );
	else if ( flRing > f[ FEATURE_RING_0 ] + 0.15 && flRing > f[ FEATURE_RING_4 ] + 0.15 )
		said.emplace_back( 1.0 + ( std::min( flRing - f[ FEATURE_RING_0 ], flRing - f[ FEATURE_RING_4 ] ) - 0.15 ) / spread[ FEATURE_RING_2 ], "a raised ring round a lower middle" );
	else if ( f[ FEATURE_RADIAL ] > 0.5 && f[ FEATURE_RING_0 ] < -0.3 )
		said.emplace_back( 1.0 + past( FEATURE_RADIAL, 0.5 ), "low in the middle, rising to the sides" );
	else
		bRound = false;
	if ( !bRound && f[ FEATURE_MIDDLE_DIP ] > 0.3 )
		said.emplace_back( past( FEATURE_MIDDLE_DIP, 0.3 ), "a low band along the middle" );
	else if ( !bRound && f[ FEATURE_MIDDLE_DIP ] < -0.3 )
		said.emplace_back( below( FEATURE_MIDDLE_DIP, -0.3 ), "a crest along the middle" );
	if ( f[ FEATURE_TILT ] > 0.45 )
		said.emplace_back( past( FEATURE_TILT, 0.45 ), "sloping from one side to the other" );
	if ( f[ FEATURE_ONE_WAY ] > 0.5 )
		said.emplace_back( past( FEATURE_ONE_WAY, 0.5 ), "long shapes running one way" );
	if ( f[ FEATURE_CLIFFS ] > 2.8 )
		said.emplace_back( past( FEATURE_CLIFFS, 2.8 ), "steep walls between gentler ground" );
	if ( f[ FEATURE_LEVELS ] < 0.6 )
		said.emplace_back( below( FEATURE_LEVELS, 0.6 ), "most of it at a few heights" );
	if ( f[ FEATURE_FLAT ] > 0.45 )
		said.emplace_back( past( FEATURE_FLAT, 0.45 ), "much of it flat" );
	if ( f[ FEATURE_LOW ] > 0.5 )
		said.emplace_back( past( FEATURE_LOW, 0.5 ), "much of it low" );
	if ( f[ FEATURE_PEAKS ] > 4.5 )
		said.emplace_back( past( FEATURE_PEAKS, 4.5 ), "many separate tops" );
	if ( f[ FEATURE_CRAGGY ] > 0.35 )
		said.emplace_back( past( FEATURE_CRAGGY, 0.35 ), "craggy" );
	else if ( f[ FEATURE_CRAGGY ] < 0.03 )
		said.emplace_back( below( FEATURE_CRAGGY, 0.03 ), "smooth" );
	std::ranges::stable_sort( said, std::greater{}, &std::pair<double, std::string>::first );
	std::vector<std::string> words;
	for ( std::size_t n = 0; n < said.size() && n < 3; n++ )
		words.push_back( said[ n ].second );
	return words;
}

//-----------------------------------------------------------------------------
// Purpose: "a, b and c".
//-----------------------------------------------------------------------------
std::string JoinWords( const std::vector<std::string> &words )
{
	std::string szOut;
	for ( std::size_t n = 0; n < words.size(); n++ )
	{
		if ( n > 0 )
			szOut += n + 1 == words.size() ? " and " : ", ";
		szOut += words[ n ];
	}
	return szOut;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The nearest landform first, then its feature size and roughness on a grid (9 sizes
//          from an eighth of the longer side to all of it, 6 roughnesses), with one seed.
//          Measured on 42 landforms' grounds of a seed the references didn't use: the right
//          one first 99 times in 100 and always among the first three; the feature size found
//          within a factor of 1.4 on average and the roughness within 0.1 (where they change
//          the ground: a volcano's feature size hardly does).
//-----------------------------------------------------------------------------
TerrainGuess_t GuessTerrain( const Heightmap_t &image, const Box_t &box, const TerrainParams_t &current )
{
	TerrainGuess_t guess;
	guess.m_nKind = current.m_nKind;
	guess.m_flFeatureSize = current.m_flFeatureSize;
	guess.m_flRoughness = current.m_flRoughness;
	const Point_t size = Subtract( box.m_Maxs, box.m_Mins );
	const double flLonger = std::max( { size[ 0 ], size[ 1 ], 1.0 } );
	const Features_t features = Measure( SampleGrid( [ &image ]( double u, double v ) { return image.At( u, v ); } ), size[ 0 ] / flLonger, size[ 1 ] / flLonger );
	if ( features[ FEATURE_SPREAD ] <= 0.0 )
	{
		guess.m_szWhy = "The picture is all one shade: flat ground, no landform to read from it.";
		return guess;
	}
	const std::shared_ptr<const References_t> pReferences = ReferencesFor( box, current );
	std::vector<std::pair<TerrainKind_t, double>> &ranked = guess.m_Ranked;
	for ( const auto &[ nKind, reference ] : pReferences->m_Landforms )
	{
		const double flDistance = Distance( features, reference, pReferences->m_Spread );
		const auto found = std::ranges::find( ranked, nKind, &std::pair<TerrainKind_t, double>::first );
		if ( found == ranked.end() )
			ranked.emplace_back( nKind, flDistance );
		else
			found->second = std::min( found->second, flDistance );
	}
	std::ranges::stable_sort( ranked, {}, &std::pair<TerrainKind_t, double>::second );
	guess.m_nKind = ranked.front().first;

	// The feature size and roughness whose ground is nearest; one feature size to a slice so
	// a canyon system builds each size's network once.
	std::vector<double> sizes;
	for ( int i = 0; i < 9; i++ )
		sizes.push_back( std::clamp( flLonger / 8.0 * std::pow( 8.0, i / 8.0 ), 64.0, 65536.0 ) );
	constexpr std::array<double, 6> ROUGHNESS = { 0.3, 0.4, 0.5, 0.6, 0.7, 0.8 };
	std::vector<double> distances( sizes.size() * ROUGHNESS.size() );
	const Box_t origin{ {}, size };
	ParallelFor( distances.size(), ROUGHNESS.size(), [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		for ( std::size_t n = nBegin; n < nEnd; n++ )
		{
			const TerrainParams_t params = ReferenceParams( current, guess.m_nKind, 1u, sizes[ n / ROUGHNESS.size() ], ROUGHNESS[ n % ROUGHNESS.size() ] );
			distances[ n ] = Distance( features, MeasureLandform( params, origin ), pReferences->m_Spread );
		}
	} );
	const auto nBest = static_cast<std::size_t>( std::distance( distances.begin(), std::ranges::min_element( distances ) ) );
	guess.m_flFeatureSize = std::round( sizes[ nBest / ROUGHNESS.size() ] );
	guess.m_flRoughness = ROUGHNESS[ nBest % ROUGHNESS.size() ];

	const auto name = []( TerrainKind_t nKind ) { return std::string{ TerrainKindInfo( nKind ).m_pszName }; };
	std::string szWhy = "Closest to " + name( ranked[ 0 ].first ) + " (" + TerrainCategoryName( TerrainKindInfo( ranked[ 0 ].first ).m_nCategory ) + ")";
	if ( ranked.size() >= 3 )
		szWhy += ", then " + name( ranked[ 1 ].first ) + " and " + name( ranked[ 2 ].first );
	if ( const std::vector<std::string> words = Describe( features, pReferences->m_Spread ); !words.empty() )
		szWhy += ": " + JoinWords( words );
	char szNumbers[ 160 ];
	std::snprintf( szNumbers, sizeof( szNumbers ), ". Feature size %.0f and roughness %.1f fitted to it, so without the picture the seed's ground is like it.", guess.m_flFeatureSize, guess.m_flRoughness );
	guess.m_szWhy = szWhy + szNumbers;
	return guess;
}

} // namespace vt::map
