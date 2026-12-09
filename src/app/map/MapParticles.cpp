//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapParticles.h.
//
//===========================================================================//
#include "MapParticles.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <set>

#include <QMetaObject>

#include "dmx/Dmx.h"
#include "kv1/Kv1.h"
#include "Preferences.h"
#include "map/Sprites.h"
#include "particles/Particles.h"
#include "util/Parallel.h"

namespace
{

// A system's least reach, for culling it by the view: its particles before its first step,
// and those its reach measured none of.
constexpr double PARTICLE_REACH_LEAST = 64.0;

// The most systems played at once: a preview, not the game.
constexpr std::size_t MAX_PLAYING = 256;
// The seconds a system is given to start with, so it shows as it looks once going.
constexpr float WARM_UP = 1.0f;
// A demo's system started late (it was switched on before the playhead, or the playhead
// jumped) is simulated for this much of its age at most.
constexpr float DEMO_CATCH_UP = 3.0f;
// The longest a switched-off demo system's particles are left to die out.
constexpr float DEMO_FADE_MOST = 10.0f;
// Particles alive from which systems are stepped on several threads.
constexpr std::size_t PARALLEL_PARTICLES = 2000;
// ...or from which a step is long enough to be worth it (systems catching up on their age).
constexpr float PARALLEL_CATCH_UP = 0.25f;

//-----------------------------------------------------------------------------
// Purpose: The control points an info_particle_system gives: its origin, then the origins of
//          the entities its cpoint1... keys name (the first of each name), as far as the
//          simulation has points.
//-----------------------------------------------------------------------------
std::vector<std::optional<vt::CVec3>> ControlPointsOf( const vt::map::CScene &scene, std::size_t nEntity )
{
	const auto &entities = scene.m_Map.m_Entities;
	const vt::map::Entity_t &entity = entities[ nEntity ];
	std::vector<std::optional<vt::CVec3>> points( vt::particles::CSimulation::CONTROL_POINTS );
	points[ 0 ] = vt::map::ToVec3( scene.m_Entities[ nEntity ].m_Origin );
	for ( int n = 1; n < vt::particles::CSimulation::CONTROL_POINTS; n++ )
	{
		const std::string_view szName = entity.GetValue( std::format( "cpoint{}", n ) );
		if ( szName.empty() )
			continue;
		for ( std::size_t e = 0; e < entities.size(); e++ )
		{
			if ( !entities[ e ].m_bDeleted && vt::kv1::EqualsIgnoreCase( entities[ e ].GetValue( "targetname" ), szName ) )
			{
				points[ static_cast<std::size_t>( n ) ] = vt::map::ToVec3( scene.m_Entities[ e ].m_Origin );
				break;
			}
		}
	}
	return points;
}

//-----------------------------------------------------------------------------
// Purpose: What starts dust over when it changes: its keys and the bounds of its brushes.
//-----------------------------------------------------------------------------
std::string DustKey( const vt::map::Entity_t &entity, const vt::map::DustEmitter_t &emitter )
{
	std::string szKey;
	for ( const vt::map::EntityKey_t &key : entity.m_Keys )
	{
		if ( !key.m_bDeleted )
			szKey += std::format( "{}={}|", key.m_szKey, key.m_szValue );
	}
	szKey += std::format( "{} {} {} {} {} {} {}", emitter.m_Bounds.m_Mins[ 0 ], emitter.m_Bounds.m_Mins[ 1 ], emitter.m_Bounds.m_Mins[ 2 ], emitter.m_Bounds.m_Maxs[ 0 ], emitter.m_Bounds.m_Maxs[ 1 ], emitter.m_Bounds.m_Maxs[ 2 ], emitter.m_Brushes.size() );
	return szKey;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapParticles::CMapParticles( QObject *pParent )
	: QObject( pParent )
{
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapParticles::~CMapParticles()
{
	Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapParticles::Stop()
{
	m_bStop = true;
	if ( m_Worker.joinable() )
	{
		m_Worker.join();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Every file is read and compiled on the thread; the names and the mount come back to
//          the window's thread, which then plays what the scene asks for.
//-----------------------------------------------------------------------------
void CMapParticles::Start( std::optional<vt::vfs::CGameInfo> game, std::string szMapName )
{
	Stop();
	m_bStop = false;
	const int nGeneration = ++m_nGeneration;
	m_bReady = false;
	m_Systems.clear();
	m_Playing.clear();
	m_Sprites.clear();
	m_Dust.clear();
	m_DustSprite.reset();
	m_pDetailTypes.reset();
	m_szDetailFile.clear();
	m_szDetailMaterial.clear();
	m_pDetailDefinitions.reset();
	m_pDetailProps.reset();
	m_DetailSprite.reset();
	m_Missing.clear();
	m_pFileSystem.reset();
	m_pMaterials = std::make_shared<const std::vector<vt::map::RasterMaterial_t>>();
	if ( !game )
	{
		m_bReady = true;
		emit Ready();
		return;
	}
	m_Worker = std::thread( [ this, game = std::move( *game ), szMapName = std::move( szMapName ), nGeneration ] {
		auto pFileSystem = std::make_shared<vt::vfs::CFileSystem>();
		pFileSystem->Mount( game );
		std::map<std::string, Found_t, vt::particles::CLessNoCase> systems;
		std::set<std::string> read;
		auto readFile = [ & ]( const std::string &szFile ) -> std::shared_ptr<const vt::particles::CLibrary> {
			read.insert( szFile );
			const auto bytes = pFileSystem->Read( szFile );
			if ( !bytes )
				return nullptr;
			auto document = vt::dmx::Read( *bytes );
			if ( !document.m_Document || !vt::particles::IsParticleFile( *document.m_Document ) )
				return nullptr;
			return std::make_shared<const vt::particles::CLibrary>( vt::particles::Compile( *document.m_Document ) );
		};
		// The map's own manifest comes last: its systems stand in for the game's of the same name.
		for ( const std::string &szManifest : { std::string{ vt::particles::MANIFEST_PATH }, vt::particles::MapManifestPath( szMapName ) } )
		{
			const std::optional<std::string> text = pFileSystem->ReadText( szManifest );
			if ( !text )
				continue;
			for ( const std::string &szFile : vt::particles::ManifestFiles( vt::kv1::Parse( *text ).m_Document ) )
			{
				if ( m_bStop )
					return;
				if ( const auto pLibrary = readFile( szFile ) )
				{
					for ( std::size_t i = 0; i < pLibrary->m_Definitions.size(); i++ )
						systems.insert_or_assign( pLibrary->m_Definitions[ i ].m_szName, Found_t{ pLibrary, i, {}, szFile } );
				}
			}
		}
		// The game loads nothing else, but a map being made often plays files its manifest
		// doesn't list yet: they play too, and Check for Problems says what the game will miss.
		for ( const std::string &szFile : pFileSystem->Find( "particles", ".pcf", true ) )
		{
			if ( m_bStop )
				return;
			if ( read.contains( szFile ) )
				continue;
			if ( const auto pLibrary = readFile( szFile ) )
			{
				for ( std::size_t i = 0; i < pLibrary->m_Definitions.size(); i++ )
					systems.try_emplace( pLibrary->m_Definitions[ i ].m_szName, Found_t{ pLibrary, i, szFile, szFile } );
			}
		}
		QMetaObject::invokeMethod(
			this, [ this, nGeneration, systems = std::move( systems ), pFileSystem = std::move( pFileSystem ) ]() mutable {
				if ( nGeneration != m_nGeneration )
					return;
				m_Systems = std::move( systems );
				m_pFileSystem = std::move( pFileSystem );
				m_bReady = true;
				if ( m_pScene )
					SetScene( m_pScene );
				emit Ready();
			},
			Qt::QueuedConnection );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: A system keeps playing while its entity names the same effect at the same control
//          points; anything else about it changing starts it over.
//-----------------------------------------------------------------------------
void CMapParticles::SetScene( std::shared_ptr<const vt::map::CScene> pScene )
{
	m_pScene = std::move( pScene );
	if ( !m_bReady || !m_pScene )
	{
		return;
	}
	std::vector<Playing_t> playing;
	std::vector<Dust_t> dust;
	m_Missing.clear();
	const auto &entities = m_pScene->m_Map.m_Entities;
	for ( std::size_t e = 0; e < entities.size() && playing.size() < MAX_PLAYING; e++ )
	{
		const vt::map::Entity_t &entity = entities[ e ];
		if ( dust.size() < MAX_PLAYING )
		{
			if ( std::optional<vt::map::DustEmitter_t> emitter = vt::map::ReadDustEmitter( *m_pScene, e ) )
			{
				const std::uint32_t nObject = m_pScene->EntityObject( e );
				std::string szKey = DustKey( entity, *emitter );
				const auto old = std::ranges::find_if( m_Dust, [ & ]( const Dust_t &d ) { return d.m_nObject == nObject && d.m_szKey == szKey; } );
				if ( old != m_Dust.end() )
				{
					dust.push_back( std::move( *old ) );
					continue;
				}
				const float flWarm = std::min( emitter->m_flLifetimeMax, 10.0f );
				auto pDust = std::make_unique<vt::map::CDust>( std::move( *emitter ), static_cast<std::uint32_t>( entity.m_nId ) );
				pDust->Advance( flWarm ); // filled, as it looks once going
				dust.push_back( { nObject, std::move( szKey ), std::move( pDust ) } );
				continue;
			}
		}
		if ( entity.m_bDeleted || !vt::kv1::EqualsIgnoreCase( entity.GetClassname(), "info_particle_system" ) )
			continue;
		const std::string szEffect{ entity.GetValue( "effect_name" ) };
		if ( szEffect.empty() )
			continue;
		const auto found = m_Systems.find( szEffect );
		if ( found == m_Systems.end() )
		{
			if ( std::ranges::find( m_Missing, szEffect ) == m_Missing.end() )
				m_Missing.push_back( szEffect );
			continue;
		}
		const std::vector<std::optional<vt::CVec3>> points = ControlPointsOf( *m_pScene, e );
		std::string szKey = szEffect;
		for ( const auto &point : points )
			szKey += point ? std::format( "|{} {} {}", point->m_flX, point->m_flY, point->m_flZ ) : std::string{ "|" };
		const std::uint32_t nObject = m_pScene->EntityObject( e );
		const auto old = std::ranges::find_if( m_Playing, [ & ]( const Playing_t &p ) { return p.m_nObject == nObject && p.m_szKey == szKey; } );
		if ( old != m_Playing.end() && old->m_pSimulation )
		{
			playing.push_back( std::move( *old ) );
			continue;
		}
		Playing_t system = StartSystem( found->second, static_cast<std::uint32_t>( entity.m_nId ), points );
		system.m_nObject = nObject;
		system.m_szKey = std::move( szKey );
		system.m_pSimulation->SetViewer( *points[ 0 ] + vt::CVec3{ -200, 0, 60 } );
		system.m_pSimulation->Advance( WARM_UP );
		playing.push_back( std::move( system ) );
	}
	m_Playing = std::move( playing );
	m_Dust = std::move( dust );
	UpdateDetail();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapParticles::Playing_t CMapParticles::StartSystem( const Found_t &found, std::uint32_t nSeed, const std::vector<std::optional<vt::CVec3>> &points, const vt::particles::ControlPointAxes_t &axes )
{
	Playing_t system;
	system.m_pLibrary = found.m_pLibrary;
	system.m_pSimulation = std::make_unique<vt::particles::CSimulation>( found.m_pLibrary, found.m_nDefinition, nSeed );
	system.m_pSimulation->SetControlPointAxes( 0, axes );
	for ( std::size_t n = 0; n < points.size(); n++ )
	{
		if ( points[ n ] )
			system.m_pSimulation->SetControlPoint( static_cast<int>( n ), *points[ n ] );
	}
	const vt::particles::CLibrary *pLibrary = found.m_pLibrary.get();
	system.m_pSimulation->SetSequenceFrames( [ this, pLibrary ]( std::size_t nDefinition, int nSequence ) {
		const vt::particles::Sprite_t *pSprite = SpriteFor( *pLibrary, nDefinition );
		const auto *pSequence = pSprite ? pSprite->m_Sheet.Sequence( nSequence ) : nullptr;
		return pSequence ? static_cast<int>( pSequence->m_Frames.size() ) : 0;
	} );
	return system;
}

//-----------------------------------------------------------------------------
// Purpose: Systems are matched to what plays by their keys; one new (or after a seek) is
//          simulated up to its age, but no more than DEMO_CATCH_UP of it: a system on for
//          minutes looks as it does after a few seconds.
//-----------------------------------------------------------------------------
void CMapParticles::PlayDemo( const std::vector<Wanted_t> &wanted, float flStep, bool bJumped, vt::CVec3 vecViewer, std::uint32_t nObject, const std::function<bool( const vt::CVec3 & )> &pfnSeen )
{
	m_pScene.reset();
	m_Dust.clear();
	if ( !m_bReady )
	{
		return;
	}
	std::vector<Playing_t> playing;
	// How far each goes on, stepped together once all are matched.
	std::vector<float> steps;
	m_Missing.clear();
	for ( const Wanted_t &want : wanted )
	{
		if ( playing.size() >= MAX_PLAYING || want.m_Points.empty() || !want.m_Points[ 0 ] )
			continue;
		const std::string szKey = std::to_string( want.m_nKey );
		const auto old = std::ranges::find( m_Playing, szKey, &Playing_t::m_szKey );
		if ( old != m_Playing.end() && old->m_pSimulation && !bJumped )
		{
			for ( std::size_t n = 0; n < want.m_Points.size(); n++ )
			{
				if ( want.m_Points[ n ] )
					old->m_pSimulation->SetControlPoint( static_cast<int>( n ), *want.m_Points[ n ] );
			}
			old->m_pSimulation->SetControlPointAxes( 0, want.m_Axes );
			old->m_nObject = nObject;
			old->m_pSimulation->SetViewer( vecViewer );
			// Out of sight it waits; seen again, it catches up on what it missed.
			old->m_bSeen = !pfnSeen || pfnSeen( *want.m_Points[ 0 ] );
			const float flDue = std::max( 0.0f, flStep ) + old->m_flOwed;
			steps.push_back( old->m_bSeen ? std::min( flDue, std::max( flStep, DEMO_CATCH_UP ) ) : 0.0f );
			old->m_flOwed = old->m_bSeen ? 0.0f : std::min( flDue, DEMO_CATCH_UP );
			playing.push_back( std::move( *old ) );
			continue;
		}
		const auto found = m_Systems.find( want.m_szEffect );
		if ( found == m_Systems.end() )
		{
			if ( std::ranges::find( m_Missing, want.m_szEffect ) == m_Missing.end() )
				m_Missing.push_back( want.m_szEffect );
			continue;
		}
		Playing_t system = StartSystem( found->second, static_cast<std::uint32_t>( want.m_nKey ), want.m_Points, want.m_Axes );
		system.m_szKey = szKey;
		system.m_nObject = nObject;
		system.m_pSimulation->SetViewer( vecViewer );
		system.m_bSeen = !pfnSeen || pfnSeen( *want.m_Points[ 0 ] );
		const float flAge = std::clamp( want.m_flAge, 0.0f, DEMO_CATCH_UP );
		steps.push_back( system.m_bSeen ? flAge : 0.0f );
		system.m_flOwed = system.m_bSeen ? 0.0f : flAge;
		playing.push_back( std::move( system ) );
	}
	// Those switched off stop emitting and fade out as the game's do, unless the play jumped.
	if ( !bJumped )
	{
		for ( Playing_t &old : m_Playing )
		{
			if ( !old.m_pSimulation || playing.size() >= MAX_PLAYING || std::ranges::find( playing, old.m_szKey, &Playing_t::m_szKey ) != playing.end() )
				continue;
			if ( !old.m_bStopping )
			{
				old.m_pSimulation->StopEmission();
				old.m_bStopping = true;
			}
			old.m_flStopped += std::max( 0.0f, flStep );
			if ( old.m_flStopped > DEMO_FADE_MOST || old.m_pSimulation->GetFinished() )
				continue;
			old.m_pSimulation->SetViewer( vecViewer );
			steps.push_back( old.m_bSeen ? std::max( 0.0f, flStep ) : 0.0f );
			playing.push_back( std::move( old ) );
		}
	}
	m_Playing = std::move( playing );
	AdvanceAll( steps );
}

//-----------------------------------------------------------------------------
// Purpose: Each system on by its own step (or all by steps[ 0 ] when there is one), on every
//          core: a map can switch on dozens of busy systems at once (ze_mist's 48, 17,000
//          particles), each simulated on its own.
//-----------------------------------------------------------------------------
void CMapParticles::AdvanceAll( const std::vector<float> &steps )
{
	const auto step = [ & ]( std::size_t n ) {
		Playing_t &system = m_Playing[ n ];
		const float flStep = steps.size() == 1 ? steps[ 0 ] : steps[ n ];
		if ( flStep > 0.0f ) // a system waiting out of sight costs nothing
			system.m_pSimulation->Advance( flStep );
	};
	std::size_t nParticles = 0;
	for ( const Playing_t &system : m_Playing )
		nParticles += system.m_pSimulation->GetParticleCount();
	// Systems just started catch up on seconds of their age, however few particles they have yet.
	const float flLongest = steps.empty() ? 0.0f : *std::ranges::max_element( steps );
	// A few small systems cost less than starting threads for them.
	if ( m_Playing.size() < 2 || ( nParticles < PARALLEL_PARTICLES && flLongest < PARALLEL_CATCH_UP ) )
	{
		for ( std::size_t n = 0; n < m_Playing.size(); n++ )
			step( n );
		return;
	}
	vt::ParallelFor( m_Playing.size(), 1, [ & ]( std::size_t nBegin, std::size_t nEnd ) {
		for ( std::size_t n = nBegin; n < nEnd; n++ )
			step( n );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<std::string> CMapParticles::GetSystemNames() const
{
	std::vector<std::string> names;
	names.reserve( m_Systems.size() );
	for ( const auto &[ szName, found ] : m_Systems )
		names.push_back( szName );
	return names;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<CMapParticles::SystemSource_t> CMapParticles::GetSystemSource( std::string_view szName ) const
{
	const auto found = m_Systems.find( std::string{ szName } );
	if ( found == m_Systems.end() )
		return std::nullopt;
	return SystemSource_t{ found->second.m_pLibrary, found->second.m_nDefinition, found->second.m_szFile, found->second.m_szUnlistedFile.empty() };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapParticles::SetDetailTypes( std::shared_ptr<const std::vector<std::string>> pTypes )
{
	if ( pTypes == m_pDetailTypes )
		return;
	m_pDetailTypes = std::move( pTypes );
	UpdateDetail();
}

//-----------------------------------------------------------------------------
// Purpose: The worldspawn's detailvbsp and detailmaterial (vbsp's defaults without them) say
//          which file and sheet; the props are placed again from the scene as it is now.
//-----------------------------------------------------------------------------
void CMapParticles::UpdateDetail()
{
	if ( !m_bReady || !m_pScene )
		return;
	const vt::map::Entity_t &world = m_pScene->m_Map.m_World;
	std::string szFile{ world.GetValue( "detailvbsp" ) };
	if ( szFile.empty() )
		szFile = "detail.vbsp";
	std::string szMaterial{ world.GetValue( "detailmaterial" ) };
	if ( szMaterial.empty() )
		szMaterial = "detail/detailsprites";
	if ( !m_pDetailDefinitions || szFile != m_szDetailFile )
	{
		m_szDetailFile = szFile;
		const std::optional<std::string> text = m_pFileSystem ? m_pFileSystem->ReadText( szFile ) : std::nullopt;
		m_pDetailDefinitions = std::make_shared<const vt::map::DetailTypes_t>( text ? vt::map::ReadDetailTypes( vt::kv1::Parse( *text ).m_Document ) : vt::map::DetailTypes_t{} );
	}
	if ( szMaterial != m_szDetailMaterial )
	{
		m_szDetailMaterial = szMaterial;
		m_DetailSprite.reset();
	}
	const std::shared_ptr<const std::vector<std::string>> pTypes = m_pDetailTypes;
	m_pDetailProps = std::make_unique<vt::map::CDetailProps>( m_pDetailDefinitions, *m_pScene, [ &pTypes ]( std::uint32_t nMaterial ) {
		return pTypes && nMaterial < pTypes->size() ? ( *pTypes )[ nMaterial ] : std::string{};
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapParticles::Advance( float flSeconds, const std::function<bool( std::uint32_t nObject, const vt::CVec3 &vecAt, float flReach )> &pfnSeen )
{
	std::vector<float> steps;
	steps.reserve( m_Playing.size() );
	for ( Playing_t &system : m_Playing )
	{
		system.m_bSeen = !pfnSeen || pfnSeen( system.m_nObject, system.m_pSimulation->ControlPoint( 0 ), system.m_flReach );
		const float flDue = std::max( 0.0f, flSeconds ) + system.m_flOwed;
		steps.push_back( system.m_bSeen ? flDue : 0.0f );
		system.m_flOwed = system.m_bSeen ? 0.0f : std::min( flDue, DEMO_CATCH_UP );
	}
	AdvanceAll( steps );
	m_bAnySeenBefore = m_bAnySeen;
	m_bAnySeen = std::ranges::any_of( m_Playing, &Playing_t::m_bSeen );
	// Dust always plays (it is cheap), but is looked for as a system as big as its brushes.
	for ( const Dust_t &dust : m_Dust )
	{
		if ( m_bAnySeen )
			break;
		const vt::map::Box_t &box = dust.m_pDust->GetEmitter().m_Bounds;
		if ( box.IsEmpty() || !pfnSeen )
		{
			m_bAnySeen = true;
			break;
		}
		const vt::map::Point_t center = box.GetCenter();
		m_bAnySeen = pfnSeen( dust.m_nObject, vt::map::ToVec3( center ), static_cast<float>( vt::map::Length( vt::map::Subtract( box.m_Maxs, center ) ) ) );
	}
	for ( Playing_t &system : m_Playing )
	{
		if ( !system.m_bSeen )
			continue;
		const vt::CVec3 vecAt = system.m_pSimulation->ControlPoint( 0 );
		float flReach = 0.0f;
		std::function<void( const vt::particles::CSimulation::Instance_t & )> pfnReach = [ & ]( const vt::particles::CSimulation::Instance_t &instance ) {
			for ( const auto &p : instance.m_Particles )
				flReach = std::max( flReach, vt::Length( p.m_vecPosition - vecAt ) + p.m_flRadius );
			for ( const auto &child : instance.m_Children )
				pfnReach( child );
		};
		pfnReach( system.m_pSimulation->GetRoot() );
		system.m_flReach = flReach;
	}
	for ( Playing_t &system : m_Playing )
	{
		// Effects that end (a burst) go round again, as they would placed over and over.
		if ( system.m_pSimulation->GetFinished() )
			system.m_pSimulation->Restart();
	}
	for ( Dust_t &dust : m_Dust )
		dust.m_pDust->Advance( flSeconds );
	return IsPlaying();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::size_t CMapParticles::GetParticleCount() const
{
	std::size_t nCount = 0;
	for ( const Playing_t &system : m_Playing )
		nCount += system.m_pSimulation->GetParticleCount();
	for ( const Dust_t &dust : m_Dust )
		nCount += dust.m_pDust->GetCount();
	return nCount;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const vt::particles::CSimulation *CMapParticles::GetSimulation( std::uint32_t nObject ) const
{
	const auto found = std::ranges::find( m_Playing, nObject, &Playing_t::m_nObject );
	return found != m_Playing.end() ? found->m_pSimulation.get() : nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<vt::map::ParticleSource_t> CMapParticles::FindSource( std::string_view szEffect ) const
{
	if ( !m_bReady || !m_pFileSystem )
		return std::nullopt;
	const auto found = m_Systems.find( std::string{ szEffect } );
	if ( found == m_Systems.end() )
		return vt::map::ParticleSource_t{};
	return vt::map::ParticleSource_t{ true, found->second.m_szUnlistedFile };
}

//-----------------------------------------------------------------------------
// Purpose: The sprite as the particle editor reads it (a soft dot when its material can't be).
//-----------------------------------------------------------------------------
const vt::particles::Sprite_t *CMapParticles::SpriteFor( const vt::particles::CLibrary &library, std::size_t nDefinition )
{
	if ( nDefinition >= library.m_Definitions.size() )
		return nullptr;
	// Systems step on several threads, and ask for their sequences' frames as they do.
	const std::scoped_lock lock( m_SpriteMutex );
	const auto key = std::pair{ &library, nDefinition };
	if ( const auto found = m_Sprites.find( key ); found != m_Sprites.end() )
		return found->second.m_pSprite.get();
	const vt::vfs::CFileSystem *pFileSystem = m_pFileSystem.get();
	const vt::particles::FileReader_t read = [ pFileSystem ]( std::string_view szPath ) { return pFileSystem ? pFileSystem->Read( szPath ) : std::nullopt; };
	Sprite_t &sprite = m_Sprites[ key ];
	sprite.m_pSprite = std::make_unique<vt::particles::Sprite_t>( vt::particles::LoadSprite( library.m_Definitions[ nDefinition ].m_szMaterial, read ) );
	MakeMaterial( sprite );
	return sprite.m_pSprite.get();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const CMapParticles::Sprite_t &CMapParticles::DustSprite()
{
	if ( !m_DustSprite )
	{
		const vt::vfs::CFileSystem *pFileSystem = m_pFileSystem.get();
		const vt::particles::FileReader_t read = [ pFileSystem ]( std::string_view szPath ) { return pFileSystem ? pFileSystem->Read( szPath ) : std::nullopt; };
		m_DustSprite.emplace();
		m_DustSprite->m_pSprite = std::make_unique<vt::particles::Sprite_t>( vt::particles::LoadSprite( vt::map::DUST_MATERIAL, read ) );
		MakeMaterial( *m_DustSprite );
	}
	return *m_DustSprite;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const CMapParticles::Sprite_t &CMapParticles::DetailSprite()
{
	if ( !m_DetailSprite )
	{
		const vt::vfs::CFileSystem *pFileSystem = m_pFileSystem.get();
		const vt::particles::FileReader_t read = [ pFileSystem ]( std::string_view szPath ) { return pFileSystem ? pFileSystem->Read( szPath ) : std::nullopt; };
		m_DetailSprite.emplace();
		m_DetailSprite->m_pSprite = std::make_unique<vt::particles::Sprite_t>( vt::particles::LoadSprite( m_szDetailMaterial, read ) );
		MakeMaterial( *m_DetailSprite );
	}
	return *m_DetailSprite;
}

//-----------------------------------------------------------------------------
// Purpose: The sprite's texture, and a material of the map's kind for it: unlit, blended or
//          added, coloured by each particle.
//-----------------------------------------------------------------------------
void CMapParticles::MakeMaterial( Sprite_t &sprite )
{
	sprite.m_pTexture = std::make_shared<vt::map::RasterTexture_t>();
	sprite.m_pTexture->m_Mips = sprite.m_pSprite->m_Mips;
	if ( !sprite.m_pTexture->m_Mips.empty() )
	{
		sprite.m_pTexture->m_nWidth = sprite.m_pTexture->m_Mips.front().m_nWidth;
		sprite.m_pTexture->m_nHeight = sprite.m_pTexture->m_Mips.front().m_nHeight;
	}
	// Sheets' frames sit side by side: sampling past a frame's edge would show its neighbour.
	sprite.m_pTexture->m_bClampS = sprite.m_pTexture->m_bClampT = true;
	vt::map::RasterMaterial_t material;
	vt::map::ShadeMaterial_t &shade = material.m_Shade;
	shade.m_pBase = sprite.m_pTexture.get();
	shade.m_nWidth = sprite.m_pTexture->m_nWidth;
	shade.m_nHeight = sprite.m_pTexture->m_nHeight;
	shade.m_bUnlit = true;
	shade.m_bVertexColor = true;
	shade.m_bAdditive = sprite.m_pSprite->m_nBlend == vt::particles::Sprite_t::Blend_t::BLEND_ADDITIVE;
	shade.m_bTranslucent = !shade.m_bAdditive;
	// Blended as the particle editor blends: overbright past 1 and $addself still brighten.
	shade.m_bPremultiplied = true;
	shade.m_bAddOver = sprite.m_pSprite->m_nBlend == vt::particles::Sprite_t::Blend_t::BLEND_ADD_OVER;
	shade.m_flAddSelf = sprite.m_pSprite->m_flAddSelf;
	material.m_bNoCull = true;
	auto pMaterials = std::make_shared<std::vector<vt::map::RasterMaterial_t>>( *m_pMaterials );
	sprite.m_nMaterial = static_cast<std::uint32_t>( pMaterials->size() );
	pMaterials->push_back( material );
	m_pMaterials = std::move( pMaterials );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::shared_ptr<const vt::map::CMapMesh> CMapParticles::BuildMesh( vt::map::Point_t eye, vt::map::Point_t right, vt::map::Point_t up, std::uint32_t nFirstMaterial, const std::vector<std::uint32_t> *pOnly, bool bParticles, bool bDetail, const vt::map::CViewFrustum *pFrustum ) const
{
	const bool bDetailProps = bDetail && GetDetailPropCount() > 0;
	if ( !( bParticles && IsPlaying() ) && !bDetailProps )
	{
		return nullptr;
	}
	auto *pSelf = const_cast<CMapParticles *>( this ); // sprites are read when first drawn
	std::vector<vt::map::ParticleSprite_t> sprites;
	if ( bDetailProps )
	{
		const Sprite_t &sheet = pSelf->DetailSprite();
		const std::array<int, 2> size{ std::max( 1, sheet.m_pTexture->m_nWidth ), std::max( 1, sheet.m_pTexture->m_nHeight ) };
		// Further than the game's cl_detaildist by default: a map is looked at from further off
		// than it is played.
		vt::map::DetailView_t view;
		view.m_flDistance = static_cast<float>( CPreferences::Instance().GetMapPreferences().m_flDetailDistance );
		view.m_flFade = std::min( view.m_flFade, view.m_flDistance * 0.5f );
		m_pDetailProps->Layout( eye, right, up, view, nFirstMaterial + sheet.m_nMaterial, size, sprites );
	}
	if ( !bParticles )
	{
		return sprites.empty() ? nullptr : std::make_shared<const vt::map::CMapMesh>( vt::map::BuildParticleMesh( sprites ) );
	}
	if ( !m_Dust.empty() )
	{
		const Sprite_t &dust = pSelf->DustSprite();
		const std::array<int, 2> size{ std::max( 1, dust.m_pTexture->m_nWidth ), std::max( 1, dust.m_pTexture->m_nHeight ) };
		for ( const Dust_t &emitter : m_Dust )
		{
			if ( pOnly && !std::ranges::binary_search( *pOnly, emitter.m_nObject ) )
				continue;
			emitter.m_pDust->Layout( eye, right, up, nFirstMaterial + dust.m_nMaterial, size, emitter.m_nObject, sprites );
		}
	}
	for ( const Playing_t &system : m_Playing )
	{
		// The others play on unseen, so they are warm when shown again.
		if ( pOnly && !std::ranges::binary_search( *pOnly, system.m_nObject ) )
			continue;
		if ( !system.m_bSeen )
			continue;
		// Its particles lie within its reach of its first control point (measured each step; a
		// little more before the first, and for what moves between steps).
		if ( pFrustum )
		{
			const vt::map::Point_t at = vt::map::ToPoint( system.m_pSimulation->ControlPoint( 0 ) );
			const double flReach = std::max( system.m_flReach * 1.25, PARTICLE_REACH_LEAST );
			vt::map::Box_t box;
			box.Add( vt::map::Subtract( at, { flReach, flReach, flReach } ) );
			box.Add( vt::map::Add( at, { flReach, flReach, flReach } ) );
			if ( !pFrustum->CanSee( box ) )
				continue;
		}
		const vt::particles::CLibrary *pLibrary = system.m_pLibrary.get();
		const auto quads = vt::particles::WorldLayout( *system.m_pSimulation, vt::map::ToVec3( eye ), vt::map::ToVec3( right ), vt::map::ToVec3( up ), [ pSelf, pLibrary ]( std::size_t nDefinition ) { return pSelf->SpriteFor( *pLibrary, nDefinition ); } );
		// A system's quads come in runs of one definition: its sprite looked up once a run.
		std::size_t nDefinition = SIZE_MAX;
		const Sprite_t *pSprite = nullptr;
		sprites.reserve( sprites.size() + quads.size() );
		for ( const vt::particles::WorldQuad_t &quad : quads )
		{
			if ( quad.m_nDefinition != nDefinition )
			{
				nDefinition = quad.m_nDefinition;
				const auto found = m_Sprites.find( { pLibrary, nDefinition } );
				pSprite = found == m_Sprites.end() ? nullptr : &found->second;
			}
			if ( !pSprite )
				continue;
			vt::map::ParticleSprite_t &sprite = sprites.emplace_back();
			sprite.m_Corners = quad.m_Corners;
			sprite.m_Rect = quad.m_Rect;
			sprite.m_Color = { quad.m_vecColor[ 0 ], quad.m_vecColor[ 1 ], quad.m_vecColor[ 2 ], quad.m_flAlpha };
			sprite.m_nMaterial = nFirstMaterial + pSprite->m_nMaterial;
			sprite.m_TextureSize = { std::max( 1, pSprite->m_pTexture->m_nWidth ), std::max( 1, pSprite->m_pTexture->m_nHeight ) };
			sprite.m_nObject = system.m_nObject;
		}
	}
	return sprites.empty() ? nullptr : std::make_shared<const vt::map::CMapMesh>( vt::map::BuildParticleMesh( sprites ) );
}
