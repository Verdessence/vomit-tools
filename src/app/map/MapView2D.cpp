//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapView2D.h. Colours and grid rules are Hammer++'s (MapConstants.h).
//
//===========================================================================//
#include "MapView2D.h"
#include "MapBrushEdit.h"
#include <QHideEvent>
#include "map/Entities.h"
#include "map/Edit.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>
#include <unordered_map>

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QCursor>
#include <QPixmap>
#include <QRegion>
#include <QPainterPath>
#include <QScrollBar>
#include <QWheelEvent>

#include "Preferences.h"
#include "map/Cordon.h"
#include "map/Helpers.h"
#include "map/Displacement.h"
#include "map/Vertex.h"
#include "map/MapConstants.h"
#include "map/MapDocument.h"
#include "map/MapEditor.h"
#include "map/MapRenderData.h"
#include "map/MapResources.h"
#include "map/MapView3D.h"
#include "map/MapSplineTool.h"
#include "map/MapTerrain.h"
#include "map/Spline.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose: The arrow across a box's side or corner, where it is held (-1, 0 or 1 across and
//          down the widget).
//-----------------------------------------------------------------------------
Qt::CursorShape SizeCursor( QPoint where )
{
	if ( where.x() != 0 && where.y() != 0 )
		return where.x() == where.y() ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
	return where.x() == 0 ? Qt::SizeVerCursor : Qt::SizeHorCursor;
}

// The 2D cut's handles, a side in pixels.
constexpr double CUT_HANDLE = 10.0;
// The walking player's box on screen, pixels, from which its model is drawn in it.
constexpr double WALKER_MODEL_PIXELS = 12.0;

constexpr std::uint32_t NO_OBJECT = ~0u;
constexpr int SCROLLBAR_SIZE = 14;
constexpr int DRAG_THRESHOLD = 3;
// The room an entity's name may take above its box and to the right of its left edge, pixels.
constexpr double NAME_ROOM_UP = 24.0;
constexpr double NAME_ROOM_RIGHT = 600.0;

//-----------------------------------------------------------------------------
// Purpose: The points' convex hull, counter-clockwise (Andrew's monotone chain).
//-----------------------------------------------------------------------------
QPolygonF ConvexHull( std::vector<QPointF> points )
{
	std::ranges::sort( points, []( const QPointF &a, const QPointF &b ) { return a.x() < b.x() || ( a.x() == b.x() && a.y() < b.y() ); } );
	if ( points.size() < 3 )
		return QPolygonF{ points.begin(), points.end() };
	auto cross = []( const QPointF &o, const QPointF &a, const QPointF &b ) { return ( a.x() - o.x() ) * ( b.y() - o.y() ) - ( a.y() - o.y() ) * ( b.x() - o.x() ); };
	std::vector<QPointF> hull( points.size() * 2 );
	std::size_t n = 0;
	for ( const QPointF &p : points )
	{
		while ( n >= 2 && cross( hull[ n - 2 ], hull[ n - 1 ], p ) <= 0.0 )
			n--;
		hull[ n++ ] = p;
	}
	const std::size_t nLower = n + 1;
	for ( auto it = points.rbegin() + 1; it != points.rend(); ++it )
	{
		while ( n >= nLower && cross( hull[ n - 2 ], hull[ n - 1 ], *it ) <= 0.0 )
			n--;
		hull[ n++ ] = *it;
	}
	hull.resize( n - 1 );
	return QPolygonF{ hull.begin(), hull.end() };
}

//-----------------------------------------------------------------------------
// Purpose: Whether two rectangles overlap, counting lines and points (zero width or height),
//          which QRectF::intersects leaves out.
//-----------------------------------------------------------------------------
bool Overlaps( const QRectF &a, const QRectF &b )
{
	return a.left() <= b.right() && b.left() <= a.right() && a.top() <= b.bottom() && b.top() <= a.bottom();
}

//-----------------------------------------------------------------------------
// Purpose: Distance in pixels from p to the segment a-b.
//-----------------------------------------------------------------------------
double DistanceToSegment( QPointF p, QPointF a, QPointF b )
{
	const QPointF ab = b - a;
	const double flLength = QPointF::dotProduct( ab, ab );
	const double t = flLength > 0.0 ? std::clamp( QPointF::dotProduct( p - a, ab ) / flLength, 0.0, 1.0 ) : 0.0;
	const QPointF d = p - ( a + ab * t );
	return std::sqrt( QPointF::dotProduct( d, d ) );
}

//-----------------------------------------------------------------------------
// Purpose: Preferences > Maps, which most of what a 2D view draws follows.
//-----------------------------------------------------------------------------
const MapPreferences_t &Look()
{
	return CPreferences::Instance().GetMapPreferences();
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's eight handles round a box, just outside its corners and sides, each with
//          where it is (-1, 0 or 1 across and down).
//-----------------------------------------------------------------------------
std::array<std::pair<QPoint, QRectF>, 8> HandlesOf( const QRectF &box )
{
	std::array<std::pair<QPoint, QRectF>, 8> handles;
	const double h = Look().m_nHandleSize;
	const double flOut = h / 2.0 + 2.0;
	std::size_t n = 0;
	for ( int ix = -1; ix <= 1; ix++ )
	{
		for ( int iy = -1; iy <= 1; iy++ )
		{
			if ( ix == 0 && iy == 0 )
			{
				continue;
			}
			const double x = ix < 0 ? box.left() - flOut : ix > 0 ? box.right() + flOut
																  : box.center().x();
			const double y = iy < 0 ? box.top() - flOut : iy > 0 ? box.bottom() + flOut
																 : box.center().y();
			handles[ n++ ] = { QPoint{ ix, iy }, QRectF{ x - h / 2.0, y - h / 2.0, h, h } };
		}
	}
	return handles;
}

//-----------------------------------------------------------------------------
// Purpose: A handle with the margin round it that still takes the mouse (Preferences).
//-----------------------------------------------------------------------------
QRectF Reached( const QRectF &handle )
{
	const double fl = Look().m_nHandleReach;
	return handle.adjusted( -fl, -fl, fl, fl );
}

//-----------------------------------------------------------------------------
// Purpose: A turn's cursor (Qt has none): three quarters of a circle and an arrowhead, white
//          over black so it shows on the grid and on the brushes alike.
//-----------------------------------------------------------------------------
const QCursor &RotateCursor()
{
	static const QCursor cursor = [] {
		QPixmap pixmap( 24, 24 );
		pixmap.fill( Qt::transparent );
		QPainter painter( &pixmap );
		painter.setRenderHint( QPainter::Antialiasing, true );
		// Most of a circle, round from the top left, and an arrowhead where it stops.
		const QRectF ring{ 4.5, 4.5, 15, 15 };
		QPainterPath path;
		path.arcMoveTo( ring, 135 );
		path.arcTo( ring, 135, -270 );
		const double flEnd = ( 135.0 - 270.0 ) * std::numbers::pi / 180.0;
		const QPointF end{ 12 + 7.5 * std::cos( flEnd ), 12 - 7.5 * std::sin( flEnd ) };
		const QPointF along{ std::sin( flEnd ), std::cos( flEnd ) }; // clockwise on screen
		const QPointF out{ std::cos( flEnd ), -std::sin( flEnd ) };
		QPolygonF head;
		head << end + along * 4.5 << end - out * 4.0 << end + out * 4.0;
		for ( const auto &[ flWidth, color ] : { std::pair{ 4.5, QColor{ Qt::black } }, std::pair{ 2.0, QColor{ Qt::white } } } )
		{
			painter.setPen( QPen{ color, flWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin } );
			painter.setBrush( Qt::NoBrush );
			painter.drawPath( path );
			painter.setPen( QPen{ color, flWidth - 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin } );
			painter.setBrush( color );
			painter.drawPolygon( head );
		}
		return QCursor{ pixmap, 12, 12 };
	}();
	return cursor;
}

//-----------------------------------------------------------------------------
// Purpose: Which of the eight handles an edit mode uses: resizing all of them, turning the
//          corners, shearing the sides.
//-----------------------------------------------------------------------------
bool HandleInMode( QPoint where, MapEditMode_t nMode )
{
	const bool bCorner = where.x() != 0 && where.y() != 0;
	return nMode == MapEditMode_t::MAP_EDIT_MODE_RESIZE || ( nMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE ) == bCorner;
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's handles drawn round box: squares to resize, circles to turn, squares at the
//          sides' middles to shear (Hammer++'s).
//-----------------------------------------------------------------------------
void PaintHandles( QPainter &painter, const QRectF &box, MapEditMode_t nMode = MapEditMode_t::MAP_EDIT_MODE_RESIZE )
{
	painter.setPen( QPen{ Qt::black, 0 } );
	painter.setBrush( Look().m_Colors.m_ToolHandle );
	for ( const auto &[ where, handle ] : HandlesOf( box ) )
	{
		if ( !HandleInMode( where, nMode ) )
		{
			continue;
		}
		switch ( nMode )
		{
			case MapEditMode_t::MAP_EDIT_MODE_RESIZE: painter.drawRect( handle ); break;
			case MapEditMode_t::MAP_EDIT_MODE_ROTATE:
				// A hollow ring (Verd), a little bigger than the squares.
				painter.setRenderHint( QPainter::Antialiasing, true );
				painter.setBrush( Qt::NoBrush );
				painter.setPen( QPen{ Look().m_Colors.m_ToolHandle, 2.0 } );
				painter.drawEllipse( handle.adjusted( -2, -2, 2, 2 ) );
				painter.setPen( QPen{ Qt::black, 0 } );
				painter.setBrush( Look().m_Colors.m_ToolHandle );
				painter.setRenderHint( QPainter::Antialiasing, false );
				break;
			case MapEditMode_t::MAP_EDIT_MODE_SHEAR: painter.drawRect( handle ); break;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: A box's width and height written above it and to its left, as Hammer shows them.
//-----------------------------------------------------------------------------
void PaintSizes( QPainter &painter, const QRectF &box, QPointF size, const QColor &color )
{
	painter.setPen( color );
	const QString szWidth = QString::number( std::lround( size.x() ) );
	const QString szHeight = QString::number( std::lround( size.y() ) );
	const QFontMetrics metrics = painter.fontMetrics();
	painter.drawText( QPointF{ box.center().x() - metrics.horizontalAdvance( szWidth ) / 2.0, box.top() - 10.0 }, szWidth );
	painter.drawText( QPointF{ box.left() - metrics.horizontalAdvance( szHeight ) - 10.0, box.center().y() + metrics.ascent() / 2.0 }, szHeight );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QColor ToColor( const std::array<std::uint8_t, 3> &color )
{
	return QColor{ color[ 0 ], color[ 1 ], color[ 2 ] };
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Each kind of line is left out once it would come closer than Hammer++'s smallest
//          spacing in pixels.
//-----------------------------------------------------------------------------
GridPlan_t PlanGrid( double flPixelsPerUnit, int nGridSize, int nHighlightEvery, bool bHideSmall, double flHideBelowPixels )
{
	// Without HideSmallGrid lines still stop where they would be closer than a pixel.
	const double flHideBelow = bHideSmall ? std::max( flHideBelowPixels, 1.0 ) : 1.0;
	auto shown = [ flPixelsPerUnit, flHideBelow ]( double flSpacing ) {
		return flSpacing * flPixelsPerUnit >= flHideBelow ? flSpacing : 0.0;
	};
	GridPlan_t plan;
	plan.m_flBase = shown( nGridSize );
	plan.m_flHighlight = shown( static_cast<double>( nGridSize ) * std::max( nHighlightEvery, 1 ) );
	// "Highlight every 64 units" only adds lines while the grid is finer than 64.
	plan.m_flSixtyFour = nGridSize < 64 ? shown( 64.0 ) : 0.0;
	plan.m_fl1024 = shown( 1024.0 );
	return plan;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapView2D::CMapView2D( CMapEditor &editor, MapViewType_t nType, QWidget *pParent )
	: CMapView( editor, pParent ),
	  m_nType( nType )
{
	setMouseTracking( true );
	setAttribute( Qt::WA_OpaquePaintEvent );
	// A cursor of its own, or the one the splitter's bar set would stay on the way in.
	setCursor( Qt::ArrowCursor );
	m_pHorizontal = new QScrollBar( Qt::Horizontal, this );
	m_pVertical = new QScrollBar( Qt::Vertical, this );
	for ( QScrollBar *pBar : { m_pHorizontal, m_pVertical } )
	{
		pBar->setFocusPolicy( Qt::NoFocus );
		pBar->setRange( static_cast<int>( -mapstyle::WORLD_LIMIT ), static_cast<int>( mapstyle::WORLD_LIMIT ) );
		connect( pBar, &QScrollBar::valueChanged, this, [ this ] {
			if ( !m_bUpdatingScrollBars )
			{
				SetCenter( { static_cast<double>( m_pHorizontal->value() ), -static_cast<double>( m_pVertical->value() ) } );
			}
		} );
	}
	Rebuild();
	Fit();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapView2D::GetAxis( int nIndex ) const
{
	switch ( m_nType )
	{
		case MapViewType_t::MAP_VIEW_TYPE_FRONT: return nIndex == 0 ? 1 : 2;
		case MapViewType_t::MAP_VIEW_TYPE_SIDE: return nIndex == 0 ? 0 : 2;
		default: return nIndex == 0 ? 0 : 1;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QPointF CMapView2D::Flatten( const vt::map::Point_t &p ) const
{
	return { p[ static_cast<std::size_t>( GetAxis( 0 ) ) ], p[ static_cast<std::size_t>( GetAxis( 1 ) ) ] };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::SetType( MapViewType_t nType )
{
	if ( !Is2DView( nType ) || nType == m_nType )
	{
		return;
	}
	m_nType = nType;
	m_pBuiltFor = nullptr;
	Rebuild();
	Fit();
}

//-----------------------------------------------------------------------------
// Purpose: Projects every solid's edges (displacements' grids included) and every point
//          entity's box onto the view's axes, once per scene. Edges that land on each other,
//          or on a point, are kept once.
//-----------------------------------------------------------------------------
void CMapView2D::Rebuild()
{
	const vt::map::CScene *pScene = GetDocument().GetScene();
	std::shared_ptr<const vt::map::CMapMesh> pProps = m_Editor.GetResources().GetProps();
	if ( pScene == m_pBuiltFor && pProps == m_pProps )
	{
		return;
	}
	// The same map edited: only what the edits changed is projected again, while what is left
	// behind stays under a third of the segments.
	if ( pScene && m_pBuiltFor && pProps == m_pProps && pScene->m_pMesh.get() == m_pBuiltMesh && ( GetDocument().GetGeometryPreviewBase() || m_nStaleSegments * 3 < m_Segments.size() ) )
	{
		Patch( *pScene );
		return;
	}
	// Built again only to drop stale segments (the same map, the same props): where the edited
	// objects were and are is all that changed for the layer.
	const bool bCompacting = pScene && m_pBuiltFor && pProps == m_pProps && pScene->m_pMesh.get() == m_pBuiltMesh;
	std::vector<std::uint32_t> edited;
	if ( bCompacting )
	{
		edited = std::move( m_PendingObjects );
		for ( const std::uint32_t n : edited )
		{
			if ( n < m_ObjectIndex.size() && m_ObjectIndex[ n ] != NO_OBJECT )
			{
				m_ChangedLooks.emplace_back( LooksOf( m_Objects[ m_ObjectIndex[ n ] ] ), m_Objects[ m_ObjectIndex[ n ] ].m_bPointEntity );
			}
			AddLayerExtras( n, m_ChangedLooks );
		}
	}
	else
	{
		m_ChangedLooks.clear();
		m_bLayerWhole = true;
	}
	m_pBuiltMesh = pScene ? pScene->m_pMesh.get() : nullptr;
	m_PendingObjects.clear();
	m_nStaleSegments = 0;
	m_pBuiltFor = pScene;
	m_pProps = std::move( pProps );
	for ( QScrollBar *pBar : { m_pHorizontal, m_pVertical } )
	{
		pBar->setRange( static_cast<int>( -GetWorldLimit() ), static_cast<int>( GetWorldLimit() ) );
	}
	m_Objects.clear();
	m_Segments.clear();
	m_ObjectIndex.clear();
	if ( !pScene )
	{
		update();
		return;
	}
	m_ObjectIndex.assign( pScene->GetObjectCount(), NO_OBJECT );
	const vt::map::CMapMesh &mesh = pScene->GetMesh();
	for ( std::uint32_t i = 0; i < pScene->m_Solids.size(); i++ )
	{
		// Edited solids' lines come from the edit mesh.
		if ( pScene->IsEditedSolid( i ) )
		{
			PlaceSolid( *pScene, i );
			continue;
		}
		const vt::map::MeshRange_t range = i < mesh.m_SolidLines.size() ? mesh.m_SolidLines[ i ] : vt::map::MeshRange_t{};
		PlaceSolid( *pScene, i, mesh, range );
	}
	for ( std::size_t e = 0; e < pScene->m_Entities.size(); e++ )
	{
		PlaceEntity( *pScene, e );
	}
	const auto a0 = static_cast<std::size_t>( GetAxis( 0 ) );
	const auto a1 = static_cast<std::size_t>( GetAxis( 1 ) );
	// Props and instances: each one's edges lie together in its mesh, and its box becomes the
	// box around them.
	auto lines = [ & ]( const vt::map::CMapMesh &mesh, bool bInstances ) {
		for ( std::uint32_t k = 0; k + 1 < mesh.m_Lines.size(); )
		{
			const std::uint32_t nObject = mesh.m_Vertices[ mesh.m_Lines[ k ] ].m_nObject;
			const std::uint32_t nFirst = k;
			double x0 = std::numeric_limits<double>::max(), y0 = x0, x1 = -x0, y1 = -x0;
			for ( ; k + 1 < mesh.m_Lines.size() && mesh.m_Vertices[ mesh.m_Lines[ k ] ].m_nObject == nObject; k += 2 )
			{
				for ( const std::uint32_t nVertex : { mesh.m_Lines[ k ], mesh.m_Lines[ k + 1 ] } )
				{
					const vt::CVec3 &p = mesh.m_Vertices[ nVertex ].m_vecPosition;
					const std::array<double, 3> at{ p.m_flX, p.m_flY, p.m_flZ };
					x0 = std::min( x0, at[ a0 ] );
					x1 = std::max( x1, at[ a0 ] );
					y0 = std::min( y0, at[ a1 ] );
					y1 = std::max( y1, at[ a1 ] );
				}
			}
			if ( nObject < m_ObjectIndex.size() && m_ObjectIndex[ nObject ] != NO_OBJECT )
			{
				MapFlatObject_t &object = m_Objects[ m_ObjectIndex[ nObject ] ];
				( bInstances ? object.m_nFirstInstanceLine : object.m_nFirstModelLine ) = nFirst / 2;
				( bInstances ? object.m_nInstanceLineCount : object.m_nModelLineCount ) = ( k - nFirst ) / 2;
				object.m_Bounds = QRectF{ QPointF{ x0, y0 }, QPointF{ x1, y1 } };
			}
		}
	};
	if ( m_pProps )
	{
		lines( *m_pProps, false );
	}
	lines( pScene->GetInstanceMesh(), true );
	for ( const std::uint32_t n : edited )
	{
		if ( n < m_ObjectIndex.size() && m_ObjectIndex[ n ] != NO_OBJECT )
		{
			m_ChangedLooks.emplace_back( LooksOf( m_Objects[ m_ObjectIndex[ n ] ] ), m_Objects[ m_ObjectIndex[ n ] ].m_bPointEntity );
		}
	}
	update();
}

//-----------------------------------------------------------------------------
// Purpose: A solid's edges projected onto the view's axes, from range of mesh's lines. Edges that
//          land on each other, or on a point, are kept once. It takes the place it had among
//          the objects, or a new one.
//-----------------------------------------------------------------------------
void CMapView2D::PlaceSolid( const vt::map::CScene &scene, std::uint32_t nSolid, const vt::map::CMapMesh &mesh, vt::map::MeshRange_t range )
{
	const vt::map::SolidGeometry_t &geometry = scene.m_Solids[ nSolid ];
	const std::uint32_t nObject = scene.SolidObject( nSolid );
	if ( geometry.m_Faces.empty() || scene.m_Map.m_Solids[ nSolid ].m_bDeleted )
	{
		return;
	}
	const auto a0 = static_cast<std::size_t>( GetAxis( 0 ) );
	const auto a1 = static_cast<std::size_t>( GetAxis( 1 ) );
	MapFlatObject_t object;
	object.m_nObject = nObject;
	object.m_bInvalid = !geometry.IsValid();
	object.m_Bounds = QRectF{ QPointF{ geometry.m_Bounds.m_Mins[ a0 ], geometry.m_Bounds.m_Mins[ a1 ] }, QPointF{ geometry.m_Bounds.m_Maxs[ a0 ], geometry.m_Bounds.m_Maxs[ a1 ] } };
	object.m_nFirstSegment = static_cast<std::uint32_t>( m_Segments.size() );
	std::vector<std::array<std::int64_t, 4>> keys;
	for ( std::uint32_t k = 0; k < range.m_nCount; k++ )
	{
		const vt::CVec3 &a = mesh.m_Vertices[ mesh.m_Lines[ ( range.m_nFirst + k ) * 2 ] ].m_vecPosition;
		const vt::CVec3 &b = mesh.m_Vertices[ mesh.m_Lines[ ( range.m_nFirst + k ) * 2 + 1 ] ].m_vecPosition;
		const std::array<float, 3> pa{ a.m_flX, a.m_flY, a.m_flZ };
		const std::array<float, 3> pb{ b.m_flX, b.m_flY, b.m_flZ };
		// Sixteenths of a unit are as close as two edges need to be to count as one.
		std::array<std::int64_t, 4> key{ std::llround( pa[ a0 ] * 16.0 ), std::llround( pa[ a1 ] * 16.0 ), std::llround( pb[ a0 ] * 16.0 ), std::llround( pb[ a1 ] * 16.0 ) };
		if ( key[ 0 ] == key[ 2 ] && key[ 1 ] == key[ 3 ] )
		{
			continue;
		}
		if ( std::pair{ key[ 2 ], key[ 3 ] } < std::pair{ key[ 0 ], key[ 1 ] } )
		{
			key = { key[ 2 ], key[ 3 ], key[ 0 ], key[ 1 ] };
		}
		keys.push_back( key );
	}
	std::ranges::sort( keys );
	keys.erase( std::unique( keys.begin(), keys.end() ), keys.end() );
	for ( const auto &key : keys )
	{
		m_Segments.emplace_back( static_cast<double>( key[ 0 ] ) / 16.0, static_cast<double>( key[ 1 ] ) / 16.0, static_cast<double>( key[ 2 ] ) / 16.0, static_cast<double>( key[ 3 ] ) / 16.0 );
	}
	object.m_nSegmentCount = static_cast<std::uint32_t>( m_Segments.size() ) - object.m_nFirstSegment;
	Place( object );
}

//-----------------------------------------------------------------------------
// Purpose: An edited solid: its lines in the edit mesh.
//-----------------------------------------------------------------------------
void CMapView2D::PlaceSolid( const vt::map::CScene &scene, std::uint32_t nSolid )
{
	if ( !scene.IsEditedSolid( nSolid ) )
	{
		const vt::map::CMapMesh &mesh = scene.GetMesh();
		PlaceSolid( scene, nSolid, mesh, nSolid < mesh.m_SolidLines.size() ? mesh.m_SolidLines[ nSolid ] : vt::map::MeshRange_t{} );
		return;
	}
	const vt::map::CMapMesh &edits = scene.GetSolidMesh( nSolid );
	const auto it = std::ranges::lower_bound( edits.m_SolidIndices, nSolid );
	const vt::map::MeshRange_t range = it != edits.m_SolidIndices.end() && *it == nSolid ? edits.m_SolidLines[ static_cast<std::size_t>( it - edits.m_SolidIndices.begin() ) ] : vt::map::MeshRange_t{};
	PlaceSolid( scene, nSolid, edits, range );
}

//-----------------------------------------------------------------------------
// Purpose: A point entity's box (brush entities show as their solids).
//-----------------------------------------------------------------------------
void CMapView2D::PlaceEntity( const vt::map::CScene &scene, std::size_t nEntity )
{
	if ( !scene.m_Entities[ nEntity ].m_bPoint || scene.m_Map.m_Entities[ nEntity ].m_bDeleted )
	{
		return;
	}
	const auto a0 = static_cast<std::size_t>( GetAxis( 0 ) );
	const auto a1 = static_cast<std::size_t>( GetAxis( 1 ) );
	const vt::map::Box_t box = scene.GetEntityBox( nEntity );
	MapFlatObject_t object;
	object.m_nObject = scene.EntityObject( nEntity );
	object.m_bPointEntity = true;
	object.m_Bounds = QRectF{ QPointF{ box.m_Mins[ a0 ], box.m_Mins[ a1 ] }, QPointF{ box.m_Maxs[ a0 ], box.m_Maxs[ a1 ] } };
	Place( object );
}

//-----------------------------------------------------------------------------
// Purpose: An object into the list: in the place it had (what its segments were becomes
//          stale), or a new one. A prop's or an instance's lines stay with it.
//-----------------------------------------------------------------------------
void CMapView2D::Place( MapFlatObject_t object )
{
	if ( object.m_nObject >= m_ObjectIndex.size() )
	{
		m_ObjectIndex.resize( object.m_nObject + 1, NO_OBJECT );
	}
	std::uint32_t &nIndex = m_ObjectIndex[ object.m_nObject ];
	if ( nIndex == NO_OBJECT )
	{
		nIndex = static_cast<std::uint32_t>( m_Objects.size() );
		m_Objects.push_back( object );
		return;
	}
	MapFlatObject_t &old = m_Objects[ nIndex ];
	m_nStaleSegments += old.m_nSegmentCount;
	object.m_nFirstModelLine = old.m_nFirstModelLine;
	object.m_nModelLineCount = old.m_nModelLineCount;
	object.m_nFirstInstanceLine = old.m_nFirstInstanceLine;
	object.m_nInstanceLineCount = old.m_nInstanceLineCount;
	old = object;
}

//-----------------------------------------------------------------------------
// Purpose: The objects edits changed since the view last drew, placed again.
//-----------------------------------------------------------------------------
void CMapView2D::Patch( const vt::map::CScene &scene )
{
	m_pBuiltFor = &scene;
	std::ranges::sort( m_PendingObjects );
	m_PendingObjects.erase( std::unique( m_PendingObjects.begin(), m_PendingObjects.end() ), m_PendingObjects.end() );
	// Where each was is drawn again, then where it is now. While a drag moves objects the layer
	// leaves them out: only where each was before it started counts.
	const CMapDocument &document = GetDocument();
	const bool bDragging = document.GetGeometryPreviewBase() != nullptr;
	const auto looks = [ & ]( std::uint32_t n ) {
		if ( bDragging && std::ranges::binary_search( document.GetPreviewObjects(), n ) )
		{
			const auto at = std::ranges::lower_bound( m_PreviewSeen, n );
			if ( at != m_PreviewSeen.end() && *at == n )
			{
				return;
			}
			m_PreviewSeen.insert( at, n );
		}
		if ( n < m_ObjectIndex.size() && m_ObjectIndex[ n ] != NO_OBJECT )
		{
			const MapFlatObject_t &object = m_Objects[ m_ObjectIndex[ n ] ];
			m_ChangedLooks.emplace_back( LooksOf( object ), object.m_bPointEntity );
		}
		AddLayerExtras( n, m_ChangedLooks );
	};
	for ( const std::uint32_t n : m_PendingObjects )
	{
		looks( n );
	}
	for ( const std::uint32_t n : m_PendingObjects )
	{
		if ( n >= scene.GetObjectCount() )
		{
			continue;
		}
		if ( scene.IsSolidObject( n ) )
		{
			PlaceSolid( scene, scene.GetIndex( n ) );
		}
		else
		{
			PlaceEntity( scene, scene.GetIndex( n ) );
		}
		looks( n );
	}
	m_PendingObjects.clear();
}

//-----------------------------------------------------------------------------
// Purpose: Its box, and for an entity the helpers it may draw when selected (radii, lines to
//          its targets) and the path lines to and from it.
//-----------------------------------------------------------------------------
QRectF CMapView2D::LooksOf( const MapFlatObject_t &object ) const
{
	QRectF looks = object.m_Bounds.normalized();
	const vt::map::CScene *pScene = GetDocument().GetScene();
	if ( !object.m_bPointEntity || !pScene || object.m_nObject >= pScene->GetObjectCount() || pScene->IsSolidObject( object.m_nObject ) )
	{
		return looks;
	}
	const std::size_t nEntity = pScene->GetIndex( object.m_nObject );
	// By hand: a rect of no size (a point) is null, and united() leaves those out.
	const auto add = [ & ]( const vt::map::Point_t &p ) {
		const QPointF at = Flatten( p );
		looks.setLeft( std::min( looks.left(), at.x() ) );
		looks.setRight( std::max( looks.right(), at.x() ) );
		looks.setTop( std::min( looks.top(), at.y() ) );
		looks.setBottom( std::max( looks.bottom(), at.y() ) );
	};
	if ( nEntity < pScene->m_Entities.size() )
	{
		const vt::map::EntityVisual_t &visual = pScene->m_Entities[ nEntity ];
		for ( const double flRadius : visual.m_Spheres )
		{
			if ( flRadius > 0.0 )
			{
				const QPointF centre = Flatten( visual.m_Origin );
				looks = looks.united( QRectF{ centre.x() - flRadius, centre.y() - flRadius, 2.0 * flRadius, 2.0 * flRadius } );
			}
		}
		for ( const vt::map::HelperLine_t &helper : GetDocument().GetHelpers( nEntity ).m_Lines )
		{
			add( helper.m_From );
			add( helper.m_To );
		}
	}
	// A sprite's picture (shown while it is selected), as big as its texture makes it.
	if ( const auto &pSprites = m_Editor.GetRenderData().GetSprites() )
	{
		for ( const vt::map::SpritePlacement_t &sprite : *pSprites )
		{
			if ( sprite.m_nObject == object.m_nObject )
			{
				const QPointF centre = Flatten( sprite.m_Origin );
				const double flHalf = std::max( sprite.m_flHalfWidth, sprite.m_flHalfHeight );
				looks = looks.united( QRectF{ centre.x() - flHalf, centre.y() - flHalf, 2.0 * flHalf, 2.0 * flHalf } );
			}
		}
	}
	for ( const vt::map::PathLink_t &link : GetDocument().GetPathLinks() )
	{
		if ( link.m_nFrom != nEntity && link.m_nTo != nEntity )
		{
			continue;
		}
		for ( const vt::map::HelperLine_t &line : link.m_Lines )
		{
			add( line.m_From );
			add( line.m_To );
		}
	}
	return looks;
}

//-----------------------------------------------------------------------------
// Purpose: What the layer drew for an object past its box, as it was drawn.
//-----------------------------------------------------------------------------
void CMapView2D::AddLayerExtras( std::uint32_t nObject, std::vector<std::pair<QRectF, bool>> &out ) const
{
	const auto first = std::ranges::lower_bound( m_LayerExtras, nObject, {}, []( const auto &extra ) { return extra.first; } );
	for ( auto it = first; it != m_LayerExtras.end() && it->first == nObject; ++it )
	{
		out.emplace_back( it->second, false );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The edited objects' places, and those of the objects selected or shown since the
//          layer was drawn, or not any more, as pixels with room for their handles, vertices and
//          names. All of it when that would be most of the view anyway.
//-----------------------------------------------------------------------------
std::optional<QRegion> CMapView2D::ChangedPart( bool bPreviewFlipped )
{
	const CMapDocument &document = GetDocument();
	const vt::map::CScene *pScene = document.GetScene();
	if ( m_bLayerWhole || !pScene || m_LayerShown.size() > pScene->GetObjectCount() )
	{
		return std::nullopt;
	}
	std::vector<std::pair<QRectF, bool>> changed = m_ChangedLooks;
	const auto looks = [ & ]( std::uint32_t n ) {
		if ( n < m_ObjectIndex.size() && m_ObjectIndex[ n ] != NO_OBJECT )
		{
			const MapFlatObject_t &object = m_Objects[ m_ObjectIndex[ n ] ];
			changed.emplace_back( LooksOf( object ), object.m_bPointEntity );
		}
		AddLayerExtras( n, changed );
	};
	std::vector<std::uint32_t> selection = document.GetSelection();
	std::ranges::sort( selection );
	std::vector<std::uint32_t> flipped;
	std::ranges::set_symmetric_difference( selection, m_LayerSelection, std::back_inserter( flipped ) );
	for ( const std::uint32_t n : flipped )
	{
		looks( n );
	}
	// A drag starting leaves its objects out of the layer (they are drawn over it as they move);
	// one ending puts them back.
	if ( bPreviewFlipped )
	{
		for ( const std::uint32_t n : m_LayerPreview )
		{
			looks( n );
		}
		for ( const std::uint32_t n : document.GetPreviewObjects() )
		{
			looks( n );
		}
	}
	// Objects new since are among the edited ones.
	for ( std::uint32_t n = 0; n < m_LayerShown.size(); n++ )
	{
		if ( ( document.IsShown( n ) ? 1 : 0 ) != m_LayerShown[ n ] )
		{
			looks( n );
		}
	}
	const MapPreferences_t &look = Look();
	const double flMargin = look.m_nHandleSize + look.m_nVertexSize + 3.0;
	const bool bNames = m_Editor.GetSettings().m_bNames && m_flZoom * 16.0 >= look.m_nNamesFromPixels;
	const QRectF view = rect();
	const double flMost = view.width() * view.height() / 2.0;
	double flArea = 0.0;
	QRegion region;
	for ( const auto &[ box, bPoint ] : changed )
	{
		QRectF pixels = QRectF{ ToWidget( box.topLeft() ), ToWidget( box.bottomRight() ) }.normalized().adjusted( -flMargin, -flMargin, flMargin, flMargin );
		if ( bPoint && bNames )
		{
			pixels.adjust( 0.0, -NAME_ROOM_UP, NAME_ROOM_RIGHT, NAME_ROOM_UP );
		}
		pixels = pixels.intersected( view );
		if ( pixels.isEmpty() )
		{
			continue;
		}
		flArea += pixels.width() * pixels.height();
		if ( flArea > flMost )
		{
			return std::nullopt;
		}
		region += pixels.toAlignedRect();
	}
	return region;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::ObjectsChanged( const std::vector<std::uint32_t> &objects )
{
	m_PendingObjects.insert( m_PendingObjects.end(), objects.begin(), objects.end() );
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::Fit()
{
	const vt::map::CScene *pScene = GetDocument().GetScene();
	if ( !pScene || pScene->m_Bounds.IsEmpty() || width() < 16 || height() < 16 )
	{
		SetCenter( {} );
		return;
	}
	const QPointF mins = Flatten( pScene->m_Bounds.m_Mins );
	const QPointF maxs = Flatten( pScene->m_Bounds.m_Maxs );
	const double flWidth = std::max( maxs.x() - mins.x(), 64.0 );
	const double flHeight = std::max( maxs.y() - mins.y(), 64.0 );
	m_flZoom = std::clamp( std::min( ( width() - SCROLLBAR_SIZE ) / flWidth, ( height() - SCROLLBAR_SIZE ) / flHeight ) * 0.9, Look().m_flZoomSmallest, Look().m_flZoomLargest );
	SetCenter( ( mins + maxs ) / 2.0 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::SetZoom( double flZoom )
{
	m_flZoom = std::clamp( flZoom, Look().m_flZoomSmallest, Look().m_flZoomLargest );
	UpdateScrollBars();
	m_Editor.ShowZoom( m_flZoom );
	update();
}

//-----------------------------------------------------------------------------
// Purpose: Zooms by flFactor, keeping the map point under at (a widget point) where it is.
//-----------------------------------------------------------------------------
void CMapView2D::Zoom( double flFactor, std::optional<QPointF> at )
{
	const QPointF pivot = at.value_or( QPointF{ width() / 2.0, height() / 2.0 } );
	const QPointF before = ToMap( pivot );
	m_flZoom = std::clamp( m_flZoom * flFactor, Look().m_flZoomSmallest, Look().m_flZoomLargest );
	const QPointF after = ToMap( pivot );
	SetCenter( m_Center + ( before - after ) );
	m_Editor.ShowZoom( m_flZoom );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::SetCenter( QPointF center )
{
	const double flLimit = GetWorldLimit();
	m_Center = QPointF{ std::clamp( center.x(), -flLimit, flLimit ), std::clamp( center.y(), -flLimit, flLimit ) };
	UpdateScrollBars();
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::CenterOn( const vt::map::Box_t &box )
{
	if ( !box.IsEmpty() )
	{
		SetCenter( Flatten( box.GetCenter() ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QPointF CMapView2D::ToMap( QPointF at ) const
{
	return { m_Center.x() + ( at.x() - width() / 2.0 ) / m_flZoom, m_Center.y() - ( at.y() - height() / 2.0 ) / m_flZoom };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QPointF CMapView2D::ToWidget( QPointF map ) const
{
	return { ( map.x() - m_Center.x() ) * m_flZoom + width() / 2.0, height() / 2.0 - ( map.y() - m_Center.y() ) * m_flZoom };
}

//-----------------------------------------------------------------------------
// Purpose: The map units the widget shows.
//-----------------------------------------------------------------------------
QRectF CMapView2D::GetVisible() const
{
	return QRectF{ ToMap( QPointF{ 0, static_cast<double>( height() ) } ), ToMap( QPointF{ static_cast<double>( width() ), 0 } ) }.normalized();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::UpdateScrollBars()
{
	m_bUpdatingScrollBars = true;
	const int nPage = static_cast<int>( std::max( 1.0, width() / m_flZoom ) );
	m_pHorizontal->setPageStep( nPage );
	m_pVertical->setPageStep( static_cast<int>( std::max( 1.0, height() / m_flZoom ) ) );
	m_pHorizontal->setSingleStep( std::max( 1, static_cast<int>( Look().m_nScrollStep / m_flZoom ) ) );
	m_pVertical->setSingleStep( std::max( 1, static_cast<int>( Look().m_nScrollStep / m_flZoom ) ) );
	m_pHorizontal->setValue( static_cast<int>( std::lround( m_Center.x() ) ) );
	m_pVertical->setValue( static_cast<int>( -std::lround( m_Center.y() ) ) );
	m_bUpdatingScrollBars = false;
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's colours: the selection's, else the object's line colour (MapLineColors).
//-----------------------------------------------------------------------------
QColor CMapView2D::ColorOf( const MapFlatObject_t &object ) const
{
	if ( GetDocument().IsSelected( object.m_nObject ) )
	{
		return Look().m_Colors.m_Selection;
	}
	return m_pLineColors && object.m_nObject < m_pLineColors->size() ? ToColor( ( *m_pLineColors )[ object.m_nObject ] ) : Look().m_Colors.m_Brush;
}

//-----------------------------------------------------------------------------
// Purpose: Lines every so many units, from finest to coarsest, then the axes.
//-----------------------------------------------------------------------------
void CMapView2D::PaintGrid( QPainter &painter, const QRectF &all ) const
{
	const MapViewSettings_t &settings = m_Editor.GetSettings();
	// The map can't reach past its limit, so neither does the grid: a line stops at the edge,
	// and beyond it there is only the background, or the grid again in a colour of its own.
	const double flLimit = GetWorldLimit();
	const QRectF inside{ -flLimit, -flLimit, 2.0 * flLimit, 2.0 * flLimit };
	const QRectF visible = all.intersected( inside );
	auto lines = [ & ]( const QRectF &area, double flSpacing, const QColor &color ) {
		if ( flSpacing <= 0.0 )
		{
			return;
		}
		const QRectF edge = QRectF{ ToWidget( area.topLeft() ), ToWidget( area.bottomRight() ) }.normalized();
		std::vector<QLineF> found;
		for ( double x = std::ceil( area.left() / flSpacing ) * flSpacing; x <= area.right(); x += flSpacing )
		{
			const double flPixel = std::round( ToWidget( { x, 0 } ).x() ) + 0.5;
			found.emplace_back( flPixel, edge.top(), flPixel, edge.bottom() );
		}
		for ( double y = std::ceil( area.top() / flSpacing ) * flSpacing; y <= area.bottom(); y += flSpacing )
		{
			const double flPixel = std::round( ToWidget( { 0, y } ).y() ) + 0.5;
			found.emplace_back( edge.left(), flPixel, edge.right(), flPixel );
		}
		painter.setPen( QPen{ color, 0 } );
		painter.drawLines( found.data(), static_cast<int>( found.size() ) );
	};
	const GridPlan_t plan = PlanGrid( m_flZoom, settings.m_nGridSize, settings.m_nHighlightEvery, settings.m_bHideSmallGrid, Look().m_flHideGridBelow );
	if ( settings.m_bShowGrid && Look().m_bGridBeyond && visible != all )
	{
		// Clipped to what lies outside the map, so the lines inside keep their own colours.
		QRegion outside{ rect() };
		if ( !visible.isEmpty() )
		{
			const QRectF edge = QRectF{ ToWidget( visible.topLeft() ), ToWidget( visible.bottomRight() ) }.normalized();
			outside -= QRegion{ edge.toAlignedRect() };
		}
		const QColor beyond = Look().m_Colors.m_GridBeyond;
		painter.save();
		painter.setClipRegion( outside, Qt::IntersectClip );
		lines( all, plan.m_flBase, beyond );
		lines( all, plan.m_flSixtyFour, beyond.lighter( 150 ) );
		lines( all, plan.m_flHighlight, beyond.lighter( 150 ) );
		lines( all, plan.m_fl1024, beyond.lighter( 200 ) );
		painter.restore();
	}
	if ( visible.isEmpty() )
	{
		return;
	}
	const QRectF edge = QRectF{ ToWidget( visible.topLeft() ), ToWidget( visible.bottomRight() ) }.normalized();
	if ( settings.m_bShowGrid )
	{
		const MapColors_t &colors = Look().m_Colors;
		lines( visible, plan.m_flBase, colors.m_Grid );
		lines( visible, plan.m_flSixtyFour, colors.m_GridHighlight );
		lines( visible, plan.m_flHighlight, colors.m_GridHighlight );
		lines( visible, plan.m_fl1024, colors.m_Grid1024 );
	}
	// The axes show with or without the grid.
	painter.setPen( QPen{ Look().m_Colors.m_Axis, 0 } );
	const QPointF origin = ToWidget( { 0, 0 } );
	const double flX = std::round( origin.x() ) + 0.5;
	const double flY = std::round( origin.y() ) + 0.5;
	painter.drawLine( QLineF{ flX, edge.top(), flX, edge.bottom() } );
	painter.drawLine( QLineF{ edge.left(), flY, edge.right(), flY } );
}

//-----------------------------------------------------------------------------
// Purpose: Shown, and kept by the 2D Cut panel's cut.
//-----------------------------------------------------------------------------
bool CMapView2D::IsDrawn( std::uint32_t nObject ) const
{
	const CMapDocument &document = GetDocument();
	if ( !document.IsShown( nObject ) )
		return false;
	const MapViewCut_t &cut = m_Editor.GetSettings().m_Cut2D;
	return !cut.IsOn() || cut.Keeps( document.GetObjectBounds( nObject ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double CMapView2D::GetWorldLimit() const
{
	const vt::map::CScene *pScene = GetDocument().GetScene();
	return pScene ? pScene->m_flWorldLimit : mapstyle::WORLD_LIMIT;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapView2D::IsTexturedModel( const MapFlatObject_t &object, const QRectF &box ) const
{
	return object.m_nModelLineCount > 0 && m_Editor.GetSettings().m_bModels2D && Look().m_bTexturedModels2D && std::max( box.width(), box.height() ) >= Look().m_nModelsFromPixels;
}

//-----------------------------------------------------------------------------
// Purpose: The selected props big enough to show their models, drawn textured by the software
//          renderer looking straight along this view's axis, over the grid and under every
//          line. The others are PaintObjects' edges, as Hammer draws props until they are
//          selected.
//-----------------------------------------------------------------------------
void CMapView2D::PaintModels( QPainter &painter ) const
{
	const CMapDocument &document = GetDocument();
	const vt::map::CScene *pScene = document.GetScene();
	if ( !pScene )
	{
		return;
	}
	const MapFrame_t frame = m_Editor.GetRenderData().GetShared();
	if ( !frame.m_pMaterials )
	{
		return;
	}
	const bool bModels = m_pProps && frame.m_pPropMesh && m_Editor.GetSettings().m_bModels2D && Look().m_bTexturedModels2D;
	// Which models show is worked out for the whole view, so a part of it drawn again can take
	// the picture as it was.
	const QRectF all = GetVisible();
	std::vector<std::uint8_t> flags( pScene->GetObjectCount(), 0 );
	bool bAny = false;
	for ( const MapFlatObject_t &object : m_Objects )
	{
		if ( !bModels || ( document.GetGeometryPreviewBase() && std::ranges::binary_search( document.GetPreviewObjects(), object.m_nObject ) ) || object.m_nModelLineCount == 0 || !Overlaps( object.m_Bounds, all ) || !IsDrawn( object.m_nObject ) || !document.IsSelected( object.m_nObject ) )
		{
			continue;
		}
		const QRectF box = QRectF{ ToWidget( object.m_Bounds.topLeft() ), ToWidget( object.m_Bounds.bottomRight() ) }.normalized();
		if ( IsTexturedModel( object, box ) )
		{
			flags[ object.m_nObject ] = vt::map::RASTER_OBJECT_SHOWN;
			bAny = true;
		}
	}
	// Selected sprites show their picture, as in the 3D views, facing this view.
	const auto &pSprites = m_Editor.GetRenderData().GetSprites();
	std::vector<vt::map::SpritePlacement_t> selected;
	if ( pSprites && !document.GetSelection().empty() )
	{
		for ( const vt::map::SpritePlacement_t &sprite : *pSprites )
		{
			if ( sprite.m_nObject < flags.size() && document.IsSelected( sprite.m_nObject ) && IsDrawn( sprite.m_nObject ) && !( document.GetGeometryPreviewBase() && std::ranges::binary_search( document.GetPreviewObjects(), sprite.m_nObject ) ) )
			{
				selected.push_back( sprite );
				flags[ sprite.m_nObject ] = vt::map::RASTER_OBJECT_SHOWN;
				bAny = true;
			}
		}
	}
	if ( !bAny )
	{
		return;
	}
	const qreal flRatio = devicePixelRatioF();
	ModelsKey_t key;
	key.m_pMesh = frame.m_pPropMesh.get();
	key.m_nMaterials = m_Editor.GetRenderData().GetPropMaterialsRevision();
	key.m_pSprites = selected.empty() ? nullptr : pSprites.get();
	for ( const auto &sprite : selected )
		if ( sprite.m_nMaterial < frame.m_pMaterials->size() )
			key.m_SpriteMaterials.push_back( ( *frame.m_pMaterials )[ sprite.m_nMaterial ] );
	key.m_pColors = frame.m_pFlatColors;
	key.m_Center = m_Center;
	key.m_flZoom = m_flZoom;
	key.m_Size = size();
	key.m_flRatio = flRatio;
	key.m_Flags = flags;
	if ( key == m_ModelsKey && !m_ModelsPicture.isNull() )
	{
		painter.drawImage( QPointF{ 0, 0 }, m_ModelsPicture );
		return;
	}
	vt::map::Point_t centre{};
	centre[ static_cast<std::size_t>( GetAxis( 0 ) ) ] = m_Center.x();
	centre[ static_cast<std::size_t>( GetAxis( 1 ) ) ] = m_Center.y();
	const vt::map::Point_t forward = m_nType == MapViewType_t::MAP_VIEW_TYPE_FRONT ? vt::map::Point_t{ -1, 0, 0 } : m_nType == MapViewType_t::MAP_VIEW_TYPE_SIDE ? vt::map::Point_t{ 0, 1, 0 }
																																								 : vt::map::Point_t{ 0, 0, -1 };
	vt::map::CViewCamera camera;
	camera.m_nWidth = std::max( 1, static_cast<int>( std::lround( width() * flRatio ) ) );
	camera.m_nHeight = std::max( 1, static_cast<int>( std::lround( height() * flRatio ) ) );
	camera.LookAlongAxis( centre, forward, m_flZoom * flRatio, GetWorldLimit() * 2.0 );
	vt::map::RasterScene_t scene;
	if ( bModels )
	{
		scene.m_Meshes.push_back( frame.m_pPropMesh.get() );
	}
	vt::map::Point_t right{};
	vt::map::Point_t up{};
	right[ static_cast<std::size_t>( GetAxis( 0 ) ) ] = 1.0;
	up[ static_cast<std::size_t>( GetAxis( 1 ) ) ] = 1.0;
	const vt::map::CMapMesh sprites = vt::map::BuildSpriteMesh( selected, right, up );
	if ( !selected.empty() )
	{
		scene.m_Meshes.push_back( &sprites );
	}
	scene.m_Materials = *frame.m_pMaterials;
	scene.m_ObjectFlags = flags;
	if ( frame.m_pFlatColors )
	{
		scene.m_ObjectColors = *frame.m_pFlatColors;
	}
	vt::map::RasterOptions_t options;
	options.m_Shade.m_nMode = vt::map::RasterMode_t::RASTER_MODE_TEXTURED;
	options.m_bTransparent = true;
	options.m_bSelectionEdges = false;
	vt::texture::CImage image;
	vt::map::RenderView( scene, camera, options, image );
	QImage picture = QImage( image.m_Pixels.data(), image.m_nWidth, image.m_nHeight, image.m_nWidth * 4, QImage::Format_RGBA8888 ).copy();
	picture.setDevicePixelRatio( flRatio );
	painter.drawImage( QPointF{ 0, 0 }, picture );
	m_ModelsPicture = std::move( picture );
	m_ModelsKey = std::move( key );
}

//-----------------------------------------------------------------------------
// Purpose: Every shown object in view, in batches of one colour; broken solids over the rest
//          (Hammer++ draws them over everything), and selected ones last, on top.
//-----------------------------------------------------------------------------
void CMapView2D::PaintObjects( QPainter &painter, const QRectF &visible, bool bPreviewOnly, bool bEverySelected, std::optional<QRectF> names ) const
{
	const CMapDocument &document = GetDocument();
	const vt::map::CScene *pScene = document.GetScene();
	if ( !pScene )
	{
		return;
	}
	if ( bPreviewOnly && document.GetEntityPreviewBase() )
	{
		const auto frame = m_Editor.GetRenderData().GetShared();
		painter.setPen( QPen{ Look().m_Colors.m_Selection, 1.0 } );
		if ( frame.m_pEntityPreviewMesh )
		{
			const auto &mesh = *frame.m_pEntityPreviewMesh;
			for ( std::size_t i = 0; i + 1 < mesh.m_Lines.size(); i += 2 )
				painter.drawLine( ToWidget( Flatten( vt::map::ToPoint( mesh.m_Vertices[ mesh.m_Lines[ i ] ].m_vecPosition ) ) ), ToWidget( Flatten( vt::map::ToPoint( mesh.m_Vertices[ mesh.m_Lines[ i + 1 ] ].m_vecPosition ) ) ) );
		}
		// The brushes being moved, turned or sheared, as they are now (that mesh has the
		// entities alone), and the selected entities' helpers (a radius being dragged).
		for ( const std::uint32_t nObject : document.GetPreviewObjects() )
		{
			if ( nObject >= pScene->GetObjectCount() || pScene->IsDeleted( nObject ) )
				continue;
			if ( pScene->IsSolidObject( nObject ) )
			{
				painter.setPen( QPen{ Look().m_Colors.m_Selection, 1.0 } );
				for ( const vt::map::FaceGeometry_t &face : pScene->m_Solids[ pScene->GetIndex( nObject ) ].m_Faces )
					for ( std::size_t n = 0; n < face.m_Points.size(); n++ )
						painter.drawLine( ToWidget( Flatten( face.m_Points[ n ] ) ), ToWidget( Flatten( face.m_Points[ ( n + 1 ) % face.m_Points.size() ] ) ) );
			}
			else if ( document.IsSelected( nObject ) )
				PaintEntityHelpers( painter, nObject );
		}
		return;
	}
	const MapViewSettings_t &settings = m_Editor.GetSettings();
	const MapPreferences_t &look = Look();
	struct Batch_t
	{
		QColor m_Color;
		std::vector<QLineF> m_Lines;
		std::vector<QRectF> m_Boxes;
		std::vector<QPointF> m_Points;
	};
	std::vector<Batch_t> batches;
	auto batchFor = [ & ]( const QColor &color ) -> Batch_t & {
		for ( Batch_t &batch : batches )
		{
			if ( batch.m_Color == color )
			{
				return batch;
			}
		}
		batches.push_back( { color, {}, {}, {} } );
		return batches.back();
	};
	std::vector<QPointF> vertices;
	std::vector<QLineF> handles;
	std::vector<const MapFlatObject_t *> invalid;
	std::vector<const MapFlatObject_t *> selected;
	const double flHalfHandle = look.m_nHandleSize / 2.0;
	auto add = [ & ]( const MapFlatObject_t &object, Batch_t &batch, bool bSelected ) {
		const QRectF bounds{ ToWidget( object.m_Bounds.topLeft() ), ToWidget( object.m_Bounds.bottomRight() ) };
		const QRectF box = bounds.normalized();
		if ( box.width() < 1.0 && box.height() < 1.0 )
		{
			// Smaller than a pixel: a dot is all there is to see.
			batch.m_Points.push_back( box.center() );
			return;
		}
		// An instance shows what it holds, at every size: in the func_instance's colour, or the
		// preferences' own.
		Batch_t &contents = !bSelected && look.m_bInstanceColor2D && object.m_nInstanceLineCount > 0 ? batchFor( look.m_Colors.m_Instance2D ) : batch;
		const vt::map::CMapMesh &instances = pScene->GetInstanceMesh();
		for ( std::uint32_t k = 0; k < object.m_nInstanceLineCount; k++ )
		{
			const std::uint32_t nLine = ( object.m_nFirstInstanceLine + k ) * 2;
			const vt::CVec3 &a = instances.m_Vertices[ instances.m_Lines[ nLine ] ].m_vecPosition;
			const vt::CVec3 &b = instances.m_Vertices[ instances.m_Lines[ nLine + 1 ] ].m_vecPosition;
			contents.m_Lines.emplace_back( ToWidget( Flatten( { a.m_flX, a.m_flY, a.m_flZ } ) ), ToWidget( Flatten( { b.m_flX, b.m_flY, b.m_flZ } ) ) );
		}
		// A prop big enough on screen shows its model (Shift+M): its edges, as Hammer draws props,
		// until it is selected, when it shows textured (PaintModels) inside its box; else its box.
		const bool bModel = object.m_nModelLineCount > 0 && settings.m_bModels2D && std::max( box.width(), box.height() ) >= look.m_nModelsFromPixels;
		const bool bTextured = bModel && bSelected && IsTexturedModel( object, box );
		const bool bBoxed = bTextured;
		if ( bModel && !bTextured && !bBoxed )
		{
			const vt::map::CMapMesh &props = *m_pProps;
			// Hammer++ draws a model's edges in a colour of their own; selected, they are red.
			Batch_t &edges = !bSelected && look.m_bModelColor2D ? batchFor( look.m_Colors.m_Model2D ) : batch;
			for ( std::uint32_t k = 0; k < object.m_nModelLineCount; k++ )
			{
				const std::uint32_t nLine = ( object.m_nFirstModelLine + k ) * 2;
				const vt::CVec3 &a = props.m_Vertices[ props.m_Lines[ nLine ] ].m_vecPosition;
				const vt::CVec3 &b = props.m_Vertices[ props.m_Lines[ nLine + 1 ] ].m_vecPosition;
				edges.m_Lines.emplace_back( ToWidget( Flatten( { a.m_flX, a.m_flY, a.m_flZ } ) ), ToWidget( Flatten( { b.m_flX, b.m_flY, b.m_flZ } ) ) );
			}
		}
		if ( bBoxed || ( !bModel && object.m_bPointEntity && object.m_nInstanceLineCount == 0 ) )
		{
			batch.m_Boxes.push_back( box.adjusted( 0.5, 0.5, -0.5, -0.5 ) );
		}
		const bool bCorners = settings.m_bDrawVertices && box.width() > look.m_nVerticesFromPixels && box.height() > look.m_nVerticesFromPixels;
		for ( std::uint32_t k = 0; k < object.m_nSegmentCount; k++ )
		{
			const QLineF &segment = m_Segments[ object.m_nFirstSegment + k ];
			const QLineF line{ ToWidget( segment.p1() ), ToWidget( segment.p2() ) };
			batch.m_Lines.push_back( line );
			if ( bCorners )
			{
				vertices.push_back( line.p1() );
				vertices.push_back( line.p2() );
			}
		}
		// The centre handle Hammer draws on every object big enough to have room for it.
		if ( settings.m_bCenterHandles && box.width() > look.m_nCenterHandlesFromPixels && box.height() > look.m_nCenterHandlesFromPixels )
		{
			const QPointF c = box.center();
			// Hammer++ draws the × in the object's own colour.
			std::vector<QLineF> &cross = look.m_bCenterHandlesOwnColor ? batch.m_Lines : handles;
			cross.emplace_back( c.x() - flHalfHandle, c.y() - flHalfHandle, c.x() + flHalfHandle, c.y() + flHalfHandle );
			cross.emplace_back( c.x() - flHalfHandle, c.y() + flHalfHandle, c.x() + flHalfHandle, c.y() - flHalfHandle );
		}
	};
	for ( const MapFlatObject_t &object : m_Objects )
	{
		if ( document.GetGeometryPreviewBase() && std::ranges::binary_search( document.GetPreviewObjects(), object.m_nObject ) != bPreviewOnly )
		{
			continue;
		}
		if ( !IsDrawn( object.m_nObject ) )
		{
			continue;
		}
		const bool bInside = Overlaps( object.m_Bounds, visible );
		if ( document.IsSelected( object.m_nObject ) )
		{
			if ( bInside || bEverySelected )
			{
				selected.push_back( &object );
			}
			continue;
		}
		if ( !bInside )
		{
			continue;
		}
		if ( object.m_bInvalid )
		{
			invalid.push_back( &object );
			continue;
		}
		add( object, batchFor( ColorOf( object ) ), false );
	}
	auto draw = [ & ]( const Batch_t &batch ) {
		painter.setPen( QPen{ batch.m_Color, 0 } );
		painter.setBrush( Qt::NoBrush );
		painter.drawLines( batch.m_Lines.data(), static_cast<int>( batch.m_Lines.size() ) );
		painter.drawRects( batch.m_Boxes.data(), static_cast<int>( batch.m_Boxes.size() ) );
		painter.drawPoints( batch.m_Points.data(), static_cast<int>( batch.m_Points.size() ) );
	};
	auto dots = [ & ] {
		if ( !vertices.empty() )
		{
			painter.setPen( QPen{ look.m_Colors.m_Vertex, static_cast<double>( look.m_nVertexSize ), Qt::SolidLine, Qt::SquareCap } );
			painter.drawPoints( vertices.data(), static_cast<int>( vertices.size() ) );
		}
		vertices.clear();
		if ( !handles.empty() )
		{
			painter.setPen( QPen{ look.m_Colors.m_CenterHandle, 0 } );
			painter.drawLines( handles.data(), static_cast<int>( handles.size() ) );
		}
		handles.clear();
	};
	// In an order of their own, not the objects': a part of the layer drawn again (fewer objects)
	// overlaps them as the whole does.
	std::ranges::sort( batches, []( const Batch_t &a, const Batch_t &b ) { return a.m_Color.rgba() < b.m_Color.rgba(); } );
	for ( const Batch_t &batch : batches )
	{
		draw( batch );
	}
	Batch_t broken{ look.m_Colors.m_Invalid, {}, {}, {} };
	for ( const MapFlatObject_t *pObject : invalid )
	{
		add( *pObject, broken, false );
	}
	draw( broken );
	dots();
	Batch_t chosen{ look.m_Colors.m_Selection, {}, {}, {} };
	for ( const MapFlatObject_t *pObject : selected )
	{
		add( *pObject, chosen, true );
	}
	draw( chosen );
	// Paths' lines to their next corner, selected or not.
	if ( settings.m_bHelpers )
	{
		for ( const vt::map::PathLink_t &link : document.GetPathLinks() )
		{
			if ( !IsDrawn( pScene->EntityObject( link.m_nFrom ) ) || !IsDrawn( pScene->EntityObject( link.m_nTo ) ) )
				continue;
			for ( const vt::map::HelperLine_t &line : link.m_Lines )
			{
				painter.setPen( QPen{ QColor{ line.m_Color.m_nR, line.m_Color.m_nG, line.m_Color.m_nB }, 0 } );
				painter.drawLine( ToWidget( Flatten( line.m_From ) ), ToWidget( Flatten( line.m_To ) ) );
			}
		}
	}
	// A selected entity's helpers (a light's falloff distances, say).
	for ( const MapFlatObject_t *pObject : selected )
	{
		if ( pObject->m_bPointEntity )
			PaintEntityHelpers( painter, pObject->m_nObject );
	}
	dots();

	// Entity names, where there's room for them.
	if ( settings.m_bNames && m_flZoom * 16.0 >= look.m_nNamesFromPixels )
	{
		QFont font = painter.font();
		font.setPointSizeF( std::max( 6.0, font.pointSizeF() * 0.8 ) );
		painter.setFont( font );
		for ( const MapFlatObject_t &object : m_Objects )
		{
			if ( !object.m_bPointEntity || !Overlaps( object.m_Bounds, names.value_or( visible ) ) || !IsDrawn( object.m_nObject ) )
			{
				continue;
			}
			const std::size_t nEntity = pScene->GetIndex( object.m_nObject );
			const vt::map::Entity_t &entity = pScene->m_Map.m_Entities[ nEntity ];
			// Hammer++'s: the class above the box and the targetname, if any, under it.
			const std::string_view szClass = entity.GetClassname();
			const std::string_view szName = entity.GetValue( "targetname" );
			const QRectF box = QRectF{ ToWidget( object.m_Bounds.topLeft() ), ToWidget( object.m_Bounds.bottomRight() ) }.normalized();
			painter.setPen( ColorOf( object ) );
			painter.drawText( QPointF{ box.left(), box.top() - 3.0 }, QString::fromUtf8( szClass.data(), static_cast<qsizetype>( szClass.size() ) ) );
			if ( !szName.empty() )
				painter.drawText( QPointF{ box.left(), box.bottom() + 3.0 + painter.fontMetrics().ascent() }, QString::fromUtf8( szName.data(), static_cast<qsizetype>( szName.size() ) ) );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: Its radii in its colour, each with its handle on the circle to the right, and the
//          other helpers (lines to its targets, cones, boxes) each in its own.
//-----------------------------------------------------------------------------
void CMapView2D::PaintEntityHelpers( QPainter &painter, std::uint32_t nObject ) const
{
	const vt::map::CScene *pScene = GetDocument().GetScene();
	if ( !pScene || !m_Editor.GetSettings().m_bHelpers || !m_pLineColors || nObject >= m_pLineColors->size() || pScene->IsSolidObject( nObject ) )
		return;
	const vt::map::EntityVisual_t &visual = pScene->m_Entities[ pScene->GetIndex( nObject ) ];
	const bool bOwnColor = Look().m_bSphereColor;
	painter.setPen( QPen{ bOwnColor ? Look().m_Colors.m_Sphere : ToColor( ( *m_pLineColors )[ nObject ] ), 0 } );
	const QPointF centre = ToWidget( Flatten( visual.m_Origin ) );
	for ( const double flRadius : visual.m_Spheres )
	{
		if ( flRadius > 0.0 )
			painter.drawEllipse( centre, flRadius * m_flZoom, flRadius * m_flZoom );
	}
	const double flHalf = Look().m_nHandleSize / 2.0;
	for ( const RadiusHandle_t &handle : GetRadiusHandles() )
	{
		if ( handle.m_nObject == nObject )
			painter.fillRect( QRectF{ handle.m_At.x() - flHalf, handle.m_At.y() - flHalf, flHalf * 2.0, flHalf * 2.0 }, bOwnColor ? Look().m_Colors.m_ToolHandle : painter.pen().color() );
	}
	for ( const vt::map::HelperLine_t &helper : GetDocument().GetHelpers( pScene->GetIndex( nObject ) ).m_Lines )
	{
		painter.setPen( QPen{ QColor{ helper.m_Color.m_nR, helper.m_Color.m_nG, helper.m_Color.m_nB }, 0 } );
		painter.drawLine( ToWidget( Flatten( helper.m_From ) ), ToWidget( Flatten( helper.m_To ) ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The selection's box with Hammer's handles and its size, and a box selection
//          being dragged or waiting for Enter.
//-----------------------------------------------------------------------------
void CMapView2D::PaintSelection( QPainter &painter ) const
{
	if ( m_Editor.GetTool() == MapTool_t::MAP_TOOL_BRUSH_EDIT )
		return;
	const CMapDocument &document = GetDocument();
	auto dotted = [ & ]( const QRectF &box ) {
		// Hammer++'s: dashes of the selection's red over the box's yellow.
		painter.setBrush( Qt::NoBrush );
		painter.setPen( QPen{ Look().m_Colors.m_ToolSelection, 0 } );
		painter.drawRect( box );
		painter.setPen( QPen{ Look().m_Colors.m_Selection, 0, Qt::DashLine } );
		painter.drawRect( box );
	};
	if ( !document.GetSelection().empty() )
	{
		const vt::map::Box_t bounds = document.GetSelectionBounds();
		if ( !bounds.IsEmpty() )
		{
			const QRectF box = RectOf( bounds );
			// Hammer++ fills each selected brush, not the selection's box: a solid's outline in a
			// view is the hull of its corners there.
			painter.setPen( Qt::NoPen );
			painter.setBrush( Look().m_Colors.m_SelectionFill );
			for ( const std::uint32_t nObject : document.GetSelection() )
			{
				if ( nObject >= m_ObjectIndex.size() || m_ObjectIndex[ nObject ] == ~0u )
					continue;
				const MapFlatObject_t &object = m_Objects[ m_ObjectIndex[ nObject ] ];
				if ( object.m_bPointEntity || object.m_nSegmentCount == 0 )
					continue;
				std::vector<QPointF> corners;
				corners.reserve( object.m_nSegmentCount * 2 );
				for ( std::uint32_t k = 0; k < object.m_nSegmentCount; k++ )
				{
					const QLineF &segment = m_Segments[ object.m_nFirstSegment + k ];
					corners.push_back( ToWidget( segment.p1() ) );
					corners.push_back( ToWidget( segment.p2() ) );
				}
				const QPolygonF hull = ConvexHull( std::move( corners ) );
				painter.drawPolygon( hull );
			}
			painter.setBrush( Qt::NoBrush );
			dotted( box );
			PaintHandles( painter, box, m_Editor.GetEditMode() );
			// Hammer++ shows the pivot in rotate mode only.
			if ( const std::optional<vt::map::Point_t> pivot = m_Editor.GetEditMode() == MapEditMode_t::MAP_EDIT_MODE_ROTATE ? GetShownPivot() : std::nullopt )
			{
				// A ring with a dot in it, a little bigger than the handles.
				const QPointF at = ToWidget( Flatten( *pivot ) );
				const double flRadius = Look().m_nHandleSize / 2.0 + 3.0;
				painter.setRenderHint( QPainter::Antialiasing, true );
				painter.setBrush( Qt::NoBrush );
				painter.setPen( QPen{ QColor{ 0, 0, 0, 160 }, 4.0 } );
				painter.drawEllipse( at, flRadius, flRadius );
				painter.setPen( QPen{ Look().m_Colors.m_Pivot, 2.0 } );
				painter.drawEllipse( at, flRadius, flRadius );
				painter.setBrush( Look().m_Colors.m_Pivot );
				painter.drawEllipse( at, 1.5, 1.5 );
				painter.setBrush( Qt::NoBrush );
				painter.setRenderHint( QPainter::Antialiasing, false );
			}
			// Its size on two sides, as Hammer shows it while selecting.
			PaintSizes( painter, box, Flatten( bounds.m_Maxs ) - Flatten( bounds.m_Mins ), Look().m_Colors.m_ToolHandle );
		}
	}
	if ( m_BoxFrom && m_PressAt != QPoint{} && !m_pMoveScene )
	{
		const QPointF now = mapFromGlobal( QCursor::pos() );
		dotted( QRectF{ ToWidget( *m_BoxFrom ), now }.normalized() );
	}
	else if ( m_PendingBox )
	{
		const QRectF box = QRectF{ ToWidget( m_PendingBox->topLeft() ), ToWidget( m_PendingBox->bottomRight() ) }.normalized();
		dotted( box );
		PaintHandles( painter, box );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Project portal edges the same way for drawing and picking.
//-----------------------------------------------------------------------------
CMapView::PortalProjection_t CMapView2D::PortalProjection() const
{
	return [ this ]( const vt::map::Point_t &a, const vt::map::Point_t &b ) -> std::optional<QLineF> {
		return QLineF( ToWidget( Flatten( a ) ), ToWidget( Flatten( b ) ) );
	};
}

//-----------------------------------------------------------------------------
// Purpose: The new box as Hammer's block tool draws it, with its handles and size; the entity
//          marker as lines across the view through where the entity will go.
//-----------------------------------------------------------------------------
void CMapView2D::PaintTools( QPainter &painter ) const
{
	m_Editor.GetBrushEdit().Paint( *const_cast<CMapView2D *>( this ), painter );
	const QColor &color = Look().m_Colors.m_ToolBlock;
	if ( const std::optional<std::vector<vt::map::Point_t>> &pointfile = GetDocument().GetPointfile(); pointfile && pointfile->size() >= 2 )
	{
		// The leak's line, from where vbsp started out to the entity, as Hammer draws it.
		QPolygonF line;
		for ( const vt::map::Point_t &p : *pointfile )
		{
			line << ToWidget( Flatten( p ) );
		}
		painter.setPen( QPen{ Look().m_Colors.m_Pointfile, 0 } );
		painter.drawPolyline( line );
	}
	if ( m_Editor.GetTool() == MapTool_t::MAP_TOOL_VERTEX )
	{
		PaintVertexHandles( painter );
	}
	const bool bCordonTool = m_Editor.GetTool() == MapTool_t::MAP_TOOL_CORDON;
	// The Terrain Generator's ground over its box (or under the spline tool laying out its
	// course), under the handles.
	if ( const auto &terrain = m_Editor.GetTerrainLines(); !terrain.empty() )
	{
		// Thousands of lines: one call, the ones off the view left out.
		std::vector<QLineF> lines;
		lines.reserve( terrain.size() );
		const QRectF shown = QRectF( rect() ).adjusted( -1.0, -1.0, 1.0, 1.0 );
		for ( const auto &[ a, b ] : terrain )
		{
			const QLineF line( ToWidget( Flatten( a ) ), ToWidget( Flatten( b ) ) );
			if ( shown.intersects( QRectF( line.p1(), line.p2() ).normalized().adjusted( -0.5, -0.5, 0.5, 0.5 ) ) )
				lines.push_back( line );
		}
		painter.setPen( QPen{ QColor{ 120, 230, 120, 150 }, 0.0 } );
		painter.drawLines( lines.data(), static_cast<int>( lines.size() ) );
	}
	if ( const std::optional<vt::map::Box_t> &newBox = m_Editor.GetNewBox() )
	{
		const QColor &boxColor = bCordonTool ? Look().m_Colors.m_Cordon : color;
		const QRectF box = RectOf( *newBox );
		painter.setPen( QPen{ boxColor, bCordonTool ? 2.0 : 0.0 } );
		painter.setBrush( Qt::NoBrush );
		painter.drawRect( box );
		PaintTerrainPoints( painter );
		painter.setPen( QPen{ boxColor, 0.0 } );
		painter.setBrush( Qt::NoBrush );
		PaintHandles( painter, box );
		PaintSizes( painter, box, Flatten( newBox->m_Maxs ) - Flatten( newBox->m_Mins ), boxColor );
	}
	else if ( const std::optional<MapGridPlane_t> &plane = m_Editor.GetNewBoxPlane(); plane && m_Editor.GetBlockBox() )
	{
		// A box standing on a turned plane: its edges as they lie, to look at. The 3D views
		// size it; a drag here begins a box along the axes instead.
		const vt::map::Box_t &turned = *m_Editor.GetBlockBox();
		auto corner = [ & ]( int n ) { return ToWidget( Flatten( plane->ToWorld( vt::map::Point_t{ ( n & 1 ) ? turned.m_Maxs[ 0 ] : turned.m_Mins[ 0 ], ( n & 2 ) ? turned.m_Maxs[ 1 ] : turned.m_Mins[ 1 ], ( n & 4 ) ? turned.m_Maxs[ 2 ] : turned.m_Mins[ 2 ] } ) ) ); };
		painter.setPen( QPen{ color, 0.0 } );
		for ( int n = 0; n < 8; n++ )
			for ( const int nBit : { 1, 2, 4 } )
				if ( ( n & nBit ) == 0 )
					painter.drawLine( corner( n ), corner( n | nBit ) );
	}
	if ( !bCordonTool && GetDocument().GetScene() )
	{
		// Hammer's thick red line round the cordon while it is on.
		painter.setPen( QPen{ Look().m_Colors.m_Cordon, 2.0 } );
		painter.setBrush( Qt::NoBrush );
		for ( const vt::map::Box_t &box : vt::map::ActiveCordonBoxes( GetDocument().GetScene()->m_Map ) )
		{
			painter.drawRect( RectOf( box ) );
		}
	}
	if ( const std::optional<CMapEditor::ClipLine_t> &clip = m_Editor.GetClipLine() )
	{
		// What the cut keeps, outlined in white over everything; the line itself with its ends
		// as handles in the view it was drawn in.
		if ( const std::shared_ptr<const vt::map::CScene> pPreview = m_Editor.GetClipPreview() )
		{
			painter.setPen( QPen{ color, 2.0 } );
			for ( const std::uint32_t nObject : pPreview->m_Changed )
			{
				if ( !pPreview->IsSolidObject( nObject ) || pPreview->IsDeleted( nObject ) )
				{
					continue;
				}
				for ( const vt::map::FaceGeometry_t &face : pPreview->m_Solids[ pPreview->GetIndex( nObject ) ].m_Faces )
				{
					for ( std::size_t i = 0; i < face.m_Points.size(); i++ )
					{
						painter.drawLine( ToWidget( Flatten( face.m_Points[ i ] ) ), ToWidget( Flatten( face.m_Points[ ( i + 1 ) % face.m_Points.size() ] ) ) );
					}
				}
			}
		}
		if ( clip->m_nAxis == 3 - GetAxis( 0 ) - GetAxis( 1 ) )
		{
			const QPointF from = ToWidget( Flatten( clip->m_From ) );
			const QPointF to = ToWidget( Flatten( clip->m_To ) );
			painter.setPen( QPen{ color, 0 } );
			painter.drawLine( from, to );
			painter.setBrush( Look().m_Colors.m_ToolHandle );
			painter.setPen( QPen{ Qt::black, 0 } );
			const double h = Look().m_nHandleSize;
			painter.drawRect( QRectF{ from.x() - h / 2, from.y() - h / 2, h, h } );
			painter.drawRect( QRectF{ to.x() - h / 2, to.y() - h / 2, h, h } );
		}
	}
	if ( const std::optional<vt::map::Point_t> &marker = m_Editor.GetEntityMarker() )
	{
		const QPointF at = ToWidget( Flatten( *marker ) );
		const QColor &markerColor = Look().m_Colors.m_EntityMarker;
		painter.setPen( QPen{ markerColor, 0, Qt::DotLine } );
		painter.drawLine( QPointF{ 0.0, at.y() }, QPointF{ static_cast<double>( width() ), at.y() } );
		painter.drawLine( QPointF{ at.x(), 0.0 }, QPointF{ at.x(), static_cast<double>( height() ) } );
		painter.setPen( QPen{ markerColor, 0 } );
		painter.setBrush( Qt::NoBrush );
		painter.drawRect( QRectF{ at.x() - 4.0, at.y() - 4.0, 8.0, 8.0 } );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The 3D view's camera as Blender draws one, seen from this axis: a pyramid from the eye
//          to a rectangle the shape of the 3D view, its field of view wide, with a triangle over
//          the rectangle's top for which way is up. It is the same size on screen at any zoom.
//-----------------------------------------------------------------------------
void CMapView2D::PaintCamera( QPainter &painter ) const
{
	if ( const CMapView3D *pWalker = m_Editor.GetWalkingView() )
	{
		PaintWalker( painter, *pWalker );
		return;
	}
	const std::optional<vt::map::CViewCamera> camera = m_Editor.GetCamera();
	if ( !camera )
	{
		return;
	}
	const MapPreferences_t &look = Look();
	const double flLength = look.m_nCameraPixels / std::max( m_flZoom, 1e-9 );
	if ( look.m_nCamera2D == MapCamera2D_t::MAP_CAMERA_2D_EYE )
	{
		// Hammer++'s: only with the camera tool, a circle at the eye and a dashed line ahead.
		if ( m_Editor.GetTool() != MapTool_t::MAP_TOOL_CAMERA )
			return;
		const QPointF eye = ToWidget( Flatten( camera->m_Eye ) );
		const QPointF ahead = ToWidget( Flatten( vt::map::Add( camera->m_Eye, vt::map::Scale( camera->GetForward(), flLength * 2.0 ) ) ) );
		painter.setRenderHint( QPainter::Antialiasing, true );
		painter.setBrush( Qt::NoBrush );
		painter.setPen( QPen{ look.m_Colors.m_Camera, 0, Qt::DashLine } );
		painter.drawLine( eye, ahead );
		painter.setPen( QPen{ look.m_Colors.m_CameraEye, 0 } );
		painter.drawEllipse( eye, 5.0, 5.0 );
		painter.setRenderHint( QPainter::Antialiasing, false );
		return;
	}
	const double flHalfWidth = flLength * std::tan( camera->GetHorizontalFov() * std::numbers::pi / 360.0 );
	const double flHalfHeight = flHalfWidth * std::max( camera->m_nHeight, 1 ) / std::max( camera->m_nWidth, 1 );
	const vt::map::Point_t forward = camera->GetForward();
	const vt::map::Point_t right = camera->GetRight();
	const vt::map::Point_t up = camera->GetUp();
	// A point on the rectangle's plane, so far right and up of its middle.
	auto at = [ & ]( double flRight, double flUp ) {
		const vt::map::Point_t p = vt::map::Add( vt::map::Add( vt::map::Add( camera->m_Eye, vt::map::Scale( forward, flLength ) ), vt::map::Scale( right, flRight ) ), vt::map::Scale( up, flUp ) );
		return ToWidget( Flatten( p ) );
	};
	const QPointF eye = ToWidget( Flatten( camera->m_Eye ) );
	const std::array<QPointF, 4> corners{ at( -flHalfWidth, flHalfHeight ), at( flHalfWidth, flHalfHeight ), at( flHalfWidth, -flHalfHeight ), at( -flHalfWidth, -flHalfHeight ) };
	// An orthographic camera is a box: its rectangle as big at the eye as ahead.
	const auto back = [ & ]( double flRight, double flUp ) { return ToWidget( Flatten( vt::map::Add( vt::map::Add( camera->m_Eye, vt::map::Scale( right, flRight ) ), vt::map::Scale( up, flUp ) ) ) ); };
	const std::array<QPointF, 4> from = camera->IsOrthographic() ? std::array<QPointF, 4>{ back( -flHalfWidth, flHalfHeight ), back( flHalfWidth, flHalfHeight ), back( flHalfWidth, -flHalfHeight ), back( -flHalfWidth, -flHalfHeight ) } : std::array<QPointF, 4>{ eye, eye, eye, eye };
	painter.setRenderHint( QPainter::Antialiasing, true );
	painter.setPen( QPen{ look.m_Colors.m_Camera, 0 } );
	painter.setBrush( Qt::NoBrush );
	for ( std::size_t i = 0; i < corners.size(); i++ )
	{
		painter.drawLine( from[ i ], corners[ i ] );
		painter.drawLine( corners[ i ], corners[ ( i + 1 ) % corners.size() ] );
		if ( camera->IsOrthographic() )
		{
			painter.drawLine( from[ i ], from[ ( i + 1 ) % from.size() ] );
		}
	}
	const std::array<QPointF, 3> top{ at( -flHalfWidth * 0.6, flHalfHeight * 1.1 ), at( flHalfWidth * 0.6, flHalfHeight * 1.1 ), at( 0.0, flHalfHeight * 1.1 + flHalfWidth * 0.5 ) };
	painter.setBrush( look.m_Colors.m_Camera );
	painter.drawPolygon( top.data(), static_cast<int>( top.size() ) );
	painter.setRenderHint( QPainter::Antialiasing, false );
}

//-----------------------------------------------------------------------------
// Purpose: The player walking, in the camera's place: the game's player model as its edges
//          (once read, and big enough on screen to tell), the box the game sweeps dashed
//          round it, and a line from the eye the way it looks.
//-----------------------------------------------------------------------------
void CMapView2D::PaintWalker( QPainter &painter, const CMapView3D &walker ) const
{
	const vt::map::MovementRules_t &rules = walker.GetWalkRules();
	const vt::map::CViewCamera camera = walker.GetCamera();
	// Where the camera's eye is between ticks, so the figure moves with it.
	vt::map::WalkState_t state = walker.GetWalkState();
	state.m_Origin = vt::map::Add( state.m_Origin, vt::map::Subtract( vt::map::SmoothEyeOf( rules, state ), vt::map::EyeOf( rules, state ) ) );
	const vt::map::Point_t mins = vt::map::Add( state.m_Origin, vt::map::HullMins( rules ) );
	const vt::map::Point_t maxs = vt::map::Add( state.m_Origin, vt::map::HullMaxs( rules, state.m_bDucked ) );
	const QRectF box = QRectF{ ToWidget( Flatten( mins ) ), ToWidget( Flatten( maxs ) ) }.normalized();
	const QColor &color = Look().m_Colors.m_Camera;
	// Under a dozen pixels the model is a smudge: the box says as much.
	const std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>> *pLines = nullptr;
	if ( std::max( box.width(), box.height() ) >= WALKER_MODEL_PIXELS )
		if ( const auto &lines = walker.GetWalkFigure().GetLines( state, camera.m_flYaw, camera.m_flPitch, walker.GetWalkSeconds() ); !lines.empty() )
			pLines = &lines;
	painter.setBrush( Qt::NoBrush );
	if ( pLines )
	{
		std::vector<QLineF> flat;
		flat.reserve( pLines->size() );
		for ( const auto &[ a, b ] : *pLines )
			flat.emplace_back( ToWidget( Flatten( a ) ), ToWidget( Flatten( b ) ) );
		painter.setPen( QPen{ color, 0 } );
		painter.drawLines( flat.data(), static_cast<int>( flat.size() ) );
	}
	QColor boxColor = color;
	if ( pLines )
		boxColor.setAlpha( 140 );
	painter.setPen( QPen{ boxColor, 0, pLines ? Qt::DashLine : Qt::SolidLine } );
	painter.drawRect( box );
	painter.setRenderHint( QPainter::Antialiasing, true );
	const QPointF eye = ToWidget( Flatten( camera.m_Eye ) );
	const double flAhead = std::max( rules.m_flHalfWidth * 3.0, Look().m_nCameraPixels / std::max( m_flZoom, 1e-9 ) );
	const QPointF ahead = ToWidget( Flatten( vt::map::Add( camera.m_Eye, vt::map::Scale( camera.GetForward(), flAhead ) ) ) );
	painter.setPen( QPen{ color, 0 } );
	painter.drawLine( eye, ahead );
	painter.setPen( QPen{ Look().m_Colors.m_CameraEye, 0 } );
	painter.drawEllipse( eye, 3.0, 3.0 );
	painter.setRenderHint( QPainter::Antialiasing, false );
}

//-----------------------------------------------------------------------------
// Purpose: Each point's size (a circle from above; from the side its width, and a cave's
//          height, where a bend shows the tunnels'), each path's curve as the spline tool
//          draws it, and the points' squares numbered as the panel's list, the chosen ones
//          light.
//-----------------------------------------------------------------------------
void CMapView2D::PaintTerrainPoints( QPainter &painter ) const
{
	const std::vector<vt::map::TerrainControlPoint_t> *pPoints = m_Editor.GetTerrainControlPoints();
	if ( !pPoints || pPoints->empty() )
		return;
	CMapTerrainPanel &panel = m_Editor.GetTerrain();
	const vt::map::TerrainParams_t params = panel.GetParams();
	const bool bCave = vt::map::IsCaveKind( params.m_nKind );
	const double flTunnel = bCave ? vt::map::TunnelHeight( params, *m_Editor.GetNewBox() ) : 0.0;
	const bool bFromAbove = GetAxis( 0 ) != 2 && GetAxis( 1 ) != 2;
	const QColor color{ 255, 170, 60 };
	painter.setRenderHint( QPainter::Antialiasing, true );
	painter.setBrush( Qt::NoBrush );
	painter.setPen( QPen{ color, 1.5 } );
	for ( const std::vector<vt::map::Point_t> &curve : panel.GetControlCurves() )
	{
		QPolygonF line;
		line.reserve( static_cast<qsizetype>( curve.size() ) );
		for ( const vt::map::Point_t &p : curve )
			line << ToWidget( Flatten( p ) );
		CMapSplineTool::DrawCurve( painter, line, false );
	}
	for ( const vt::map::TerrainControlPoint_t &point : *pPoints )
	{
		const double r = point.m_flWidth > 0.0 ? point.m_flWidth * 0.5 : params.m_flWidth * 0.5;
		const double h = !bCave ? 0.0 : point.m_flHeight > 0.0 ? point.m_flHeight
															   : flTunnel;
		const vt::map::Point_t mins = vt::map::Add( point.m_Position, { -r, -r, 0.0 } );
		const vt::map::Point_t maxs = vt::map::Add( point.m_Position, { r, r, h } );
		const QRectF hollow = QRectF{ ToWidget( Flatten( mins ) ), ToWidget( Flatten( maxs ) ) }.normalized();
		const QPointF at = ToWidget( Flatten( point.m_Position ) );
		painter.setPen( QPen{ color, 0, point.m_flWidth > 0.0 ? Qt::DashLine : Qt::DotLine } );
		if ( bFromAbove )
			painter.drawEllipse( hollow );
		else if ( h > 0.0 )
			painter.drawRect( hollow );
		else
			painter.drawLine( QPointF{ hollow.left(), at.y() }, QPointF{ hollow.right(), at.y() } );
	}
	painter.setRenderHint( QPainter::Antialiasing, false );
	const double flSize = Look().m_nHandleSize;
	for ( std::size_t n = 0; n < pPoints->size(); n++ )
	{
		const QPointF at = ToWidget( Flatten( ( *pPoints )[ n ].m_Position ) );
		const QRectF square{ at.x() - flSize / 2.0, at.y() - flSize / 2.0, flSize, flSize };
		painter.setPen( QPen{ Qt::black, 0 } );
		painter.setBrush( panel.IsControlPointChosen( static_cast<int>( n ) ) ? QColor{ 255, 230, 160 } : color );
		painter.drawRect( square );
		painter.setPen( color );
		painter.drawText( square.topRight() + QPointF{ 3.0, 0.0 }, QString::number( n + 1 ) );
	}
	painter.setBrush( Qt::NoBrush );
}

//-----------------------------------------------------------------------------
// Purpose: Saved viewpoints use the VDC's line and eye circle; the live view keeps its pyramid.
//-----------------------------------------------------------------------------
void CMapView2D::PaintSavedCameras( QPainter &painter ) const
{
	const auto *pScene = GetDocument().GetScene();
	if ( !pScene || m_Editor.GetTool() != MapTool_t::MAP_TOOL_CAMERA )
		return;
	painter.setRenderHint( QPainter::Antialiasing, true );
	for ( std::size_t n = 0; n < pScene->m_Map.m_Cameras.size(); ++n )
	{
		const auto &camera = pScene->m_Map.m_Cameras[ n ];
		const QColor color = static_cast<int>( n ) == pScene->m_Map.m_nActiveCamera ? Look().m_Colors.m_Camera : QColor{ 80, 180, 255 };
		painter.setPen( QPen{ color, 1.5 } );
		painter.setBrush( color );
		const auto eye = ToWidget( Flatten( camera.m_Position ) );
		const auto target = ToWidget( Flatten( camera.m_Look ) );
		painter.drawLine( eye, target );
		painter.drawEllipse( eye, 4, 4 );
		painter.drawRect( QRectF{ target.x() - 3, target.y() - 3, 6, 6 } );
	}
	painter.setBrush( Qt::NoBrush );
	painter.setRenderHint( QPainter::Antialiasing, false );
}

//-----------------------------------------------------------------------------
// Purpose: Shift begins a new eye-to-target camera; existing endpoints can be dragged directly.
//-----------------------------------------------------------------------------
void CMapView2D::PressCamera( QPointF at, Qt::KeyboardModifiers modifiers )
{
	const auto *pScene = GetDocument().GetScene();
	if ( !pScene || GetDocument().IsPreviewing() )
		return;
	m_CameraDragList = pScene->m_Map.m_Cameras;
	m_CameraPressMap = ToMap( at );
	m_bCameraNew = modifiers.testFlag( Qt::ShiftModifier );
	m_nCameraDrag = -1;
	if ( m_bCameraNew )
	{
		vt::map::Point_t eye{};
		const int nHidden = 3 - GetAxis( 0 ) - GetAxis( 1 );
		if ( const auto camera = m_Editor.GetCamera() )
			eye[ nHidden ] = camera->m_Eye[ nHidden ];
		eye[ GetAxis( 0 ) ] = Snap( m_CameraPressMap.x(), modifiers );
		eye[ GetAxis( 1 ) ] = Snap( m_CameraPressMap.y(), modifiers );
		m_nCameraDrag = static_cast<int>( m_CameraDragList.size() );
		m_CameraDragList.push_back( { eye, eye } );
		m_bCameraTarget = true;
	}
	else
	{
		double flBest = 9;
		for ( std::size_t n = 0; n < m_CameraDragList.size(); ++n )
			for ( const bool bTarget : { false, true } )
			{
				const auto point = bTarget ? m_CameraDragList[ n ].m_Look : m_CameraDragList[ n ].m_Position;
				const double flDistance = QLineF( at, ToWidget( Flatten( point ) ) ).length();
				if ( flDistance < flBest )
				{
					flBest = flDistance;
					m_nCameraDrag = static_cast<int>( n );
					m_bCameraTarget = bTarget;
				}
			}
	}
	if ( m_nCameraDrag < 0 )
		return;
	m_pCameraDragBase = GetDocument().GetSharedScene();
	DragCamera( at, modifiers );
}

//-----------------------------------------------------------------------------
// Purpose: A camera drag changes only its two visible axes; Ctrl carries both endpoints.
//-----------------------------------------------------------------------------
void CMapView2D::DragCamera( QPointF at, Qt::KeyboardModifiers modifiers )
{
	if ( !m_pCameraDragBase )
		return;
	auto cameras = m_CameraDragList;
	auto &camera = cameras[ m_nCameraDrag ];
	const auto where = ToMap( at );
	const auto delta = where - m_CameraPressMap;
	auto move = [ & ]( vt::map::Point_t &p ) {
		p[ GetAxis( 0 ) ] = Snap( p[ GetAxis( 0 ) ] + delta.x(), modifiers );
		p[ GetAxis( 1 ) ] = Snap( p[ GetAxis( 1 ) ] + delta.y(), modifiers );
	};
	if ( m_bCameraNew )
	{
		camera.m_Look[ GetAxis( 0 ) ] = Snap( where.x(), modifiers );
		camera.m_Look[ GetAxis( 1 ) ] = Snap( where.y(), modifiers );
	}
	else if ( std::abs( delta.x() ) + std::abs( delta.y() ) > 1e-9 )
	{
		if ( modifiers.testFlag( Qt::ControlModifier ) || !m_bCameraTarget )
			move( camera.m_Position );
		if ( modifiers.testFlag( Qt::ControlModifier ) || m_bCameraTarget )
			move( camera.m_Look );
	}
	if ( vt::map::Length( vt::map::Subtract( camera.m_Look, camera.m_Position ) ) < 1e-6 )
		camera.m_Look[ GetAxis( 0 ) ] += 64;
	m_CameraEdit.m_Cameras = std::pair{ std::move( cameras ), m_nCameraDrag };
	GetDocument().Preview( m_CameraEdit );
}

//-----------------------------------------------------------------------------
// Purpose: One camera gesture is one undo step; unchanged clicks and Escape restore the base.
//-----------------------------------------------------------------------------
void CMapView2D::EndCameraDrag( bool bCommit )
{
	if ( !m_pCameraDragBase )
		return;
	const bool bChanged = m_CameraEdit.m_Cameras && ( m_CameraEdit.m_Cameras->first != m_pCameraDragBase->m_Map.m_Cameras || m_CameraEdit.m_Cameras->second != m_pCameraDragBase->m_Map.m_nActiveCamera );
	const auto szName = m_bCameraNew ? tr( "Create Camera" ) : m_CameraEdit.m_Cameras && m_CameraEdit.m_Cameras->first == m_pCameraDragBase->m_Map.m_Cameras ? tr( "Activate Camera" )
																																							 : tr( "Move Camera" );
	m_pCameraDragBase.reset();
	m_nCameraDrag = -1;
	if ( bCommit && bChanged )
		GetDocument().CommitCameraPreview( std::move( m_CameraEdit ), szName );
	else
		GetDocument().EndPreview();
	m_CameraEdit = {};
}

//-----------------------------------------------------------------------------
// Purpose: Leaving the camera tool or hiding its view must not leave temporary metadata active.
//-----------------------------------------------------------------------------
void CMapView2D::CancelCameraDrag()
{
	EndCameraDrag( false );
}

//-----------------------------------------------------------------------------
// Purpose: A hidden tab cannot finish a pointer gesture, so discard its temporary camera edit.
//-----------------------------------------------------------------------------
void CMapView2D::hideEvent( QHideEvent *pEvent )
{
	CancelCameraDrag();
	CMapView::hideEvent( pEvent );
}

//-----------------------------------------------------------------------------
// Purpose: Report invalidation frequency and the exact cache key fields that caused it.
//-----------------------------------------------------------------------------
QString CMapView2D::DescribeLayerChanges( bool bAdvance )
{
	const QString sz = tr( "%1 layer redraws since log; last: %2" ).arg( m_nLayerPaints - m_nLayersAtLog ).arg( m_szLayerReason );
	if ( bAdvance )
		m_nLayersAtLog = m_nLayerPaints;
	return sz;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::PaintLayer()
{
	// A commit's geometry and streamed placements become one background revision.
	if ( !GetDocument().IsPreviewing() && m_Editor.GetResources().IsRefreshing() && !m_Layer.isNull() )
		return;
	LayerKey_t key;
	key.m_bPreview = GetDocument().GetGeometryPreviewBase() != nullptr;
	// Camera snapshots share geometry; visibility and geometry edits have their own state counter.
	const auto *pLayerScene = key.m_bPreview ? GetDocument().GetGeometryPreviewBase() : GetDocument().GetScene();
	key.m_pMesh = pLayerScene ? pLayerScene->m_pMesh.get() : nullptr;
	key.m_nProps = m_Editor.GetRenderData().GetPropsRevision();
	key.m_nPropMaterials = m_Editor.GetRenderData().GetPropMaterialsRevision();
	key.m_nState = key.m_bPreview ? GetDocument().GetPreviewState() : GetDocument().GetStateGeneration();
	key.m_Settings = m_Editor.GetSettings();
	key.m_Center = m_Center;
	key.m_flZoom = m_flZoom;
	key.m_Size = size();
	key.m_flRatio = devicePixelRatioF();
	key.m_nRevision = CPreferences::Instance().GetMapRevision();
	if ( key == m_LayerKey && !m_Layer.isNull() )
	{
		return;
	}
	QStringList reasons;
	if ( m_Layer.isNull() )
		reasons << QStringLiteral( "empty" );
	if ( key.m_pMesh != m_LayerKey.m_pMesh )
		reasons << QStringLiteral( "scene" );
	if ( key.m_bPreview != m_LayerKey.m_bPreview )
		reasons << QStringLiteral( "stroke boundary" );
	if ( key.m_nState != m_LayerKey.m_nState )
		reasons << QStringLiteral( "visibility/selection" );
	if ( key.m_nProps != m_LayerKey.m_nProps )
		reasons << QStringLiteral( "props" );
	if ( key.m_nPropMaterials != m_LayerKey.m_nPropMaterials )
		reasons << QStringLiteral( "materials" );
	if ( key.m_Settings != m_LayerKey.m_Settings )
		reasons << QStringLiteral( "view settings" );
	if ( key.m_Center != m_LayerKey.m_Center )
		reasons << QStringLiteral( "pan" );
	if ( key.m_flZoom != m_LayerKey.m_flZoom )
		reasons << QStringLiteral( "zoom" );
	if ( key.m_Size != m_LayerKey.m_Size || key.m_flRatio != m_LayerKey.m_flRatio )
		reasons << QStringLiteral( "size/scale" );
	if ( key.m_nRevision != m_LayerKey.m_nRevision )
		reasons << QStringLiteral( "preferences" );
	m_szLayerReason = reasons.join( QStringLiteral( ", " ) );
	// Only the objects changed (an edit, the selection, what is hidden): only where they were
	// and are is drawn again, everything there as a whole redraw would draw it.
	LayerKey_t same = key;
	same.m_nState = m_LayerKey.m_nState;
	same.m_bPreview = m_LayerKey.m_bPreview;
	const std::optional<QRegion> part = !m_Layer.isNull() && same == m_LayerKey ? ChangedPart( key.m_bPreview != m_LayerKey.m_bPreview ) : std::nullopt;
	m_LayerKey = key;
	m_nLayerPaints++;
	const auto remember = [ this ] {
		const CMapDocument &document = GetDocument();
		m_LayerSelection = document.GetSelection();
		std::ranges::sort( m_LayerSelection );
		const std::uint32_t nObjects = document.GetScene() ? document.GetScene()->GetObjectCount() : 0;
		m_LayerShown.resize( nObjects );
		for ( std::uint32_t n = 0; n < nObjects; n++ )
		{
			m_LayerShown[ n ] = document.IsShown( n ) ? 1 : 0;
		}
		m_LayerPreview = document.GetGeometryPreviewBase() ? document.GetPreviewObjects() : std::vector<std::uint32_t>{};
		if ( !document.GetGeometryPreviewBase() )
		{
			m_PreviewSeen.clear();
		}
		m_LayerExtras.clear();
		if ( const vt::map::CScene *pScene = document.GetScene(); pScene && m_Editor.GetSettings().m_bHelpers )
		{
			for ( const vt::map::PathLink_t &link : document.GetPathLinks() )
			{
				QRectF extent;
				bool bFirst = true;
				for ( const vt::map::HelperLine_t &line : link.m_Lines )
				{
					for ( const vt::map::Point_t &p : { line.m_From, line.m_To } )
					{
						const QPointF at = Flatten( p );
						extent = bFirst ? QRectF{ at, QSizeF{ 0, 0 } } : extent;
						extent.setLeft( std::min( extent.left(), at.x() ) );
						extent.setRight( std::max( extent.right(), at.x() ) );
						extent.setTop( std::min( extent.top(), at.y() ) );
						extent.setBottom( std::max( extent.bottom(), at.y() ) );
						bFirst = false;
					}
				}
				if ( !bFirst )
				{
					m_LayerExtras.emplace_back( pScene->EntityObject( link.m_nFrom ), extent );
					m_LayerExtras.emplace_back( pScene->EntityObject( link.m_nTo ), extent );
				}
			}
			for ( const std::uint32_t n : m_LayerSelection )
			{
				if ( n < m_ObjectIndex.size() && m_ObjectIndex[ n ] != NO_OBJECT && m_Objects[ m_ObjectIndex[ n ] ].m_bPointEntity )
				{
					m_LayerExtras.emplace_back( n, LooksOf( m_Objects[ m_ObjectIndex[ n ] ] ) );
				}
			}
			std::ranges::sort( m_LayerExtras, []( const auto &a, const auto &b ) { return a.first < b.first; } );
		}
		m_ChangedLooks.clear();
		m_bLayerWhole = false;
	};
	if ( part )
	{
		m_nPartLayers++;
		m_szLayerReason += QStringLiteral( " (part)" );
		if ( !part->isEmpty() )
		{
			QPainter painter( &m_Layer );
			painter.setClipRegion( *part );
			const QRect bounds = part->boundingRect();
			painter.fillRect( bounds, Look().m_Colors.m_Background );
			// A little wider than the part: a line just outside an object's box can round into
			// the pixels at its edge.
			const double flSlack = 2.0 / m_flZoom;
			const QRectF area = QRectF{ ToMap( bounds.topLeft() ), ToMap( bounds.bottomRight() ) }.normalized().adjusted( -flSlack, -flSlack, flSlack, flSlack );
			// Names to the left of the part, below it and above it (targetnames hang under their
			// box) can reach into it.
			const QRectF names = area.adjusted( -NAME_ROOM_RIGHT / m_flZoom, -NAME_ROOM_UP / m_flZoom, 0.0, NAME_ROOM_UP / m_flZoom );
			PaintGrid( painter, GetVisible() );
			PaintModels( painter );
			PaintObjects( painter, area, false, true, names );
		}
		remember();
		return;
	}
	if ( m_Layer.size() != size() * key.m_flRatio )
	{
		m_Layer = QPixmap( size() * key.m_flRatio );
		m_Layer.setDevicePixelRatio( key.m_flRatio );
	}
	m_Layer.fill( Look().m_Colors.m_Background );
	QPainter painter( &m_Layer );
	const QRectF visible = GetVisible();
	PaintGrid( painter, visible );
	PaintModels( painter );
	PaintObjects( painter, visible );
	remember();
}

//-----------------------------------------------------------------------------
// Purpose: The 2D cut's values on this view's own two axes: what lies beyond them dimmed, and
//          a line in the axis's colour at each (x red, y green, z blue, as the demo
//          viewer's paths draw their cut). An axis this view looks along has nothing to show.
//-----------------------------------------------------------------------------
void CMapView2D::PaintCut( QPainter &painter ) const
{
	static const std::array<QColor, 3> COLORS{ QColor( 230, 106, 96 ), QColor( 117, 201, 124 ), QColor( 108, 163, 246 ) };
	const MapViewCut_t &cut = m_Editor.GetSettings().m_Cut2D;
	if ( !cut.IsOn() )
		return;
	const QRectF view = QRectF( rect() ).adjusted( 0, 0, -SCROLLBAR_SIZE, -SCROLLBAR_SIZE );
	QColor dim = Look().m_Colors.m_Background;
	dim.setAlpha( 150 );
	for ( int nIndex = 0; nIndex < 2; nIndex++ )
	{
		const auto nAxis = static_cast<std::size_t>( GetAxis( nIndex ) );
		if ( !cut.m_bOn[ nAxis ] )
			continue;
		const auto at = [ & ]( double flValue ) {
			const QPointF point = ToWidget( nIndex == 0 ? QPointF{ flValue, 0 } : QPointF{ 0, flValue } );
			return nIndex == 0 ? point.x() : point.y();
		};
		const double flLow = at( cut.m_flMin[ nAxis ] );
		const double flHigh = at( cut.m_flMax[ nAxis ] );
		const double flFirst = std::min( flLow, flHigh ), flLast = std::max( flLow, flHigh );
		if ( nIndex == 0 )
		{
			painter.fillRect( QRectF( QPointF( view.left(), view.top() ), QPointF( std::clamp( flFirst, view.left(), view.right() ), view.bottom() ) ), dim );
			painter.fillRect( QRectF( QPointF( std::clamp( flLast, view.left(), view.right() ), view.top() ), view.bottomRight() ), dim );
		}
		else
		{
			painter.fillRect( QRectF( view.topLeft(), QPointF( view.right(), std::clamp( flFirst, view.top(), view.bottom() ) ) ), dim );
			painter.fillRect( QRectF( QPointF( view.left(), std::clamp( flLast, view.top(), view.bottom() ) ), view.bottomRight() ), dim );
		}
		painter.setPen( QPen( COLORS[ nAxis ], 1.0, Qt::DashLine ) );
		for ( const double flAt : { flLow, flHigh } )
		{
			const double flLine = std::round( flAt ) + 0.5;
			if ( nIndex == 0 )
				painter.drawLine( QLineF( flLine, view.top(), flLine, view.bottom() ) );
			else
				painter.drawLine( QLineF( view.left(), flLine, view.right(), flLine ) );
		}
	}
	painter.setPen( QPen( palette().color( QPalette::Base ), 1.5 ) );
	for ( const CutHandle_t &handle : CutHandles() )
	{
		painter.setBrush( COLORS[ handle.m_nAxis ] );
		painter.drawRoundedRect( QRectF( handle.m_At - QPointF( CUT_HANDLE / 2.0, CUT_HANDLE / 2.0 ), QSizeF( CUT_HANDLE, CUT_HANDLE ) ), 2, 2 );
	}
}

//-----------------------------------------------------------------------------
// Purpose: As the demo viewer's paths place their cut's handles: on its line, the lower
//          value's two fifths of the way along the view and the upper's three fifths, so the
//          two can't sit on each other.
//-----------------------------------------------------------------------------
std::vector<CMapView2D::CutHandle_t> CMapView2D::CutHandles() const
{
	std::vector<CutHandle_t> handles;
	const MapViewCut_t &cut = m_Editor.GetSettings().m_Cut2D;
	const QRectF view = QRectF( rect() ).adjusted( 0, 0, -SCROLLBAR_SIZE, -SCROLLBAR_SIZE );
	for ( int nIndex = 0; nIndex < 2; nIndex++ )
	{
		const auto nAxis = static_cast<std::size_t>( GetAxis( nIndex ) );
		if ( !cut.m_bOn[ nAxis ] )
			continue;
		for ( const bool bUpper : { false, true } )
		{
			const double flValue = bUpper ? cut.m_flMax[ nAxis ] : cut.m_flMin[ nAxis ];
			const double flFraction = bUpper ? 0.60 : 0.40;
			CutHandle_t handle{ nAxis, bUpper, nIndex == 0, {} };
			if ( nIndex == 0 )
				handle.m_At = { ToWidget( { flValue, 0 } ).x(), view.top() + view.height() * flFraction };
			else
				handle.m_At = { view.left() + view.width() * flFraction, ToWidget( { 0, flValue } ).y() };
			if ( view.contains( handle.m_At ) )
				handles.push_back( handle );
		}
	}
	return handles;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<CMapView2D::CutHandle_t> CMapView2D::CutHandleAt( QPointF at ) const
{
	const double flReach = CUT_HANDLE / 2.0 + 2.0;
	for ( const CutHandle_t &handle : CutHandles() )
		if ( std::abs( handle.m_At.x() - at.x() ) <= flReach && std::abs( handle.m_At.y() - at.y() ) <= flReach )
			return handle;
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<QPointF> CMapView2D::GetCutHandle( std::size_t nAxis, bool bUpper ) const
{
	for ( const CutHandle_t &handle : CutHandles() )
		if ( handle.m_nAxis == nAxis && handle.m_bUpper == bUpper )
			return handle.m_At;
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::paintEvent( QPaintEvent * )
{
	QElapsedTimer timer;
	timer.start();
	Rebuild();
	m_flPatchMs = timer.nsecsElapsed() / 1e6;
	m_pLineColors = m_Editor.GetRenderData().GetLineColors( m_Editor.GetSettings() );
	const qint64 nLayerStart = timer.nsecsElapsed();
	PaintLayer();
	m_flLayerMs = ( timer.nsecsElapsed() - nLayerStart ) / 1e6;
	QPainter painter( this );
	painter.drawPixmap( 0, 0, m_Layer );
	if ( GetDocument().GetGeometryPreviewBase() )
	{
		PaintObjects( painter, GetVisible(), true );
	}
	PaintCut( painter );
	PaintSavedCameras( painter );
	PaintCamera( painter );
	PaintSelection( painter );
	if ( const auto *pScene = GetDocument().GetScene() )
	{
		painter.setPen( QPen{ m_Editor.IsSecondarySides() ? QColor{ 0, 180, 255 } : Look().m_Colors.m_Selection, 2.0 } );
		painter.setBrush( Qt::NoBrush );
		for ( const auto &ref : m_Editor.GetHighlightedSides() )
			if ( ref.m_nSolid < pScene->m_Solids.size() )
				if ( const auto *pFace = pScene->m_Solids[ ref.m_nSolid ].FindFace( ref.m_nSide ) )
				{
					QPolygonF polygon;
					const auto &side = pScene->m_Map.m_Solids[ ref.m_nSolid ].m_Sides[ ref.m_nSide ];
					const auto displacement = side.m_pDisp ? vt::map::BuildDisplacement( *side.m_pDisp, *pFace ) : std::nullopt;
					if ( displacement )
					{
						const int n = displacement->m_nSize;
						auto add = [ & ]( int x, int y ) { polygon << ToWidget( Flatten( displacement->m_Points[ static_cast<std::size_t>( y * n + x ) ] ) ); };
						for ( int x = 0; x < n; ++x )
							add( x, 0 );
						for ( int y = 1; y < n; ++y )
							add( n - 1, y );
						for ( int x = n - 2; x >= 0; --x )
							add( x, n - 1 );
						for ( int y = n - 2; y > 0; --y )
							add( 0, y );
					}
					else
						for ( const auto &point : pFace->m_Points )
							polygon << ToWidget( Flatten( point ) );
					painter.drawPolygon( polygon );
				}
	}
	PaintTools( painter );
	PaintPortals( painter );
	if ( hasFocus() )
	{
		// The view keys go to: Hammer marks it with its caption, a thin frame here.
		painter.setPen( QPen{ palette().highlight().color(), 0 } );
		painter.setBrush( Qt::NoBrush );
		painter.drawRect( rect().adjusted( 0, 0, -1 - SCROLLBAR_SIZE, -1 - SCROLLBAR_SIZE ) );
	}
	m_flPaintMs = static_cast<double>( timer.nsecsElapsed() ) / 1e6;
	m_nPaints++;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::resizeEvent( QResizeEvent *pEvent )
{
	CMapView::resizeEvent( pEvent );
	m_pHorizontal->setGeometry( 0, height() - SCROLLBAR_SIZE, width() - SCROLLBAR_SIZE, SCROLLBAR_SIZE );
	m_pVertical->setGeometry( width() - SCROLLBAR_SIZE, 0, SCROLLBAR_SIZE, height() - SCROLLBAR_SIZE );
	UpdateScrollBars();
}

//-----------------------------------------------------------------------------
// Purpose: The object whose edge or centre handle is nearest the point, within a handle and a
//          bit; point entities also take clicks inside their box. Smaller objects win ties,
//          so a brush inside a big one can still be picked.
//-----------------------------------------------------------------------------
std::optional<std::uint32_t> CMapView2D::HitAt( QPointF at ) const
{
	const CMapDocument &document = GetDocument();
	if ( !document.GetScene() )
	{
		return std::nullopt;
	}
	const double flReach = Look().m_nHandleSize / 2.0 + Look().m_nHandleReach;
	const QRectF near = QRectF{ ToMap( at - QPointF{ flReach, -flReach } ), ToMap( at + QPointF{ flReach, -flReach } ) }.normalized();
	std::optional<std::uint32_t> best;
	double flBestArea = 0.0;
	for ( const MapFlatObject_t &object : m_Objects )
	{
		if ( !Overlaps( object.m_Bounds.adjusted( -near.width(), -near.height(), near.width(), near.height() ), near ) || !IsDrawn( object.m_nObject ) )
		{
			continue;
		}
		const QRectF box = QRectF{ ToWidget( object.m_Bounds.topLeft() ), ToWidget( object.m_Bounds.bottomRight() ) }.normalized();
		bool bHit = std::abs( at.x() - box.center().x() ) <= flReach && std::abs( at.y() - box.center().y() ) <= flReach;
		if ( object.m_bPointEntity && box.adjusted( -flReach, -flReach, flReach, flReach ).contains( at ) )
		{
			bHit = true;
		}
		for ( std::uint32_t k = 0; k < object.m_nSegmentCount && !bHit; k++ )
		{
			const QLineF &segment = m_Segments[ object.m_nFirstSegment + k ];
			bHit = DistanceToSegment( at, ToWidget( segment.p1() ), ToWidget( segment.p2() ) ) <= flReach;
		}
		if ( !bHit )
		{
			continue;
		}
		const double flArea = object.m_Bounds.width() * object.m_Bounds.height();
		if ( !best || flArea < flBestArea )
		{
			best = object.m_nObject;
			flBestArea = flArea;
		}
	}
	return best;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<std::uint32_t> CMapView2D::ObjectsIn( const QRectF &box ) const
{
	std::vector<std::uint32_t> found;
	for ( const MapFlatObject_t &object : m_Objects )
	{
		if ( Overlaps( object.m_Bounds, box ) && IsDrawn( object.m_nObject ) )
		{
			found.push_back( object.m_nObject );
		}
	}
	return found;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::mousePressEvent( QMouseEvent *pEvent )
{
	if ( m_Editor.GetBrushEdit().HandleEvent( *this, pEvent ) )
	{
		pEvent->accept();
		return;
	}
	setFocus( Qt::MouseFocusReason );
	const QPointF at = pEvent->position();
	if ( pEvent->button() == Qt::MiddleButton || ( pEvent->button() == Qt::LeftButton && m_bSpaceHeld ) )
	{
		m_PanFrom = pEvent->position().toPoint();
		setCursor( Qt::ClosedHandCursor );
		return;
	}
	// The 2D cut's handles come before any tool's: they are only there while the cut is on.
	if ( pEvent->button() == Qt::LeftButton )
	{
		if ( const std::optional<CutHandle_t> handle = CutHandleAt( at ) )
		{
			m_CutDrag = std::pair{ handle->m_nAxis, handle->m_bUpper };
			return;
		}
	}
	const MapTool_t nTool = m_Editor.GetTool();
	if ( nTool == MapTool_t::MAP_TOOL_CAMERA )
	{
		if ( pEvent->button() == Qt::LeftButton )
			PressCamera( at, pEvent->modifiers() );
		return;
	}
	if ( nTool == MapTool_t::MAP_TOOL_MAGNIFY )
	{
		if ( pEvent->button() == Qt::LeftButton || pEvent->button() == Qt::RightButton )
		{
			Zoom( pEvent->button() == Qt::LeftButton ? 2.0 : 0.5, at );
		}
		return;
	}
	if ( nTool == MapTool_t::MAP_TOOL_VERTEX )
	{
		if ( pEvent->button() == Qt::LeftButton )
		{
			PressVertex( at, pEvent->modifiers() );
		}
		return;
	}
	if ( nTool == MapTool_t::MAP_TOOL_BLOCK || nTool == MapTool_t::MAP_TOOL_CORDON )
	{
		if ( pEvent->button() == Qt::LeftButton )
		{
			PressBlock( at );
		}
		else if ( nTool == MapTool_t::MAP_TOOL_BLOCK && pEvent->button() == Qt::RightButton && m_Editor.GetNewBox() && RectOf( *m_Editor.GetNewBox() ).contains( at ) )
		{
			m_Editor.ShowBlockMenu( this, pEvent->globalPosition().toPoint() );
		}
		return;
	}
	if ( nTool == MapTool_t::MAP_TOOL_ENTITY )
	{
		if ( pEvent->button() == Qt::LeftButton )
		{
			m_PressAt = at.toPoint();
			m_nBoxDrag = BoxDrag_t::BOX_DRAG_NEW;
			DragBlock( at, pEvent->modifiers() );
		}
		return;
	}
	if ( nTool == MapTool_t::MAP_TOOL_CLIP )
	{
		if ( pEvent->button() == Qt::LeftButton )
		{
			PressClip( at, pEvent->modifiers() );
		}
		return;
	}
	if ( nTool == MapTool_t::MAP_TOOL_SELECT && pEvent->button() == Qt::RightButton )
	{
		m_Editor.ShowObjectMenu( this, pEvent->globalPosition().toPoint(), HitAt( at ) );
		return;
	}
	if ( pEvent->button() == Qt::LeftButton )
	{
		m_PressAt = pEvent->position().toPoint();
		m_BoxFrom = ToMap( at );
		if ( nTool == MapTool_t::MAP_TOOL_SELECT && PressPendingBox( at ) )
		{
			m_BoxFrom.reset();
			return;
		}
		// On one of the selection's handles, a drag resizes, turns or shears it; inside its box, a
		// drag moves it (Hammer's selection tool).
		const vt::map::Box_t bounds = GetDocument().GetSelectionBounds();
		if ( nTool == MapTool_t::MAP_TOOL_SELECT )
		{
			if ( std::optional<RadiusHandle_t> handle = RadiusHandleAt( at ) )
			{
				m_RadiusDrag = std::move( handle );
				m_pMoveScene = GetDocument().GetSharedScene();
				m_BoxFrom.reset();
				setCursor( Qt::ClosedHandCursor );
				return;
			}
		}
		if ( !bounds.IsEmpty() && nTool == MapTool_t::MAP_TOOL_SELECT )
		{
			// In rotate mode the pivot comes first: it sits inside the selection, where a click
			// would change modes (in the other modes it only shows).
			if ( const std::optional<vt::map::Point_t> pivot = m_Editor.GetEditMode() == MapEditMode_t::MAP_EDIT_MODE_ROTATE ? GetShownPivot() : std::nullopt )
			{
				const QPointF p = ToWidget( Flatten( *pivot ) );
				const double flReach = Look().m_nHandleSize / 2.0 + 3.0 + Look().m_nHandleReach;
				if ( std::abs( p.x() - at.x() ) <= flReach && std::abs( p.y() - at.y() ) <= flReach )
				{
					m_bPivotDrag = true;
					m_BoxFrom.reset();
					return;
				}
			}
			for ( const auto &[ where, handle ] : HandlesOf( RectOf( bounds ) ) )
			{
				if ( HandleInMode( where, m_Editor.GetEditMode() ) && Reached( handle ).contains( at ) )
				{
					m_HandleDrag = where;
					m_nHandleMode = m_Editor.GetEditMode();
					m_HandleFrom = ToMap( at );
					m_DragBounds = bounds;
					m_DragPivot = m_Editor.GetPivot().value_or( bounds.GetCenter() );
					m_BoxFrom.reset();
					return;
				}
			}
			const double flSlack = 2.0 / m_flZoom;
			const QRectF box = QRectF{ Flatten( bounds.m_Mins ), Flatten( bounds.m_Maxs ) }.normalized().adjusted( -flSlack, -flSlack, flSlack, flSlack );
			if ( box.contains( ToMap( at ) ) )
			{
				m_MoveFrom = ToMap( at );
				m_MoveCorner = Flatten( bounds.m_Mins );
				// Point entities alone snap by the first one's origin: their boxes reach out
				// around it, so their corner on the grid would leave the origin between lines.
				if ( const vt::map::CScene *pScene = GetDocument().GetScene() )
				{
					const std::vector<std::uint32_t> &selection = GetDocument().GetSelection();
					const bool bPoints = !selection.empty() && std::ranges::none_of( selection, [ & ]( std::uint32_t nObject ) {
						if ( pScene->IsSolidObject( nObject ) )
							return true;
						const vt::map::Entity_t &entity = pScene->m_Map.m_Entities[ pScene->GetIndex( nObject ) ];
						return !entity.m_Solids.empty() || !entity.HasKey( "origin" );
					} );
					if ( bPoints )
						if ( const auto origin = vt::map::ParseTriple( pScene->m_Map.m_Entities[ pScene->GetIndex( selection.front() ) ].GetValue( "origin" ) ) )
							m_MoveCorner = Flatten( *origin );
				}
			}
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double CMapView2D::Snap( double flValue, Qt::KeyboardModifiers modifiers ) const
{
	const MapViewSettings_t &settings = m_Editor.GetSettings();
	if ( !settings.m_bSnapToGrid || modifiers.testFlag( Qt::AltModifier ) )
	{
		return flValue;
	}
	const auto flGrid = static_cast<double>( settings.m_nGridSize );
	return std::round( flValue / flGrid ) * flGrid;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QRectF CMapView2D::RectOf( const vt::map::Box_t &box ) const
{
	return QRectF{ ToWidget( Flatten( box.m_Mins ) ), ToWidget( Flatten( box.m_Maxs ) ) }.normalized();
}

//-----------------------------------------------------------------------------
// Purpose: Near one of the line's ends, that end follows the drag (Ctrl: the whole line); else
//          a new line starts here.
//-----------------------------------------------------------------------------
void CMapView2D::PressClip( QPointF at, Qt::KeyboardModifiers modifiers )
{
	m_PressAt = at.toPoint();
	m_ClipDragFrom = ToMap( at );
	m_nClipDrag = -1;
	if ( const std::optional<CMapEditor::ClipLine_t> &line = m_Editor.GetClipLine(); line && line->m_nAxis == 3 - GetAxis( 0 ) - GetAxis( 1 ) )
	{
		const QPointF ends[ 2 ] = { ToWidget( Flatten( line->m_From ) ), ToWidget( Flatten( line->m_To ) ) };
		for ( int i = 0; i < 2; i++ )
		{
			if ( Reached( QRectF{ ends[ i ].x() - Look().m_nHandleSize / 2.0, ends[ i ].y() - Look().m_nHandleSize / 2.0, static_cast<double>( Look().m_nHandleSize ), static_cast<double>( Look().m_nHandleSize ) } ).contains( at ) )
			{
				m_nClipDrag = modifiers.testFlag( Qt::ControlModifier ) ? 2 : i;
				return;
			}
		}
	}
	// A new line: both ends here until the mouse moves.
	const QPointF from{ Snap( m_ClipDragFrom.x(), modifiers ), Snap( m_ClipDragFrom.y(), modifiers ) };
	CMapEditor::ClipLine_t line{};
	line.m_nAxis = 3 - GetAxis( 0 ) - GetAxis( 1 );
	line.m_From[ static_cast<std::size_t>( GetAxis( 0 ) ) ] = from.x();
	line.m_From[ static_cast<std::size_t>( GetAxis( 1 ) ) ] = from.y();
	line.m_To = line.m_From;
	m_Editor.SetClipLine( line );
	m_nClipDrag = 1;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::DragClip( QPointF at, Qt::KeyboardModifiers modifiers )
{
	std::optional<CMapEditor::ClipLine_t> line = m_Editor.GetClipLine();
	if ( !line || m_nClipDrag < 0 )
	{
		return;
	}
	const auto n0 = static_cast<std::size_t>( GetAxis( 0 ) );
	const auto n1 = static_cast<std::size_t>( GetAxis( 1 ) );
	const QPointF map = ToMap( at );
	if ( m_nClipDrag == 2 )
	{
		const QPointF delta{ Snap( map.x() - m_ClipDragFrom.x(), modifiers ), Snap( map.y() - m_ClipDragFrom.y(), modifiers ) };
		for ( vt::map::Point_t *pEnd : { &line->m_From, &line->m_To } )
		{
			( *pEnd )[ n0 ] += delta.x();
			( *pEnd )[ n1 ] += delta.y();
		}
		m_ClipDragFrom = m_ClipDragFrom + delta;
	}
	else
	{
		vt::map::Point_t &end = m_nClipDrag == 0 ? line->m_From : line->m_To;
		end[ n0 ] = Snap( map.x(), modifiers );
		end[ n1 ] = Snap( map.y(), modifiers );
	}
	m_Editor.SetClipLine( line );
}

//-----------------------------------------------------------------------------
// Purpose: On one of the box's handles, that side or corner follows the drag; inside it, the box
//          moves; anywhere else, a new box is dragged out from there.
//-----------------------------------------------------------------------------
void CMapView2D::PressBlock( QPointF at )
{
	m_PressAt = at.toPoint();
	m_nBoxDrag = BoxDrag_t::BOX_DRAG_NEW;
	m_bBoxDragMoved = false;
	m_BoxDragFrom = ToMap( at );
	if ( const std::optional<vt::map::Box_t> &box = m_Editor.GetNewBox() )
	{
		m_BoxDragStart = *box;
		const QRectF rect = RectOf( *box );
		if ( const std::optional<QPoint> where = BoxHandleAt( rect, at ) )
		{
			m_nBoxDrag = BoxDrag_t::BOX_DRAG_HANDLE;
			m_BoxHandle = *where;
			return;
		}
		if ( rect.adjusted( -2.0, -2.0, 2.0, 2.0 ).contains( at ) )
		{
			m_nBoxDrag = BoxDrag_t::BOX_DRAG_MOVE;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<QPoint> CMapView2D::BoxHandleAt( const QRectF &rect, QPointF at ) const
{
	for ( const auto &[ where, handle ] : HandlesOf( rect ) )
	{
		if ( Reached( handle ).contains( at ) )
			return where;
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: The select tool's box handled as the block tool's: a handle pulls its side or
//          corner, inside it the box moves; a press anywhere else starts a new one.
//-----------------------------------------------------------------------------
bool CMapView2D::PressPendingBox( QPointF at )
{
	if ( !m_PendingBox )
		return false;
	const QRectF rect = QRectF{ ToWidget( m_PendingBox->topLeft() ), ToWidget( m_PendingBox->bottomRight() ) }.normalized();
	m_PendingHandle = BoxHandleAt( rect, at );
	if ( !m_PendingHandle && !rect.adjusted( -2.0, -2.0, 2.0, 2.0 ).contains( at ) )
		return false;
	m_bPendingDrag = true;
	m_PendingFrom = ToMap( at );
	m_PendingStart = *m_PendingBox;
	if ( m_PendingHandle )
		setCursor( SizeCursor( *m_PendingHandle ) );
	else
		setCursor( Qt::ClosedHandCursor );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Free of the grid, as the box was dragged out.
//-----------------------------------------------------------------------------
void CMapView2D::DragPendingBox( QPointF at )
{
	if ( !m_PendingBox )
		return;
	// By as far as the mouse has gone: the handles sit outside the box, so the side under the
	// pointer would jump out by their offset.
	const QPointF delta = ToMap( at ) - m_PendingFrom;
	QRectF box = m_PendingStart;
	if ( !m_PendingHandle )
	{
		box.translate( delta );
	}
	else
	{
		// Up the widget is up the map: the handle on top pulls the box's greatest y.
		if ( m_PendingHandle->x() < 0 )
			box.setLeft( box.left() + delta.x() );
		else if ( m_PendingHandle->x() > 0 )
			box.setRight( box.right() + delta.x() );
		if ( m_PendingHandle->y() < 0 )
			box.setBottom( box.bottom() + delta.y() );
		else if ( m_PendingHandle->y() > 0 )
			box.setTop( box.top() + delta.y() );
		box = box.normalized();
	}
	*m_PendingBox = box;
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::ToolChanged()
{
	if ( !m_PendingBox && !m_BoxFrom && !m_bPendingDrag )
		return;
	m_PendingBox.reset();
	m_BoxFrom.reset();
	m_bPendingDrag = false;
	update();
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's handles: white squares on the corners, yellow on the edges' middles, the
//          picked ones red; which kinds depends on the tool's mode.
//-----------------------------------------------------------------------------
void CMapView2D::PaintVertexHandles( QPainter &painter ) const
{
	const MapVertexMode_t nMode = m_Editor.GetVertexMode();
	const std::vector<vt::map::VertexRef_t> &picked = m_Editor.GetVertexHandles();
	const double flHalf = Look().m_nHandleSize / 2.0;
	painter.setPen( QPen{ Qt::black, 0 } );
	for ( const auto &[ nObject, handles ] : m_Editor.GetSelectedVertices() )
	{
		if ( nMode != MapVertexMode_t::MAP_VERTEX_MODE_VERTICES )
		{
			for ( std::uint32_t i = 0; i < handles.m_Edges.size(); i++ )
			{
				const bool bPicked = std::ranges::find( picked, vt::map::VertexRef_t{ nObject, true, i } ) != picked.end();
				painter.setBrush( bPicked ? Look().m_Colors.m_Selection : Look().m_Colors.m_CenterHandle );
				const QPointF at = ToWidget( Flatten( handles.EdgeMiddle( i ) ) );
				painter.drawRect( QRectF{ at.x() - flHalf, at.y() - flHalf, flHalf * 2, flHalf * 2 } );
			}
		}
		if ( nMode != MapVertexMode_t::MAP_VERTEX_MODE_EDGES )
		{
			for ( std::uint32_t i = 0; i < handles.m_Vertices.size(); i++ )
			{
				const bool bPicked = std::ranges::find( picked, vt::map::VertexRef_t{ nObject, false, i } ) != picked.end();
				painter.setBrush( bPicked ? Look().m_Colors.m_Selection : Look().m_Colors.m_Vertex );
				const QPointF at = ToWidget( Flatten( handles.m_Vertices[ i ] ) );
				painter.drawRect( QRectF{ at.x() - flHalf, at.y() - flHalf, flHalf * 2, flHalf * 2 } );
			}
		}
	}
	if ( m_VertexBoxFrom && m_PressAt != QPoint{} )
	{
		painter.setPen( QPen{ Look().m_Colors.m_ToolSelection, 0, Qt::DotLine } );
		painter.setBrush( Qt::NoBrush );
		painter.drawRect( QRectF{ ToWidget( *m_VertexBoxFrom ), mapFromGlobal( QCursor::pos() ) }.normalized() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Corners are tried before edges, so a corner on an edge's middle (a tiny face) wins.
//-----------------------------------------------------------------------------
std::optional<vt::map::VertexRef_t> CMapView2D::VertexHandleAt( QPointF at ) const
{
	const MapVertexMode_t nMode = m_Editor.GetVertexMode();
	const double flReach = Look().m_nHandleSize / 2.0 + Look().m_nHandleReach;
	auto near = [ & ]( const vt::map::Point_t &p ) {
		const QPointF d = ToWidget( Flatten( p ) ) - at;
		return std::abs( d.x() ) <= flReach && std::abs( d.y() ) <= flReach;
	};
	const auto selected = m_Editor.GetSelectedVertices();
	if ( nMode != MapVertexMode_t::MAP_VERTEX_MODE_EDGES )
	{
		for ( const auto &[ nObject, handles ] : selected )
		{
			for ( std::uint32_t i = 0; i < handles.m_Vertices.size(); i++ )
			{
				if ( near( handles.m_Vertices[ i ] ) )
				{
					return vt::map::VertexRef_t{ nObject, false, i };
				}
			}
		}
	}
	if ( nMode != MapVertexMode_t::MAP_VERTEX_MODE_VERTICES )
	{
		for ( const auto &[ nObject, handles ] : selected )
		{
			for ( std::uint32_t i = 0; i < handles.m_Edges.size(); i++ )
			{
				if ( near( handles.EdgeMiddle( i ) ) )
				{
					return vt::map::VertexRef_t{ nObject, true, i };
				}
			}
		}
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: A press on a handle picks it (Ctrl: adds or removes it; a picked one stays with the
//          others) and starts a drag of everything picked; a press elsewhere starts a box that
//          picks the handles inside it on release, or, with nothing in it, picks the object under
//          it to edit instead (Hammer: click another object's centre to switch).
//-----------------------------------------------------------------------------
void CMapView2D::PressVertex( QPointF at, Qt::KeyboardModifiers modifiers )
{
	m_PressAt = at.toPoint();
	if ( const std::optional<vt::map::VertexRef_t> handle = VertexHandleAt( at ) )
	{
		const std::vector<vt::map::VertexRef_t> &picked = m_Editor.GetVertexHandles();
		const bool bPicked = std::ranges::find( picked, *handle ) != picked.end();
		if ( modifiers.testFlag( Qt::ControlModifier ) )
		{
			m_Editor.ToggleVertexHandle( *handle );
		}
		else if ( !bPicked )
		{
			m_Editor.SetVertexHandles( { *handle } );
		}
		m_bVertexDrag = std::ranges::find( m_Editor.GetVertexHandles(), *handle ) != m_Editor.GetVertexHandles().end();
		m_VertexDragFrom = ToMap( at );
		for ( const auto &[ nObject, handles ] : m_Editor.GetSelectedVertices() )
		{
			if ( nObject == handle->m_nObject )
			{
				m_VertexAnchor = handle->m_bEdge ? handles.EdgeMiddle( handle->m_nIndex ) : handles.m_Vertices[ handle->m_nIndex ];
			}
		}
		return;
	}
	m_VertexBoxFrom = ToMap( at );
}

//-----------------------------------------------------------------------------
// Purpose: How far the drag has gone along the view's axes, so that the handle pressed lands on
//          the grid (Alt: anywhere).
//-----------------------------------------------------------------------------
vt::map::Point_t CMapView2D::VertexOffset( QPointF at, Qt::KeyboardModifiers modifiers ) const
{
	const QPointF delta = ToMap( at ) - m_VertexDragFrom;
	const auto a0 = static_cast<std::size_t>( GetAxis( 0 ) );
	const auto a1 = static_cast<std::size_t>( GetAxis( 1 ) );
	vt::map::Point_t offset{};
	offset[ a0 ] = Snap( m_VertexAnchor[ a0 ] + delta.x(), modifiers ) - m_VertexAnchor[ a0 ];
	offset[ a1 ] = Snap( m_VertexAnchor[ a1 ] + delta.y(), modifiers ) - m_VertexAnchor[ a1 ];
	return offset;
}

//-----------------------------------------------------------------------------
// Purpose: The picked handles follow the mouse on the grid, previewed live.
//-----------------------------------------------------------------------------
void CMapView2D::DragVertex( QPointF at, Qt::KeyboardModifiers modifiers )
{
	if ( m_VertexBoxFrom )
	{
		update();
		return;
	}
	if ( !m_bVertexDrag )
	{
		return;
	}
	CMapDocument &document = GetDocument();
	if ( !m_pMoveScene )
	{
		if ( ( at.toPoint() - m_PressAt ).manhattanLength() < DRAG_THRESHOLD )
		{
			return;
		}
		m_pMoveScene = document.GetSharedScene();
	}
	document.Preview( vt::map::MoveHandles( *m_pMoveScene, m_Editor.GetVertexHandles(), VertexOffset( at, modifiers ) ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::ReleaseVertex( QPointF at, Qt::KeyboardModifiers modifiers )
{
	if ( m_VertexBoxFrom )
	{
		const QRectF box = QRectF{ ToWidget( *m_VertexBoxFrom ), at }.normalized();
		m_VertexBoxFrom.reset();
		std::vector<vt::map::VertexRef_t> picked = modifiers.testFlag( Qt::ControlModifier ) ? m_Editor.GetVertexHandles() : std::vector<vt::map::VertexRef_t>{};
		const MapVertexMode_t nMode = m_Editor.GetVertexMode();
		bool bAny = false;
		for ( const auto &[ nObject, handles ] : m_Editor.GetSelectedVertices() )
		{
			for ( std::uint32_t i = 0; nMode != MapVertexMode_t::MAP_VERTEX_MODE_EDGES && i < handles.m_Vertices.size(); i++ )
			{
				if ( box.contains( ToWidget( Flatten( handles.m_Vertices[ i ] ) ) ) )
				{
					picked.push_back( { nObject, false, i } );
					bAny = true;
				}
			}
			for ( std::uint32_t i = 0; nMode != MapVertexMode_t::MAP_VERTEX_MODE_VERTICES && i < handles.m_Edges.size(); i++ )
			{
				if ( box.contains( ToWidget( Flatten( handles.EdgeMiddle( i ) ) ) ) )
				{
					picked.push_back( { nObject, true, i } );
					bAny = true;
				}
			}
		}
		if ( bAny || modifiers.testFlag( Qt::ControlModifier ) )
		{
			m_Editor.SetVertexHandles( std::move( picked ) );
		}
		else if ( box.width() < DRAG_THRESHOLD && box.height() < DRAG_THRESHOLD )
		{
			// A click on nothing: another object to edit, or nothing.
			if ( const auto hit = HitAt( at ) )
			{
				GetDocument().SetSelection( GetDocument().Expand( *hit ) );
			}
			m_Editor.SetVertexHandles( {} );
		}
		update();
		return;
	}
	m_bVertexDrag = false;
	if ( m_pMoveScene )
	{
		const vt::map::Point_t offset = VertexOffset( at, modifiers );
		GetDocument().EndPreview();
		m_pMoveScene.reset();
		m_Editor.MoveVertexHandles( offset );
	}
	update();
}

//-----------------------------------------------------------------------------
// Purpose: The block tool's drag (and the entity tool's marker, which follows the mouse while
//          the button is down). Everything lands on the grid: a new box's corners, a pulled side,
//          a moved box's lowest corner.
//-----------------------------------------------------------------------------
void CMapView2D::DragBlock( QPointF at, Qt::KeyboardModifiers modifiers )
{
	const QPointF map = ToMap( at );
	const auto a0 = static_cast<std::size_t>( GetAxis( 0 ) );
	const auto a1 = static_cast<std::size_t>( GetAxis( 1 ) );
	const std::size_t a2 = 3 - a0 - a1;
	if ( m_Editor.GetTool() == MapTool_t::MAP_TOOL_ENTITY )
	{
		vt::map::Point_t marker = m_Editor.GetEntityMarker().value_or( vt::map::Point_t{} );
		marker[ a0 ] = Snap( map.x(), modifiers );
		marker[ a1 ] = Snap( map.y(), modifiers );
		m_Editor.SetEntityMarker( marker );
		return;
	}
	vt::map::Box_t box = m_BoxDragStart;
	switch ( m_nBoxDrag )
	{
		case BoxDrag_t::BOX_DRAG_NONE:
			return;
		case BoxDrag_t::BOX_DRAG_NEW:
		{
			// A click outside the box leaves it be.
			if ( !m_bBoxDragMoved && ( at.toPoint() - m_PressAt ).manhattanLength() < DRAG_THRESHOLD )
			{
				return;
			}
			m_bBoxDragMoved = true;
			m_Editor.SetNewBoxView( { GetAxis( 0 ), GetAxis( 1 ) } );
			const QPointF from{ Snap( m_BoxDragFrom.x(), modifiers ), Snap( m_BoxDragFrom.y(), modifiers ) };
			const QPointF to{ Snap( map.x(), modifiers ), Snap( map.y(), modifiers ) };
			const auto [ flLow, flHigh ] = m_Editor.GetNewBoxDepth( static_cast<int>( a2 ) );
			box.m_Mins[ a0 ] = std::min( from.x(), to.x() );
			box.m_Maxs[ a0 ] = std::max( from.x(), to.x() );
			box.m_Mins[ a1 ] = std::min( from.y(), to.y() );
			box.m_Maxs[ a1 ] = std::max( from.y(), to.y() );
			box.m_Mins[ a2 ] = flLow;
			box.m_Maxs[ a2 ] = flHigh;
			break;
		}
		case BoxDrag_t::BOX_DRAG_MOVE:
		{
			const QPointF corner{ box.m_Mins[ a0 ], box.m_Mins[ a1 ] };
			const QPointF moved = corner + ( map - m_BoxDragFrom );
			const QPointF delta = QPointF{ Snap( moved.x(), modifiers ), Snap( moved.y(), modifiers ) } - corner;
			box.m_Mins[ a0 ] += delta.x();
			box.m_Maxs[ a0 ] += delta.x();
			box.m_Mins[ a1 ] += delta.y();
			box.m_Maxs[ a1 ] += delta.y();
			break;
		}
		case BoxDrag_t::BOX_DRAG_HANDLE:
			// Down the widget is down the view's vertical axis: the handle on top pulls its maximum.
			if ( m_BoxHandle.x() != 0 )
			{
				( m_BoxHandle.x() < 0 ? box.m_Mins : box.m_Maxs )[ a0 ] = Snap( map.x(), modifiers );
			}
			if ( m_BoxHandle.y() != 0 )
			{
				( m_BoxHandle.y() < 0 ? box.m_Maxs : box.m_Mins )[ a1 ] = Snap( map.y(), modifiers );
			}
			for ( const std::size_t a : { a0, a1 } )
			{
				if ( box.m_Mins[ a ] > box.m_Maxs[ a ] )
				{
					std::swap( box.m_Mins[ a ], box.m_Maxs[ a ] );
				}
			}
			break;
	}
	m_Editor.SetNewBox( box );
}

//-----------------------------------------------------------------------------
// Purpose: Resizing pulls the side (or corner) held, the opposite one staying put, so the box's
//          edge lands on the grid. Turning goes about the box's centre, by the angle the mouse
//          has swept round it, in steps (Preferences). Shearing slides the side held along
//          itself, a grid step at a time, the opposite side staying.
//-----------------------------------------------------------------------------
vt::map::Transform_t CMapView2D::HandleTransform( QPointF at, Qt::KeyboardModifiers modifiers ) const
{
	using vt::map::Point_t;
	using vt::map::Transform_t;
	const QPoint h = m_HandleDrag.value_or( QPoint{} );
	const QPointF map = ToMap( at );
	const int a0 = GetAxis( 0 );
	const int a1 = GetAxis( 1 );
	const int a2 = 3 - a0 - a1;
	const auto n0 = static_cast<std::size_t>( a0 );
	const auto n1 = static_cast<std::size_t>( a1 );
	const vt::map::Box_t &bounds = m_DragBounds;
	switch ( m_nHandleMode )
	{
		case MapEditMode_t::MAP_EDIT_MODE_RESIZE:
		{
			Point_t factors{ 1, 1, 1 };
			Point_t pivot = bounds.m_Mins;
			// Down the widget is down the view's vertical axis: the top handle pulls the maximum.
			const std::array<std::tuple<int, std::size_t, bool, double>, 2> pulls{ { { h.x(), n0, h.x() > 0, map.x() }, { h.y(), n1, h.y() < 0, map.y() } } };
			for ( const auto &[ nHandle, nAxis, bMaxs, flTo ] : pulls )
			{
				if ( nHandle == 0 )
				{
					continue;
				}
				const double flDragged = bMaxs ? bounds.m_Maxs[ nAxis ] : bounds.m_Mins[ nAxis ];
				const double flFixed = bMaxs ? bounds.m_Mins[ nAxis ] : bounds.m_Maxs[ nAxis ];
				const double flNew = Snap( flTo, modifiers );
				if ( std::abs( flDragged - flFixed ) > 1e-9 && std::abs( flNew - flFixed ) > 1e-9 )
				{
					factors[ nAxis ] = ( flNew - flFixed ) / ( flDragged - flFixed );
					pivot[ nAxis ] = flFixed;
				}
			}
			return Transform_t::Scaling( pivot, factors );
		}
		case MapEditMode_t::MAP_EDIT_MODE_ROTATE:
		{
			const Point_t pivot = m_DragPivot;
			const QPointF centre = Flatten( pivot );
			const QPointF was = m_HandleFrom - centre;
			const QPointF now = map - centre;
			if ( QPointF::dotProduct( was, was ) < 1e-12 || QPointF::dotProduct( now, now ) < 1e-12 )
			{
				return {};
			}
			double flDegrees = ( std::atan2( now.y(), now.x() ) - std::atan2( was.y(), was.x() ) ) * 180.0 / std::numbers::pi;
			if ( !modifiers.testFlag( Qt::AltModifier ) )
			{
				const double flStep = std::max( 1.0, Look().m_flRotationSnap );
				flDegrees = std::round( flDegrees / flStep ) * flStep;
			}
			// Anticlockwise on screen is the right-hand turn about the axis out of the view only
			// where the view's axes are a right-handed pair (x/y and y/z; x/z is the other way).
			const double flSign = ( a0 + 1 ) % 3 == a1 ? 1.0 : -1.0;
			return Transform_t::Rotation( pivot, a2, flSign * flDegrees );
		}
		case MapEditMode_t::MAP_EDIT_MODE_SHEAR:
		{
			if ( ( h.x() == 0 ) == ( h.y() == 0 ) )
			{
				return {};
			}
			// The held side slides along the other axis; the opposite side is the pivot.
			const bool bAcross = h.y() != 0; // the top or bottom slides along axis 0
			const std::size_t nAxis = bAcross ? n1 : n0;   // across which the slide grows
			const std::size_t nAlong = bAcross ? n0 : n1;
			const double flDelta = Snap( bAcross ? map.x() - m_HandleFrom.x() : map.y() - m_HandleFrom.y(), modifiers );
			const double flExtent = bounds.m_Maxs[ nAxis ] - bounds.m_Mins[ nAxis ];
			if ( flExtent <= 1e-9 )
			{
				return {};
			}
			const bool bMaxsSlides = bAcross ? h.y() < 0 : h.x() > 0;
			Point_t pivot = bounds.m_Mins;
			pivot[ nAxis ] = bMaxsSlides ? bounds.m_Mins[ nAxis ] : bounds.m_Maxs[ nAxis ];
			return Transform_t::Shear( pivot, static_cast<int>( nAxis ), static_cast<int>( nAlong ), ( bMaxsSlides ? 1.0 : -1.0 ) * flDelta / flExtent );
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: The handle's pull shown as it goes.
//-----------------------------------------------------------------------------
void CMapView2D::PreviewHandle( QPointF at, Qt::KeyboardModifiers modifiers )
{
	CMapDocument &document = GetDocument();
	if ( !m_pMoveScene )
	{
		m_pMoveScene = document.GetSharedScene();
		m_MoveSelection = document.GetSelection();
	}
	const vt::map::Transform_t transform = HandleTransform( at, modifiers );
	const MapViewSettings_t &settings = m_Editor.GetSettings();
	document.Preview( vt::map::TransformObjects( *m_pMoveScene, m_MoveSelection, transform, settings.m_bTextureLock, settings.m_bScaleLock ) );
	if ( m_nHandleMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE )
	{
		const double flSign = ( GetAxis( 0 ) + 1 ) % 3 == GetAxis( 1 ) ? 1.0 : -1.0;
		const auto &m = transform.m_Rotation;
		// The angle back out of the matrix, in the view's plane.
		const int a0 = GetAxis( 0 );
		const int a1 = GetAxis( 1 );
		const double flDegrees = flSign * std::atan2( m[ static_cast<std::size_t>( a1 * 3 + a0 ) ], m[ static_cast<std::size_t>( a0 * 3 + a0 ) ] ) * 180.0 / std::numbers::pi;
		m_Editor.ShowCursor( QStringLiteral( "%1°" ).arg( std::lround( flDegrees ) ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose: How far a drag that began at m_MoveFrom moves the selection: snapped so the selection's
//          lowest corner lands on the grid (Alt moves freely), along the view's two axes.
//-----------------------------------------------------------------------------
vt::map::Point_t CMapView2D::DragOffset( QPointF at, Qt::KeyboardModifiers modifiers ) const
{
	QPointF delta = ToMap( at ) - *m_MoveFrom;
	const MapViewSettings_t &settings = m_Editor.GetSettings();
	if ( settings.m_bSnapToGrid && !modifiers.testFlag( Qt::AltModifier ) )
	{
		const auto flGrid = static_cast<double>( settings.m_nGridSize );
		const QPointF corner = m_MoveCorner + delta;
		delta = QPointF{ std::round( corner.x() / flGrid ) * flGrid, std::round( corner.y() / flGrid ) * flGrid } - m_MoveCorner;
	}
	vt::map::Point_t offset{};
	offset[ static_cast<std::size_t>( GetAxis( 0 ) ) ] = delta.x();
	offset[ static_cast<std::size_t>( GetAxis( 1 ) ) ] = delta.y();
	return offset;
}

//-----------------------------------------------------------------------------
// Purpose: The drag's move shown as it goes: the selection itself, or with Shift a copy of it.
//-----------------------------------------------------------------------------
void CMapView2D::PreviewMove( QPointF at, Qt::KeyboardModifiers modifiers )
{
	CMapDocument &document = GetDocument();
	if ( !m_pMoveScene )
	{
		m_pMoveScene = document.GetSharedScene();
		m_MoveSelection = document.GetSelection();
	}
	vt::map::Transform_t move;
	move.m_Offset = DragOffset( at, modifiers );
	const bool bLock = m_Editor.GetSettings().m_bTextureLock;
	document.Preview( modifiers.testFlag( Qt::ShiftModifier ) ? vt::map::CopyObjects( *m_pMoveScene, m_MoveSelection, move, bLock, nullptr ) : vt::map::TransformObjects( *m_pMoveScene, m_MoveSelection, move, bLock ) );
}

//-----------------------------------------------------------------------------
// Purpose: A drag's move given up (Esc): the scene as it was.
//-----------------------------------------------------------------------------
void CMapView2D::CancelMove()
{
	if ( m_pMoveScene )
	{
		GetDocument().EndPreview();
	}
	m_pMoveScene.reset();
	m_MoveSelection.clear();
	m_MoveFrom.reset();
	m_HandleDrag.reset();
	m_RadiusDrag.reset();
	m_bPivotDrag = false;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<vt::map::Point_t> CMapView2D::GetShownPivot() const
{
	return m_Editor.GetTool() == MapTool_t::MAP_TOOL_SELECT ? m_Editor.GetPivot() : std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: The selected entities' radii, while helpers show.
//-----------------------------------------------------------------------------
std::vector<CMapView2D::RadiusHandle_t> CMapView2D::GetRadiusHandles() const
{
	std::vector<RadiusHandle_t> handles;
	const vt::map::CScene *pScene = GetDocument().GetScene();
	if ( !pScene || !m_Editor.GetSettings().m_bHelpers )
		return handles;
	for ( const std::uint32_t nObject : GetDocument().GetSelection() )
	{
		if ( pScene->IsSolidObject( nObject ) || pScene->IsDeleted( nObject ) )
			continue;
		const vt::map::EntityVisual_t &visual = pScene->m_Entities[ pScene->GetIndex( nObject ) ];
		const QPointF centre = Flatten( visual.m_Origin );
		for ( std::size_t n = 0; n < visual.m_Spheres.size() && n < visual.m_SphereKeys.size(); n++ )
			handles.push_back( { nObject, std::string{ visual.m_SphereKeys[ n ] }, centre, ToWidget( centre + QPointF{ visual.m_Spheres[ n ], 0.0 } ) } );
	}
	return handles;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<CMapView2D::RadiusHandle_t> CMapView2D::RadiusHandleAt( QPointF at ) const
{
	const double flHalf = Look().m_nHandleSize / 2.0;
	for ( RadiusHandle_t &handle : GetRadiusHandles() )
	{
		if ( Reached( QRectF{ handle.m_At.x() - flHalf, handle.m_At.y() - flHalf, flHalf * 2.0, flHalf * 2.0 } ).contains( at ) )
			return std::move( handle );
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: Never below one unit: a radius of 0 means "none" to most of these keys.
//-----------------------------------------------------------------------------
std::string CMapView2D::RadiusAt( QPointF at ) const
{
	if ( !m_RadiusDrag )
		return {};
	const QPointF delta = ToMap( at ) - m_RadiusDrag->m_Centre;
	return std::to_string( std::max( 1L, std::lround( std::hypot( delta.x(), delta.y() ) ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The cursor says what a press would do: pull a handle (an arrow across it, a cross
//          for a turn), move the pivot or the selection, or pick.
//-----------------------------------------------------------------------------
void CMapView2D::UpdateCursor( QPointF at )
{
	if ( m_bSpaceHeld || m_PanFrom )
	{
		return;
	}
	if ( const std::optional<CutHandle_t> handle = m_CutDrag ? std::nullopt : CutHandleAt( at ); handle || m_CutDrag )
	{
		const bool bAcross = handle ? handle->m_bAcross : GetAxis( 0 ) == static_cast<int>( m_CutDrag->first );
		setCursor( bAcross ? Qt::SizeHorCursor : Qt::SizeVerCursor );
		return;
	}
	Qt::CursorShape nShape = Qt::ArrowCursor;
	const vt::map::Box_t bounds = GetDocument().GetSelectionBounds();
	// The block tool's box and the select tool's: an arrow across a handle, a cross inside.
	std::optional<QRectF> shownBox;
	if ( const MapTool_t nTool = m_Editor.GetTool(); ( nTool == MapTool_t::MAP_TOOL_BLOCK || nTool == MapTool_t::MAP_TOOL_CORDON ) && m_Editor.GetNewBox() )
		shownBox = RectOf( *m_Editor.GetNewBox() );
	else if ( nTool == MapTool_t::MAP_TOOL_SELECT && m_PendingBox )
		shownBox = QRectF{ ToWidget( m_PendingBox->topLeft() ), ToWidget( m_PendingBox->bottomRight() ) }.normalized();
	if ( shownBox )
	{
		if ( const std::optional<QPoint> where = BoxHandleAt( *shownBox, at ) )
		{
			setCursor( SizeCursor( *where ) );
			return;
		}
		if ( shownBox->adjusted( -2.0, -2.0, 2.0, 2.0 ).contains( at ) )
		{
			setCursor( Qt::SizeAllCursor );
			return;
		}
	}
	if ( m_Editor.GetTool() == MapTool_t::MAP_TOOL_SELECT && RadiusHandleAt( at ) )
	{
		setCursor( Qt::SizeHorCursor );
		return;
	}
	if ( m_Editor.GetTool() == MapTool_t::MAP_TOOL_SELECT && !bounds.IsEmpty() )
	{
		const MapEditMode_t nMode = m_Editor.GetEditMode();
		if ( const std::optional<vt::map::Point_t> pivot = nMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE ? GetShownPivot() : std::nullopt )
		{
			const QPointF p = ToWidget( Flatten( *pivot ) );
			const double flReach = Look().m_nHandleSize / 2.0 + 3.0 + Look().m_nHandleReach;
			if ( std::abs( p.x() - at.x() ) <= flReach && std::abs( p.y() - at.y() ) <= flReach )
			{
				setCursor( Qt::SizeAllCursor );
				return;
			}
		}
		for ( const auto &[ where, handle ] : HandlesOf( RectOf( bounds ) ) )
		{
			if ( HandleInMode( where, nMode ) && Reached( handle ).contains( at ) )
			{
				if ( nMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE )
				{
					setCursor( RotateCursor() );
					return;
				}
				nShape = nMode == MapEditMode_t::MAP_EDIT_MODE_SHEAR ? ( where.x() == 0 ? Qt::SizeHorCursor : Qt::SizeVerCursor ) : SizeCursor( where );
				setCursor( nShape );
				return;
			}
		}
		const double flSlack = 2.0 / m_flZoom;
		if ( QRectF{ Flatten( bounds.m_Mins ), Flatten( bounds.m_Maxs ) }.normalized().adjusted( -flSlack, -flSlack, flSlack, flSlack ).contains( ToMap( at ) ) )
		{
			nShape = Qt::SizeAllCursor;
		}
	}
	setCursor( nShape );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::mouseMoveEvent( QMouseEvent *pEvent )
{
	if ( m_Editor.GetBrushEdit().HandleEvent( *this, pEvent ) )
	{
		pEvent->accept();
		return;
	}
	ReportCursor( pEvent->position() );
	if ( m_pCameraDragBase )
	{
		DragCamera( pEvent->position(), pEvent->modifiers() );
		return;
	}
	if ( m_PanFrom )
	{
		const QPoint delta = pEvent->position().toPoint() - *m_PanFrom;
		m_PanFrom = pEvent->position().toPoint();
		SetCenter( m_Center + QPointF{ -delta.x() / m_flZoom, delta.y() / m_flZoom } );
		return;
	}
	if ( m_CutDrag && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		// On the grid, and never past the other value.
		const auto [ nAxis, bUpper ] = *m_CutDrag;
		const QPointF map = ToMap( pEvent->position() );
		const double flValue = Snap( GetAxis( 0 ) == static_cast<int>( nAxis ) ? map.x() : map.y(), pEvent->modifiers() );
		MapViewCut_t cut = m_Editor.GetSettings().m_Cut2D;
		if ( bUpper )
			cut.m_flMax[ nAxis ] = std::max( flValue, cut.m_flMin[ nAxis ] );
		else
			cut.m_flMin[ nAxis ] = std::min( flValue, cut.m_flMax[ nAxis ] );
		m_Editor.SetCut2D( cut );
		return;
	}
	if ( m_nBoxDrag != BoxDrag_t::BOX_DRAG_NONE && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		DragBlock( pEvent->position(), pEvent->modifiers() );
		return;
	}
	if ( ( m_bVertexDrag || m_VertexBoxFrom ) && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		DragVertex( pEvent->position(), pEvent->modifiers() );
		return;
	}
	if ( m_nClipDrag >= 0 && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		DragClip( pEvent->position(), pEvent->modifiers() );
		return;
	}
	if ( m_HandleDrag && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		PreviewHandle( pEvent->position(), pEvent->modifiers() );
		return;
	}
	if ( m_bPendingDrag && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		DragPendingBox( pEvent->position() );
		return;
	}
	if ( m_RadiusDrag && m_pMoveScene && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		const std::string szValue = RadiusAt( pEvent->position() );
		const vt::map::CScene &base = *m_pMoveScene;
		GetDocument().Preview( vt::map::EditEntities( base, { m_RadiusDrag->m_nObject }, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetKeyValue( base.m_Map, entity, m_RadiusDrag->m_szKey, szValue ); } ) );
		m_Editor.ShowCursor( QStringLiteral( "%1 %2" ).arg( QString::fromStdString( m_RadiusDrag->m_szKey ), QString::fromStdString( szValue ) ) );
		return;
	}
	if ( m_bPivotDrag && ( pEvent->buttons() & Qt::LeftButton ) )
	{
		// On the grid (Alt: free); the axis this view doesn't show keeps its place.
		if ( std::optional<vt::map::Point_t> pivot = m_Editor.GetPivot() )
		{
			const QPointF map = ToMap( pEvent->position() );
			( *pivot )[ static_cast<std::size_t>( GetAxis( 0 ) ) ] = Snap( map.x(), pEvent->modifiers() );
			( *pivot )[ static_cast<std::size_t>( GetAxis( 1 ) ) ] = Snap( map.y(), pEvent->modifiers() );
			m_Editor.SetPivot( *pivot );
		}
		return;
	}
	if ( m_MoveFrom && ( pEvent->buttons() & Qt::LeftButton ) && ( m_pMoveScene || ( pEvent->position().toPoint() - m_PressAt ).manhattanLength() >= DRAG_THRESHOLD ) )
	{
		setCursor( Qt::ClosedHandCursor );
		PreviewMove( pEvent->position(), pEvent->modifiers() );
		return;
	}
	if ( m_BoxFrom )
	{
		update();
	}
	if ( pEvent->buttons() == Qt::NoButton )
	{
		UpdateCursor( pEvent->position() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A click picks (Ctrl toggles); a drag leaves a box to select with Enter.
//-----------------------------------------------------------------------------
void CMapView2D::mouseReleaseEvent( QMouseEvent *pEvent )
{
	if ( m_Editor.GetBrushEdit().HandleEvent( *this, pEvent ) )
	{
		pEvent->accept();
		return;
	}
	if ( m_pCameraDragBase && pEvent->button() == Qt::LeftButton )
	{
		DragCamera( pEvent->position(), pEvent->modifiers() );
		EndCameraDrag( true );
		return;
	}
	if ( m_PanFrom )
	{
		m_PanFrom.reset();
		setCursor( m_bSpaceHeld ? Qt::OpenHandCursor : Qt::ArrowCursor );
		return;
	}
	if ( m_CutDrag && pEvent->button() == Qt::LeftButton )
	{
		m_CutDrag.reset();
		return;
	}
	if ( m_nBoxDrag != BoxDrag_t::BOX_DRAG_NONE && pEvent->button() == Qt::LeftButton )
	{
		m_nBoxDrag = BoxDrag_t::BOX_DRAG_NONE;
		m_PressAt = {};
		return;
	}
	if ( m_nClipDrag >= 0 && pEvent->button() == Qt::LeftButton )
	{
		m_nClipDrag = -1;
		m_PressAt = {};
		return;
	}
	if ( m_bPivotDrag && pEvent->button() == Qt::LeftButton )
	{
		m_bPivotDrag = false;
		m_PressAt = {};
		return;
	}
	if ( m_bPendingDrag && pEvent->button() == Qt::LeftButton )
	{
		m_bPendingDrag = false;
		const QPoint moved = pEvent->position().toPoint() - m_PressAt;
		m_PressAt = {};
		if ( !m_PendingHandle && std::abs( moved.x() ) < DRAG_THRESHOLD && std::abs( moved.y() ) < DRAG_THRESHOLD )
		{
			// A click inside the box, not a drag: it picks, as a click anywhere does.
			m_PendingBox.reset();
			CMapDocument &document = GetDocument();
			const bool bControl = pEvent->modifiers().testFlag( Qt::ControlModifier );
			if ( const auto hit = HitAt( pEvent->position() ) )
			{
				const std::vector<std::uint32_t> objects = document.Expand( *hit );
				if ( bControl )
					document.ToggleSelection( objects );
				else
					document.SetSelection( objects );
			}
			else if ( !bControl )
				document.ClearSelection();
		}
		UpdateCursor( pEvent->position() );
		update();
		return;
	}
	if ( ( m_bVertexDrag || m_VertexBoxFrom ) && pEvent->button() == Qt::LeftButton )
	{
		ReleaseVertex( pEvent->position(), pEvent->modifiers() );
		m_PressAt = {};
		return;
	}
	if ( pEvent->button() == Qt::LeftButton && m_RadiusDrag )
	{
		// The radius, as one step to undo.
		const RadiusHandle_t handle = *m_RadiusDrag;
		const std::string szValue = RadiusAt( pEvent->position() );
		m_RadiusDrag.reset();
		CancelMove();
		CMapDocument &document = GetDocument();
		if ( const vt::map::CScene *pScene = document.GetScene() )
		{
			vt::map::MapEdit_t edit = vt::map::EditEntities( *pScene, { handle.m_nObject }, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetKeyValue( pScene->m_Map, entity, handle.m_szKey, szValue ); } );
			document.Edit( std::move( edit ), tr( "Change %1" ).arg( QString::fromStdString( handle.m_szKey ) ) );
		}
		m_PressAt = {};
		UpdateCursor( pEvent->position() );
		return;
	}
	if ( pEvent->button() == Qt::LeftButton && m_HandleDrag )
	{
		// The handle's pull, as one step to undo.
		const vt::map::Transform_t transform = HandleTransform( pEvent->position(), pEvent->modifiers() );
		const QString szName = m_nHandleMode == MapEditMode_t::MAP_EDIT_MODE_RESIZE ? tr( "Resize" ) : m_nHandleMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE ? tr( "Rotate" )
																																							: tr( "Shear" );
		CancelMove();
		m_Editor.TransformSelection( transform, szName );
		m_PressAt = {};
		update();
		return;
	}
	if ( pEvent->button() != Qt::LeftButton || !m_BoxFrom )
	{
		return;
	}
	if ( m_pMoveScene )
	{
		// The drag's move, as one step to undo; Shift held as it ends makes it a copy.
		const vt::map::Point_t offset = DragOffset( pEvent->position(), pEvent->modifiers() );
		CancelMove();
		if ( offset != vt::map::Point_t{} )
		{
			m_Editor.MoveSelection( offset, pEvent->modifiers().testFlag( Qt::ShiftModifier ) );
		}
		m_BoxFrom.reset();
		m_PressAt = {};
		UpdateCursor( pEvent->position() );
		update();
		return;
	}
	const bool bInside = m_MoveFrom.has_value();
	m_MoveFrom.reset();
	CMapDocument &document = GetDocument();
	const QPoint moved = pEvent->position().toPoint() - m_PressAt;
	const bool bControl = pEvent->modifiers().testFlag( Qt::ControlModifier );
	if ( std::abs( moved.x() ) < DRAG_THRESHOLD && std::abs( moved.y() ) < DRAG_THRESHOLD )
	{
		m_PendingBox.reset();
		if ( bInside && !bControl )
		{
			// A click inside the selection goes to the next of Hammer's edit modes.
			m_Editor.RunAction( MapAction_t::MAP_ACTION_EDIT_MODE, this );
		}
		else if ( const auto hit = HitAt( pEvent->position() ) )
		{
			const std::vector<std::uint32_t> objects = document.Expand( *hit );
			if ( bControl )
			{
				document.ToggleSelection( objects );
			}
			else
			{
				document.SetSelection( objects );
			}
		}
		else if ( !bControl )
		{
			document.ClearSelection();
		}
	}
	else
	{
		m_PendingBox = QRectF{ *m_BoxFrom, ToMap( pEvent->position() ) }.normalized();
	}
	m_BoxFrom.reset();
	m_PressAt = {};
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::wheelEvent( QWheelEvent *pEvent )
{
	if ( m_Editor.GetBrushEdit().HandleEvent( *this, pEvent ) )
	{
		pEvent->accept();
		return;
	}
	const double flNotches = pEvent->angleDelta().y() / 120.0;
	if ( flNotches != 0.0 )
	{
		Zoom( std::pow( Look().m_flWheelZoom, flNotches ), pEvent->position() );
	}
	pEvent->accept();
}

//-----------------------------------------------------------------------------
// Purpose: Space is held to pan; everything else goes through the key map.
//-----------------------------------------------------------------------------
void CMapView2D::keyPressEvent( QKeyEvent *pEvent )
{
	if ( m_Editor.GetBrushEdit().HandleEvent( *this, pEvent ) )
	{
		pEvent->accept();
		return;
	}
	if ( pEvent->key() == Qt::Key_Space && pEvent->modifiers() == Qt::NoModifier )
	{
		if ( !pEvent->isAutoRepeat() )
		{
			m_bSpaceHeld = true;
			setCursor( Qt::OpenHandCursor );
		}
		return;
	}
	CMapView::keyPressEvent( pEvent );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::keyReleaseEvent( QKeyEvent *pEvent )
{
	if ( pEvent->key() == Qt::Key_Space && !pEvent->isAutoRepeat() )
	{
		m_bSpaceHeld = false;
		if ( !m_PanFrom )
		{
			setCursor( Qt::ArrowCursor );
		}
		return;
	}
	CMapView::keyReleaseEvent( pEvent );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapView2D::leaveEvent( QEvent *pEvent )
{
	m_Editor.ShowCursor( {} );
	CMapView::leaveEvent( pEvent );
}

//-----------------------------------------------------------------------------
// Purpose: The status bar's "@ x, y" in this view's axes.
//-----------------------------------------------------------------------------
void CMapView2D::ReportCursor( QPointF at )
{
	const QPointF map = ToMap( at );
	m_Editor.ShowCursor( QStringLiteral( "@%1, %2" ).arg( std::lround( map.x() ) ).arg( std::lround( map.y() ) ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapView2D::Run( MapAction_t nAction )
{
	const double flStep = Look().m_nScrollStep / m_flZoom;
	// The arrows nudge the selection a grid step along the view's axes (with Shift, a copy).
	auto nudge = [ this ]( int nRight, int nUp, bool bClone ) {
		const auto flGrid = static_cast<double>( m_Editor.GetSettings().m_nGridSize );
		vt::map::Point_t offset{};
		offset[ static_cast<std::size_t>( GetAxis( 0 ) ) ] = nRight * flGrid;
		offset[ static_cast<std::size_t>( GetAxis( 1 ) ) ] = nUp * flGrid;
		m_Editor.MoveSelection( offset, bClone );
		return true;
	};
	const bool bNudge = Look().m_bArrowsNudge && !GetDocument().GetSelection().empty();
	switch ( nAction )
	{
		case MapAction_t::MAP_ACTION_SCROLL_UP:
			if ( bNudge )
			{
				return nudge( 0, 1, false );
			}
			break;
		case MapAction_t::MAP_ACTION_SCROLL_DOWN:
			if ( bNudge )
			{
				return nudge( 0, -1, false );
			}
			break;
		case MapAction_t::MAP_ACTION_SCROLL_LEFT:
			if ( bNudge )
			{
				return nudge( -1, 0, false );
			}
			break;
		case MapAction_t::MAP_ACTION_SCROLL_RIGHT:
			if ( bNudge )
			{
				return nudge( 1, 0, false );
			}
			break;
		case MapAction_t::MAP_ACTION_CLONE_UP: return nudge( 0, 1, true );
		case MapAction_t::MAP_ACTION_CLONE_DOWN: return nudge( 0, -1, true );
		case MapAction_t::MAP_ACTION_CLONE_LEFT: return nudge( -1, 0, true );
		case MapAction_t::MAP_ACTION_CLONE_RIGHT: return nudge( 1, 0, true );
		default:
			break;
	}
	switch ( nAction )
	{
		case MapAction_t::MAP_ACTION_NEXT_AXIS:
			SetType( m_nType == MapViewType_t::MAP_VIEW_TYPE_TOP ? MapViewType_t::MAP_VIEW_TYPE_FRONT : m_nType == MapViewType_t::MAP_VIEW_TYPE_FRONT ? MapViewType_t::MAP_VIEW_TYPE_SIDE
																																					  : MapViewType_t::MAP_VIEW_TYPE_TOP );
			m_Editor.ViewTypeChanged( this );
			return true;
		case MapAction_t::MAP_ACTION_ZOOM_IN: Zoom( Look().m_flKeyZoom ); return true;
		case MapAction_t::MAP_ACTION_ZOOM_OUT: Zoom( 1.0 / Look().m_flKeyZoom ); return true;
		case MapAction_t::MAP_ACTION_SCROLL_UP: SetCenter( m_Center + QPointF{ 0, flStep } ); return true;
		case MapAction_t::MAP_ACTION_SCROLL_DOWN: SetCenter( m_Center - QPointF{ 0, flStep } ); return true;
		case MapAction_t::MAP_ACTION_SCROLL_LEFT: SetCenter( m_Center - QPointF{ flStep, 0 } ); return true;
		case MapAction_t::MAP_ACTION_SCROLL_RIGHT: SetCenter( m_Center + QPointF{ flStep, 0 } ); return true;
		case MapAction_t::MAP_ACTION_ENTER:
			if ( m_PendingBox )
			{
				std::vector<std::uint32_t> objects;
				for ( const std::uint32_t n : ObjectsIn( *m_PendingBox ) )
				{
					const std::vector<std::uint32_t> expanded = GetDocument().Expand( n );
					objects.insert( objects.end(), expanded.begin(), expanded.end() );
				}
				if ( QApplication::keyboardModifiers().testFlag( Qt::ControlModifier ) )
				{
					GetDocument().AddToSelection( objects );
				}
				else
				{
					GetDocument().SetSelection( std::move( objects ) );
				}
				m_PendingBox.reset();
				update();
				return true;
			}
			return false;
		case MapAction_t::MAP_ACTION_ESCAPE:
			if ( m_pCameraDragBase )
			{
				EndCameraDrag( false );
				return true;
			}
			// The editor drops the box or marker; the drag mustn't bring it back.
			m_nBoxDrag = BoxDrag_t::BOX_DRAG_NONE;
			if ( m_bPendingDrag && m_PendingBox )
			{
				// The pull undone, the box kept as it was.
				*m_PendingBox = m_PendingStart;
				m_bPendingDrag = false;
				update();
				return true;
			}
			if ( m_pMoveScene || m_HandleDrag )
			{
				CancelMove();
				m_BoxFrom.reset();
				update();
				return true;
			}
			if ( m_PendingBox || m_BoxFrom )
			{
				m_PendingBox.reset();
				m_BoxFrom.reset();
				update();
				return true;
			}
			return false;
		default:
			return false;
	}
}
