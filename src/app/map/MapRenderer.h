//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's 3D view on the graphics card. The meshes go up once per map, in buffers
//          that never change; each object's colours and flags go in small textures, so selecting
//          and hiding only rewrite those. It draws what vt::map::RenderView draws: see
//          shaders/map.frag, which follows core/map/Shade.cpp.
//
//===========================================================================//
#pragma once

// What the last picture cost, for the statistics overlay (O) and the debug log.
struct MapRenderStats_t
{
	int m_nFrames = 0;            // pictures drawn since the renderer was made
	double m_flIntervalMs = 0.0;  // between this picture and the one before
	double m_flFrameMs = 0.0;     // the main thread's time in Render(): the three below and the rest
	double m_flSnapshotMs = 0.0;  // making the frame from the document (MakeFrame)
	double m_flUploadMs = 0.0;    // meshes, state and materials that changed
	double m_flRecordMs = 0.0;    // recording the draw calls
	double m_flPassMs = 0.0;
	double m_flBindingsMs = 0.0;
	int m_nBindingChanges = 0;
	double m_flGpuMs = -1.0;      // the card's own time, when the QRhi can say (timestamps on)
	int m_nDrawCalls = 0;
	int m_nTriangles = 0;
	int m_nUploads = 0;           // mesh buffers made this picture (0 once a map is up)
};

#ifdef VOMIT_TOOLS_GPU

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include <QElapsedTimer>
#include <QSize>

#include "GpuView.h"
#include "map/MapRenderData.h"
#include "map/MapScreenEffect.h"

class QRhiBuffer;
class QRhiGraphicsPipeline;
class QRhiResourceUpdateBatch;
struct QRhiReadbackResult;
class QRhiSampler;
class QRhiShaderResourceBindings;

class CMapRenderer : public IGpuRenderer
{
public:
	// Gives the frame to draw for a size in pixels.
	using Source_t = std::function<MapFrame_t( QSize )>;

	explicit CMapRenderer( Source_t pfnSource );
	~CMapRenderer() override;

	void Initialize( QRhi *pRhi, QRhiRenderTarget *pTarget ) override;
	void Render( QRhiCommandBuffer *pCommands, QRhiRenderTarget *pTarget ) override;
	void Release() override;

	// The HDR lighting preview's auto exposure: now and then a picture is read back and measured
	// (vt::map::NextExposure), and pfnExposure given what the next should use; pfnAgain asks for
	// another picture while a reading is on its way (it arrives a frame or two later).
	void SetExposureSink( std::function<void( float )> pfnExposure, std::function<void()> pfnAgain );

	// Draw calls and triangles of the last picture, for the statistics.
	[[nodiscard]] int GetDrawCalls() const { return m_nDrawCalls; }
	[[nodiscard]] const MapRenderStats_t &GetStats() const { return m_Stats; }

private:
	struct Mesh_t
	{
		const vt::map::CMapMesh *m_pFor = nullptr;
		std::unique_ptr<QRhiBuffer> m_pVertices;
		std::unique_ptr<QRhiBuffer> m_pIndices;
		std::unique_ptr<QRhiBuffer> m_pLines;
		std::unique_ptr<QRhiBuffer> m_pLight; // per vertex, where its light is in the lighting atlas
		std::shared_ptr<const std::vector<vt::map::LightVertex_t>> m_pLightFor; // null: none (every vertex unlit)
		bool m_bLightUp = false;
	};
	struct Material_t
	{
		const vt::map::RasterTexture_t *m_pBaseFor = nullptr;
		const vt::map::RasterTexture_t *m_pBase2For = nullptr;
		const vt::map::RasterTexture_t *m_pDetailFor = nullptr;
		std::unique_ptr<QRhiTexture> m_pBase;
		std::unique_ptr<QRhiTexture> m_pBase2;
		std::unique_ptr<QRhiTexture> m_pDetail;
		std::unique_ptr<QRhiBuffer> m_pUniforms;
		std::unique_ptr<QRhiShaderResourceBindings> m_pBindings;
		// Refract and Water: the reflection's pass (added over the tint's multiply).
		std::unique_ptr<QRhiBuffer> m_pReflectUniforms;
		std::unique_ptr<QRhiShaderResourceBindings> m_pReflectBindings;
		vt::map::RasterMaterial_t m_Source; // what the uniforms and bindings were made from
		bool m_bMade = false;
		// An animated material's frames already on the card, by texture, so its proxies can move
		// through them without uploading each again.
		std::vector<std::pair<const vt::map::RasterTexture_t *, std::unique_ptr<QRhiTexture>>> m_Frames;
		const void *m_pFramesFor = nullptr; // the frame set they belong to (RasterMaterial_t::m_pFrames)
	};

	void UploadMeshes( const MapFrame_t &frame, QRhiResourceUpdateBatch *pUpdates );
	void UploadState( const MapFrame_t &frame, QRhiResourceUpdateBatch *pUpdates );
	void UploadMaterials( const MapFrame_t &frame, QRhiResourceUpdateBatch *pUpdates );
	[[nodiscard]] QRhiTexture *Upload( const vt::map::RasterTexture_t &texture, std::unique_ptr<QRhiTexture> &pTexture, QRhiResourceUpdateBatch *pUpdates );
	[[nodiscard]] QRhiSampler *SamplerFor( const vt::map::RasterTexture_t *pTexture ) const;
	void MakeSkyBehindBindings();
	void MakeBindings( Material_t &material, QRhiTexture *pBase, QRhiTexture *pBase2, const vt::map::RasterTexture_t *pBaseTexture, const vt::map::RasterTexture_t *pBase2Texture, QRhiTexture *pDetail = nullptr, const vt::map::RasterTexture_t *pDetailTexture = nullptr );
	void MakePipelines( QRhiRenderTarget *pTarget );
	bool UploadSky( const MapFrame_t &frame, QRhiResourceUpdateBatch *pUpdates );
	// The lighting preview's atlas, when another bake arrives. Returns whether it changed (the
	// materials' bindings then need making again).
	bool UploadLighting( const MapFrame_t &frame, QRhiResourceUpdateBatch *pUpdates );
	[[nodiscard]] QRhiTexture *SkyFace( std::size_t nFace ) const;
	[[nodiscard]] QRhiSampler *SkySampler( std::size_t nFace ) const;

	Source_t m_pfnSource;
	QRhi *m_pRhi = nullptr;
	std::vector<Mesh_t> m_Meshes;
	std::vector<Material_t> m_Materials;
	// The table they were made for, held: one freed and another made at its address would pass
	// for it, and a frame's new materials draw with another's textures.
	std::shared_ptr<const std::vector<vt::map::RasterMaterial_t>> m_pMaterialsFor;
	bool m_bRemakeMaterials = true; // the bindings everything shares changed: every material made again
	Material_t m_LinesAll;       // the wireframe's edges
	Material_t m_LinesSelected;  // the selection's
	Material_t m_ModelLinesAll;  // the same for the models' mesh, where boxed objects' edges aren't the selection's
	Material_t m_ModelLinesSelected;
	std::unique_ptr<QRhiBuffer> m_pFrame;
	std::unique_ptr<QRhiTexture> m_pState;
	std::unique_ptr<QRhiTexture> m_pLineColors;
	std::unique_ptr<QRhiTexture> m_pWhite;
	std::unique_ptr<QRhiBuffer> m_pSkyUniforms;
	std::array<std::unique_ptr<QRhiTexture>, 6> m_SkyFaces;
	const vt::sky::CCube *m_pSkyFor = nullptr;
	std::shared_ptr<const vt::sky::SkyTransforms_t> m_pSkyTransformsFor; // its faces as moved, when it scrolls
	// env_cubemap's stand-in: its six faces side by side, rt bk lf over ft up dn (one sampler,
	// where six would pass OpenGL's sixteen).
	std::unique_ptr<QRhiTexture> m_pEnvAtlas;
	std::shared_ptr<const vt::sky::CCube> m_pEnvFor; // held, so its address stays its own
	std::unique_ptr<QRhiTexture> m_pLightmap;
	std::shared_ptr<const vt::map::CLighting> m_pLightmapFor; // held, so its address stays its own
	std::unique_ptr<QRhiSampler> m_pLightSampler;
	std::array<std::unique_ptr<QRhiSampler>, 4> m_Samplers; // repeat or clamp in s and t
	std::array<std::unique_ptr<QRhiSampler>, 4> m_PointSamplers;
	std::array<std::unique_ptr<QRhiSampler>, 4> m_PointTopSamplers;
	std::array<std::unique_ptr<QRhiSampler>, 4> m_TopSamplers; // the same, top level only: OpenGL reads a texture without mips as black through a mip filter
	std::array<std::unique_ptr<QRhiSampler>, 4> m_NearestMipSamplers; // the same, from the nearest mip (bilinear filtering)
	bool m_bMipBlend = true; // trilinear, else bilinear: the materials' bindings follow it
	std::unique_ptr<QRhiSampler> m_pNearest;
	// What the state texture was made from, held so that a list freed and another made at its
	// address isn't taken for it.
	std::shared_ptr<const std::vector<std::uint8_t>> m_pStateFlags;
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 3>>> m_pStateColors;
	std::shared_ptr<const std::vector<std::array<std::uint8_t, 4>>> m_pStateTints;
	int m_nTintRow = 1; // where the state texture's tints start
	const void *m_pStateLines = nullptr;
	int m_nStateWidth = 1024;
	std::unique_ptr<QRhiGraphicsPipeline> m_pOpaque;
	std::unique_ptr<QRhiGraphicsPipeline> m_pBlended;
	std::unique_ptr<QRhiGraphicsPipeline> m_pAdditive;
	std::unique_ptr<QRhiGraphicsPipeline> m_pMultiply; // what is behind times the colour (Refract and Water's tint)
	std::unique_ptr<QRhiGraphicsPipeline> m_pModulate; // DecalModulate: what is behind times twice the colour
	std::unique_ptr<QRhiGraphicsPipeline> m_pPremultiplied;         // particles laid over, their colour weighted by alpha already
	std::unique_ptr<QRhiGraphicsPipeline> m_pPremultipliedAdditive; // and added
	std::unique_ptr<QRhiGraphicsPipeline> m_pLines;
	std::unique_ptr<QRhiGraphicsPipeline> m_pSkyFaces; // the world's sky faces over a 3D skybox
	std::unique_ptr<QRhiGraphicsPipeline> m_pWorldGrid; // the world grid's plane
	std::unique_ptr<QRhiGraphicsPipeline> m_pAlpha;    // makes the picture opaque afterwards
	std::unique_ptr<QRhiGraphicsPipeline> m_pAlphaSky; // the same, marking what is left as sky (the HDR lighting preview)
	std::unique_ptr<QRhiShaderResourceBindings> m_pNoBindings;
	std::unique_ptr<QRhiGraphicsPipeline> m_pSkyBehind; // the 2D sky over the whole picture, first (mapsky.frag)
	// A screen effect's: the scene drawn into its texture, then it onto the view. The pipelines
	// are made for one target's pass at a time.
	std::unique_ptr<CScreenEffectPass> m_pEffectPass;
	QRhiRenderPassDescriptor *m_pPipelinePass = nullptr;
	void ResetPipelines();
	std::unique_ptr<QRhiBuffer> m_pSkyView;             // its uniforms: the way back from clip space, and the look
	std::unique_ptr<QRhiShaderResourceBindings> m_pSkyBehindBindings; // made again when the sky's faces change
	quint32 m_nFrameStride = 0; // the world's frame uniforms, then the 3D skybox's
	int m_nDrawCalls = 0;
	MapRenderStats_t m_Stats;
	QElapsedTimer m_Interval;
	// Reading the picture back for the auto exposure.
	void MeasureExposure( const MapFrame_t &frame, QRhiRenderTarget *pTarget, QRhiResourceUpdateBatch *&pReadback );
	std::function<void( float )> m_pfnExposure;
	std::function<void()> m_pfnAgain;
	std::unique_ptr<QRhiReadbackResult> m_pReadback; // set while one is on its way
	std::unique_ptr<QRhiReadbackResult> m_pReadbackDone;
	QElapsedTimer m_SinceMeasured;
	// The last frame, held so nothing it points to is freed (and its address reused) while the
	// uploads above are still compared with it.
	MapFrame_t m_Held;
};

#endif
