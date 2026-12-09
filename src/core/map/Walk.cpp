//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Walk.h. The movement follows what the game's player does, as its console
//          variables and the Valve Developer Community describe it; the numbers are each
//          game's defaults.
//
//===========================================================================//
#include "map/Walk.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "kv1/Kv1.h"
#include "map/Brushes.h"
#include "map/Displacement.h"
#include "map/Scene.h"

namespace vt::map
{

namespace
{

// How far a trace stops short of what it touches, so the next starts outside it.
constexpr double DIST_EPSILON = 0.03125;
// A displacement's triangles reach this far under their surface.
constexpr double TRIANGLE_THICKNESS = 2.0;
// Ground is no steeper than this (the normal's height).
constexpr double GROUND_NORMAL = 0.7;

//-----------------------------------------------------------------------------
// Purpose: Brush entities players walk through.
//-----------------------------------------------------------------------------
bool IsPassableClass( std::string_view szClass )
{
	if ( szClass.size() >= 8 && kv1::EqualsIgnoreCase( szClass.substr( 0, 8 ), "trigger_" ) )
		return true;
	static constexpr std::array<std::string_view, 17> PASSABLE = { "func_illusionary", "func_areaportal", "func_areaportalwindow", "func_occluder", "func_viscluster", "func_dustmotes", "func_dustcloud", "func_smokevolume", "func_precipitation", "func_ladder", "func_buyzone", "func_bomb_target", "func_hostage_rescue", "func_nogrenades", "func_clip_vphysics", "func_water_analog", "func_fish_pool" };
	return std::ranges::any_of( PASSABLE, [ szClass ]( std::string_view sz ) { return kv1::EqualsIgnoreCase( sz, szClass ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Tool materials whose brushes players pass through.
//-----------------------------------------------------------------------------
bool IsPassableMaterial( std::string_view szMaterial )
{
	static constexpr std::array<std::string_view, 11> PASSABLE = { "tools/toolstrigger", "tools/toolshint", "tools/toolsskip", "tools/toolsareaportal", "tools/toolsoccluder", "tools/toolsfog", "tools/toolsnpcclip", "tools/toolsblockbullets", "tools/toolsblocklight", "tools/toolsinvisibleladder", "tools/toolsblock_los" };
	return std::ranges::any_of( PASSABLE, [ szMaterial ]( std::string_view sz ) { return kv1::EqualsIgnoreCase( sz, szMaterial ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Water is swum, not stood on: a brush with a side of it is passed through.
//-----------------------------------------------------------------------------
bool IsLiquid( std::string_view szMaterial )
{
	std::string szLower{ szMaterial };
	std::ranges::transform( szLower, szLower.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
	return szLower.find( "water" ) != std::string::npos || szLower.find( "slime" ) != std::string::npos;
}

//-----------------------------------------------------------------------------
// Purpose: The six planes of a shape's bounds where its own planes don't already face that
//          way: without them a box sweeping past a slanted edge would stop well short of it.
//-----------------------------------------------------------------------------
void AddBevels( std::vector<Plane_t> &planes, const Box_t &bounds )
{
	for ( int a = 0; a < 3; a++ )
	{
		for ( const double flSign : { -1.0, 1.0 } )
		{
			Point_t normal{};
			normal[ a ] = flSign;
			if ( std::ranges::any_of( planes, [ & ]( const Plane_t &plane ) { return Dot( plane.m_Normal, normal ) > 1.0 - 1e-9; } ) )
				continue;
			planes.push_back( { normal, flSign > 0 ? bounds.m_Maxs[ a ] : -bounds.m_Mins[ a ] } );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t Along( Point_t from, Point_t to, double flFraction )
{
	return Add( from, Scale( Subtract( to, from ), flFraction ) );
}

//-----------------------------------------------------------------------------
// Purpose: The velocity with what goes into a plane taken out (overbounce 1: it slides).
//-----------------------------------------------------------------------------
Point_t ClipVelocity( Point_t velocity, Point_t normal )
{
	Point_t out = Subtract( velocity, Scale( normal, Dot( velocity, normal ) ) );
	const double flAdjust = Dot( out, normal );
	if ( flAdjust < 0.0 )
		out = Subtract( out, Scale( normal, flAdjust ) );
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: One tick of movement against the world, kept to a few names so it reads as the
//          game's does.
//-----------------------------------------------------------------------------
class CMover
{
public:
	CMover( const CWalkWorld &world, const MovementRules_t &rules, WalkState_t &state, double flTime )
		: m_World( world ),
		  m_Rules( rules ),
		  m_State( state ),
		  m_flTime( flTime )
	{
	}

	[[nodiscard]] HullTrace_t Trace( Point_t start, Point_t end ) const { return m_World.Trace( start, end, HullMins( m_Rules ), HullMaxs( m_Rules, m_State.m_bDucked ) ); }

	// Standing on something walkable within two units below.
	void Categorize()
	{
		if ( m_State.m_Velocity[ 2 ] > 140.0 )
		{
			m_State.m_bOnGround = false;
			return;
		}
		const Point_t below = Add( m_State.m_Origin, Point_t{ 0, 0, -2 } );
		const HullTrace_t trace = Trace( m_State.m_Origin, below );
		m_State.m_bOnGround = trace.m_flFraction < 1.0 && !trace.m_bAllSolid && trace.m_Normal[ 2 ] >= GROUND_NORMAL;
		if ( m_State.m_bOnGround && !trace.m_bStartSolid )
			m_State.m_Origin = trace.m_End;
	}

	void Friction()
	{
		Point_t &v = m_State.m_Velocity;
		const double flSpeed = std::hypot( v[ 0 ], v[ 1 ], v[ 2 ] );
		if ( flSpeed < 0.1 )
			return;
		const double flControl = std::max( flSpeed, m_Rules.m_flStopSpeed );
		const double flNew = std::max( 0.0, flSpeed - flControl * m_Rules.m_flFriction * m_flTime );
		v = Scale( v, flNew / flSpeed );
	}

	void Accelerate( Point_t wishDir, double flWishSpeed, double flAccelerate, double flCap )
	{
		const double flCurrent = Dot( m_State.m_Velocity, wishDir );
		const double flAdd = std::min( flWishSpeed, flCap ) - flCurrent;
		if ( flAdd <= 0.0 )
			return;
		const double flAccel = std::min( flAccelerate * m_flTime * flWishSpeed, flAdd );
		m_State.m_Velocity = Add( m_State.m_Velocity, Scale( wishDir, flAccel ) );
	}

	// Slides along what it meets, up to four times.
	void TryMove()
	{
		Point_t &v = m_State.m_Velocity;
		const Point_t primal = v;
		Point_t original = v;
		std::vector<Point_t> planes;
		double flLeft = m_flTime;
		for ( int nBump = 0; nBump < 4; nBump++ )
		{
			if ( Length( v ) < 1e-6 )
				break;
			const Point_t end = Add( m_State.m_Origin, Scale( v, flLeft ) );
			const HullTrace_t trace = Trace( m_State.m_Origin, end );
			if ( trace.m_bAllSolid )
			{
				v = {};
				return;
			}
			if ( trace.m_flFraction > 0.0 )
			{
				m_State.m_Origin = trace.m_End;
				original = v;
				planes.clear();
			}
			if ( trace.m_flFraction >= 1.0 )
				break;
			flLeft -= flLeft * trace.m_flFraction;
			if ( planes.size() >= 5 )
			{
				v = {};
				break;
			}
			planes.push_back( trace.m_Normal );
			// A velocity along every plane met, else along the crease of two, else none.
			std::size_t i = 0;
			for ( ; i < planes.size(); i++ )
			{
				const Point_t clipped = ClipVelocity( original, planes[ i ] );
				std::size_t j = 0;
				for ( ; j < planes.size(); j++ )
					if ( j != i && Dot( clipped, planes[ j ] ) < 0.0 )
						break;
				if ( j == planes.size() )
				{
					v = clipped;
					break;
				}
			}
			if ( i == planes.size() )
			{
				if ( planes.size() != 2 )
				{
					v = {};
					break;
				}
				const Point_t crease = Normalized( Cross( planes[ 0 ], planes[ 1 ] ) );
				v = Scale( crease, Dot( crease, v ) );
			}
			if ( Dot( v, primal ) <= 0.0 )
			{
				v = {};
				break;
			}
		}
	}

	// Walking: straight on if nothing is in the way, else the better of sliding and stepping
	// up over it; then kept on the ground going down steps and slopes.
	void WalkMove()
	{
		m_State.m_Velocity[ 2 ] = 0.0;
		const Point_t dest = Add( m_State.m_Origin, Scale( m_State.m_Velocity, m_flTime ) );
		const HullTrace_t straight = Trace( m_State.m_Origin, dest );
		if ( straight.m_flFraction >= 1.0 && !straight.m_bStartSolid )
		{
			m_State.m_Origin = straight.m_End;
			StayOnGround();
			return;
		}
		const Point_t start = m_State.m_Origin;
		const Point_t startVelocity = m_State.m_Velocity;
		TryMove();
		const Point_t slid = m_State.m_Origin;
		const Point_t slidVelocity = m_State.m_Velocity;
		// Up a step, along, and down again onto ground.
		m_State.m_Origin = start;
		m_State.m_Velocity = startVelocity;
		const HullTrace_t up = Trace( start, Add( start, Point_t{ 0, 0, m_Rules.m_flStepSize } ) );
		if ( !up.m_bAllSolid )
			m_State.m_Origin = up.m_End;
		TryMove();
		const HullTrace_t down = Trace( m_State.m_Origin, Add( m_State.m_Origin, Point_t{ 0, 0, -m_Rules.m_flStepSize - ( m_State.m_Origin[ 2 ] - start[ 2 ] ) } ) );
		const auto flat = []( Point_t a, Point_t b ) { return std::hypot( a[ 0 ] - b[ 0 ], a[ 1 ] - b[ 1 ] ); };
		if ( down.m_bAllSolid || down.m_flFraction >= 1.0 || down.m_Normal[ 2 ] < GROUND_NORMAL || flat( down.m_End, start ) <= flat( slid, start ) )
		{
			m_State.m_Origin = slid;
			m_State.m_Velocity = slidVelocity;
		}
		else
		{
			m_State.m_Origin = down.m_End;
			m_State.m_Velocity[ 2 ] = 0.0;
		}
		StayOnGround();
	}

	void StayOnGround()
	{
		const Point_t up = Add( m_State.m_Origin, Point_t{ 0, 0, 2 } );
		const HullTrace_t lift = Trace( m_State.m_Origin, up );
		const HullTrace_t drop = Trace( lift.m_End, Add( m_State.m_Origin, Point_t{ 0, 0, -m_Rules.m_flStepSize } ) );
		if ( drop.m_flFraction > 0.0 && drop.m_flFraction < 1.0 && !drop.m_bStartSolid && drop.m_Normal[ 2 ] >= GROUND_NORMAL )
			m_State.m_Origin = drop.m_End;
	}

	// Crouching tucks the feet up in the air and lowers the eyes on the ground; standing
	// again needs the room for it.
	void Duck( bool bDuck )
	{
		const double flDifference = m_Rules.m_flHeight - m_Rules.m_flDuckHeight;
		// In the air the feet come up by the game's lift (the whole difference in HL2, half in
		// Counter-Strike), and the tick before moves with them.
		const double flLift = std::clamp( m_Rules.m_flDuckLift, 0.0, flDifference );
		if ( bDuck && !m_State.m_bDucked )
		{
			m_State.m_bDucked = true;
			if ( !m_State.m_bOnGround )
			{
				m_State.m_Origin[ 2 ] += flLift;
				m_State.m_Previous[ 2 ] += flLift;
			}
		}
		else if ( !bDuck && m_State.m_bDucked )
		{
			const Point_t stand = m_State.m_bOnGround ? m_State.m_Origin : Add( m_State.m_Origin, Point_t{ 0, 0, -flLift } );
			const HullTrace_t room = m_World.Trace( stand, stand, HullMins( m_Rules ), HullMaxs( m_Rules, false ) );
			if ( !room.m_bStartSolid )
			{
				m_State.m_bDucked = false;
				m_State.m_Previous[ 2 ] += stand[ 2 ] - m_State.m_Origin[ 2 ];
				m_State.m_Origin = stand;
			}
		}
	}

private:
	const CWalkWorld &m_World;
	const MovementRules_t &m_Rules;
	WalkState_t &m_State;
	double m_flTime;
};

//-----------------------------------------------------------------------------
// Purpose: One tick: stance, ground, friction and acceleration on it (or air acceleration and
//          gravity off it), a jump, and the move.
//-----------------------------------------------------------------------------
void Tick( const CWalkWorld &world, const MovementRules_t &rules, WalkState_t &state, const WalkInput_t &input )
{
	state.m_Previous = state.m_Origin;
	CMover mover( world, rules, state, rules.m_flTickInterval );
	mover.Categorize();
	// The speed a landing this tick is judged by: the game's, taken before the tick's gravity.
	const bool bWasInAir = !state.m_bOnGround;
	if ( bWasInAir )
		state.m_flFallSpeed = std::max( 0.0, -state.m_Velocity[ 2 ] );
	mover.Duck( input.m_bDuck );
	const double flYaw = input.m_flYaw * std::numbers::pi / 180.0;
	const Point_t forward{ std::cos( flYaw ), std::sin( flYaw ), 0.0 };
	const Point_t right{ std::sin( flYaw ), -std::cos( flYaw ), 0.0 };
	double flSpeed = input.m_bShift ? rules.m_flShiftSpeed : rules.m_flRunSpeed;
	if ( state.m_bDucked )
		flSpeed *= rules.m_flDuckFactor;
	flSpeed = std::min( flSpeed, rules.m_flMaxSpeed );
	Point_t wish = Add( Scale( forward, input.m_flForward ), Scale( right, input.m_flSide ) );
	const double flWish = Length( wish );
	const Point_t wishDir = flWish > 1e-9 ? Scale( wish, 1.0 / flWish ) : Point_t{};
	const double flWishSpeed = flWish > 1e-9 ? flSpeed * std::min( flWish, 1.0 ) : 0.0;
	if ( state.m_bOnGround && input.m_bJump && !state.m_bJumpHeld )
	{
		// Standing, the game's jump adds to the half tick of gravity it has already taken and
		// takes the other half before the move; crouched, it sets the speed outright. So a
		// crouched jump goes a little higher: 56 units in CS:S to 54 standing.
		state.m_Velocity[ 2 ] = rules.m_flJumpSpeed - ( state.m_bDucked ? 0.0 : rules.m_flGravity * rules.m_flTickInterval * 0.5 );
		state.m_bOnGround = false;
		state.m_bJumpHeld = true;
	}
	if ( !input.m_bJump )
		state.m_bJumpHeld = false;
	if ( state.m_bOnGround )
	{
		mover.Friction();
		state.m_Velocity[ 2 ] = 0.0;
		mover.Accelerate( wishDir, flWishSpeed, rules.m_flAccelerate, flWishSpeed );
		mover.WalkMove();
	}
	else
	{
		// Half the tick's gravity before the move and half after, as the game splits it.
		state.m_Velocity[ 2 ] -= rules.m_flGravity * rules.m_flTickInterval * 0.5;
		mover.Accelerate( wishDir, flWishSpeed, rules.m_flAirAccelerate, rules.m_flAirSpeedCap );
		mover.TryMove();
		state.m_Velocity[ 2 ] -= rules.m_flGravity * rules.m_flTickInterval * 0.5;
	}
	mover.Categorize();
	if ( bWasInAir && state.m_bOnGround )
	{
		state.m_flLandingSpeed = state.m_flFallSpeed;
		state.m_flLandingDamage = FallDamage( rules, state.m_flFallSpeed );
		state.m_nLandings++;
		state.m_flFallSpeed = 0.0;
	}
	if ( state.m_bOnGround && state.m_Velocity[ 2 ] < 0.0 )
		state.m_Velocity[ 2 ] = 0.0;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The Source SDK's defaults (movevars_shared, gamemovement, the games' rules' view
//          vectors) and each game's player speeds.
//-----------------------------------------------------------------------------
MovementRules_t MovementRulesFor( std::string_view szGameFolder )
{
	MovementRules_t rules;
	const auto is = [ szGameFolder ]( std::string_view sz ) { return kv1::EqualsIgnoreCase( szGameFolder, sz ); };
	if ( is( "cstrike" ) || is( "csgo" ) )
	{
		rules.m_szGame = is( "csgo" ) ? "Counter-Strike: Global Offensive" : "Counter-Strike: Source";
		// Checked against the CS:GO Mapper's Reference (docs/vdc): 57 units up in theory, a 54
		// unit block reached at 64 ticks a second; 63 with a crouch in the air, so the feet
		// come up half the hull's difference.
		rules.m_flGravity = 800.0;
		rules.m_flJumpSpeed = std::sqrt( 2.0 * 800.0 * 57.0 );
		rules.m_flRunSpeed = 250.0;   // with a knife
		rules.m_flShiftSpeed = 130.0; // walking: 0.52 of that
		rules.m_flDuckFactor = 0.34;
		rules.m_flDuckHeight = 54.0;
		rules.m_flDuckEyeHeight = 46.0;
		rules.m_flDuckLift = ( rules.m_flHeight - rules.m_flDuckHeight ) * 0.5;
		// The SDK's falls for games other than HL2 (shareddefs.h).
		rules.m_flSafeFallSpeed = 580.0;
		rules.m_flFatalFallSpeed = 1024.0;
		// The run speed above is the knife's, so the knife is what the player holds.
		rules.m_szPlayerModel = "models/player/ct_urban.mdl";
		rules.m_szPlayerWeapon = "models/weapons/w_knife_ct.mdl";
		if ( is( "csgo" ) )
		{
			rules.m_szPlayerModel = "models/player/custom_player/legacy/ctm_sas.mdl";
			rules.m_szPlayerWeapon = "models/weapons/w_knife_default_ct.mdl";
			rules.m_flEyeHeight = 64.093811;
			rules.m_flDuckEyeHeight = 46.076218;
			rules.m_flTickInterval = 1.0 / 64.0;
		}
	}
	else if ( is( "tf" ) )
	{
		rules.m_szGame = "Team Fortress 2";
		rules.m_flGravity = 800.0;
		rules.m_flJumpSpeed = 289.0;
		rules.m_flRunSpeed = 300.0;   // the engineer, pyro, sniper and spy
		rules.m_flShiftSpeed = 300.0; // no walk key
		rules.m_flHalfWidth = 24.0;
		rules.m_flHeight = 82.0;
		rules.m_flDuckHeight = 62.0;
		rules.m_flEyeHeight = 68.0;
		rules.m_flDuckEyeHeight = 45.0;
		rules.m_flDuckLift = rules.m_flHeight - rules.m_flDuckHeight;
		rules.m_flSafeFallSpeed = 580.0;
		rules.m_flFatalFallSpeed = 1024.0;
		rules.m_szPlayerModel = "models/player/engineer.mdl";
	}
	else if ( is( "garrysmod" ) )
	{
		rules.m_szGame = "Garry's Mod";
		rules.m_szPlayerModel = "models/player/kleiner.mdl";
		rules.m_flJumpSpeed = 200.0;
		rules.m_flRunSpeed = 200.0;
		rules.m_flShiftSpeed = 400.0;
		rules.m_flMaxSpeed = 10000.0;
	}
	else if ( is( "hl2mp" ) )
	{
		rules.m_szGame = "Half-Life 2: Deathmatch";
	}
	else if ( !is( "hl2" ) && !is( "episodic" ) && !is( "ep2" ) && !is( "lostcoast" ) )
	{
		rules.m_szGame = "Half-Life 2 (as most mods)";
	}
	return rules;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CWalkWorld::CWalkWorld( const CScene &scene, const std::vector<std::uint8_t> *pSkipSolids )
{
	const CMap &map = scene.m_Map;
	const auto &solids = std::as_const( map.m_Solids );
	const auto &shapes = std::as_const( scene.m_Solids );
	for ( std::size_t i = 0; i < solids.size() && i < shapes.size(); i++ )
	{
		const Solid_t &solid = solids[ i ];
		const SolidGeometry_t &shape = shapes[ i ];
		if ( solid.m_bDeleted || shape.m_Faces.empty() || ( pSkipSolids && i < pSkipSolids->size() && ( *pSkipSolids )[ i ] ) )
			continue;
		if ( solid.m_nEntity >= 0 && static_cast<std::size_t>( solid.m_nEntity ) < map.m_Entities.size() && IsPassableClass( map.m_Entities[ static_cast<std::size_t>( solid.m_nEntity ) ].GetClassname() ) )
			continue;
		bool bDisplaced = false;
		bool bPassable = true;
		bool bLiquid = false;
		for ( const Side_t &side : solid.m_Sides )
		{
			bDisplaced = bDisplaced || static_cast<bool>( side.m_pDisp );
			bPassable = bPassable && IsPassableMaterial( side.m_szMaterial );
			bLiquid = bLiquid || IsLiquid( side.m_szMaterial );
		}
		if ( bDisplaced )
		{
			for ( const FaceGeometry_t &face : shape.m_Faces )
			{
				if ( face.m_nSide >= solid.m_Sides.size() || !solid.m_Sides[ face.m_nSide ].m_pDisp )
					continue;
				const std::optional<DispMesh_t> mesh = BuildDisplacement( *solid.m_Sides[ face.m_nSide ].m_pDisp, face );
				if ( !mesh )
					continue;
				for ( std::size_t t = 0; t + 2 < mesh->m_Indices.size(); t += 3 )
					AddTriangle( mesh->m_Points[ mesh->m_Indices[ t ] ], mesh->m_Points[ mesh->m_Indices[ t + 1 ] ], mesh->m_Points[ mesh->m_Indices[ t + 2 ] ] );
			}
			continue;
		}
		if ( bPassable || bLiquid )
			continue;
		std::vector<Plane_t> planes;
		planes.reserve( shape.m_Faces.size() + 6 );
		for ( const FaceGeometry_t &face : shape.m_Faces )
			planes.push_back( face.m_Plane );
		AddConvex( std::move( planes ), shape.m_Bounds );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The shape filed under every cell its bounds reach.
//-----------------------------------------------------------------------------
void CWalkWorld::AddConvex( std::vector<Plane_t> planes, const Box_t &bounds )
{
	if ( bounds.IsEmpty() || planes.empty() )
		return;
	AddBevels( planes, bounds );
	const auto nShape = static_cast<std::uint32_t>( m_Shapes.size() );
	m_Shapes.push_back( { std::move( planes ), bounds } );
	m_Stamps.push_back( 0 );
	const auto cell = []( double fl ) { return static_cast<std::int64_t>( std::floor( fl / CELL ) ); };
	const std::int64_t nX0 = cell( bounds.m_Mins[ 0 ] );
	const std::int64_t nX1 = cell( bounds.m_Maxs[ 0 ] );
	const std::int64_t nY0 = cell( bounds.m_Mins[ 1 ] );
	const std::int64_t nY1 = cell( bounds.m_Maxs[ 1 ] );
	if ( ( nX1 - nX0 + 1 ) * ( nY1 - nY0 + 1 ) > 256 )
	{
		m_Big.push_back( nShape );
		return;
	}
	for ( std::int64_t x = nX0; x <= nX1; x++ )
		for ( std::int64_t y = nY0; y <= nY1; y++ )
			m_Cells[ CellKey( x, y ) ].push_back( nShape );
}

//-----------------------------------------------------------------------------
// Purpose: The triangle as a thin convex shape: its face, a face a little under it, a plane
//          out of each edge.
//-----------------------------------------------------------------------------
void CWalkWorld::AddTriangle( Point_t a, Point_t b, Point_t c )
{
	const Point_t cross = Cross( Subtract( b, a ), Subtract( c, a ) );
	if ( Length( cross ) < 1e-9 )
		return;
	// Facing up for a floor, as the side the player stands on.
	Point_t normal = Normalized( cross );
	if ( normal[ 2 ] < 0.0 )
		normal = Scale( normal, -1.0 );
	std::vector<Plane_t> planes;
	planes.push_back( { normal, Dot( normal, a ) } );
	planes.push_back( { Scale( normal, -1.0 ), -Dot( normal, a ) + TRIANGLE_THICKNESS } );
	const Point_t middle = Scale( Add( Add( a, b ), c ), 1.0 / 3.0 );
	const std::array<Point_t, 3> corners{ a, b, c };
	for ( std::size_t i = 0; i < 3; i++ )
	{
		const Point_t &p = corners[ i ];
		const Point_t &q = corners[ ( i + 1 ) % 3 ];
		Point_t out = Normalized( Cross( Subtract( q, p ), normal ) );
		if ( Dot( out, Subtract( middle, p ) ) > 0.0 )
			out = Scale( out, -1.0 );
		planes.push_back( { out, Dot( out, p ) } );
	}
	Box_t bounds;
	for ( const Point_t &p : corners )
	{
		bounds.Add( p );
		bounds.Add( Subtract( p, Scale( normal, TRIANGLE_THICKNESS ) ) );
	}
	AddConvex( std::move( planes ), bounds );
}

//-----------------------------------------------------------------------------
// Purpose: Every shape in the cells the swept box crosses, each clipped as Quake clips a box to
//          a brush: each plane pushed out by the box's reach toward it, then where the line
//          enters all of them.
//-----------------------------------------------------------------------------
HullTrace_t CWalkWorld::Trace( Point_t start, Point_t end, Point_t mins, Point_t maxs ) const
{
	HullTrace_t trace;
	Box_t swept;
	swept.Add( Add( start, mins ) );
	swept.Add( Add( start, maxs ) );
	swept.Add( Add( end, mins ) );
	swept.Add( Add( end, maxs ) );
	if ( ++m_nStamp == 0 )
	{
		std::ranges::fill( m_Stamps, 0u );
		m_nStamp = 1;
	}
	const auto clipShape = [ & ]( const std::vector<Plane_t> &planes, const Box_t &bounds, int nTag ) {
		for ( int a = 0; a < 3; a++ )
			if ( bounds.m_Mins[ a ] > swept.m_Maxs[ a ] + DIST_EPSILON || bounds.m_Maxs[ a ] < swept.m_Mins[ a ] - DIST_EPSILON )
				return;
		double flEnter = -1.0;
		double flLeave = 1.0;
		Point_t enterNormal{};
		bool bStartOut = false;
		bool bEndOut = false;
		for ( const Plane_t &plane : planes )
		{
			Point_t corner;
			for ( int a = 0; a < 3; a++ )
				corner[ a ] = plane.m_Normal[ a ] < 0.0 ? maxs[ a ] : mins[ a ];
			const double flDistance = plane.m_flDistance - Dot( corner, plane.m_Normal );
			const double d1 = Dot( start, plane.m_Normal ) - flDistance;
			const double d2 = Dot( end, plane.m_Normal ) - flDistance;
			if ( d2 > 0.0 )
				bEndOut = true;
			if ( d1 > 0.0 )
				bStartOut = true;
			if ( d1 > 0.0 && ( d2 >= DIST_EPSILON || d2 >= d1 ) )
				return; // in front of this plane all the way
			if ( d1 <= 0.0 && d2 <= 0.0 )
				continue;
			if ( d1 > d2 )
			{
				const double f = ( d1 - DIST_EPSILON ) / ( d1 - d2 );
				if ( f > flEnter )
				{
					flEnter = f;
					enterNormal = plane.m_Normal;
				}
			}
			else
			{
				flLeave = std::min( flLeave, ( d1 + DIST_EPSILON ) / ( d1 - d2 ) );
			}
		}
		if ( !bStartOut )
		{
			trace.m_bStartSolid = true;
			if ( !bEndOut )
			{
				trace.m_bAllSolid = true;
				trace.m_flFraction = 0.0;
				trace.m_nTag = nTag;
			}
			return;
		}
		if ( flEnter < flLeave && flEnter > -1.0 && flEnter < trace.m_flFraction )
		{
			trace.m_flFraction = std::max( flEnter, 0.0 );
			trace.m_Normal = enterNormal;
			trace.m_nTag = nTag;
		}
	};
	const auto clip = [ & ]( std::uint32_t nShape ) {
		if ( m_Stamps[ nShape ] == m_nStamp )
			return;
		m_Stamps[ nShape ] = m_nStamp;
		clipShape( m_Shapes[ nShape ].m_Planes, m_Shapes[ nShape ].m_Bounds, -1 );
	};
	const auto cell = []( double fl ) { return static_cast<std::int64_t>( std::floor( fl / CELL ) ); };
	for ( std::int64_t x = cell( swept.m_Mins[ 0 ] ); x <= cell( swept.m_Maxs[ 0 ] ); x++ )
		for ( std::int64_t y = cell( swept.m_Mins[ 1 ] ); y <= cell( swept.m_Maxs[ 1 ] ); y++ )
			if ( const auto found = m_Cells.find( CellKey( x, y ) ); found != m_Cells.end() )
				for ( const std::uint32_t nShape : found->second )
					clip( nShape );
	for ( const std::uint32_t nShape : m_Big )
		clip( nShape );
	for ( const WalkShape_t &shape : m_Moving )
		clipShape( shape.m_Planes, shape.m_Bounds, shape.m_nTag );
	if ( trace.m_bAllSolid )
		trace.m_flFraction = 0.0;
	trace.m_End = Along( start, end, trace.m_flFraction );
	return trace;
}

//-----------------------------------------------------------------------------
// Purpose: Bevelled as the still shapes are, so a box sliding past a door's edge doesn't
//          catch on the corner its planes alone would leave.
//-----------------------------------------------------------------------------
void CWalkWorld::SetMoving( std::vector<WalkShape_t> shapes )
{
	std::erase_if( shapes, []( const WalkShape_t &shape ) { return shape.m_Bounds.IsEmpty() || shape.m_Planes.empty(); } );
	for ( WalkShape_t &shape : shapes )
		AddBevels( shape.m_Planes, shape.m_Bounds );
	m_Moving = std::move( shapes );
}

//-----------------------------------------------------------------------------
// Purpose: The SDK's DAMAGE_FOR_FALL_SPEED line.
//-----------------------------------------------------------------------------
double FallDamage( const MovementRules_t &rules, double flSpeed )
{
	const double flRange = std::max( rules.m_flFatalFallSpeed - rules.m_flSafeFallSpeed, 1.0 );
	return std::max( 0.0, flSpeed - rules.m_flSafeFallSpeed ) * 100.0 / flRange;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t HullMins( const MovementRules_t &rules )
{
	return { -rules.m_flHalfWidth, -rules.m_flHalfWidth, 0.0 };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t HullMaxs( const MovementRules_t &rules, bool bDucked )
{
	return { rules.m_flHalfWidth, rules.m_flHalfWidth, bDucked ? rules.m_flDuckHeight : rules.m_flHeight };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t EyeOf( const MovementRules_t &rules, const WalkState_t &state )
{
	return Add( state.m_Origin, Point_t{ 0, 0, state.m_bDucked ? rules.m_flDuckEyeHeight : rules.m_flEyeHeight } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t SmoothEyeOf( const MovementRules_t &rules, const WalkState_t &state )
{
	const double flTick = std::max( rules.m_flTickInterval, 1e-3 );
	const double flFraction = std::clamp( state.m_flLeftover / flTick, 0.0, 1.0 );
	WalkState_t between = state;
	between.m_Origin = Along( state.m_Previous, state.m_Origin, flFraction );
	return EyeOf( rules, between );
}

//-----------------------------------------------------------------------------
// Purpose: Feet an eye's height under the view, lifted two units at a time while the box is
//          stuck in something.
//-----------------------------------------------------------------------------
bool PlaceWalker( const CWalkWorld &world, const MovementRules_t &rules, Point_t eye, WalkState_t &state )
{
	state = {};
	const Point_t feet = Subtract( eye, Point_t{ 0, 0, rules.m_flEyeHeight } );
	for ( double flUp = 0.0; flUp <= rules.m_flHeight; flUp += 2.0 )
	{
		const Point_t at = Add( feet, Point_t{ 0, 0, flUp } );
		if ( !world.Trace( at, at, HullMins( rules ), HullMaxs( rules, false ) ).m_bStartSolid )
		{
			state.m_Origin = at;
			state.m_Previous = at;
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void StepWalk( const CWalkWorld &world, const MovementRules_t &rules, WalkState_t &state, const WalkInput_t &input, double flSeconds )
{
	const double flTick = std::max( rules.m_flTickInterval, 1e-3 );
	state.m_flLeftover = std::min( state.m_flLeftover + flSeconds, flTick * 10.0 );
	while ( state.m_flLeftover >= flTick )
	{
		Tick( world, rules, state, input );
		state.m_flLeftover -= flTick;
	}
}

} // namespace vt::map
