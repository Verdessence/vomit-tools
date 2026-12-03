//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The compiled map's lumps as typed records, read by the Rust reader (vt_bsp.h): as
//          many whole records as a lump holds, each field read little-endian. For the bsp
//          sources only (the Rust library is the core's own).
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <vt_bsp.h>

namespace vt::bsp
{

// liblzma for the Rust reader (Bsp.cpp).
bool UnpackLzmaForRust( void *pContext, const std::uint8_t *pProperties, const std::uint8_t *pPacked, std::size_t nPackedSize, std::uint8_t *pOut, std::size_t nOutSize );

// A lump's records of one kind; nLeafStride is a leaf's size in this map (32, or 56 for the
// first leaf version) and only leaves read it.
template <typename T>
[[nodiscard]] std::vector<T> ReadRecords( VtRsBspKind_t nKind, std::span<const std::byte> lump, std::size_t nLeafStride = 32 )
{
	const VtRsBspRecords_t *pRecords = vt_rs_bsp_records( nKind, reinterpret_cast<const std::uint8_t *>( lump.data() ), lump.size(), nLeafStride );
	std::vector<T> records;
	if ( pRecords->m_nRecordSize == sizeof( T ) && pRecords->m_nCount > 0 )
	{
		records.resize( pRecords->m_nCount );
		std::memcpy( records.data(), pRecords->m_pData, pRecords->m_nCount * sizeof( T ) );
	}
	vt_rs_bsp_records_free( pRecords );
	return records;
}

// A record by index; all zero past the lump's end, as a damaged map's references may point.
template <typename T>
[[nodiscard]] T RecordAt( const std::vector<T> &records, std::size_t nIndex )
{
	return nIndex < records.size() ? records[ nIndex ] : T{};
}

} // namespace vt::bsp
