//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Entities a compiled map names but doesn't have. A server checks a client's copy of
//          a map by a hash that leaves the entity lump out, so a map can be handed out with
//          its server-only entities (relays, counters, templates, filters, teleport
//          destinations...) taken away and still be played. What is left still names them:
//          outputs send them inputs, AddOutput sends them keys, and keys like a teleport's
//          "target" point at them. From that each is given a name, a class guessed from what
//          it is sent (Trigger is a logic_relay's, Add a math_counter's), and a place by the
//          entities that name it.
//
//===========================================================================//
#pragma once

#include <span>
#include <string>
#include <utility>
#include <vector>

#include "map/Geometry.h"

namespace vt::bsp
{

struct KnownEntity_t
{
	// Every key in file order, outputs among them, as the entity lump has them.
	std::span<const std::pair<std::string, std::string>> m_Keys;
	map::Point_t m_vecPlace{}; // its origin, or the middle of its brushes
};

struct GuessedEntity_t
{
	std::string m_szName;  // as the first entity to name it spelled it
	std::string m_szClass; // "info_target" when nothing says (m_bClassGuessed false)
	bool m_bClassGuessed = false;
	map::Point_t m_vecOrigin{};
	int m_nReferences = 0;
	// For the editor's comments: who names it and how, and what AddOutput sent it.
	std::string m_szComments;
};

// The names the entities send inputs to or point keys at that none of them has (nor any
// class among them, nor the player's or a weapon's), each made an entity. In the order they
// are first named.
[[nodiscard]] std::vector<GuessedEntity_t> GuessMissingEntities( std::span<const KnownEntity_t> entities );

} // namespace vt::bsp
