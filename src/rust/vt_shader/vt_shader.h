//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Rust .vcs reader's C interface (src/rust/vt_shader/src/ffi.rs). The layouts
//          match the Rust #[repr(C)] structs field for field. LZMA blocks are unpacked by the
//          caller's function (liblzma, through bsp::UnpackLzma).
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <cstdint>

extern "C"
{

	// True when out_size bytes came out of the packed ones.
	using VtRsUnpackLzma_t = bool ( * )( void *pContext, const std::uint8_t *pProperties, const std::uint8_t *pPacked, std::size_t nPackedSize, std::uint8_t *pOut, std::size_t nOutSize );

	struct VtRsVcsCombo_t
	{
		std::uint32_t m_nStatic;
		std::uint32_t m_nDynamic;
		const std::uint32_t *m_pTokens;
		std::size_t m_nTokens;
	};

	struct VtRsVcsAlias_t
	{
		std::uint32_t m_nStatic;
		std::uint32_t m_nSource;
	};

	struct VtRsVcs_t
	{
		std::int32_t m_nVersion;
		std::int32_t m_nTotalCombos;
		std::int32_t m_nDynamicCombos;
		std::uint32_t m_nFlags;
		std::uint32_t m_nCentroidMask;
		std::uint32_t m_nSourceCrc;
		const VtRsVcsCombo_t *m_pCombos;
		std::size_t m_nCombos;
		const VtRsVcsAlias_t *m_pAliases;
		std::size_t m_nAliases;
		const char *m_pszError; // UTF-8, m_nErrorSize bytes; null when the file was read
		std::size_t m_nErrorSize;
	};

	// Never null; freed with vt_rs_vcs_free.
	const VtRsVcs_t *vt_rs_vcs_read( const std::uint8_t *pBytes, std::size_t nSize, VtRsUnpackLzma_t pfnUnpack, void *pContext );
	void vt_rs_vcs_free( const VtRsVcs_t *pFile );
}
