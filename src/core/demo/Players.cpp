//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Players.h.
//
//===========================================================================//
#include "Players.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "vt_demo.h"

namespace vt::demo
{

namespace
{

// An individual account in Steam's public universe is this plus its account number.
constexpr std::uint64_t STEAM_ID64_BASE = 76561197960265728ULL;
constexpr double FALLBACK_TICK_INTERVAL = 0.015;
// Nothing moves faster than this (the engine's own limit on a velocity's parts, units a
// second): a player further along than that between two snapshots was put there.
constexpr double FASTEST_SPEED = 3500.0;
constexpr double TELEPORT_SLACK = 16.0;

//-----------------------------------------------------------------------------
// Purpose: Angles a to b by the short way round.
//-----------------------------------------------------------------------------
float LerpAngle( float flFrom, float flTo, float flPart )
{
	const float flTurn = std::remainder( flTo - flFrom, 360.0f );
	return flFrom + flTurn * flPart;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The account number in "STEAM_X:Y:Z" (Z * 2 + Y) or "[U:1:N]" (N); none for any
//          other text ("BOT", "STEAM_ID_PENDING", "STEAM_ID_LAN").
//-----------------------------------------------------------------------------
std::optional<std::uint64_t> SteamId64( const PlayerIdentity_t &identity )
{
	if ( identity.m_bBot || identity.m_bSourceTv )
	{
		return std::nullopt;
	}
	const std::string &szId = identity.m_szSteamId;
	const auto number = []( std::string_view szText ) -> std::optional<std::uint64_t> {
		std::uint64_t n = 0;
		const auto [ pEnd, ec ] = std::from_chars( szText.data(), szText.data() + szText.size(), n );
		if ( ec != std::errc{} || pEnd != szText.data() + szText.size() )
		{
			return std::nullopt;
		}
		return n;
	};
	std::optional<std::uint64_t> nAccount;
	if ( szId.starts_with( "STEAM_" ) )
	{
		const std::size_t nFirst = szId.find( ':' );
		const std::size_t nSecond = nFirst == std::string::npos ? std::string::npos : szId.find( ':', nFirst + 1 );
		if ( nSecond != std::string::npos )
		{
			const auto nLow = number( std::string_view( szId ).substr( nFirst + 1, nSecond - nFirst - 1 ) );
			const auto nHigh = number( std::string_view( szId ).substr( nSecond + 1 ) );
			if ( nLow && nHigh && *nLow <= 1 )
			{
				nAccount = *nHigh * 2 + *nLow;
			}
		}
	}
	else if ( szId.starts_with( "[U:1:" ) && szId.ends_with( ']' ) )
	{
		nAccount = number( std::string_view( szId ).substr( 5, szId.size() - 6 ) );
	}
	if ( !nAccount && identity.m_nAccount != 0 )
	{
		nAccount = identity.m_nAccount;
	}
	if ( !nAccount || *nAccount == 0 || *nAccount > 0xffffffffULL )
	{
		return std::nullopt;
	}
	return STEAM_ID64_BASE + *nAccount;
}

//-----------------------------------------------------------------------------
// Purpose: Universe 0, as Source games write it.
//-----------------------------------------------------------------------------
std::string SteamId2( std::uint64_t nSteamId64 )
{
	const std::uint64_t nAccount = nSteamId64 - STEAM_ID64_BASE;
	return "STEAM_0:" + std::to_string( nAccount & 1 ) + ":" + std::to_string( nAccount >> 1 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string SteamId3( std::uint64_t nSteamId64 )
{
	return "[U:1:" + std::to_string( nSteamId64 - STEAM_ID64_BASE ) + "]";
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string SteamProfileUrl( std::uint64_t nSteamId64 )
{
	return "https://steamcommunity.com/profiles/" + std::to_string( nSteamId64 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string TeamName( std::string_view szGameDir, int nTeam )
{
	if ( nTeam == 0 )
	{
		return "Unassigned";
	}
	if ( nTeam == 1 )
	{
		return "Spectators";
	}
	if ( szGameDir == "cstrike" )
	{
		if ( nTeam == 2 )
		{
			return "Terrorists";
		}
		if ( nTeam == 3 )
		{
			return "Counter-Terrorists";
		}
	}
	if ( szGameDir == "tf" )
	{
		if ( nTeam == 2 )
		{
			return "RED";
		}
		if ( nTeam == 3 )
		{
			return "BLU";
		}
	}
	return "Team " + std::to_string( nTeam );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const PlayerIdentity_t *PlayerTrack_t::IdentityAt( int nTick ) const
{
	const auto after = std::upper_bound( m_Identities.begin(), m_Identities.end(), nTick, []( int nAt, const PlayerIdentity_t &identity ) { return nAt < identity.m_nTick; } );
	if ( after == m_Identities.begin() )
	{
		return nullptr;
	}
	const PlayerIdentity_t &identity = *( after - 1 );
	return identity.m_szName.empty() ? nullptr : &identity;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string CPlayers::GetRustVersion()
{
	const VtRsBytes_t version = vt_rs_version();
	return std::string( reinterpret_cast<const char *>( version.m_pData ), version.m_nSize );
}

//-----------------------------------------------------------------------------
// Purpose: The players as the Rust reader (src/rust/vt_demo) follows them through every frame,
//          copied into the C++ types the viewer uses.
//-----------------------------------------------------------------------------
CPlayers CPlayers::Read( const CDemo &demo, std::span<const std::byte> file, const std::function<bool( double )> &pfnProgress )
{
	static_assert( sizeof( PlayerSample_t ) == 32 && offsetof( PlayerSample_t, m_nHealth ) == 24 && offsetof( PlayerSample_t, m_bThere ) == 29, "players.rs's Sample is laid out as PlayerSample_t" );
	std::vector<VtRsFrame_t> frames;
	frames.reserve( demo.GetFrames().size() );
	for ( const Frame_t &frame : demo.GetFrames() )
		frames.push_back( { frame.m_nOffset, frame.m_nSize, frame.m_nTick, static_cast<std::uint8_t>( frame.m_nKind ) } );
	const auto progress = []( void *pContext, double flPart ) -> bool {
		const auto &pfn = *static_cast<const std::function<bool( double )> *>( pContext );
		return !pfn || pfn( flPart );
	};
	VtRsPlayers_t *pRead = vt_rs_players_read( frames.data(), frames.size(), reinterpret_cast<const std::uint8_t *>( file.data() ), file.size(), progress, const_cast<std::function<bool( double )> *>( &pfnProgress ) );
	frames = {};
	const auto text = []( VtRsBytes_t bytes ) { return std::string( reinterpret_cast<const char *>( bytes.m_pData ), bytes.m_nSize ); };

	CPlayers players;
	players.m_flTickInterval = demo.GetTickInterval();
	const std::size_t nTracks = vt_rs_players_track_count( pRead );
	players.m_Tracks.resize( nTracks );
	for ( std::size_t n = 0; n < nTracks; n++ )
	{
		PlayerTrack_t &track = players.m_Tracks[ n ];
		track.m_nEntity = vt_rs_players_track_entity( pRead, n );
		std::size_t nSamples = 0;
		const auto *pSamples = static_cast<const PlayerSample_t *>( vt_rs_players_samples( pRead, n, &nSamples ) );
		track.m_Samples.assign( pSamples, pSamples + nSamples );
		const std::size_t nIdentities = vt_rs_players_identity_count( pRead, n );
		track.m_Identities.reserve( nIdentities );
		for ( std::size_t i = 0; i < nIdentities; i++ )
		{
			const VtRsIdentity_t from = vt_rs_players_identity( pRead, n, i );
			PlayerIdentity_t &to = track.m_Identities.emplace_back();
			to.m_nTick = from.m_nTick;
			to.m_szName = text( from.m_Name );
			to.m_szSteamId = text( from.m_SteamId );
			to.m_nAccount = from.m_nAccount;
			to.m_nLogo = from.m_nLogo;
			to.m_nUserId = from.m_nUserId;
			to.m_bBot = from.m_bBot;
			to.m_bSourceTv = from.m_bSourceTv;
		}
	}
	if ( const VtRsServerInfo_t info = vt_rs_players_server_info( pRead ); info.m_bThere )
	{
		ServerInfo_t &to = players.m_ServerInfo.emplace();
		to.m_nProtocol = info.m_nProtocol;
		to.m_bSourceTv = info.m_bSourceTv;
		to.m_nPlayerSlot = info.m_nPlayerSlot;
		to.m_nMaxClients = info.m_nMaxClients;
		to.m_flTickInterval = info.m_flTickInterval;
		std::memcpy( to.m_MapHash.data(), info.m_MapHash, to.m_MapHash.size() );
		to.m_szGameDir = text( info.m_GameDir );
		to.m_szMap = text( info.m_Map );
		to.m_szSky = text( info.m_Sky );
		to.m_szHost = text( info.m_Host );
		if ( to.m_flTickInterval > 0.0f )
			players.m_flTickInterval = to.m_flTickInterval;
	}
	players.m_szWarning = text( vt_rs_players_warning( pRead ) );
	players.m_nSnapshots = vt_rs_players_snapshot_count( pRead );
	vt_rs_players_free( pRead );
	return players;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const PlayerTrack_t *CPlayers::FindTrack( int nEntity ) const
{
	const auto found = std::ranges::find( m_Tracks, nEntity, &PlayerTrack_t::m_nEntity );
	return found == m_Tracks.end() ? nullptr : &*found;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CPlayers::GetRecorderEntity() const
{
	return m_ServerInfo && !m_ServerInfo->m_bSourceTv ? m_ServerInfo->m_nPlayerSlot + 1 : 0;
}

//-----------------------------------------------------------------------------
// Purpose: The sample at or before the tick, moved towards the next by how far between them
//          the tick is. What isn't a place or an angle is the earlier sample's.
//-----------------------------------------------------------------------------
std::optional<PlayerState_t> CPlayers::StateOf( const PlayerTrack_t &track, double flTick ) const
{
	const std::vector<PlayerSample_t> &samples = track.m_Samples;
	const auto after = std::upper_bound( samples.begin(), samples.end(), flTick, []( double flAt, const PlayerSample_t &sample ) { return flAt < sample.m_nTick; } );
	if ( after == samples.begin() )
	{
		return std::nullopt;
	}
	const PlayerSample_t &from = *( after - 1 );
	if ( !from.m_bThere )
	{
		return std::nullopt;
	}
	PlayerState_t state;
	state.m_nEntity = track.m_nEntity;
	state.m_pIdentity = track.IdentityAt( static_cast<int>( flTick ) );
	state.m_vecOrigin = from.m_vecOrigin;
	state.m_flPitch = from.m_flPitch;
	state.m_flYaw = from.m_flYaw;
	state.m_nHealth = from.m_nHealth;
	state.m_nTeam = from.m_nTeam;
	state.m_bAlive = from.m_bAlive;
	state.m_bDucked = from.m_bDucked;
	if ( after != samples.end() && after->m_bThere && after->m_nTick > from.m_nTick )
	{
		const PlayerSample_t &to = *after;
		const double flTicks = to.m_nTick - from.m_nTick;
		const double flSeconds = flTicks * ( m_flTickInterval > 0.0 ? m_flTickInterval : FALLBACK_TICK_INTERVAL );
		if ( Length( to.m_vecOrigin - from.m_vecOrigin ) <= FASTEST_SPEED * flSeconds + TELEPORT_SLACK )
		{
			const float flPart = static_cast<float>( ( flTick - from.m_nTick ) / flTicks );
			state.m_vecOrigin = from.m_vecOrigin + ( to.m_vecOrigin - from.m_vecOrigin ) * flPart;
			state.m_flPitch = LerpAngle( from.m_flPitch, to.m_flPitch, flPart );
			state.m_flYaw = LerpAngle( from.m_flYaw, to.m_flYaw, flPart );
		}
	}
	return state;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<PlayerState_t> CPlayers::At( double flTick ) const
{
	std::vector<PlayerState_t> states;
	for ( const PlayerTrack_t &track : m_Tracks )
	{
		if ( auto state = StateOf( track, flTick ) )
		{
			states.push_back( *state );
		}
	}
	return states;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<PlayerState_t> CPlayers::At( int nEntity, double flTick ) const
{
	const PlayerTrack_t *pTrack = FindTrack( nEntity );
	return pTrack ? StateOf( *pTrack, flTick ) : std::nullopt;
}

} // namespace vt::demo
