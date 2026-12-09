//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: info_particle_system playing in the map's 3D views: the systems found by name in the
//          game's particle files (those its manifest lists, and the map's own manifest), each
//          entity's simulated from its control points (its origin, then the entities its
//          cpoint keys name) with the particle editor's simulation, and drawn as a mesh of quads
//          facing the camera. func_dustmotes and func_dustcloud play alongside (map/Dust), and
//          the detail props vbsp would scatter are drawn with them (map/DetailProps).
//
//===========================================================================//
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <QObject>

#include "map/DetailProps.h"
#include "map/Dust.h"
#include "map/Raster.h"
#include "map/Scene.h"
#include "map/ViewCamera.h"
#include "particles/Render.h"
#include "map/Check.h"
#include "particles/Simulation.h"
#include "vfs/Vfs.h"

class CMapParticles : public QObject
{
	Q_OBJECT

public:
	explicit CMapParticles( QObject *pParent = nullptr );
	~CMapParticles() override;

	// Reads the game's particle systems on a thread of its own (the manifest's files, then
	// szMapName's own manifest, then every other .pcf under particles/ for the names still
	// missing); Ready follows. Without a game there are none.
	void Start( std::optional<vt::vfs::CGameInfo> game, std::string szMapName );
	void Stop();
	[[nodiscard]] bool IsReady() const { return m_bReady; }
	// The scene's info_particle_systems and dust: those new or changed start over, the others
	// play on.
	void SetScene( std::shared_ptr<const vt::map::CScene> pScene );
	// A system a demo has going (H7): its effect, its control points (the first is where it
	// is), and how long it has been on.
	struct Wanted_t
	{
		std::uint64_t m_nKey = 0; // the same while it plays on
		std::string m_szEffect;
		std::vector<std::optional<vt::CVec3>> m_Points;
		// The first point's orientation: its entity's angles, and its parents' (a system on
		// something turning turns with it).
		vt::particles::ControlPointAxes_t m_Axes;
		float m_flAge = 0.0f;
	};
	// Plays exactly these, in place of the scene's (those not wanted stop): one not yet playing
	// starts as it would be at its age (simulated for at most a few seconds of it); one
	// playing goes on by flStep, or starts again at its age when bJumped (a seek). Systems that
	// have finished stay finished. vecViewer stands in for the player.
	// pfnSeen says whether a system's first control point can be seen from the camera (none:
	// every one); those that can't aren't simulated or drawn until they can.
	void PlayDemo( const std::vector<Wanted_t> &wanted, float flStep, bool bJumped, vt::CVec3 vecViewer, std::uint32_t nObject, const std::function<bool( const vt::CVec3 & )> &pfnSeen = {} );
	// Every system and dust on by seconds (a system that has finished starts again); false when
	// none plays. pfnSeen (none: every one) says whether a system, by its object, its first
	// control point and how far its particles reached from it, can be seen now: one that
	// can't waits, keeping up to a few seconds it missed for when it can, and isn't drawn (a
	// map can place dozens of busy systems).
	bool Advance( float flSeconds, const std::function<bool( std::uint32_t nObject, const vt::CVec3 &vecAt, float flReach )> &pfnSeen = {} );
	[[nodiscard]] bool IsPlaying() const { return !m_Playing.empty() || !m_Dust.empty(); }
	// Whether the last Advance changed what a view shows: a system was seen then or the step
	// before (one just gone out of sight is drawn once more without it), dust as a system. A map
	// whose systems are all out of sight then needs no frames for them.
	[[nodiscard]] bool HasSeenChanges() const { return m_bAnySeen || m_bAnySeenBefore; }
	[[nodiscard]] std::size_t GetPlayingCount() const { return m_Playing.size(); }
	[[nodiscard]] std::size_t GetDustCount() const { return m_Dust.size(); }
	// Each material's %detailtype (by the map's material index): the detail props are placed
	// again with them.
	void SetDetailTypes( std::shared_ptr<const std::vector<std::string>> pTypes );
	[[nodiscard]] std::size_t GetDetailPropCount() const { return m_pDetailProps ? m_pDetailProps->GetProps().size() : 0; }
	// The game as mounted for the particles (null until ready, or without a game), and the
	// particle systems' names it has.
	[[nodiscard]] std::shared_ptr<const vt::vfs::CFileSystem> GetFileSystem() const { return m_pFileSystem; }
	[[nodiscard]] std::vector<std::string> GetSystemNames() const;
	// Where a system is from: its file's compiled systems, its place among them, the file, and
	// whether a manifest lists that file (the game loads only those). nullopt for none of that name.
	struct SystemSource_t
	{
		std::shared_ptr<const vt::particles::CLibrary> m_pLibrary;
		std::size_t m_nDefinition = 0;
		std::string m_szFile;
		bool m_bListed = true;
	};
	[[nodiscard]] std::optional<SystemSource_t> GetSystemSource( std::string_view szName ) const;
	[[nodiscard]] std::size_t GetParticleCount() const;
	// The system an object (an info_particle_system's) plays; null when it plays none.
	[[nodiscard]] const vt::particles::CSimulation *GetSimulation( std::uint32_t nObject ) const;
	// Where an effect is found, for Check for Problems: nothing until the files are read.
	[[nodiscard]] std::optional<vt::map::ParticleSource_t> FindSource( std::string_view szEffect ) const;
	// The effect names the scene asks for that the game doesn't have.
	[[nodiscard]] const std::vector<std::string> &GetMissing() const { return m_Missing; }
	// Their materials, one per system's definition drawn, and what keeps their textures alive.
	[[nodiscard]] const std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> &GetMaterials() const { return m_pMaterials; }
	// The particles (and dust), and the detail props, seen from an eye (right and up of unit
	// length), their materials numbered from nFirstMaterial on; with pOnly (sorted object
	// numbers), only those systems' and dust's. Null when there are none.
	// pFrustum: systems whose particles all lie outside it aren't laid out (they still play).
	[[nodiscard]] std::shared_ptr<const vt::map::CMapMesh> BuildMesh( vt::map::Point_t eye, vt::map::Point_t right, vt::map::Point_t up, std::uint32_t nFirstMaterial, const std::vector<std::uint32_t> *pOnly = nullptr, bool bParticles = true, bool bDetail = true, const vt::map::CViewFrustum *pFrustum = nullptr ) const;

signals:
	void Ready();

private:
	struct Found_t
	{
		std::shared_ptr<const vt::particles::CLibrary> m_pLibrary;
		std::size_t m_nDefinition = 0;
		std::string m_szUnlistedFile; // read though no manifest lists it
		std::string m_szFile;         // the file it is from, listed or not
	};
	struct Playing_t
	{
		std::uint32_t m_nObject = 0;
		std::string m_szKey; // what it was started from: its effect and control points
		std::unique_ptr<vt::particles::CSimulation> m_pSimulation;
		std::shared_ptr<const vt::particles::CLibrary> m_pLibrary;
		// A demo's system the camera can't see waits, keeping the time it missed (up to
		// DEMO_CATCH_UP) for when it is seen again, and isn't drawn.
		bool m_bSeen = true;
		float m_flOwed = 0.0f;
		// Switched off: emits no more, and goes once its particles have (up to DEMO_FADE_MOST).
		bool m_bStopping = false;
		float m_flReach = 0.0f; // how far its particles were from its first control point, last stepped
		float m_flStopped = 0.0f;
	};

	// Every system playing on by its step (one step: all by it), in parallel when busy.
	void AdvanceAll( const std::vector<float> &steps );
	// A system of found's, seeded, its control points set (the first must be).
	[[nodiscard]] Playing_t StartSystem( const Found_t &found, std::uint32_t nSeed, const std::vector<std::optional<vt::CVec3>> &points, const vt::particles::ControlPointAxes_t &axes = {} );
	// The sprite (and material) of a library's definition, read the first time it is asked for.
	[[nodiscard]] const vt::particles::Sprite_t *SpriteFor( const vt::particles::CLibrary &library, std::size_t nDefinition );
	struct Sprite_t;
	// A sprite's texture and a material of the map's kind for it.
	void MakeMaterial( Sprite_t &sprite );
	// The dust's sprite (particle/sparkles), read the first time it is drawn.
	const Sprite_t &DustSprite();
	// The detail material's sheet, read the first time it is drawn.
	const Sprite_t &DetailSprite();
	// detail.vbsp read again when the map names another; the props placed again.
	void UpdateDetail();

	std::thread m_Worker;
	std::atomic<bool> m_bStop{ false };
	int m_nGeneration = 0;
	bool m_bReady = false;
	std::shared_ptr<const vt::vfs::CFileSystem> m_pFileSystem; // what sprites are read from
	std::map<std::string, Found_t, vt::particles::CLessNoCase> m_Systems;
	std::shared_ptr<const vt::map::CScene> m_pScene;
	std::vector<Playing_t> m_Playing;
	bool m_bAnySeen = true; // in the last Advance, and the one before it
	bool m_bAnySeenBefore = true;
	std::vector<std::string> m_Missing;
	// Sprites by library and definition, with their place in m_pMaterials.
	struct Sprite_t
	{
		std::unique_ptr<vt::particles::Sprite_t> m_pSprite;
		std::shared_ptr<vt::map::RasterTexture_t> m_pTexture;
		std::uint32_t m_nMaterial = 0;
	};
	std::map<std::pair<const vt::particles::CLibrary *, std::size_t>, Sprite_t> m_Sprites;
	std::mutex m_SpriteMutex; // SpriteFor is asked from the threads systems step on
	struct Dust_t
	{
		std::uint32_t m_nObject = 0;
		std::string m_szKey; // its keys and brushes, as it was started
		std::unique_ptr<vt::map::CDust> m_pDust;
	};
	std::vector<Dust_t> m_Dust;
	std::optional<Sprite_t> m_DustSprite;
	std::shared_ptr<const std::vector<std::string>> m_pDetailTypes;
	std::string m_szDetailFile;     // the detail.vbsp m_pDetailDefinitions came from
	std::string m_szDetailMaterial; // the sheet m_DetailSprite is
	std::shared_ptr<const vt::map::DetailTypes_t> m_pDetailDefinitions;
	std::unique_ptr<vt::map::CDetailProps> m_pDetailProps;
	std::optional<Sprite_t> m_DetailSprite;
	std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pMaterials = std::make_shared<const std::vector<vt::map::RasterMaterial_t>>();
};
