//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's logic as the game runs it, for walking through a map (Verd 2026-12-09:
//          "pseudo-game preview: improve upon walk nav by somehow imitating the game w/ entity
//          previews, scripts and such"; he chose the map's logic first). It covers outputs sent
//          to inputs through a queue of their delays; triggers the player touches; buttons and
//          doors the player uses; brush entities that move (doors, buttons, func_movelinear,
//          func_rotating, trains on path_tracks), with what is parented to them; the logic
//          entities; teleports, pushes and hurts; and what the view has to show or play
//          (game_text, ambient_generic, env_sprite, info_particle_system). Behaviour follows
//          the FGD's descriptions and keys and the SDK's facts. What the preview doesn't run
//          is said in the log rather than left silent.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "map/Geometry.h"
#include "map/Instance.h"

namespace vt::map
{

class CScene;
class CWalkWorld;
struct MovementRules_t;
struct WalkState_t;

// Something the view is to show, play or do, in the order it happened.
enum class LogicEventKind_t
{
	LOGIC_EVENT_MESSAGE,         // a game_text's Display: m_nEntity
	LOGIC_EVENT_SOUND_START,     // an ambient_generic starts its sound (again)
	LOGIC_EVENT_SOUND_STOP,
	LOGIC_EVENT_SOUND_CHANGE,    // its volume or pitch changed (GetValue has them)
	LOGIC_EVENT_PARTICLES_START, // an info_particle_system starts
	LOGIC_EVENT_PARTICLES_STOP,
	LOGIC_EVENT_VIEW,            // the player was turned (a teleport): m_Angles
	LOGIC_EVENT_HURT,            // the player lost health: m_flAmount, m_szText the cause
	LOGIC_EVENT_DIED,            // and died of it (then stands again where players start)
};

struct LogicEvent_t
{
	LogicEventKind_t m_nKind = LogicEventKind_t::LOGIC_EVENT_MESSAGE;
	std::size_t m_nEntity = 0;
	std::array<double, 3> m_Angles{};
	double m_flAmount = 0.0;
	std::string m_szText;
};

// A line of the log: when, what fired what (or what went wrong).
struct LogicLine_t
{
	double m_flTime = 0.0;
	std::string m_szText;
	bool m_bProblem = false; // a target nothing is named, an input the class hasn't
};

// The shot's damage: a pistol's bullet in CS:S takes about this much off a player.
constexpr double LOGIC_SHOT_DAMAGE = 25.0;
// How far the player reaches to use something (the SDK's PLAYER_USE_RADIUS).
constexpr double LOGIC_USE_REACH = 80.0;
// The log keeps this many lines.
constexpr std::size_t LOGIC_LOG_LINES = 1000;

class CMapLogic
{
public:
	// The entities as read: names, outputs, what each class keeps. Missing keys take their
	// class's default from the scene's FGD (spawnflags too), else the base FGD's value.
	explicit CMapLogic( std::shared_ptr<const CScene> pScene );
	~CMapLogic();
	CMapLogic( const CMapLogic & ) = delete;
	CMapLogic &operator=( const CMapLogic & ) = delete;

	[[nodiscard]] const std::shared_ptr<const CScene> &GetScene() const { return m_pScene; }
	// The solids the logic moves, hides or takes away, by solid index (non-zero): the walk
	// world leaves them out and gets them from GetMovingShapes.
	[[nodiscard]] const std::vector<std::uint8_t> &GetDynamicSolids() const { return m_DynamicSolids; }
	// The map spawns: logic_auto's outputs and logic_relay's OnSpawn, sounds and systems that
	// start on, trains at their first path_track. walk is where the player is.
	void Start( const WalkState_t &walk );
	// Time goes on by flSeconds: the queue, timers, movers (carrying and pushing the player);
	// the player touching triggers, teleported, pushed, hurt (falls too). Call before
	// StepWalk, with the world built without GetDynamicSolids: its moving shapes are set here.
	void Step( double flSeconds, CWalkWorld &world, const MovementRules_t &rules, WalkState_t &walk );
	// E: the button or door the player looks at within reach, used; false for none.
	bool Use( Point_t eye, Point_t forward, const CWalkWorld &world );
	// The left button: a shot along the view, damaging a func_breakable or pressing a button
	// that damage presses; false when it hit neither.
	bool Shoot( Point_t eye, Point_t forward, const CWalkWorld &world );
	// An input sent by hand, as the console's ent_fire sends one (the player its activator).
	void Fire( std::string_view szTarget, std::string_view szInput, std::string_view szParameter = {} );

	[[nodiscard]] double GetTime() const { return m_flTime; }
	[[nodiscard]] double GetHealth() const { return m_flHealth; }
	// Each entity's place against where it was read, for those that have moved or turned (one
	// back where it started stays listed, as identity), parents' moves included.
	[[nodiscard]] const std::vector<std::pair<std::size_t, Transform_t>> &GetPlacements() const { return m_Placements; }
	[[nodiscard]] std::uint64_t GetPlacementGeneration() const { return m_nPlacementGeneration; }
	// The moving shapes for the walk world, where they are now.
	[[nodiscard]] std::vector<struct WalkShape_t> GetMovingShapes() const;
	// Objects the game doesn't draw now (by object number, non-zero hidden): killed, broken,
	// disabled, sprites hidden, systems stopped; with bNeverDrawn also what the game never
	// draws (tool brushes, triggers, point entities without a model or sprite of their own).
	[[nodiscard]] std::vector<std::uint8_t> GetHiddenObjects( bool bNeverDrawn ) const;
	[[nodiscard]] std::uint64_t GetHiddenGeneration() const { return m_nHiddenGeneration; }
	// What happened since the last call, for the view.
	[[nodiscard]] std::vector<LogicEvent_t> TakeEvents();
	[[nodiscard]] const std::deque<LogicLine_t> &GetLog() const { return m_Log; }
	[[nodiscard]] std::uint64_t GetLogCount() const { return m_nLogCount; } // every line ever, for "what's new"
	// A key as the game has it now (AddOutput changes them): the entity's own, else its
	// class's default.
	[[nodiscard]] std::string GetValue( std::size_t nEntity, std::string_view szKey ) const;
	// For tests and the view: a mover's place, 0 where it starts (closed) to 1 at the other
	// end (doors, buttons, func_movelinear); degrees turned for func_rotating; units along its
	// path for a train. nullopt for an entity that doesn't move.
	[[nodiscard]] std::optional<double> GetMoverPosition( std::size_t nEntity ) const;
	[[nodiscard]] bool IsKilled( std::size_t nEntity ) const;
	// The value a math_counter holds, a logic_branch's (0 or 1), a logic_compare's.
	[[nodiscard]] std::optional<double> GetLogicValue( std::size_t nEntity ) const;
	// The player's spawn: an info_player_* (the first found), else where the walk began.
	[[nodiscard]] Point_t GetSpawnPoint() const { return m_SpawnPoint; }

private:
	struct Impl_t;
	std::shared_ptr<const CScene> m_pScene;
	std::unique_ptr<Impl_t> m_pImpl;
	std::vector<std::uint8_t> m_DynamicSolids;
	std::vector<std::pair<std::size_t, Transform_t>> m_Placements;
	std::uint64_t m_nPlacementGeneration = 0;
	std::uint64_t m_nHiddenGeneration = 0;
	std::deque<LogicLine_t> m_Log;
	std::uint64_t m_nLogCount = 0;
	double m_flTime = 0.0;
	double m_flHealth = 100.0;
	Point_t m_SpawnPoint{};
	std::array<double, 3> m_SpawnAngles{};
	bool m_bSpawnFound = false;
};

} // namespace vt::map
