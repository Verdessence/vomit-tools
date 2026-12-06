//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapAnimations.h.
//
//===========================================================================//
#include "map/MapAnimations.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "kv1/Kv1.h"
#include "map/MapRenderData.h"
#include "map/MapResources.h"
#include "map/Props.h"
#include "map/Scene.h"
#include "model/Anim.h"
#include "vfs/Vfs.h"

namespace
{

// The sequence flag the game loops by.
constexpr int STUDIO_LOOPING = 1;
// Models further from the camera than this hold their pose.
constexpr double ANIMATION_DISTANCE = 4096.0;

//-----------------------------------------------------------------------------
// Purpose: Classes whose model never moves in the game, whatever their sequence.
//-----------------------------------------------------------------------------
bool IsStillClass( std::string_view szClass )
{
	return vt::kv1::EqualsIgnoreCase( szClass, "prop_static" ) || vt::kv1::EqualsIgnoreCase( szClass, "prop_detail" ) || vt::kv1::EqualsIgnoreCase( szClass, "prop_physics" ) ||
		vt::kv1::EqualsIgnoreCase( szClass, "prop_physics_multiplayer" ) || vt::kv1::EqualsIgnoreCase( szClass, "prop_physics_override" );
}

//-----------------------------------------------------------------------------
// Purpose: How many frames the sequence's first animation has (two at least: a loop moves).
//-----------------------------------------------------------------------------
int LoopFrames( const vt::model::CStudioFile &file, std::size_t nSequence )
{
	const auto &sequence = file.m_Sequences[ nSequence ];
	const int nAnimation = sequence.m_Animations.empty() ? -1 : sequence.m_Animations.front();
	if ( nAnimation < 0 || static_cast<std::size_t>( nAnimation ) >= file.m_Animations.size() )
		return 2;
	return std::max( 2, file.m_Animations[ static_cast<std::size_t>( nAnimation ) ].m_nFrames );
}

//-----------------------------------------------------------------------------
// Purpose: A loop's length: the sequence's first animation's frames at its rate.
//-----------------------------------------------------------------------------
double LoopSeconds( const vt::model::CStudioFile &file, std::size_t nSequence )
{
	const auto &sequence = file.m_Sequences[ nSequence ];
	if ( sequence.m_Animations.empty() )
		return 0.0;
	const int nAnimation = sequence.m_Animations.front();
	if ( nAnimation < 0 || static_cast<std::size_t>( nAnimation ) >= file.m_Animations.size() )
		return 0.0;
	const auto &animation = file.m_Animations[ static_cast<std::size_t>( nAnimation ) ];
	if ( animation.m_flFps <= 0.0f || animation.m_nFrames < 2 )
		return 0.0;
	return static_cast<double>( animation.m_nFrames - 1 ) / animation.m_flFps;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapAnimations::SetFiles( std::shared_ptr<const vt::vfs::CFileSystem> pFiles )
{
	if ( pFiles == m_pFiles )
		return;
	m_pFiles = std::move( pFiles );
	m_Studios.clear();
	m_Animated.clear();
	m_pScanned.reset();
	m_pScannedParts = nullptr;
	m_Posed.clear();
}

//-----------------------------------------------------------------------------
// Purpose: A model's sequences, read once.
//-----------------------------------------------------------------------------
const CMapAnimations::Studio_t &CMapAnimations::StudioFor( const std::string &szModel )
{
	if ( const auto it = m_Studios.find( szModel ); it != m_Studios.end() )
		return it->second;
	Studio_t &studio = m_Studios[ szModel ];
	if ( !m_pFiles )
		return studio;
	const vt::model::Reader_t read = [ this ]( std::string_view szPath ) { return m_pFiles->Read( szPath ); };
	studio.m_File = vt::model::ReadStudio( szModel, read );
	if ( studio.m_File && !studio.m_File->m_Includes.empty() )
	{
		std::vector<std::string> problems;
		studio.m_Includes = vt::model::LoadIncludes( *studio.m_File, read, problems );
	}
	return studio;
}

//-----------------------------------------------------------------------------
// Purpose: The entities that play: a model the map has loaded, a class that moves, and a
//          sequence (the one named, else its idle: MapIdleSequence) that loops and lasts.
//-----------------------------------------------------------------------------
void CMapAnimations::Scan( const vt::map::CScene &scene, const CMapResources &resources )
{
	m_Animated.clear();
	for ( std::size_t i = 0; i < scene.m_Entities.size() && m_Animated.size() < MAX_ANIMATED; i++ )
	{
		const vt::map::EntityVisual_t &visual = scene.m_Entities[ i ];
		if ( visual.m_szModel.empty() || IsStillClass( scene.m_Map.m_Entities[ i ].GetClassname() ) )
			continue;
		const std::uint32_t nObject = scene.EntityObject( i );
		if ( scene.IsDeleted( nObject ) )
			continue;
		const std::string szModel = vt::vfs::NormalizePath( visual.m_szModel );
		if ( !resources.FindPropModel( { szModel, visual.m_nSkin, visual.m_nBody, visual.m_szSequence } ) )
			continue; // not loaded (yet): looked at again when the props are placed again
		const Studio_t &studio = StudioFor( szModel );
		if ( !studio.m_File )
			continue;
		const vt::model::CStudioFile *pFile = &*studio.m_File;
		std::optional<std::size_t> sequence;
		if ( visual.m_szSequence.empty() )
		{
			if ( const auto idle = MapIdleSequence( *studio.m_File, studio.m_Includes ) )
			{
				pFile = idle->first;
				sequence = idle->second;
			}
		}
		else
		{
			const auto find = [ & ]( const vt::model::CStudioFile &source ) -> std::optional<std::size_t> {
				for ( std::size_t n = 0; n < source.m_Sequences.size(); n++ )
					if ( vt::kv1::EqualsIgnoreCase( source.m_Sequences[ n ].m_szName, visual.m_szSequence ) )
						return n;
				return std::nullopt;
			};
			sequence = find( *pFile );
			for ( const vt::model::CStudioFile &include : studio.m_Includes )
			{
				if ( sequence )
					break;
				if ( ( sequence = find( include ) ) )
					pFile = &include;
			}
		}
		if ( !sequence || !( pFile->m_Sequences[ *sequence ].m_nFlags & STUDIO_LOOPING ) )
			continue;
		const double flDuration = LoopSeconds( *pFile, *sequence );
		if ( flDuration <= 0.0 )
			continue;
		m_Animated.push_back( { nObject, pFile, *sequence, flDuration, LoopFrames( *pFile, *sequence ) } );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapAnimations::HasAnimated( const std::shared_ptr<const vt::map::CScene> &pScene, const CMapResources &resources )
{
	if ( !pScene || !m_pFiles )
		return false;
	const bool bNewScene = m_pScanned.lock() != pScene;
	const void *pParts = resources.GetPropParts().get();
	if ( bNewScene || pParts != m_pScannedParts )
	{
		Scan( *pScene, resources );
		m_pScanned = pScene;
		m_pScannedParts = pParts;
		if ( bNewScene )
			m_Posed.clear(); // an edit may have moved a prop: its mesh is made again
	}
	return !m_Animated.empty();
}

//-----------------------------------------------------------------------------
// Purpose: Each animated model posed at the time, in place of the one the frame has; the
//          frame then draws the models one by one rather than as one mesh.
//-----------------------------------------------------------------------------
void CMapAnimations::Apply( MapFrame_t &frame, const CMapResources &resources, double flSeconds )
{
	if ( !frame.m_pScene || !frame.m_pPropParts || frame.m_bEntityPreview || !HasAnimated( frame.m_pScene, resources ) )
		return;
	const vt::map::CScene &scene = *frame.m_pScene;
	std::shared_ptr<vt::map::MeshParts_t> pParts;
	// Props of one model at one frame of one sequence share their pose.
	std::map<std::tuple<const void *, const vt::model::CStudioFile *, std::size_t, int>, std::shared_ptr<const vt::model::CModel>> poses;
	const vt::map::CViewFrustum frustum = frame.m_Camera.GetFrustum();
	const vt::map::Point_t eye = frame.m_Camera.m_Eye;
	for ( const Animated_t &animated : m_Animated )
	{
		const auto part = frame.m_pPropParts->find( animated.m_nObject );
		if ( part == frame.m_pPropParts->end() || !part->second || animated.m_nObject >= scene.GetObjectCount() || scene.IsDeleted( animated.m_nObject ) )
			continue;
		// Only what this view can see, near enough for its moving to show, is posed again; the
		// rest keep the pose they last had (a big map plays a hundred, each a new mesh to upload
		// each frame of its animation). Its still mesh's bounds, grown for how far a pose reaches.
		vt::map::Box_t bounds;
		for ( const vt::map::MeshChunk_t &chunk : part->second->m_Chunks )
			bounds.Add( chunk.m_Bounds );
		if ( !bounds.IsEmpty() )
		{
			const vt::map::Point_t size = vt::map::Subtract( bounds.m_Maxs, bounds.m_Mins );
			const double flGrow = std::max( { size[ 0 ], size[ 1 ], size[ 2 ] } ) * 0.5;
			bounds.m_Mins = vt::map::Subtract( bounds.m_Mins, { flGrow, flGrow, flGrow } );
			bounds.m_Maxs = vt::map::Add( bounds.m_Maxs, { flGrow, flGrow, flGrow } );
		}
		const vt::map::Point_t middle = vt::map::Scale( vt::map::Add( bounds.m_Mins, bounds.m_Maxs ), 0.5 );
		const bool bPosed = !bounds.IsEmpty() && frustum.CanSee( bounds ) && vt::map::Length( vt::map::Subtract( middle, eye ) ) <= ANIMATION_DISTANCE;
		if ( !bPosed )
		{
			if ( const auto held = m_Posed.find( animated.m_nObject ); held != m_Posed.end() && held->second.m_pMesh )
			{
				if ( !pParts )
					pParts = std::make_shared<vt::map::MeshParts_t>( *frame.m_pPropParts );
				( *pParts )[ animated.m_nObject ] = held->second.m_pMesh;
			}
			continue;
		}
		const vt::map::EntityVisual_t &visual = scene.m_Entities[ scene.GetIndex( animated.m_nObject ) ];
		const vt::map::PropModel_t *pModel = resources.FindPropModel( { vt::vfs::NormalizePath( visual.m_szModel ), visual.m_nSkin, visual.m_nBody, visual.m_szSequence } );
		if ( !pModel || !pModel->m_pModel )
			continue;
		// The whole frame of the animation the time is in: held until the next.
		const double flCycle = std::fmod( flSeconds / animated.m_flDuration, 1.0 );
		const int nFrame = std::clamp( static_cast<int>( flCycle * ( animated.m_nFrames - 1 ) ), 0, animated.m_nFrames - 2 );
		Posed_t &posed = m_Posed[ animated.m_nObject ];
		if ( posed.m_nFrame != nFrame || !posed.m_pMesh )
		{
			auto &pPose = poses[ { pModel->m_pModel.get(), animated.m_pFile, animated.m_nSequence, nFrame } ];
			if ( !pPose )
			{
				std::vector<float> parameters;
				for ( const vt::model::PoseParameter_t &parameter : animated.m_pFile->m_Parameters )
					parameters.push_back( std::clamp( 0.0f, std::min( parameter.m_flStart, parameter.m_flEnd ), std::max( parameter.m_flStart, parameter.m_flEnd ) ) );
				const float flAt = static_cast<float>( nFrame ) / static_cast<float>( animated.m_nFrames - 1 );
				if ( const auto pose = vt::model::SampleSequence( *animated.m_pFile, animated.m_nSequence, flAt, parameters, *pModel->m_pModel ) )
					pPose = std::make_shared<vt::model::CModel>( vt::model::Deform( *pModel->m_pModel, *pose ) );
			}
			if ( !pPose )
				continue;
			auto angles = visual.m_Angles;
			angles[ 0 ] = visual.m_bInvertPitch ? -angles[ 0 ] : angles[ 0 ];
			const vt::map::PropPlacement_t placement{ animated.m_nObject, 0, vt::map::Transform_t::FromAngles( visual.m_Origin, angles, visual.m_flModelScale ) };
			if ( !posed.m_pFirst )
			{
				vt::map::PropModel_t model = *pModel;
				model.m_pModel = pPose;
				model.m_pPosed.reset();
				std::vector<std::pair<std::uint32_t, std::uint32_t>> sources;
				posed.m_pFirst = std::make_shared<vt::map::CMapMesh>( vt::map::BuildPropMesh( { &model, 1 }, { &placement, 1 }, 1024.0, &sources ) );
				posed.m_Sources.clear();
				for ( const auto &[ nPlacement, nVertex ] : sources )
					posed.m_Sources.push_back( nVertex );
				posed.m_pMesh = posed.m_pFirst;
			}
			else
			{
				// The first mesh's shape, its vertices where this pose has them.
				auto pMesh = std::make_shared<vt::map::CMapMesh>( *posed.m_pFirst );
				vt::map::Box_t bounds;
				for ( std::size_t i = 0; i < pMesh->m_Vertices.size() && i < posed.m_Sources.size(); i++ )
				{
					const std::uint32_t nVertex = posed.m_Sources[ i ];
					if ( nVertex >= pPose->m_Vertices.size() )
						continue;
					const vt::model::Vertex_t &source = pPose->m_Vertices[ nVertex ];
					vt::map::MeshVertex_t &vertex = pMesh->m_Vertices[ i ];
					vertex.m_vecPosition = vt::map::ToVec3( placement.m_Transform.Apply( vt::map::ToPoint( source.m_vecPosition ) ) );
					vertex.m_vecNormal = vt::map::ToVec3( vt::map::Normalized( placement.m_Transform.Rotate( vt::map::ToPoint( source.m_vecNormal ) ) ) );
					bounds.Add( vt::map::ToPoint( vertex.m_vecPosition ) );
				}
				for ( vt::map::MeshChunk_t &chunk : pMesh->m_Chunks )
					chunk.m_Bounds = bounds; // one prop: one chunk
				posed.m_pMesh = std::move( pMesh );
			}
			posed.m_nFrame = nFrame;
		}
		if ( !pParts )
			pParts = std::make_shared<vt::map::MeshParts_t>( *frame.m_pPropParts );
		( *pParts )[ animated.m_nObject ] = posed.m_pMesh;
	}
	if ( pParts )
	{
		frame.m_pPropParts = std::move( pParts );
		frame.m_pPropMesh.reset();
	}
}
