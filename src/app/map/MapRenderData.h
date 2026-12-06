//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What the 3D views draw beside the map's own mesh, kept up to date with the
//          document: each object's state and colours, the boxes of point entities, and the
//          materials. A frame takes a snapshot of it all, safe to draw on another thread.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <QColor>

#include "map/Cull.h"
#include "map/Lighting.h"
#include "map/MapView.h"
#include "map/Raster.h"
#include "map/Scene.h"
#include "map/Sprites.h"

namespace vt::bsp
{
class CCompiledVis;
}

class CMapDocument;
class CMapParticles;
class CMapResources;

// Per mesh, where each vertex's light is in the lighting preview's atlas.
using MapMeshLights_t = std::unordered_map<const vt::map::CMapMesh *, std::shared_ptr<const std::vector<vt::map::LightVertex_t>>>;

// One picture's worth of everything; copies are cheap and share the data.
class CMapScreenEffect;

// What the visibility preview left out of the last frame it worked out, for its panel.
struct MapCullCounts_t
{
	bool m_bOn = false;
	int m_nShown = 0;     // objects shown before the preview
	int m_nOccluded = 0;  // hidden by occluders
	int m_nPortals = 0;   // closed areaportals
	int m_nByAreas = 0;   // in areas the closed portals cut off (from a compile)
	int m_nByClusters = 0; // in clusters the eye's can't see (from a compile)
	int m_nHints = 0;     // hint and skip brushes left out
	int m_nDrawn = 0;
	int m_nCluster = -1, m_nClusters = 0, m_nSeenClusters = 0;
	int m_nArea = 0, m_nAreas = 0, m_nReachedAreas = 0;
};

struct MapFrame_t
{
	std::shared_ptr<const vt::map::CScene> m_pScene;
	std::shared_ptr<const vt::map::CMapMesh> m_pEntityBaseMesh;
	std::vector<std::uint32_t> m_EntityOverrides;
	std::shared_ptr<const vt::map::MeshParts_t> m_pEntityParts;
	std::shared_ptr<const vt::map::MeshParts_t> m_pPropParts;
	std::shared_ptr<const vt::map::MeshParts_t> m_pOverlayParts;
	std::shared_ptr<const vt::map::CMapMesh> m_pEntityPreviewMesh;
	bool m_bEntityPreview = false;
	std::vector<std::uint32_t> m_EntityPreviewObjects;
	std::shared_ptr<const vt::map::CMapMesh> m_pPropMesh;
	std::shared_ptr<const vt::map::CMapMesh> m_pOverlayMesh;
	std::shared_ptr<const vt::map::CMapMesh> m_pSpriteMesh; // facing this frame's camera
	std::shared_ptr<const vt::map::CMapMesh> m_pModelBoxMesh; // the boxes selected models show instead of their edges
	std::shared_ptr<const vt::map::CMapMesh> m_pParticleMesh; // the particles, facing this frame's camera
	std::shared_ptr<const vt::map::CMapMesh> m_pVoidMesh;     // closed areaportals drawn opaque (the portal preview)
	std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pMaterials;
	std::shared_ptr<const void> m_pTextures; // keeps the materials' textures alive
	std::shared_ptr<const vt::sky::CCube> m_pSky;
	std::shared_ptr<const vt::sky::SkyTransforms_t> m_pSkyTransforms; // m_pSky's faces as its proxies have moved them; null: as read
	std::shared_ptr<const vt::sky::CCube> m_pEnvMap;        // env_cubemap's stand-in in reflections
	std::shared_ptr<const vt::map::CLighting> m_pLighting;  // lighting preview views only
	std::shared_ptr<const MapMeshLights_t> m_pMeshLights;
	std::shared_ptr<const vt::map::Fog_t> m_pFog;           // the map's, in the lighting preview
	std::shared_ptr<const std::vector<std::uint8_t>> m_pFlags;
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> m_pFlatColors;
	// Each object's rendercolor and opacity (map/RenderFx.h): an entity's, its solids' too;
	// null when nothing in the map has either.
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 4>>> m_pTints;
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> m_pLineColors;
	std::vector<vt::map::RasterLine_t> m_Lines;
	vt::map::CViewCamera m_Camera;
	vt::map::RasterOptions_t m_Options;
	std::uint64_t m_nGeneration = 0; // changes whenever anything but the camera does
	bool m_bModelEdges = true;       // the props' edges in the wireframe view
	float m_flExposure = 0.0f;       // the HDR lighting preview's auto exposure, in the light's scale; 0: none (nothing to measure)
	// The bounds the auto exposure keeps to: the map's env_tonemap_controller's at the start.
	float m_flExposureMin = 0.5f;
	float m_flExposureMax = 2.0f;
	// A screen effect drawn over the picture (M16), as at a time for its proxies; null for none.
	std::shared_ptr<const CMapScreenEffect> m_pScreenEffect;
	float m_flScreenTime = 0.0f;

	[[nodiscard]] vt::map::RasterScene_t MakeScene() const;
};

// The colour each object's lines are drawn in, as Hammer chooses it (2D views and wireframe):
// broken solids' red, a group's or visgroup's colour, the entity's, or white for the world.
[[nodiscard]] std::vector<std::array<std::uint8_t, 3>> MapLineColors( const vt::map::CScene &scene, const MapViewSettings_t &settings );
// The colour a group is given when groups get one each (Preferences > Maps).
[[nodiscard]] QColor MapGroupColor( int nGroupId );
// Whether an object drawn by a model shows the model's edges when selected, or its box
// (Preferences > Maps: props show their edges, other entities their box). Anything else shows
// its edges.
[[nodiscard]] bool MapSelectedModelEdges( const vt::map::CScene &scene, std::uint32_t nObject );

class CMapRenderData
{
public:
	explicit CMapRenderData( const CMapDocument &document );
	void SetResources( const CMapResources *pResources ) { m_pResources = pResources; }
	// As the game shows it (the demo viewer's): what renders nothing (rendermode 10, renderamt
	// 0) stays invisible. Off, as editing wants, it is drawn faintly, to be seen and picked.
	void SetGameLook( bool bGameLook ) { m_bGameLook = bGameLook; }
	// A compile of the map (MapVisibility) the preview culls by; null for none.
	void SetCompiledVis( std::shared_ptr<const vt::bsp::CCompiledVis> pVis )
	{
		m_pCompiledVis = std::move( pVis );
		m_PortalCull.m_bValid = false;
	}
	[[nodiscard]] const std::shared_ptr<const vt::bsp::CCompiledVis> &GetCompiledVis() const { return m_pCompiledVis; }
	[[nodiscard]] const MapCullCounts_t &GetCullCounts() const { return m_CullCounts; }
	[[nodiscard]] std::uint64_t GetPropsRevision() const { return m_nPropsRevision; }
	[[nodiscard]] std::uint64_t GetPropMaterialsRevision() const { return m_nPropMaterialsRevision; }

	// What frames share, as it stands, without a camera or per-view state (the 2D views draw props
	// from it).
	[[nodiscard]] MapFrame_t GetShared();
	// The moment renderfx (and rainbow world texts) are shown at (seconds), and whether any
	// entity has something that moves with it.
	void SetFxTime( double flTime );
	[[nodiscard]] double GetFxTime() const { return m_flFxTime; }
	[[nodiscard]] bool HasRenderFx();
	// Whether a world text's rainbow is among them (it shows in every 3D view, not only textured).
	[[nodiscard]] bool HasRainbowText() const { return m_bRainbowText; }
	// A prop's model's box where it was placed; empty when its model isn't loaded.
	[[nodiscard]] vt::map::Box_t GetPropBounds( std::uint32_t nObject ) const;
	// The frame for a camera, from what the document shows now.
	[[nodiscard]] MapFrame_t Snapshot( const vt::map::CViewCamera &camera, const vt::map::RasterOptions_t &options, const MapViewSettings_t &settings );
	// Each object's line colour (MapLineColors), made again when the settings or preferences
	// change; null without a map.
	[[nodiscard]] std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> GetLineColors( const MapViewSettings_t &settings );
	// The materials changed (textures arrived): later frames use these, one per material of
	// the map; the entity boxes' own is added after them.
	void SetMaterials( std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> pMaterials, std::shared_ptr<const void> pTextures, std::uint32_t nEntityMaterial );
	[[nodiscard]] std::uint32_t GetEntityMaterial() const;
	// Once initial assets arrive, discard obsolete placeholder boxes from the shared buffer.
	void CompactEntityBoxes();
	// The map's sky, drawn on its sky faces.
	void SetSky( std::shared_ptr<const vt::sky::CCube> pSky, std::shared_ptr<const vt::sky::SkyTransforms_t> pTransforms = nullptr );
	// What Refract and Water reflect for env_cubemap (the game's default cube map).
	void SetEnvMap( std::shared_ptr<const vt::sky::CCube> pEnvMap );
	// The lighting preview's last bake, which lighting preview frames draw with.
	void SetLighting( std::shared_ptr<const vt::map::CLighting> pLighting );
	[[nodiscard]] const std::shared_ptr<const vt::map::CLighting> &GetLighting() const { return m_pLighting; }
	// The props placed in the world, and the entities they draw: those show no box.
	void SetProps( std::shared_ptr<const vt::map::CMapMesh> pProps, std::vector<std::uint32_t> objects, std::shared_ptr<const vt::map::MeshParts_t> pParts = {} );
	// The overlays and decals laid on the faces.
	void SetOverlays( std::shared_ptr<const vt::map::CMapMesh> pOverlays, std::shared_ptr<const vt::map::MeshParts_t> pParts = {} );
	// The entities drawn as sprites, tinted by their own colours: those show no box either.
	void SetSprites( std::shared_ptr<const std::vector<vt::map::SpritePlacement_t>> pSprites );
	// Those drawn (null when the sprites are hidden).
	[[nodiscard]] const std::shared_ptr<const std::vector<vt::map::SpritePlacement_t>> &GetSprites() const { return m_pSprites; }
	// The particle systems playing (info_particle_system), drawn in textured 3D frames; null for none.
	void SetParticles( const CMapParticles *pParticles ) { m_pParticles = pParticles; }

private:
	// The scene changed: another map (everything starts over), or the same one edited (what the
	// resources gave stays; what depends on its objects is made again).
	void Rebuild();
	void Refresh();
	void BuildEntityBoxes();
	void UpdateEntityPreview( vt::map::Point_t right, vt::map::Point_t up );
	void UpdateFlatColors();
	void ApplySprites();
	// Each lit mesh of the scene's vertices placed in the lighting's atlas, made for meshes that
	// are new since the last frame and dropped for those gone.
	void UpdateMeshLights();
	[[nodiscard]] std::vector<vt::map::LightVertex_t> SpriteLights( const vt::map::CMapMesh &mesh ) const;

	const CMapDocument &m_Document;
	const CMapResources *m_pResources = nullptr;
	const CMapParticles *m_pParticles = nullptr;
	// The frame's materials with the particles' after them, and what that was made of.
	std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pWithParticles;
	// The lists m_pWithParticles was made from, held: one freed and another made at its address
	// would pass for it, and the particles' materials would be another's.
	std::pair<std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>>, std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>>> m_WithParticlesFor{};
	// The visibility preview (3D views): what it was worked out for and from.
	void ApplyPortalCull( MapFrame_t &frame, vt::map::Point_t eye, const MapViewSettings_t &settings );
	[[nodiscard]] const std::vector<std::uint32_t> &GetHintObjects( const vt::map::CScene &scene );
	[[nodiscard]] std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> GetKindColors( const vt::map::CScene &scene );
	struct PortalCull_t
	{
		vt::map::Point_t m_Eye{};
		int m_nChoices = -1; // the settings it followed, as bits
		std::shared_ptr<const vt::bsp::CCompiledVis> m_pVisFrom;
		// The compile's cull goes by the eye's leaf and the closed portals alone.
		int m_nVisLeaf = -2;
		std::vector<std::uint32_t> m_VisClosed;
		vt::map::VisCull_t m_ByClusters, m_ByAreas;
		std::shared_ptr<const std::vector<std::uint8_t>> m_pFlagsFrom;
		std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pMaterialsFrom;
		std::shared_ptr<const std::vector<std::uint8_t>> m_pFlags;
		std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pMaterials;
		std::vector<std::uint32_t> m_ClosedPortals;
		std::shared_ptr<const vt::map::CMapMesh> m_pVoidMesh; // the closed portals, drawn black
		std::uint64_t m_nScene = 0;
		bool m_bValid = false;
	};
	PortalCull_t m_PortalCull;
	std::shared_ptr<const vt::bsp::CCompiledVis> m_pCompiledVis;
	MapCullCounts_t m_CullCounts;
	std::vector<std::uint32_t> m_HintObjects; // solids with a hint or skip side, sorted
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> m_pKindColors;
	std::pair<const vt::map::CScene *, std::uint64_t> m_HintsFor{}, m_KindColorsFor{};
	std::shared_ptr<const vt::map::MeshParts_t> m_pEntityBaseParts;
	std::shared_ptr<const vt::map::MeshParts_t> m_pEntityAllParts;
	std::unordered_set<std::uint32_t> m_PendingProjections;
	std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pReceivedMaterials;
	std::uint64_t m_nPropsRevision = 0, m_nPropMaterialsRevision = 0;
	vt::map::Point_t m_PreviewRight{ 1, 0, 0 }, m_PreviewUp{ 0, 0, 1 };
	const vt::map::CScene *m_pBuiltFor = nullptr;
	const vt::map::CMapMesh *m_pBuiltMesh = nullptr; // the mesh as read of the map it was built for
	std::uint32_t m_nEntityMaterial = 0;            // where entity boxes' material is in the table
	std::uint64_t m_nStateFor = ~0ull;
	std::uint64_t m_nStateRevision = ~0ull; // the preferences' revision the flags follow
	std::pair<bool, std::uint64_t> m_LineColorsFor{}; // group colours on, and the preferences' revision
	std::uint64_t m_nGeneration = 0;
	std::uint64_t m_nFlatFor = ~0ull; // the preferences' revision the flat colours follow
	MapFrame_t m_Frame;
	void UpdateTints();
	const vt::map::CScene *m_pTintsFor = nullptr;
	std::uint64_t m_nTintsRevision = ~0ull;
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 4>>> m_pBaseTints; // with renderfx at no time in particular
	bool m_bGameLook = false;
	std::vector<std::size_t> m_FxEntities;                                        // whose renderfx moves
	bool m_bRainbowText = false;                                                  // a world text's hues run
	double m_flFxTime = 0.0;
	double m_flTintsAt = -1.0;
	std::vector<std::uint32_t> m_PropObjects; // sorted
	std::vector<vt::map::Box_t> m_PropBounds; // each one's model, where it stands
	std::shared_ptr<const std::vector<vt::map::SpritePlacement_t>> m_pReceivedSprites;
	std::shared_ptr<const std::vector<vt::map::SpritePlacement_t>> m_pSprites; // those drawn
	bool m_bSpritesShown = true;
	std::vector<std::uint32_t> m_SpriteObjects; // sorted
	std::shared_ptr<const vt::map::CLighting> m_pLighting;
	std::shared_ptr<const MapMeshLights_t> m_pMeshLights;
	std::vector<std::shared_ptr<const vt::map::CMapMesh>> m_MeshLightsKeep;
	std::shared_ptr<const vt::map::Fog_t> m_pFog;
	const vt::map::CScene *m_pFogFor = nullptr;
	// The map's tone map, worked out again when its scene changes.
	vt::map::Tonemap_t m_Tonemap;
	const vt::map::CScene *m_pTonemapFor = nullptr;
	std::uint64_t m_nTonemapRevision = 0;
	int m_nFogControllerFor = 0;
	std::uint64_t m_nFogRevision = 0; // the meshes m_pMeshLights names, held so their addresses stay theirs
	vt::map::Point_t m_SpritesRight{};          // the camera the sprite mesh faces
	vt::map::Point_t m_SpritesUp{};
};
