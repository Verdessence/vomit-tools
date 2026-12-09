//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's logic run as the game runs it, for walking through a map (map/Logic.h).
//          Each class's behaviour is written from its FGD entry (keys, flags, inputs and
//          outputs, and their descriptions) and the facts the SDK states, never its code.
//
//===========================================================================//
#include "map/Logic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <random>
#include <set>
#include <unordered_map>

#include "kv1/Kv1.h"
#include "map/Brushes.h"
#include "map/Fgd.h"
#include "map/Map.h"
#include "map/Scene.h"
#include "map/VmfValues.h"
#include "map/Walk.h"
#include "util/Numbers.h"

namespace vt::map
{

namespace
{

// Who set an input going: the player, nobody (the map spawning, a timer), or an entity (its
// index, zero and up).
constexpr int ACTIVATOR_NONE = -1;
constexpr int ACTIVATOR_PLAYER = -2;
// A loop of outputs that fire each other at once would hang the view: past this many inputs
// in one step the rest wait for the next.
constexpr int MAX_INPUTS_PER_STEP = 10000;
// trigger_hurt hurts every half second, a second's damage at a time halved (the SDK's facts).
constexpr double HURT_INTERVAL = 0.5;
// A door touched opens when the player's box comes this near it (the game's touch is a
// contact, which a box swept against a solid door never quite makes).
constexpr double TOUCH_MARGIN = 1.0;
// What a door's travel leaves of its size on each axis: the SDK's doors stop two units short.
constexpr double DOOR_TRAVEL_SHORT = 2.0;
// A logic_timer fires no faster than the game's tick.
constexpr double MIN_TIMER_INTERVAL = 0.015;
// A train's height above its path_tracks when its key is missing (BaseTrain's default).
constexpr double TRAIN_HEIGHT = 4.0;

enum class Kind_t
{
	KIND_NONE,
	KIND_LOGIC_AUTO,
	KIND_LOGIC_RELAY,
	KIND_LOGIC_TIMER,
	KIND_MATH_COUNTER,
	KIND_LOGIC_BRANCH,
	KIND_LOGIC_COMPARE,
	KIND_LOGIC_CASE,
	KIND_TRIGGER_MULTIPLE,
	KIND_TRIGGER_ONCE,
	KIND_TRIGGER_TELEPORT,
	KIND_TRIGGER_PUSH,
	KIND_TRIGGER_HURT,
	KIND_TRIGGER_OTHER, // any other trigger_*: its touch outputs only
	KIND_FUNC_BUTTON,
	KIND_FUNC_DOOR,
	KIND_FUNC_DOOR_ROTATING,
	KIND_FUNC_MOVELINEAR,
	KIND_FUNC_ROTATING,
	KIND_FUNC_TRACKTRAIN,
	KIND_PATH_TRACK,
	KIND_FUNC_BREAKABLE,
	KIND_FUNC_BRUSH,
	KIND_FUNC_WALL_TOGGLE,
	KIND_GAME_TEXT,
	KIND_AMBIENT_GENERIC,
	KIND_ENV_SPRITE,
	KIND_PARTICLE_SYSTEM,
	KIND_POINT_TELEPORT,
	KIND_COMMAND, // point_servercommand, point_clientcommand: what they would run, logged
};

enum class Move_t
{
	MOVE_CLOSED,
	MOVE_OPENING,
	MOVE_OPEN,
	MOVE_CLOSING,
};

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string Lower( std::string_view sz )
{
	std::string szOut{ sz };
	std::ranges::transform( szOut, szOut.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string_view Trim( std::string_view sz )
{
	while ( !sz.empty() && std::isspace( static_cast<unsigned char>( sz.front() ) ) )
		sz.remove_prefix( 1 );
	while ( !sz.empty() && std::isspace( static_cast<unsigned char>( sz.back() ) ) )
		sz.remove_suffix( 1 );
	return sz;
}

//-----------------------------------------------------------------------------
// Purpose: A number as the game reads a key: what it starts with, else nothing.
//-----------------------------------------------------------------------------
std::optional<double> Number( std::string_view sz )
{
	sz = Trim( sz );
	if ( sz.empty() )
		return std::nullopt;
	char *pEnd = nullptr;
	const std::string szCopy{ sz };
	const double fl = std::strtod( szCopy.c_str(), &pEnd );
	if ( pEnd == szCopy.c_str() || !std::isfinite( fl ) )
		return std::nullopt;
	return fl;
}

//-----------------------------------------------------------------------------
// Purpose: Numbers as a log writes them: whole ones bare, others to two places.
//-----------------------------------------------------------------------------
std::string Shown( double fl )
{
	char sz[ 32 ];
	if ( std::abs( fl - std::round( fl ) ) < 1e-6 )
		std::snprintf( sz, sizeof( sz ), "%.0f", fl );
	else
		std::snprintf( sz, sizeof( sz ), "%.2f", fl );
	return sz;
}

//-----------------------------------------------------------------------------
// Purpose: The way Source's angles (pitch down, yaw about up from +X) face.
//-----------------------------------------------------------------------------
Point_t ForwardOf( const std::array<double, 3> &angles )
{
	const double flPitch = angles[ 0 ] * std::numbers::pi / 180.0;
	const double flYaw = angles[ 1 ] * std::numbers::pi / 180.0;
	return { std::cos( flPitch ) * std::cos( flYaw ), std::cos( flPitch ) * std::sin( flYaw ), -std::sin( flPitch ) };
}

//-----------------------------------------------------------------------------
// Purpose: "pitch yaw roll"; missing parts are 0.
//-----------------------------------------------------------------------------
std::array<double, 3> AnglesFrom( std::string_view sz )
{
	std::vector<double> numbers;
	if ( ParseNumbers( sz, 3, numbers ) )
		return { numbers[ 0 ], numbers[ 1 ], numbers[ 2 ] };
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: A move direction key: angles, with the old single-angle way of saying up (-1)
//          and down (-2) as a yaw alone.
//-----------------------------------------------------------------------------
Point_t MoveDirOf( std::string_view sz )
{
	const std::array<double, 3> angles = AnglesFrom( sz );
	if ( angles[ 0 ] == 0.0 && angles[ 2 ] == 0.0 )
	{
		if ( angles[ 1 ] == -1.0 )
			return { 0, 0, 1 };
		if ( angles[ 1 ] == -2.0 )
			return { 0, 0, -1 };
	}
	return ForwardOf( angles );
}

//-----------------------------------------------------------------------------
// Purpose: The transform that undoes t (its turn is a rotation, so turned back by its
//          transpose).
//-----------------------------------------------------------------------------
Transform_t Inverse( const Transform_t &t )
{
	Transform_t out;
	for ( std::size_t r = 0; r < 3; r++ )
		for ( std::size_t c = 0; c < 3; c++ )
			out.m_Rotation[ r * 3 + c ] = t.m_Rotation[ c * 3 + r ];
	out.m_Offset = Scale( out.Rotate( t.m_Offset ), -1.0 );
	out.m_Pivot = t.Apply( t.m_Pivot );
	return out;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool SameTransform( const Transform_t &a, const Transform_t &b )
{
	for ( std::size_t i = 0; i < 9; i++ )
		if ( std::abs( a.m_Rotation[ i ] - b.m_Rotation[ i ] ) > 1e-9 )
			return false;
	return Length( Subtract( a.m_Offset, b.m_Offset ) ) < 1e-6;
}

// A solid as the logic tests it: its planes facing out, and its bounds.
struct Convex_t
{
	std::vector<Plane_t> m_Planes;
	Box_t m_Bounds;
};

//-----------------------------------------------------------------------------
// Purpose: A solid's faces placed by t: each plane turned with its normal and moved with a
//          point on it.
//-----------------------------------------------------------------------------
Convex_t ConvexOf( const SolidGeometry_t &geometry, const Transform_t &t )
{
	Convex_t convex;
	convex.m_Planes.reserve( geometry.m_Faces.size() );
	for ( const FaceGeometry_t &face : geometry.m_Faces )
	{
		const Point_t normal = t.Rotate( face.m_Plane.m_Normal );
		const Point_t onPlane = t.Apply( Scale( face.m_Plane.m_Normal, face.m_Plane.m_flDistance ) );
		convex.m_Planes.push_back( { normal, Dot( normal, onPlane ) } );
		for ( const Point_t &p : face.m_Points )
			convex.m_Bounds.Add( t.Apply( p ) );
	}
	return convex;
}

//-----------------------------------------------------------------------------
// Purpose: Whether a box (world mins and maxs) overlaps the solid: their bounds overlap and
//          no plane has the whole box in front of it.
//-----------------------------------------------------------------------------
bool BoxTouches( const Convex_t &convex, Point_t lo, Point_t hi )
{
	for ( int a = 0; a < 3; a++ )
		if ( convex.m_Bounds.m_Mins[ a ] > hi[ a ] || convex.m_Bounds.m_Maxs[ a ] < lo[ a ] )
			return false;
	for ( const Plane_t &plane : convex.m_Planes )
	{
		Point_t nearest;
		for ( int a = 0; a < 3; a++ )
			nearest[ a ] = plane.m_Normal[ a ] >= 0.0 ? lo[ a ] : hi[ a ];
		if ( plane.Distance( nearest ) > 0.0 )
			return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: How far along dir (of unit length) from origin a ray enters the solid, within
//          flLength; nullopt when it misses.
//-----------------------------------------------------------------------------
std::optional<double> RayEnters( const Convex_t &convex, Point_t origin, Point_t dir, double flLength )
{
	double flEnter = 0.0;
	double flLeave = flLength;
	for ( const Plane_t &plane : convex.m_Planes )
	{
		const double flAlong = Dot( plane.m_Normal, dir );
		const double flAt = plane.Distance( origin );
		if ( std::abs( flAlong ) < 1e-12 )
		{
			if ( flAt > 0.0 )
				return std::nullopt;
			continue;
		}
		const double t = -flAt / flAlong;
		if ( flAlong < 0.0 )
			flEnter = std::max( flEnter, t );
		else
			flLeave = std::min( flLeave, t );
		if ( flEnter > flLeave )
			return std::nullopt;
	}
	return flEnter;
}

//-----------------------------------------------------------------------------
// Purpose: The kind of logic a class has here, by its name.
//-----------------------------------------------------------------------------
Kind_t KindOf( std::string_view szClass )
{
	static const std::unordered_map<std::string, Kind_t> KINDS = {
		{ "logic_auto", Kind_t::KIND_LOGIC_AUTO },
		{ "logic_relay", Kind_t::KIND_LOGIC_RELAY },
		{ "logic_timer", Kind_t::KIND_LOGIC_TIMER },
		{ "math_counter", Kind_t::KIND_MATH_COUNTER },
		{ "logic_branch", Kind_t::KIND_LOGIC_BRANCH },
		{ "logic_compare", Kind_t::KIND_LOGIC_COMPARE },
		{ "logic_case", Kind_t::KIND_LOGIC_CASE },
		{ "trigger_multiple", Kind_t::KIND_TRIGGER_MULTIPLE },
		{ "trigger_once", Kind_t::KIND_TRIGGER_ONCE },
		{ "trigger_teleport", Kind_t::KIND_TRIGGER_TELEPORT },
		{ "trigger_push", Kind_t::KIND_TRIGGER_PUSH },
		{ "trigger_hurt", Kind_t::KIND_TRIGGER_HURT },
		{ "func_button", Kind_t::KIND_FUNC_BUTTON },
		{ "func_rot_button", Kind_t::KIND_FUNC_BUTTON },
		{ "func_door", Kind_t::KIND_FUNC_DOOR },
		{ "func_water", Kind_t::KIND_FUNC_DOOR },
		{ "func_door_rotating", Kind_t::KIND_FUNC_DOOR_ROTATING },
		{ "func_movelinear", Kind_t::KIND_FUNC_MOVELINEAR },
		{ "func_water_analog", Kind_t::KIND_FUNC_MOVELINEAR },
		{ "func_rotating", Kind_t::KIND_FUNC_ROTATING },
		{ "func_tracktrain", Kind_t::KIND_FUNC_TRACKTRAIN },
		{ "path_track", Kind_t::KIND_PATH_TRACK },
		{ "func_breakable", Kind_t::KIND_FUNC_BREAKABLE },
		{ "func_brush", Kind_t::KIND_FUNC_BRUSH },
		{ "func_wall_toggle", Kind_t::KIND_FUNC_WALL_TOGGLE },
		{ "game_text", Kind_t::KIND_GAME_TEXT },
		{ "ambient_generic", Kind_t::KIND_AMBIENT_GENERIC },
		{ "env_sprite", Kind_t::KIND_ENV_SPRITE },
		{ "env_sprite_oriented", Kind_t::KIND_ENV_SPRITE },
		{ "env_glow", Kind_t::KIND_ENV_SPRITE },
		{ "info_particle_system", Kind_t::KIND_PARTICLE_SYSTEM },
		{ "point_teleport", Kind_t::KIND_POINT_TELEPORT },
		{ "point_servercommand", Kind_t::KIND_COMMAND },
		{ "point_clientcommand", Kind_t::KIND_COMMAND },
		{ "point_broadcastclientcommand", Kind_t::KIND_COMMAND },
	};
	const std::string szLower = Lower( szClass );
	if ( const auto found = KINDS.find( szLower ); found != KINDS.end() )
		return found->second;
	if ( szLower.starts_with( "trigger_" ) )
		return Kind_t::KIND_TRIGGER_OTHER;
	return Kind_t::KIND_NONE;
}

//-----------------------------------------------------------------------------
// Purpose: Brush entities whose brushes move, turn or go away: the walk world gets them as
//          moving shapes.
//-----------------------------------------------------------------------------
bool IsDynamicKind( Kind_t nKind )
{
	switch ( nKind )
	{
		case Kind_t::KIND_FUNC_BUTTON:
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING:
		case Kind_t::KIND_FUNC_MOVELINEAR:
		case Kind_t::KIND_FUNC_ROTATING:
		case Kind_t::KIND_FUNC_TRACKTRAIN:
		case Kind_t::KIND_FUNC_BREAKABLE:
		case Kind_t::KIND_FUNC_BRUSH:
		case Kind_t::KIND_FUNC_WALL_TOGGLE: return true;
		default: return false;
	}
}

//-----------------------------------------------------------------------------
// Purpose: The classes that move themselves (Advance and OwnTransform's).
//-----------------------------------------------------------------------------
bool IsMoverKind( Kind_t nKind )
{
	switch ( nKind )
	{
		case Kind_t::KIND_FUNC_BUTTON:
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING:
		case Kind_t::KIND_FUNC_MOVELINEAR:
		case Kind_t::KIND_FUNC_ROTATING:
		case Kind_t::KIND_FUNC_TRACKTRAIN: return true;
		default: return false;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Whether a kind is a trigger the player touches.
//-----------------------------------------------------------------------------
bool IsTriggerKind( Kind_t nKind )
{
	switch ( nKind )
	{
		case Kind_t::KIND_TRIGGER_MULTIPLE:
		case Kind_t::KIND_TRIGGER_ONCE:
		case Kind_t::KIND_TRIGGER_TELEPORT:
		case Kind_t::KIND_TRIGGER_PUSH:
		case Kind_t::KIND_TRIGGER_HURT:
		case Kind_t::KIND_TRIGGER_OTHER: return true;
		default: return false;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Tool materials the game doesn't draw (origin brushes too); sky, black and white
//          tool faces it does.
//-----------------------------------------------------------------------------
bool IsUndrawnTool( std::string_view szMaterial )
{
	const std::string szLower = Lower( szMaterial );
	if ( !szLower.starts_with( "tools/" ) )
		return false;
	return !szLower.starts_with( "tools/toolsskybox" ) && !szLower.starts_with( "tools/toolsblack" ) && !szLower.starts_with( "tools/toolswhite" ) && szLower != "tools/toolsskyfog";
}

//-----------------------------------------------------------------------------
// Purpose: Brush entities whose brushes the game never draws (volumes and markers).
//-----------------------------------------------------------------------------
bool IsUndrawnBrushClass( std::string_view szClass )
{
	const std::string szLower = Lower( szClass );
	if ( szLower.starts_with( "trigger_" ) || szLower.starts_with( "func_nav_" ) )
		return true;
	static const std::set<std::string, std::less<>> UNDRAWN = { "func_areaportal", "func_areaportalwindow", "func_occluder", "func_viscluster", "func_dustmotes", "func_dustcloud", "func_smokevolume", "func_precipitation", "func_ladder", "func_buyzone", "func_bomb_target", "func_hostage_rescue", "func_nogrenades", "func_clip_vphysics", "func_vehicleclip", "func_no_defuse", "func_respawnroom", "func_regenerate", "func_capturezone", "func_ladderendpoint" };
	return UNDRAWN.contains( szLower );
}

// One output, as the entity's connections give it (or AddOutput adds it).
struct Output_t
{
	std::string m_szOutput; // lower case
	std::string m_szTarget;
	std::string m_szInput;
	std::string m_szParameter;
	double m_flDelay = 0.0;
	int m_nTimes = -1; // -1: every time
};

// An input on its way, at its time.
struct Pending_t
{
	double m_flTime = 0.0;
	std::uint64_t m_nOrder = 0; // fired at one time, in the order sent
	std::string m_szTarget;
	std::string m_szInput;
	std::string m_szParameter;
	int m_nActivator = ACTIVATOR_NONE;
	int m_nCaller = ACTIVATOR_NONE;
};

//-----------------------------------------------------------------------------
// Purpose: The queue's order: the soonest first, then the first sent (a heap's comparison).
//-----------------------------------------------------------------------------
bool LaterThan( const Pending_t &a, const Pending_t &b )
{
	return a.m_flTime != b.m_flTime ? a.m_flTime > b.m_flTime : a.m_nOrder > b.m_nOrder;
}

// A mover's state, kept before each step so a mover the player blocks can go back.
struct MoverState_t
{
	Move_t m_nMove = Move_t::MOVE_CLOSED;
	double m_flPos = 0.0;
	double m_flAngle = 0.0;
	int m_nFrom = -1;
	int m_nTo = -1;
	double m_flAlong = 0.0;
	double m_flTrainSpeed = 0.0;
};

struct Ent_t
{
	Kind_t m_nKind = Kind_t::KIND_NONE;
	bool m_bExists = false; // in the map (not deleted)
	std::string m_szClass;  // lower case
	std::string m_szName;   // lower case
	std::unordered_map<std::string, std::string> m_Keys; // AddOutput's, by lower-case key
	std::vector<Output_t> m_Outputs;
	std::uint32_t m_nFlags = 0;
	bool m_bKilled = false;
	bool m_bDisabled = false;
	bool m_bLocked = false;
	bool m_bHidden = false;   // not drawn now (a sprite off, a system stopped, a brush off)
	bool m_bNonSolid = false; // passed through now
	int m_nParent = -1;
	Point_t m_Origin{}; // where it stands, or turns about
	std::array<double, 3> m_Angles{};
	std::vector<std::uint32_t> m_Solids; // its solids but origin brushes
	std::vector<Convex_t> m_Convexes;    // those solids as read
	Box_t m_Bounds;
	// Movers: 0 to 1 between where it starts and the other end (or a train's place).
	MoverState_t m_State;
	double m_flGoal = 0.0;     // func_movelinear's
	double m_flSpeed = 0.0;    // units (or degrees) a second
	double m_flDistance = 0.0; // the travel, in units or degrees
	Point_t m_Dir{};           // the travel's direction, or the axis turned about
	double m_flWait = 0.0;
	double m_flReturnAt = -1.0;
	double m_flSign = 1.0; // a rotating door's way this time
	bool m_bBlocked = false;
	double m_flSpin = 0.0; // func_rotating's degrees a second now
	double m_flMaxSpeed = 0.0;
	double m_flTrainMax = 0.0;
	double m_flLastSpeed = 0.0; // what Resume goes back to
	bool m_bAltPath = false;    // path_track's branch taken
	// Triggers.
	bool m_bTouching = false;
	double m_flReadyAt = 0.0;
	double m_flHurtAt = 0.0;
	// Logic entities.
	double m_flValue = 0.0;
	double m_flCompare = 0.0;
	double m_flMin = 0.0;
	double m_flMax = 0.0;
	bool m_bAtMin = false;
	bool m_bAtMax = false;
	double m_flTimerAt = -1.0;
	bool m_bHigh = false;
	double m_flRefireAt = 0.0;
	std::vector<int> m_Shuffle;
	double m_flHealth = 1.0;
	bool m_bPlaying = false;
	// Placement: its own move against where it was read, and with its parents'.
	Transform_t m_Own;
	Transform_t m_World;
	bool m_bPlaced = false; // listed in the placements
};

} // namespace

struct CMapLogic::Impl_t
{
	CMapLogic &m_Logic;
	const CScene &m_Scene;
	std::vector<Ent_t> m_Ents; // one per map entity, by its index
	std::unordered_multimap<std::string, int> m_ByName;
	std::vector<Pending_t> m_Queue; // a heap, soonest on top
	std::uint64_t m_nOrder = 0;
	std::vector<LogicEvent_t> m_Events;
	std::mt19937 m_Random{ 20261209u };
	int m_nInputs = 0;
	std::set<std::string, std::less<>> m_Said; // notes given once
	// The player while a step runs (null outside one).
	WalkState_t *m_pWalk = nullptr;
	const MovementRules_t *m_pRules = nullptr;
	CWalkWorld *m_pWorld = nullptr;
	std::uint32_t m_nLandings = 0;
	bool m_bShapesDirty = true;
	bool m_bPlacementsDirty = false;
	// What can be anywhere but where it was read: the movers and whatever has a parent. Only
	// these are placed again at each step (a ze map of 5,600 entities has a few hundred).
	std::vector<std::size_t> m_Placeable;
	// What UpdatePlacements moved since Step last cleared it, with where each was before.
	std::vector<std::pair<std::size_t, Transform_t>> m_Moved;
	std::vector<std::uint8_t> m_MovedMark;
	std::vector<std::uint8_t> m_PlacedMark; // UpdatePlacements' own, kept to save allocating
	Point_t m_WalkStart{};

	Impl_t( CMapLogic &logic, const CScene &scene );

	[[nodiscard]] std::string GetValue( int e, std::string_view szKey ) const;
	[[nodiscard]] double Num( int e, std::string_view szKey, double flDefault ) const;
	[[nodiscard]] std::string Describe( int e ) const;
	void Log( std::string szText, bool bProblem = false );
	void SayOnce( const std::string &szKey, std::string szText, bool bProblem = false );
	void Event( LogicEventKind_t nKind, int e );

	[[nodiscard]] std::vector<int> Resolve( std::string_view szTarget, int nActivator, int nCaller, int nSelf ) const;
	void FireOutput( int e, std::string_view szOutput, int nActivator, std::string_view szValue = {} );
	void Queue( double flTime, std::string szTarget, std::string szInput, std::string szParameter, int nActivator, int nCaller );
	void Service();
	void Input( int t, std::string_view szInput, std::string_view szParameter, int nActivator, int nCaller );
	bool ClassInput( int t, const std::string &szInput, std::string_view szParameter, int nActivator );
	void PlayerInput( const std::string &szInput, std::string_view szParameter );
	void NotRun( int t, std::string_view szInput );
	void Kill( int t, bool bChildren );
	void AddOutput( int t, std::string_view szParameter );
	void Rename( int t, std::string_view szName );

	// Movers.
	void Activate( int e, int nActivator ); // a door or button used (E, touch, the Use input)
	void MoveDoor( int e, bool bOpen, int nActivator );
	void Press( int e, int nActivator, bool bIn, bool bOut );
	void Advance( int e, double flSeconds );
	void Arrive( int e );
	void TrainAdvance( int e, double flSeconds );
	[[nodiscard]] int NextNode( int nNode ) const;
	[[nodiscard]] int PreviousNode( int nNode ) const;
	[[nodiscard]] Transform_t OwnTransform( int e ) const;
	void UpdatePlacements();
	[[nodiscard]] Point_t NodePoint( int nNode ) const;

	// Logic entities.
	void SetCounter( int e, double flValue, bool bFire, int nActivator );
	void TimerFire( int e );
	[[nodiscard]] double TimerInterval( int e );
	void Compare( int e, int nActivator );
	void Break( int e, int nActivator );

	// The player.
	void Touch( double flSeconds );
	void Teleport( Point_t feet, std::optional<std::array<double, 3>> angles, bool bKeepVelocity );
	void Hurt( double flAmount, const std::string &szCause );
	[[nodiscard]] int UsableAt( Point_t eye, Point_t forward, double flReach, const CWalkWorld &world, bool bShot ) const;
	[[nodiscard]] Convex_t PlacedConvex( int e, std::size_t nSolid ) const;
	[[nodiscard]] bool IsSolidNow( int e ) const;
};

//-----------------------------------------------------------------------------
// Purpose: Each entity's class, name, outputs and place as read; brush entities' solids and
//          where they turn about (an origin brush's middle, else the origin key, else the
//          middle of their solids, as the compiler places them).
//-----------------------------------------------------------------------------
CMapLogic::Impl_t::Impl_t( CMapLogic &logic, const CScene &scene )
	: m_Logic( logic ),
	  m_Scene( scene )
{
	const CMap &map = scene.m_Map;
	m_Ents.resize( map.m_Entities.size() );
	for ( std::size_t i = 0; i < map.m_Entities.size(); i++ )
	{
		const Entity_t &entity = map.m_Entities[ i ];
		Ent_t &ent = m_Ents[ i ];
		if ( entity.m_bDeleted )
			continue;
		ent.m_bExists = true;
		ent.m_szClass = Lower( entity.GetClassname() );
		ent.m_szName = Lower( entity.GetValue( "targetname" ) );
		ent.m_nKind = KindOf( ent.m_szClass );
		if ( !ent.m_szName.empty() )
			m_ByName.emplace( ent.m_szName, static_cast<int>( i ) );
		for ( const Connection_t &connection : entity.m_Connections )
		{
			if ( connection.m_bMalformed )
				continue;
			Output_t output;
			output.m_szOutput = Lower( connection.m_szOutput );
			output.m_szTarget = std::string{ connection.m_szTarget };
			output.m_szInput = std::string{ connection.m_szInput };
			output.m_szParameter = std::string{ connection.m_szParameter };
			output.m_flDelay = std::max( 0.0, static_cast<double>( connection.m_flDelay ) );
			output.m_nTimes = connection.m_nTimes;
			ent.m_Outputs.push_back( std::move( output ) );
		}
		// Spawnflags as written, else the class's ticked by default.
		if ( entity.HasKey( "spawnflags" ) )
			ent.m_nFlags = static_cast<std::uint32_t>( std::max( 0.0, Number( entity.GetValue( "spawnflags" ) ).value_or( 0.0 ) ) );
		else if ( const FgdClass_t *pClass = scene.m_pFgd ? scene.m_pFgd->Find( ent.m_szClass ) : nullptr )
			ent.m_nFlags = pClass->GetDefaultFlags();
		else if ( IsTriggerKind( ent.m_nKind ) )
			ent.m_nFlags = 1; // Clients
		else if ( ent.m_nKind == Kind_t::KIND_FUNC_DOOR || ent.m_nKind == Kind_t::KIND_FUNC_DOOR_ROTATING )
			ent.m_nFlags = 1024; // Touch Opens
		else if ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON )
			ent.m_nFlags = 1024; // Use Activates
		ent.m_Angles = AnglesFrom( entity.GetValue( "angles" ) );
		Box_t originBrush;
		for ( const std::uint32_t nSolid : entity.m_Solids )
		{
			if ( nSolid >= map.m_Solids.size() || nSolid >= scene.m_Solids.size() || map.m_Solids[ nSolid ].m_bDeleted )
				continue;
			const Solid_t &solid = map.m_Solids[ nSolid ];
			const bool bOrigin = !solid.m_Sides.empty() && std::ranges::all_of( solid.m_Sides, []( const Side_t &side ) { return kv1::EqualsIgnoreCase( side.m_szMaterial, "tools/toolsorigin" ); } );
			if ( bOrigin )
			{
				originBrush.Add( scene.m_Solids[ nSolid ].m_Bounds );
				continue;
			}
			ent.m_Solids.push_back( nSolid );
			ent.m_Convexes.push_back( ConvexOf( scene.m_Solids[ nSolid ], Transform_t{} ) );
			ent.m_Bounds.Add( scene.m_Solids[ nSolid ].m_Bounds );
		}
		if ( !originBrush.IsEmpty() )
			ent.m_Origin = originBrush.GetCenter();
		else if ( const std::optional<Point_t> origin = ParsePoint( entity.GetValue( "origin" ) ) )
			ent.m_Origin = *origin;
		else if ( !ent.m_Bounds.IsEmpty() )
			ent.m_Origin = ent.m_Bounds.GetCenter();
	}
	// Parents once every name is known.
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
	{
		if ( !m_Ents[ i ].m_bExists )
			continue;
		std::string_view szParent = map.m_Entities[ i ].GetValue( "parentname" );
		// "name,attachment" parents to a model's attachment; the name is what places it here.
		szParent = szParent.substr( 0, szParent.find( ',' ) );
		if ( szParent.empty() )
			continue;
		const auto found = m_ByName.find( Lower( szParent ) );
		if ( found != m_ByName.end() && found->second != static_cast<int>( i ) )
			m_Ents[ i ].m_nParent = found->second;
	}
	// The solids that move or go are the walk world's moving shapes; so are those of anything
	// parented, which moves with its parent.
	m_Logic.m_DynamicSolids.assign( map.m_Solids.size(), 0 );
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
	{
		const Ent_t &ent = m_Ents[ i ];
		if ( !ent.m_bExists || ( !IsDynamicKind( ent.m_nKind ) && ent.m_nParent < 0 ) || IsTriggerKind( ent.m_nKind ) )
			continue;
		for ( const std::uint32_t nSolid : map.m_Entities[ i ].m_Solids )
			if ( nSolid < m_Logic.m_DynamicSolids.size() )
				m_Logic.m_DynamicSolids[ nSolid ] = 1;
	}
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
		if ( m_Ents[ i ].m_bExists && ( IsMoverKind( m_Ents[ i ].m_nKind ) || m_Ents[ i ].m_nParent >= 0 ) )
			m_Placeable.push_back( i );
	m_MovedMark.assign( m_Ents.size(), 0 );
	m_PlacedMark.assign( m_Ents.size(), 0 );
}

//-----------------------------------------------------------------------------
// Purpose: AddOutput's value, else the entity's own, else its class's default in the FGD.
//-----------------------------------------------------------------------------
std::string CMapLogic::Impl_t::GetValue( int e, std::string_view szKey ) const
{
	if ( e < 0 || static_cast<std::size_t>( e ) >= m_Ents.size() )
		return {};
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	const std::string szLower = Lower( szKey );
	if ( const auto found = ent.m_Keys.find( szLower ); found != ent.m_Keys.end() )
		return found->second;
	const Entity_t &entity = m_Scene.m_Map.m_Entities[ static_cast<std::size_t>( e ) ];
	if ( entity.HasKey( szKey ) )
		return std::string{ entity.GetValue( szKey ) };
	if ( m_Scene.m_pFgd )
		if ( const FgdClass_t *pClass = m_Scene.m_pFgd->Find( ent.m_szClass ) )
			if ( const FgdKey_t *pKey = pClass->FindKey( szKey ) )
				return pKey->m_szDefault;
	return {};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double CMapLogic::Impl_t::Num( int e, std::string_view szKey, double flDefault ) const
{
	return Number( GetValue( e, szKey ) ).value_or( flDefault );
}

//-----------------------------------------------------------------------------
// Purpose: "door_1 (func_door)", or "func_door #12" (its Hammer id) without a name.
//-----------------------------------------------------------------------------
std::string CMapLogic::Impl_t::Describe( int e ) const
{
	if ( e == ACTIVATOR_PLAYER )
		return "the player";
	if ( e < 0 || static_cast<std::size_t>( e ) >= m_Ents.size() )
		return "the map";
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	const Entity_t &entity = m_Scene.m_Map.m_Entities[ static_cast<std::size_t>( e ) ];
	if ( !entity.GetValue( "targetname" ).empty() )
		return std::string{ entity.GetValue( "targetname" ) } + " (" + ent.m_szClass + ")";
	return ent.m_szClass + " #" + std::to_string( entity.m_nId );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Log( std::string szText, bool bProblem )
{
	m_Logic.m_Log.push_back( { m_Logic.m_flTime, std::move( szText ), bProblem } );
	m_Logic.m_nLogCount++;
	while ( m_Logic.m_Log.size() > LOGIC_LOG_LINES )
		m_Logic.m_Log.pop_front();
}

//-----------------------------------------------------------------------------
// Purpose: A note that would repeat every tick (a filter not checked) is given once.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::SayOnce( const std::string &szKey, std::string szText, bool bProblem )
{
	if ( m_Said.insert( szKey ).second )
		Log( std::move( szText ), bProblem );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Event( LogicEventKind_t nKind, int e )
{
	LogicEvent_t event;
	event.m_nKind = nKind;
	event.m_nEntity = static_cast<std::size_t>( std::max( e, 0 ) );
	m_Events.push_back( std::move( event ) );
}

//-----------------------------------------------------------------------------
// Purpose: The entities a target names: the special names (!player, !activator, !caller,
//          !self), a name ending in * as a prefix, a name, and failing those a class (as the
//          game looks targets up).
//-----------------------------------------------------------------------------
std::vector<int> CMapLogic::Impl_t::Resolve( std::string_view szTarget, int nActivator, int nCaller, int nSelf ) const
{
	std::vector<int> found;
	const std::string szLower = Lower( Trim( szTarget ) );
	if ( szLower.empty() )
		return found;
	const auto alive = [ this ]( int e ) { return e == ACTIVATOR_PLAYER || ( e >= 0 && static_cast<std::size_t>( e ) < m_Ents.size() && m_Ents[ static_cast<std::size_t>( e ) ].m_bExists && !m_Ents[ static_cast<std::size_t>( e ) ].m_bKilled ); };
	if ( szLower == "!player" || szLower == "!pvsplayer" || szLower == "player" )
		return { ACTIVATOR_PLAYER };
	if ( szLower == "!activator" || szLower == "!caller" || szLower == "!self" )
	{
		const int e = szLower == "!activator" ? nActivator : szLower == "!caller" ? nCaller
																				  : nSelf;
		if ( alive( e ) )
			found.push_back( e );
		return found;
	}
	if ( szLower.ends_with( '*' ) )
	{
		const std::string_view szPrefix = std::string_view{ szLower }.substr( 0, szLower.size() - 1 );
		for ( std::size_t i = 0; i < m_Ents.size(); i++ )
			if ( m_Ents[ i ].m_szName.starts_with( szPrefix ) && alive( static_cast<int>( i ) ) )
				found.push_back( static_cast<int>( i ) );
	}
	else
	{
		const auto [ first, last ] = m_ByName.equal_range( szLower );
		for ( auto it = first; it != last; ++it )
			if ( alive( it->second ) )
				found.push_back( it->second );
	}
	if ( found.empty() )
		for ( std::size_t i = 0; i < m_Ents.size(); i++ )
			if ( m_Ents[ i ].m_szClass == szLower && alive( static_cast<int>( i ) ) )
				found.push_back( static_cast<int>( i ) );
	std::ranges::sort( found );
	return found;
}

//-----------------------------------------------------------------------------
// Purpose: Each connection of that output sends its input at its delay; one with times left
//          counts one off, and goes at none. An empty parameter passes the output's value.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::FireOutput( int e, std::string_view szOutput, int nActivator, std::string_view szValue )
{
	if ( e < 0 || static_cast<std::size_t>( e ) >= m_Ents.size() )
		return;
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	if ( ent.m_bKilled )
		return;
	bool bAny = false;
	for ( Output_t &output : ent.m_Outputs )
	{
		if ( output.m_nTimes == 0 || !kv1::EqualsIgnoreCase( output.m_szOutput, szOutput ) )
			continue;
		bAny = true;
		const std::string szParameter = output.m_szParameter.empty() ? std::string{ szValue } : output.m_szParameter;
		std::string szLine = Describe( e ) + " " + std::string{ szOutput } + " > " + output.m_szTarget + " " + output.m_szInput;
		if ( !szParameter.empty() )
			szLine += " (" + szParameter + ")";
		if ( output.m_flDelay > 0.0 )
			szLine += " in " + Shown( output.m_flDelay ) + " s";
		Log( std::move( szLine ) );
		Queue( m_Logic.m_flTime + output.m_flDelay, output.m_szTarget, output.m_szInput, szParameter, nActivator, e );
		if ( output.m_nTimes > 0 )
			output.m_nTimes--;
	}
	if ( bAny )
		std::erase_if( ent.m_Outputs, []( const Output_t &output ) { return output.m_nTimes == 0; } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Queue( double flTime, std::string szTarget, std::string szInput, std::string szParameter, int nActivator, int nCaller )
{
	m_Queue.push_back( { flTime, m_nOrder++, std::move( szTarget ), std::move( szInput ), std::move( szParameter ), nActivator, nCaller } );
	std::ranges::push_heap( m_Queue, LaterThan );
}

//-----------------------------------------------------------------------------
// Purpose: Every input due by now, in time order (those they send at no delay too, as the
//          game services its queue until nothing due is left).
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Service()
{
	while ( !m_Queue.empty() && m_Queue.front().m_flTime <= m_Logic.m_flTime + 1e-9 )
	{
		if ( m_nInputs >= MAX_INPUTS_PER_STEP )
		{
			SayOnce( "loop", "More than " + std::to_string( MAX_INPUTS_PER_STEP ) + " inputs in one step: outputs that fire each other at no delay? The rest wait for the next step.", true );
			return;
		}
		std::ranges::pop_heap( m_Queue, LaterThan );
		Pending_t pending = std::move( m_Queue.back() );
		m_Queue.pop_back();
		const std::vector<int> targets = Resolve( pending.m_szTarget, pending.m_nActivator, pending.m_nCaller, pending.m_nCaller );
		if ( targets.empty() )
		{
			Log( "Nothing is named " + pending.m_szTarget + " (" + pending.m_szInput + " from " + Describe( pending.m_nCaller ) + ")", true );
			continue;
		}
		for ( const int t : targets )
			Input( t, pending.m_szInput, pending.m_szParameter, pending.m_nActivator, pending.m_nCaller );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An input arrives: the inputs every entity takes (Kill, AddOutput, FireUser),
//          then its class's; one the preview doesn't run is said in the log.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Input( int t, std::string_view szInput, std::string_view szParameter, int nActivator, int nCaller )
{
	m_nInputs++;
	const std::string szLower = Lower( Trim( szInput ) );
	if ( t == ACTIVATOR_PLAYER )
	{
		PlayerInput( szLower, szParameter );
		return;
	}
	if ( t < 0 || static_cast<std::size_t>( t ) >= m_Ents.size() || m_Ents[ static_cast<std::size_t>( t ) ].m_bKilled )
		return;
	(void)nCaller;
	if ( szLower == "kill" || szLower == "killhierarchy" )
	{
		Kill( t, szLower == "killhierarchy" );
		return;
	}
	if ( szLower == "addoutput" )
	{
		AddOutput( t, szParameter );
		return;
	}
	if ( szLower.size() == 9 && szLower.starts_with( "fireuser" ) && szLower[ 8 ] >= '1' && szLower[ 8 ] <= '4' )
	{
		FireOutput( t, std::string{ "OnUser" } + szLower[ 8 ], nActivator, szParameter );
		return;
	}
	if ( !ClassInput( t, szLower, szParameter, nActivator ) )
		NotRun( t, szInput );
}

//-----------------------------------------------------------------------------
// Purpose: The class has the input but the preview doesn't run it (a note, once), or the
//          class hasn't it at all (the map's own mistake: the game ignores it too).
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::NotRun( int t, std::string_view szInput )
{
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( t ) ];
	bool bKnown = false;
	bool bClassKnown = false;
	if ( m_Scene.m_pFgd )
		if ( const FgdClass_t *pClass = m_Scene.m_pFgd->Find( ent.m_szClass ) )
		{
			bClassKnown = true;
			bKnown = std::ranges::any_of( pClass->m_Inputs, [ & ]( const FgdIo_t &io ) { return kv1::EqualsIgnoreCase( io.m_szName, szInput ); } );
		}
	const std::string szKey = ent.m_szClass + "." + Lower( szInput );
	if ( bClassKnown && !bKnown )
		Log( Describe( t ) + " has no input " + std::string{ szInput } + ": the game ignores it too", true );
	else
		SayOnce( szKey, ent.m_szClass + "'s " + std::string{ szInput } + " isn't run in the preview" );
}

//-----------------------------------------------------------------------------
// Purpose: What the player takes as a target here: its health. The rest is said once.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::PlayerInput( const std::string &szInput, std::string_view szParameter )
{
	if ( szInput == "sethealth" )
	{
		const double flHealth = Number( szParameter ).value_or( m_Logic.m_flHealth );
		if ( flHealth < m_Logic.m_flHealth )
			Hurt( m_Logic.m_flHealth - flHealth, "SetHealth" );
		else
			m_Logic.m_flHealth = flHealth;
		return;
	}
	if ( szInput == "kill" || szInput == "killhierarchy" )
	{
		Hurt( m_Logic.m_flHealth, "Kill" );
		return;
	}
	SayOnce( "player." + szInput, "The player's " + szInput + " isn't run in the preview" );
}

//-----------------------------------------------------------------------------
// Purpose: Gone: not drawn, not solid, takes and sends nothing more (its sound and system
//          stop with it). KillHierarchy takes what is parented to it too.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Kill( int t, bool bChildren )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( t ) ];
	if ( ent.m_bKilled )
		return;
	ent.m_bKilled = true;
	Log( Describe( t ) + " is removed" );
	if ( ent.m_nKind == Kind_t::KIND_AMBIENT_GENERIC && ent.m_bPlaying )
		Event( LogicEventKind_t::LOGIC_EVENT_SOUND_STOP, t );
	if ( ent.m_nKind == Kind_t::KIND_PARTICLE_SYSTEM )
		Event( LogicEventKind_t::LOGIC_EVENT_PARTICLES_STOP, t );
	m_Logic.m_nHiddenGeneration++;
	m_bShapesDirty = true;
	if ( bChildren )
		for ( std::size_t i = 0; i < m_Ents.size(); i++ )
			if ( m_Ents[ i ].m_nParent == t )
				Kill( static_cast<int>( i ), true );
}

//-----------------------------------------------------------------------------
// Purpose: "key value" sets a key; "Output target:input:parameter:delay:times" adds an
//          output (as the game's AddOutput reads its parameter).
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::AddOutput( int t, std::string_view szParameter )
{
	szParameter = Trim( szParameter );
	const std::size_t nSpace = szParameter.find_first_of( " \t" );
	if ( nSpace == std::string_view::npos )
	{
		Log( Describe( t ) + " AddOutput \"" + std::string{ szParameter } + "\" has no value", true );
		return;
	}
	const std::string_view szKey = szParameter.substr( 0, nSpace );
	const std::string_view szValue = Trim( szParameter.substr( nSpace ) );
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( t ) ];
	if ( szValue.find( ':' ) != std::string_view::npos )
	{
		std::vector<std::string> fields;
		std::size_t nStart = 0;
		while ( true )
		{
			const std::size_t nColon = szValue.find( ':', nStart );
			fields.emplace_back( szValue.substr( nStart, nColon == std::string_view::npos ? std::string_view::npos : nColon - nStart ) );
			if ( nColon == std::string_view::npos )
				break;
			nStart = nColon + 1;
		}
		Output_t output;
		output.m_szOutput = Lower( szKey );
		output.m_szTarget = fields[ 0 ];
		output.m_szInput = fields.size() > 1 ? fields[ 1 ] : std::string{};
		output.m_szParameter = fields.size() > 2 ? fields[ 2 ] : std::string{};
		output.m_flDelay = fields.size() > 3 ? std::max( 0.0, Number( fields[ 3 ] ).value_or( 0.0 ) ) : 0.0;
		output.m_nTimes = fields.size() > 4 ? static_cast<int>( Number( fields[ 4 ] ).value_or( -1.0 ) ) : -1;
		Log( Describe( t ) + " gains output " + std::string{ szKey } + " > " + output.m_szTarget + " " + output.m_szInput );
		ent.m_Outputs.push_back( std::move( output ) );
		return;
	}
	const std::string szLowerKey = Lower( szKey );
	ent.m_Keys[ szLowerKey ] = std::string{ szValue };
	Log( Describe( t ) + " key " + std::string{ szKey } + " = " + std::string{ szValue } );
	if ( szLowerKey == "targetname" )
		Rename( t, szValue );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Rename( int t, std::string_view szName )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( t ) ];
	const auto [ first, last ] = m_ByName.equal_range( ent.m_szName );
	for ( auto it = first; it != last; ++it )
		if ( it->second == t )
		{
			m_ByName.erase( it );
			break;
		}
	ent.m_szName = Lower( szName );
	if ( !ent.m_szName.empty() )
		m_ByName.emplace( ent.m_szName, t );
}

//-----------------------------------------------------------------------------
// Purpose: Each class's inputs; false for one it doesn't take here.
//-----------------------------------------------------------------------------
bool CMapLogic::Impl_t::ClassInput( int t, const std::string &szInput, std::string_view szParameter, int nActivator )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( t ) ];
	const double flNow = m_Logic.m_flTime;
	const auto enableDisable = [ & ]() -> bool {
		if ( szInput == "enable" || szInput == "disable" || szInput == "toggle" )
		{
			ent.m_bDisabled = szInput == "toggle" ? !ent.m_bDisabled : szInput == "disable";
			return true;
		}
		return false;
	};
	const double flValue = Number( szParameter ).value_or( 0.0 );
	switch ( ent.m_nKind )
	{
		case Kind_t::KIND_LOGIC_RELAY:
			if ( szInput == "trigger" )
			{
				if ( ent.m_bDisabled )
				{
					Log( Describe( t ) + " is disabled: Trigger ignored" );
					return true;
				}
				const bool bFast = ( ent.m_nFlags & 2 ) != 0;
				if ( !bFast && flNow < ent.m_flRefireAt )
				{
					Log( Describe( t ) + " is still waiting for its outputs: Trigger ignored" );
					return true;
				}
				FireOutput( t, "OnTrigger", nActivator, szParameter );
				// Without fast retrigger it takes no Trigger until its last output has gone.
				if ( !bFast )
				{
					double flLongest = 0.0;
					for ( const Output_t &output : ent.m_Outputs )
						if ( output.m_szOutput == "ontrigger" )
							flLongest = std::max( flLongest, output.m_flDelay );
					ent.m_flRefireAt = flNow + flLongest;
				}
				if ( ent.m_nFlags & 1 )
					Kill( t, false );
				return true;
			}
			if ( szInput == "cancelpending" )
			{
				std::erase_if( m_Queue, [ t ]( const Pending_t &pending ) { return pending.m_nCaller == t; } );
				std::ranges::make_heap( m_Queue, LaterThan );
				ent.m_flRefireAt = 0.0;
				return true;
			}
			if ( szInput == "enablerefire" )
			{
				ent.m_flRefireAt = 0.0;
				return true;
			}
			return enableDisable();
		case Kind_t::KIND_LOGIC_TIMER:
			if ( szInput == "enable" || szInput == "disable" || szInput == "toggle" )
			{
				const bool bWasDisabled = ent.m_bDisabled;
				enableDisable();
				if ( bWasDisabled && !ent.m_bDisabled )
					ent.m_flTimerAt = flNow + TimerInterval( t );
				return true;
			}
			if ( szInput == "refiretime" || szInput == "lowerrandombound" || szInput == "upperrandombound" )
			{
				ent.m_Keys[ szInput ] = std::string{ szParameter };
				if ( szInput == "refiretime" )
					ent.m_flTimerAt = flNow + TimerInterval( t );
				return true;
			}
			if ( szInput == "resettimer" )
			{
				ent.m_flTimerAt = flNow + TimerInterval( t );
				return true;
			}
			if ( szInput == "firetimer" )
			{
				TimerFire( t );
				ent.m_flTimerAt = flNow + TimerInterval( t );
				return true;
			}
			if ( szInput == "addtotimer" || szInput == "subtractfromtimer" )
			{
				ent.m_flTimerAt += szInput == "addtotimer" ? flValue : -flValue;
				return true;
			}
			return false;
		case Kind_t::KIND_MATH_COUNTER:
			if ( szInput == "enable" || szInput == "disable" )
				return enableDisable();
			if ( ent.m_bDisabled )
			{
				Log( Describe( t ) + " is disabled: " + szInput + " ignored" );
				return true;
			}
			if ( szInput == "add" )
				SetCounter( t, ent.m_flValue + flValue, true, nActivator );
			else if ( szInput == "subtract" )
				SetCounter( t, ent.m_flValue - flValue, true, nActivator );
			else if ( szInput == "multiply" )
				SetCounter( t, ent.m_flValue * flValue, true, nActivator );
			else if ( szInput == "divide" )
			{
				if ( flValue == 0.0 )
					Log( Describe( t ) + " Divide by zero ignored", true );
				else
					SetCounter( t, ent.m_flValue / flValue, true, nActivator );
			}
			else if ( szInput == "setvalue" )
				SetCounter( t, flValue, true, nActivator );
			else if ( szInput == "setvaluenofire" )
				SetCounter( t, flValue, false, nActivator );
			else if ( szInput == "getvalue" )
				FireOutput( t, "OnGetValue", nActivator, Shown( ent.m_flValue ) );
			else if ( szInput == "sethitmax" || szInput == "setmaxvaluenofire" )
			{
				ent.m_flMax = flValue;
				SetCounter( t, ent.m_flValue, szInput == "sethitmax", nActivator );
			}
			else if ( szInput == "sethitmin" || szInput == "setminvaluenofire" )
			{
				ent.m_flMin = flValue;
				SetCounter( t, ent.m_flValue, szInput == "sethitmin", nActivator );
			}
			else
				return false;
			return true;
		case Kind_t::KIND_LOGIC_BRANCH:
			if ( szInput == "setvalue" || szInput == "setvaluetest" )
			{
				ent.m_flValue = flValue != 0.0 ? 1.0 : 0.0;
				if ( szInput == "setvaluetest" )
					FireOutput( t, ent.m_flValue != 0.0 ? "OnTrue" : "OnFalse", nActivator );
				return true;
			}
			if ( szInput == "toggle" || szInput == "toggletest" )
			{
				ent.m_flValue = ent.m_flValue != 0.0 ? 0.0 : 1.0;
				if ( szInput == "toggletest" )
					FireOutput( t, ent.m_flValue != 0.0 ? "OnTrue" : "OnFalse", nActivator );
				return true;
			}
			if ( szInput == "test" )
			{
				FireOutput( t, ent.m_flValue != 0.0 ? "OnTrue" : "OnFalse", nActivator );
				return true;
			}
			return false;
		case Kind_t::KIND_LOGIC_COMPARE:
			if ( szInput == "setvalue" || szInput == "setvaluecompare" )
			{
				ent.m_flValue = flValue;
				if ( szInput == "setvaluecompare" )
					Compare( t, nActivator );
				return true;
			}
			if ( szInput == "setcomparevalue" )
			{
				ent.m_flCompare = flValue;
				return true;
			}
			if ( szInput == "compare" )
			{
				Compare( t, nActivator );
				return true;
			}
			return false;
		case Kind_t::KIND_LOGIC_CASE:
		{
			const auto caseValue = [ & ]( int n ) {
				char szKey[ 16 ];
				std::snprintf( szKey, sizeof( szKey ), "Case%02d", n );
				return GetValue( t, szKey );
			};
			const auto fireCase = [ & ]( int n ) {
				char szOutput[ 16 ];
				std::snprintf( szOutput, sizeof( szOutput ), "OnCase%02d", n );
				FireOutput( t, szOutput, nActivator );
			};
			if ( szInput == "invalue" )
			{
				const std::string_view szWanted = Trim( szParameter );
				for ( int n = 1; n <= 16; n++ )
				{
					const std::string szCase = caseValue( n );
					const std::optional<double> a = Number( szCase );
					const std::optional<double> b = Number( szWanted );
					const bool bSame = ( a && b && Trim( szCase ).size() && *a == *b ) || ( !szCase.empty() && kv1::EqualsIgnoreCase( Trim( szCase ), szWanted ) );
					if ( bSame )
					{
						fireCase( n );
						return true;
					}
				}
				FireOutput( t, "OnDefault", nActivator, szParameter );
				return true;
			}
			if ( szInput == "pickrandom" || szInput == "pickrandomshuffle" )
			{
				std::vector<int> cases;
				for ( int n = 1; n <= 16; n++ )
					if ( !caseValue( n ).empty() || std::ranges::any_of( ent.m_Outputs, [ n ]( const Output_t &output ) { char sz[ 16 ]; std::snprintf( sz, sizeof( sz ), "oncase%02d", n ); return output.m_szOutput == sz; } ) )
						cases.push_back( n );
				if ( cases.empty() )
					return true;
				if ( szInput == "pickrandomshuffle" )
				{
					if ( ent.m_Shuffle.empty() )
					{
						ent.m_Shuffle = cases;
						std::ranges::shuffle( ent.m_Shuffle, m_Random );
					}
					const int n = ent.m_Shuffle.back();
					ent.m_Shuffle.pop_back();
					fireCase( n );
					return true;
				}
				fireCase( cases[ std::uniform_int_distribution<std::size_t>{ 0, cases.size() - 1 }( m_Random ) ] );
				return true;
			}
			return false;
		}
		case Kind_t::KIND_TRIGGER_MULTIPLE:
		case Kind_t::KIND_TRIGGER_ONCE:
		case Kind_t::KIND_TRIGGER_TELEPORT:
		case Kind_t::KIND_TRIGGER_PUSH:
		case Kind_t::KIND_TRIGGER_HURT:
		case Kind_t::KIND_TRIGGER_OTHER:
			if ( szInput == "disableandendtouch" )
			{
				ent.m_bDisabled = true;
				if ( ent.m_bTouching )
				{
					ent.m_bTouching = false;
					FireOutput( t, "OnEndTouch", ACTIVATOR_PLAYER );
					FireOutput( t, "OnEndTouchAll", ACTIVATOR_PLAYER );
				}
				return true;
			}
			if ( szInput == "setdamage" && ent.m_nKind == Kind_t::KIND_TRIGGER_HURT )
			{
				ent.m_Keys[ "damage" ] = std::string{ szParameter };
				return true;
			}
			if ( szInput == "setspeed" && ent.m_nKind == Kind_t::KIND_TRIGGER_PUSH )
			{
				ent.m_Keys[ "speed" ] = std::string{ szParameter };
				return true;
			}
			return enableDisable();
		case Kind_t::KIND_FUNC_BUTTON:
			if ( szInput == "lock" || szInput == "unlock" )
			{
				ent.m_bLocked = szInput == "lock";
				return true;
			}
			if ( szInput == "press" || szInput == "use" )
			{
				Press( t, nActivator, false, false );
				return true;
			}
			if ( szInput == "pressin" || szInput == "pressout" )
			{
				Press( t, nActivator, szInput == "pressin", szInput == "pressout" );
				return true;
			}
			return false;
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING:
			if ( szInput == "open" || szInput == "close" )
			{
				MoveDoor( t, szInput == "open", nActivator );
				return true;
			}
			if ( szInput == "toggle" )
			{
				MoveDoor( t, ent.m_State.m_nMove == Move_t::MOVE_CLOSED || ent.m_State.m_nMove == Move_t::MOVE_CLOSING, nActivator );
				return true;
			}
			if ( szInput == "lock" || szInput == "unlock" )
			{
				ent.m_bLocked = szInput == "lock";
				return true;
			}
			if ( szInput == "setspeed" )
			{
				ent.m_flSpeed = flValue;
				return true;
			}
			if ( szInput == "use" )
			{
				Activate( t, nActivator );
				return true;
			}
			return false;
		case Kind_t::KIND_FUNC_MOVELINEAR:
			if ( szInput == "open" || szInput == "close" || szInput == "setposition" )
			{
				ent.m_flGoal = szInput == "open" ? 1.0 : szInput == "close" ? 0.0
																			: std::clamp( flValue, 0.0, 1.0 );
				ent.m_State.m_nMove = ent.m_flGoal > ent.m_State.m_flPos ? Move_t::MOVE_OPENING : ent.m_flGoal < ent.m_State.m_flPos ? Move_t::MOVE_CLOSING
																																	 : ent.m_State.m_nMove;
				return true;
			}
			if ( szInput == "setspeed" )
			{
				ent.m_flSpeed = flValue;
				return true;
			}
			return false;
		case Kind_t::KIND_FUNC_ROTATING:
		{
			const double flForward = ( ent.m_nFlags & 2 ) ? -1.0 : 1.0;
			if ( szInput == "start" || szInput == "startforward" )
				ent.m_flSpin = flForward * ent.m_flMaxSpeed;
			else if ( szInput == "startbackward" )
				ent.m_flSpin = -flForward * ent.m_flMaxSpeed;
			else if ( szInput == "stop" || szInput == "stopatstartpos" )
				ent.m_flSpin = 0.0;
			else if ( szInput == "toggle" )
				ent.m_flSpin = ent.m_flSpin != 0.0 ? 0.0 : flForward * ent.m_flMaxSpeed;
			else if ( szInput == "reverse" )
				ent.m_flSpin = -ent.m_flSpin;
			else if ( szInput == "setspeed" )
				ent.m_flSpin = ( ent.m_flSpin < 0.0 ? -1.0 : flForward ) * std::clamp( flValue, 0.0, 1.0 ) * ent.m_flMaxSpeed;
			else
				return false;
			return true;
		}
		case Kind_t::KIND_FUNC_TRACKTRAIN:
		{
			MoverState_t &state = ent.m_State;
			if ( szInput == "startforward" )
				state.m_flTrainSpeed = ent.m_flTrainMax;
			else if ( szInput == "startbackward" )
				state.m_flTrainSpeed = -ent.m_flTrainMax;
			else if ( szInput == "stop" )
			{
				if ( state.m_flTrainSpeed != 0.0 )
					ent.m_flLastSpeed = state.m_flTrainSpeed;
				state.m_flTrainSpeed = 0.0;
			}
			else if ( szInput == "resume" )
				state.m_flTrainSpeed = ent.m_flLastSpeed != 0.0 ? ent.m_flLastSpeed : ent.m_flTrainMax;
			else if ( szInput == "toggle" )
			{
				if ( state.m_flTrainSpeed != 0.0 )
				{
					ent.m_flLastSpeed = state.m_flTrainSpeed;
					state.m_flTrainSpeed = 0.0;
				}
				else
					state.m_flTrainSpeed = ent.m_flLastSpeed != 0.0 ? ent.m_flLastSpeed : ent.m_flTrainMax;
			}
			else if ( szInput == "setspeed" )
				state.m_flTrainSpeed = std::clamp( flValue, 0.0, 1.0 ) * ent.m_flTrainMax * ( state.m_flTrainSpeed < 0.0 ? -1.0 : 1.0 );
			else if ( szInput == "setspeeddir" || szInput == "setspeeddiraccel" )
				state.m_flTrainSpeed = std::clamp( flValue, -1.0, 1.0 ) * ent.m_flTrainMax;
			else if ( szInput == "setspeedreal" )
				state.m_flTrainSpeed = std::clamp( flValue, 0.0, ent.m_flTrainMax );
			else if ( szInput == "setmaxspeed" )
				ent.m_flTrainMax = std::max( 0.0, flValue );
			else if ( szInput == "teleporttopathtrack" )
			{
				const std::vector<int> nodes = Resolve( szParameter, nActivator, t, t );
				if ( nodes.empty() )
				{
					Log( Describe( t ) + " TeleportToPathTrack: nothing is named " + std::string{ szParameter }, true );
					return true;
				}
				state.m_nFrom = nodes.front();
				state.m_nTo = NextNode( state.m_nFrom );
				state.m_flAlong = 0.0;
				FireOutput( state.m_nFrom, "OnTeleport", t );
				m_bPlacementsDirty = true;
			}
			else
				return false;
			if ( state.m_flTrainSpeed != 0.0 )
				ent.m_flLastSpeed = state.m_flTrainSpeed;
			return true;
		}
		case Kind_t::KIND_PATH_TRACK:
			if ( szInput == "enablepath" || szInput == "disablepath" || szInput == "togglepath" )
			{
				ent.m_bDisabled = szInput == "togglepath" ? !ent.m_bDisabled : szInput == "disablepath";
				return true;
			}
			if ( szInput == "enablealternatepath" || szInput == "disablealternatepath" || szInput == "togglealternatepath" )
			{
				ent.m_bAltPath = szInput == "togglealternatepath" ? !ent.m_bAltPath : szInput == "enablealternatepath";
				return true;
			}
			return false;
		case Kind_t::KIND_FUNC_BREAKABLE:
			if ( szInput == "break" )
			{
				Break( t, nActivator );
				return true;
			}
			if ( szInput == "sethealth" || szInput == "addhealth" || szInput == "removehealth" )
			{
				ent.m_flHealth = szInput == "sethealth" ? flValue : ent.m_flHealth + ( szInput == "addhealth" ? flValue : -flValue );
				if ( ent.m_flHealth <= 0.0 )
					Break( t, nActivator );
				return true;
			}
			return false;
		case Kind_t::KIND_FUNC_BRUSH:
		case Kind_t::KIND_FUNC_WALL_TOGGLE:
			if ( szInput == "enable" || szInput == "disable" || szInput == "toggle" )
			{
				enableDisable();
				ent.m_bHidden = ent.m_bDisabled;
				// Solidity: 0 goes with being shown, 1 never solid, 2 always solid.
				const int nSolidity = ent.m_nKind == Kind_t::KIND_FUNC_BRUSH ? static_cast<int>( Num( t, "Solidity", 0.0 ) ) : 0;
				ent.m_bNonSolid = nSolidity == 1 || ( nSolidity == 0 && ent.m_bDisabled );
				m_Logic.m_nHiddenGeneration++;
				m_bShapesDirty = true;
				return true;
			}
			return false;
		case Kind_t::KIND_GAME_TEXT:
			if ( szInput == "display" )
			{
				Event( LogicEventKind_t::LOGIC_EVENT_MESSAGE, t );
				return true;
			}
			if ( szInput == "settext" )
			{
				ent.m_Keys[ "message" ] = std::string{ szParameter };
				return true;
			}
			return false;
		case Kind_t::KIND_AMBIENT_GENERIC:
			if ( szInput == "playsound" || szInput == "fadein" )
			{
				ent.m_bPlaying = true;
				Event( LogicEventKind_t::LOGIC_EVENT_SOUND_START, t );
				return true;
			}
			if ( szInput == "stopsound" || szInput == "fadeout" )
			{
				ent.m_bPlaying = false;
				Event( LogicEventKind_t::LOGIC_EVENT_SOUND_STOP, t );
				return true;
			}
			if ( szInput == "togglesound" )
			{
				// A sound that isn't looped plays again; a looped one goes on or off.
				ent.m_bPlaying = ( ent.m_nFlags & 32 ) ? true : !ent.m_bPlaying;
				Event( ent.m_bPlaying ? LogicEventKind_t::LOGIC_EVENT_SOUND_START : LogicEventKind_t::LOGIC_EVENT_SOUND_STOP, t );
				return true;
			}
			if ( szInput == "volume" || szInput == "pitch" )
			{
				ent.m_Keys[ szInput == "volume" ? "health" : "pitch" ] = std::string{ szParameter };
				Event( LogicEventKind_t::LOGIC_EVENT_SOUND_CHANGE, t );
				return true;
			}
			return false;
		case Kind_t::KIND_ENV_SPRITE:
			if ( szInput == "showsprite" || szInput == "hidesprite" || szInput == "togglesprite" )
			{
				ent.m_bHidden = szInput == "togglesprite" ? !ent.m_bHidden : szInput == "hidesprite";
				m_Logic.m_nHiddenGeneration++;
				return true;
			}
			return false;
		case Kind_t::KIND_PARTICLE_SYSTEM:
			if ( szInput == "start" )
			{
				ent.m_bHidden = false;
				Event( LogicEventKind_t::LOGIC_EVENT_PARTICLES_START, t );
				m_Logic.m_nHiddenGeneration++;
				return true;
			}
			if ( szInput == "stop" || szInput == "stopplayendcap" || szInput == "destroyimmediately" )
			{
				ent.m_bHidden = true;
				Event( LogicEventKind_t::LOGIC_EVENT_PARTICLES_STOP, t );
				m_Logic.m_nHiddenGeneration++;
				return true;
			}
			return false;
		case Kind_t::KIND_POINT_TELEPORT:
			if ( szInput == "teleport" )
			{
				const std::string szTarget = GetValue( t, "target" );
				for ( const int nTarget : Resolve( szTarget, nActivator, t, t ) )
				{
					if ( nTarget == ACTIVATOR_PLAYER )
						Teleport( ent.m_Origin, ent.m_Angles, false );
					else
					{
						// An entity is moved to stand where the point_teleport does.
						Ent_t &moved = m_Ents[ static_cast<std::size_t>( nTarget ) ];
						moved.m_Own = Transform_t::Translation( Subtract( ent.m_Origin, moved.m_Origin ) );
						if ( const auto at = std::ranges::lower_bound( m_Placeable, static_cast<std::size_t>( nTarget ) ); at == m_Placeable.end() || *at != static_cast<std::size_t>( nTarget ) )
							m_Placeable.insert( at, static_cast<std::size_t>( nTarget ) );
						m_bPlacementsDirty = true;
						Log( Describe( nTarget ) + " teleported to " + Describe( t ) );
					}
				}
				return true;
			}
			return false;
		case Kind_t::KIND_COMMAND:
			if ( szInput == "command" )
			{
				Log( Describe( t ) + " would run \"" + std::string{ szParameter } + "\" (not run in the preview)" );
				return true;
			}
			return false;
		case Kind_t::KIND_LOGIC_AUTO:
		case Kind_t::KIND_NONE: return false;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: The player (or a Use input) uses a door or button: a door shut or shutting opens,
//          an open one shuts only when it would stay open otherwise (Toggle, or no wait); a
//          locked one says so through OnLockedUse.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Activate( int e, int nActivator )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	if ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON )
	{
		Press( e, nActivator, false, false );
		return;
	}
	if ( ent.m_bLocked )
	{
		Log( Describe( e ) + " is locked" );
		FireOutput( e, "OnLockedUse", nActivator );
		return;
	}
	const Move_t nMove = ent.m_State.m_nMove;
	if ( nMove == Move_t::MOVE_CLOSED || nMove == Move_t::MOVE_CLOSING )
		MoveDoor( e, true, nActivator );
	else if ( ( ent.m_nFlags & 32 ) || ent.m_flWait < 0.0 )
		MoveDoor( e, false, nActivator );
}

//-----------------------------------------------------------------------------
// Purpose: A door sets off open or shut (OnOpen, OnClose). A rotating door the player opens
//          swings away from him unless it is one-way.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::MoveDoor( int e, bool bOpen, int nActivator )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	MoverState_t &state = ent.m_State;
	if ( bOpen )
	{
		if ( state.m_nMove == Move_t::MOVE_OPEN || state.m_nMove == Move_t::MOVE_OPENING )
			return;
		if ( ent.m_nKind == Kind_t::KIND_FUNC_DOOR_ROTATING && state.m_nMove == Move_t::MOVE_CLOSED && nActivator == ACTIVATOR_PLAYER && !( ent.m_nFlags & 16 ) && m_pWalk )
		{
			// Of the two ways, the one that carries the door's middle away from the player.
			const Point_t middle = ent.m_World.Apply( ent.m_Bounds.GetCenter() );
			const Point_t away = Subtract( middle, m_pWalk->m_Origin );
			const double flBase = ( ent.m_nFlags & 2 ) ? -1.0 : 1.0;
			const Point_t moved = Subtract( Transform_t::RotationAbout( ent.m_Origin, ent.m_Dir, flBase * 10.0 ).Apply( ent.m_Bounds.GetCenter() ), ent.m_Bounds.GetCenter() );
			ent.m_flSign = Dot( moved, away ) >= 0.0 ? flBase : -flBase;
		}
		state.m_nMove = Move_t::MOVE_OPENING;
		ent.m_flReturnAt = -1.0;
		FireOutput( e, "OnOpen", nActivator );
	}
	else
	{
		if ( state.m_nMove == Move_t::MOVE_CLOSED || state.m_nMove == Move_t::MOVE_CLOSING )
			return;
		state.m_nMove = Move_t::MOVE_CLOSING;
		ent.m_flReturnAt = -1.0;
		FireOutput( e, "OnClose", nActivator );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A button pressed (OnPressed) goes in, and back out after its wait; Toggle ones
//          go in and out by turns; Don't Move ones only fire. PressIn and PressOut move it
//          without a press.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Press( int e, int nActivator, bool bIn, bool bOut )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	MoverState_t &state = ent.m_State;
	const bool bOutward = state.m_nMove == Move_t::MOVE_CLOSED || state.m_nMove == Move_t::MOVE_CLOSING;
	if ( bOut || bIn )
	{
		if ( bOut && !bOutward )
			state.m_nMove = Move_t::MOVE_CLOSING;
		if ( bIn && bOutward )
			state.m_nMove = Move_t::MOVE_OPENING;
		ent.m_flReturnAt = -1.0;
		return;
	}
	if ( ent.m_bLocked )
	{
		Log( Describe( e ) + " is locked" );
		FireOutput( e, "OnUseLocked", nActivator );
		return;
	}
	if ( ent.m_nFlags & 32 )
	{
		FireOutput( e, "OnPressed", nActivator );
		state.m_nMove = bOutward ? Move_t::MOVE_OPENING : Move_t::MOVE_CLOSING;
		ent.m_flReturnAt = -1.0;
		return;
	}
	if ( state.m_nMove != Move_t::MOVE_CLOSED || m_Logic.m_flTime < ent.m_flReadyAt )
		return;
	FireOutput( e, "OnPressed", nActivator );
	if ( ent.m_nFlags & 1 )
	{
		ent.m_flReadyAt = ent.m_flWait < 0.0 ? std::numeric_limits<double>::infinity() : m_Logic.m_flTime + ent.m_flWait;
		return;
	}
	state.m_nMove = Move_t::MOVE_OPENING;
}

//-----------------------------------------------------------------------------
// Purpose: A mover by flSeconds: doors and buttons toward their end (and back once their wait
//          is up), func_movelinear toward its goal, func_rotating round, trains along.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Advance( int e, double flSeconds )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	MoverState_t &state = ent.m_State;
	switch ( ent.m_nKind )
	{
		case Kind_t::KIND_FUNC_ROTATING:
			if ( ent.m_flSpin != 0.0 )
			{
				state.m_flAngle = std::fmod( state.m_flAngle + ent.m_flSpin * flSeconds, 360.0 );
				m_bPlacementsDirty = true;
			}
			return;
		case Kind_t::KIND_FUNC_TRACKTRAIN: TrainAdvance( e, flSeconds ); return;
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING:
		case Kind_t::KIND_FUNC_BUTTON:
		case Kind_t::KIND_FUNC_MOVELINEAR: break;
		default: return;
	}
	if ( state.m_nMove == Move_t::MOVE_OPEN && ent.m_flReturnAt >= 0.0 && m_Logic.m_flTime >= ent.m_flReturnAt )
	{
		ent.m_flReturnAt = -1.0;
		if ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON )
			state.m_nMove = Move_t::MOVE_CLOSING;
		else
			MoveDoor( e, false, ACTIVATOR_NONE );
	}
	if ( state.m_nMove != Move_t::MOVE_OPENING && state.m_nMove != Move_t::MOVE_CLOSING )
		return;
	const double flGoal = ent.m_nKind == Kind_t::KIND_FUNC_MOVELINEAR ? ent.m_flGoal : state.m_nMove == Move_t::MOVE_OPENING ? 1.0
																															 : 0.0;
	const double flStep = ent.m_flSpeed > 0.0 && ent.m_flDistance > 0.0 ? ent.m_flSpeed / ent.m_flDistance * flSeconds : 1.0;
	m_bPlacementsDirty = true;
	if ( flGoal > state.m_flPos )
		state.m_flPos = std::min( flGoal, state.m_flPos + flStep );
	else
		state.m_flPos = std::max( flGoal, state.m_flPos - flStep );
	if ( std::abs( state.m_flPos - flGoal ) < 1e-12 )
		Arrive( e );
}

//-----------------------------------------------------------------------------
// Purpose: A mover at its end: doors fully open (shutting again after their wait unless
//          Toggle or -1) or shut, buttons in (out again after their wait) or out,
//          func_movelinear at an end.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Arrive( int e )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	MoverState_t &state = ent.m_State;
	const bool bOpened = state.m_nMove == Move_t::MOVE_OPENING;
	if ( ent.m_nKind == Kind_t::KIND_FUNC_MOVELINEAR )
	{
		state.m_nMove = state.m_flPos <= 0.0 ? Move_t::MOVE_CLOSED : Move_t::MOVE_OPEN;
		if ( state.m_flPos >= 1.0 )
			FireOutput( e, "OnFullyOpen", ACTIVATOR_NONE );
		else if ( state.m_flPos <= 0.0 )
			FireOutput( e, "OnFullyClosed", ACTIVATOR_NONE );
		return;
	}
	state.m_nMove = bOpened ? Move_t::MOVE_OPEN : Move_t::MOVE_CLOSED;
	const bool bReturns = ent.m_flWait >= 0.0 && !( ent.m_nFlags & 32 );
	if ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON )
	{
		FireOutput( e, bOpened ? "OnIn" : "OnOut", ACTIVATOR_NONE );
		if ( bOpened && bReturns )
			ent.m_flReturnAt = m_Logic.m_flTime + ent.m_flWait;
		return;
	}
	FireOutput( e, bOpened ? "OnFullyOpen" : "OnFullyClosed", ACTIVATOR_NONE );
	if ( bOpened && bReturns )
		ent.m_flReturnAt = m_Logic.m_flTime + ent.m_flWait;
}

//-----------------------------------------------------------------------------
// Purpose: The path_track after a node: its branch when that is taken, else its next; none
//          at a dead end or a disabled node.
//-----------------------------------------------------------------------------
int CMapLogic::Impl_t::NextNode( int nNode ) const
{
	if ( nNode < 0 )
		return -1;
	const Ent_t &node = m_Ents[ static_cast<std::size_t>( nNode ) ];
	const std::string szNext = GetValue( nNode, node.m_bAltPath && !GetValue( nNode, "altpath" ).empty() ? "altpath" : "target" );
	const std::vector<int> found = Resolve( szNext, ACTIVATOR_NONE, nNode, nNode );
	for ( const int n : found )
		if ( n >= 0 && m_Ents[ static_cast<std::size_t>( n ) ].m_nKind == Kind_t::KIND_PATH_TRACK && !m_Ents[ static_cast<std::size_t>( n ) ].m_bDisabled )
			return n;
	return -1;
}

//-----------------------------------------------------------------------------
// Purpose: The path_track whose next is this one (a train backing up).
//-----------------------------------------------------------------------------
int CMapLogic::Impl_t::PreviousNode( int nNode ) const
{
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
		if ( m_Ents[ i ].m_nKind == Kind_t::KIND_PATH_TRACK && !m_Ents[ i ].m_bKilled && !m_Ents[ i ].m_bDisabled && NextNode( static_cast<int>( i ) ) == nNode )
			return static_cast<int>( i );
	return -1;
}

//-----------------------------------------------------------------------------
// Purpose: Where a path_track stands now (it may ride something itself).
//-----------------------------------------------------------------------------
Point_t CMapLogic::Impl_t::NodePoint( int nNode ) const
{
	const Ent_t &node = m_Ents[ static_cast<std::size_t>( nNode ) ];
	return node.m_World.Apply( node.m_Origin );
}

//-----------------------------------------------------------------------------
// Purpose: A train runs along its path at its speed (backwards when below zero), firing each
//          path_track's OnPass as it reaches it, taking its new speed, stopping where one
//          disables trains or the path ends.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::TrainAdvance( int e, double flSeconds )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	MoverState_t &state = ent.m_State;
	if ( state.m_flTrainSpeed == 0.0 || state.m_nFrom < 0 )
		return;
	m_bPlacementsDirty = true;
	double flLeft = std::abs( state.m_flTrainSpeed ) * flSeconds;
	for ( int nGuard = 0; flLeft > 0.0 && nGuard < 64; nGuard++ )
	{
		if ( state.m_nTo < 0 )
		{
			state.m_flTrainSpeed = 0.0;
			return;
		}
		const double flSegment = Length( Subtract( NodePoint( state.m_nTo ), NodePoint( state.m_nFrom ) ) );
		const auto reach = [ & ]( int nNode ) {
			FireOutput( nNode, "OnPass", e );
			const Ent_t &node = m_Ents[ static_cast<std::size_t>( nNode ) ];
			if ( const double flNew = Num( nNode, "speed", 0.0 ); flNew > 0.0 )
				state.m_flTrainSpeed = std::copysign( std::min( flNew, ent.m_flTrainMax ), state.m_flTrainSpeed );
			if ( node.m_nFlags & 8 )
			{
				ent.m_flLastSpeed = state.m_flTrainSpeed;
				state.m_flTrainSpeed = 0.0;
			}
		};
		if ( state.m_flTrainSpeed > 0.0 )
		{
			if ( state.m_flAlong + flLeft < flSegment )
			{
				state.m_flAlong += flLeft;
				return;
			}
			flLeft -= flSegment - state.m_flAlong;
			state.m_nFrom = state.m_nTo;
			state.m_nTo = NextNode( state.m_nFrom );
			state.m_flAlong = 0.0;
			reach( state.m_nFrom );
		}
		else
		{
			if ( state.m_flAlong - flLeft > 0.0 )
			{
				state.m_flAlong -= flLeft;
				return;
			}
			flLeft -= state.m_flAlong;
			const int nPrevious = PreviousNode( state.m_nFrom );
			reach( state.m_nFrom );
			if ( nPrevious < 0 )
			{
				state.m_flAlong = 0.0;
				state.m_flTrainSpeed = 0.0;
				return;
			}
			state.m_nTo = state.m_nFrom;
			state.m_nFrom = nPrevious;
			state.m_flAlong = Length( Subtract( NodePoint( state.m_nTo ), NodePoint( state.m_nFrom ) ) );
		}
		if ( state.m_flTrainSpeed == 0.0 )
			return;
	}
}

//-----------------------------------------------------------------------------
// Purpose: A mover's own place against where it was read: slid along its direction, turned
//          about its origin, or (a train) standing its height over its path, facing along it
//          unless its orientation is fixed.
//-----------------------------------------------------------------------------
Transform_t CMapLogic::Impl_t::OwnTransform( int e ) const
{
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	const MoverState_t &state = ent.m_State;
	const bool bTurns = ent.m_nKind == Kind_t::KIND_FUNC_DOOR_ROTATING || ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON && ent.m_szClass == "func_rot_button" );
	switch ( ent.m_nKind )
	{
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING:
		case Kind_t::KIND_FUNC_BUTTON:
		case Kind_t::KIND_FUNC_MOVELINEAR:
			if ( bTurns )
				return Transform_t::RotationAbout( ent.m_Origin, ent.m_Dir, ent.m_flSign * state.m_flPos * ent.m_flDistance );
			return Transform_t::Translation( Scale( ent.m_Dir, state.m_flPos * ent.m_flDistance ) );
		case Kind_t::KIND_FUNC_ROTATING: return Transform_t::RotationAbout( ent.m_Origin, ent.m_Dir, state.m_flAngle );
		case Kind_t::KIND_FUNC_TRACKTRAIN:
		{
			if ( state.m_nFrom < 0 )
				return ent.m_Own;
			const Point_t from = NodePoint( state.m_nFrom );
			Point_t at = from;
			Point_t heading = ForwardOf( ent.m_Angles );
			if ( state.m_nTo >= 0 )
			{
				const Point_t to = NodePoint( state.m_nTo );
				const double flSegment = Length( Subtract( to, from ) );
				if ( flSegment > 1e-9 )
				{
					at = Add( from, Scale( Subtract( to, from ), std::clamp( state.m_flAlong / flSegment, 0.0, 1.0 ) ) );
					heading = Subtract( to, from );
				}
			}
			const Point_t offset = Subtract( Add( at, Point_t{ 0, 0, Num( e, "height", TRAIN_HEIGHT ) } ), ent.m_Origin );
			const bool bFixed = ( ent.m_nFlags & 16 ) || GetValue( e, "orientationtype" ) == "0";
			if ( bFixed || std::hypot( heading[ 0 ], heading[ 1 ] ) < 1e-9 )
				return Transform_t::Translation( offset );
			const double flYaw = std::atan2( heading[ 1 ], heading[ 0 ] ) * 180.0 / std::numbers::pi;
			return Transform_t::Translation( offset ) * Transform_t::RotationAbout( ent.m_Origin, { 0, 0, 1 }, flYaw - ent.m_Angles[ 1 ] );
		}
		default: return ent.m_Own;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Every entity's place from its own and its parents' (a child rides its parent);
//          the placements list and the moving shapes follow when any changed.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::UpdatePlacements()
{
	m_bPlacementsDirty = false;
	for ( const std::size_t i : m_Placeable )
		if ( IsMoverKind( m_Ents[ i ].m_nKind ) )
			m_Ents[ i ].m_Own = OwnTransform( static_cast<int>( i ) );
	// Parents before children: each placed once, up its chain (a chain that loops, or runs
	// absurdly deep, stops where it is).
	std::ranges::fill( m_PlacedMark, 0 );
	bool bChanged = false;
	const auto settle = [ & ]( std::size_t i, const Transform_t &t ) {
		Ent_t &ent = m_Ents[ i ];
		m_PlacedMark[ i ] = 1;
		if ( SameTransform( t, ent.m_World ) )
			return;
		if ( !m_MovedMark[ i ] )
		{
			m_MovedMark[ i ] = 1;
			m_Moved.emplace_back( i, ent.m_World );
		}
		ent.m_World = t;
		bChanged = true;
		if ( !t.IsIdentity() )
			ent.m_bPlaced = true;
	};
	std::vector<std::size_t> chain;
	for ( const std::size_t nFirst : m_Placeable )
	{
		if ( m_PlacedMark[ nFirst ] )
			continue;
		chain.clear();
		for ( std::size_t i = nFirst; chain.size() < 32; )
		{
			chain.push_back( i );
			const int nParent = m_Ents[ i ].m_nParent;
			if ( nParent < 0 || m_PlacedMark[ static_cast<std::size_t>( nParent ) ] || std::ranges::find( chain, static_cast<std::size_t>( nParent ) ) != chain.end() )
				break;
			i = static_cast<std::size_t>( nParent );
		}
		// From the top down: the top rides a parent placed before (none when the chain looped or
		// was cut), each below it the one above.
		for ( auto it = chain.rbegin(); it != chain.rend(); ++it )
		{
			const Ent_t &ent = m_Ents[ *it ];
			int nParent = -1;
			if ( it != chain.rbegin() )
				nParent = static_cast<int>( *std::prev( it ) );
			else if ( ent.m_nParent >= 0 && m_PlacedMark[ static_cast<std::size_t>( ent.m_nParent ) ] )
				nParent = ent.m_nParent;
			settle( *it, nParent >= 0 ? m_Ents[ static_cast<std::size_t>( nParent ) ].m_World * ent.m_Own : ent.m_Own );
		}
	}
	if ( !bChanged )
		return;
	m_Logic.m_Placements.clear();
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
		if ( m_Ents[ i ].m_bPlaced )
			m_Logic.m_Placements.emplace_back( i, m_Ents[ i ].m_World );
	m_Logic.m_nPlacementGeneration++;
	m_bShapesDirty = true;
}

//-----------------------------------------------------------------------------
// Purpose: A math_counter's new value, kept within its limits (none when both are 0);
//          OutValue, and OnHitMax/OnHitMin when it reaches a limit, OnChangedFrom... when it
//          leaves one.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::SetCounter( int e, double flValue, bool bFire, int nActivator )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	const bool bLimited = !( ent.m_flMin == 0.0 && ent.m_flMax == 0.0 );
	if ( bLimited )
		flValue = std::clamp( flValue, std::min( ent.m_flMin, ent.m_flMax ), std::max( ent.m_flMin, ent.m_flMax ) );
	ent.m_flValue = flValue;
	if ( bFire )
		FireOutput( e, "OutValue", nActivator, Shown( flValue ) );
	if ( !bLimited )
		return;
	const bool bAtMax = flValue >= ent.m_flMax;
	const bool bAtMin = flValue <= ent.m_flMin;
	if ( bFire )
	{
		if ( bAtMax && !ent.m_bAtMax )
			FireOutput( e, "OnHitMax", nActivator );
		if ( bAtMin && !ent.m_bAtMin )
			FireOutput( e, "OnHitMin", nActivator );
		if ( !bAtMax && ent.m_bAtMax )
			FireOutput( e, "OnChangedFromMax", nActivator );
		if ( !bAtMin && ent.m_bAtMin )
			FireOutput( e, "OnChangedFromMin", nActivator );
	}
	ent.m_bAtMax = bAtMax;
	ent.m_bAtMin = bAtMin;
}

//-----------------------------------------------------------------------------
// Purpose: OnTimer, or for an oscillator OnTimerHigh and OnTimerLow by turns (high first).
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::TimerFire( int e )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	if ( ent.m_nFlags & 1 )
	{
		ent.m_bHigh = !ent.m_bHigh;
		FireOutput( e, ent.m_bHigh ? "OnTimerHigh" : "OnTimerLow", ACTIVATOR_NONE );
	}
	else
		FireOutput( e, "OnTimer", ACTIVATOR_NONE );
}

//-----------------------------------------------------------------------------
// Purpose: The time to the next fire: its refire time, or a random one between its bounds.
//-----------------------------------------------------------------------------
double CMapLogic::Impl_t::TimerInterval( int e )
{
	double flInterval = Num( e, "RefireTime", 0.0 );
	if ( Num( e, "UseRandomTime", 0.0 ) != 0.0 )
	{
		const double flLow = Num( e, "LowerRandomBound", 0.0 );
		const double flHigh = std::max( flLow, Num( e, "UpperRandomBound", flLow ) );
		flInterval = std::uniform_real_distribution<double>{ flLow, std::nextafter( flHigh, std::numeric_limits<double>::max() ) }( m_Random );
	}
	return std::max( flInterval, MIN_TIMER_INTERVAL );
}

//-----------------------------------------------------------------------------
// Purpose: logic_compare's outputs for its value against the compare value, the value passed.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Compare( int e, int nActivator )
{
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	const std::string szValue = Shown( ent.m_flValue );
	if ( ent.m_flValue < ent.m_flCompare )
		FireOutput( e, "OnLessThan", nActivator, szValue );
	else if ( ent.m_flValue > ent.m_flCompare )
		FireOutput( e, "OnGreaterThan", nActivator, szValue );
	else
		FireOutput( e, "OnEqualTo", nActivator, szValue );
	if ( ent.m_flValue != ent.m_flCompare )
		FireOutput( e, "OnNotEqualTo", nActivator, szValue );
}

//-----------------------------------------------------------------------------
// Purpose: A func_breakable breaks (OnBreak) and is gone.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Break( int e, int nActivator )
{
	Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	if ( ent.m_bKilled )
		return;
	Log( Describe( e ) + " breaks" );
	FireOutput( e, "OnBreak", nActivator );
	ent.m_bKilled = true;
	m_Logic.m_nHiddenGeneration++;
	m_bShapesDirty = true;
}

//-----------------------------------------------------------------------------
// Purpose: One of an entity's solids where it is now.
//-----------------------------------------------------------------------------
Convex_t CMapLogic::Impl_t::PlacedConvex( int e, std::size_t nSolid ) const
{
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	if ( ent.m_World.IsIdentity() )
		return ent.m_Convexes[ nSolid ];
	return ConvexOf( m_Scene.m_Solids[ ent.m_Solids[ nSolid ] ], ent.m_World );
}

//-----------------------------------------------------------------------------
// Purpose: Whether the player bumps into the entity now: not gone, not switched off, not one
//          its flags make passable (a door's Non-solid or Passable, func_movelinear's,
//          func_rotating's and func_rot_button's Not Solid, a train's Passable).
//-----------------------------------------------------------------------------
bool CMapLogic::Impl_t::IsSolidNow( int e ) const
{
	const Ent_t &ent = m_Ents[ static_cast<std::size_t>( e ) ];
	if ( !ent.m_bExists || ent.m_bKilled || ent.m_bNonSolid || ent.m_Solids.empty() )
		return false;
	switch ( ent.m_nKind )
	{
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING: return !( ent.m_nFlags & ( 4 | 8 ) );
		case Kind_t::KIND_FUNC_MOVELINEAR:
		case Kind_t::KIND_FUNC_TRACKTRAIN: return !( ent.m_nFlags & 8 );
		case Kind_t::KIND_FUNC_ROTATING: return !( ent.m_nFlags & 64 );
		case Kind_t::KIND_FUNC_BUTTON: return !( ent.m_szClass == "func_rot_button" && ( ent.m_nFlags & 1 ) );
		default: return true;
	}
}

//-----------------------------------------------------------------------------
// Purpose: The player stands somewhere else (and faces another way, unless kept).
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Teleport( Point_t feet, std::optional<std::array<double, 3>> angles, bool bKeepVelocity )
{
	if ( !m_pWalk )
		return;
	m_pWalk->m_Origin = feet;
	m_pWalk->m_Previous = feet;
	m_pWalk->m_bOnGround = false;
	if ( !bKeepVelocity )
		m_pWalk->m_Velocity = {};
	if ( angles )
	{
		LogicEvent_t event;
		event.m_nKind = LogicEventKind_t::LOGIC_EVENT_VIEW;
		event.m_Angles = *angles;
		m_Events.push_back( event );
	}
	Log( "The player is teleported to " + Shown( feet[ 0 ] ) + " " + Shown( feet[ 1 ] ) + " " + Shown( feet[ 2 ] ) );
}

//-----------------------------------------------------------------------------
// Purpose: The player loses health; at none he dies and stands again where players start,
//          healed.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Hurt( double flAmount, const std::string &szCause )
{
	if ( flAmount <= 0.0 )
		return;
	m_Logic.m_flHealth -= flAmount;
	LogicEvent_t event;
	event.m_nKind = LogicEventKind_t::LOGIC_EVENT_HURT;
	event.m_flAmount = flAmount;
	event.m_szText = szCause;
	m_Events.push_back( event );
	Log( "The player takes " + Shown( flAmount ) + " damage (" + szCause + ")" );
	if ( m_Logic.m_flHealth > 0.0 )
		return;
	event.m_nKind = LogicEventKind_t::LOGIC_EVENT_DIED;
	m_Events.push_back( event );
	Log( "The player dies (" + szCause + ") and stands again at the start", true );
	m_Logic.m_flHealth = 100.0;
	Teleport( m_Logic.m_SpawnPoint, m_Logic.m_SpawnAngles, false );
}

//-----------------------------------------------------------------------------
// Purpose: The player's box against every trigger (Clients or Everything ticked), firing
//          their touch outputs as he comes and goes; touch-opened doors, touch-activated
//          buttons and breakables that break on touch.
//-----------------------------------------------------------------------------
void CMapLogic::Impl_t::Touch( double flSeconds )
{
	(void)flSeconds;
	if ( !m_pWalk || !m_pRules )
		return;
	const Point_t lo = Add( m_pWalk->m_Origin, HullMins( *m_pRules ) );
	const Point_t hi = Add( m_pWalk->m_Origin, HullMaxs( *m_pRules, m_pWalk->m_bDucked ) );
	const Point_t loNear = Subtract( lo, Point_t{ TOUCH_MARGIN, TOUCH_MARGIN, TOUCH_MARGIN } );
	const Point_t hiNear = Add( hi, Point_t{ TOUCH_MARGIN, TOUCH_MARGIN, TOUCH_MARGIN } );
	const double flNow = m_Logic.m_flTime;
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
	{
		Ent_t &ent = m_Ents[ i ];
		const int e = static_cast<int>( i );
		if ( !ent.m_bExists || ent.m_bKilled || ent.m_Solids.empty() )
			continue;
		const bool bTrigger = IsTriggerKind( ent.m_nKind );
		const bool bDoor = ( ent.m_nKind == Kind_t::KIND_FUNC_DOOR || ent.m_nKind == Kind_t::KIND_FUNC_DOOR_ROTATING ) && ( ent.m_nFlags & 1024 );
		const bool bButton = ent.m_nKind == Kind_t::KIND_FUNC_BUTTON && ( ent.m_nFlags & 256 );
		const bool bBreakable = ent.m_nKind == Kind_t::KIND_FUNC_BREAKABLE && ( ent.m_nFlags & 2 );
		if ( !bTrigger && !bDoor && !bButton && !bBreakable )
			continue;
		const bool bClients = !bTrigger || ( ent.m_nFlags & ( 1 | 64 ) );
		bool bTouching = false;
		if ( bClients && !ent.m_bDisabled )
		{
			const Point_t &boxLo = bTrigger ? lo : loNear;
			const Point_t &boxHi = bTrigger ? hi : hiNear;
			Box_t near = ent.m_Bounds;
			if ( !ent.m_World.IsIdentity() )
			{
				near = {};
				for ( std::size_t s = 0; s < ent.m_Solids.size(); s++ )
					near.Add( PlacedConvex( e, s ).m_Bounds );
			}
			bool bOverlap = true;
			for ( int a = 0; a < 3; a++ )
				bOverlap = bOverlap && near.m_Mins[ a ] <= boxHi[ a ] && near.m_Maxs[ a ] >= boxLo[ a ];
			for ( std::size_t s = 0; bOverlap && s < ent.m_Solids.size() && !bTouching; s++ )
				bTouching = BoxTouches( PlacedConvex( e, s ), boxLo, boxHi );
		}
		const bool bStarted = bTouching && !ent.m_bTouching;
		const bool bEnded = !bTouching && ent.m_bTouching;
		ent.m_bTouching = bTouching;
		if ( !bTrigger )
		{
			if ( !bStarted )
				continue;
			if ( bDoor && ent.m_State.m_nMove == Move_t::MOVE_CLOSED )
				Activate( e, ACTIVATOR_PLAYER );
			else if ( bButton )
				Press( e, ACTIVATOR_PLAYER, false, false );
			else if ( bBreakable )
				Break( e, ACTIVATOR_PLAYER );
			continue;
		}
		if ( bStarted && !GetValue( e, "filtername" ).empty() )
			SayOnce( "filter." + std::to_string( i ), Describe( e ) + "'s filter " + GetValue( e, "filtername" ) + " isn't checked: the player passes it" );
		if ( bStarted )
		{
			FireOutput( e, "OnStartTouch", ACTIVATOR_PLAYER );
			FireOutput( e, "OnStartTouchAll", ACTIVATOR_PLAYER );
			ent.m_flHurtAt = flNow;
		}
		if ( bEnded )
		{
			FireOutput( e, "OnEndTouch", ACTIVATOR_PLAYER );
			FireOutput( e, "OnEndTouchAll", ACTIVATOR_PLAYER );
		}
		if ( !bTouching )
			continue;
		switch ( ent.m_nKind )
		{
			case Kind_t::KIND_TRIGGER_MULTIPLE:
			case Kind_t::KIND_TRIGGER_ONCE:
				if ( flNow < ent.m_flReadyAt )
					break;
				FireOutput( e, "OnTrigger", ACTIVATOR_PLAYER );
				// A wait above 0 lets it fire again after that long; at 0 or below, and
				// trigger_once always, it removes itself (the SDK's trigger_multiple does).
				if ( ent.m_nKind == Kind_t::KIND_TRIGGER_MULTIPLE && Num( e, "wait", 1.0 ) > 0.0 )
					ent.m_flReadyAt = flNow + Num( e, "wait", 1.0 );
				else
					Kill( e, false );
				break;
			case Kind_t::KIND_TRIGGER_TELEPORT:
			{
				const std::vector<int> destinations = Resolve( GetValue( e, "target" ), ACTIVATOR_PLAYER, e, e );
				if ( destinations.empty() || destinations.front() < 0 )
				{
					SayOnce( "teleport." + std::to_string( i ), Describe( e ) + " has no destination named " + GetValue( e, "target" ), true );
					break;
				}
				const Ent_t &destination = m_Ents[ static_cast<std::size_t>( destinations.front() ) ];
				const Point_t to = destination.m_World.Apply( destination.m_Origin );
				const std::vector<int> landmarks = Resolve( GetValue( e, "landmark" ), ACTIVATOR_PLAYER, e, e );
				if ( !landmarks.empty() && landmarks.front() >= 0 )
				{
					// Through a landmark the player keeps his place beside it, his speed and
					// his view.
					const Ent_t &landmark = m_Ents[ static_cast<std::size_t>( landmarks.front() ) ];
					Teleport( Add( to, Subtract( m_pWalk->m_Origin, landmark.m_World.Apply( landmark.m_Origin ) ) ), std::nullopt, true );
				}
				else
					Teleport( to, ( ent.m_nFlags & 32 ) ? std::nullopt : std::optional{ destination.m_Angles }, false );
				ent.m_bTouching = false;
				return; // the box is elsewhere now: the rest touch at the next step
			}
			case Kind_t::KIND_TRIGGER_PUSH:
			{
				// The push speed along its direction at least (the game adds it as a base
				// velocity, which comes to about this); one pushing up lifts the player off.
				const Point_t dir = Normalized( ForwardOf( AnglesFrom( GetValue( e, "pushdir" ) ) ) );
				const double flSpeed = Num( e, "speed", 40.0 );
				const double flAlong = Dot( m_pWalk->m_Velocity, dir );
				if ( flAlong < flSpeed )
					m_pWalk->m_Velocity = Add( m_pWalk->m_Velocity, Scale( dir, flSpeed - flAlong ) );
				if ( dir[ 2 ] > 0.0 )
					m_pWalk->m_bOnGround = false;
				if ( ent.m_nFlags & 128 )
					ent.m_bDisabled = true;
				break;
			}
			case Kind_t::KIND_TRIGGER_HURT:
				while ( flNow >= ent.m_flHurtAt )
				{
					Hurt( Num( e, "damage", 10.0 ) * HURT_INTERVAL, Describe( e ) );
					FireOutput( e, "OnHurtPlayer", ACTIVATOR_PLAYER );
					ent.m_flHurtAt = std::max( ent.m_flHurtAt + HURT_INTERVAL, flNow - HURT_INTERVAL );
					if ( !ent.m_bTouching )
						break;
				}
				break;
			default: break;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: The nearest entity along the view that the player can use (or shoot) within
//          reach, and nothing of the world in front of it; -1 for none.
//-----------------------------------------------------------------------------
int CMapLogic::Impl_t::UsableAt( Point_t eye, Point_t forward, double flReach, const CWalkWorld &world, bool bShot ) const
{
	forward = Normalized( forward );
	int nBest = -1;
	double flBest = flReach;
	for ( std::size_t i = 0; i < m_Ents.size(); i++ )
	{
		const Ent_t &ent = m_Ents[ i ];
		if ( !ent.m_bExists || ent.m_bKilled || ent.m_Solids.empty() )
			continue;
		bool bWanted = false;
		if ( bShot )
			bWanted = ( ent.m_nKind == Kind_t::KIND_FUNC_BREAKABLE && !( ent.m_nFlags & 1 ) ) || ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON && ( ent.m_nFlags & 512 ) );
		else
			bWanted = ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON && ( ent.m_nFlags & 1024 ) ) || ( ( ent.m_nKind == Kind_t::KIND_FUNC_DOOR || ent.m_nKind == Kind_t::KIND_FUNC_DOOR_ROTATING ) && ( ent.m_nFlags & 256 ) );
		if ( !bWanted )
			continue;
		for ( std::size_t s = 0; s < ent.m_Solids.size(); s++ )
			if ( const std::optional<double> at = RayEnters( PlacedConvex( static_cast<int>( i ), s ), eye, forward, flReach ); at && *at < flBest )
			{
				flBest = *at;
				nBest = static_cast<int>( i );
			}
	}
	if ( nBest < 0 )
		return -1;
	const HullTrace_t trace = world.Trace( eye, Add( eye, Scale( forward, flReach ) ), {}, {} );
	if ( trace.m_flFraction < 1.0 && trace.m_nTag != nBest && trace.m_flFraction * flReach < flBest - 1.0 )
		return -1;
	return nBest;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapLogic::CMapLogic( std::shared_ptr<const CScene> pScene )
	: m_pScene( std::move( pScene ) )
{
	m_pImpl = std::make_unique<Impl_t>( *this, *m_pScene );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapLogic::~CMapLogic() = default;

//-----------------------------------------------------------------------------
// Purpose: Each class's state from its keys (their defaults the FGD's), then what fires as
//          the map spawns.
//-----------------------------------------------------------------------------
void CMapLogic::Start( const WalkState_t &walk )
{
	Impl_t &impl = *m_pImpl;
	impl.m_WalkStart = walk.m_Origin;
	impl.m_nLandings = walk.m_nLandings;
	m_SpawnPoint = walk.m_Origin;
	static constexpr std::array<std::string_view, 5> SPAWNS = { "info_player_start", "info_player_counterterrorist", "info_player_terrorist", "info_player_deathmatch", "info_player_teamspawn" };
	for ( const std::string_view szSpawn : SPAWNS )
	{
		const auto found = std::ranges::find( impl.m_Ents, szSpawn, &Ent_t::m_szClass );
		if ( found != impl.m_Ents.end() )
		{
			m_SpawnPoint = found->m_Origin;
			m_SpawnAngles = found->m_Angles;
			m_bSpawnFound = true;
			break;
		}
	}
	for ( std::size_t i = 0; i < impl.m_Ents.size(); i++ )
	{
		Ent_t &ent = impl.m_Ents[ i ];
		const int e = static_cast<int>( i );
		if ( !ent.m_bExists )
			continue;
		const bool bStartDisabled = impl.Num( e, "StartDisabled", 0.0 ) != 0.0;
		const Point_t size = ent.m_Bounds.IsEmpty() ? Point_t{} : ent.m_Bounds.GetSize();
		// The axis a rotating brush turns about: up, or x or y by its flags, as its angles
		// turn it.
		const auto axis = [ & ]( std::uint32_t nX, std::uint32_t nY ) {
			const Point_t local = ( ent.m_nFlags & nX ) ? Point_t{ 1, 0, 0 } : ( ent.m_nFlags & nY ) ? Point_t{ 0, 1, 0 }
																									 : Point_t{ 0, 0, 1 };
			return Normalized( Transform_t::FromAngles( {}, ent.m_Angles ).Rotate( local ) );
		};
		switch ( ent.m_nKind )
		{
			case Kind_t::KIND_FUNC_DOOR:
			case Kind_t::KIND_FUNC_DOOR_ROTATING:
				ent.m_flSpeed = impl.Num( e, "speed", 100.0 );
				ent.m_flWait = impl.Num( e, "wait", 4.0 );
				ent.m_bLocked = ( ent.m_nFlags & 2048 ) != 0;
				if ( ent.m_nKind == Kind_t::KIND_FUNC_DOOR )
				{
					ent.m_Dir = MoveDirOf( impl.GetValue( e, "movedir" ) );
					double flTravel = -impl.Num( e, "lip", 0.0 );
					for ( int a = 0; a < 3; a++ )
						flTravel += std::abs( ent.m_Dir[ a ] ) * std::max( 0.0, size[ a ] - DOOR_TRAVEL_SHORT );
					ent.m_flDistance = std::max( 0.0, flTravel );
				}
				else
				{
					ent.m_flDistance = impl.Num( e, "distance", 90.0 );
					ent.m_Dir = axis( 64, 128 );
					ent.m_flSign = ( ent.m_nFlags & 2 ) ? -1.0 : 1.0;
				}
				if ( impl.Num( e, "spawnpos", 0.0 ) != 0.0 || ( ent.m_nFlags & 1 ) )
				{
					ent.m_State.m_nMove = Move_t::MOVE_OPEN;
					ent.m_State.m_flPos = 1.0;
				}
				break;
			case Kind_t::KIND_FUNC_BUTTON:
				ent.m_flSpeed = impl.Num( e, "speed", 5.0 );
				ent.m_flWait = impl.Num( e, "wait", 3.0 );
				ent.m_bLocked = ( ent.m_nFlags & 2048 ) != 0;
				if ( ent.m_szClass == "func_rot_button" )
				{
					ent.m_flDistance = impl.Num( e, "distance", 90.0 );
					ent.m_Dir = axis( 64, 128 );
					ent.m_flSign = ( ent.m_nFlags & 2 ) ? -1.0 : 1.0;
				}
				else
				{
					// A button goes its whole size along its direction, less its lip.
					ent.m_Dir = MoveDirOf( impl.GetValue( e, "movedir" ) );
					double flTravel = -impl.Num( e, "lip", 0.0 );
					for ( int a = 0; a < 3; a++ )
						flTravel += std::abs( ent.m_Dir[ a ] ) * size[ a ];
					ent.m_flDistance = std::max( 0.0, flTravel );
				}
				break;
			case Kind_t::KIND_FUNC_MOVELINEAR:
				ent.m_Dir = MoveDirOf( impl.GetValue( e, "movedir" ) );
				ent.m_flDistance = impl.Num( e, "movedistance", 100.0 );
				ent.m_flSpeed = impl.Num( e, "speed", 100.0 );
				ent.m_State.m_flPos = ent.m_flGoal = std::clamp( impl.Num( e, "startposition", 0.0 ), 0.0, 1.0 );
				ent.m_State.m_nMove = ent.m_State.m_flPos > 0.0 ? Move_t::MOVE_OPEN : Move_t::MOVE_CLOSED;
				break;
			case Kind_t::KIND_FUNC_ROTATING:
				ent.m_flMaxSpeed = impl.Num( e, "maxspeed", 100.0 );
				ent.m_Dir = axis( 4, 8 );
				if ( ent.m_nFlags & 1 )
					ent.m_flSpin = ( ( ent.m_nFlags & 2 ) ? -1.0 : 1.0 ) * ent.m_flMaxSpeed;
				break;
			case Kind_t::KIND_FUNC_TRACKTRAIN:
			{
				ent.m_flTrainMax = std::max( 0.0, impl.Num( e, "startspeed", 100.0 ) );
				ent.m_State.m_flTrainSpeed = std::clamp( impl.Num( e, "speed", 0.0 ), -ent.m_flTrainMax, ent.m_flTrainMax );
				ent.m_flLastSpeed = ent.m_State.m_flTrainSpeed;
				const std::vector<int> first = impl.Resolve( impl.GetValue( e, "target" ), ACTIVATOR_NONE, e, e );
				if ( !first.empty() && first.front() >= 0 && impl.m_Ents[ static_cast<std::size_t>( first.front() ) ].m_nKind == Kind_t::KIND_PATH_TRACK )
				{
					ent.m_State.m_nFrom = first.front();
					ent.m_State.m_nTo = impl.NextNode( first.front() );
				}
				else if ( !impl.GetValue( e, "target" ).empty() )
					impl.Log( impl.Describe( e ) + "'s first stop " + impl.GetValue( e, "target" ) + " is no path_track", true );
				break;
			}
			case Kind_t::KIND_PATH_TRACK: ent.m_bDisabled = ( ent.m_nFlags & 1 ) != 0; break;
			case Kind_t::KIND_FUNC_BREAKABLE: ent.m_flHealth = impl.Num( e, "health", 1.0 ); break;
			case Kind_t::KIND_FUNC_BRUSH:
				ent.m_bDisabled = ent.m_bHidden = bStartDisabled;
				ent.m_bNonSolid = impl.Num( e, "Solidity", 0.0 ) == 1.0 || ( impl.Num( e, "Solidity", 0.0 ) == 0.0 && bStartDisabled );
				break;
			case Kind_t::KIND_FUNC_WALL_TOGGLE: ent.m_bDisabled = ent.m_bHidden = ent.m_bNonSolid = ( ent.m_nFlags & 1 ) != 0; break;
			case Kind_t::KIND_LOGIC_TIMER:
				ent.m_bDisabled = bStartDisabled;
				if ( !ent.m_bDisabled )
					ent.m_flTimerAt = impl.TimerInterval( e );
				break;
			case Kind_t::KIND_LOGIC_RELAY:
			case Kind_t::KIND_TRIGGER_MULTIPLE:
			case Kind_t::KIND_TRIGGER_ONCE:
			case Kind_t::KIND_TRIGGER_TELEPORT:
			case Kind_t::KIND_TRIGGER_PUSH:
			case Kind_t::KIND_TRIGGER_HURT:
			case Kind_t::KIND_TRIGGER_OTHER: ent.m_bDisabled = bStartDisabled; break;
			case Kind_t::KIND_MATH_COUNTER:
				ent.m_bDisabled = bStartDisabled;
				ent.m_flMin = impl.Num( e, "min", 0.0 );
				ent.m_flMax = impl.Num( e, "max", 0.0 );
				impl.SetCounter( e, impl.Num( e, "startvalue", 0.0 ), false, ACTIVATOR_NONE );
				break;
			case Kind_t::KIND_LOGIC_BRANCH: ent.m_flValue = impl.Num( e, "InitialValue", 0.0 ) != 0.0 ? 1.0 : 0.0; break;
			case Kind_t::KIND_LOGIC_COMPARE:
				ent.m_flValue = impl.Num( e, "InitialValue", 0.0 );
				ent.m_flCompare = impl.Num( e, "CompareValue", 0.0 );
				break;
			case Kind_t::KIND_ENV_SPRITE:
				// A named sprite waits to be shown unless it starts on; an unnamed one is
				// always on, as nothing could show it.
				ent.m_bHidden = !ent.m_szName.empty() && !( ent.m_nFlags & 1 );
				break;
			case Kind_t::KIND_PARTICLE_SYSTEM: ent.m_bHidden = impl.Num( e, "start_active", 0.0 ) == 0.0; break;
			case Kind_t::KIND_AMBIENT_GENERIC:
				ent.m_bPlaying = !( ent.m_nFlags & 16 ) && !impl.GetValue( e, "message" ).empty();
				if ( ent.m_bPlaying )
					impl.Event( LogicEventKind_t::LOGIC_EVENT_SOUND_START, e );
				break;
			default: break;
		}
	}
	m_nHiddenGeneration++;
	impl.UpdatePlacements();
	impl.m_bShapesDirty = true;
	impl.Log( "The map spawns" );
	for ( std::size_t i = 0; i < impl.m_Ents.size(); i++ )
	{
		Ent_t &ent = impl.m_Ents[ i ];
		if ( ent.m_nKind == Kind_t::KIND_LOGIC_RELAY && !ent.m_bKilled )
			impl.FireOutput( static_cast<int>( i ), "OnSpawn", ACTIVATOR_NONE );
		if ( ent.m_nKind == Kind_t::KIND_LOGIC_AUTO && !ent.m_bKilled )
		{
			// A new map starts: each of what the game would fire then.
			for ( const std::string_view szOutput : { "OnMapSpawn", "OnNewGame", "OnMultiNewMap", "OnMultiNewRound" } )
				impl.FireOutput( static_cast<int>( i ), szOutput, ACTIVATOR_NONE );
			if ( ent.m_nFlags & 1 )
				impl.Kill( static_cast<int>( i ), false );
		}
	}
	impl.m_nInputs = 0;
	impl.Service();
}

//-----------------------------------------------------------------------------
// Purpose: A step of the game: inputs due, timers, movers (with the player on or against
//          them), then the triggers he touches and what hurts him.
//-----------------------------------------------------------------------------
void CMapLogic::Step( double flSeconds, CWalkWorld &world, const MovementRules_t &rules, WalkState_t &walk )
{
	Impl_t &impl = *m_pImpl;
	impl.m_pWalk = &walk;
	impl.m_pRules = &rules;
	impl.m_pWorld = &world;
	impl.m_nInputs = 0;
	const Point_t mins = HullMins( rules );
	const Point_t maxs = HullMaxs( rules, walk.m_bDucked );
	if ( impl.m_bShapesDirty )
	{
		world.SetMoving( GetMovingShapes() );
		impl.m_bShapesDirty = false;
	}
	// What he stands on, before anything moves.
	int nGround = -1;
	if ( walk.m_bOnGround )
	{
		const HullTrace_t down = world.Trace( walk.m_Origin, Subtract( walk.m_Origin, Point_t{ 0, 0, 2 } ), mins, maxs );
		if ( down.m_flFraction < 1.0 || down.m_bStartSolid )
			nGround = down.m_nTag;
	}
	m_flTime += std::max( 0.0, flSeconds );
	impl.Service();
	for ( std::size_t i = 0; i < impl.m_Ents.size(); i++ )
	{
		Ent_t &ent = impl.m_Ents[ i ];
		if ( ent.m_nKind != Kind_t::KIND_LOGIC_TIMER || ent.m_bKilled || ent.m_bDisabled || ent.m_flTimerAt < 0.0 )
			continue;
		for ( int nGuard = 0; m_flTime >= ent.m_flTimerAt && nGuard < 100; nGuard++ )
		{
			impl.TimerFire( static_cast<int>( i ) );
			ent.m_flTimerAt += impl.TimerInterval( static_cast<int>( i ) );
		}
		ent.m_flTimerAt = std::max( ent.m_flTimerAt, m_flTime );
	}
	impl.Service();
	// The movers, each kept as it was so one the player blocks can go back; what moves from
	// here on is listed with where it was (UpdatePlacements' m_Moved).
	for ( const auto &[ i, was ] : impl.m_Moved )
		impl.m_MovedMark[ i ] = 0;
	impl.m_Moved.clear();
	std::vector<std::pair<std::size_t, MoverState_t>> before;
	for ( const std::size_t i : impl.m_Placeable )
	{
		Ent_t &ent = impl.m_Ents[ i ];
		if ( !IsMoverKind( ent.m_nKind ) || ent.m_bKilled )
			continue;
		before.emplace_back( i, ent.m_State );
		impl.Advance( static_cast<int>( i ), std::max( 0.0, flSeconds ) );
	}
	impl.Service();
	if ( impl.m_bPlacementsDirty )
		impl.UpdatePlacements();
	if ( impl.m_bShapesDirty )
	{
		world.SetMoving( GetMovingShapes() );
		impl.m_bShapesDirty = false;
	}
	// The player rides what he stands on, and is pushed by what moves into him; where there is
	// no room for him, the mover is held where it was (it is blocked).
	const auto roomAt = [ & ]( Point_t p ) { return !world.Trace( p, p, mins, maxs ).m_bStartSolid; };
	std::vector<int> blocked;
	// In the entities' order, so two movers against him push him the same way each run.
	std::vector<std::pair<std::size_t, Transform_t>> moved = impl.m_Moved;
	std::ranges::sort( moved, {}, &std::pair<std::size_t, Transform_t>::first );
	for ( const auto &[ i, placedBefore ] : moved )
	{
		const int e = static_cast<int>( i );
		Ent_t &ent = impl.m_Ents[ i ];
		if ( ent.m_Solids.empty() || SameTransform( placedBefore, ent.m_World ) || !impl.IsSolidNow( e ) )
			continue;
		const Transform_t delta = ent.m_World * Inverse( placedBefore );
		bool bAgainst = nGround == e;
		if ( !bAgainst )
		{
			const Point_t lo = Add( walk.m_Origin, mins );
			const Point_t hi = Add( walk.m_Origin, maxs );
			for ( std::size_t s = 0; s < ent.m_Solids.size() && !bAgainst; s++ )
				bAgainst = BoxTouches( impl.PlacedConvex( e, s ), lo, hi );
		}
		if ( !bAgainst )
			continue;
		Point_t moved = delta.Apply( walk.m_Origin );
		const Point_t push = Subtract( moved, walk.m_Origin );
		// A hair further, off the surface it moved him by (a box flush with a face counts as
		// inside it).
		if ( Length( push ) > 1e-9 )
			moved = Add( moved, Scale( Normalized( push ), 0.0625 ) );
		if ( nGround == e )
			moved[ 2 ] += 0.0625;
		if ( roomAt( moved ) )
		{
			walk.m_Previous = Add( walk.m_Previous, Subtract( moved, walk.m_Origin ) );
			walk.m_Origin = moved;
			if ( ent.m_bBlocked )
			{
				ent.m_bBlocked = false;
				impl.FireOutput( e, ent.m_State.m_nMove == Move_t::MOVE_CLOSING ? "OnUnblockedClosing" : "OnUnblockedOpening", ACTIVATOR_PLAYER );
			}
		}
		else
			blocked.push_back( e );
	}
	if ( !blocked.empty() )
	{
		for ( const int e : blocked )
		{
			Ent_t &ent = impl.m_Ents[ static_cast<std::size_t>( e ) ];
			const auto found = std::ranges::find( before, static_cast<std::size_t>( e ), &std::pair<std::size_t, MoverState_t>::first );
			if ( found != before.end() )
			{
				const Move_t nMove = ent.m_State.m_nMove;
				ent.m_State = found->second;
				ent.m_State.m_nMove = nMove == Move_t::MOVE_OPEN ? Move_t::MOVE_OPENING : nMove == Move_t::MOVE_CLOSED ? Move_t::MOVE_CLOSING
																													   : nMove;
			}
			if ( !ent.m_bBlocked )
			{
				ent.m_bBlocked = true;
				impl.FireOutput( e, ent.m_State.m_nMove == Move_t::MOVE_CLOSING ? "OnBlockedClosing" : "OnBlockedOpening", ACTIVATOR_PLAYER );
			}
		}
		impl.UpdatePlacements();
		world.SetMoving( GetMovingShapes() );
		impl.m_bShapesDirty = false;
	}
	impl.Touch( flSeconds );
	impl.Service();
	if ( walk.m_nLandings != impl.m_nLandings )
	{
		impl.m_nLandings = walk.m_nLandings;
		if ( walk.m_flLandingDamage >= 1.0 )
			impl.Hurt( walk.m_flLandingDamage, "a fall" );
	}
	if ( impl.m_bPlacementsDirty )
		impl.UpdatePlacements();
	if ( impl.m_bShapesDirty )
	{
		world.SetMoving( GetMovingShapes() );
		impl.m_bShapesDirty = false;
	}
	impl.m_pWalk = nullptr;
	impl.m_pRules = nullptr;
	impl.m_pWorld = nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapLogic::Use( Point_t eye, Point_t forward, const CWalkWorld &world )
{
	Impl_t &impl = *m_pImpl;
	impl.m_nInputs = 0;
	const int e = impl.UsableAt( eye, forward, LOGIC_USE_REACH, world, false );
	if ( e < 0 )
		return false;
	impl.Log( "The player uses " + impl.Describe( e ) );
	impl.Activate( e, ACTIVATOR_PLAYER );
	impl.Service();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapLogic::Shoot( Point_t eye, Point_t forward, const CWalkWorld &world )
{
	Impl_t &impl = *m_pImpl;
	impl.m_nInputs = 0;
	const int e = impl.UsableAt( eye, forward, 8192.0, world, true );
	if ( e < 0 )
		return false;
	Ent_t &ent = impl.m_Ents[ static_cast<std::size_t>( e ) ];
	if ( ent.m_nKind == Kind_t::KIND_FUNC_BUTTON )
	{
		impl.Log( "The player shoots " + impl.Describe( e ) );
		impl.Press( e, ACTIVATOR_PLAYER, false, false );
	}
	else
	{
		ent.m_flHealth -= LOGIC_SHOT_DAMAGE;
		impl.Log( "The player shoots " + impl.Describe( e ) + ( ent.m_flHealth > 0.0 ? ": " + Shown( ent.m_flHealth ) + " health left" : std::string{} ) );
		impl.FireOutput( e, "OnHealthChanged", ACTIVATOR_PLAYER );
		if ( ent.m_flHealth <= 0.0 )
			impl.Break( e, ACTIVATOR_PLAYER );
	}
	impl.Service();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapLogic::Fire( std::string_view szTarget, std::string_view szInput, std::string_view szParameter )
{
	Impl_t &impl = *m_pImpl;
	impl.m_nInputs = 0;
	impl.Queue( m_flTime, std::string{ szTarget }, std::string{ szInput }, std::string{ szParameter }, ACTIVATOR_PLAYER, ACTIVATOR_NONE );
	impl.Service();
	if ( impl.m_bPlacementsDirty )
		impl.UpdatePlacements();
}

//-----------------------------------------------------------------------------
// Purpose: Each solid of what moves or goes, where it is now, tagged with its entity.
//-----------------------------------------------------------------------------
std::vector<WalkShape_t> CMapLogic::GetMovingShapes() const
{
	std::vector<WalkShape_t> shapes;
	const Impl_t &impl = *m_pImpl;
	for ( std::size_t i = 0; i < impl.m_Ents.size(); i++ )
	{
		const Ent_t &ent = impl.m_Ents[ i ];
		if ( ent.m_Solids.empty() || !impl.IsSolidNow( static_cast<int>( i ) ) )
			continue;
		bool bDynamic = false;
		for ( const std::uint32_t nSolid : ent.m_Solids )
			bDynamic = bDynamic || ( nSolid < m_DynamicSolids.size() && m_DynamicSolids[ nSolid ] );
		if ( !bDynamic )
			continue;
		for ( std::size_t s = 0; s < ent.m_Solids.size(); s++ )
		{
			Convex_t convex = impl.PlacedConvex( static_cast<int>( i ), s );
			shapes.push_back( { std::move( convex.m_Planes ), convex.m_Bounds, static_cast<int>( i ) } );
		}
	}
	return shapes;
}

//-----------------------------------------------------------------------------
// Purpose: What the game doesn't draw: gone or switched off now; and, asked, what it never
//          draws. A point entity is drawn when it has a model of its own (not an editor
//          one), a sprite (not an editor icon), or is an overlay, decal, instance or particle
//          system; a brush entity unless its class is a volume or marker.
//-----------------------------------------------------------------------------
std::vector<std::uint8_t> CMapLogic::GetHiddenObjects( bool bNeverDrawn ) const
{
	const CScene &scene = *m_pScene;
	std::vector<std::uint8_t> hidden( scene.GetObjectCount(), 0 );
	const Impl_t &impl = *m_pImpl;
	for ( std::size_t i = 0; i < impl.m_Ents.size() && i < scene.m_Entities.size(); i++ )
	{
		const Ent_t &ent = impl.m_Ents[ i ];
		if ( !ent.m_bExists )
			continue;
		bool bHide = ent.m_bKilled || ent.m_bHidden;
		if ( !bHide && bNeverDrawn )
		{
			const EntityVisual_t &visual = scene.m_Entities[ i ];
			if ( !visual.m_bPoint )
				bHide = IsUndrawnBrushClass( ent.m_szClass );
			else if ( ent.m_nKind != Kind_t::KIND_PARTICLE_SYSTEM && !visual.m_bOverlay && !visual.m_bDecal && !visual.m_bInstance )
			{
				bool bDrawn = !visual.m_szModel.empty() && !Lower( visual.m_szModel ).starts_with( "models/editor/" );
				if ( !bDrawn && !visual.m_szSprite.empty() )
					bDrawn = ent.m_nKind == Kind_t::KIND_ENV_SPRITE || ( visual.m_pClass && visual.m_pClass->FindHelper( "sprite" ) && !visual.m_pClass->FindHelper( "iconsprite" ) );
				if ( !bDrawn && visual.m_pClass && visual.m_pClass->FindHelper( "worldtext" ) )
					bDrawn = true;
				bHide = !bDrawn;
			}
		}
		if ( !bHide )
			continue;
		hidden[ scene.EntityObject( i ) ] = 1;
		for ( const std::uint32_t nSolid : scene.m_Map.m_Entities[ i ].m_Solids )
			if ( nSolid < scene.m_SolidObjects.size() )
				hidden[ scene.SolidObject( nSolid ) ] = 1;
	}
	if ( bNeverDrawn )
		for ( std::size_t s = 0; s < scene.m_Map.m_Solids.size(); s++ )
		{
			const Solid_t &solid = scene.m_Map.m_Solids[ s ];
			if ( !solid.m_bDeleted && !solid.m_Sides.empty() && std::ranges::all_of( solid.m_Sides, []( const Side_t &side ) { return IsUndrawnTool( side.m_szMaterial ); } ) )
				hidden[ scene.SolidObject( s ) ] = 1;
		}
	return hidden;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<LogicEvent_t> CMapLogic::TakeEvents()
{
	return std::exchange( m_pImpl->m_Events, {} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string CMapLogic::GetValue( std::size_t nEntity, std::string_view szKey ) const
{
	return m_pImpl->GetValue( static_cast<int>( nEntity ), szKey );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<double> CMapLogic::GetMoverPosition( std::size_t nEntity ) const
{
	if ( nEntity >= m_pImpl->m_Ents.size() )
		return std::nullopt;
	const Ent_t &ent = m_pImpl->m_Ents[ nEntity ];
	switch ( ent.m_nKind )
	{
		case Kind_t::KIND_FUNC_DOOR:
		case Kind_t::KIND_FUNC_DOOR_ROTATING:
		case Kind_t::KIND_FUNC_BUTTON:
		case Kind_t::KIND_FUNC_MOVELINEAR: return ent.m_State.m_flPos;
		case Kind_t::KIND_FUNC_ROTATING: return ent.m_State.m_flAngle;
		case Kind_t::KIND_FUNC_TRACKTRAIN: return ent.m_State.m_flAlong;
		default: return std::nullopt;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapLogic::IsKilled( std::size_t nEntity ) const
{
	return nEntity < m_pImpl->m_Ents.size() && m_pImpl->m_Ents[ nEntity ].m_bKilled;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<double> CMapLogic::GetLogicValue( std::size_t nEntity ) const
{
	if ( nEntity >= m_pImpl->m_Ents.size() )
		return std::nullopt;
	const Ent_t &ent = m_pImpl->m_Ents[ nEntity ];
	switch ( ent.m_nKind )
	{
		case Kind_t::KIND_MATH_COUNTER:
		case Kind_t::KIND_LOGIC_BRANCH:
		case Kind_t::KIND_LOGIC_COMPARE: return ent.m_flValue;
		default: return std::nullopt;
	}
}

} // namespace vt::map
