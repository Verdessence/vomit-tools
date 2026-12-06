//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: A compiled map's tree, visibility sets and areas, read for the map viewer's
//          visibility preview (Vis.h).
//
//===========================================================================//
#include "Vis.h"

#include <algorithm>
#include <charconv>
#include <cstdint>

#include "bsp/Bsp.h"
#include "bsp/Lumps.h"

#include <vt_bsp.h>

namespace vt::bsp
{

namespace
{

constexpr int LUMP_PLANES = 1;
constexpr int LUMP_VISIBILITY = 4;
constexpr int LUMP_NODES = 5;
constexpr int LUMP_LEAFS = 10;
constexpr int LUMP_MODELS = 14;
constexpr int LUMP_AREAS = 20;
constexpr int LUMP_AREAPORTALS = 21;
constexpr int CONTENTS_SOLID = 1;
// Deeper than any tree the compiler makes: a broken one stops here.
constexpr int TREE_DEPTH = 4096;
// A box's edges on a node's plane reach both sides: an object's faces lie on the planes
// that bound the leaves beside it.
constexpr double BOX_REACH = 1.0;

//-----------------------------------------------------------------------------
// Purpose: A whole number from an entity's key; fallback when it isn't one.
//-----------------------------------------------------------------------------
int ToInt( std::string_view szText, int nFallback )
{
	int n = nFallback;
	const auto result = std::from_chars( szText.data(), szText.data() + szText.size(), n );
	return result.ec == std::errc{} ? n : nFallback;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The lumps the preview needs, and the areaportal entities' numbers by their
//          Hammer ids (the compiler numbers the portals and keeps the editor's ids).
//-----------------------------------------------------------------------------
std::shared_ptr<const CCompiledVis> CCompiledVis::Read( std::span<const std::byte> file, std::string *pError )
{
	const std::optional<CBsp> bsp = CBsp::Parse( file, pError );
	if ( !bsp )
		return nullptr;
	const auto lump = [ & ]( int nLump ) { return ReadLump( file, bsp->GetLumps()[ static_cast<std::size_t>( nLump ) ] ).value_or( std::vector<std::byte>{} ); };
	const auto planes = ReadRecords<VtRsBspPlane_t>( VT_RS_BSP_KIND_PLANE, lump( LUMP_PLANES ) );
	const auto nodes = ReadRecords<VtRsBspNode_t>( VT_RS_BSP_KIND_NODE, lump( LUMP_NODES ) );
	const auto leafs = ReadRecords<VtRsBspLeaf_t>( VT_RS_BSP_KIND_LEAF, lump( LUMP_LEAFS ) );
	const auto models = ReadRecords<VtRsBspModel_t>( VT_RS_BSP_KIND_MODEL, lump( LUMP_MODELS ) );
	if ( nodes.empty() || leafs.empty() || models.empty() )
	{
		if ( pError )
			*pError = "the map has no tree";
		return nullptr;
	}
	auto pVis = std::make_shared<CCompiledVis>();
	pVis->m_nHeadNode = models.front().m_nHeadNode;
	pVis->m_Nodes.reserve( nodes.size() );
	for ( const VtRsBspNode_t &node : nodes )
	{
		Node_t out;
		const VtRsBspPlane_t plane = RecordAt( planes, static_cast<std::size_t>( std::max( 0, node.m_nPlane ) ) );
		out.m_Plane = { { plane.m_Normal[ 0 ], plane.m_Normal[ 1 ], plane.m_Normal[ 2 ] }, plane.m_flDist };
		out.m_Children[ 0 ] = node.m_Children[ 0 ];
		out.m_Children[ 1 ] = node.m_Children[ 1 ];
		pVis->m_Nodes.push_back( out );
	}
	pVis->m_Visibility = lump( LUMP_VISIBILITY );
	pVis->m_nClusters = std::max( 0, vt_rs_bsp_vis_clusters( reinterpret_cast<const std::uint8_t *>( pVis->m_Visibility.data() ), pVis->m_Visibility.size() ) );
	pVis->m_Leafs.reserve( leafs.size() );
	for ( const VtRsBspLeaf_t &leaf : leafs )
	{
		Leaf_t out;
		out.m_bSolid = ( leaf.m_nContents & CONTENTS_SOLID ) != 0;
		out.m_nCluster = leaf.m_nCluster >= 0 && leaf.m_nCluster < pVis->m_nClusters ? leaf.m_nCluster : -1;
		out.m_nArea = static_cast<std::uint16_t>( leaf.m_nAreaFlags ) & 0x1ff; // its low nine bits
		pVis->m_Leafs.push_back( out );
	}
	// Each area: a count and the first of its portals, which name the area on their far side.
	const auto areas = ReadRecords<std::int32_t>( VT_RS_BSP_KIND_INT32, lump( LUMP_AREAS ) );
	const auto portals = ReadRecords<VtRsBspAreaPortal_t>( VT_RS_BSP_KIND_AREAPORTAL, lump( LUMP_AREAPORTALS ) );
	pVis->m_nPortals = portals.size() / 2; // each listed from both its areas
	pVis->m_Areas.resize( areas.size() / 2 );
	for ( std::size_t nArea = 0; nArea < pVis->m_Areas.size(); nArea++ )
	{
		const std::int32_t nCount = areas[ nArea * 2 ];
		const std::int32_t nFirst = areas[ nArea * 2 + 1 ];
		for ( std::int32_t i = std::max( 0, nFirst ); i < nFirst + nCount && static_cast<std::size_t>( i ) < portals.size(); i++ )
			pVis->m_Areas[ nArea ].push_back( { portals[ static_cast<std::size_t>( i ) ].m_nKey, portals[ static_cast<std::size_t>( i ) ].m_nOtherArea } );
	}
	for ( const Entity_t &entity : bsp->GetEntities() )
	{
		const int nKey = ToInt( entity.Get( "portalnumber" ), -1 );
		const int nId = ToInt( entity.Get( "hammerid" ), -1 );
		if ( nKey >= 0 && nId >= 0 )
			pVis->m_PortalKeys[ nId ] = nKey;
	}
	return pVis;
}

//-----------------------------------------------------------------------------
// Purpose: Down the tree: a node's front child when the point is on or before its plane.
//-----------------------------------------------------------------------------
int CCompiledVis::LeafAt( map::Point_t point ) const
{
	int nNode = m_nHeadNode;
	for ( int nDepth = 0; nNode >= 0; nDepth++ )
	{
		if ( nDepth > TREE_DEPTH || static_cast<std::size_t>( nNode ) >= m_Nodes.size() )
			return -1;
		const Node_t &node = m_Nodes[ static_cast<std::size_t>( nNode ) ];
		nNode = node.m_Children[ node.m_Plane.Distance( point ) >= 0.0 ? 0 : 1 ];
	}
	const int nLeaf = -1 - nNode;
	return static_cast<std::size_t>( nLeaf ) < m_Leafs.size() ? nLeaf : -1;
}

//-----------------------------------------------------------------------------
// Purpose: The cluster's row of the visibility lump, decoded by the Rust reader.
//-----------------------------------------------------------------------------
std::vector<bool> CCompiledVis::SeenClusters( int nCluster ) const
{
	const bool bAll = nCluster < 0 || nCluster >= m_nClusters;
	std::vector<bool> seen( static_cast<std::size_t>( m_nClusters ), bAll );
	if ( bAll )
		return seen;
	std::vector<std::uint8_t> row( static_cast<std::size_t>( m_nClusters ) );
	vt_rs_bsp_vis_row( reinterpret_cast<const std::uint8_t *>( m_Visibility.data() ), m_Visibility.size(), nCluster, row.data(), row.size() );
	for ( std::size_t i = 0; i < row.size(); i++ )
		seen[ i ] = row[ i ] != 0;
	seen[ static_cast<std::size_t>( nCluster ) ] = true; // its own, whatever the row says
	return seen;
}

//-----------------------------------------------------------------------------
// Purpose: Areas meet only at their portals: flooded from the eye's area through those open.
//-----------------------------------------------------------------------------
std::vector<bool> CCompiledVis::ReachedAreas( int nArea, const std::function<bool( int nKey )> &pfnOpen ) const
{
	const bool bAll = nArea <= 0 || static_cast<std::size_t>( nArea ) >= m_Areas.size();
	std::vector<bool> reached( m_Areas.size(), bAll );
	if ( bAll )
		return reached;
	std::vector<int> stack{ nArea };
	reached[ static_cast<std::size_t>( nArea ) ] = true;
	while ( !stack.empty() )
	{
		const int nAt = stack.back();
		stack.pop_back();
		for ( const AreaPortal_t &portal : m_Areas[ static_cast<std::size_t>( nAt ) ] )
		{
			if ( portal.m_nOtherArea <= 0 || static_cast<std::size_t>( portal.m_nOtherArea ) >= reached.size() || reached[ static_cast<std::size_t>( portal.m_nOtherArea ) ] || ( pfnOpen && !pfnOpen( portal.m_nKey ) ) )
				continue;
			reached[ static_cast<std::size_t>( portal.m_nOtherArea ) ] = true;
			stack.push_back( portal.m_nOtherArea );
		}
	}
	return reached;
}

//-----------------------------------------------------------------------------
// Purpose: Down every side of the tree the box reaches, until an open leaf that is seen and
//          reached is found. A box in no open leaf at all (inside solid) isn't drawn.
//-----------------------------------------------------------------------------
bool CCompiledVis::IsBoxDrawn( const map::Box_t &box, const std::vector<bool> &clusters, const std::vector<bool> &areas ) const
{
	const map::Point_t centre = map::Scale( map::Add( box.m_Mins, box.m_Maxs ), 0.5 );
	const map::Point_t half = map::Add( map::Scale( map::Subtract( box.m_Maxs, box.m_Mins ), 0.5 ), { BOX_REACH, BOX_REACH, BOX_REACH } );
	std::vector<std::pair<int, int>> stack{ { m_nHeadNode, 0 } };
	while ( !stack.empty() )
	{
		const auto [ nNode, nDepth ] = stack.back();
		stack.pop_back();
		if ( nNode < 0 )
		{
			const std::size_t nLeaf = static_cast<std::size_t>( -1 - static_cast<std::int64_t>( nNode ) );
			if ( nLeaf >= m_Leafs.size() || m_Leafs[ nLeaf ].m_bSolid )
				continue;
			const Leaf_t &leaf = m_Leafs[ nLeaf ];
			const bool bSeen = leaf.m_nCluster < 0 || static_cast<std::size_t>( leaf.m_nCluster ) >= clusters.size() || clusters[ static_cast<std::size_t>( leaf.m_nCluster ) ];
			const bool bReached = leaf.m_nArea <= 0 || static_cast<std::size_t>( leaf.m_nArea ) >= areas.size() || areas[ static_cast<std::size_t>( leaf.m_nArea ) ];
			if ( bSeen && bReached )
				return true;
			continue;
		}
		if ( nDepth > TREE_DEPTH || static_cast<std::size_t>( nNode ) >= m_Nodes.size() )
			continue;
		const Node_t &node = m_Nodes[ static_cast<std::size_t>( nNode ) ];
		const map::Point_t &n = node.m_Plane.m_Normal;
		const double flReach = std::abs( n[ 0 ] ) * half[ 0 ] + std::abs( n[ 1 ] ) * half[ 1 ] + std::abs( n[ 2 ] ) * half[ 2 ];
		const double flDistance = node.m_Plane.Distance( centre );
		if ( flDistance > -flReach )
			stack.push_back( { node.m_Children[ 0 ], nDepth + 1 } );
		if ( flDistance < flReach )
			stack.push_back( { node.m_Children[ 1 ], nDepth + 1 } );
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CCompiledVis::PortalKeyOf( int nHammerId ) const
{
	const auto found = m_PortalKeys.find( nHammerId );
	return found != m_PortalKeys.end() ? found->second : -1;
}

} // namespace vt::bsp
