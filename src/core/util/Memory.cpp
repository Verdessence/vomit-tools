//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Memory.h.
//
//===========================================================================//
#include "Memory.h"

#include <cstdio>
#include <cstdlib> // defines __GLIBC__ where it applies

#if defined( __GLIBC__ )
#include <malloc.h>
#endif

namespace vt
{

//-----------------------------------------------------------------------------
// Purpose: malloc_trim goes through every arena (each thread's too) and hands back the pages
//          that hold nothing, not only the top of the heap.
//-----------------------------------------------------------------------------
void ReleaseFreedMemory()
{
#if defined( __GLIBC__ )
	malloc_trim( 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Blocks from 4 MB come straight from the system and go straight back; a heap gives back
//          its free top once it is past 4 MB. Setting either stops glibc moving both.
//-----------------------------------------------------------------------------
void TuneAllocator()
{
#if defined( __GLIBC__ )
	constexpr int THRESHOLD = 4 * 1024 * 1024;
	mallopt( M_MMAP_THRESHOLD, THRESHOLD );
	mallopt( M_TRIM_THRESHOLD, THRESHOLD );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: mallinfo2 adds up every arena: what is handed out from them plus the blocks that
//          came straight from the system. The environment is read once.
//-----------------------------------------------------------------------------
void ProbeMemory( const char *pszWhere )
{
#if defined( __GLIBC__ )
	static const bool bOn = std::getenv( "VOMIT_TOOLS_MEMORY_PROBES" ) != nullptr;
	if ( !bOn )
	{
		return;
	}
	static long long nLast = 0;
	const struct mallinfo2 info = mallinfo2();
	const long long nMb = static_cast<long long>( ( info.uordblks + info.hblkhd ) / ( 1024 * 1024 ) );
	std::fprintf( stderr, "memory: %s: %lld MB (%+lld)\n", pszWhere, nMb, nMb - nLast );
	nLast = nMb;
#else
	(void)pszWhere;
#endif
}

} // namespace vt
