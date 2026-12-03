//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Rust demo reader's C interface (src/rust/vt_demo/src/ffi.rs): the players of a
//          demo followed through its packets, as CPlayers::Read does in C++. Built only with
//          VOMIT_TOOLS_RUST.
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <cstdint>

extern "C"
{

	// A frame as CDemo lists it (players.rs's Frame).
	struct VtRsFrame_t
	{
		std::uint64_t m_nOffset;
		std::uint32_t m_nSize;
		std::int32_t m_nTick;
		std::uint8_t m_nKind;
	};

	struct VtRsBytes_t
	{
		const std::uint8_t *m_pData;
		std::size_t m_nSize;
	};

	struct VtRsIdentity_t
	{
		std::int32_t m_nTick;
		VtRsBytes_t m_Name;
		VtRsBytes_t m_SteamId;
		std::uint32_t m_nAccount;
		std::uint32_t m_nLogo;
		std::int32_t m_nUserId;
		bool m_bBot;
		bool m_bSourceTv;
	};

	struct VtRsServerInfo_t
	{
		bool m_bThere;
		std::int32_t m_nProtocol;
		bool m_bSourceTv;
		std::int32_t m_nPlayerSlot;
		std::int32_t m_nMaxClients;
		float m_flTickInterval;
		std::uint8_t m_MapHash[ 16 ];
		VtRsBytes_t m_GameDir;
		VtRsBytes_t m_Map;
		VtRsBytes_t m_Sky;
		VtRsBytes_t m_Host;
	};

	struct VtRsPlayers_t;
	using VtRsProgress_t = bool ( * )( void *pContext, double flPart );

	VtRsPlayers_t *vt_rs_players_read( const VtRsFrame_t *pFrames, std::size_t nFrames, const std::uint8_t *pFile, std::size_t nFile, VtRsProgress_t pfnProgress, void *pContext );
	void vt_rs_players_free( VtRsPlayers_t *pPlayers );
	std::size_t vt_rs_players_track_count( const VtRsPlayers_t *pPlayers );
	std::int32_t vt_rs_players_track_entity( const VtRsPlayers_t *pPlayers, std::size_t nTrack );
	// Laid out as PlayerSample_t.
	const void *vt_rs_players_samples( const VtRsPlayers_t *pPlayers, std::size_t nTrack, std::size_t *pCount );
	std::size_t vt_rs_players_identity_count( const VtRsPlayers_t *pPlayers, std::size_t nTrack );
	VtRsIdentity_t vt_rs_players_identity( const VtRsPlayers_t *pPlayers, std::size_t nTrack, std::size_t nIdentity );
	VtRsServerInfo_t vt_rs_players_server_info( const VtRsPlayers_t *pPlayers );
	VtRsBytes_t vt_rs_players_warning( const VtRsPlayers_t *pPlayers );
	std::int32_t vt_rs_players_snapshot_count( const VtRsPlayers_t *pPlayers );
	// "vt_demo 0.1.0, rustc 1.100.0".
	VtRsBytes_t vt_rs_version();
}
