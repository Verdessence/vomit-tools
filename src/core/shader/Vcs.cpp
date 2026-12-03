//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Vcs.h. The reading is Rust's (src/rust/vt_shader/src/vcs.rs, the layout and
//          where it was learned); this copies its result into the C++ structures.
//
//===========================================================================//
#include "Vcs.h"

#include <algorithm>
#include <cstring>

#include "bsp/Bsp.h"
#include "vt_shader.h"

namespace vt::shader
{

namespace
{

//-----------------------------------------------------------------------------
// Purpose: The reader's LZMA blocks, unpacked by liblzma: all of nOutSize bytes, or false.
//-----------------------------------------------------------------------------
bool UnpackForRust( void *, const std::uint8_t *pProperties, const std::uint8_t *pPacked, std::size_t nPackedSize, std::uint8_t *pOut, std::size_t nOutSize )
{
	const auto unpacked = bsp::UnpackLzma( { reinterpret_cast<const std::byte *>( pProperties ), 5 }, { reinterpret_cast<const std::byte *>( pPacked ), nPackedSize }, nOutSize );
	if ( !unpacked || unpacked->size() != nOutSize )
		return false;
	std::memcpy( pOut, unpacked->data(), nOutSize );
	return true;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const VcsCombo_t *VcsFile_t::Find( std::uint32_t nStatic, std::uint32_t nDynamic ) const
{
	for ( const auto &[ nThis, nSource ] : m_Aliases )
	{
		if ( nThis == nStatic )
		{
			nStatic = nSource;
			break;
		}
	}
	const auto found = std::ranges::find_if( m_Combos, [ & ]( const VcsCombo_t &combo ) { return combo.m_nStatic == nStatic && combo.m_nDynamic == nDynamic; } );
	return found != m_Combos.end() ? &*found : nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: Read by the Rust reader (src/rust/vt_shader), then copied out of it.
//-----------------------------------------------------------------------------
std::optional<VcsFile_t> ReadVcs( std::span<const std::byte> bytes, std::string *pError )
{
	const VtRsVcs_t *pRead = vt_rs_vcs_read( reinterpret_cast<const std::uint8_t *>( bytes.data() ), bytes.size(), &UnpackForRust, nullptr );
	if ( pRead->m_pszError )
	{
		if ( pError )
			*pError = std::string( pRead->m_pszError, pRead->m_nErrorSize );
		vt_rs_vcs_free( pRead );
		return std::nullopt;
	}
	VcsFile_t file;
	file.m_nVersion = pRead->m_nVersion;
	file.m_nTotalCombos = pRead->m_nTotalCombos;
	file.m_nDynamicCombos = pRead->m_nDynamicCombos;
	file.m_nFlags = pRead->m_nFlags;
	file.m_nCentroidMask = pRead->m_nCentroidMask;
	file.m_nSourceCrc = pRead->m_nSourceCrc;
	file.m_Combos.reserve( pRead->m_nCombos );
	for ( std::size_t i = 0; i < pRead->m_nCombos; i++ )
	{
		const VtRsVcsCombo_t &combo = pRead->m_pCombos[ i ];
		file.m_Combos.push_back( { combo.m_nStatic, combo.m_nDynamic, std::vector<std::uint32_t>( combo.m_pTokens, combo.m_pTokens + combo.m_nTokens ) } );
	}
	for ( std::size_t i = 0; i < pRead->m_nAliases; i++ )
		file.m_Aliases.emplace_back( pRead->m_pAliases[ i ].m_nStatic, pRead->m_pAliases[ i ].m_nSource );
	vt_rs_vcs_free( pRead );
	return file;
}

} // namespace vt::shader
