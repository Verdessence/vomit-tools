//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's models playing their animations in the 3D views, as the game plays them:
//          an entity that names a looping sequence (prop_dynamic's DefaultAnim, or the model's
//          first) is posed by it as time passes, its mesh in the frame replaced by the posed one.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "map/Mesh.h"
#include "model/Mdl.h"

namespace vt::map
{
class CScene;
}
namespace vt::vfs
{
class CFileSystem;
}
class CMapResources;
struct MapFrame_t;

class CMapAnimations
{
public:
	// Where the models' sequences are read from (the game's files); none forgets them.
	void SetFiles( std::shared_ptr<const vt::vfs::CFileSystem> pFiles );
	// Whether anything in the scene plays (the views then need drawing as time passes).
	[[nodiscard]] bool HasAnimated( const std::shared_ptr<const vt::map::CScene> &pScene, const CMapResources &resources );
	// The frame's models that animate, posed at flSeconds.
	void Apply( MapFrame_t &frame, const CMapResources &resources, double flSeconds );

	// More than this many and the rest stand still: each is posed and built again every frame.
	static constexpr std::size_t MAX_ANIMATED = 128;

private:
	struct Studio_t
	{
		std::optional<vt::model::CStudioFile> m_File;
		std::vector<vt::model::CStudioFile> m_Includes;
	};
	struct Animated_t
	{
		std::uint32_t m_nObject = 0;
		const vt::model::CStudioFile *m_pFile = nullptr; // the model's, or the include the sequence is in
		std::size_t m_nSequence = 0;
		double m_flDuration = 0.0; // seconds a loop
		int m_nFrames = 2;         // its animation's frames: a pose is held until the next
	};
	// A prop's mesh at a frame of its animation, kept until the frame changes: the views draw
	// more often than most animations move, and an unchanged mesh needs no new upload.
	struct Posed_t
	{
		int m_nFrame = -1;
		std::shared_ptr<const vt::map::CMapMesh> m_pMesh;
		// Its triangles, batches and edges are the model's whatever the pose: built once, then
		// only its vertices are moved, each from the model's vertex it was made from.
		std::shared_ptr<const vt::map::CMapMesh> m_pFirst;
		std::vector<std::uint32_t> m_Sources;
	};

	const Studio_t &StudioFor( const std::string &szModel );
	void Scan( const vt::map::CScene &scene, const CMapResources &resources );

	std::shared_ptr<const vt::vfs::CFileSystem> m_pFiles;
	std::map<std::string, Studio_t> m_Studios;
	std::weak_ptr<const vt::map::CScene> m_pScanned;
	// The resources' placed props when scanned: models arriving place them again, and a model
	// the game doesn't have never arrives (so a missing one doesn't mean looking every frame).
	const void *m_pScannedParts = nullptr;
	std::vector<Animated_t> m_Animated;
	std::map<std::uint32_t, Posed_t> m_Posed; // by object, for the scene scanned
};
