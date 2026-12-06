//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What the game leaves undrawn from a point because of the map's areaportals and
//          occluders, for the 3D view's preview: the closed areaportals (nothing is drawn through
//          one) and the entities a func_occluder hides whole.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "map/Geometry.h"

namespace vt::bsp
{
class CCompiledVis;
}

namespace vt::map
{

class CScene;

struct PortalCull_t
{
	// Closed areaportals' entity indices: what lies behind them is not drawn (areas only meet
	// at their portals, so what is seen through one is in the area it closes off).
	std::vector<std::uint32_t> m_ClosedPortals;
	// Objects (sorted) wholly behind one active func_occluder brush as seen from the point.
	std::vector<std::uint32_t> m_Occluded;
};

// As seen from eye. A func_areaportal is closed when it starts closed, or opens with a door that
// starts closed; a func_areaportalwindow closes beyond its FadeDist. Occluders hide entities
// (props, brush entities), never the world, as in the game. pfnBounds gives an object's bounds
// in the world; pfnShown says whether it is shown at all (hidden ones neither hide nor count).
[[nodiscard]] PortalCull_t CullFromPoint( const CScene &scene, Point_t eye, const std::function<Box_t( std::uint32_t )> &pfnBounds, const std::function<bool( std::uint32_t )> &pfnShown );

struct VisCull_t
{
	std::vector<std::uint32_t> m_Unseen; // objects (sorted) the engine wouldn't draw
	int m_nLeaf = -1;
	int m_nCluster = -1; // -1: in solid or outside, where everything is drawn
	int m_nArea = 0;
	int m_nSeenClusters = 0;
	int m_nReachedAreas = 0;
};

// What a compile of the map (vbsp and vvis) says isn't drawn from eye: with bClusters, what is
// in no cluster the eye's may see (hint and skip brushes shape those); with bAreas, what is in
// no area reached through the areaportals left open (closedPortals, entity indices, as
// CullFromPoint finds them). The compile is matched to the scene by the entities' ids.
[[nodiscard]] VisCull_t CullByVis( const bsp::CCompiledVis &vis, const CScene &scene, Point_t eye, const std::vector<std::uint32_t> &closedPortals, bool bClusters, bool bAreas, const std::function<Box_t( std::uint32_t )> &pfnBounds, const std::function<bool( std::uint32_t )> &pfnShown );

// Whether a func_areaportal closes off its area with the map as it starts (eye-independent;
// windows are measured from the eye in CullFromPoint).
[[nodiscard]] bool IsAreaportalClosed( const CScene &scene, std::size_t nEntity );

} // namespace vt::map
