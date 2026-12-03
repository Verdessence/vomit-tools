//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
// Purpose: Studio material resources and GPU skinning, sharing material shading and overlays.
//===========================================================================//
#pragma once
#include <array>

#include "material/Preview.h"
#include "particles/Render.h"
struct ModelMaterial_t
{
	vt::material::CMaterial m_Material;
	vt::material::CTextureSet m_Textures;
};
// Shared material loading for the editor and the browser's smaller preview.
void LoadModelMaterials( const vt::model::CModel &model, const vt::model::Reader_t &pfnRead, std::vector<vt::particles::Sprite_t> &sprites, std::vector<ModelMaterial_t> &materials, int nMaxSize = 1024 );
#ifdef VOMIT_TOOLS_GPU
#include "MaterialRenderer.h"
#include "ParticleRenderer.h"
class CModelRenderer : public IGpuRenderer
{
public:
	struct Frame_t
	{
		const vt::model::CModel *m_pReference = nullptr, *m_pPosed = nullptr;
		const std::vector<ModelMaterial_t> *m_pMaterials = nullptr;
		vt::particles::CCamera m_Camera;
		std::vector<vt::particles::ScreenQuad_t> m_Quads;
	};
	using Source_t = std::function<Frame_t( QSize )>;
	explicit CModelRenderer( Source_t pfnSource );
	~CModelRenderer() override;
	void ForgetTextures();
	void Initialize( QRhi *pRhi, QRhiRenderTarget *pTarget ) override;
	void Render( QRhiCommandBuffer *pCommands, QRhiRenderTarget *pTarget ) override;
	void Release() override;

private:
	void Prepare( QRhiRenderTarget *pTarget, QRhiResourceUpdateBatch *pUpdates );
	Source_t m_pfnSource;
	Frame_t m_Frame;
	CParticleRenderer m_Overlays;
	QRhi *m_pRhi = nullptr;
	std::unique_ptr<QRhiBuffer> m_pMeshUniforms, m_pVertices;
	std::vector<std::unique_ptr<CMaterialRenderer>> m_Materials;
	struct Run_t
	{
		std::size_t m_nMaterial = 0;
		quint32 m_nFirst = 0, m_nCount = 0;
	};
	std::vector<Run_t> m_Runs;
	// What the vertex buffer was built from: the bind pose's vertices only change with another
	// model (or LOD, or a reload); an animation moves the bones, sent as uniforms each frame.
	std::array<const void *, 3> m_BuiltFrom{};
	std::array<std::size_t, 3> m_BuiltSizes{};
};
#endif
