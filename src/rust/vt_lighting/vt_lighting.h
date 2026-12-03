//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Rust lighting bake's C interface (src/rust/vt_lighting/src/ffi.rs): a whole bake
//          of the lighting preview, as BakeLighting makes one with no bake before it. The
//          layouts match the Rust #[repr(C)] structs field for field. Built only with
//          VOMIT_TOOLS_RUST.
//
//===========================================================================//
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

extern "C"
{

	struct VtRsLightingOptions_t
	{
		std::int32_t m_nBounces;
		std::int32_t m_nSkySamples;
		std::int32_t m_nSkySpacing;
		std::int32_t m_nBounceSamples;
		std::int32_t m_nBounceSpacing;
		std::int32_t m_nStep;
		std::int32_t m_nWidth;
		std::int32_t m_nHeight;
		double m_flRadius;
		double m_Centre[ 3 ];
		std::uint8_t m_bConverge;
		std::uint8_t m_bSmoothShadows;
	};

	// A face to light, its triangles' corners three apiece from m_nFirstCorner.
	struct VtRsLightingFace_t
	{
		std::int32_t m_nX;
		std::int32_t m_nY;
		std::int32_t m_nWidth;
		std::int32_t m_nHeight;
		float m_flMinU;
		float m_flMinV;
		float m_Reflectivity[ 3 ];
		double m_BoundsMin[ 3 ];
		double m_BoundsMax[ 3 ];
		double m_PlaneNormal[ 3 ];
		double m_flPlaneDistance;
		std::uint32_t m_nFirstCorner;
		std::uint32_t m_nCornerCount;
		std::uint8_t m_bLit;
		std::uint8_t m_bSky;
		std::uint8_t m_bHasPlane;
	};

	struct VtRsLightingCorner_t
	{
		float m_Position[ 3 ];
		float m_Normal[ 3 ];
		float m_Luxel[ 2 ];
	};

	// A solid that blocks light, its planes from m_nFirstPlane.
	struct VtRsLightingVolume_t
	{
		double m_BoundsMin[ 3 ];
		double m_BoundsMax[ 3 ];
		std::uint32_t m_nFirstPlane;
		std::uint32_t m_nPlaneCount;
	};

	struct VtRsLightingPlane_t
	{
		double m_Point[ 3 ];
		double m_Normal[ 3 ];
	};

	// Light_t's numbers (m_nKind as LightType_t).
	struct VtRsLightingLight_t
	{
		std::uint32_t m_nKind;
		std::uint32_t m_nFace;
		double m_Origin[ 3 ];
		double m_Direction[ 3 ];
		double m_flConstant;
		double m_flLinear;
		double m_flQuadratic;
		double m_flCapDistance;
		double m_flFadeStart;
		double m_flFadeEnd;
		double m_flInnerCos;
		double m_flOuterCos;
		double m_flExponent;
		double m_flSunSpread;
		double m_flReach;
		float m_Intensity[ 3 ];
		std::uint8_t m_bNamed;
	};

	using VtRsLightingProgress_t = void ( * )( void *pContext, std::int32_t nPercent, const std::uint8_t *pStage, std::size_t nStage );
	// The direct light alone, three floats a texel, before the bounces.
	using VtRsLightingPartial_t = void ( * )( void *pContext, const float *pDirect, std::size_t nTexels );

	struct VtRsLightingIn_t
	{
		VtRsLightingOptions_t m_Options;
		const VtRsLightingFace_t *m_pFaces;
		std::size_t m_nFaces;
		const VtRsLightingCorner_t *m_pCorners;
		std::size_t m_nCorners;
		const void *m_pTriangles; // TraceTriangle_t: 9 floats, the face, 6 floats
		std::size_t m_nTriangles;
		const VtRsLightingVolume_t *m_pVolumes;
		std::size_t m_nVolumes;
		const VtRsLightingPlane_t *m_pPlanes;
		std::size_t m_nPlanes;
		const VtRsLightingLight_t *m_pLights;
		std::size_t m_nLights;
		const std::atomic<bool> *m_pCancel;
		void *m_pContext;
		VtRsLightingProgress_t m_pfnProgress;
		VtRsLightingPartial_t m_pfnPartial;
	};

	struct VtRsLighting_t;

	// Null when cancelled.
	VtRsLighting_t *vt_rs_lighting_bake( const VtRsLightingIn_t *pIn );
	void vt_rs_lighting_free( VtRsLighting_t *pLighting );
	// bBounced: the bounced light, else the direct (the sky's in it); three floats a texel.
	const float *vt_rs_lighting_light( const VtRsLighting_t *pLighting, bool bBounced, std::size_t *pTexels );
	std::size_t vt_rs_lighting_stage_count( const VtRsLighting_t *pLighting );
	double vt_rs_lighting_stage( const VtRsLighting_t *pLighting, std::size_t n, const std::uint8_t **ppName, std::size_t *pName );
	// Four floats a vertex out, as LightVertex_t.
	void vt_rs_lighting_prop_vertices( const VtRsLighting_t *pLighting, const float *pPositions, const float *pNormals, std::size_t nCount, float *pOut );
	void vt_rs_lighting_point( const VtRsLighting_t *pLighting, const double *pOrigin, std::uint32_t nSeed, float *pOut );
}
