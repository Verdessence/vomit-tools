//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: A compiled map (.bsp) written back as a Hammer map (VMF text), so the map viewer
//          can show it: the brushes the compiler kept (each with the entity that owns it,
//          its materials and texture axes), displacements, the entities and their outputs,
//          and what the compiler took out of the entity list and stored elsewhere (static
//          props, overlays, cubemaps, detail brushes, ladders, areaportals' brushes).
//          What a compile throws away stays lost: hint and skip brushes, visgroups, groups,
//          instances, and which brushes were one before being cut.
//          Maps made hard to read are read anyway, and what is brought back is put in a
//          visgroup ("Recovered by vomit-tools"): entities from a lump file the game reads in
//          place of a decoy entity lump, brushes whose side counts were hidden, planes moved
//          off the map's corners (put back on them), faces' planes, shuffled brush materials,
//          every brush marked an areaportal, brush models no entity names, and entities the
//          map names but was handed out without (bsp/Missing.h).
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bsp/Bsp.h"

namespace vt::bsp
{

struct DecompileOptions_t
{
	// The map's name (its file's, without .bsp): which of the pakfile's lump files are its.
	std::string m_szMapName;
	// Lump files found beside the map (DiskLumpFiles); they come before the packed ones.
	std::vector<LumpFile_t> m_LumpFiles;
	// Entities the map names but doesn't have, and brush models no entity names, made into
	// entities (they are guesses; everything else read is the map's own).
	bool m_bGuess = true;
	// A map made hard to read put right (lump files in place of the map's own lumps, hidden
	// side counts, moved planes, faces' planes, shuffled materials, areaportal marks). Off,
	// the map is read as it is stored, as a decompiler that knows none of it would.
	bool m_bUndoProtection = true;
};

struct DecompileReport_t
{
	int m_nSolids = 0;
	int m_nEntities = 0;
	int m_nDisplacements = 0;
	int m_nStaticProps = 0;
	int m_nOverlays = 0;
	int m_nCubemaps = 0;
	int m_nGuessed = 0; // entities guessed (DecompileOptions_t::m_bGuess)
	// What couldn't be brought back, in words ("3 brushes had no volume").
	std::vector<std::string> m_Warnings;
	// What was found again in a map made hard to read, in words; each is in the map's
	// "Recovered by vomit-tools" visgroup.
	std::vector<std::string> m_Recovered;
};

// The map as VMF text; nullopt (with the reason in pError) when the file isn't a map this
// reads, or has no brushes to read (their lumps are missing or cut short).
// The material a compiled face names as the map had it: the compiler's copies of materials
// (for cubemaps, water depth, blends) traced back to the original.
[[nodiscard]] std::string MapMaterialName( std::string_view szStored );

[[nodiscard]] std::optional<std::string> DecompileToVmf( std::span<const std::byte> file, DecompileReport_t *pReport = nullptr, std::string *pError = nullptr, const DecompileOptions_t &options = {} );
// The options for a map on disk: its name, and the lump files beside it.
[[nodiscard]] DecompileOptions_t DecompileOptionsFor( const std::filesystem::path &map );

} // namespace vt::bsp
