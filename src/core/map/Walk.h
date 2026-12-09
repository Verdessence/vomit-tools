//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Walking through a map as the game's player moves: the player's box swept
//          against what blocks players (solid brushes, displacements), and the movement of
//          the game's own (friction, acceleration on the ground and in the air, gravity,
//          jumping, steps and crouching), with each game's numbers.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "map/Geometry.h"

namespace vt::map
{

class CScene;

// A game's movement: its console variables' defaults and its player's box.
struct MovementRules_t
{
	std::string m_szGame = "Half-Life 2"; // for the view's label
	double m_flGravity = 600.0;           // sv_gravity
	double m_flJumpSpeed = 160.0;         // straight up off the ground
	double m_flAccelerate = 10.0;         // sv_accelerate
	double m_flAirAccelerate = 10.0;      // sv_airaccelerate
	double m_flAirSpeedCap = 30.0;        // the wish speed air acceleration works against
	double m_flFriction = 4.0;            // sv_friction
	double m_flStopSpeed = 100.0;         // sv_stopspeed
	double m_flStepSize = 18.0;           // sv_stepsize
	double m_flMaxSpeed = 320.0;          // sv_maxspeed: no wish is faster
	double m_flRunSpeed = 190.0;          // with no key held
	double m_flShiftSpeed = 320.0;        // with Shift: HL2's sprint, CS:S's walk
	double m_flDuckFactor = 1.0 / 3.0;    // crouched, the speed times this
	double m_flHalfWidth = 16.0;          // the box's half width
	double m_flHeight = 72.0;             // standing
	double m_flDuckHeight = 36.0;         // crouched
	double m_flEyeHeight = 64.0;          // the view over the feet, standing
	double m_flDuckEyeHeight = 28.0;      // and crouched
	double m_flDuckLift = 36.0;           // how far crouching in the air tucks the feet up
	double m_flSafeFallSpeed = 526.5;     // landing slower than this does no harm
	double m_flFatalFallSpeed = 922.5;    // and this fast takes 100 health
	double m_flTickInterval = 0.015;      // the server's tick
	// What the 2D views draw the player as: a model of the game's own, and what it holds
	// (none: empty). A model the game hasn't leaves the player's box alone.
	std::string m_szPlayerModel = "models/humans/group01/male_07.mdl";
	std::string m_szPlayerWeapon;
};

// The rules of the game in a folder (its name: "cstrike", "hl2", "tf"...); Half-Life 2's for
// one not known, as most mods are built on it.
[[nodiscard]] MovementRules_t MovementRulesFor( std::string_view szGameFolder );

// Where a swept box first touches something.
struct HullTrace_t
{
	double m_flFraction = 1.0; // of the way from start to end
	Point_t m_End{};
	Point_t m_Normal{};        // of what it touched
	bool m_bStartSolid = false;
	bool m_bAllSolid = false;
	int m_nTag = -1;           // the moving shape it touched first (CWalkWorld::SetMoving's tag); -1: the still world
};

// A shape that moves (a door, a lift, a train): its planes facing out where it is now, and the
// number its owner goes by in traces.
struct WalkShape_t
{
	std::vector<Plane_t> m_Planes;
	Box_t m_Bounds;
	int m_nTag = -1;
};

// What blocks the player: solid brushes as convex shapes (with the box's corners in mind:
// bevels on each axis), displacements as triangles of a little thickness.
class CWalkWorld
{
public:
	CWalkWorld() = default;
	// The scene's world and solid brush entities, less what players pass through (triggers,
	// tool brushes such as hint and trigger, water) and brushes carrying a displacement
	// (the game keeps only the displacement); the displacements' triangles. pSkipSolids (by
	// solid index, non-zero to leave out) keeps out what the map's logic moves or takes away:
	// those come and go through SetMoving.
	explicit CWalkWorld( const CScene &scene, const std::vector<std::uint8_t> *pSkipSolids = nullptr );
	// A shape from its planes (facing out), for tests and the triangles.
	void AddConvex( std::vector<Plane_t> planes, const Box_t &bounds );
	void AddTriangle( Point_t a, Point_t b, Point_t c );

	// The box (mins and maxs about the point) swept from start to end.
	[[nodiscard]] HullTrace_t Trace( Point_t start, Point_t end, Point_t mins, Point_t maxs ) const;
	[[nodiscard]] std::size_t GetShapeCount() const { return m_Shapes.size(); }
	// The shapes that move, where they are now, in place of those set before (bevels added
	// here). Tried by every trace: a map's doors and lifts are few.
	void SetMoving( std::vector<WalkShape_t> shapes );
	[[nodiscard]] const std::vector<WalkShape_t> &GetMoving() const { return m_Moving; }

private:
	struct Shape_t
	{
		std::vector<Plane_t> m_Planes;
		Box_t m_Bounds;
	};
	static constexpr double CELL = 256.0;
	[[nodiscard]] static std::int64_t CellKey( std::int64_t x, std::int64_t y ) { return ( x << 32 ) ^ ( y & 0xffffffff ); }

	std::vector<Shape_t> m_Shapes;
	std::unordered_map<std::int64_t, std::vector<std::uint32_t>> m_Cells; // shapes by the cells their bounds reach
	std::vector<std::uint32_t> m_Big;                                       // shapes too big for cells, tried every time
	std::vector<WalkShape_t> m_Moving;
	mutable std::vector<std::uint32_t> m_Stamps;                            // a trace's mark on shapes tried
	mutable std::uint32_t m_nStamp = 0;
};

// The keys this tick.
struct WalkInput_t
{
	double m_flForward = 0.0; // -1 back to 1 forward
	double m_flSide = 0.0;    // -1 left to 1 right
	double m_flYaw = 0.0;     // degrees, the way the view faces
	bool m_bJump = false;
	bool m_bDuck = false;
	bool m_bShift = false;
};

struct WalkState_t
{
	Point_t m_Origin{};   // the middle of the box's bottom: the feet
	Point_t m_Previous{}; // where they were a tick before
	Point_t m_Velocity{};
	bool m_bOnGround = false;
	bool m_bDucked = false;
	bool m_bJumpHeld = false;  // jumping again needs the key let go first
	double m_flLeftover = 0.0; // time not yet made into ticks
	double m_flFallSpeed = 0.0; // downward, in the air
	// The last landing: how fast, and the health it took as the game counts it.
	double m_flLandingSpeed = 0.0;
	double m_flLandingDamage = 0.0;
	std::uint32_t m_nLandings = 0; // so a view can tell a new one
};

// The health a landing at flSpeed (downward) takes: none up to the safe speed, 100 at the fatal
// one, in a line between.
[[nodiscard]] double FallDamage( const MovementRules_t &rules, double flSpeed );

// The box's size for the state's stance.
[[nodiscard]] Point_t HullMins( const MovementRules_t &rules );
[[nodiscard]] Point_t HullMaxs( const MovementRules_t &rules, bool bDucked );
[[nodiscard]] Point_t EyeOf( const MovementRules_t &rules, const WalkState_t &state );
// The eye between the last two ticks by the time since the last: a display faster than the
// game's ticks sees it glide rather than step.
[[nodiscard]] Point_t SmoothEyeOf( const MovementRules_t &rules, const WalkState_t &state );

// A player standing where eye is a view from, moved up out of anything it starts inside (by
// up to its height); false when there is no room near.
bool PlaceWalker( const CWalkWorld &world, const MovementRules_t &rules, Point_t eye, WalkState_t &state );
// Moves the player by flSeconds of the input, a tick at a time as the game does (at most ten
// ticks: a stall doesn't fling it through walls).
void StepWalk( const CWalkWorld &world, const MovementRules_t &rules, WalkState_t &state, const WalkInput_t &input, double flSeconds );

} // namespace vt::map
