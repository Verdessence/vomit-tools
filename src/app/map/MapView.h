//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What the map's 2D and 3D views share: Hammer's keys taken before the window's
//          shortcuts, focus following the mouse between views as in Hammer, and the way back to
//          the editor for commands that act on every view.
//
//===========================================================================//
#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <optional>

#include <QLineF>

#include <QWidget>

#include "map/Geometry.h"
#include "map/MapKeys.h"

class CMapDocument;
class CMapEditor;

// Which kind each pane shows; any pane can show any of them.
enum class MapViewType_t
{
	MAP_VIEW_TYPE_3D_WIREFRAME,
	MAP_VIEW_TYPE_3D_FLAT,
	MAP_VIEW_TYPE_3D_TEXTURED,
	MAP_VIEW_TYPE_3D_TEXTURED_SHADED,
	MAP_VIEW_TYPE_3D_LIGHTMAP_GRID,
	MAP_VIEW_TYPE_TOP,   // 2D x/y
	MAP_VIEW_TYPE_FRONT, // 2D y/z
	MAP_VIEW_TYPE_SIDE,  // 2D x/z
	MAP_VIEW_TYPE_3D_LIGHTING, // textured, lit by the lighting preview
};

[[nodiscard]] inline bool Is2DView( MapViewType_t nType )
{
	return nType == MapViewType_t::MAP_VIEW_TYPE_TOP || nType == MapViewType_t::MAP_VIEW_TYPE_FRONT || nType == MapViewType_t::MAP_VIEW_TYPE_SIDE;
}

// The tools of Hammer's tool bar that the editor has so far.
enum class MapTool_t
{
	MAP_TOOL_SELECT,
	MAP_TOOL_MAGNIFY,
	MAP_TOOL_CAMERA,
	MAP_TOOL_ENTITY,
	MAP_TOOL_BLOCK,
	MAP_TOOL_TEXTURE, // Hammer's Texture Application: faces picked in 3D, the Face Edit sheet
	MAP_TOOL_CLIP,    // Hammer's clipping tool: a line dragged in 2D, Enter cuts the selection
	MAP_TOOL_CORDON,  // Hammer's Edit Cordon Bounds: the cordon's box dragged like a new block's
	MAP_TOOL_OVERLAY, // Shift+O: place and edit overlays
	MAP_TOOL_DECAL,   // Shift+D: place an infodecal on a picked surface
	MAP_TOOL_VERTEX,  // Hammer's Vertex Tool: the selected solids' corners and edges dragged in 2D
	MAP_TOOL_SPRINKLE, // Hammer++'s Sprinkle Tool: entities painted on the surfaces in 3D
	MAP_TOOL_BRUSH_EDIT,
	MAP_TOOL_POLYGON,
	MAP_TOOL_SPLINE,  // a path of points with a strip of displacements swept along it (map/Spline.h)
	MAP_TOOL_PHYSICS, // the selection falls and settles (map/Physics.h, Hammer++'s Physics Simulation)
};

// What the vertex tool shows as handles: Hammer's cycle (Shift+V again).
enum class MapVertexMode_t
{
	MAP_VERTEX_MODE_BOTH,
	MAP_VERTEX_MODE_VERTICES,
	MAP_VERTEX_MODE_EDGES,
};

// What the selection's handles do in the 2D views: Hammer's cycle, a click inside the selection
// (or X) going to the next.
enum class MapEditMode_t
{
	MAP_EDIT_MODE_RESIZE,
	MAP_EDIT_MODE_ROTATE,
	MAP_EDIT_MODE_SHEAR,
};

// The world grid's plane: a point of it (where its lines are counted from) and its axes, two
// along it and the one out of it (unit vectors, square to each other).
struct MapGridPlane_t
{
	vt::map::Point_t m_Origin{};
	std::array<vt::map::Point_t, 3> m_Axes{ { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } };

	// Whether its axes are the world's, in any order and either way: a box drawn on it is then
	// a box along the world's axes too.
	[[nodiscard]] bool IsAlongWorld() const
	{
		for ( const vt::map::Point_t &axis : m_Axes )
		{
			int nOnes = 0;
			for ( const double flPart : axis )
			{
				if ( std::abs( std::abs( flPart ) - 1.0 ) < 1e-9 )
					nOnes++;
				else if ( std::abs( flPart ) > 1e-9 )
					return false;
			}
			if ( nOnes != 1 )
				return false;
		}
		return true;
	}
	// A point from the plane's own measures (along its axes from its origin), and back.
	[[nodiscard]] vt::map::Point_t ToWorld( const vt::map::Point_t &local ) const
	{
		vt::map::Point_t world = m_Origin;
		for ( std::size_t a = 0; a < 3; a++ )
			world = vt::map::Add( world, vt::map::Scale( m_Axes[ a ], local[ a ] ) );
		return world;
	}
	[[nodiscard]] vt::map::Point_t ToLocal( const vt::map::Point_t &world ) const
	{
		const vt::map::Point_t from = vt::map::Subtract( world, m_Origin );
		return { vt::map::Dot( from, m_Axes[ 0 ] ), vt::map::Dot( from, m_Axes[ 1 ] ), vt::map::Dot( from, m_Axes[ 2 ] ) };
	}
	bool operator==( const MapGridPlane_t & ) const = default;
};

// How the views draw, shared by all of a map's views (Hammer's View menu toggles).
// The 2D views' cut (the 2D Cut panel): on each axis (x, y, z) that is on, only objects that
// reach between its two values are drawn and picked in the 2D views, so one floor of a
// building or one part of a map can be worked on without the wireframe of the rest over it.
// The 3D views draw everything.
struct MapViewCut_t
{
	std::array<bool, 3> m_bOn{};
	std::array<double, 3> m_flMin{};
	std::array<double, 3> m_flMax{};

	[[nodiscard]] bool IsOn() const { return m_bOn[ 0 ] || m_bOn[ 1 ] || m_bOn[ 2 ]; }
	// Whether an object with these bounds is kept: it has to reach into the cut, not just touch
	// it, so with a storey's heights the crates standing on the storey above (their bottom at
	// the cut's top) are left out, and so is the floor slab below. A box flat on an axis is
	// kept on the cut's edge.
	[[nodiscard]] bool Keeps( const vt::map::Box_t &box ) const
	{
		for ( std::size_t i = 0; i < 3; i++ )
		{
			if ( !m_bOn[ i ] )
				continue;
			const bool bFlat = box.m_Maxs[ i ] <= box.m_Mins[ i ];
			if ( bFlat ? box.m_Maxs[ i ] < m_flMin[ i ] || box.m_Mins[ i ] > m_flMax[ i ] : box.m_Maxs[ i ] <= m_flMin[ i ] || box.m_Mins[ i ] >= m_flMax[ i ] )
				return false;
		}
		return true;
	}

	friend bool operator==( const MapViewCut_t &, const MapViewCut_t & ) = default;
};

struct MapViewSettings_t
{
	int m_nGridSize = 64;
	bool m_bShowGrid = true;
	bool m_bShow3DGrid = false; // the grid on the faces in 3D views (Hammer's P)
	bool m_bWorldGrid = false;  // the grid on a plane of its own in 3D views, where there are no faces yet
	MapGridPlane_t m_WorldGrid;   // that plane
	bool m_bSnapToGrid = true;    // Shift+W
	bool m_bTextureLock = true;   // textures move with the faces
	bool m_bScaleLock = false;    // and stretch with them (Hammer's Texture Scale Lock)
	bool m_bPivot = true;         // Ctrl+P: turns go about Hammer++'s pivot
	bool m_bModels2D = true;      // Shift+M
	bool m_bNames = true;         // Ctrl+Shift+N
	bool m_bHelpers = true;       // Ctrl+Shift+H
	bool m_bToolTextures = true;  // Ctrl+Shift+F2 (not nodraw, which has a toggle of its own)
	bool m_bNodraw = true;
	bool m_bSkybox3D = true;      // Alt+V
	bool m_bSkyFaces = true;      // sky faces show the map's sky; off, tools/toolsskybox itself
	bool m_bSky2D = true;         // the map's 2D sky behind everything in the textured 3D views
	bool m_bOriginAxes = true;    // the world's X, Y and Z axes at 0 0 0 in the 3D views
	bool m_bEntityAngles = true;  // which way nearby point entities face, in the 3D views
	bool m_bEntityLabels = false; // nearby entities' classnames and targetnames, in the 3D views
	bool m_bEntityLabelsFront = false; // and drawn over what stands in front of them
	bool m_bFog = true;           // env_fog_controller's fog in the textured 3D views
	int m_nFogController = 0;     // the one shown (its entity id); 0: the first that starts on
	bool m_bWalkable = false;     // the selected displacements' steep triangles tinted (Hammer's Display walkable area)
	bool m_bParticles = true;     // info_particle_system playing in the 3D views
	bool m_bParticlesSelected = false; // and only the selected ones
	bool m_bPortalCull = false;        // 3D: the Visibility panel's preview of what the game leaves undrawn
	bool m_bCullAreaportals = true;    // closed areaportals cut off what is behind them
	bool m_bCullOccluders = true;      // active func_occluders hide the entities behind them
	bool m_bCullVis = true;            // a compile's visibility sets (where hint and skip count)
	bool m_bShowHintSkip = false;      // hint and skip brushes shown though the game draws neither
	bool m_bDetailProps = true;   // the detail props vbsp would scatter, in the textured 3D views
	bool m_bUseGroupColors = true;
	bool m_bDrawVertices = true;
	bool m_bCenterHandles = true;
	bool m_bHideSmallGrid = true;  // grid lines closer than a few pixels left out
	int m_nHighlightEvery = 8;     // every this many lines brighter (GridHighSpec)
	MapViewCut_t m_Cut2D;          // what the 2D views leave out (not saved: a cut left on would hide work)

	friend bool operator==( const MapViewSettings_t &, const MapViewSettings_t & ) = default;
};

class CMapView : public QWidget
{
	Q_OBJECT

public:
	CMapView( CMapEditor &editor, QWidget *pParent = nullptr );

	[[nodiscard]] virtual MapViewType_t GetType() const = 0;
	// Shows the view as another type of the same kind (another 2D axis, another 3D look).
	virtual void SetType( MapViewType_t nType ) = 0;
	// Commands for this view alone; true if handled. The editor gets the ones it doesn't take.
	virtual bool Run( MapAction_t nAction ) = 0;
	// Brings box into view (Ctrl+E, Ctrl+Shift+E).
	virtual void CenterOn( const vt::map::Box_t &box ) = 0;

protected:
	bool event( QEvent *pEvent ) override;
	void enterEvent( QEnterEvent *pEvent ) override;
	void keyPressEvent( QKeyEvent *pEvent ) override;
	void mouseDoubleClickEvent( QMouseEvent *pEvent ) override;
	void focusInEvent( QFocusEvent *pEvent ) override;
	void focusOutEvent( QFocusEvent *pEvent ) override;
	[[nodiscard]] MapKeyContext_t GetKeyContext() const { return Is2DView( GetType() ) ? MapKeyContext_t::MAP_KEY_CONTEXT_2D : MapKeyContext_t::MAP_KEY_CONTEXT_3D; }
	[[nodiscard]] CMapDocument &GetDocument() const;

	using PortalProjection_t = std::function<std::optional<QLineF>( const vt::map::Point_t &, const vt::map::Point_t & )>;
	[[nodiscard]] virtual PortalProjection_t PortalProjection() const = 0;
	void PaintPortals( QPainter &painter ) const;
	[[nodiscard]] bool PickPortal( QPointF at );

	CMapEditor &m_Editor;
};
