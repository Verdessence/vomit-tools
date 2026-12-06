//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What a ray through the 3D view hits, for picking: every object it passes through,
//          nearest first, so clicking picks the front one and Page Down the next behind it.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "map/Raster.h"

namespace vt::map
{

struct TraceHit_t
{
	std::uint32_t m_nObject = 0;
	std::uint32_t m_nMesh = 0;     // which of the scene's meshes
	std::uint32_t m_nTriangle = 0; // of that mesh, as it was hit first
	double m_flDistance = 0.0;
};

// The objects along the ray (dir a unit vector) within flMax, each once at its nearest hit,
// nearest first. Hidden objects, tool textures and nodraw when they're toggled off, and faces seen
// from behind (as the views cull them: from inside a brush, its own faces) are passed through.
[[nodiscard]] std::vector<TraceHit_t> TraceScene( const RasterScene_t &scene, bool bToolTextures, bool bNodraw, Point_t from, Point_t dir, double flMax );
// Whether anything of the meshes in occluders but object nSkip lies along the ray within flMax
// (passing through what TraceScene passes through): stops at the first hit.
[[nodiscard]] bool TraceBlocked( const RasterScene_t &scene, bool bToolTextures, bool bNodraw, Point_t from, Point_t dir, double flMax, std::span<const CMapMesh *const> occluders, std::uint32_t nSkip );
// TraceBlocked for many points seen from one camera: for each, the ray through the pixel it is
// at (camera.Ray), up to flShort short of it, past object skips[ i ]. The occluders' triangles
// in view are sorted once by where they fall in the image and each ray tries only those about
// its pixel, so thousands of rays (the vertex tool's handles) cost about as much as one pass
// over the triangles. A point behind the camera is not blocked (no ray through the view
// reaches it).
[[nodiscard]] std::vector<bool> TraceBlockedFromCamera( const RasterScene_t &scene, bool bToolTextures, bool bNodraw, const CViewCamera &camera, std::span<const Point_t> points, std::span<const std::uint32_t> skips,
	std::span<const CMapMesh *const> occluders, double flShort );

} // namespace vt::map
