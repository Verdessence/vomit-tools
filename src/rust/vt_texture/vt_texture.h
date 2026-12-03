//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Rust VTF reader's C interface (src/rust/vt_texture/src/ffi.rs). The layouts
//          match the Rust #[repr(C)] structs field for field.
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <cstdint>

extern "C"
{

	struct VtRsVtfResource_t
	{
		std::uint8_t m_Tag[ 3 ];
		std::uint8_t m_nFlags;
		std::uint32_t m_nValue;
	};

	struct VtRsVtf_t
	{
		std::int32_t m_nVersionMajor;
		std::int32_t m_nVersionMinor;
		std::int32_t m_nWidth;
		std::int32_t m_nHeight;
		std::int32_t m_nDepth;
		std::uint32_t m_nFlags;
		std::int32_t m_nFrames;
		std::int32_t m_nFirstFrame;
		std::int32_t m_nFaces;
		std::int32_t m_nMipCount;
		std::int32_t m_nFormat;
		std::int32_t m_nLowResFormat;
		std::int32_t m_nLowResWidth;
		std::int32_t m_nLowResHeight;
		float m_vecReflectivity[ 3 ];
		float m_flBumpScale;
		std::size_t m_nImageOffset;
		const VtRsVtfResource_t *m_pResources;
		std::size_t m_nResources;
		const char *m_pszError; // UTF-8, m_nErrorSize bytes; null when the file was read
		std::size_t m_nErrorSize;
	};

	// What the decoders return.
	inline constexpr std::int32_t VT_RS_DECODE_OK = 0;
	inline constexpr std::int32_t VT_RS_DECODE_UNSUPPORTED = 1; // a format of unknown size, or P8
	inline constexpr std::int32_t VT_RS_DECODE_CUT_OFF = 2;     // fewer bytes than the image needs
	inline constexpr std::int32_t VT_RS_DECODE_BAD_OUTPUT = 3;  // the output isn't width x height x 4

	// Never null; freed with vt_rs_vtf_free.
	const VtRsVtf_t *vt_rs_vtf_read( const std::uint8_t *pBytes, std::size_t nSize );
	void vt_rs_vtf_free( const VtRsVtf_t *pFile );
	// One image into pOut: width x height x 4 bytes (RGBA8), or floats (light values).
	std::int32_t vt_rs_vtf_decode( std::int32_t nFormat, std::int32_t nWidth, std::int32_t nHeight, const std::uint8_t *pBytes, std::size_t nSize, std::uint8_t *pOut, std::size_t nOutSize );
	std::int32_t vt_rs_vtf_decode_float( std::int32_t nFormat, std::int32_t nWidth, std::int32_t nHeight, const std::uint8_t *pBytes, std::size_t nSize, float *pOut, std::size_t nOutCount );
}
