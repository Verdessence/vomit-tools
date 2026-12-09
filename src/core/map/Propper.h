//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Propper (after Hammer++'s Tools > Propper++): brushes, displacements and props of a
//          selection turned into a model's source files: an SMD of what is drawn, one of its
//          collision (a convex piece per brush), a QC, and the brushes' materials rewritten for
//          models. Each top-level object of the selection (a lone solid, a group, an entity)
//          makes a model of its own. Compiling is the caller's (studiomdl).
//
//===========================================================================//
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "map/Geometry.h"
#include "map/Map.h"

namespace vt::map
{

class CFgd;
class CScene;

// Hammer++'s [DialogPropper] settings, with its defaults; "$vmf" in the paths is the map's name.
struct PropperOptions_t
{
	std::string m_szModelName = "propper/$vmf/mybrush";   // under models/, without .mdl
	std::string m_szMaterialPath = "models/propper/$vmf"; // under materials/
	std::string m_szPhysMeshName = "$self";               // $self: the model's own brushes; another: that entity's; empty: no collision
	std::string m_szEntityClass = "prop_static";
	std::string m_szSurfaceprop;                          // empty: the material covering the most area's
	std::string m_szMass;                                 // empty: $automass
	std::array<double, 3> m_Scale{ 1.0, 1.0, 1.0 };
	double m_flSmoothAngle = 45.0;                        // 0: every face flat
	bool m_bSuffixConflictingName = true;                 // _0, _1… while models/<name>.mdl exists
	bool m_bRelocateMaterials = true;
	bool m_bRenameShaders = true;
	bool m_bStripBumpmap = true;
	bool m_bSkipNodraw = true;
	bool m_bConcave = true;
	bool m_bRemove2D = true;
	bool m_bCastTextureShadows = true;
};

// Reads a game file ("materials/brick/wall01.vmt", "models/props/crate.mdl"); nullopt when it
// isn't there.
using PropperReader_t = std::function<std::optional<std::vector<std::byte>>( std::string_view szGamePath )>;

struct PropperModel_t
{
	std::string m_szName;    // under models/, without .mdl ("propper/mymap/mybrush")
	std::string m_szQc;      // its QC, in the source folder
	Point_t m_Origin{};      // where the model's origin is in the map
	std::vector<std::uint32_t> m_Objects; // the objects it was made from
	std::size_t m_nTriangles = 0;
	std::size_t m_nPieces = 0; // collision pieces
};

struct PropperBuild_t
{
	std::vector<PropperModel_t> m_Models;
	std::map<std::string, std::string> m_SourceFiles; // QCs and SMDs, by name in the source folder
	std::map<std::string, std::string> m_GameFiles;   // converted materials, by path under the game folder
	std::vector<std::string> m_Notes;                 // what didn't go as asked
	std::string m_szError;                            // set when nothing could be made
};

// The selection (object numbers) split into the models it makes: each top-level group, entity
// or lone world solid is one.
[[nodiscard]] std::vector<std::vector<std::uint32_t>> PropperGroups( const CScene &scene, const std::vector<std::uint32_t> &selection );

// "$vmf" replaced by the map's name.
[[nodiscard]] std::string PropperPath( std::string_view szPath, std::string_view szMapName );

// The source files for the selection's models. pfnModelExists says whether models/<name>.mdl
// is in the game already (for m_bSuffixConflictingName); none: no name is taken.
[[nodiscard]] PropperBuild_t BuildPropper( const CScene &scene, const std::vector<std::uint32_t> &selection, const PropperOptions_t &options, std::string_view szMapName, const PropperReader_t &pfnRead, const std::function<bool( std::string_view szModel )> &pfnModelExists = {} );

// A material rewritten for a model: the shader renamed and bump maps and phong dropped as the
// options say. The VMT's text, or empty when it can't be read.
[[nodiscard]] std::string PropperMaterial( std::string_view szMaterial, const PropperOptions_t &options, const PropperReader_t &pfnRead );

// The entity placing a built model: the options' class at its origin, the map's defaults for it
// from pFgd.
[[nodiscard]] Entity_t MakePropperEntity( const CMap &map, const CFgd *pFgd, const PropperModel_t &model, std::string_view szClass );

} // namespace vt::map
