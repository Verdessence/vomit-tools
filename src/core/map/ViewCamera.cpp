//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See ViewCamera.h.
//
//===========================================================================//
#include "ViewCamera.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace vt::map
{

namespace
{

constexpr double DEGREES = std::numbers::pi / 180.0;

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t CViewCamera::GetForward() const
{
	const double flYaw = m_flYaw * DEGREES;
	const double flPitch = m_flPitch * DEGREES;
	return { std::cos( flPitch ) * std::cos( flYaw ), std::cos( flPitch ) * std::sin( flYaw ), -std::sin( flPitch ) };
}

//-----------------------------------------------------------------------------
// Purpose: Level with the ground whatever the pitch, as Hammer's camera never rolls.
//-----------------------------------------------------------------------------
Point_t CViewCamera::GetRight() const
{
	const double flYaw = m_flYaw * DEGREES;
	return { std::sin( flYaw ), -std::cos( flYaw ), 0.0 };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Point_t CViewCamera::GetUp() const
{
	return Cross( GetRight(), GetForward() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CViewCamera::LookAt( Point_t eye, Point_t target )
{
	m_Eye = eye;
	const Point_t d = Subtract( target, eye );
	const double flFlat = std::hypot( d[ 0 ], d[ 1 ] );
	if ( flFlat == 0.0 && d[ 2 ] == 0.0 )
	{
		return;
	}
	if ( flFlat > 0.0 )
	{
		m_flYaw = std::atan2( d[ 1 ], d[ 0 ] ) / DEGREES;
	}
	m_flPitch = std::clamp( -std::atan2( d[ 2 ], flFlat ) / DEGREES, -89.0, 89.0 );
}

//-----------------------------------------------------------------------------
// Purpose: Source's angles for the axis (yaw, and pitch straight up or down), with the eye far
//          enough back that everything is in front of it.
//-----------------------------------------------------------------------------
void CViewCamera::LookAlongAxis( Point_t centre, Point_t forward, double flScale, double flDepth )
{
	m_flOrthoScale = flScale;
	m_flPitch = forward[ 2 ] < -0.5 ? 90.0 : forward[ 2 ] > 0.5 ? -90.0
																: 0.0;
	// Looking up or down, the yaw sets which way right is: +X, as the top view shows it.
	m_flYaw = std::abs( forward[ 2 ] ) > 0.5 ? 90.0 : std::atan2( forward[ 1 ], forward[ 0 ] ) / DEGREES;
	m_flNear = 1.0;
	m_flFar = 2.0 * flDepth + 2.0;
	m_Eye = Subtract( centre, Scale( GetForward(), flDepth + 1.0 ) );
}

//-----------------------------------------------------------------------------
// Purpose: With Hor+, m_flFov spans a 4:3 frame as tall as the image, which the image's own
//          width then widens (or narrows).
//-----------------------------------------------------------------------------
double CViewCamera::GetHorizontalFov() const
{
	const double flFov = std::clamp( m_flFov, 1.0, 179.0 );
	if ( !m_bHorPlus )
	{
		return flFov;
	}
	const double flAspect = static_cast<double>( std::max( m_nWidth, 1 ) ) / static_cast<double>( std::max( m_nHeight, 1 ) );
	return std::clamp( 2.0 * std::atan( std::tan( flFov * DEGREES / 2.0 ) * flAspect * 0.75 ) / DEGREES, 1.0, 179.0 );
}

//-----------------------------------------------------------------------------
// Purpose: The horizontal field of view sets x; y follows the image's shape.
//-----------------------------------------------------------------------------
std::array<double, 2> CViewCamera::GetFocal() const
{
	const double flX = 1.0 / std::tan( GetHorizontalFov() * DEGREES / 2.0 );
	return { flX, flX * static_cast<double>( std::max( m_nWidth, 1 ) ) / static_cast<double>( std::max( m_nHeight, 1 ) ) };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::array<float, 16> CViewCamera::GetViewProjection() const
{
	const Point_t f = GetForward();
	const Point_t r = GetRight();
	const Point_t u = GetUp();
	const auto [ flFx, flFy ] = GetFocal();
	const double n = m_flNear;
	const double fa = m_flFar;
	// Eye space: x right, y up, looking down -z.
	const double view[ 3 ][ 4 ] = {
		{ r[ 0 ], r[ 1 ], r[ 2 ], -Dot( r, m_Eye ) },
		{ u[ 0 ], u[ 1 ], u[ 2 ], -Dot( u, m_Eye ) },
		{ -f[ 0 ], -f[ 1 ], -f[ 2 ], Dot( f, m_Eye ) },
	};
	double rows[ 4 ][ 4 ] = {};
	if ( IsOrthographic() )
	{
		// OpenGL's orthographic projection: w stays 1.
		const double flSx = 2.0 * m_flOrthoScale / std::max( m_nWidth, 1 );
		const double flSy = 2.0 * m_flOrthoScale / std::max( m_nHeight, 1 );
		for ( int c = 0; c < 4; c++ )
		{
			rows[ 0 ][ c ] = flSx * view[ 0 ][ c ];
			rows[ 1 ][ c ] = flSy * view[ 1 ][ c ];
			rows[ 2 ][ c ] = -2.0 / ( fa - n ) * view[ 2 ][ c ] + ( c == 3 ? -( fa + n ) / ( fa - n ) : 0.0 );
			rows[ 3 ][ c ] = c == 3 ? 1.0 : 0.0;
		}
	}
	else
	{
		const double flA = -( fa + n ) / ( fa - n );
		const double flB = -2.0 * fa * n / ( fa - n );
		for ( int c = 0; c < 4; c++ )
		{
			rows[ 0 ][ c ] = flFx * view[ 0 ][ c ];
			rows[ 1 ][ c ] = flFy * view[ 1 ][ c ];
			rows[ 2 ][ c ] = flA * view[ 2 ][ c ] + ( c == 3 ? flB : 0.0 );
			rows[ 3 ][ c ] = -view[ 2 ][ c ];
		}
	}
	std::array<float, 16> matrix{};
	for ( int c = 0; c < 4; c++ )
	{
		for ( int r2 = 0; r2 < 4; r2++ )
		{
			matrix[ static_cast<std::size_t>( c * 4 + r2 ) ] = static_cast<float>( rows[ r2 ][ c ] );
		}
	}
	return matrix;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::array<double, 3>> CViewCamera::Project( Point_t p ) const
{
	const Point_t d = Subtract( p, m_Eye );
	const double flDepth = Dot( d, GetForward() );
	if ( flDepth < m_flNear )
	{
		return std::nullopt;
	}
	if ( IsOrthographic() )
	{
		const double flZ = ( flDepth - m_flNear ) / ( m_flFar - m_flNear );
		return std::array<double, 3>{ Dot( d, GetRight() ) * m_flOrthoScale + 0.5 * m_nWidth, 0.5 * m_nHeight - Dot( d, GetUp() ) * m_flOrthoScale, flZ };
	}
	const auto [ flFx, flFy ] = GetFocal();
	const double flX = flFx * Dot( d, GetRight() ) / flDepth;
	const double flY = flFy * Dot( d, GetUp() ) / flDepth;
	// The same depth the projection gives: the clip z over w, from -1..1 to 0..1.
	const double flZ = ( ( m_flFar + m_flNear ) / ( m_flFar - m_flNear ) - 2.0 * m_flFar * m_flNear / ( ( m_flFar - m_flNear ) * flDepth ) );
	return std::array<double, 3>{ ( flX + 1.0 ) * 0.5 * m_nWidth, ( 1.0 - flY ) * 0.5 * m_nHeight, flZ * 0.5 + 0.5 };
}

//-----------------------------------------------------------------------------
// Purpose: Share the small projection margin between tool edges and filled polygons.
//-----------------------------------------------------------------------------
double CViewCamera::ToolNearDistance( Point_t p ) const
{
	return Dot( Subtract( p, m_Eye ), GetForward() ) - m_flNear * 1.01;
}

//-----------------------------------------------------------------------------
// Purpose: Clip a tool edge before projection, including edges crossing behind the eye.
//-----------------------------------------------------------------------------
std::optional<std::pair<std::array<double, 3>, std::array<double, 3>>> CViewCamera::ProjectLine( Point_t a, Point_t b ) const
{
	const double flA = ToolNearDistance( a );
	const double flB = ToolNearDistance( b );
	if ( flA < 0 && flB < 0 )
		return std::nullopt;
	if ( ( flA < 0 ) != ( flB < 0 ) )
		( flA < 0 ? a : b ) = Add( a, Scale( Subtract( b, a ), flA / ( flA - flB ) ) );
	const auto pa = Project( a );
	const auto pb = Project( b );
	if ( !pa || !pb )
		return std::nullopt;
	return std::pair{ *pa, *pb };
}

//-----------------------------------------------------------------------------
// Purpose: Preserve the visible part of a polygon even when some corners are behind the eye.
//-----------------------------------------------------------------------------
std::vector<std::array<double, 3>> CViewCamera::ProjectPolygon( std::span<const Point_t> points ) const
{
	std::vector<std::array<double, 3>> projected;
	if ( points.empty() )
		return projected;
	Point_t previous = points.back();
	double flPrevious = ToolNearDistance( previous );
	for ( const Point_t &p : points )
	{
		const double flDistance = ToolNearDistance( p );
		if ( ( flDistance < 0 ) != ( flPrevious < 0 ) )
		{
			const Point_t cut = Add( previous, Scale( Subtract( p, previous ), flPrevious / ( flPrevious - flDistance ) ) );
			if ( const auto at = Project( cut ) )
				projected.push_back( *at );
		}
		if ( flDistance >= 0 )
		{
			if ( const auto at = Project( p ) )
				projected.push_back( *at );
		}
		previous = p;
		flPrevious = flDistance;
	}
	return projected;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::pair<Point_t, Point_t> CViewCamera::Ray( double x, double y ) const
{
	if ( IsOrthographic() )
	{
		const Point_t from = Add( Add( m_Eye, Scale( GetRight(), ( x - 0.5 * m_nWidth ) / m_flOrthoScale ) ), Scale( GetUp(), ( 0.5 * m_nHeight - y ) / m_flOrthoScale ) );
		return { from, GetForward() };
	}
	const auto [ flFx, flFy ] = GetFocal();
	const double flNx = ( x / std::max( m_nWidth, 1 ) ) * 2.0 - 1.0;
	const double flNy = 1.0 - ( y / std::max( m_nHeight, 1 ) ) * 2.0;
	const Point_t vecDir = Add( Add( GetForward(), Scale( GetRight(), flNx / flFx ) ), Scale( GetUp(), flNy / flFy ) );
	return { m_Eye, Normalized( vecDir ) };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CViewCamera::CanSee( const Box_t &box ) const
{
	return GetFrustum().CanSee( box );
}

//-----------------------------------------------------------------------------
// Purpose: The axes, the side planes' inward normals (perspective) or the image's half sizes
//          (orthographic), and the near and far distances.
//-----------------------------------------------------------------------------
CViewFrustum CViewCamera::GetFrustum() const
{
	CViewFrustum frustum;
	frustum.m_Eye = m_Eye;
	frustum.m_Forward = GetForward();
	frustum.m_Right = GetRight();
	frustum.m_Up = GetUp();
	frustum.m_flNear = m_flNear;
	frustum.m_flFar = m_flFar;
	frustum.m_bOrthographic = IsOrthographic();
	if ( frustum.m_bOrthographic )
	{
		frustum.m_flHalfWidth = 0.5 * m_nWidth / m_flOrthoScale;
		frustum.m_flHalfHeight = 0.5 * m_nHeight / m_flOrthoScale;
		return frustum;
	}
	const auto [ flFx, flFy ] = GetFocal();
	const Point_t f = frustum.m_Forward, r = frustum.m_Right, u = frustum.m_Up;
	frustum.m_Sides = {
		Normalized( Add( Scale( f, 1.0 / flFx ), r ) ),
		Normalized( Subtract( Scale( f, 1.0 / flFx ), r ) ),
		Normalized( Add( Scale( f, 1.0 / flFy ), u ) ),
		Normalized( Subtract( Scale( f, 1.0 / flFy ), u ) ),
	};
	return frustum;
}

//-----------------------------------------------------------------------------
// Purpose: Out when every corner is beyond one plane (near, far, a side), or (orthographic) the
//          same side of the image's rectangle.
//-----------------------------------------------------------------------------
bool CViewFrustum::CanSee( const Box_t &box ) const
{
	if ( box.IsEmpty() )
	{
		return false;
	}
	std::array<Point_t, 8> corners;
	for ( std::size_t i = 0; i < 8; i++ )
	{
		corners[ i ] = Subtract( Point_t{ ( i & 1 ) ? box.m_Maxs[ 0 ] : box.m_Mins[ 0 ], ( i & 2 ) ? box.m_Maxs[ 1 ] : box.m_Mins[ 1 ], ( i & 4 ) ? box.m_Maxs[ 2 ] : box.m_Mins[ 2 ] }, m_Eye );
	}
	if ( m_bOrthographic )
	{
		for ( const auto &[ axis, flHalf ] : { std::pair{ m_Right, m_flHalfWidth }, std::pair{ m_Up, m_flHalfHeight } } )
		{
			if ( std::ranges::all_of( corners, [ &, axis = axis, flHalf = flHalf ]( const Point_t &d ) { return Dot( d, axis ) > flHalf; } ) ||
				std::ranges::all_of( corners, [ &, axis = axis, flHalf = flHalf ]( const Point_t &d ) { return Dot( d, axis ) < -flHalf; } ) )
			{
				return false;
			}
		}
		return true;
	}
	const auto allOutside = [ & ]( auto &&distance ) { return std::ranges::all_of( corners, distance ); };
	if ( allOutside( [ & ]( const Point_t &d ) { return Dot( d, m_Forward ) - m_flNear < 0.0; } ) || allOutside( [ & ]( const Point_t &d ) { return m_flFar - Dot( d, m_Forward ) < 0.0; } ) )
	{
		return false;
	}
	for ( const Point_t &side : m_Sides )
	{
		if ( allOutside( [ & ]( const Point_t &d ) { return Dot( d, side ) < 0.0; } ) )
		{
			return false;
		}
	}
	return true;
}

} // namespace vt::map
