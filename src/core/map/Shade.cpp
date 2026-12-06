//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Shade.h. map.frag follows these functions step by step.
//
//===========================================================================//
#include "Shade.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "map/Lighting.h"

namespace vt::map
{

namespace
{

//-----------------------------------------------------------------------------
// Purpose: One mip level, bilinear, with the GPU's texel centres (coordinate * size - 0.5);
//          pfnTexel( x, y ) gives a texel's RGBA.
//-----------------------------------------------------------------------------
template <class Texel_t>
std::array<float, 4> SampleMip( int nWidth, int nHeight, float u, float v, bool bClampS, bool bClampT, bool bPoint, Texel_t &&pfnTexel )
{
	const float flX = u * static_cast<float>( nWidth ) - 0.5f;
	const float flY = v * static_cast<float>( nHeight ) - 0.5f;
	const float flX0 = std::floor( flX );
	const float flY0 = std::floor( flY );
	const float fx = flX - flX0;
	const float fy = flY - flY0;
	auto wrap = []( int n, int nSize, bool bClamp ) {
		if ( bClamp )
		{
			return std::clamp( n, 0, nSize - 1 );
		}
		const int m = n % nSize;
		return m < 0 ? m + nSize : m;
	};
	if ( bPoint )
	{
		const int x = wrap( static_cast<int>( std::floor( flX + 0.5f ) ), nWidth, bClampS );
		const int y = wrap( static_cast<int>( std::floor( flY + 0.5f ) ), nHeight, bClampT );
		const auto color = pfnTexel( x, y );
		return { color[ 0 ] / 255.0f, color[ 1 ] / 255.0f, color[ 2 ] / 255.0f, color[ 3 ] / 255.0f };
	}
	const int x0 = wrap( static_cast<int>( flX0 ), nWidth, bClampS );
	const int x1 = wrap( static_cast<int>( flX0 ) + 1, nWidth, bClampS );
	const int y0 = wrap( static_cast<int>( flY0 ), nHeight, bClampT );
	const int y1 = wrap( static_cast<int>( flY0 ) + 1, nHeight, bClampT );
	const std::array<std::uint8_t, 4> a = pfnTexel( x0, y0 );
	const std::array<std::uint8_t, 4> b = pfnTexel( x1, y0 );
	const std::array<std::uint8_t, 4> c = pfnTexel( x0, y1 );
	const std::array<std::uint8_t, 4> d = pfnTexel( x1, y1 );
	std::array<float, 4> out{};
	for ( std::size_t i = 0; i < 4; i++ )
	{
		const float flTop = a[ i ] + ( b[ i ] - a[ i ] ) * fx;
		const float flBottom = c[ i ] + ( d[ i ] - c[ i ] ) * fx;
		out[ i ] = ( flTop + ( flBottom - flTop ) * fy ) / 255.0f;
	}
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: A 5:6:5 colour as 8 bits a channel.
//-----------------------------------------------------------------------------
std::array<int, 3> Expand565( unsigned nColor )
{
	const unsigned r = ( nColor >> 11 ) & 31;
	const unsigned g = ( nColor >> 5 ) & 63;
	const unsigned b = nColor & 31;
	return { static_cast<int>( ( r << 3 ) | ( r >> 2 ) ), static_cast<int>( ( g << 2 ) | ( g >> 4 ) ), static_cast<int>( ( b << 3 ) | ( b >> 2 ) ) };
}

//-----------------------------------------------------------------------------
// Purpose: A texel of a DXT mip, decoded from its 4x4 block alone (S3TC): a colour half of two
//          5:6:5 end colours and a 2-bit index a texel, after DXT3's 4-bit alphas or DXT5's two
//          end alphas with 3-bit indices.
//-----------------------------------------------------------------------------
std::array<std::uint8_t, 4> CompressedTexel( const CompressedMip_t &mip, texture::VtfFormat_t nFormat, int x, int y )
{
	const bool bAlphaBlock = nFormat == texture::VtfFormat_t::DXT3 || nFormat == texture::VtfFormat_t::DXT5;
	const std::size_t nBlockSize = bAlphaBlock ? 16 : 8;
	const std::size_t nBlock = static_cast<std::size_t>( y / 4 ) * static_cast<std::size_t>( ( mip.m_nWidth + 3 ) / 4 ) + static_cast<std::size_t>( x / 4 );
	if ( ( nBlock + 1 ) * nBlockSize > mip.m_Data.size() )
	{
		return { 255, 0, 255, 255 };
	}
	const auto *p = reinterpret_cast<const std::uint8_t *>( mip.m_Data.data() ) + nBlock * nBlockSize;
	const int nTexel = ( y & 3 ) * 4 + ( x & 3 );
	int nAlpha = 255;
	if ( nFormat == texture::VtfFormat_t::DXT3 )
	{
		nAlpha = ( ( p[ nTexel / 2 ] >> ( ( nTexel & 1 ) * 4 ) ) & 15 ) * 17;
	}
	else if ( nFormat == texture::VtfFormat_t::DXT5 )
	{
		const int a0 = p[ 0 ];
		const int a1 = p[ 1 ];
		std::uint64_t nBits = 0;
		for ( int i = 0; i < 6; i++ )
		{
			nBits |= static_cast<std::uint64_t>( p[ 2 + i ] ) << ( 8 * i );
		}
		const int nIndex = static_cast<int>( ( nBits >> ( 3 * nTexel ) ) & 7 );
		if ( nIndex == 0 || nIndex == 1 )
		{
			nAlpha = nIndex == 0 ? a0 : a1;
		}
		else if ( a0 > a1 )
		{
			nAlpha = ( ( 8 - nIndex ) * a0 + ( nIndex - 1 ) * a1 ) / 7;
		}
		else
		{
			nAlpha = nIndex == 6 ? 0 : nIndex == 7 ? 255
												   : ( ( 6 - nIndex ) * a0 + ( nIndex - 1 ) * a1 ) / 5;
		}
	}
	const std::uint8_t *c = p + ( bAlphaBlock ? 8 : 0 );
	const unsigned nColor0 = c[ 0 ] | ( c[ 1 ] << 8 );
	const unsigned nColor1 = c[ 2 ] | ( c[ 3 ] << 8 );
	const unsigned nIndices = c[ 4 ] | ( c[ 5 ] << 8 ) | ( c[ 6 ] << 16 ) | ( static_cast<unsigned>( c[ 7 ] ) << 24 );
	const unsigned nIndex = ( nIndices >> ( 2 * nTexel ) ) & 3;
	const std::array<int, 3> e0 = Expand565( nColor0 );
	const std::array<int, 3> e1 = Expand565( nColor1 );
	std::array<int, 3> rgb{};
	// DXT1 with the first colour not above the second has three colours and transparent black.
	const bool bFour = bAlphaBlock || nColor0 > nColor1;
	for ( std::size_t i = 0; i < 3; i++ )
	{
		switch ( nIndex )
		{
			case 0: rgb[ i ] = e0[ i ]; break;
			case 1: rgb[ i ] = e1[ i ]; break;
			case 2: rgb[ i ] = bFour ? ( 2 * e0[ i ] + e1[ i ] ) / 3 : ( e0[ i ] + e1[ i ] ) / 2; break;
			default: rgb[ i ] = bFour ? ( e0[ i ] + 2 * e1[ i ] ) / 3 : 0; break;
		}
	}
	if ( !bFour && nIndex == 3 )
	{
		nAlpha = 0;
	}
	return { static_cast<std::uint8_t>( rgb[ 0 ] ), static_cast<std::uint8_t>( rgb[ 1 ] ), static_cast<std::uint8_t>( rgb[ 2 ] ), static_cast<std::uint8_t>( nAlpha ) };
}

//-----------------------------------------------------------------------------
// Purpose: A mip level of whichever set the texture has: decoded, or DXT read as it is.
//-----------------------------------------------------------------------------
std::array<float, 4> SampleLevel( const RasterTexture_t &texture, std::size_t nLevel, float u, float v )
{
	if ( !texture.m_Mips.empty() )
	{
		const texture::CImage &image = texture.m_Mips[ nLevel ];
		return SampleMip( image.m_nWidth, image.m_nHeight, u, v, texture.m_bClampS, texture.m_bClampT, texture.m_bPoint, [ & ]( int x, int y ) {
			const std::uint8_t *p = image.Pixel( x, y );
			return std::array<std::uint8_t, 4>{ p[ 0 ], p[ 1 ], p[ 2 ], p[ 3 ] };
		} );
	}
	const CompressedMip_t &mip = texture.m_Compressed[ nLevel ];
	return SampleMip( mip.m_nWidth, mip.m_nHeight, u, v, texture.m_bClampS, texture.m_bClampT, texture.m_bPoint, [ & ]( int x, int y ) { return CompressedTexel( mip, texture.m_nCompressedFormat, x, y ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Source's missing-texture checker: magenta and black, four squares a texture.
//-----------------------------------------------------------------------------
std::array<float, 4> MissingChecker( float u, float v )
{
	const int nU = static_cast<int>( std::floor( u * 4.0f ) );
	const int nV = static_cast<int>( std::floor( v * 4.0f ) );
	return ( ( nU + nV ) & 1 ) == 0 ? std::array<float, 4>{ 1.0f, 0.0f, 1.0f, 1.0f } : std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 1.0f };
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool HasMipChain( const RasterTexture_t &texture )
{
	if ( texture.GetMipCount() == 0 )
	{
		return false;
	}
	std::size_t nLevels = 1;
	for ( int w = texture.GetTopWidth(), h = texture.GetTopHeight(); w > 1 || h > 1; w = std::max( 1, w / 2 ), h = std::max( 1, h / 2 ) )
	{
		nLevels++;
	}
	return texture.GetMipCount() >= nLevels;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::array<float, 4> SampleTexture( const RasterTexture_t &texture, float u, float v, float flLod, bool bMipBlend )
{
	const std::size_t nLevels = texture.GetMipCount();
	if ( nLevels == 0 )
	{
		return { 1.0f, 1.0f, 1.0f, 1.0f };
	}
	// The mips kept may start below the texture's own size; lod 0 is the full size.
	const float flSkipped = std::log2( static_cast<float>( std::max( texture.m_nWidth, 1 ) ) / static_cast<float>( std::max( texture.GetTopWidth(), 1 ) ) );
	float flLevel = HasMipChain( texture ) ? std::clamp( flLod - flSkipped, 0.0f, static_cast<float>( nLevels - 1 ) ) : 0.0f;
	if ( !bMipBlend || texture.m_bPoint )
	{
		flLevel = std::floor( flLevel + 0.5f );
	}
	const auto nLow = static_cast<std::size_t>( flLevel );
	const std::size_t nHigh = std::min( nLow + 1, nLevels - 1 );
	const float t = flLevel - static_cast<float>( nLow );
	const std::array<float, 4> a = SampleLevel( texture, nLow, u, v );
	if ( t <= 0.0f || nHigh == nLow )
	{
		return a;
	}
	const std::array<float, 4> b = SampleLevel( texture, nHigh, u, v );
	std::array<float, 4> out{};
	for ( std::size_t i = 0; i < 4; i++ )
	{
		out[ i ] = a[ i ] + ( b[ i ] - a[ i ] ) * t;
	}
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: The footprint's long side is the larger of the two gradients; the samples spread
//          along it, each at the level its share of the side (or the short side) needs.
//-----------------------------------------------------------------------------
std::array<float, 4> SampleFiltered( const RasterTexture_t &texture, std::array<float, 2> texel, const ShadeInput_t &input, const ShadeOptions_t &options )
{
	const float flWidth = static_cast<float>( std::max( texture.m_nWidth, 1 ) );
	const float flHeight = static_cast<float>( std::max( texture.m_nHeight, 1 ) );
	if ( texture.m_bPoint || options.m_nAnisotropy <= 1 )
	{
		return SampleTexture( texture, texel[ 0 ] / flWidth, texel[ 1 ] / flHeight, input.m_flLod, options.m_bMipBlend );
	}
	const std::array<float, 2> across{ input.m_Gradient[ 0 ], input.m_Gradient[ 1 ] };
	const std::array<float, 2> down{ input.m_Gradient[ 2 ], input.m_Gradient[ 3 ] };
	const float flAcross = std::hypot( across[ 0 ], across[ 1 ] );
	const float flDown = std::hypot( down[ 0 ], down[ 1 ] );
	const float flMajor = std::max( flAcross, flDown );
	const float flMinor = std::min( flAcross, flDown );
	const std::array<float, 2> &axis = flAcross >= flDown ? across : down;
	const float flMost = static_cast<float>( options.m_nAnisotropy );
	const float flCount = std::max( 1.0f, flMinor > 0.0f ? std::min( std::ceil( flMajor / flMinor ), flMost ) : flMost );
	const float flSpan = std::max( flMajor / flCount, flMinor );
	const float flLod = flSpan > 1.0f ? std::log2( flSpan ) : 0.0f;
	std::array<float, 4> sum{};
	const int nCount = static_cast<int>( flCount );
	for ( int i = 0; i < nCount; i++ )
	{
		const float t = ( static_cast<float>( i ) + 0.5f ) / flCount - 0.5f;
		const std::array<float, 4> sample = SampleTexture( texture, ( texel[ 0 ] + axis[ 0 ] * t ) / flWidth, ( texel[ 1 ] + axis[ 1 ] * t ) / flHeight, flLod );
		for ( std::size_t c = 0; c < 4; c++ )
		{
			sum[ c ] += sample[ c ];
		}
	}
	for ( float &flChannel : sum )
	{
		flChannel /= flCount;
	}
	return sum;
}

//-----------------------------------------------------------------------------
// Purpose: Each axis's brightness by the side the face is turned to, weighted by how much it
//          faces that axis (Hammer++ darkens the faces turned toward -x and -y).
//-----------------------------------------------------------------------------
float FaceShade( CVec3 vecNormal, CVec3 vecShade, CVec3 vecBack )
{
	const auto part = []( float n, float flFront, float flBack ) { return n * n * ( n >= 0.0f ? flFront : flBack ); };
	return part( vecNormal.m_flX, vecShade.m_flX, vecBack.m_flX ) + part( vecNormal.m_flY, vecShade.m_flY, vecBack.m_flY ) + part( vecNormal.m_flZ, vecShade.m_flZ, vecBack.m_flZ );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
float LightFactor( float flLight, float flScale, bool bHdr )
{
	if ( bHdr )
	{
		return std::pow( std::max( flLight * flScale * HDR_LIGHTMAP_SCALE, 0.0f ), 1.0f / 2.2f );
	}
	return 2.0f * std::pow( std::max( flLight * flScale * 0.5f, 0.0f ), 1.0f / 2.2f );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
float NextExposure( std::vector<float> luminance, float flLast, float flMin, float flMax, float flRate )
{
	flLast = std::clamp( flLast, flMin, flMax );
	if ( luminance.empty() )
	{
		return flLast;
	}
	const auto at = [ & ]( float flFraction ) {
		const auto n = std::min( luminance.size() - 1, static_cast<std::size_t>( flFraction * static_cast<float>( luminance.size() ) ) );
		std::ranges::nth_element( luminance, luminance.begin() + static_cast<std::ptrdiff_t>( n ) );
		return luminance[ n ];
	};
	const float flBright = std::max( at( 0.98f ), 1.0e-4f );
	const float flMiddle = at( 0.5f );
	float flScale = 0.6f / flBright;
	if ( flMiddle > 0.0f )
	{
		flScale = std::max( flScale, 0.03f / flMiddle );
	}
	const float flTarget = std::clamp( flLast * flScale, flMin, flMax );
	return std::clamp( flLast * std::pow( flTarget / flLast, std::clamp( flRate, 0.0f, 1.0f ) ), flMin, flMax );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<float> ShownLuminance( const std::uint8_t *pRgba, int nWidth, int nHeight, std::size_t nStride, int nStep, float flMonitorGamma )
{
	std::vector<float> luminance;
	if ( !pRgba || nWidth <= 0 || nHeight <= 0 )
	{
		return luminance;
	}
	nStep = std::max( nStep, 1 );
	// Bytes to linear, through the monitor gamma (applied as a power of flMonitorGamma / 2.2).
	std::array<float, 256> linear{};
	const float flPower = 2.2f * 2.2f / std::max( flMonitorGamma, 0.1f );
	for ( std::size_t i = 0; i < linear.size(); i++ )
	{
		linear[ i ] = std::pow( static_cast<float>( i ) / 255.0f, flPower );
	}
	luminance.reserve( static_cast<std::size_t>( ( nWidth / nStep + 1 ) * ( nHeight / nStep + 1 ) ) );
	for ( int y = 0; y < nHeight; y += nStep )
	{
		const std::uint8_t *pRow = pRgba + static_cast<std::size_t>( y ) * nStride;
		for ( int x = 0; x < nWidth; x += nStep )
		{
			const std::uint8_t *p = pRow + static_cast<std::size_t>( x ) * 4;
			if ( p[ 3 ] == UNMEASURED_ALPHA )
			{
				continue;
			}
			luminance.push_back( 0.30f * linear[ p[ 0 ] ] + 0.59f * linear[ p[ 1 ] ] + 0.11f * linear[ p[ 2 ] ] );
		}
	}
	return luminance;
}

//-----------------------------------------------------------------------------
// Purpose: The detail texture where the base's (unmoved) texel is, its footprint carried over
//          so it picks its own mip.
//-----------------------------------------------------------------------------
std::array<float, 4> SampleDetail( const ShadeMaterial_t &material, const ShadeInput_t &input, float flBaseWidth, float flBaseHeight, const ShadeOptions_t &options )
{
	const RasterTexture_t &detail = *material.m_pDetail;
	const auto &t = material.m_DetailTransform;
	const float flWidth = static_cast<float>( std::max( detail.m_nWidth, 1 ) );
	const float flHeight = static_cast<float>( std::max( detail.m_nHeight, 1 ) );
	const float flScaleU = material.m_DetailScale[ 0 ] * flWidth;
	const float flScaleV = material.m_DetailScale[ 1 ] * flHeight;
	const float u = input.m_Texel[ 0 ] / flBaseWidth;
	const float v = input.m_Texel[ 1 ] / flBaseHeight;
	ShadeInput_t at = input;
	at.m_Texel = { ( t[ 0 ] * u + t[ 1 ] * v + t[ 4 ] ) * flScaleU, ( t[ 2 ] * u + t[ 3 ] * v + t[ 5 ] ) * flScaleV };
	const auto turn = [ & ]( float flU, float flV ) {
		const float flUvU = flU / flBaseWidth;
		const float flUvV = flV / flBaseHeight;
		return std::array<float, 2>{ ( t[ 0 ] * flUvU + t[ 1 ] * flUvV ) * flScaleU, ( t[ 2 ] * flUvU + t[ 3 ] * flUvV ) * flScaleV };
	};
	const std::array<float, 2> across = turn( input.m_Gradient[ 0 ], input.m_Gradient[ 1 ] );
	const std::array<float, 2> down = turn( input.m_Gradient[ 2 ], input.m_Gradient[ 3 ] );
	at.m_Gradient = { across[ 0 ], across[ 1 ], down[ 0 ], down[ 1 ] };
	const float flRho = std::max( std::hypot( across[ 0 ], across[ 1 ] ), std::hypot( down[ 0 ], down[ 1 ] ) );
	at.m_flLod = flRho > 1.0f ? std::log2( flRho ) : 0.0f;
	return SampleFiltered( detail, at.m_Texel, at, options );
}

//-----------------------------------------------------------------------------
// Purpose: $detailblendmode's combinations before light (5 and 6 add after it, in
//          ShadeFragment). 7 (two patterns) is taken as 0; 10 and up (self-shadowed bump maps,
//          none) change nothing here.
//-----------------------------------------------------------------------------
void CombineDetail( std::array<float, 4> &color, const std::array<float, 4> &detail, int nMode, float flBlend )
{
	switch ( nMode )
	{
		case 0:
		case 7:
			for ( std::size_t i = 0; i < 3; i++ )
				color[ i ] *= 1.0f + ( 2.0f * detail[ i ] - 1.0f ) * flBlend;
			break;
		case 1:
			for ( std::size_t i = 0; i < 3; i++ )
				color[ i ] += detail[ i ] * flBlend;
			break;
		case 2:
			for ( std::size_t i = 0; i < 3; i++ )
				color[ i ] += ( detail[ i ] - color[ i ] ) * flBlend * detail[ 3 ];
			break;
		case 3:
			for ( std::size_t i = 0; i < 4; i++ )
				color[ i ] += ( detail[ i ] - color[ i ] ) * flBlend;
			break;
		case 4:
			for ( std::size_t i = 0; i < 3; i++ )
				color[ i ] = detail[ i ] + ( color[ i ] - detail[ i ] ) * color[ 3 ];
			break;
		case 8:
			for ( std::size_t i = 0; i < 3; i++ )
				color[ i ] += ( color[ i ] * detail[ i ] - color[ i ] ) * flBlend;
			break;
		case 9:
			color[ 3 ] += ( color[ 3 ] * detail[ 3 ] - color[ 3 ] ) * flBlend;
			break;
		default:
			break;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::array<float, 4>> ShadeFragment( const ShadeMaterial_t &material, const ShadeInput_t &input, const ShadeOptions_t &options )
{
	std::array<float, 4> color{ input.m_vecObjectColor.m_flX, input.m_vecObjectColor.m_flY, input.m_vecObjectColor.m_flZ, 1.0f };
	float flGlow = 0.0f;           // $selfillum's mask: the base texture's alpha
	std::array<float, 3> albedo{}; // the texture's colour, before light
	std::array<float, 4> detail{}; // $detail where the point is
	const bool bTextured = options.m_nMode != RasterMode_t::RASTER_MODE_FLAT && options.m_nMode != RasterMode_t::RASTER_MODE_WIREFRAME;
	const bool bSkyFace = material.m_bSky && options.m_pSky && options.m_bSkyFaces;
	if ( bTextured && bSkyFace )
	{
		// Hammer++ shows the map's sky where its sky faces are, the way the game does.
		const std::array<float, 3> sky = sky::Sample( *options.m_pSky, input.m_vecDirection, options.m_pSkyTransforms );
		color = { sky[ 0 ] / 255.0f, sky[ 1 ] / 255.0f, sky[ 2 ] / 255.0f, 1.0f };
	}
	else if ( bTextured )
	{
		const int nWidth = material.m_pBase ? material.m_pBase->m_nWidth : material.m_nWidth;
		const int nHeight = material.m_pBase ? material.m_pBase->m_nHeight : material.m_nHeight;
		const float u = input.m_Texel[ 0 ] / static_cast<float>( std::max( nWidth, 1 ) );
		const float v = input.m_Texel[ 1 ] / static_cast<float>( std::max( nHeight, 1 ) );
		// The base texture's transform, in its texels (as map.frag's moveTexel).
		ShadeInput_t moved = input;
		if ( material.HasUvTransform() )
		{
			const auto &t = material.m_UvTransform;
			const float flWidth = static_cast<float>( std::max( nWidth, 1 ) );
			const float flHeight = static_cast<float>( std::max( nHeight, 1 ) );
			moved.m_Texel = { ( t[ 0 ] * u + t[ 1 ] * v + t[ 4 ] ) * flWidth, ( t[ 2 ] * u + t[ 3 ] * v + t[ 5 ] ) * flHeight };
			const auto turn = [ & ]( float flU, float flV ) { return std::array<float, 2>{ t[ 0 ] * flU + t[ 1 ] * flV * flWidth / flHeight, t[ 2 ] * flU * flHeight / flWidth + t[ 3 ] * flV }; };
			const std::array<float, 2> across = turn( input.m_Gradient[ 0 ], input.m_Gradient[ 1 ] );
			const std::array<float, 2> down = turn( input.m_Gradient[ 2 ], input.m_Gradient[ 3 ] );
			moved.m_Gradient = { across[ 0 ], across[ 1 ], down[ 0 ], down[ 1 ] };
		}
		if ( material.m_bMissing )
		{
			color = MissingChecker( u, v );
		}
		else if ( material.m_pBase )
		{
			color = SampleFiltered( *material.m_pBase, moved.m_Texel, moved, options );
			if ( material.m_bBlend && material.m_pBase2 )
			{
				// The second texture uses the same texture coordinates, scaled to its own size.
				const std::array<float, 4> second = SampleFiltered( *material.m_pBase2, input.m_Texel, input, options );
				for ( std::size_t i = 0; i < 4; i++ )
				{
					color[ i ] += ( second[ i ] - color[ i ] ) * input.m_flBlend;
				}
			}
		}
		else
		{
			color = { 1.0f, 1.0f, 1.0f, 1.0f };
		}
		if ( material.m_pDetail && !material.m_bMissing )
		{
			detail = SampleDetail( material, input, static_cast<float>( std::max( nWidth, 1 ) ), static_cast<float>( std::max( nHeight, 1 ) ), options );
			CombineDetail( color, detail, material.m_nDetailMode, material.m_flDetailBlend );
		}
		if ( material.m_bAlphaTest && color[ 3 ] < material.m_flAlphaReference )
		{
			return std::nullopt;
		}
		color[ 0 ] *= material.m_vecColor.m_flX;
		color[ 1 ] *= material.m_vecColor.m_flY;
		color[ 2 ] *= material.m_vecColor.m_flZ;
		// The entity's rendercolor (map/RenderFx.h); its opacity is the rasteriser's.
		color[ 0 ] *= input.m_RenderTint[ 0 ];
		color[ 1 ] *= input.m_RenderTint[ 1 ];
		color[ 2 ] *= input.m_RenderTint[ 2 ];
		if ( material.m_bTinted )
		{
			color[ 0 ] *= input.m_vecObjectColor.m_flX;
			color[ 1 ] *= input.m_vecObjectColor.m_flY;
			color[ 2 ] *= input.m_vecObjectColor.m_flZ;
		}
		if ( material.m_bVertexColor )
		{
			color[ 0 ] *= input.m_vecVertexColor.m_flX;
			color[ 1 ] *= input.m_vecVertexColor.m_flY;
			color[ 2 ] *= input.m_vecVertexColor.m_flZ;
			color[ 3 ] *= input.m_flBlend;
			if ( material.m_bPremultiplied )
			{
				const float flWeight = ( material.m_bAddOver ? input.m_flBlend : color[ 3 ] ) * ( 1.0f + material.m_flAddSelf );
				color[ 0 ] *= flWeight;
				color[ 1 ] *= flWeight;
				color[ 2 ] *= flWeight;
			}
		}
		if ( options.m_nMode == RasterMode_t::RASTER_MODE_LIGHTING && options.m_bLightOnly && !material.m_bUnlit )
		{
			// mat_fullbright 2: every texture a colourless monotone, to see the light alone.
			color[ 0 ] = color[ 1 ] = color[ 2 ] = 0.5f;
		}
		flGlow = material.m_bSelfIllum ? color[ 3 ] : 0.0f;
		albedo = { color[ 0 ], color[ 1 ], color[ 2 ] };
		color[ 3 ] = material.m_bTranslucent || material.m_bAdditive ? color[ 3 ] * material.m_flAlpha : material.m_flAlpha;
		if ( options.m_nMode == RasterMode_t::RASTER_MODE_LIGHTMAP_GRID && !material.m_bUnlit )
		{
			// Every other luxel darker, so the lightmap's resolution shows on the face.
			const int nU = static_cast<int>( std::floor( input.m_Luxel[ 0 ] ) );
			const int nV = static_cast<int>( std::floor( input.m_Luxel[ 1 ] ) );
			const float flShade = ( ( nU + nV ) & 1 ) != 0 ? options.m_flLuxelShade : 1.0f;
			color[ 0 ] *= flShade;
			color[ 1 ] *= flShade;
			color[ 2 ] *= flShade;
		}
	}
	const float flKind = input.m_Light[ 3 ];
	const bool bVertexLit = flKind > 1.5f && flKind < 2.5f;
	if ( options.m_nMode == RasterMode_t::RASTER_MODE_LIGHTING && ( !material.m_bUnlit || bVertexLit ) && !bSkyFace )
	{
		std::array<float, 3> light{};
		bool bLit = false;
		if ( flKind > 0.5f && flKind < 1.5f && options.m_pLighting )
		{
			light = options.m_pLighting->Sample( input.m_Light[ 0 ], input.m_Light[ 1 ] );
			bLit = true;
		}
		else if ( bVertexLit )
		{
			light = { input.m_Light[ 0 ], input.m_Light[ 1 ], input.m_Light[ 2 ] };
			bLit = true;
		}
		if ( bLit )
		{
			const std::array<float, 3> tint{ material.m_vecSelfIllumTint.m_flX, material.m_vecSelfIllumTint.m_flY, material.m_vecSelfIllumTint.m_flZ };
			for ( std::size_t i = 0; i < 3; i++ )
			{
				color[ i ] *= LightFactor( light[ i ], options.m_flLightScale, options.m_bLightHdr );
				// Self-illuminated: toward the texture times the tint, by the mask, as the game.
				color[ i ] += ( albedo[ i ] * tint[ i ] - color[ i ] ) * flGlow;
			}
		}
		else if ( flKind < 0.5f || !options.m_pLighting )
		{
			// Not baked (yet): the shaded look. Fullbright faces (tool textures) stay as they are.
			const float flShade = FaceShade( input.m_vecNormal, options.m_vecFaceShade, options.m_vecFaceShadeBack );
			color[ 0 ] *= flShade;
			color[ 1 ] *= flShade;
			color[ 2 ] *= flShade;
		}
	}
	if ( bTextured && material.m_pDetail && !material.m_bMissing && ( material.m_nDetailMode == 5 || material.m_nDetailMode == 6 ) )
	{
		// Added after the light, so the detail glows (6's fade by threshold taken as 5's add).
		for ( std::size_t i = 0; i < 3; i++ )
			color[ i ] += detail[ i ] * material.m_flDetailBlend;
	}
	// A modulate decal multiplies a surface fogged already: it takes none of its own.
	if ( bTextured && options.m_pFog && !bSkyFace && !material.m_bModulate )
	{
		// env_fog_controller's fog: toward its colour from fogstart to fogend, at most
		// fogmaxdensity; with fogblend, between its two colours by the way the view looks.
		const Fog_t &fog = *options.m_pFog;
		const CVec3 vecDir = input.m_vecDirection;
		const float flDistance = fog.m_bRadial ? Length( vecDir ) : Dot( vecDir, options.m_vecViewForward );
		const float flSpan = static_cast<float>( std::max( fog.m_flEnd - fog.m_flStart, 1.0e-3 ) );
		const float flAmount = std::clamp( ( flDistance - static_cast<float>( fog.m_flStart ) ) / flSpan, 0.0f, 1.0f ) * static_cast<float>( fog.m_flMaxDensity );
		CVec3 vecFog = fog.m_vecColor;
		if ( fog.m_bBlend && Length( vecDir ) > 1.0e-6f )
		{
			const float t = 0.5f * ( 1.0f + Dot( vecDir * ( 1.0f / Length( vecDir ) ), ToVec3( fog.m_Direction ) ) );
			vecFog = fog.m_vecColor2 + ( fog.m_vecColor - fog.m_vecColor2 ) * t;
		}
		if ( material.m_bPremultiplied )
		{
			// Weighted as the colour is: what is laid over fogs by its alpha, what is added fades out.
			vecFog = vecFog * ( material.m_bAdditive ? 0.0f : color[ 3 ] );
		}
		color[ 0 ] += ( vecFog.m_flX - color[ 0 ] ) * flAmount;
		color[ 1 ] += ( vecFog.m_flY - color[ 1 ] ) * flAmount;
		color[ 2 ] += ( vecFog.m_flZ - color[ 2 ] ) * flAmount;
	}
	if ( options.m_nMode == RasterMode_t::RASTER_MODE_LIGHTING && options.m_flMonitorGamma != 2.2f )
	{
		// mat_monitorgamma, last of all as the game's gamma ramp: below 2.2 brighter.
		const float flPower = options.m_flMonitorGamma / 2.2f;
		for ( std::size_t i = 0; i < 3; i++ )
		{
			color[ i ] = std::pow( std::max( color[ i ], 0.0f ), flPower );
		}
	}
	if ( ( options.m_nMode == RasterMode_t::RASTER_MODE_FLAT || options.m_nMode == RasterMode_t::RASTER_MODE_TEXTURED_SHADED ) && !material.m_bUnlit )
	{
		const float flShade = FaceShade( input.m_vecNormal, options.m_vecFaceShade, options.m_vecFaceShadeBack );
		color[ 0 ] *= flShade;
		color[ 1 ] *= flShade;
		color[ 2 ] *= flShade;
	}
	if ( material.m_bGrid && !input.m_bSkyPass && options.m_flGrid > 0.0f )
	{
		AddGrid( color, input, options );
	}
	if ( input.m_bInstance )
	{
		color[ 0 ] += ( options.m_vecInstance.m_flX - color[ 0 ] ) * options.m_flInstanceTint;
		color[ 1 ] += ( options.m_vecInstance.m_flY - color[ 1 ] ) * options.m_flInstanceTint;
		color[ 2 ] += ( options.m_vecInstance.m_flZ - color[ 2 ] ) * options.m_flInstanceTint;
	}
	if ( input.m_bInvalid )
	{
		color[ 0 ] += ( options.m_vecInvalid.m_flX - color[ 0 ] ) * options.m_flInvalidTint;
		color[ 1 ] += ( options.m_vecInvalid.m_flY - color[ 1 ] ) * options.m_flInvalidTint;
		color[ 2 ] += ( options.m_vecInvalid.m_flZ - color[ 2 ] ) * options.m_flInvalidTint;
	}
	// A particle's quad is mostly see-through: tinted, the whole square would show, not the
	// particle. Its system shows it is selected by its own handles.
	if ( input.m_bSelected && !material.m_bVertexColor )
	{
		color[ 0 ] += ( options.m_vecSelection.m_flX - color[ 0 ] ) * options.m_flSelectionTint;
		color[ 1 ] += ( options.m_vecSelection.m_flY - color[ 1 ] ) * options.m_flSelectionTint;
		color[ 2 ] += ( options.m_vecSelection.m_flZ - color[ 2 ] ) * options.m_flSelectionTint;
	}
	return color;
}

//-----------------------------------------------------------------------------
// Purpose: In floats, as the card works it out.
//-----------------------------------------------------------------------------
std::array<float, 4> WorldGridAt( std::array<float, 2> at, std::array<float, 2> footprint, float flGrid, const std::array<std::array<float, 4>, 3> &colors )
{
	std::array<float, 4> sum{};
	for ( std::size_t nLevel = 0; nLevel < 3; nLevel++ )
	{
		const float flSpacing = nLevel == 0 ? flGrid : nLevel == 1 ? 64.0f
																   : 1024.0f;
		if ( nLevel > 0 && flSpacing <= flGrid )
		{
			continue;
		}
		float flLine = 0.0f;
		for ( std::size_t a = 0; a < 2; a++ )
		{
			const float flPixel = std::max( footprint[ a ], 1.0e-6f );
			const float flDistance = std::abs( at[ a ] - flSpacing * std::floor( at[ a ] / flSpacing + 0.5f ) );
			flLine = std::max( flLine, std::clamp( 1.5f - flDistance / flPixel, 0.0f, 1.0f ) * std::clamp( ( flSpacing / flPixel - 4.0f ) / 4.0f, 0.0f, 1.0f ) );
		}
		const std::array<float, 4> &level = colors[ nLevel ];
		const float flAmount = level[ 3 ] * flLine;
		for ( std::size_t i = 0; i < 3; i++ )
		{
			sum[ i ] = sum[ i ] * ( 1.0f - flAmount ) + level[ i ] * flAmount;
		}
		sum[ 3 ] = sum[ 3 ] * ( 1.0f - flAmount ) + flAmount;
	}
	return sum;
}

//-----------------------------------------------------------------------------
// Purpose: In floats, as the card works it out.
//-----------------------------------------------------------------------------
void AddGrid( std::array<float, 4> &color, const ShadeInput_t &input, const ShadeOptions_t &options )
{
	const float flPixel = Length( input.m_vecDirection ) * options.m_flGridPerDistance + options.m_flGridPixel;
	if ( flPixel <= 0.0f )
	{
		return;
	}
	const std::array<float, 3> world{ input.m_vecWorld.m_flX, input.m_vecWorld.m_flY, input.m_vecWorld.m_flZ };
	const std::array<float, 3> normal{ input.m_vecNormal.m_flX, input.m_vecNormal.m_flY, input.m_vecNormal.m_flZ };
	// How near a plane of the level the point is, in pixels along the face: a plane a face lies
	// in (or nearly) draws no line on it.
	const auto line = [ & ]( std::size_t a, float flSpacing ) {
		const float flAcross = std::sqrt( std::max( 1.0f - normal[ a ] * normal[ a ], 0.0f ) );
		if ( flAcross < 0.02f )
		{
			return 0.0f;
		}
		const float flDistance = std::abs( world[ a ] - flSpacing * std::floor( world[ a ] / flSpacing + 0.5f ) ) / flAcross;
		return std::clamp( 1.5f - flDistance / flPixel, 0.0f, 1.0f );
	};
	const float flGrid = options.m_flGrid;
	// On a light face the lines go dark (a quarter of their colour), so they show on both.
	const float flShade = 0.2126f * color[ 0 ] + 0.7152f * color[ 1 ] + 0.0722f * color[ 2 ] > 0.5f ? 0.25f : 1.0f;
	for ( std::size_t nLevel = 0; nLevel < 3; nLevel++ )
	{
		const float flSpacing = nLevel == 0 ? flGrid : nLevel == 1 ? 64.0f
																   : 1024.0f;
		if ( nLevel > 0 && flSpacing <= flGrid )
		{
			continue;
		}
		const std::array<float, 4> &level = options.m_GridColors[ nLevel ];
		const float flFade = std::clamp( ( flSpacing / flPixel - 4.0f ) / 4.0f, 0.0f, 1.0f );
		const float flLine = std::max( std::max( line( 0, flSpacing ), line( 1, flSpacing ) ), line( 2, flSpacing ) );
		const float flAmount = level[ 3 ] * flFade * flLine;
		for ( std::size_t i = 0; i < 3; i++ )
		{
			color[ i ] += ( level[ i ] * flShade - color[ i ] ) * flAmount;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool IsRefracting( const ShadeMaterial_t &material, const ShadeOptions_t &options )
{
	return material.m_bRefract && options.m_nMode != RasterMode_t::RASTER_MODE_FLAT && options.m_nMode != RasterMode_t::RASTER_MODE_WIREFRAME;
}

//-----------------------------------------------------------------------------
// Purpose: The normal map's direction is taken across the face along two directions at right
//          angles to its normal (as Helpers' Across picks them), so it bends the reflection the
//          same way in both renderers whatever the face's texture axes.
//-----------------------------------------------------------------------------
RefractColor_t ShadeRefract( const ShadeMaterial_t &material, const ShadeInput_t &input, const ShadeOptions_t &options )
{
	RefractColor_t out;
	const int nWidth = material.m_pBase ? material.m_pBase->m_nWidth : material.m_nWidth;
	const int nHeight = material.m_pBase ? material.m_pBase->m_nHeight : material.m_nHeight;
	const float flWidth = static_cast<float>( std::max( nWidth, 1 ) );
	const float flHeight = static_cast<float>( std::max( nHeight, 1 ) );
	const float u = input.m_Texel[ 0 ] / flWidth;
	const float v = input.m_Texel[ 1 ] / flHeight;
	const CVec3 vecFace = input.m_vecNormal;
	CVec3 vecNormal = vecFace;
	if ( material.m_pBase )
	{
		// The normal map moves as $bumptransform says (water's TextureScroll), as the base
		// texture's transform moves it in ShadeFragment.
		ShadeInput_t moved = input;
		const auto &t = material.m_UvTransform;
		moved.m_Texel = { ( t[ 0 ] * u + t[ 1 ] * v + t[ 4 ] ) * flWidth, ( t[ 2 ] * u + t[ 3 ] * v + t[ 5 ] ) * flHeight };
		const std::array<float, 4> bump = SampleFiltered( *material.m_pBase, moved.m_Texel, moved, options );
		const CVec3 vecSide = std::abs( vecFace.m_flZ ) < 0.9f ? CVec3{ 0, 0, 1 } : CVec3{ 1, 0, 0 };
		const CVec3 vecU = Normalized( Cross( vecFace, vecSide ) );
		const CVec3 vecV = Cross( vecFace, vecU );
		vecNormal = Normalized( vecU * ( bump[ 0 ] * 2.0f - 1.0f ) + vecV * ( bump[ 1 ] * 2.0f - 1.0f ) + vecFace * ( bump[ 2 ] * 2.0f - 1.0f ) );
	}
	out.m_vecTint = material.m_vecRefractTint;
	if ( material.m_pBase2 )
	{
		// The tint texture across the face as the normal map is, at its own size.
		const std::array<float, 2> texel{ u * static_cast<float>( std::max( material.m_pBase2->m_nWidth, 1 ) ), v * static_cast<float>( std::max( material.m_pBase2->m_nHeight, 1 ) ) };
		const std::array<float, 4> tint = SampleFiltered( *material.m_pBase2, texel, input, options );
		out.m_vecTint = CVec3{ out.m_vecTint.m_flX * tint[ 0 ], out.m_vecTint.m_flY * tint[ 1 ], out.m_vecTint.m_flZ * tint[ 2 ] };
	}
	if ( material.m_bEnvMap && Length( input.m_vecDirection ) > 1.0e-6f )
	{
		const CVec3 vecView = Normalized( input.m_vecDirection );
		const float flFacing = std::max( 0.0f, -Dot( vecView, vecNormal ) );
		const float flFresnel = 0.1f + 0.9f * std::pow( 1.0f - flFacing, 5.0f );
		const CVec3 vecReflected = vecView - vecNormal * ( 2.0f * Dot( vecView, vecNormal ) );
		CVec3 vecEnv{ 0.25f, 0.25f, 0.25f };
		const sky::CCube *pCube = material.m_bReflectsSky || !options.m_pEnvMap ? options.m_pSky : options.m_pEnvMap;
		if ( pCube )
		{
			const std::array<float, 3> sky = sky::Sample( *pCube, vecReflected, pCube == options.m_pSky ? options.m_pSkyTransforms : nullptr );
			vecEnv = CVec3{ sky[ 0 ] / 255.0f, sky[ 1 ] / 255.0f, sky[ 2 ] / 255.0f };
		}
		out.m_vecReflection = CVec3{ vecEnv.m_flX * material.m_vecEnvTint.m_flX, vecEnv.m_flY * material.m_vecEnvTint.m_flY, vecEnv.m_flZ * material.m_vecEnvTint.m_flZ } * flFresnel;
	}
	if ( input.m_bSelected )
	{
		// Toward the selection's colour, as ShadeFragment tints a selected face.
		out.m_vecTint += ( options.m_vecSelection - out.m_vecTint ) * options.m_flSelectionTint;
	}
	return out;
}

} // namespace vt::map
