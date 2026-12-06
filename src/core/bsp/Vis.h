//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What a compiled map says the engine draws from a point: the leaf the point is in,
//          the clusters its cluster may see (vvis's sets, which hint and skip brushes shape),
//          and the areas reached from its area through the areaportals left open. The map
//          viewer compiles a copy of the map to preview its visibility with this.
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "map/Geometry.h"

namespace vt::bsp
{

class CCompiledVis
{
public:
	struct Leaf_t
	{
		int m_nCluster = -1; // -1: solid, or a map not vised
		int m_nArea = 0;
		bool m_bSolid = true;
	};

	// nullptr (with the reason in pError) for a file that isn't a map with a tree.
	[[nodiscard]] static std::shared_ptr<const CCompiledVis> Read( std::span<const std::byte> file, std::string *pError = nullptr );

	// vvis ran: the map has clusters and their sets.
	[[nodiscard]] bool IsVised() const { return m_nClusters > 0; }
	[[nodiscard]] int GetClusterCount() const { return m_nClusters; }
	[[nodiscard]] int GetAreaCount() const { return static_cast<int>( m_Areas.size() ); }
	[[nodiscard]] std::size_t GetLeafCount() const { return m_Leafs.size(); }
	[[nodiscard]] std::size_t GetPortalCount() const { return m_nPortals; }

	// The leaf a point is in; -1 in a broken tree.
	[[nodiscard]] int LeafAt( map::Point_t point ) const;
	[[nodiscard]] const Leaf_t &GetLeaf( int nLeaf ) const { return m_Leafs[ static_cast<std::size_t>( nLeaf ) ]; }
	// Each cluster, whether nCluster may see it; every one from -1 (outside the map, or in
	// solid, the engine draws everything).
	[[nodiscard]] std::vector<bool> SeenClusters( int nCluster ) const;
	// Each area, whether it is reached from nArea through portals pfnOpen says are open (by
	// their key, the entity's portalnumber); every one from area 0 (solid, outside).
	[[nodiscard]] std::vector<bool> ReachedAreas( int nArea, const std::function<bool( int nKey )> &pfnOpen ) const;
	// Whether the engine draws something in this box: some leaf it reaches is open, in a seen
	// cluster and a reached area.
	[[nodiscard]] bool IsBoxDrawn( const map::Box_t &box, const std::vector<bool> &clusters, const std::vector<bool> &areas ) const;
	// The key of the areaportal entity Hammer gave this id (its hammerid); -1 for none.
	[[nodiscard]] int PortalKeyOf( int nHammerId ) const;

private:
	struct Node_t
	{
		map::Plane_t m_Plane;
		int m_Children[ 2 ]{}; // a leaf is -1 - its index
	};
	struct AreaPortal_t
	{
		int m_nKey = 0;
		int m_nOtherArea = 0;
	};

	std::vector<Node_t> m_Nodes;
	std::vector<Leaf_t> m_Leafs;
	int m_nHeadNode = 0;
	std::vector<std::byte> m_Visibility;
	int m_nClusters = 0;
	std::vector<std::vector<AreaPortal_t>> m_Areas; // by area: its portals
	std::size_t m_nPortals = 0;
	std::unordered_map<int, int> m_PortalKeys; // hammerid to portalnumber
};

} // namespace vt::bsp
