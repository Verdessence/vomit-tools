//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapRenderData.h.
//
//===========================================================================//
#include "MapRenderData.h"

#include "bsp/Vis.h"
#include "map/RenderFx.h"
#include "MapParticles.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>

#include "Preferences.h"
#include "kv1/Kv1.h"
#include "map/Cull.h"
#include "map/MapResources.h"
#include "map/MapConstants.h"
#include "map/MapDocument.h"
#include "map/Overlay.h"
#include "map/Props.h"
#include "util/Numbers.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A box's six faces (wound clockwise seen from outside, as brush faces are) and twelve
//          edges, added to mesh for one object.
//-----------------------------------------------------------------------------
void AddBox( vt::map::CMapMesh &mesh, const vt::map::Box_t &box, std::uint32_t nObject )
{
	using vt::map::Point_t;
	const Point_t &n = box.m_Mins;
	const Point_t &x = box.m_Maxs;
	// Each face: its outward normal and its corners, clockwise seen from outside.
	const std::array<std::pair<Point_t, std::array<Point_t, 4>>, 6> faces = { {
		{ { 0, 0, 1 }, { { { n[ 0 ], x[ 1 ], x[ 2 ] }, { x[ 0 ], x[ 1 ], x[ 2 ] }, { x[ 0 ], n[ 1 ], x[ 2 ] }, { n[ 0 ], n[ 1 ], x[ 2 ] } } } },
		{ { 0, 0, -1 }, { { { n[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], n[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], n[ 2 ] }, { n[ 0 ], x[ 1 ], n[ 2 ] } } } },
		{ { -1, 0, 0 }, { { { n[ 0 ], x[ 1 ], x[ 2 ] }, { n[ 0 ], n[ 1 ], x[ 2 ] }, { n[ 0 ], n[ 1 ], n[ 2 ] }, { n[ 0 ], x[ 1 ], n[ 2 ] } } } },
		{ { 1, 0, 0 }, { { { x[ 0 ], n[ 1 ], x[ 2 ] }, { x[ 0 ], x[ 1 ], x[ 2 ] }, { x[ 0 ], x[ 1 ], n[ 2 ] }, { x[ 0 ], n[ 1 ], n[ 2 ] } } } },
		{ { 0, 1, 0 }, { { { x[ 0 ], x[ 1 ], x[ 2 ] }, { n[ 0 ], x[ 1 ], x[ 2 ] }, { n[ 0 ], x[ 1 ], n[ 2 ] }, { x[ 0 ], x[ 1 ], n[ 2 ] } } } },
		{ { 0, -1, 0 }, { { { n[ 0 ], n[ 1 ], x[ 2 ] }, { x[ 0 ], n[ 1 ], x[ 2 ] }, { x[ 0 ], n[ 1 ], n[ 2 ] }, { n[ 0 ], n[ 1 ], n[ 2 ] } } } },
	} };
	for ( const auto &[ normal, corners ] : faces )
	{
		const auto nBase = static_cast<std::uint32_t>( mesh.m_Vertices.size() );
		for ( const Point_t &p : corners )
		{
			vt::map::MeshVertex_t vertex;
			vertex.m_vecPosition = vt::map::ToVec3( p );
			vertex.m_vecNormal = vt::map::ToVec3( normal );
			vertex.m_nObject = nObject;
			mesh.m_Vertices.push_back( vertex );
		}
		mesh.m_Indices.insert( mesh.m_Indices.end(), { nBase, nBase + 1, nBase + 2, nBase, nBase + 2, nBase + 3 } );
		mesh.m_Lines.insert( mesh.m_Lines.end(), { nBase, nBase + 1, nBase + 1, nBase + 2, nBase + 2, nBase + 3, nBase + 3, nBase } );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The same material but for where its proxies have moved it (the frame, the scroll,
//          the colour): the 2D views, which draw no motion, needn't draw again for that.
//-----------------------------------------------------------------------------
bool SameButMotion( const vt::map::RasterMaterial_t &a, const vt::map::RasterMaterial_t &b )
{
	if ( !a.m_bAnimated || !b.m_bAnimated || a.m_pFrames != b.m_pFrames )
		return a == b;
	vt::map::RasterMaterial_t still = b;
	still.m_Shade.m_pBase = a.m_Shade.m_pBase;
	still.m_Shade.m_UvTransform = a.m_Shade.m_UvTransform;
	still.m_Shade.m_vecColor = a.m_Shade.m_vecColor;
	still.m_Shade.m_flAlpha = a.m_Shade.m_flAlpha;
	return a == still;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::RasterScene_t MapFrame_t::MakeScene() const
{
	vt::map::RasterScene_t scene;
	if ( m_pScene )
	{
		scene.m_Meshes.push_back( &m_pScene->GetMesh() );
		scene.m_AsRead.insert( &m_pScene->GetMesh() );
		if ( !m_pScene->GetInstanceMesh().m_Vertices.empty() )
		{
			scene.m_Meshes.push_back( &m_pScene->GetInstanceMesh() );
			if ( m_bEntityPreview )
				scene.m_AsRead.insert( &m_pScene->GetInstanceMesh() );
		}
		// Keep this slot even when empty, so the other GPU buffers retain their positions.
		scene.m_Meshes.push_back( &m_pScene->GetEditMesh() );
		scene.m_Overridden.insert( &m_pScene->GetEditMesh() );
		for ( const auto &[ nSolid, pMesh ] : m_pScene->m_SolidMeshes )
			scene.m_Meshes.push_back( pMesh.get() );
	}
	auto append = [ & ]( const std::shared_ptr<const vt::map::CMapMesh> &pMesh, bool bModel = false, bool bBefore = false ) {
		if ( !pMesh )
			return;
		scene.m_Meshes.push_back( pMesh.get() );
		if ( bBefore )
			scene.m_AsRead.insert( pMesh.get() );
		if ( bModel )
		{
			scene.m_Models.insert( pMesh.get() );
			if ( !m_bModelEdges )
				scene.m_NoWireframe.insert( pMesh.get() );
		}
	};
	auto appendParts = [ & ]( const auto &pParts, const auto &pCombined, bool bModel = false ) {
		if ( pParts )
			for ( const auto &[ nObject, pPart ] : *pParts )
				append( pPart, bModel, m_bEntityPreview && std::ranges::binary_search( m_EntityPreviewObjects, nObject ) );
		else
			append( pCombined, bModel, m_bEntityPreview );
	};
	if ( m_pEntityBaseMesh )
	{
		scene.m_Meshes.push_back( m_pEntityBaseMesh.get() );
		scene.m_AsRead.insert( m_pEntityBaseMesh.get() );
		appendParts( m_pEntityParts, std::shared_ptr<const vt::map::CMapMesh>{} );
	}
	else
		appendParts( m_pEntityParts, std::shared_ptr<const vt::map::CMapMesh>{} );
	appendParts( m_pPropParts, m_pPropMesh, true );
	appendParts( m_pOverlayParts, m_pOverlayMesh );
	append( m_pSpriteMesh, false, m_bEntityPreview );
	if ( m_pEntityPreviewMesh )
		scene.m_Meshes.push_back( m_pEntityPreviewMesh.get() );
	// Last: they are see-through, drawn over what is behind them.
	if ( m_pVoidMesh )
		scene.m_Meshes.push_back( m_pVoidMesh.get() );
	if ( m_pParticleMesh )
		scene.m_Meshes.push_back( m_pParticleMesh.get() );
	if ( m_pModelBoxMesh )
	{
		scene.m_Meshes.push_back( m_pModelBoxMesh.get() );
		if ( m_bEntityPreview )
			scene.m_AsRead.insert( m_pModelBoxMesh.get() );
	}
	if ( m_pMaterials )
	{
		scene.m_Materials = *m_pMaterials;
	}
	if ( m_pFlags )
	{
		scene.m_ObjectFlags = *m_pFlags;
	}
	if ( m_pTints )
		scene.m_ObjectTints = *m_pTints;
	if ( m_pFlatColors )
	{
		scene.m_ObjectColors = *m_pFlatColors;
	}
	if ( m_pLineColors )
	{
		scene.m_LineColors = *m_pLineColors;
	}
	scene.m_Lines = m_Lines;
	if ( m_pMeshLights )
	{
		scene.m_MeshLights.resize( scene.m_Meshes.size() );
		for ( std::size_t i = 0; i < scene.m_Meshes.size(); i++ )
		{
			if ( const auto it = m_pMeshLights->find( scene.m_Meshes[ i ] ); it != m_pMeshLights->end() && it->second )
			{
				scene.m_MeshLights[ i ] = *it->second;
			}
		}
	}
	return scene;
}

//-----------------------------------------------------------------------------
// Purpose: The colour Hammer++ gives a group of its own: a bright hue picked from its id, so it
//          stays the same each time the map is opened.
//-----------------------------------------------------------------------------
QColor MapGroupColor( int nGroupId )
{
	const double flHue = std::fmod( static_cast<double>( static_cast<std::uint32_t>( nGroupId ) * 2654435761u ) / 4294967296.0 + 0.1, 1.0 );
	const QColor color = QColor::fromHsvF( static_cast<float>( flHue ), 0.65f, 1.0f );
	return QColor{ color.red(), color.green(), color.blue() }; // as 8-bit RGB, which is what is drawn
}

//-----------------------------------------------------------------------------
// Purpose: A prop's edges are its shape; on a model that only stands for an entity (a player
//          start, an NPC), they are a mass of triangles over everything, and its box says more.
//-----------------------------------------------------------------------------
bool MapSelectedModelEdges( const vt::map::CScene &scene, std::uint32_t nObject )
{
	if ( nObject >= scene.GetObjectCount() || scene.IsSolidObject( nObject ) )
	{
		return true;
	}
	const std::size_t nEntity = scene.GetIndex( nObject );
	if ( scene.m_Entities[ nEntity ].m_szModel.empty() )
	{
		return true;
	}
	switch ( CPreferences::Instance().GetMapPreferences().m_nSelectedModels )
	{
		case MapSelectedModels_t::MAP_SELECTED_MODELS_EDGES: return true;
		case MapSelectedModels_t::MAP_SELECTED_MODELS_BOX: return false;
		case MapSelectedModels_t::MAP_SELECTED_MODELS_PROPS: break;
	}
	const std::string_view szClass = scene.m_Map.m_Entities[ nEntity ].GetClassname();
	return szClass.size() > 5 && vt::kv1::EqualsIgnoreCase( szClass.substr( 0, 5 ), "prop_" );
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's precedence for line colours (the selection's red is the caller's): broken
//          solids, then (with group colours on) the outermost group's colour, the first
//          visgroup's (when chosen), then the entity's, then the world brush's own (Hammer++'s),
//          then the world's.
//-----------------------------------------------------------------------------
std::vector<std::array<std::uint8_t, 3>> MapLineColors( const vt::map::CScene &scene, const MapViewSettings_t &settings )
{
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	const vt::map::CMap &map = scene.m_Map;
	std::unordered_map<int, std::size_t> groups;
	for ( std::size_t i = 0; i < map.m_Groups.size(); i++ )
	{
		groups.emplace( map.m_Groups[ i ].m_nId, i );
	}
	std::unordered_map<int, QColor> visgroups;
	for ( const vt::map::Visgroup_t &visgroup : map.m_Visgroups )
	{
		visgroups.emplace( visgroup.m_nId, QColor{ visgroup.m_Color.m_nR, visgroup.m_Color.m_nG, visgroup.m_Color.m_nB } );
	}
	// A group's colour, from the group a nested one sits in at the top.
	auto groupColor = [ & ]( int nGroup ) -> std::optional<QColor> {
		int nTop = 0;
		for ( int nDepth = 0; nGroup != 0 && nDepth < 64; nDepth++ )
		{
			const auto it = groups.find( nGroup );
			if ( it == groups.end() )
			{
				break;
			}
			nTop = nGroup;
			nGroup = map.m_Groups[ it->second ].m_Editor.m_nGroup;
		}
		if ( nTop == 0 )
		{
			return std::nullopt;
		}
		if ( preferences.m_nGroupColors == MapGroupColors_t::MAP_GROUP_COLORS_SAVED )
		{
			const vt::map::EditorInfo_t &editor = map.m_Groups[ groups.at( nTop ) ].m_Editor;
			return editor.m_bHasColor ? std::optional<QColor>{ QColor{ editor.m_Color.m_nR, editor.m_Color.m_nG, editor.m_Color.m_nB } } : std::nullopt;
		}
		return MapGroupColor( nTop );
	};
	const bool bGroups = settings.m_bUseGroupColors && preferences.m_nGroupColors != MapGroupColors_t::MAP_GROUP_COLORS_NONE;
	std::vector<std::array<std::uint8_t, 3>> colors( scene.GetObjectCount() );
	for ( std::uint32_t n = 0; n < scene.GetObjectCount(); n++ )
	{
		QColor color = preferences.m_Colors.m_Brush;
		const int nEntity = scene.GetObjectEntity( n );
		const vt::map::EditorInfo_t &editor = nEntity >= 0 ? map.m_Entities[ static_cast<std::size_t>( nEntity ) ].m_Editor : scene.GetObjectEditor( n );
		std::optional<QColor> grouped = bGroups ? groupColor( editor.m_nGroup ) : std::nullopt;
		if ( scene.IsSolidObject( n ) && !scene.m_Solids[ scene.GetIndex( n ) ].IsValid() )
		{
			color = preferences.m_Colors.m_Invalid;
		}
		else if ( grouped )
		{
			color = *grouped;
		}
		else if ( settings.m_bUseGroupColors && preferences.m_bVisgroupColors && !editor.m_Visgroups.empty() && visgroups.contains( editor.m_Visgroups.front() ) )
		{
			color = visgroups.at( editor.m_Visgroups.front() );
		}
		else if ( nEntity >= 0 )
		{
			const vt::map::EntityVisual_t &visual = scene.m_Entities[ static_cast<std::size_t>( nEntity ) ];
			color = visual.m_bClassColor ? QColor{ visual.m_Color.m_nR, visual.m_Color.m_nG, visual.m_Color.m_nB } : preferences.m_Colors.m_Entity;
		}
		else if ( preferences.m_bBrushColors && editor.m_bHasColor )
		{
			// Hammer++ draws a world brush in the colour its editor block gives it.
			color = QColor{ editor.m_Color.m_nR, editor.m_Color.m_nG, editor.m_Color.m_nB };
		}
		colors[ n ] = { static_cast<std::uint8_t>( color.red() ), static_cast<std::uint8_t>( color.green() ), static_cast<std::uint8_t>( color.blue() ) };
	}
	return colors;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapRenderData::CMapRenderData( const CMapDocument &document )
	: m_Document( document )
{
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::uint32_t CMapRenderData::GetEntityMaterial() const
{
	return m_nEntityMaterial;
}

//-----------------------------------------------------------------------------
// Purpose: What depends only on the scene: the entity boxes, the flat colours, and plain
//          materials until textures come.
//-----------------------------------------------------------------------------
void CMapRenderData::Rebuild()
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( pScene && m_pBuiltFor && pScene->m_pMesh.get() == m_pBuiltMesh )
	{
		Refresh();
		return;
	}
	m_pBuiltFor = pScene;
	m_pBuiltMesh = pScene ? pScene->m_pMesh.get() : nullptr;
	m_pEntityBaseParts.reset();
	m_pEntityAllParts.reset();
	m_nEntityMaterial = pScene ? static_cast<std::uint32_t>( pScene->m_Materials.size() ) + MAP_MATERIAL_RESERVE : 0;
	m_nStateFor = ~0ull;
	m_LineColorsFor = {};
	m_nGeneration++;
	std::shared_ptr<const vt::sky::CCube> pSky = std::move( m_Frame.m_pSky );
	std::shared_ptr<const vt::sky::SkyTransforms_t> pSkyTransforms = std::move( m_Frame.m_pSkyTransforms );
	std::shared_ptr<const vt::sky::CCube> pEnvMap = std::move( m_Frame.m_pEnvMap );
	m_Frame = {};
	m_Frame.m_pSky = std::move( pSky );
	m_Frame.m_pSkyTransforms = std::move( pSkyTransforms );
	m_Frame.m_pEnvMap = std::move( pEnvMap );
	if ( !pScene )
	{
		return;
	}
	m_Frame.m_pScene = m_Document.GetSharedScene();
	m_PropObjects.clear();
	m_PropBounds.clear();
	m_pSprites.reset();
	m_pReceivedSprites.reset();
	m_SpriteObjects.clear();
	BuildEntityBoxes();

	auto pMaterials = std::make_shared<std::vector<vt::map::RasterMaterial_t>>( m_nEntityMaterial + 1 );
	pMaterials->back().m_bObjectColor = true;
	// The map's own (its faces', and the places kept for new ones) take the 3D grid.
	for ( std::uint32_t n = 0; n < m_nEntityMaterial; n++ )
		( *pMaterials )[ n ].m_Shade.m_bGrid = true;
	m_Frame.m_pMaterials = pMaterials;

	UpdateFlatColors();
}

//-----------------------------------------------------------------------------
// Purpose: The same map, edited: the frame takes the new scene, and what is worked out per object
//          is made again; the textures, props, sprites and overlays stay.
//-----------------------------------------------------------------------------
void CMapRenderData::Refresh()
{
	m_pBuiltFor = m_Document.GetScene();
	m_Frame.m_pScene = m_Document.GetSharedScene();
	m_Frame.m_bEntityPreview = m_Document.GetEntityPreviewBase() != nullptr;
	m_Frame.m_EntityPreviewObjects = m_Frame.m_bEntityPreview ? m_Document.GetPreviewObjects() : std::vector<std::uint32_t>{};
	if ( m_Frame.m_bEntityPreview )
	{
		UpdateEntityPreview( m_PreviewRight, m_PreviewUp );
		m_nGeneration++;
		return;
	}
	m_Frame.m_pEntityPreviewMesh.reset();
	if ( m_Frame.m_pScene && m_Frame.m_pScene->m_bDisplacementEdit )
	{
		m_nGeneration++;
		return;
	}
	m_nStateFor = ~0ull;
	m_LineColorsFor = {};
	BuildEntityBoxes();
	UpdateFlatColors();
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose: Keep a drag's changing geometry separate from every committed GPU buffer.
//-----------------------------------------------------------------------------
void CMapRenderData::UpdateEntityPreview( vt::map::Point_t right, vt::map::Point_t up )
{
	m_PreviewRight = right;
	m_PreviewUp = up;
	const auto *pScene = m_Document.GetScene();
	auto pMesh = std::make_shared<vt::map::CMapMesh>( m_pResources && pScene ? m_pResources->BuildEntityPreview( *pScene, m_Document.GetPreviewObjects(), right, up, m_Document.GetEntityPreviewBase() ) : vt::map::CMapMesh{} );
	for ( const auto nObject : m_Document.GetPreviewObjects() )
	{
		// Solids in the preview draw from their own meshes in the scene.
		if ( !pScene || pScene->IsSolidObject( nObject ) || pScene->IsDeleted( nObject ) || std::ranges::binary_search( m_PropObjects, nObject ) || std::ranges::binary_search( m_SpriteObjects, nObject ) )
			continue;
		const auto &visual = pScene->m_Entities[ pScene->GetIndex( nObject ) ];
		if ( !visual.m_bPoint )
			continue;
		if ( !visual.m_bOverlay && !visual.m_bDecal && std::ranges::any_of( pMesh->m_Vertices, [ & ]( const auto &vertex ) { return vertex.m_nObject == nObject; } ) )
			continue;
		const auto nFirst = static_cast<std::uint32_t>( pMesh->m_Indices.size() );
		AddBox( *pMesh, pScene->GetEntityBox( pScene->GetIndex( nObject ) ), nObject );
		pMesh->m_Batches.push_back( { GetEntityMaterial(), ~0u, nFirst, static_cast<std::uint32_t>( pMesh->m_Indices.size() ) - nFirst } );
	}
	m_Frame.m_pEntityPreviewMesh = std::move( pMesh );
}

//-----------------------------------------------------------------------------
// Purpose: Once initial models, sprites and projections arrive, omit their temporary boxes from
//          the base buffer so maps with many entities keep a small number of draw calls.
//-----------------------------------------------------------------------------
void CMapRenderData::CompactEntityBoxes()
{
	if ( !m_Document.GetScene() )
		return;
	if ( m_Document.GetScene() != m_pBuiltFor )
		Rebuild();
	m_pEntityBaseParts.reset();
	m_pEntityAllParts.reset();
	m_Frame.m_pEntityBaseMesh.reset();
	BuildEntityBoxes();
	m_nStateFor = ~0ull;
	++m_nGeneration;
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's flat colour for each object: the solid's own editor colour, or the
//          entity's (the preferences' for classes without one); sprites take their tint, which
//          they are multiplied by.
//-----------------------------------------------------------------------------
void CMapRenderData::UpdateFlatColors()
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	m_nFlatFor = CPreferences::Instance().GetMapRevision();
	if ( !pScene )
	{
		return;
	}
	const QColor entity = CPreferences::Instance().GetMapPreferences().m_Colors.m_Entity;
	auto pFlat = std::make_shared<std::vector<std::array<std::uint8_t, 3>>>( pScene->GetObjectCount() );
	for ( std::uint32_t n = 0; n < pScene->GetObjectCount(); n++ )
	{
		vt::map::Color_t color = pScene->GetObjectEditor( n ).m_Color;
		if ( !pScene->IsSolidObject( n ) )
		{
			const vt::map::EntityVisual_t &visual = pScene->m_Entities[ pScene->GetIndex( n ) ];
			color = visual.m_bClassColor ? visual.m_Color : vt::map::Color_t{ static_cast<std::uint8_t>( entity.red() ), static_cast<std::uint8_t>( entity.green() ), static_cast<std::uint8_t>( entity.blue() ) };
		}
		( *pFlat )[ n ] = { color.m_nR, color.m_nG, color.m_nB };
	}
	for ( const vt::map::SpritePlacement_t &sprite : m_pSprites ? *m_pSprites : std::vector<vt::map::SpritePlacement_t>{} )
	{
		if ( sprite.m_nObject < pFlat->size() )
		{
			( *pFlat )[ sprite.m_nObject ] = sprite.m_Tint;
		}
	}
	m_Frame.m_pFlatColors = pFlat;
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose: The boxes of point entities, but for those drawn as their model, sprite or
//          instance.
//-----------------------------------------------------------------------------
void CMapRenderData::BuildEntityBoxes()
{
	const vt::map::CScene *pScene = m_Document.GetEntityPreviewBase() ? m_Document.GetEntityPreviewBase() : m_Document.GetScene();
	// func_instances whose file was read show what it holds instead.
	std::vector<std::uint32_t> instances;
	if ( pScene )
	{
		for ( const vt::map::PlacedInstance_t &placed : pScene->m_Instances )
		{
			instances.push_back( placed.m_nObject );
		}
	}
	std::ranges::sort( instances );
	std::vector<bool> projected( pScene ? pScene->GetObjectCount() : 0, false );
	if ( m_Frame.m_pOverlayMesh )
		for ( const auto &vertex : m_Frame.m_pOverlayMesh->m_Vertices )
			if ( vertex.m_nObject < projected.size() )
				projected[ vertex.m_nObject ] = true;
	std::map<std::uint32_t, vt::map::CMapMesh> pending;
	if ( pScene )
	{
		std::vector<std::uint32_t> objects;
		for ( std::size_t e = 0; e < pScene->m_Entities.size(); e++ )
		{
			const auto &visual = pScene->m_Entities[ e ];
			const auto nObject = pScene->EntityObject( e );
			if ( ( visual.m_bOverlay || visual.m_bDecal ) && !projected[ nObject ] && !pScene->m_Map.m_Entities[ e ].m_bDeleted )
				objects.push_back( nObject );
		}
		if ( !objects.empty() )
		{
			const std::vector<vt::map::OverlayMaterial_t> materials( vt::map::OverlayMaterialNames( *pScene ).size(), { GetEntityMaterial(), { 128, 128 }, 1.0 } );
			pending = vt::map::BuildOverlayMeshes( *pScene, materials, objects );
		}
	}
	const bool bSolidChanged = pScene && std::ranges::any_of( pScene->m_Changed, [ pScene ]( std::uint32_t n ) { return n < pScene->GetObjectCount() && pScene->IsSolidObject( n ); } );
	auto pParts = std::make_shared<vt::map::MeshParts_t>();
	for ( std::size_t e = 0; pScene && e < pScene->m_Entities.size(); e++ )
	{
		const std::uint32_t nObject = pScene->EntityObject( e );
		if ( !pScene->m_Entities[ e ].m_bPoint || pScene->m_Map.m_Entities[ e ].m_bDeleted ||
			std::ranges::binary_search( instances, nObject ) || std::ranges::binary_search( m_PropObjects, nObject ) || std::ranges::binary_search( m_SpriteObjects, nObject ) )
			continue;
		if ( m_pEntityAllParts && m_pEntityAllParts->contains( nObject ) &&
			!m_pEntityAllParts->at( nObject )->m_Batches.empty() && m_pEntityAllParts->at( nObject )->m_Batches.front().m_nMaterial == GetEntityMaterial() &&
			pending.contains( nObject ) == m_PendingProjections.contains( nObject ) &&
			!( bSolidChanged && pending.contains( nObject ) ) && std::ranges::find( pScene->m_Changed, nObject ) == pScene->m_Changed.end() )
			( *pParts )[ nObject ] = m_pEntityAllParts->at( nObject );
		else
		{
			auto pPart = std::make_shared<vt::map::CMapMesh>();
			if ( const auto found = pending.find( nObject ); found != pending.end() && !found->second.m_Indices.empty() )
				*pPart = found->second;
			AddBox( *pPart, pScene->GetEntityBox( e ), nObject );
			pPart->m_Batches = { { GetEntityMaterial(), ~0u, 0, static_cast<std::uint32_t>( pPart->m_Indices.size() ) } };
			( *pParts )[ nObject ] = std::move( pPart );
		}
	}
	if ( !m_pEntityBaseParts )
	{
		auto pEntities = std::make_shared<vt::map::CMapMesh>();
		for ( const auto &[ nObject, pPart ] : *pParts )
			vt::map::AppendPlaced( *pEntities, *pPart, vt::map::Transform_t{}, std::nullopt );
		pEntities->m_Batches.clear();
		if ( !pEntities->m_Indices.empty() )
			pEntities->m_Batches.push_back( { GetEntityMaterial(), ~0u, 0, static_cast<std::uint32_t>( pEntities->m_Indices.size() ) } );
		m_pEntityBaseParts = pParts;
		m_Frame.m_pEntityBaseMesh = std::move( pEntities );
	}
	auto pOverrides = std::make_shared<vt::map::MeshParts_t>();
	std::vector<std::uint32_t> changed;
	for ( const auto &[ nObject, pPart ] : *pParts )
	{
		const auto found = m_pEntityBaseParts->find( nObject );
		if ( found == m_pEntityBaseParts->end() || found->second != pPart )
		{
			( *pOverrides )[ nObject ] = pPart;
			changed.push_back( nObject );
		}
	}
	for ( const auto &[ nObject, pPart ] : *m_pEntityBaseParts )
		if ( !pParts->contains( nObject ) )
			changed.push_back( nObject );
	std::ranges::sort( changed );
	changed.erase( std::unique( changed.begin(), changed.end() ), changed.end() );
	if ( changed != m_Frame.m_EntityOverrides )
		m_nStateFor = ~0ull;
	m_Frame.m_EntityOverrides = std::move( changed );
	m_PendingProjections.clear();
	for ( const auto &[ nObject, mesh ] : pending )
		m_PendingProjections.insert( nObject );
	m_pEntityAllParts = pParts;
	m_Frame.m_pEntityParts = std::move( pOverrides );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetMaterials( std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> pMaterials, std::shared_ptr<const void> pTextures, std::uint32_t nEntityMaterial )
{
	if ( m_Document.GetScene() != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( nEntityMaterial != m_nEntityMaterial )
	{
		m_nEntityMaterial = nEntityMaterial;
		m_pEntityBaseParts.reset();
		m_pEntityAllParts.reset();
		m_Frame.m_pEntityBaseMesh.reset();
		BuildEntityBoxes();
	}
	if ( pMaterials == m_pReceivedMaterials && pTextures == m_Frame.m_pTextures )
		return;
	const auto changedIn = [ & ]( const vt::map::CMapMesh &mesh ) {
		for ( const auto &batch : mesh.m_Batches )
		{
			const auto n = batch.m_nMaterial;
			if ( !m_pReceivedMaterials || !pMaterials || n >= m_pReceivedMaterials->size() || n >= pMaterials->size() ||
				!SameButMotion( ( *m_pReceivedMaterials )[ n ], ( *pMaterials )[ n ] ) )
				return true;
		}
		return false;
	};
	// The props' materials, from the whole or (without it) the parts.
	bool bPropsChanged = m_Frame.m_pPropMesh && changedIn( *m_Frame.m_pPropMesh );
	if ( !m_Frame.m_pPropMesh && m_Frame.m_pPropParts )
	{
		for ( const auto &[ nObject, pPart ] : *m_Frame.m_pPropParts )
		{
			if ( pPart && changedIn( *pPart ) )
			{
				bPropsChanged = true;
				break;
			}
		}
	}
	if ( bPropsChanged )
		++m_nPropMaterialsRevision;
	m_pReceivedMaterials = pMaterials;
	// The map's materials, then the one entity boxes are drawn with, then the props'.
	auto pAll = std::make_shared<std::vector<vt::map::RasterMaterial_t>>( pMaterials ? *pMaterials : std::vector<vt::map::RasterMaterial_t>{} );
	const std::uint32_t nEntity = GetEntityMaterial();
	if ( pAll->size() <= nEntity )
	{
		pAll->resize( nEntity + 1 );
	}
	vt::map::RasterMaterial_t entity;
	entity.m_bObjectColor = true;
	( *pAll )[ nEntity ] = entity;
	// Brush faces' materials come before the entity boxes': they take the 3D grid, props don't.
	for ( std::uint32_t n = 0; n < nEntity; n++ )
		( *pAll )[ n ].m_Shade.m_bGrid = true;
	m_Frame.m_pMaterials = std::move( pAll );
	m_Frame.m_pTextures = std::move( pTextures );
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::Box_t CMapRenderData::GetPropBounds( std::uint32_t nObject ) const
{
	const auto it = std::ranges::lower_bound( m_PropObjects, nObject );
	if ( it == m_PropObjects.end() || *it != nObject )
		return {};
	return m_PropBounds[ static_cast<std::size_t>( it - m_PropObjects.begin() ) ];
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetProps( std::shared_ptr<const vt::map::CMapMesh> pProps, std::vector<std::uint32_t> objects, std::shared_ptr<const vt::map::MeshParts_t> pParts )
{
	if ( m_Document.GetScene() != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( pProps == m_Frame.m_pPropMesh && pParts == m_Frame.m_pPropParts )
	{
		return;
	}
	m_Frame.m_pPropParts = std::move( pParts );
	++m_nPropsRevision;
	m_Frame.m_pPropMesh = std::move( pProps );
	m_PropObjects = std::move( objects );
	std::ranges::sort( m_PropObjects );
	m_PropBounds.assign( m_PropObjects.size(), {} );
	const auto addBounds = [ this ]( const vt::map::CMapMesh &mesh ) {
		for ( const vt::map::MeshVertex_t &vertex : mesh.m_Vertices )
		{
			const auto it = std::ranges::lower_bound( m_PropObjects, vertex.m_nObject );
			if ( it != m_PropObjects.end() && *it == vertex.m_nObject )
			{
				m_PropBounds[ static_cast<std::size_t>( it - m_PropObjects.begin() ) ].Add( vt::map::ToPoint( vertex.m_vecPosition ) );
			}
		}
	};
	// Without the whole (a view that has no use for it), the parts have the same vertices.
	if ( m_Frame.m_pPropMesh )
	{
		addBounds( *m_Frame.m_pPropMesh );
	}
	else if ( m_Frame.m_pPropParts )
	{
		for ( const auto &[ nObject, pPart ] : *m_Frame.m_pPropParts )
		{
			if ( pPart )
				addBounds( *pPart );
		}
	}
	BuildEntityBoxes();
	m_nStateFor = ~0ull; // which selected entities are models changed
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetOverlays( std::shared_ptr<const vt::map::CMapMesh> pOverlays, std::shared_ptr<const vt::map::MeshParts_t> pParts )
{
	if ( m_Document.GetScene() != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( pOverlays != m_Frame.m_pOverlayMesh )
	{
		m_Frame.m_pOverlayParts = std::move( pParts );
		m_Frame.m_pOverlayMesh = std::move( pOverlays );
		BuildEntityBoxes();
		m_nGeneration++;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetSprites( std::shared_ptr<const std::vector<vt::map::SpritePlacement_t>> pSprites )
{
	if ( m_Document.GetScene() != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( pSprites == m_pReceivedSprites )
	{
		return;
	}
	m_pReceivedSprites = std::move( pSprites );
	ApplySprites();
}

//-----------------------------------------------------------------------------
// Purpose: The sprites drawn, unless Preferences > Maps turns them off (their entities then show
//          their boxes). Their tints go in as their entities' flat colours.
//-----------------------------------------------------------------------------
void CMapRenderData::ApplySprites()
{
	m_bSpritesShown = CPreferences::Instance().GetMapPreferences().m_bSprites;
	m_pSprites = m_bSpritesShown ? m_pReceivedSprites : nullptr;
	m_SpriteObjects.clear();
	for ( const vt::map::SpritePlacement_t &sprite : m_pSprites ? *m_pSprites : std::vector<vt::map::SpritePlacement_t>{} )
	{
		m_SpriteObjects.push_back( sprite.m_nObject );
	}
	std::ranges::sort( m_SpriteObjects );
	UpdateFlatColors();
	m_Frame.m_pSpriteMesh.reset();
	BuildEntityBoxes();
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetSky( std::shared_ptr<const vt::sky::CCube> pSky, std::shared_ptr<const vt::sky::SkyTransforms_t> pTransforms )
{
	if ( pSky != m_Frame.m_pSky || pTransforms != m_Frame.m_pSkyTransforms )
	{
		m_Frame.m_pSky = std::move( pSky );
		m_Frame.m_pSkyTransforms = std::move( pTransforms );
		m_nGeneration++;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetEnvMap( std::shared_ptr<const vt::sky::CCube> pEnvMap )
{
	if ( pEnvMap != m_Frame.m_pEnvMap )
	{
		m_Frame.m_pEnvMap = std::move( pEnvMap );
		m_nGeneration++;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
MapFrame_t CMapRenderData::GetShared()
{
	if ( m_Document.GetScene() != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( m_Document.GetScene() )
		UpdateTints();
	return m_Frame;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetFxTime( double flTime )
{
	m_flFxTime = flTime;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapRenderData::HasRenderFx()
{
	if ( m_Document.GetScene() )
		UpdateTints();
	return !m_FxEntities.empty() || m_bRainbowText;
}

//-----------------------------------------------------------------------------
// Purpose: Worked out again for a new snapshot of the map; between, only the entities whose
//          renderfx moves, as time goes on. An entity's solids take its look.
//-----------------------------------------------------------------------------
void CMapRenderData::UpdateTints()
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	// Editing, nothing goes wholly unseen: an entity the game doesn't draw (rendermode 10, or
	// faded to nothing) is drawn faintly, so it can be found and picked.
	const std::uint8_t nFloor = m_bGameLook ? 0 : mapstyle::INVISIBLE_ENTITY_ALPHA;
	const auto give = [ nFloor ]( const vt::map::CScene &scene, std::vector<std::array<std::uint8_t, 4>> &tints, std::size_t nEntity, std::array<std::uint8_t, 4> tint ) {
		tint[ 3 ] = std::max( tint[ 3 ], nFloor );
		tints[ scene.EntityObject( nEntity ) ] = tint;
		for ( const std::uint32_t nSolid : scene.m_Map.m_Entities[ nEntity ].m_Solids )
			tints[ scene.SolidObject( nSolid ) ] = tint;
	};
	if ( pScene != m_pTintsFor || pScene->m_nRevision != m_nTintsRevision )
	{
		m_pTintsFor = pScene;
		m_nTintsRevision = pScene->m_nRevision;
		m_FxEntities.clear();
		m_bRainbowText = false;
		auto pTints = std::make_shared<std::vector<std::array<std::uint8_t, 4>>>( pScene->GetObjectCount(), std::array<std::uint8_t, 4>{ 255, 255, 255, 255 } );
		bool bAny = false;
		for ( std::size_t e = 0; e < pScene->m_Map.m_Entities.size(); e++ )
		{
			const vt::map::Entity_t &entity = pScene->m_Map.m_Entities[ e ];
			if ( entity.m_bDeleted )
				continue;
			// A world text's rainbow (MapView3D's PaintWorldTexts) moves on as time passes.
			if ( entity.HasKey( "rainbow" ) && vt::ParseNumber<double>( entity.GetValue( "rainbow" ) ).value_or( 0.0 ) != 0.0 )
				m_bRainbowText = true;
			if ( !entity.HasKey( "rendercolor" ) && !entity.HasKey( "rendermode" ) )
				continue;
			const vt::map::RenderLook_t look = vt::map::RenderLookOf( entity, 0.0, static_cast<std::uint32_t>( entity.m_nId ) );
			if ( look.m_bAnimated )
				m_FxEntities.push_back( e );
			if ( look.m_Tint != std::array<std::uint8_t, 4>{ 255, 255, 255, 255 } || look.m_bAnimated )
			{
				give( *pScene, *pTints, e, look.m_Tint );
				bAny = true;
			}
		}
		m_pBaseTints = bAny ? std::move( pTints ) : nullptr;
		m_Frame.m_pTints = m_pBaseTints;
		m_flTintsAt = -1.0;
		m_nGeneration++;
	}
	if ( m_FxEntities.empty() || !m_pBaseTints || m_flTintsAt == m_flFxTime )
		return;
	m_flTintsAt = m_flFxTime;
	auto pTints = std::make_shared<std::vector<std::array<std::uint8_t, 4>>>( *m_pBaseTints );
	for ( const std::size_t e : m_FxEntities )
	{
		const vt::map::Entity_t &entity = pScene->m_Map.m_Entities[ e ];
		give( *pScene, *pTints, e, vt::map::RenderLookOf( entity, m_flFxTime, static_cast<std::uint32_t>( entity.m_nId ) ).m_Tint );
	}
	m_Frame.m_pTints = std::move( pTints );
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> CMapRenderData::GetLineColors( const MapViewSettings_t &settings )
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( pScene != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( !pScene )
	{
		return nullptr;
	}
	const std::pair<bool, std::uint64_t> key{ settings.m_bUseGroupColors, CPreferences::Instance().GetMapRevision() };
	if ( !m_Frame.m_pLineColors || key != m_LineColorsFor )
	{
		m_LineColorsFor = key;
		m_Frame.m_pLineColors = std::make_shared<const std::vector<std::array<std::uint8_t, 3>>>( MapLineColors( *pScene, settings ) );
		m_nGeneration++;
	}
	return m_Frame.m_pLineColors;
}

//-----------------------------------------------------------------------------
// Purpose: What the game wouldn't draw from the eye, as the Visibility panel chooses: what
//          occluders hide (map/Cull.h); closed areaportals drawn opaque black in place of
//          their tool faces, and, with a compile of the map (bsp/Vis.h), what lies in the
//          areas they cut off; what is in clusters the eye's can't see; hint and skip
//          brushes, which draw nothing. Worked out again when the eye, the choices or what is
//          shown changes; the compile's part only when the eye's leaf or the closed portals do.
//-----------------------------------------------------------------------------
void CMapRenderData::ApplyPortalCull( MapFrame_t &frame, vt::map::Point_t eye, const MapViewSettings_t &settings )
{
	const vt::map::CScene &scene = *frame.m_pScene;
	PortalCull_t &cull = m_PortalCull;
	const int nChoices = ( settings.m_bCullAreaportals ? 1 : 0 ) | ( settings.m_bCullOccluders ? 2 : 0 ) | ( settings.m_bCullVis ? 4 : 0 ) | ( settings.m_bShowHintSkip ? 8 : 0 );
	if ( !cull.m_bValid || cull.m_Eye != eye || cull.m_pFlagsFrom != frame.m_pFlags || cull.m_nScene != scene.m_nRevision || cull.m_pMaterialsFrom != frame.m_pMaterials || cull.m_nChoices != nChoices || cull.m_pVisFrom != m_pCompiledVis )
	{
		const bool bSameBase = cull.m_bValid && cull.m_pFlagsFrom == frame.m_pFlags && cull.m_nScene == scene.m_nRevision && cull.m_nChoices == nChoices && cull.m_pVisFrom == m_pCompiledVis;
		const std::vector<std::uint8_t> &before = *frame.m_pFlags;
		const auto shown = [ &before ]( std::uint32_t n ) { return n < before.size() && ( before[ n ] & vt::map::RASTER_OBJECT_SHOWN ) != 0; };
		const auto bounds = [ this ]( std::uint32_t n ) { return m_Document.GetObjectBounds( n ); };
		const vt::map::PortalCull_t found = vt::map::CullFromPoint( scene, eye, bounds, shown );
		auto pFlags = std::make_shared<std::vector<std::uint8_t>>( before );
		const auto hide = [ &flags = *pFlags ]( std::uint32_t n ) {
			if ( n >= flags.size() || !( flags[ n ] & vt::map::RASTER_OBJECT_SHOWN ) )
				return 0;
			flags[ n ] &= static_cast<std::uint8_t>( ~vt::map::RASTER_OBJECT_SHOWN );
			return 1;
		};
		MapCullCounts_t counts;
		counts.m_bOn = true;
		counts.m_nShown = static_cast<int>( std::ranges::count_if( before, []( std::uint8_t n ) { return ( n & vt::map::RASTER_OBJECT_SHOWN ) != 0; } ) );
		if ( settings.m_bCullOccluders )
			for ( const std::uint32_t n : found.m_Occluded )
				counts.m_nOccluded += hide( n );
		const std::vector<std::uint32_t> closed = settings.m_bCullAreaportals ? found.m_ClosedPortals : std::vector<std::uint32_t>{};
		counts.m_nPortals = static_cast<int>( closed.size() );
		for ( const std::uint32_t e : closed )
			for ( const std::uint32_t nSolid : scene.m_Map.m_Entities[ e ].m_Solids )
				if ( nSolid < scene.m_SolidObjects.size() )
					hide( scene.SolidObject( nSolid ) );
		if ( !settings.m_bShowHintSkip )
			for ( const std::uint32_t n : GetHintObjects( scene ) )
				counts.m_nHints += hide( n );
		const vt::bsp::CCompiledVis *pVis = m_pCompiledVis.get();
		const bool bVisAreas = pVis && settings.m_bCullAreaportals && pVis->GetAreaCount() > 2;
		const bool bVisClusters = pVis && settings.m_bCullVis && pVis->IsVised();
		if ( bVisAreas || bVisClusters )
		{
			const int nLeaf = pVis->LeafAt( eye );
			if ( !bSameBase || nLeaf != cull.m_nVisLeaf || closed != cull.m_VisClosed )
			{
				// The 3D skybox is drawn from its own camera, whatever the eye's leaf.
				const auto drawable = [ &before ]( std::uint32_t n ) { return n < before.size() && ( before[ n ] & vt::map::RASTER_OBJECT_SHOWN ) && !( before[ n ] & vt::map::RASTER_OBJECT_SKYBOX ); };
				cull.m_ByClusters = bVisClusters ? vt::map::CullByVis( *pVis, scene, eye, {}, true, false, bounds, drawable ) : vt::map::VisCull_t{};
				cull.m_ByAreas = bVisAreas ? vt::map::CullByVis( *pVis, scene, eye, closed, false, true, bounds, drawable ) : vt::map::VisCull_t{};
				cull.m_nVisLeaf = nLeaf;
				cull.m_VisClosed = closed;
			}
			for ( const std::uint32_t n : cull.m_ByAreas.m_Unseen )
				counts.m_nByAreas += hide( n );
			for ( const std::uint32_t n : cull.m_ByClusters.m_Unseen )
				counts.m_nByClusters += hide( n );
			const vt::map::VisCull_t &any = bVisClusters ? cull.m_ByClusters : cull.m_ByAreas;
			counts.m_nCluster = any.m_nCluster;
			counts.m_nClusters = pVis->GetClusterCount();
			counts.m_nSeenClusters = bVisClusters ? cull.m_ByClusters.m_nSeenClusters : pVis->GetClusterCount();
			counts.m_nArea = any.m_nArea;
			counts.m_nAreas = std::max( 0, pVis->GetAreaCount() - 1 ); // area 0 is no area
			counts.m_nReachedAreas = bVisAreas ? std::max( 0, cull.m_ByAreas.m_nReachedAreas - ( cull.m_ByAreas.m_nArea > 0 ? 0 : 1 ) ) : counts.m_nAreas;
		}
		else
		{
			cull.m_nVisLeaf = -2;
		}
		counts.m_nDrawn = static_cast<int>( std::ranges::count_if( *pFlags, []( std::uint8_t n ) { return ( n & vt::map::RASTER_OBJECT_SHOWN ) != 0; } ) );
		m_CullCounts = counts;
		// The same flags as the frame before keep the renderer from uploading them again.
		if ( !cull.m_pFlags || *cull.m_pFlags != *pFlags )
			cull.m_pFlags = std::move( pFlags );
		if ( cull.m_pMaterialsFrom != frame.m_pMaterials || !cull.m_pMaterials )
		{
			auto pMaterials = std::make_shared<std::vector<vt::map::RasterMaterial_t>>( frame.m_pMaterials ? *frame.m_pMaterials : std::vector<vt::map::RasterMaterial_t>{} );
			vt::map::RasterMaterial_t material;
			material.m_Shade.m_bUnlit = true;
			material.m_Shade.m_bVertexColor = true;
			material.m_bNoCull = true;
			pMaterials->push_back( material );
			cull.m_pMaterials = std::move( pMaterials );
			cull.m_pVoidMesh.reset();
		}
		if ( !bSameBase || closed != cull.m_ClosedPortals || !cull.m_pVoidMesh )
		{
			auto pMesh = std::make_shared<vt::map::CMapMesh>();
			const auto nMaterial = static_cast<std::uint32_t>( cull.m_pMaterials->size() - 1 );
			for ( const std::uint32_t e : closed )
			{
				const std::uint32_t nObject = scene.EntityObject( e );
				for ( const std::uint32_t nSolid : scene.m_Map.m_Entities[ e ].m_Solids )
				{
					if ( nSolid >= scene.m_Solids.size() || scene.m_Map.m_Solids[ nSolid ].m_bDeleted )
						continue;
					for ( const vt::map::FaceGeometry_t &face : scene.m_Solids[ nSolid ].m_Faces )
					{
						if ( face.m_Points.size() < 3 )
							continue;
						const auto nBase = static_cast<std::uint32_t>( pMesh->m_Vertices.size() );
						for ( const vt::map::Point_t &point : face.m_Points )
						{
							vt::map::MeshVertex_t vertex;
							vertex.m_vecPosition = vt::map::ToVec3( point );
							vertex.m_vecNormal = {}; // the colour: black
							vertex.m_flAlpha = 1.0f;
							vertex.m_nObject = nObject;
							pMesh->m_Vertices.push_back( vertex );
						}
						if ( pMesh->m_Batches.empty() )
							pMesh->m_Batches.push_back( { nMaterial, ~0u, 0, 0 } );
						for ( std::uint32_t k = 1; k + 1 < face.m_Points.size(); k++ )
							pMesh->m_Indices.insert( pMesh->m_Indices.end(), { nBase, nBase + k, nBase + k + 1 } );
						pMesh->m_Batches.back().m_nIndexCount = static_cast<std::uint32_t>( pMesh->m_Indices.size() );
					}
				}
			}
			cull.m_pVoidMesh = pMesh->m_Indices.empty() ? nullptr : std::shared_ptr<const vt::map::CMapMesh>( std::move( pMesh ) );
		}
		cull.m_ClosedPortals = closed;
		cull.m_Eye = eye;
		cull.m_pFlagsFrom = frame.m_pFlags;
		cull.m_pMaterialsFrom = frame.m_pMaterials;
		cull.m_nScene = scene.m_nRevision;
		cull.m_nChoices = nChoices;
		cull.m_pVisFrom = m_pCompiledVis;
		cull.m_bValid = true;
	}
	frame.m_pFlags = cull.m_pFlags;
	frame.m_pMaterials = cull.m_pMaterials;
	frame.m_pVoidMesh = cull.m_pVoidMesh;
}

//-----------------------------------------------------------------------------
// Purpose: The solids with a hint or skip side: vvis cuts the map up along them, and the
//          game draws neither.
//-----------------------------------------------------------------------------
const std::vector<std::uint32_t> &CMapRenderData::GetHintObjects( const vt::map::CScene &scene )
{
	if ( m_HintsFor != std::pair{ &scene, scene.m_nRevision } )
	{
		m_HintsFor = { &scene, scene.m_nRevision };
		m_HintObjects.clear();
		for ( std::size_t nSolid = 0; nSolid < scene.m_Map.m_Solids.size() && nSolid < scene.m_SolidObjects.size(); nSolid++ )
		{
			const vt::map::Solid_t &solid = scene.m_Map.m_Solids[ nSolid ];
			const bool bHint = !solid.m_bDeleted && std::ranges::any_of( solid.m_Sides, []( const vt::map::Side_t &side ) {
				return vt::kv1::EqualsIgnoreCase( side.m_szMaterial, "TOOLS/TOOLSHINT" ) || vt::kv1::EqualsIgnoreCase( side.m_szMaterial, "TOOLS/TOOLSSKIP" );
			} );
			if ( bHint )
				m_HintObjects.push_back( scene.SolidObject( nSolid ) );
		}
		std::ranges::sort( m_HintObjects );
	}
	return m_HintObjects;
}

//-----------------------------------------------------------------------------
// Purpose: The wireframe preview's colours, as mat_wireframe draws each kind of thing:
//          world brushes pink, models (props and brush entities) cyan, displacements and
//          sprites green, overlays and decals yellow; hint and skip brushes, which it never
//          draws, orange, and what only the editor shows grey.
//-----------------------------------------------------------------------------
std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> CMapRenderData::GetKindColors( const vt::map::CScene &scene )
{
	if ( m_pKindColors && m_KindColorsFor == std::pair{ &scene, scene.m_nRevision } )
		return m_pKindColors;
	m_KindColorsFor = { &scene, scene.m_nRevision };
	auto pColors = std::make_shared<std::vector<std::array<std::uint8_t, 3>>>( scene.GetObjectCount(), mapstyle::WIREFRAME_EDITOR_ONLY );
	const std::vector<std::uint32_t> &hints = GetHintObjects( scene );
	for ( std::uint32_t n = 0; n < scene.GetObjectCount(); n++ )
	{
		const int nEntity = scene.GetObjectEntity( n );
		const vt::map::Entity_t *pEntity = nEntity >= 0 && static_cast<std::size_t>( nEntity ) < scene.m_Map.m_Entities.size() ? &scene.m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ] : nullptr;
		const std::string_view szClass = pEntity ? pEntity->GetClassname() : std::string_view{ "worldspawn" };
		std::array<std::uint8_t, 3> &color = ( *pColors )[ n ];
		if ( scene.IsSolidObject( n ) )
		{
			const vt::map::Solid_t &solid = scene.m_Map.m_Solids[ scene.GetIndex( n ) ];
			const bool bDisplaced = std::ranges::any_of( solid.m_Sides, []( const vt::map::Side_t &side ) { return static_cast<bool>( side.m_pDisp ); } );
			if ( std::ranges::binary_search( hints, n ) )
				color = mapstyle::WIREFRAME_HINT;
			else if ( bDisplaced )
				color = mapstyle::WIREFRAME_DISPLACEMENT;
			else if ( vt::kv1::EqualsIgnoreCase( szClass, "worldspawn" ) || vt::kv1::EqualsIgnoreCase( szClass, "func_detail" ) )
				color = mapstyle::WIREFRAME_WORLD;
			else
				color = mapstyle::WIREFRAME_MODEL;
			continue;
		}
		if ( !pEntity )
			continue;
		if ( vt::kv1::EqualsIgnoreCase( szClass, "info_overlay" ) || vt::kv1::EqualsIgnoreCase( szClass, "infodecal" ) )
			color = mapstyle::WIREFRAME_DECAL;
		else if ( vt::kv1::EqualsIgnoreCase( szClass, "env_sprite" ) || vt::kv1::EqualsIgnoreCase( szClass, "env_glow" ) )
			color = mapstyle::WIREFRAME_SPRITE;
		else if ( const std::string_view szModel = pEntity->GetValue( "model" ); !szModel.empty() && !szModel.starts_with( '*' ) )
			color = mapstyle::WIREFRAME_MODEL;
	}
	m_pKindColors = std::move( pColors );
	return m_pKindColors;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
MapFrame_t CMapRenderData::Snapshot( const vt::map::CViewCamera &camera, const vt::map::RasterOptions_t &options, const MapViewSettings_t &settings )
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( pScene != m_pBuiltFor )
	{
		Rebuild();
	}
	if ( pScene && ( m_nStateFor != m_Document.GetStateGeneration() || m_nStateRevision != CPreferences::Instance().GetMapRevision() ) )
	{
		m_nStateFor = m_Document.GetStateGeneration();
		m_nStateRevision = CPreferences::Instance().GetMapRevision();
		auto pFlags = std::make_shared<std::vector<std::uint8_t>>( pScene->GetObjectCount(), 0 );
		for ( const vt::map::PlacedInstance_t &placed : pScene->m_Instances )
		{
			( *pFlags )[ placed.m_nObject ] = vt::map::RASTER_OBJECT_INSTANCE;
		}
		if ( pScene->m_Skybox3D )
		{
			for ( const std::uint32_t n : pScene->m_Skybox3D->m_Objects )
			{
				( *pFlags )[ n ] |= vt::map::RASTER_OBJECT_SKYBOX;
			}
		}
		for ( const std::uint32_t nSolid : pScene->m_EditedSolids )
		{
			( *pFlags )[ pScene->SolidObject( nSolid ) ] |= vt::map::RASTER_OBJECT_EDITED;
		}
		for ( const auto &[ nSolid, pMesh ] : pScene->m_SolidMeshes )
		{
			( *pFlags )[ pScene->SolidObject( nSolid ) ] |= vt::map::RASTER_OBJECT_OVERRIDDEN;
		}
		for ( std::uint32_t n = 0; n < pScene->GetObjectCount(); n++ )
		{
			std::uint8_t nFlags = ( *pFlags )[ n ] | ( m_Document.IsShown( n ) ? vt::map::RASTER_OBJECT_SHOWN : 0 );
			nFlags |= m_Document.IsSelected( n ) ? vt::map::RASTER_OBJECT_SELECTED : 0;
			nFlags |= pScene->IsSolidObject( n ) && !pScene->m_Solids[ pScene->GetIndex( n ) ].IsValid() ? vt::map::RASTER_OBJECT_INVALID : 0;
			( *pFlags )[ n ] = nFlags;
		}
		for ( const auto nObject : m_Frame.m_EntityOverrides )
			( *pFlags )[ nObject ] |= vt::map::RASTER_OBJECT_EDITED;
		if ( m_Document.GetEntityPreviewBase() )
			for ( const auto nObject : m_Document.GetPreviewObjects() )
				( *pFlags )[ nObject ] |= vt::map::RASTER_OBJECT_EDITED;
		// Selected models that show their box: flagged, and their boxes' edges in a mesh of their own.
		auto pBoxes = std::make_shared<vt::map::CMapMesh>();
		for ( const std::uint32_t n : m_Document.GetSelection() )
		{
			const auto it = std::ranges::lower_bound( m_PropObjects, n );
			if ( it != m_PropObjects.end() && *it == n && !MapSelectedModelEdges( *pScene, n ) )
			{
				( *pFlags )[ n ] |= vt::map::RASTER_OBJECT_BOXED;
				const vt::map::Box_t &model = m_PropBounds[ static_cast<std::size_t>( it - m_PropObjects.begin() ) ];
				AddBox( *pBoxes, model.IsEmpty() ? m_Document.GetObjectBounds( n ) : model, n );
			}
		}
		pBoxes->m_Indices.clear();
		m_Frame.m_pModelBoxMesh = pBoxes->m_Lines.empty() ? nullptr : std::move( pBoxes );
		m_Frame.m_pFlags = pFlags;
		m_nGeneration++;
	}
	if ( pScene )
		UpdateTints();
	if ( pScene )
	{
		static_cast<void>( GetLineColors( settings ) );
		if ( CPreferences::Instance().GetMapPreferences().m_bSprites != m_bSpritesShown )
		{
			ApplySprites();
		}
		if ( m_nFlatFor != CPreferences::Instance().GetMapRevision() )
		{
			UpdateFlatColors();
		}
	}
	// One mesh for every sprite, made again whenever the camera turns (they all turn with it). A
	// mesh each would keep the others' buffers when one moves, but a mouselook would make
	// hundreds of buffers a frame; while entities are dragged the mesh counts as read, so the
	// dragged ones' old places are left out.
	if ( m_pSprites && !m_pSprites->empty() )
	{
		const auto right = camera.GetRight(), up = camera.GetUp();
		if ( !m_Frame.m_pSpriteMesh || right != m_SpritesRight || up != m_SpritesUp )
		{
			m_SpritesRight = right;
			m_SpritesUp = up;
			m_Frame.m_pSpriteMesh = std::make_shared<const vt::map::CMapMesh>( vt::map::BuildSpriteMesh( *m_pSprites, right, up, true ) );
		}
	}
	if ( m_Frame.m_bEntityPreview && ( camera.GetRight() != m_PreviewRight || camera.GetUp() != m_PreviewUp ) )
		UpdateEntityPreview( camera.GetRight(), camera.GetUp() );
	// The particles face this camera; their materials follow everything else's.
	std::shared_ptr<const vt::map::CMapMesh> pParticles;
	const bool bTextured = options.m_Shade.m_nMode != vt::map::RasterMode_t::RASTER_MODE_WIREFRAME && options.m_Shade.m_nMode != vt::map::RasterMode_t::RASTER_MODE_FLAT;
	if ( m_pParticles && ( settings.m_bParticles || settings.m_bDetailProps ) && bTextured && pScene )
	{
		const std::uint32_t nFirst = m_Frame.m_pMaterials ? static_cast<std::uint32_t>( m_Frame.m_pMaterials->size() ) : 0;
		const vt::map::CViewFrustum frustum = camera.GetFrustum();
		pParticles = m_pParticles->BuildMesh( camera.m_Eye, camera.GetRight(), camera.GetUp(), nFirst, settings.m_bParticlesSelected ? &m_Document.GetSelection() : nullptr, settings.m_bParticles, settings.m_bDetailProps, &frustum );
		const auto &pOwn = m_pParticles->GetMaterials();
		if ( pParticles && ( m_Frame.m_pMaterials != m_WithParticlesFor.first || pOwn != m_WithParticlesFor.second ) )
		{
			auto pAll = std::make_shared<std::vector<vt::map::RasterMaterial_t>>( m_Frame.m_pMaterials ? *m_Frame.m_pMaterials : std::vector<vt::map::RasterMaterial_t>{} );
			pAll->insert( pAll->end(), pOwn->begin(), pOwn->end() );
			m_pWithParticles = std::move( pAll );
			m_WithParticlesFor = { m_Frame.m_pMaterials, pOwn };
		}
	}
	MapFrame_t frame = m_Frame;
	if ( pParticles )
	{
		frame.m_pParticleMesh = std::move( pParticles );
		frame.m_pMaterials = m_pWithParticles;
	}
	if ( settings.m_bPortalCull && pScene && frame.m_pFlags )
		ApplyPortalCull( frame, camera.m_Eye, settings );
	else
		m_CullCounts.m_bOn = false;
	frame.m_Camera = camera;
	frame.m_Options = options;
	frame.m_Options.m_bToolTextures = settings.m_bToolTextures;
	frame.m_Options.m_bNodraw = settings.m_bNodraw;
	frame.m_Options.m_Shade.m_pSky = frame.m_pSky.get();
	frame.m_Options.m_Shade.m_pSkyTransforms = frame.m_pSkyTransforms.get();
	frame.m_Options.m_Shade.m_pEnvMap = frame.m_pEnvMap.get();
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	frame.m_Options.m_Shade.m_flLightScale = static_cast<float>( preferences.m_flLightBrightness );
	frame.m_Options.m_Shade.m_bLightHdr = preferences.m_bLightHdr;
	frame.m_Options.m_Shade.m_bLightOnly = preferences.m_bLightOnly;
	frame.m_Options.m_Shade.m_flMonitorGamma = static_cast<float>( std::clamp( preferences.m_flLightMonitorGamma, 1.6, 2.6 ) );
	// The visibility preview is mat_wireframe 3: the edges of what is drawn, through each other
	// and through the faces, coloured by kind; over the textured, flat and lighting views too.
	if ( settings.m_bPortalCull && pScene )
	{
		frame.m_pLineColors = GetKindColors( *pScene );
		frame.m_Options.m_bEdgesOverFaces = options.m_Shade.m_nMode != vt::map::RasterMode_t::RASTER_MODE_WIREFRAME;
	}
	const vt::map::RasterMode_t nMode = options.m_Shade.m_nMode;
	if ( nMode == vt::map::RasterMode_t::RASTER_MODE_LIGHTING && pScene && m_pLighting )
	{
		UpdateMeshLights();
		frame.m_pLighting = m_pLighting;
		frame.m_pMeshLights = m_pMeshLights;
		frame.m_Options.m_Shade.m_pLighting = m_pLighting.get();
	}
	const bool bFogged = nMode == vt::map::RasterMode_t::RASTER_MODE_TEXTURED || nMode == vt::map::RasterMode_t::RASTER_MODE_TEXTURED_SHADED || nMode == vt::map::RasterMode_t::RASTER_MODE_LIGHTING;
	if ( bFogged && settings.m_bFog && pScene )
	{
		// The fog as the game draws it, in the textured views (the Fog toggle).
		// (A scene's address can be another's later: its revision tells them apart.)
		if ( pScene != m_pFogFor || pScene->m_nRevision != m_nFogRevision || settings.m_nFogController != m_nFogControllerFor )
		{
			m_pFogFor = pScene;
			m_nFogRevision = pScene->m_nRevision;
			m_nFogControllerFor = settings.m_nFogController;
			const auto fog = vt::map::ReadFog( pScene->m_Map, settings.m_nFogController );
			m_pFog = fog ? std::make_shared<const vt::map::Fog_t>( *fog ) : nullptr;
		}
		frame.m_pFog = m_pFog;
		frame.m_Options.m_Shade.m_pFog = m_pFog.get();
	}
	if ( pScene && ( pScene != m_pTonemapFor || pScene->m_nRevision != m_nTonemapRevision ) )
	{
		m_pTonemapFor = pScene;
		m_nTonemapRevision = pScene->m_nRevision;
		m_Tonemap = vt::map::ReadTonemap( pScene->m_Map );
	}
	if ( pScene )
	{
		frame.m_flExposureMin = m_Tonemap.m_flExposureMin;
		frame.m_flExposureMax = m_Tonemap.m_flExposureMax;
	}
	frame.m_Options.m_Shade.m_vecViewForward = vt::map::ToVec3( camera.GetForward() );
	// Hammer++ draws the 3D skybox by default; Alt+V turns it off.
	frame.m_Options.m_SkyboxCamera.reset();
	if ( settings.m_bSkybox3D && pScene && pScene->m_Skybox3D )
	{
		frame.m_Options.m_SkyboxCamera = vt::map::SkyboxCamera( camera, *pScene->m_Skybox3D );
		frame.m_Options.m_SkyboxRoom = pScene->m_Skybox3D->m_Room;
	}
	// The 2D sky behind everything, where nothing is drawn (the Sky toggle).
	frame.m_Options.m_bSkyBackground = settings.m_bSky2D;
	frame.m_Options.m_Shade.m_bSkyFaces = settings.m_bSkyFaces;
	frame.m_nGeneration = m_nGeneration;
	return frame;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRenderData::SetLighting( std::shared_ptr<const vt::map::CLighting> pLighting )
{
	if ( pLighting == m_pLighting )
	{
		return;
	}
	m_pLighting = std::move( pLighting );
	m_pMeshLights.reset();
	m_MeshLightsKeep.clear();
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose: The scene's faces' meshes: as read, the instances', the edits' and painted solids'.
//-----------------------------------------------------------------------------
void CMapRenderData::UpdateMeshLights()
{
	const std::shared_ptr<const vt::map::CScene> pScene = m_Document.GetSharedScene();
	std::vector<std::shared_ptr<const vt::map::CMapMesh>> lit{ pScene->m_pMesh, pScene->m_pInstanceMesh, pScene->m_pEditMesh };
	for ( const auto &[ nSolid, pMesh ] : pScene->m_SolidMeshes )
	{
		lit.push_back( pMesh );
	}
	// The props and overlays, whole and in parts (whichever the frame draws), then the sprites.
	auto add = [ &lit ]( const std::shared_ptr<const vt::map::CMapMesh> &pMesh, const std::shared_ptr<const vt::map::MeshParts_t> &pParts ) {
		lit.push_back( pMesh );
		if ( pParts )
		{
			for ( const auto &[ nObject, pPart ] : *pParts )
			{
				lit.push_back( pPart );
			}
		}
	};
	add( m_Frame.m_pPropMesh, m_Frame.m_pPropParts );
	add( m_Frame.m_pOverlayMesh, m_Frame.m_pOverlayParts );
	const std::size_t nSprites = lit.size();
	lit.push_back( m_Frame.m_pSpriteMesh );
	if ( m_pMeshLights && lit == m_MeshLightsKeep )
	{
		return;
	}
	auto pLights = std::make_shared<MapMeshLights_t>();
	for ( std::size_t i = 0; i < lit.size(); i++ )
	{
		const std::shared_ptr<const vt::map::CMapMesh> &pMesh = lit[ i ];
		if ( !pMesh )
		{
			continue;
		}
		if ( m_pMeshLights )
		{
			if ( const auto it = m_pMeshLights->find( pMesh.get() ); it != m_pMeshLights->end() && std::ranges::find( m_MeshLightsKeep, pMesh ) != m_MeshLightsKeep.end() )
			{
				( *pLights )[ pMesh.get() ] = it->second;
				continue;
			}
		}
		( *pLights )[ pMesh.get() ] = std::make_shared<const std::vector<vt::map::LightVertex_t>>( i >= nSprites ? SpriteLights( *pMesh ) : m_pLighting->MeshVertices( *pScene, *pMesh ) );
	}
	m_pMeshLights = std::move( pLights );
	m_MeshLightsKeep = std::move( lit );
	m_nGeneration++;
}

//-----------------------------------------------------------------------------
// Purpose: Sprites face the camera, so their meshes change as it turns: each takes its entity's
//          light from the bake. Those added (glows) stay as they are, as the game draws them.
//-----------------------------------------------------------------------------
std::vector<vt::map::LightVertex_t> CMapRenderData::SpriteLights( const vt::map::CMapMesh &mesh ) const
{
	std::vector<vt::map::LightVertex_t> out( mesh.m_Vertices.size(), vt::map::LightVertex_t{ 0.0f, 0.0f, 0.0f, vt::map::LIGHT_KIND_FULLBRIGHT } );
	for ( const vt::map::MeshBatch_t &batch : mesh.m_Batches )
	{
		const bool bAdded = m_Frame.m_pMaterials && batch.m_nMaterial < m_Frame.m_pMaterials->size() && ( *m_Frame.m_pMaterials )[ batch.m_nMaterial ].m_Shade.m_bAdditive;
		if ( bAdded )
		{
			continue;
		}
		for ( std::uint32_t n = batch.m_nFirstIndex; n < batch.m_nFirstIndex + batch.m_nIndexCount; n++ )
		{
			const std::uint32_t nVertex = mesh.m_Indices[ n ];
			if ( const auto it = m_pLighting->m_Points.find( mesh.m_Vertices[ nVertex ].m_nObject ); it != m_pLighting->m_Points.end() )
			{
				out[ nVertex ] = { it->second[ 0 ], it->second[ 1 ], it->second[ 2 ], vt::map::LIGHT_KIND_VERTEX };
			}
		}
	}
	return out;
}
