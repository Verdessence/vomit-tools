//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What the game leaves undrawn from a point because of the map's areaportals and
//          occluders.
//
//===========================================================================//
#include "Cull.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "kv1/Kv1.h"
#include "bsp/Vis.h"
#include "map/Scene.h"
#include "util/Numbers.h"

namespace vt::map
{

namespace
{

// The FGD's default for a func_areaportalwindow's FadeDist.
constexpr double WINDOW_FADE_DIST = 128.0;

struct Occluder_t
{
	const SolidGeometry_t *m_pSolid = nullptr;
	Point_t m_Center{};
	double m_flRadius = 0.0;
};

//-----------------------------------------------------------------------------
// Purpose: An entity's spawnflags, 0 without any.
//-----------------------------------------------------------------------------
int SpawnFlags( const Entity_t &entity )
{
	return vt::ParseNumber<int>( entity.GetValue( "spawnflags" ) ).value_or( 0 );
}

//-----------------------------------------------------------------------------
// Purpose: Whether the segment from a to b goes into the convex solid before reaching b.
//-----------------------------------------------------------------------------
bool SegmentEnters( const SolidGeometry_t &solid, Point_t a, Point_t b )
{
	const Point_t d = Subtract( b, a );
	double flEnter = 0.0, flExit = 1.0;
	for ( const FaceGeometry_t &face : solid.m_Faces )
	{
		const double flStart = face.m_Plane.Distance( a );
		const double flAlong = Dot( face.m_Plane.m_Normal, d );
		if ( std::abs( flAlong ) < 1e-12 )
		{
			if ( flStart > 0.0 )
				return false; // parallel, and outside this side
			continue;
		}
		const double t = -flStart / flAlong;
		if ( flAlong < 0.0 )
			flEnter = std::max( flEnter, t );
		else
			flExit = std::min( flExit, t );
		if ( flEnter > flExit )
			return false;
	}
	return flEnter < 1.0 - 1e-6;
}

//-----------------------------------------------------------------------------
// Purpose: The nearest distance from p to a box (0 inside it).
//-----------------------------------------------------------------------------
double DistanceToBox( const Box_t &box, Point_t p )
{
	double flSum = 0.0;
	for ( std::size_t i = 0; i < 3; i++ )
	{
		const double d = std::max( { box.m_Mins[ i ] - p[ i ], 0.0, p[ i ] - box.m_Maxs[ i ] } );
		flSum += d * d;
	}
	return std::sqrt( flSum );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Closed as the map starts: StartOpen 0, or opened by a door that starts closed.
//-----------------------------------------------------------------------------
bool IsAreaportalClosed( const CScene &scene, std::size_t nEntity )
{
	const Entity_t &portal = scene.m_Map.m_Entities[ nEntity ];
	if ( !vt::kv1::EqualsIgnoreCase( portal.GetClassname(), "func_areaportal" ) )
		return false;
	const std::string_view szTarget = portal.GetValue( "target" );
	if ( !szTarget.empty() )
	{
		for ( const Entity_t &door : scene.m_Map.m_Entities )
		{
			if ( door.m_bDeleted || !vt::kv1::EqualsIgnoreCase( door.GetValue( "targetname" ), szTarget ) )
				continue;
			const std::string_view szClass = door.GetClassname();
			if ( vt::kv1::EqualsIgnoreCase( szClass, "prop_door_rotating" ) )
				return vt::ParseNumber<int>( door.GetValue( "spawnpos" ) ).value_or( 0 ) == 0;
			if ( vt::kv1::EqualsIgnoreCase( szClass, "func_door" ) || vt::kv1::EqualsIgnoreCase( szClass, "func_door_rotating" ) )
				return ( SpawnFlags( door ) & 1 ) == 0; // "Starts Open"
		}
	}
	return portal.HasKey( "StartOpen" ) && vt::ParseNumber<int>( portal.GetValue( "StartOpen" ) ).value_or( 1 ) == 0;
}

//-----------------------------------------------------------------------------
// Purpose: The closed areaportals, then each entity tested against each occluder brush: hidden
//          when every corner of its bounds is behind that one brush. The directions that meet
//          a convex brush from a point make a convex set, so the corners' being in it puts the
//          whole box in it.
//-----------------------------------------------------------------------------
PortalCull_t CullFromPoint( const CScene &scene, Point_t eye, const std::function<Box_t( std::uint32_t )> &pfnBounds, const std::function<bool( std::uint32_t )> &pfnShown )
{
	PortalCull_t cull;
	const auto &entities = scene.m_Map.m_Entities;
	std::vector<Occluder_t> occluders;
	for ( std::size_t e = 0; e < entities.size(); e++ )
	{
		const Entity_t &entity = entities[ e ];
		if ( entity.m_bDeleted || !pfnShown( scene.EntityObject( e ) ) )
			continue;
		const std::string_view szClass = entity.GetClassname();
		if ( vt::kv1::EqualsIgnoreCase( szClass, "func_areaportal" ) )
		{
			if ( IsAreaportalClosed( scene, e ) )
				cull.m_ClosedPortals.push_back( static_cast<std::uint32_t>( e ) );
		}
		else if ( vt::kv1::EqualsIgnoreCase( szClass, "func_areaportalwindow" ) )
		{
			Box_t bounds;
			for ( const std::uint32_t nSolid : entity.m_Solids )
				if ( nSolid < scene.m_Solids.size() )
					bounds.Add( scene.m_Solids[ nSolid ].m_Bounds );
			const double flFade = vt::ParseNumber<double>( entity.GetValue( "FadeDist" ) ).value_or( WINDOW_FADE_DIST );
			if ( !bounds.IsEmpty() && DistanceToBox( bounds, eye ) > flFade )
				cull.m_ClosedPortals.push_back( static_cast<std::uint32_t>( e ) );
		}
		else if ( vt::kv1::EqualsIgnoreCase( szClass, "func_occluder" ) && ( !entity.HasKey( "spawnflags" ) || ( SpawnFlags( entity ) & 1 ) != 0 ) )
		{
			for ( const std::uint32_t nSolid : entity.m_Solids )
			{
				if ( nSolid >= scene.m_Solids.size() || scene.m_Map.m_Solids[ nSolid ].m_bDeleted || !pfnShown( scene.SolidObject( nSolid ) ) )
					continue;
				const SolidGeometry_t &solid = scene.m_Solids[ nSolid ];
				if ( solid.m_Bounds.IsEmpty() || solid.m_Faces.empty() )
					continue;
				// The eye inside it sees past it.
				if ( std::ranges::all_of( solid.m_Faces, [ & ]( const FaceGeometry_t &face ) { return face.m_Plane.Distance( eye ) < 0.0; } ) )
					continue;
				occluders.push_back( { &solid, solid.m_Bounds.GetCenter(), Length( solid.m_Bounds.GetSize() ) * 0.5 } );
			}
		}
	}
	if ( occluders.empty() )
		return cull;

	// Each occluder's cone from the eye, for a cheap first look.
	struct Cone_t
	{
		Point_t m_Direction{};
		double m_flAngle = 0.0;
	};
	const auto coneOf = [ & ]( Point_t center, double flRadius ) {
		const Point_t to = Subtract( center, eye );
		const double flDistance = Length( to );
		if ( flDistance <= flRadius || flDistance <= 0.0 )
			return Cone_t{ {}, std::numbers::pi };
		return Cone_t{ Scale( to, 1.0 / flDistance ), std::asin( flRadius / flDistance ) };
	};
	std::vector<Cone_t> cones;
	cones.reserve( occluders.size() );
	for ( const Occluder_t &occluder : occluders )
		cones.push_back( coneOf( occluder.m_Center, occluder.m_flRadius ) );

	const auto hidden = [ & ]( const Box_t &box ) {
		const Cone_t cone = coneOf( box.GetCenter(), Length( box.GetSize() ) * 0.5 );
		if ( cone.m_flAngle >= std::numbers::pi )
			return false;
		for ( std::size_t i = 0; i < occluders.size(); i++ )
		{
			if ( cones[ i ].m_flAngle < std::numbers::pi )
			{
				const double flBetween = std::acos( std::clamp( Dot( cone.m_Direction, cones[ i ].m_Direction ), -1.0, 1.0 ) );
				if ( flBetween + cone.m_flAngle > cones[ i ].m_flAngle )
					continue;
			}
			bool bAll = true;
			for ( int nCorner = 0; nCorner < 8 && bAll; nCorner++ )
			{
				const Point_t corner{ ( nCorner & 1 ) ? box.m_Maxs[ 0 ] : box.m_Mins[ 0 ], ( nCorner & 2 ) ? box.m_Maxs[ 1 ] : box.m_Mins[ 1 ], ( nCorner & 4 ) ? box.m_Maxs[ 2 ] : box.m_Mins[ 2 ] };
				bAll = SegmentEnters( *occluders[ i ].m_pSolid, eye, corner );
			}
			if ( bAll )
				return true;
		}
		return false;
	};

	for ( std::size_t e = 0; e < entities.size(); e++ )
	{
		const Entity_t &entity = entities[ e ];
		const std::uint32_t nObject = scene.EntityObject( e );
		if ( entity.m_bDeleted || !pfnShown( nObject ) )
			continue;
		const std::string_view szClass = entity.GetClassname();
		// World geometry and the culling brushes themselves stay.
		if ( vt::kv1::EqualsIgnoreCase( szClass, "func_detail" ) || vt::kv1::EqualsIgnoreCase( szClass, "func_occluder" ) || vt::kv1::EqualsIgnoreCase( szClass, "func_areaportal" ) ||
			vt::kv1::EqualsIgnoreCase( szClass, "func_areaportalwindow" ) )
			continue;
		if ( entity.m_Solids.empty() )
		{
			const Box_t box = pfnBounds( nObject );
			if ( !box.IsEmpty() && hidden( box ) )
				cull.m_Occluded.push_back( nObject );
			continue;
		}
		Box_t box;
		for ( const std::uint32_t nSolid : entity.m_Solids )
			if ( nSolid < scene.m_Solids.size() && !scene.m_Map.m_Solids[ nSolid ].m_bDeleted )
				box.Add( scene.m_Solids[ nSolid ].m_Bounds );
		if ( box.IsEmpty() || !hidden( box ) )
			continue;
		cull.m_Occluded.push_back( nObject );
		for ( const std::uint32_t nSolid : entity.m_Solids )
			if ( nSolid < scene.m_Solids.size() )
				cull.m_Occluded.push_back( scene.SolidObject( nSolid ) );
	}
	std::ranges::sort( cull.m_Occluded );
	return cull;
}

//-----------------------------------------------------------------------------
// Purpose: The eye's leaf gives its cluster and area; each shown object is kept when its box
//          reaches a leaf in a seen cluster and a reached area, as the engine draws world
//          faces and entities by the leaves they are in.
//-----------------------------------------------------------------------------
VisCull_t CullByVis( const bsp::CCompiledVis &vis, const CScene &scene, Point_t eye, const std::vector<std::uint32_t> &closedPortals, bool bClusters, bool bAreas, const std::function<Box_t( std::uint32_t )> &pfnBounds, const std::function<bool( std::uint32_t )> &pfnShown )
{
	VisCull_t cull;
	cull.m_nLeaf = vis.LeafAt( eye );
	if ( cull.m_nLeaf >= 0 && !vis.GetLeaf( cull.m_nLeaf ).m_bSolid )
	{
		cull.m_nCluster = vis.GetLeaf( cull.m_nLeaf ).m_nCluster;
		cull.m_nArea = vis.GetLeaf( cull.m_nLeaf ).m_nArea;
	}
	// Empty: every cluster or area counts as seen.
	std::vector<bool> clusters;
	if ( bClusters && cull.m_nCluster >= 0 )
		clusters = vis.SeenClusters( cull.m_nCluster );
	std::vector<bool> areas;
	if ( bAreas && cull.m_nArea > 0 )
	{
		std::vector<int> closed;
		for ( const std::uint32_t e : closedPortals )
			if ( e < scene.m_Map.m_Entities.size() )
				closed.push_back( vis.PortalKeyOf( scene.m_Map.m_Entities[ e ].m_nId ) );
		areas = vis.ReachedAreas( cull.m_nArea, [ & ]( int nKey ) { return std::ranges::find( closed, nKey ) == closed.end(); } );
	}
	cull.m_nSeenClusters = clusters.empty() ? vis.GetClusterCount() : static_cast<int>( std::ranges::count( clusters, true ) );
	cull.m_nReachedAreas = areas.empty() ? vis.GetAreaCount() : static_cast<int>( std::ranges::count( areas, true ) );
	if ( clusters.empty() && areas.empty() )
		return cull;
	for ( std::uint32_t n = 0; n < scene.GetObjectCount(); n++ )
	{
		if ( !pfnShown( n ) )
			continue;
		const Box_t box = pfnBounds( n );
		if ( box.m_Mins[ 0 ] > box.m_Maxs[ 0 ] )
			continue;
		if ( !vis.IsBoxDrawn( box, clusters, areas ) )
			cull.m_Unseen.push_back( n );
	}
	return cull;
}

} // namespace vt::map
