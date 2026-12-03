//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Bsp.h.
//
//===========================================================================//
#include "Bsp.h"

#include <sourcepp/crypto/MD5.h>

#include <algorithm>
#include <cstring>
#include <fstream>

#include <lzma.h>

#include "bsp/Lumps.h"
#include "vfs/Vfs.h"

namespace fs = std::filesystem;

namespace vt::bsp
{

namespace
{

// Ident, version, 64 lumps of four 32-bit fields, map revision.
constexpr std::size_t HEADER_SIZE = 4 + 4 + LUMP_COUNT * 16 + 4;

constexpr std::array<std::string_view, LUMP_COUNT> LUMP_NAMES{
	"Entities", "Planes", "Texture Data", "Vertices", "Visibility", "Nodes", "Texture Info", "Faces",
	"Lighting", "Occlusion", "Leaves", "Face IDs", "Edges", "Surface Edges", "Models", "World Lights",
	"Leaf Faces", "Leaf Brushes", "Brushes", "Brush Sides", "Areas", "Area Portals", "Portals", "Clusters",
	"Portal Vertices", "Cluster Portals", "Displacement Info", "Original Faces", "Physics Displacements", "Physics Collision", "Vertex Normals", "Vertex Normal Indices",
	"Displacement Lightmap Alphas", "Displacement Vertices", "Displacement Lightmap Sample Positions", "Game Lump", "Leaf Water Data", "Primitives", "Primitive Vertices", "Primitive Indices",
	"Pakfile", "Clip Portal Vertices", "Cubemaps", "Texture Names", "Texture Name Table", "Overlays", "Leaf Distance to Water", "Face Macro Texture Info",
	"Displacement Triangles", "Physics Collision Surface", "Water Overlays", "Leaf Ambient Index (HDR)", "Leaf Ambient Index", "Lighting (HDR)", "World Lights (HDR)", "Leaf Ambient Lighting (HDR)",
	"Leaf Ambient Lighting", "Xbox Pakfile", "Faces (HDR)", "Map Flags", "Overlay Fades", "Overlay System Levels", "Physics Level", "Displacement Multiblend"
};

//-----------------------------------------------------------------------------
// Purpose: Stored bytes unpacked by the Rust reader: a compressed lump ("LZMA", its sizes,
//          the properties, the stream), or with bOnlyIfCompressed, bytes that may be one.
//-----------------------------------------------------------------------------
std::optional<std::vector<std::byte>> Unpack( std::span<const std::byte> stored, bool bOnlyIfCompressed )
{
	const VtRsBspBytes_t *pBytes = vt_rs_bsp_unpack( reinterpret_cast<const std::uint8_t *>( stored.data() ), stored.size(), bOnlyIfCompressed, &UnpackLzmaForRust, nullptr );
	std::optional<std::vector<std::byte>> out;
	if ( pBytes->m_bOk )
	{
		const auto bytes = std::as_bytes( std::span( pBytes->m_pData, pBytes->m_nSize ) );
		out.emplace( bytes.begin(), bytes.end() );
	}
	vt_rs_bsp_bytes_free( pBytes );
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: The Rust reader's lump files as ours.
//-----------------------------------------------------------------------------
std::vector<LumpFile_t> TakeLumpFiles( const VtRsBspLumpFiles_t *pFiles )
{
	std::vector<LumpFile_t> lumps;
	for ( std::size_t i = 0; i < pFiles->m_nCount; i++ )
	{
		const VtRsBspLumpFile_t &file = pFiles->m_pFiles[ i ];
		LumpFile_t &lump = lumps.emplace_back();
		lump.m_szPath.assign( file.m_pPath, file.m_nPathSize );
		lump.m_nLump = file.m_nLump;
		lump.m_nRevision = file.m_nRevision;
		const auto data = std::as_bytes( std::span( file.m_pData, file.m_nDataSize ) );
		lump.m_Data.assign( data.begin(), data.end() );
	}
	vt_rs_bsp_lump_files_free( pFiles );
	return lumps;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::vector<std::byte>> ReadLump( std::span<const std::byte> file, const Lump_t &lump )
{
	if ( static_cast<std::uint64_t>( lump.m_nOffset ) + lump.m_nLength > file.size() )
	{
		return std::nullopt;
	}
	const auto stored = file.subspan( lump.m_nOffset, lump.m_nLength );
	if ( lump.m_nUncompressed != 0 )
	{
		return Unpack( stored, false );
	}
	return std::vector<std::byte>( stored.begin(), stored.end() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::vector<std::byte>> UnpackIfCompressed( std::span<const std::byte> stored )
{
	return Unpack( stored, true );
}

//-----------------------------------------------------------------------------
// Purpose: Valve's streams often have no end marker, so the unpacked size is what stops the
//          decoder; it goes in the .lzma file header (properties, then that size as 64 bits)
//          that liblzma's decoder reads.
//-----------------------------------------------------------------------------
std::optional<std::vector<std::byte>> UnpackLzma( std::span<const std::byte> properties, std::span<const std::byte> stream, std::uint64_t nUnpacked )
{
	if ( properties.size() != 5 )
	{
		return std::nullopt;
	}
	std::vector<std::uint8_t> input( 13 );
	std::memcpy( input.data(), properties.data(), 5 );
	std::memcpy( input.data() + 5, &nUnpacked, 8 );
	input.insert( input.end(), reinterpret_cast<const std::uint8_t *>( stream.data() ), reinterpret_cast<const std::uint8_t *>( stream.data() ) + stream.size() );

	std::vector<std::byte> out( nUnpacked );
	lzma_stream decoder = LZMA_STREAM_INIT;
	if ( lzma_alone_decoder( &decoder, UINT64_MAX ) != LZMA_OK )
	{
		return std::nullopt;
	}
	decoder.next_in = input.data();
	decoder.avail_in = input.size();
	decoder.next_out = reinterpret_cast<std::uint8_t *>( out.data() );
	decoder.avail_out = out.size();
	const lzma_ret nResult = lzma_code( &decoder, LZMA_FINISH );
	const bool bWhole = ( nResult == LZMA_STREAM_END || nResult == LZMA_OK ) && decoder.avail_out == 0;
	lzma_end( &decoder );
	return bWhole ? std::optional( std::move( out ) ) : std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: liblzma for the Rust reader (VtRsBspUnpackLzma_t). The Rust has no LZMA of its
//          own, so the workspace needs no crates from outside.
//-----------------------------------------------------------------------------
bool UnpackLzmaForRust( void *, const std::uint8_t *pProperties, const std::uint8_t *pPacked, std::size_t nPackedSize, std::uint8_t *pOut, std::size_t nOutSize )
{
	const auto out = UnpackLzma( std::as_bytes( std::span( pProperties, 5 ) ), std::as_bytes( std::span( pPacked, nPackedSize ) ), nOutSize );
	if ( !out || out->size() != nOutSize )
	{
		return false;
	}
	std::memcpy( pOut, out->data(), nOutSize );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string_view Entity_t::Get( std::string_view szKey ) const
{
	for ( const auto &[ key, value ] : m_KeyValues )
	{
		if ( key == szKey )
		{
			return value;
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string LumpName( int nIndex )
{
	if ( nIndex >= 0 && nIndex < LUMP_COUNT )
	{
		return std::string( LUMP_NAMES[ static_cast<std::size_t>( nIndex ) ] );
	}
	return "Lump " + std::to_string( nIndex );
}

//-----------------------------------------------------------------------------
// Purpose: Read by the Rust reader (bsp::parse_entities), then copied.
//-----------------------------------------------------------------------------
std::vector<Entity_t> ParseEntities( std::string_view szText )
{
	const VtRsBspEntities_t *pRead = vt_rs_bsp_entities( szText.data(), szText.size() );
	std::vector<Entity_t> entities( pRead->m_nCount );
	std::size_t nPair = 0;
	for ( std::size_t i = 0; i < pRead->m_nCount; i++ )
	{
		entities[ i ].m_KeyValues.reserve( pRead->m_pPairCounts[ i ] );
		for ( std::uint32_t k = 0; k < pRead->m_pPairCounts[ i ] && nPair < pRead->m_nPairs; k++, nPair++ )
		{
			const VtRsBspPair_t &pair = pRead->m_pPairs[ nPair ];
			entities[ i ].m_KeyValues.emplace_back( std::string( pair.m_pKey, pair.m_nKeySize ), std::string( pair.m_pValue, pair.m_nValueSize ) );
		}
	}
	vt_rs_bsp_entities_free( pRead );
	return entities;
}

//-----------------------------------------------------------------------------
// Purpose: Only the header and the lumps kept are read: a big map is hundreds of megabytes,
//          most of them faces and light nothing here looks at.
//-----------------------------------------------------------------------------
std::optional<CBsp> CBsp::Load( const fs::path &file, std::string *pError, bool bPakfile )
{
	std::ifstream in( file, std::ios::binary );
	if ( !in )
	{
		if ( pError )
		{
			*pError = "could not open " + vfs::ToUtf8( file );
		}
		return std::nullopt;
	}
	in.seekg( 0, std::ios::end );
	const auto nSize = static_cast<std::uint64_t>( std::max<std::streamoff>( in.tellg(), 0 ) );
	in.seekg( 0 );
	std::vector<std::byte> header( std::min<std::uint64_t>( nSize, HEADER_SIZE ) );
	in.read( reinterpret_cast<char *>( header.data() ), static_cast<std::streamsize>( header.size() ) );
	if ( !in )
	{
		header.clear();
	}
	return Build(
		header, nSize,
		[ &in ]( const Lump_t &lump ) -> std::optional<std::vector<std::byte>> {
			std::vector<std::byte> stored( lump.m_nLength );
			in.clear();
			in.seekg( static_cast<std::streamoff>( lump.m_nOffset ) );
			if ( !in.read( reinterpret_cast<char *>( stored.data() ), static_cast<std::streamsize>( stored.size() ) ) )
			{
				return std::nullopt;
			}
			return stored;
		},
		bPakfile, pError );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<CBsp> CBsp::Parse( std::span<const std::byte> bytes, std::string *pError )
{
	return Build(
		bytes.first( std::min<std::size_t>( bytes.size(), HEADER_SIZE ) ), bytes.size(),
		[ bytes ]( const Lump_t &lump ) -> std::optional<std::vector<std::byte>> {
			const auto stored = bytes.subspan( lump.m_nOffset, lump.m_nLength );
			return std::vector<std::byte>( stored.begin(), stored.end() );
		},
		true, pError );
}

//-----------------------------------------------------------------------------
// Purpose: Left 4 Dead 2's version 21 maps put each lump's version before its offset; the order
//          that keeps every lump inside the file is the one used. pfnStored gives a lump's
//          bytes as the file has them.
//-----------------------------------------------------------------------------
std::optional<CBsp> CBsp::Build( std::span<const std::byte> header, std::uint64_t nFileSize, const std::function<std::optional<std::vector<std::byte>>( const Lump_t & )> &pfnStored, bool bPakfile, std::string *pError )
{
	const auto fail = [ & ]( const char *pszWhy ) -> std::optional<CBsp> {
		if ( pError )
		{
			*pError = pszWhy;
		}
		return std::nullopt;
	};
	VtRsBspHeader_t read{};
	switch ( vt_rs_bsp_header( reinterpret_cast<const std::uint8_t *>( header.data() ), header.size(), nFileSize, &read ) )
	{
		case VT_RS_BSP_OK:
			break;
		case VT_RS_BSP_OUTSIDE_THE_FILE:
			return fail( "the map's lump table points outside the file; it may be cut short" );
		default:
			return fail( "not a Source map (no VBSP header)" );
	}
	CBsp bsp;
	bsp.m_nVersion = read.m_nVersion;
	bsp.m_nRevision = read.m_nRevision;
	for ( int i = 0; i < LUMP_COUNT; i++ )
	{
		const VtRsBspLump_t &from = read.m_Lumps[ i ];
		bsp.m_Lumps[ static_cast<std::size_t>( i ) ] = { i, from.m_nOffset, from.m_nLength, from.m_nVersion, from.m_nUncompressed };
	}

	// A lump's bytes, unpacked when compressed; nullopt when that fails.
	const auto lumpBytes = [ & ]( int nLump ) -> std::optional<std::vector<std::byte>> {
		const Lump_t &lump = bsp.m_Lumps[ static_cast<std::size_t>( nLump ) ];
		auto stored = pfnStored( lump );
		if ( !stored || lump.m_nUncompressed == 0 )
		{
			return stored;
		}
		return Unpack( *stored, false );
	};
	if ( const auto text = lumpBytes( LUMP_ENTITIES ) )
	{
		bsp.m_Entities = ParseEntities( std::string_view( reinterpret_cast<const char *>( text->data() ), text->size() ) );
		bsp.m_bEntitiesRead = true;
	}
	if ( bPakfile )
	{
		if ( auto zip = lumpBytes( LUMP_PAKFILE ) )
		{
			bsp.m_Pakfile = std::move( *zip );
		}
	}
	return bsp;
}

} // namespace vt::bsp

namespace vt::bsp
{

//-----------------------------------------------------------------------------
// Purpose: The lumps' bytes one after the other, then hashed.
//-----------------------------------------------------------------------------
std::optional<std::array<std::uint8_t, 16>> MapHash( std::span<const std::byte> file )
{
	const std::optional<CBsp> bsp = CBsp::Parse( file );
	if ( !bsp )
		return std::nullopt;
	std::vector<std::byte> lumps;
	for ( const Lump_t &lump : bsp->GetLumps() )
	{
		if ( lump.m_nIndex == LUMP_ENTITIES || lump.m_nLength == 0 || static_cast<std::uint64_t>( lump.m_nOffset ) + lump.m_nLength > file.size() )
			continue;
		lumps.insert( lumps.end(), file.begin() + lump.m_nOffset, file.begin() + lump.m_nOffset + lump.m_nLength );
	}
	const std::array<std::byte, 16> digest = sourcepp::crypto::computeMD5( lumps );
	std::array<std::uint8_t, 16> hash{};
	for ( std::size_t i = 0; i < hash.size(); i++ )
		hash[ i ] = static_cast<std::uint8_t>( digest[ i ] );
	return hash;
}

} // namespace vt::bsp

namespace vt::bsp
{

//-----------------------------------------------------------------------------
// Purpose: Read by the Rust reader (bsp::read_lump_file): the header says where the lump lies
//          in the file, checked against the file's size.
//-----------------------------------------------------------------------------
std::optional<LumpFile_t> ReadLumpFile( std::span<const std::byte> file, std::string_view szPath )
{
	std::vector<LumpFile_t> lumps = TakeLumpFiles( vt_rs_bsp_lump_files( reinterpret_cast<const std::uint8_t *>( file.data() ), file.size(), szPath.data(), szPath.size(), nullptr, 0, false, &UnpackLzmaForRust, nullptr ) );
	if ( lumps.empty() )
	{
		return std::nullopt;
	}
	return std::move( lumps.front() );
}

//-----------------------------------------------------------------------------
// Purpose: Read by the Rust reader (bsp::packed_lump_files), which walks the zip's central
//          directory from its end record.
//-----------------------------------------------------------------------------
std::vector<LumpFile_t> PackedLumpFiles( std::span<const std::byte> pakfile, std::string_view szMapName )
{
	return TakeLumpFiles( vt_rs_bsp_lump_files( reinterpret_cast<const std::uint8_t *>( pakfile.data() ), pakfile.size(), nullptr, 0, szMapName.data(), szMapName.size(), true, &UnpackLzmaForRust, nullptr ) );
}

//-----------------------------------------------------------------------------
// Purpose: The engine looks for <map>_l_0.lmp, _l_1.lmp... in the map's folder; any lump's
//          number may be there.
//-----------------------------------------------------------------------------
std::vector<LumpFile_t> DiskLumpFiles( const std::filesystem::path &map )
{
	std::vector<LumpFile_t> lumps;
	std::error_code ec;
	for ( const auto &entry : fs::directory_iterator( map.parent_path(), ec ) )
	{
		const std::string szName = entry.path().filename().string();
		const std::string szMap = map.stem().string();
		if ( vt_rs_bsp_lump_file_name( szName.data(), szName.size(), szMap.data(), szMap.size() ) < 0 || !entry.is_regular_file( ec ) )
		{
			continue;
		}
		std::ifstream in( entry.path(), std::ios::binary );
		std::vector<std::byte> bytes( static_cast<std::size_t>( entry.file_size( ec ) ) );
		if ( ec || !in.read( reinterpret_cast<char *>( bytes.data() ), static_cast<std::streamsize>( bytes.size() ) ) )
		{
			continue;
		}
		if ( auto lump = ReadLumpFile( bytes, entry.path().string() ) )
		{
			lumps.push_back( std::move( *lump ) );
		}
	}
	return lumps;
}

} // namespace vt::bsp
