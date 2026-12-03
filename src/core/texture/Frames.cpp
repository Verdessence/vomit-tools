//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Frames.h.
//
//===========================================================================//
#include "texture/Frames.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>

namespace vt::texture
{

//-----------------------------------------------------------------------------
// Purpose: How long the animation runs, in milliseconds.
//-----------------------------------------------------------------------------
int AnimationLength( std::span<const int> delays )
{
	return std::accumulate( delays.begin(), delays.end(), 0 );
}

//-----------------------------------------------------------------------------
// Purpose: Its frames a second, on average; 10 for one that says nothing of its timing.
//-----------------------------------------------------------------------------
float AnimationRate( std::span<const int> delays )
{
	const int nLength = AnimationLength( delays );
	return nLength > 0 ? static_cast<float>( delays.size() ) * 1000.0f / static_cast<float>( nLength ) : 10.0f;
}

//-----------------------------------------------------------------------------
// Purpose: Whether its frames show for different times. Rounding in the files (GIFs count in
//          hundredths) makes neighbours a few milliseconds apart, which doesn't count.
//-----------------------------------------------------------------------------
bool DelaysVary( std::span<const int> delays )
{
	if ( delays.empty() )
	{
		return false;
	}
	const auto [ pLow, pHigh ] = std::minmax_element( delays.begin(), delays.end() );
	return *pHigh - *pLow > 10;
}

//-----------------------------------------------------------------------------
// Purpose: The frames a pick keeps, and the rate that keeps the animation's speed.
//-----------------------------------------------------------------------------
PickedFrames_t PickFrames( std::span<const int> delays, const FramePick_t &pick )
{
	PickedFrames_t out;
	const int nCount = static_cast<int>( delays.size() );
	if ( nCount == 0 )
	{
		return out;
	}
	const int nFirst = std::clamp( pick.m_nFirst, 0, nCount - 1 );
	const int nLast = pick.m_nLast < 0 ? nCount - 1 : std::clamp( pick.m_nLast, nFirst, nCount - 1 );
	if ( pick.m_flRate > 0.0f )
	{
		// The frame showing at each tick of the new rate, from the stretch's start to its end.
		int nStart = 0;
		for ( int i = 0; i < nFirst; i++ )
		{
			nStart += delays[ i ];
		}
		int nLength = 0;
		for ( int i = nFirst; i <= nLast; i++ )
		{
			nLength += std::max( 1, delays[ i ] );
		}
		const double flStep = 1000.0 / pick.m_flRate;
		int nFrame = nFirst;
		double flFrameEnd = nStart + std::max( 1, delays[ nFrame ] );
		for ( double t = nStart; t < nStart + nLength - 0.001; t += flStep )
		{
			while ( t >= flFrameEnd && nFrame < nLast )
			{
				nFrame++;
				flFrameEnd += std::max( 1, delays[ nFrame ] );
			}
			out.m_Frames.push_back( nFrame );
		}
		if ( out.m_Frames.empty() )
		{
			out.m_Frames.push_back( nFirst );
		}
		out.m_flRate = pick.m_flRate;
	}
	else
	{
		const int nStep = std::max( 1, pick.m_nStep );
		int nLength = 0;
		for ( int i = nFirst; i <= nLast; i += nStep )
		{
			out.m_Frames.push_back( i );
		}
		for ( int i = nFirst; i <= nLast; i++ )
		{
			nLength += delays[ i ];
		}
		// The frames kept share the stretch's time.
		out.m_flRate = nLength > 0 ? static_cast<float>( out.m_Frames.size() ) * 1000.0f / static_cast<float>( nLength ) : 10.0f / static_cast<float>( nStep );
	}
	if ( pick.m_bReverse )
	{
		std::reverse( out.m_Frames.begin(), out.m_Frames.end() );
	}
	if ( pick.m_bPingPong && out.m_Frames.size() > 2 )
	{
		// Back again without showing either end twice, so the loop has no stall.
		for ( std::size_t i = out.m_Frames.size() - 2; i > 0; i-- )
		{
			out.m_Frames.push_back( out.m_Frames[ i ] );
		}
	}
	return out;
}

} // namespace vt::texture
