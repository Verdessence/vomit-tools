//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Bsp.h.
//
//===========================================================================//
#include "Bsp.h"

#include <sourcepp/crypto/MD5.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <fstream>

#include <lzma.h>

#include "vfs/Vfs.h"

namespace fs = std::filesystem;

namespace vt::bsp
{

namespace
{

constexpr std::uint32_t BSP_IDENT = 'V' | ( 'B' << 8 ) | ( 'S' << 16 ) | ( 'P' << 24 );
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
// Purpose: A little-endian 32-bit value at an offset the caller has checked.
//-----------------------------------------------------------------------------
std::uint32_t Read32( std::span<const std::byte> bytes, std::size_t nAt )
{
	std::uint32_t n = 0;
	std::memcpy( &n, bytes.data() + nAt, 4 );
	return n;
}

//-----------------------------------------------------------------------------
// Purpose: Reads the lump table with the fields in the given order; false when a lump lies
//          outside the file, which means the order is wrong (or the file is cut short).
//-----------------------------------------------------------------------------
bool ReadLumps( std::span<const std::byte> bytes, std::uint64_t nFileSize, bool bVersionFirst, std::array<Lump_t, LUMP_COUNT> &lumps )
{
	for ( int i = 0; i < LUMP_COUNT; i++ )
	{
		const std::size_t nAt = 8 + static_cast<std::size_t>( i ) * 16;
		Lump_t &lump = lumps[ static_cast<std::size_t>( i ) ];
		lump.m_nIndex = i;
		lump.m_nOffset = Read32( bytes, nAt + ( bVersionFirst ? 4 : 0 ) );
		lump.m_nLength = Read32( bytes, nAt + ( bVersionFirst ? 8 : 4 ) );
		lump.m_nVersion = Read32( bytes, nAt + ( bVersionFirst ? 0 : 8 ) );
		lump.m_nUncompressed = Read32( bytes, nAt + 12 );
		if ( lump.m_nLength != 0 && ( lump.m_nOffset < HEADER_SIZE || static_cast<std::uint64_t>( lump.m_nOffset ) + lump.m_nLength > nFileSize ) )
		{
			return false;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: A compressed lump: "LZMA", its size unpacked, its size packed and the 5 LZMA property
//          bytes, then the raw stream. Rewritten with the .lzma file header (properties, then
//          the unpacked size as 64 bits) that liblzma's decoder reads.
//-----------------------------------------------------------------------------
std::optional<std::vector<std::byte>> Decompress( std::span<const std::byte> lump )
{
	constexpr std::size_t VALVE_HEADER = 17;
	constexpr std::uint32_t LZMA_IDENT = 'L' | ( 'Z' << 8 ) | ( 'M' << 16 ) | ( 'A' << 24 );
	if ( lump.size() < VALVE_HEADER || Read32( lump, 0 ) != LZMA_IDENT )
	{
		return std::nullopt;
	}
	return UnpackLzma( lump.subspan( 12, 5 ), lump.subspan( VALVE_HEADER ), Read32( lump, 4 ) );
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
		return Decompress( stored );
	}
	return std::vector<std::byte>( stored.begin(), stored.end() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::vector<std::byte>> UnpackIfCompressed( std::span<const std::byte> stored )
{
	constexpr std::uint32_t LZMA_IDENT = 'L' | ( 'Z' << 8 ) | ( 'M' << 16 ) | ( 'A' << 24 );
	if ( stored.size() >= 17 && Read32( stored, 0 ) == LZMA_IDENT )
	{
		return Decompress( stored );
	}
	return std::vector<std::byte>( stored.begin(), stored.end() );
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
// Purpose: Blocks of quoted key and value pairs, ended by a zero byte. Values have no escapes:
//          outputs separate their parts with commas or an escape character instead.
//-----------------------------------------------------------------------------
std::vector<Entity_t> ParseEntities( std::string_view szText )
{
	std::vector<Entity_t> entities;
	Entity_t *pCurrent = nullptr;
	std::string szKey;
	bool bHaveKey = false;
	for ( std::size_t i = 0; i < szText.size() && szText[ i ] != '\0'; i++ )
	{
		const char ch = szText[ i ];
		if ( ch == '{' )
		{
			pCurrent = &entities.emplace_back();
			bHaveKey = false;
		}
		else if ( ch == '}' )
		{
			pCurrent = nullptr;
		}
		else if ( ch == '"' )
		{
			const std::size_t nEnd = szText.find( '"', i + 1 );
			if ( nEnd == std::string_view::npos )
			{
				break;
			}
			std::string szToken( szText.substr( i + 1, nEnd - i - 1 ) );
			i = nEnd;
			if ( !pCurrent )
			{
				continue;
			}
			if ( !bHaveKey )
			{
				szKey = std::move( szToken );
				bHaveKey = true;
			}
			else
			{
				pCurrent->m_KeyValues.emplace_back( std::move( szKey ), std::move( szToken ) );
				bHaveKey = false;
			}
		}
	}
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
	if ( header.size() < HEADER_SIZE || Read32( header, 0 ) != BSP_IDENT )
	{
		return fail( "not a Source map (no VBSP header)" );
	}
	CBsp bsp;
	bsp.m_nVersion = static_cast<int>( Read32( header, 4 ) );
	bsp.m_nRevision = static_cast<int>( Read32( header, HEADER_SIZE - 4 ) );
	if ( !ReadLumps( header, nFileSize, false, bsp.m_Lumps ) && !ReadLumps( header, nFileSize, true, bsp.m_Lumps ) )
	{
		return fail( "the map's lump table points outside the file; it may be cut short" );
	}

	// A lump's bytes, unpacked when compressed; nullopt when that fails.
	const auto lumpBytes = [ & ]( int nLump ) -> std::optional<std::vector<std::byte>> {
		const Lump_t &lump = bsp.m_Lumps[ static_cast<std::size_t>( nLump ) ];
		auto stored = pfnStored( lump );
		if ( !stored || lump.m_nUncompressed == 0 )
		{
			return stored;
		}
		return Decompress( *stored );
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

namespace
{

constexpr std::uint32_t ZIP_LOCAL = 0x04034b50;
constexpr std::uint32_t ZIP_CENTRAL = 0x02014b50;
constexpr std::uint32_t ZIP_END = 0x06054b50;
constexpr std::uint16_t ZIP_STORED = 0;
constexpr std::uint16_t ZIP_LZMA = 14;
// offset, id, version, length, map revision
constexpr std::size_t LUMP_FILE_HEADER_SIZE = 20;

//-----------------------------------------------------------------------------
// Purpose: A little-endian 16-bit value at an offset the caller has checked.
//-----------------------------------------------------------------------------
std::uint16_t Read16( std::span<const std::byte> bytes, std::size_t nAt )
{
	std::uint16_t n = 0;
	std::memcpy( &n, bytes.data() + nAt, 2 );
	return n;
}

//-----------------------------------------------------------------------------
// Purpose: A map's name as lump files are matched to it: in lowercase.
//-----------------------------------------------------------------------------
std::string LowerName( std::string_view szName )
{
	std::string szLower( szName );
	for ( char &ch : szLower )
	{
		ch = static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) );
	}
	return szLower;
}

//-----------------------------------------------------------------------------
// Purpose: The map name and lump number in a lump file's name ("maps/<map>_l_<n>.lmp",
//          any case, either slash); nullopt for any other name.
//-----------------------------------------------------------------------------
std::optional<std::pair<std::string, int>> LumpFileName( std::string_view szPath )
{
	std::string szName = LowerName( szPath );
	std::replace( szName.begin(), szName.end(), '\\', '/' );
	if ( const std::size_t nSlash = szName.rfind( '/' ); nSlash != std::string::npos )
	{
		szName.erase( 0, nSlash + 1 );
	}
	const std::size_t nMarker = szName.rfind( "_l_" );
	if ( !szName.ends_with( ".lmp" ) || nMarker == std::string::npos || nMarker == 0 )
	{
		return std::nullopt;
	}
	const std::string_view szNumber = std::string_view( szName ).substr( nMarker + 3, szName.size() - 4 - nMarker - 3 );
	int nLump = -1;
	const auto result = std::from_chars( szNumber.data(), szNumber.data() + szNumber.size(), nLump );
	if ( szNumber.empty() || result.ec != std::errc{} || result.ptr != szNumber.data() + szNumber.size() || nLump < 0 || nLump >= LUMP_COUNT )
	{
		return std::nullopt;
	}
	return std::pair{ szName.substr( 0, nMarker ), nLump };
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The header says where the lump lies in the file; it is checked against the file's
//          size, as the name is against its number.
//-----------------------------------------------------------------------------
std::optional<LumpFile_t> ReadLumpFile( std::span<const std::byte> file, std::string_view szPath )
{
	if ( file.size() < LUMP_FILE_HEADER_SIZE )
	{
		return std::nullopt;
	}
	const std::uint32_t nOffset = Read32( file, 0 );
	const std::uint32_t nLump = Read32( file, 4 );
	const std::uint32_t nLength = Read32( file, 12 );
	if ( nLump >= static_cast<std::uint32_t>( LUMP_COUNT ) || nOffset < LUMP_FILE_HEADER_SIZE || static_cast<std::uint64_t>( nOffset ) + nLength > file.size() )
	{
		return std::nullopt;
	}
	auto data = UnpackIfCompressed( file.subspan( nOffset, nLength ) );
	if ( !data )
	{
		return std::nullopt;
	}
	LumpFile_t lump;
	lump.m_szPath = std::string( szPath );
	lump.m_nLump = static_cast<int>( nLump );
	lump.m_nRevision = static_cast<int>( Read32( file, 16 ) );
	lump.m_Data = std::move( *data );
	return lump;
}

//-----------------------------------------------------------------------------
// Purpose: The zip's central directory is walked from its end record. A pakfile's offsets
//          are usually from the zip's own start, but a repacked one can count from elsewhere:
//          the gap between where the directory says it is and where it is fixes that.
//-----------------------------------------------------------------------------
std::vector<LumpFile_t> PackedLumpFiles( std::span<const std::byte> pakfile, std::string_view szMapName )
{
	std::vector<std::pair<std::string, LumpFile_t>> found;
	if ( pakfile.size() < 22 )
	{
		return {};
	}
	std::size_t nEnd = pakfile.size() - 22;
	const std::size_t nLowest = pakfile.size() > 22 + 65535 ? pakfile.size() - 22 - 65535 : 0;
	while ( Read32( pakfile, nEnd ) != ZIP_END )
	{
		if ( nEnd == nLowest )
		{
			return {};
		}
		nEnd--;
	}
	const std::size_t nEntries = Read16( pakfile, nEnd + 10 );
	const std::size_t nDirectorySize = Read32( pakfile, nEnd + 12 );
	const std::size_t nDirectoryAt = Read32( pakfile, nEnd + 16 );
	if ( nDirectorySize > nEnd )
	{
		return {};
	}
	const std::ptrdiff_t nShift = static_cast<std::ptrdiff_t>( nEnd - nDirectorySize ) - static_cast<std::ptrdiff_t>( nDirectoryAt );
	std::size_t nAt = nEnd - nDirectorySize;
	for ( std::size_t i = 0; i < nEntries && nAt + 46 <= nEnd && Read32( pakfile, nAt ) == ZIP_CENTRAL; i++ )
	{
		const std::uint16_t nMethod = Read16( pakfile, nAt + 10 );
		const std::size_t nPacked = Read32( pakfile, nAt + 20 );
		const std::size_t nUnpacked = Read32( pakfile, nAt + 24 );
		const std::size_t nName = Read16( pakfile, nAt + 28 );
		const std::size_t nNext = nAt + 46 + nName + Read16( pakfile, nAt + 30 ) + Read16( pakfile, nAt + 32 );
		const std::ptrdiff_t nLocal = static_cast<std::ptrdiff_t>( Read32( pakfile, nAt + 42 ) ) + nShift;
		const std::string szPath( reinterpret_cast<const char *>( pakfile.data() + nAt + 46 ), std::min( nName, nEnd - nAt - 46 ) );
		nAt = nNext;
		const auto name = LumpFileName( szPath );
		if ( !name || ( !szMapName.empty() && name->first != LowerName( szMapName ) ) )
		{
			continue;
		}
		if ( nLocal < 0 || static_cast<std::size_t>( nLocal ) + 30 > pakfile.size() || Read32( pakfile, static_cast<std::size_t>( nLocal ) ) != ZIP_LOCAL )
		{
			continue;
		}
		const std::size_t nData = static_cast<std::size_t>( nLocal ) + 30 + Read16( pakfile, static_cast<std::size_t>( nLocal ) + 26 ) + Read16( pakfile, static_cast<std::size_t>( nLocal ) + 28 );
		if ( nData + nPacked > pakfile.size() )
		{
			continue;
		}
		const std::span<const std::byte> packed = pakfile.subspan( nData, nPacked );
		std::optional<std::vector<std::byte>> bytes;
		if ( nMethod == ZIP_STORED )
		{
			bytes.emplace( packed.begin(), packed.end() );
		}
		else if ( nMethod == ZIP_LZMA && packed.size() >= 4 && 4u + Read16( packed, 2 ) <= packed.size() )
		{
			// Zip's LZMA: a version, the properties' size, the properties, the stream.
			const std::size_t nProperties = Read16( packed, 2 );
			bytes = UnpackLzma( packed.subspan( 4, nProperties ), packed.subspan( 4 + nProperties ), nUnpacked );
		}
		if ( bytes )
		{
			if ( auto lump = ReadLumpFile( *bytes, szPath ) )
			{
				found.emplace_back( name->first, std::move( *lump ) );
			}
		}
	}
	std::vector<LumpFile_t> lumps;
	for ( auto &[ szMap, lump ] : found )
	{
		if ( !szMapName.empty() || szMap == found.front().first )
		{
			lumps.push_back( std::move( lump ) );
		}
		else
		{
			return {}; // lump files for more than one map, and nothing says which this is
		}
	}
	return lumps;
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
		const auto name = LumpFileName( entry.path().filename().string() );
		if ( !name || name->first != LowerName( map.stem().string() ) || !entry.is_regular_file( ec ) )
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
