//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Rust compiled map reader's C interface (src/rust/vt_bsp/src/ffi.rs). The
//          layouts match the Rust #[repr(C)] structs field for field. LZMA is unpacked by the
//          caller's function (liblzma, through bsp::UnpackLzma).
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <cstdint>

extern "C"
{

	// True when out_size bytes came out of the packed ones.
	using VtRsBspUnpackLzma_t = bool ( * )( void *pContext, const std::uint8_t *pProperties, const std::uint8_t *pPacked, std::size_t nPackedSize, std::uint8_t *pOut, std::size_t nOutSize );

	enum
	{
		VT_RS_BSP_OK = 0,
		VT_RS_BSP_NOT_A_MAP = 1,
		VT_RS_BSP_OUTSIDE_THE_FILE = 2,
	};

	struct VtRsBspLump_t
	{
		std::uint32_t m_nOffset;
		std::uint32_t m_nLength;
		std::uint32_t m_nVersion;
		std::uint32_t m_nUncompressed;
	};

	struct VtRsBspHeader_t
	{
		std::int32_t m_nVersion;
		std::int32_t m_nRevision;
		VtRsBspLump_t m_Lumps[ 64 ];
	};

	struct VtRsBspBytes_t
	{
		const std::uint8_t *m_pData;
		std::size_t m_nSize;
		bool m_bOk;
	};

	struct VtRsBspPair_t
	{
		const char *m_pKey;
		std::size_t m_nKeySize;
		const char *m_pValue;
		std::size_t m_nValueSize;
	};

	struct VtRsBspEntities_t
	{
		const std::uint32_t *m_pPairCounts; // per entity; its pairs follow the one before's
		std::size_t m_nCount;
		const VtRsBspPair_t *m_pPairs;
		std::size_t m_nPairs;
	};

	struct VtRsBspLumpFile_t
	{
		const char *m_pPath;
		std::size_t m_nPathSize;
		std::int32_t m_nLump;
		std::int32_t m_nRevision;
		const std::uint8_t *m_pData;
		std::size_t m_nDataSize;
	};

	struct VtRsBspLumpFiles_t
	{
		const VtRsBspLumpFile_t *m_pFiles;
		std::size_t m_nCount;
	};

	// The record kinds of vt_rs_bsp_records (records::Kind).
	enum VtRsBspKind_t : std::uint32_t
	{
		VT_RS_BSP_KIND_PLANE = 0,
		VT_RS_BSP_KIND_TEXDATA,
		VT_RS_BSP_KIND_VERTEX,
		VT_RS_BSP_KIND_NODE,
		VT_RS_BSP_KIND_TEXINFO,
		VT_RS_BSP_KIND_FACE,
		VT_RS_BSP_KIND_LEAF,
		VT_RS_BSP_KIND_EDGE,
		VT_RS_BSP_KIND_INT32,
		VT_RS_BSP_KIND_MODEL,
		VT_RS_BSP_KIND_UINT16,
		VT_RS_BSP_KIND_BRUSH,
		VT_RS_BSP_KIND_BRUSHSIDE,
		VT_RS_BSP_KIND_AREAPORTAL,
		VT_RS_BSP_KIND_DISPINFO,
		VT_RS_BSP_KIND_DISPVERT,
		VT_RS_BSP_KIND_CUBEMAP,
		VT_RS_BSP_KIND_OVERLAY,
		VT_RS_BSP_KIND_AMBIENT_INDEX,
		VT_RS_BSP_KIND_AMBIENT_SAMPLE,
	};

	struct VtRsBspPlane_t
	{
		float m_Normal[ 3 ];
		float m_flDist;
		std::int32_t m_nType;
	};

	struct VtRsBspTexData_t
	{
		float m_Reflectivity[ 3 ];
		std::int32_t m_nNameString;
		std::int32_t m_nWidth;
		std::int32_t m_nHeight;
	};

	struct VtRsBspVertex_t
	{
		float m_Point[ 3 ];
	};

	struct VtRsBspNode_t
	{
		std::int32_t m_nPlane;
		std::int32_t m_Children[ 2 ];
		std::int16_t m_Mins[ 3 ];
		std::int16_t m_Maxs[ 3 ];
		std::uint16_t m_nFirstFace;
		std::uint16_t m_nFaces;
	};

	struct VtRsBspTexInfo_t
	{
		float m_Axes[ 4 ][ 4 ]; // texture s, t, then lightmap s, t: x, y, z and the shift
		std::uint32_t m_nFlags;
		std::int32_t m_nTexData;
	};

	struct VtRsBspFace_t
	{
		std::uint16_t m_nPlane;
		std::uint8_t m_nSide;
		std::uint8_t m_nOnNode;
		std::int32_t m_nFirstEdge;
		std::int16_t m_nEdges;
		std::int16_t m_nTexInfo;
		std::int16_t m_nDisp;
		std::int16_t m_nFog;
		std::uint8_t m_Styles[ 4 ];
		std::int32_t m_nLightOffset;
		float m_flArea;
		std::int32_t m_LuxelMins[ 2 ];
		std::int32_t m_LuxelSize[ 2 ];
		std::int32_t m_nOriginal;
	};

	struct VtRsBspLeaf_t
	{
		std::int32_t m_nContents;
		std::int16_t m_nCluster;
		std::int16_t m_nAreaFlags;
		std::int16_t m_Mins[ 3 ];
		std::int16_t m_Maxs[ 3 ];
		std::uint16_t m_nFirstFace;
		std::uint16_t m_nFaces;
		std::uint16_t m_nFirstBrush;
		std::uint16_t m_nBrushes;
	};

	struct VtRsBspEdge_t
	{
		std::uint16_t m_Vertices[ 2 ];
	};

	struct VtRsBspModel_t
	{
		float m_Mins[ 3 ];
		float m_Maxs[ 3 ];
		float m_Origin[ 3 ];
		std::int32_t m_nHeadNode;
		std::int32_t m_nFirstFace;
		std::int32_t m_nFaces;
	};

	struct VtRsBspBrush_t
	{
		std::int32_t m_nFirstSide;
		std::int32_t m_nSides;
		std::uint32_t m_nContents;
	};

	struct VtRsBspBrushSide_t
	{
		std::uint16_t m_nPlane;
		std::int16_t m_nTexInfo;
		std::int16_t m_nDisp;
		std::uint8_t m_nBevel;
		std::uint8_t m_nThin;
	};

	struct VtRsBspAreaPortal_t
	{
		std::uint16_t m_nKey;
		std::uint16_t m_nOtherArea;
		std::uint16_t m_nFirstVert;
		std::uint16_t m_nVerts;
		std::int32_t m_nPlane;
	};

	struct VtRsBspDispInfo_t
	{
		float m_Start[ 3 ];
		std::int32_t m_nFirstVert;
		std::int32_t m_nFirstTri;
		std::int32_t m_nPower;
		std::uint16_t m_nFace;
	};

	struct VtRsBspDispVert_t
	{
		float m_Normal[ 3 ];
		float m_flDistance;
		float m_flAlpha;
	};

	struct VtRsBspCubemap_t
	{
		std::int32_t m_Origin[ 3 ];
		std::int32_t m_nSize;
	};

	struct VtRsBspOverlay_t
	{
		std::int32_t m_nId;
		std::int16_t m_nTexInfo;
		std::uint16_t m_nFacesAndOrder; // the face count in the low 14 bits, the order in the top 2
		std::int32_t m_Faces[ 64 ];
		float m_U[ 2 ];
		float m_V[ 2 ];
		float m_Corners[ 4 ][ 3 ];
		float m_Origin[ 3 ];
		float m_Normal[ 3 ];
	};

	struct VtRsBspAmbientIndex_t
	{
		std::uint16_t m_nSamples;
		std::uint16_t m_nFirst;
	};

	struct VtRsBspAmbientSample_t
	{
		std::uint8_t m_Cube[ 6 ][ 4 ]; // +x, -x, +y, -y, +z, -z: red, green, blue, signed exponent
		std::uint8_t m_Position[ 3 ];  // in the leaf's box, in 255ths
		std::uint8_t m_nPad;
	};

	struct VtRsBspRecords_t
	{
		const void *m_pData;
		std::size_t m_nCount;
		std::size_t m_nRecordSize;
	};

	struct VtRsBspName_t
	{
		const char *m_pData;
		std::size_t m_nSize;
	};

	struct VtRsBspStaticProp_t
	{
		float m_Origin[ 3 ];
		float m_Angles[ 3 ];
		std::uint32_t m_nName; // into VtRsBspStaticProps_t::m_pNames
		std::uint8_t m_nSolid;
		std::uint8_t m_bHasFadeScale;
		std::uint32_t m_nFlags;
		std::int32_t m_nSkin;
		float m_flFadeMin;
		float m_flFadeMax;
		float m_flFadeScale;
	};

	enum
	{
		VT_RS_BSP_PROPS_NONE = 0,
		VT_RS_BSP_PROPS_READ = 1,
		VT_RS_BSP_PROPS_NO_UNPACK = 2,
		VT_RS_BSP_PROPS_LAYOUT = 3, // the version's records aren't a size read (m_nVersion says which)
	};

	struct VtRsBspStaticProps_t
	{
		std::int32_t m_nStatus;
		std::int32_t m_nVersion;
		const VtRsBspName_t *m_pNames;
		std::size_t m_nNames;
		const VtRsBspStaticProp_t *m_pProps;
		std::size_t m_nProps;
	};

	// VT_RS_BSP_OK, filling *pOut, or why not.
	std::int32_t vt_rs_bsp_header( const std::uint8_t *pHeader, std::size_t nSize, std::uint64_t nFileSize, VtRsBspHeader_t *pOut );
	// Each of these is never null and freed with its _free.
	const VtRsBspBytes_t *vt_rs_bsp_unpack( const std::uint8_t *pStored, std::size_t nSize, bool bOnlyIfCompressed, VtRsBspUnpackLzma_t pfnUnpack, void *pContext );
	void vt_rs_bsp_bytes_free( const VtRsBspBytes_t *pBytes );
	const VtRsBspEntities_t *vt_rs_bsp_entities( const char *pText, std::size_t nSize );
	void vt_rs_bsp_entities_free( const VtRsBspEntities_t *pEntities );
	const VtRsBspLumpFiles_t *vt_rs_bsp_lump_files( const std::uint8_t *pBytes, std::size_t nSize, const char *pPath, std::size_t nPathSize, const char *pMap, std::size_t nMapSize, bool bPacked, VtRsBspUnpackLzma_t pfnUnpack, void *pContext );
	void vt_rs_bsp_lump_files_free( const VtRsBspLumpFiles_t *pFiles );
	const VtRsBspRecords_t *vt_rs_bsp_records( std::uint32_t nKind, const std::uint8_t *pBytes, std::size_t nSize, std::size_t nLeafStride );
	void vt_rs_bsp_records_free( const VtRsBspRecords_t *pRecords );
	const VtRsBspStaticProps_t *vt_rs_bsp_static_props( const std::uint8_t *pFile, std::size_t nSize, VtRsBspLump_t gameLump, const std::uint8_t *pDirectory, std::size_t nDirectorySize, VtRsBspUnpackLzma_t pfnUnpack, void *pContext );
	void vt_rs_bsp_static_props_free( const VtRsBspStaticProps_t *pProps );
	// The lump a file name says it replaces when it is the named map's; -1 otherwise.
	std::int32_t vt_rs_bsp_lump_file_name( const char *pPath, std::size_t nPathSize, const char *pMap, std::size_t nMapSize );
	std::int32_t vt_rs_bsp_vis_clusters( const std::uint8_t *pVis, std::size_t nSize );
	void vt_rs_bsp_vis_row( const std::uint8_t *pVis, std::size_t nSize, std::int32_t nCluster, std::uint8_t *pOut, std::size_t nOutSize );
}
