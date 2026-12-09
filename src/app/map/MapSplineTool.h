//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The spline tool: points clicked on surfaces in 3D (or on the grid in 2D) make a smooth
//          path, drawn as it will be swept (each piece's outline, the middle line); Enter makes
//          the strip of displacement pieces (map/Spline.h). The points can be dragged, inserted
//          on the curve and removed, picked several at a time (Shift) and moved, turned or
//          scaled with Brush Edit's keys (G, R, E, then X/Y/Z to lock); the picked point's
//          handle sets how the curve leaves it. Picking a spline's piece and choosing the tool
//          edits that spline: every change makes its pieces again, as one undo step each. While
//          a new path is laid out, Ctrl+Z takes its points back one at a time.
//          The side panel holds its width, piece length, power, thickness, material, loop and
//          grouping. The picked point's diamond sets its own width.
//
//          It also lays out the Terrain Generator's control points (EditTerrain): its points
//          are the panel's, every change handed to the panel as it is made, each path of them
//          drawn as the terrain will follow it. A click with a point picked places one joined
//          to it, so picking a point partway along a path and clicking branches off it; a
//          cave's picked point has a second diamond for its height in the side views. The Node
//          fields set the picked points' role (a waterfall's drop, a cave's shaft...), place,
//          sizes and their own landform settings (Verd 2026-12-09); Ctrl+click on another point
//          joins the picked one to it (again, parts them), so points may join several and
//          close loops, and a path being placed that ends on a point joins it. Enter makes the
//          terrain (again in place when it was made before); Escape (with nothing picked) goes
//          back to the block tool.
//
//===========================================================================//
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <set>
#include <utility>
#include <vector>

#include <QWidget>

#include "map/MapModalTransform.h"
#include "map/Spline.h"
#include "map/Terrain.h"

class CMapEditor;
class CMapView;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QEvent;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPainter;
class QPolygonF;
class QPushButton;
class QSpinBox;

class CMapSplineTool : public QWidget
{
	Q_OBJECT

public:
	explicit CMapSplineTool( CMapEditor &editor );

	// The tool chosen (or left): on choosing, a selected spline piece's spline is taken up.
	void SetActive( bool bActive );
	bool HandleEvent( CMapView &view, QEvent *pEvent );
	void Paint( CMapView &view, QPainter &painter ) const;
	// The keys the tool takes before the window's shortcuts see them (Ctrl+Z on a new path,
	// Ctrl+X, the transform keys with points picked, anything while a transform is typed).
	[[nodiscard]] bool WantsKey( const QKeyEvent &key ) const;

	// The path as it stands (its id is the spline's when editing one, else 0).
	[[nodiscard]] const vt::map::Spline_t &GetSpline() const { return m_Spline; }
	[[nodiscard]] bool IsEditing() const { return m_Spline.m_nId != 0; }
	// The picked points (the last one picked is the one whose handle shows).
	[[nodiscard]] const std::set<std::size_t> &GetPicked() const { return m_Picked; }
	void Pick( std::size_t nPoint, bool bAdd );
	// A point at the end of the path, and one between two, as clicks make them.
	void AddPoint( const vt::map::Point_t &point );
	void InsertPoint( std::size_t nAfter, const vt::map::Point_t &point );
	void MovePoint( std::size_t nPoint, const vt::map::Point_t &point );
	void RemovePoint( std::size_t nPoint );
	// The picked points moved, turned or scaled together (one rebuild of an edited spline).
	void TransformPicked( const vt::map::Transform_t &transform );
	// A point's handle: its own (across the ground), or none for the curve's own.
	void SetHandle( std::size_t nPoint, std::optional<vt::map::Point_t> handle );
	// Where a point's handle reaches: its own, else the curve's own way out of it.
	[[nodiscard]] vt::map::Point_t HandleOf( std::size_t nPoint ) const;
	// A new path's points back as they were before the last change, and forward again.
	bool Undo();
	bool Redo();
	// Makes the pieces: a new spline's (then edits it), or the edited one's again. False with a
	// status message when they can't be made.
	bool Build();
	// Drops the points of a new path; for an edited one, puts the panel back as the map has it.
	void Cancel();
	// Takes up the spline a solid (by object number) is a piece of.
	bool EditSplineOf( std::uint32_t nObject );
	// Deletes the edited spline and its pieces.
	void DeleteSpline();
	// The Terrain Generator's control points taken up (the tool is chosen after); leaving the
	// tool puts back the path it had.
	void EditTerrain();
	[[nodiscard]] bool IsEditingTerrain() const { return m_bTerrain; }
	// A curve sampled finely (every few units), drawn as cheaply as it can look the same:
	// thinned to a point every few pixels on the screen; dashed, one unsmoothed line (a dash
	// runs on across its pieces), else smoothed pieces with no joins to work out. The pen and
	// antialiasing as the painter has them are set aside. A 3000-sample curve across a view
	// took 6 ms as one smoothed line.
	static void DrawCurve( QPainter &painter, const QPolygonF &points, bool bDashed );
	// The panel's points changed elsewhere (typed in its list): taken up again.
	void TerrainChanged();
	// The tool's points as the Terrain Generator keeps them, when laying out terrain.
	[[nodiscard]] std::vector<vt::map::TerrainControlPoint_t> TerrainPoints() const;
	// Joins the picked points to another, or parts them (Ctrl+click).
	void ToggleJoin( std::size_t nPoint );
	// A picked point's width (0 for the path's own), as its diamond sets it.
	void SetWidth( std::size_t nPoint, double flWidth );

private:
	// What Ctrl+Z goes back to: the points, and when laying out terrain, the rest of them.
	struct Snapshot_t
	{
		std::vector<vt::map::SplinePoint_t> m_Points;
		std::vector<vt::map::TerrainControlPoint_t> m_Nodes;
	};
	// A path of points as a spline, and which of the tool's points each of its points is (the
	// tool's own path, or each path of the terrain's points).
	struct Path_t
	{
		vt::map::Spline_t m_Spline;
		std::vector<std::size_t> m_Points;
		bool m_bBranch = false; // its first point is another path's
		bool m_bJoin = false;   // a join of two points beside their parents (TerrainChain_t)
		std::shared_ptr<const vt::map::CSplineCurve> m_pCurve; // sampled once per change
	};
	[[nodiscard]] Snapshot_t Snap() const;
	void Restore( Snapshot_t snapshot );
	// Built again only when the points (or the width) changed since: every repaint of every
	// view, and every move of the pointer, asks for them.
	[[nodiscard]] const std::vector<Path_t> &Paths() const;
	// Every point's joins in one list, to tell whether the paths changed.
	[[nodiscard]] std::vector<int> JoinsKey() const;
	// The tool's points from the Terrain Generator's.
	void SetTerrainPoints( const std::vector<vt::map::TerrainControlPoint_t> &points );
	// The panel's points into the tool, and the tool's back into the panel when they differ.
	void PullTerrain();
	void PushTerrain();
	void LeaveTerrain();
	void ShowMode();
	// Points taken out of the terrain's (their children join their parents), and one put
	// on the curve before a point (between it and the one it joins).
	void RemoveTerrainPoints( std::vector<std::size_t> points );
	void InsertTerrainPoint( std::size_t nBefore, std::size_t nFrom, const vt::map::Point_t &point );
	// The Node fields: built for the landform's roles and settings, filled from the picked
	// point, and what is typed there given to every picked point.
	void BuildNodeFields();
	void WriteNode();
	void EditNodes( const std::function<void( vt::map::SplinePoint_t &, vt::map::TerrainControlPoint_t & )> &pfnEdit );
	// The picked point's diamonds: width across the path, a cave's height above it (side views).
	[[nodiscard]] vt::map::Point_t WidthEnd( std::size_t nPoint ) const;
	[[nodiscard]] std::optional<vt::map::Point_t> HeightEnd( CMapView &view, std::size_t nPoint ) const;
	// 0 the width's diamond, 1 the height's.
	[[nodiscard]] std::optional<int> SizeEndAt( CMapView &view, QPointF at ) const;
	[[nodiscard]] double WidthOf( std::size_t nPoint ) const;
	void ReadPanel();
	void WritePanel();
	void Rebuild();
	void SceneEdited();
	void Refresh();
	void UpdateStatus();
	// Before a new path's points change: kept for Ctrl+Z.
	void Remember();
	void ClearPicked();
	void BrowseMaterial();
	[[nodiscard]] std::optional<QPointF> Project( CMapView &view, const vt::map::Point_t &point ) const;
	// Where a click puts a point: on a surface in 3D (on a displacement, snapped across the
	// ground and traced down onto it), on the grid in 2D (the hidden axis from the nearest
	// point, or 0).
	[[nodiscard]] std::optional<vt::map::Point_t> PointerPoint( CMapView &view, QPointF at, bool bSnap, std::optional<std::size_t> nKeepFrom ) const;
	// The pointer on the level of a height (a handle's end is dragged across the ground).
	[[nodiscard]] std::optional<vt::map::Point_t> GroundPoint( CMapView &view, QPointF at, double flHeight ) const;
	// The point whose handle is under the pointer, if any.
	[[nodiscard]] std::optional<std::size_t> PointAt( CMapView &view, QPointF at ) const;
	// The picked point's handle end under the pointer: the point and which end (1 ahead, -1
	// behind).
	[[nodiscard]] std::optional<std::pair<std::size_t, int>> HandleEndAt( CMapView &view, QPointF at ) const;
	// The point the pointer is over on a curve's middle, and after which point it would go (when
	// laying out terrain: before which point, between it and the one it joins).
	// pFrom gets the point the place comes after on its path.
	[[nodiscard]] std::optional<std::pair<std::size_t, vt::map::Point_t>> CurveAt( CMapView &view, QPointF at, std::size_t *pFrom = nullptr ) const;
	// A typed move, turn or scale of the picked points (Brush Edit's keys).
	void BeginModal( CMapView &view, MapGizmoMode_t nMode );
	void PreviewModal( CMapView &view, Qt::KeyboardModifiers modifiers );
	void EndModal( bool bApply );
	bool HandleModalEvent( CMapView &view, QEvent *pEvent );

	CMapEditor &m_Editor;
	vt::map::Spline_t m_Spline;
	std::optional<std::size_t> m_nSelected; // the last picked: its handle shows
	std::set<std::size_t> m_Picked;
	std::optional<std::size_t> m_nDragging;
	std::optional<std::pair<std::size_t, int>> m_DraggingHandle;
	bool m_bMoved = false; // the drag moved its point
	bool m_bActive = false;
	bool m_bPanelUpdating = false;
	// A new path's points before each change, and those undone.
	std::vector<Snapshot_t> m_Undo;
	std::vector<Snapshot_t> m_Redo;
	// Laying out terrain: the rest of each point beside m_Spline's (joins, height, role, its
	// own settings; their place, width and handle are m_Spline's), and what the tool had
	// before, given back on leaving.
	bool m_bTerrain = false;
	bool m_bPushing = false;
	std::vector<vt::map::TerrainControlPoint_t> m_Nodes;
	// The picked point was placed by a click: a click on another point ends the path there.
	bool m_bPlacing = false;
	vt::map::Spline_t m_Kept;
	std::vector<Snapshot_t> m_KeptUndo, m_KeptRedo;
	mutable std::vector<Path_t> m_Paths;
	mutable std::optional<std::tuple<std::vector<vt::map::SplinePoint_t>, std::vector<int>, double, bool>> m_PathsFor;
	// The Node fields, while laying out terrain.
	QWidget *m_pNode = nullptr;
	QLabel *m_pNodeTitle = nullptr;
	QComboBox *m_pNodeRole = nullptr;
	QDoubleSpinBox *m_pNodeAt[ 3 ] = {};
	QLabel *m_pNodeZLabel = nullptr;
	QDoubleSpinBox *m_pNodeWidth = nullptr;
	QDoubleSpinBox *m_pNodeHeight = nullptr;
	QLabel *m_pNodeHeightLabel = nullptr;
	QLabel *m_pNodeJoins = nullptr;
	QWidget *m_pNodeOptions = nullptr;
	std::vector<std::pair<std::string, QDoubleSpinBox *>> m_NodeOptionFields;
	std::optional<vt::map::TerrainKind_t> m_nNodeKind; // the kind the fields were built for
	// A diamond being dragged: the point, and which (0 width, 1 height).
	std::optional<std::pair<std::size_t, int>> m_DraggingSize;
	// A typed transform under way: the points as it started, and the view it was started in.
	std::optional<CMapModalTransform> m_Modal;
	std::vector<vt::map::SplinePoint_t> m_ModalFrom;
	CMapView *m_pModalView = nullptr;
	vt::map::Transform_t m_ModalTransform;

	QDoubleSpinBox *m_pWidth = nullptr;
	QDoubleSpinBox *m_pPieceLength = nullptr;
	QSpinBox *m_pPower = nullptr;
	QDoubleSpinBox *m_pThickness = nullptr;
	QDoubleSpinBox *m_pScale = nullptr;
	QCheckBox *m_pClosed = nullptr;
	QCheckBox *m_pGroup = nullptr;
	QLineEdit *m_pMaterial = nullptr;
	QWidget *m_pSweep = nullptr; // the pieces' settings, not for terrain
	QPushButton *m_pNewPath = nullptr;
	QPushButton *m_pBackToBlock = nullptr; // laying out terrain
	QPushButton *m_pBuild = nullptr;
	QPushButton *m_pDelete = nullptr;
	QPushButton *m_pAutoHandle = nullptr;
	QLabel *m_pStatus = nullptr;
};
