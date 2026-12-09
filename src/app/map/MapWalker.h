//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The player walking through a map (map/Walk), as the 2D views draw it in place of
//          the camera: the game's own player model holding its weapon, posed as a demo's
//          players are (CDemoFigures: idle, walking, running or crouched from how it moves),
//          turned the way it looks, as edges.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "DemoFigures.h"
#include "map/Geometry.h"
#include "map/Props.h"
#include "map/Walk.h"
#include "model/Model.h"

class CMapWalkerFigure
{
public:
	// The models read for a game's player, with their animations.
	struct Loaded_t
	{
		std::string m_szModel;  // lower case, as the rules name it
		std::string m_szWeapon; // empty: holds nothing
		vt::map::PropModel_t m_Model;
		vt::map::PropModel_t m_Weapon;
		CDemoFigures::Studios_t m_Studios;
	};
	// Reads the rules' player model and weapon (a thread may call this); null when the model
	// won't read. A weapon that won't read is left out.
	[[nodiscard]] static std::shared_ptr<const Loaded_t> Read( const vt::model::Reader_t &pfnRead, const vt::map::MovementRules_t &rules );

	void Set( std::shared_ptr<const Loaded_t> pLoaded );
	void Clear();
	// Read already (or tried) for the rules' model; SetTried marks it so, whatever came of it.
	[[nodiscard]] bool IsFor( const vt::map::MovementRules_t &rules ) const;
	void SetTried( const vt::map::MovementRules_t &rules );
	[[nodiscard]] bool HasModel() const { return m_pLoaded != nullptr; }

	// The posed model's edges in the world: standing where the state has it, looking at
	// flYaw and flPitch (degrees), its animations at flSeconds of walking. Empty without a
	// model. Kept while the pose and place stay the same.
	[[nodiscard]] const std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>> &GetLines( const vt::map::WalkState_t &state, double flYaw, double flPitch, double flSeconds ) const;

private:
	std::shared_ptr<const Loaded_t> m_pLoaded;
	std::string m_szTried; // the model last read, or tried and missing
	mutable CDemoFigures m_Figures;
	// The figure's mesh's edges as vertex pairs, the same for every pose of it.
	mutable std::vector<std::uint32_t> m_Edges;
	mutable std::shared_ptr<const vt::map::CMapMesh> m_pLinesFor;
	mutable std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>> m_Lines;
};
