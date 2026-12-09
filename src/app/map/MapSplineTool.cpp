//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapSplineTool.h.
//
//===========================================================================//
#include "MapSplineTool.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Preferences.h"
#include "map/MapBrushEdit.h"
#include "map/MapConstants.h"
#include "map/MapDocument.h"
#include "map/MapEditor.h"
#include "map/MapKeys.h"
#include "map/MapTerrain.h"
#include "map/MapView2D.h"
#include "map/MapView3D.h"
#include "map/MaterialBrowser.h"
#include "map/Trace.h"

using namespace vt::map;

namespace
{

// How near the pointer must be to a point's handle, or the curve, to take it (pixels).
constexpr double HANDLE_REACH = 7.0;
constexpr double CURVE_REACH = 6.0;
// The most changes of a new path Ctrl+Z goes back through.
constexpr std::size_t UNDO_DEPTH = 256;
// The pieces' outlines and the middle line, as the block tool draws a new block's.
const QColor OUTLINE{ 255, 255, 255 };
const QColor MIDDLE{ 255, 230, 60 };
// The picked point's size diamonds (and a terrain point's number), as the terrain's points.
const QColor SIZE_DIAMOND{ 255, 170, 60 };

//-----------------------------------------------------------------------------
// Purpose: The distance from a point to a segment on the screen.
//-----------------------------------------------------------------------------
double DistanceToSegment( QPointF p, QPointF a, QPointF b )
{
	const QPointF ab = b - a;
	const double flLength = QPointF::dotProduct( ab, ab );
	const double t = flLength > 0.0 ? std::clamp( QPointF::dotProduct( p - a, ab ) / flLength, 0.0, 1.0 ) : 0.0;
	const QPointF nearest = a + ab * t;
	return std::hypot( p.x() - nearest.x(), p.y() - nearest.y() );
}

//-----------------------------------------------------------------------------
// Purpose: A vector laid flat on the ground (a handle runs across it).
//-----------------------------------------------------------------------------
Point_t Flat( Point_t v )
{
	v[ 2 ] = 0.0;
	return v;
}

//-----------------------------------------------------------------------------
// Purpose: How many segments a spline's curve has, as map/Spline counts them.
//-----------------------------------------------------------------------------
std::size_t SegmentsOf( const Spline_t &spline )
{
	const std::size_t nPoints = spline.m_Points.size();
	if ( nPoints < 2 )
	{
		return 0;
	}
	return spline.m_bClosed && nPoints >= 3 ? nPoints : nPoints - 1;
}

//-----------------------------------------------------------------------------
// Purpose: The curve's own handle at a spline's point: a third of its tangent there.
//-----------------------------------------------------------------------------
Point_t CurveHandle( const Spline_t &spline, std::size_t nPoint )
{
	const std::size_t nSegments = SegmentsOf( spline );
	if ( nSegments == 0 )
	{
		return {};
	}
	constexpr double flStep = 1e-3;
	Point_t tangent;
	if ( nPoint < nSegments )
	{
		tangent = Subtract( EvaluateSpline( spline, nPoint, flStep ), EvaluateSpline( spline, nPoint, 0.0 ) );
	}
	else
	{
		tangent = Subtract( EvaluateSpline( spline, nPoint - 1, 1.0 ), EvaluateSpline( spline, nPoint - 1, 1.0 - flStep ) );
	}
	return Flat( Scale( tangent, 1.0 / ( 3.0 * flStep ) ) );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The panel: how the pieces are made, and what to do with the path.
//-----------------------------------------------------------------------------
CMapSplineTool::CMapSplineTool( CMapEditor &editor )
	: m_Editor( editor )
{
	setObjectName( QStringLiteral( "mapSpline" ) );
	auto *pLayout = new QVBoxLayout( this );

	m_pSweep = new QWidget;
	auto *pForm = new QFormLayout( m_pSweep );
	pForm->setContentsMargins( 0, 0, 0, 0 );
	const auto spin = [ this ]( double flMin, double flMax, double flValue, double flStep, const QString &szSuffix, const char *pszName ) {
		auto *pSpin = new QDoubleSpinBox;
		pSpin->setObjectName( QLatin1String( pszName ) );
		pSpin->setRange( flMin, flMax );
		pSpin->setDecimals( flStep < 1.0 ? 3 : 1 );
		pSpin->setSingleStep( flStep );
		pSpin->setValue( flValue );
		pSpin->setSuffix( szSuffix );
		connect( pSpin, &QDoubleSpinBox::valueChanged, this, [ this ] { ReadPanel(); } );
		return pSpin;
	};
	const Spline_t defaults;
	m_pWidth = spin( 8, 4096, defaults.m_flWidth, 16, tr( " units" ), "splineWidth" );
	m_pWidth->setToolTip( tr( "How wide the strip is; a point's own width (Object Properties of the spline, later) overrides it" ) );
	pForm->addRow( tr( "Width" ), m_pWidth );
	m_pPieceLength = spin( 16, 4096, defaults.m_flPieceLength, 16, tr( " units" ), "splinePieceLength" );
	m_pPieceLength->setToolTip( tr( "About how long each displacement piece is along the curve: shorter follows tight bends better, longer makes fewer brushes" ) );
	pForm->addRow( tr( "Piece length" ), m_pPieceLength );
	m_pPower = new QSpinBox;
	m_pPower->setObjectName( QStringLiteral( "splinePower" ) );
	m_pPower->setRange( 2, 4 );
	m_pPower->setValue( defaults.m_nPower );
	m_pPower->setToolTip( tr( "The pieces' displacement power: 2 is a 5×5 grid, 3 is 9×9, 4 is 17×17" ) );
	connect( m_pPower, &QSpinBox::valueChanged, this, [ this ] { ReadPanel(); } );
	pForm->addRow( tr( "Power" ), m_pPower );
	m_pThickness = spin( 1, 1024, defaults.m_flThickness, 8, tr( " units" ), "splineThickness" );
	m_pThickness->setToolTip( tr( "How deep the brushes under the surface are (nodraw; only the displacement shows)" ) );
	pForm->addRow( tr( "Thickness" ), m_pThickness );
	auto *pMaterialRow = new QHBoxLayout;
	m_pMaterial = new QLineEdit( QString::fromStdString( defaults.m_szMaterial ) );
	m_pMaterial->setObjectName( QStringLiteral( "splineMaterial" ) );
	connect( m_pMaterial, &QLineEdit::editingFinished, this, [ this ] { ReadPanel(); } );
	auto *pBrowse = new QPushButton( tr( "Browse…" ) );
	pBrowse->setObjectName( QStringLiteral( "splineBrowseMaterial" ) );
	pBrowse->setToolTip( tr( "Pick the material in the texture browser" ) );
	connect( pBrowse, &QPushButton::clicked, this, &CMapSplineTool::BrowseMaterial );
	auto *pCurrent = new QPushButton( tr( "Current" ) );
	pCurrent->setToolTip( tr( "The texture tool bar's current material" ) );
	connect( pCurrent, &QPushButton::clicked, this, [ this ] {
		const QString szMaterial = m_Editor.GetCurrentMaterial().trimmed();
		if ( !szMaterial.isEmpty() )
		{
			m_pMaterial->setText( szMaterial.toLower() );
			ReadPanel();
		}
	} );
	pMaterialRow->addWidget( m_pMaterial, 1 );
	pMaterialRow->addWidget( pBrowse );
	pMaterialRow->addWidget( pCurrent );
	pForm->addRow( tr( "Material" ), pMaterialRow );
	m_pScale = spin( 0.01, 16, defaults.m_flTextureScale, 0.05, {}, "splineScale" );
	m_pScale->setToolTip( tr( "The texture's scale along and across the strip" ) );
	pForm->addRow( tr( "Texture scale" ), m_pScale );
	m_pClosed = new QCheckBox( tr( "Loop (the last point joins the first)" ) );
	m_pClosed->setObjectName( QStringLiteral( "splineClosed" ) );
	connect( m_pClosed, &QCheckBox::toggled, this, [ this ] { ReadPanel(); } );
	pForm->addRow( QString{}, m_pClosed );
	m_pGroup = new QCheckBox( tr( "Group the pieces" ) );
	m_pGroup->setObjectName( QStringLiteral( "splineGroup" ) );
	m_pGroup->setToolTip( tr( "Keep the pieces in one group, so a click selects the whole strip" ) );
	m_pGroup->setChecked( defaults.m_bGroup );
	connect( m_pGroup, &QCheckBox::toggled, this, [ this ] { ReadPanel(); } );
	pForm->addRow( QString{}, m_pGroup );
	m_pAutoHandle = new QPushButton( tr( "Automatic Handle" ) );
	m_pAutoHandle->setObjectName( QStringLiteral( "splineAutoHandle" ) );
	m_pAutoHandle->setToolTip( tr( "The picked point's curve back to the spline's own (or double-click a handle's end)" ) );
	connect( m_pAutoHandle, &QPushButton::clicked, this, [ this ] {
		if ( m_nSelected )
		{
			SetHandle( *m_nSelected, std::nullopt );
		}
	} );
	pForm->addRow( tr( "Handle" ), m_pAutoHandle );
	pLayout->addWidget( m_pSweep );

	// The picked terrain points' own fields: what each makes where it stands, its place and
	// sizes, and the landform's settings it has of its own (Verd 2026-12-09).
	m_pNode = new QWidget;
	m_pNode->setObjectName( QStringLiteral( "splineNode" ) );
	auto *pNodeLayout = new QVBoxLayout( m_pNode );
	pNodeLayout->setContentsMargins( 0, 0, 0, 0 );
	m_pNodeTitle = new QLabel;
	m_pNodeTitle->setObjectName( QStringLiteral( "splineNodeTitle" ) );
	m_pNodeTitle->setWordWrap( true );
	QFont bold = m_pNodeTitle->font();
	bold.setBold( true );
	m_pNodeTitle->setFont( bold );
	pNodeLayout->addWidget( m_pNodeTitle );
	auto *pNodeForm = new QFormLayout;
	pNodeLayout->addLayout( pNodeForm );
	m_pNodeRole = new QComboBox;
	m_pNodeRole->setObjectName( QStringLiteral( "splineNodeRole" ) );
	m_pNodeRole->setToolTip( tr( "What the point makes where it stands; the landform's roles only" ) );
	connect( m_pNodeRole, &QComboBox::currentIndexChanged, this, [ this ] {
		const auto nRole = static_cast<TerrainRole_t>( m_pNodeRole->currentData().toInt() );
		EditNodes( [ nRole ]( SplinePoint_t &, TerrainControlPoint_t &node ) { node.m_nRole = nRole; } );
	} );
	pNodeForm->addRow( tr( "Role" ), m_pNodeRole );
	const auto nodeSpin = [ this ]( const char *pszName, double flMin, double flStep ) {
		auto *pSpin = new QDoubleSpinBox;
		pSpin->setObjectName( QLatin1String( pszName ) );
		pSpin->setRange( flMin, 65536.0 );
		pSpin->setDecimals( 0 );
		pSpin->setSingleStep( flStep );
		pSpin->setMinimumWidth( 60 );
		pSpin->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
		return pSpin;
	};
	auto *pAtRow = new QHBoxLayout;
	const char *pszAxes[] = { "splineNodeX", "splineNodeY", "splineNodeZ" };
	for ( std::size_t a = 0; a < 3; a++ )
	{
		m_pNodeAt[ a ] = nodeSpin( pszAxes[ a ], -65536.0, 16.0 );
		connect( m_pNodeAt[ a ], &QDoubleSpinBox::valueChanged, this, [ this, a ]( double fl ) {
			EditNodes( [ a, fl ]( SplinePoint_t &point, TerrainControlPoint_t & ) { point.m_Position[ a ] = fl; } );
		} );
		if ( a < 2 )
		{
			m_pNodeAt[ a ]->setPrefix( a == 0 ? QStringLiteral( "x " ) : QStringLiteral( "y " ) );
			pAtRow->addWidget( m_pNodeAt[ a ], 1 );
		}
	}
	m_pNodeAt[ 0 ]->setToolTip( tr( "Where the point stands; typed with several picked, it lines them all up" ) );
	m_pNodeAt[ 1 ]->setToolTip( m_pNodeAt[ 0 ]->toolTip() );
	pNodeForm->addRow( tr( "Place" ), pAtRow );
	// Its height, width and a cave's headroom in one row (Verd 2026-12-09: the panel was too
	// long with a row each).
	auto *pSizeRow = new QHBoxLayout;
	m_pNodeZLabel = new QLabel( tr( "Level" ) );
	pSizeRow->addWidget( m_pNodeZLabel );
	pSizeRow->addWidget( m_pNodeAt[ 2 ], 1 );
	m_pNodeWidth = nodeSpin( "splineNodeWidth", 0.0, 16.0 );
	m_pNodeWidth->setSpecialValueText( tr( "Auto" ) );
	connect( m_pNodeWidth, &QDoubleSpinBox::valueChanged, this, [ this ]( double fl ) {
		EditNodes( [ fl ]( SplinePoint_t &point, TerrainControlPoint_t & ) { point.m_flWidth = fl; } );
	} );
	pSizeRow->addWidget( new QLabel( tr( "Width" ) ) );
	pSizeRow->addWidget( m_pNodeWidth, 1 );
	m_pNodeHeight = nodeSpin( "splineNodeHeight", 0.0, 8.0 );
	m_pNodeHeight->setSpecialValueText( tr( "Auto" ) );
	m_pNodeHeight->setToolTip( tr( "The hollow's height there; Auto for the tunnels' own" ) );
	connect( m_pNodeHeight, &QDoubleSpinBox::valueChanged, this, [ this ]( double fl ) {
		EditNodes( [ fl ]( SplinePoint_t &, TerrainControlPoint_t &node ) { node.m_flHeight = fl; } );
	} );
	m_pNodeHeightLabel = new QLabel( tr( "Height" ) );
	pSizeRow->addWidget( m_pNodeHeightLabel );
	pSizeRow->addWidget( m_pNodeHeight, 1 );
	pNodeForm->addRow( pSizeRow );
	// The numbers alone: with the hint after them, the label ran past the panel's edge.
	m_pNodeJoins = new QLabel;
	m_pNodeJoins->setObjectName( QStringLiteral( "splineNodeJoins" ) );
	m_pNodeJoins->setToolTip( tr( "The points this one joins, numbered as the Terrain Generator's list numbers them. Ctrl+click another point to join the picked ones to it, again to part them" ) );
	pNodeForm->addRow( tr( "Joins" ), m_pNodeJoins );
	// The landform's settings, two to a row, each half of it.
	m_pNodeOptions = new QWidget;
	m_pNodeOptions->setObjectName( QStringLiteral( "splineNodeOptions" ) );
	auto *pOptionsGrid = new QGridLayout( m_pNodeOptions );
	pOptionsGrid->setContentsMargins( 0, 0, 0, 0 );
	pOptionsGrid->setColumnStretch( 1, 1 );
	pOptionsGrid->setColumnStretch( 3, 1 );
	pNodeLayout->addWidget( m_pNodeOptions );
	m_pNode->hide();
	pLayout->addWidget( m_pNode );

	auto *pButtons = new QHBoxLayout;
	m_pBuild = new QPushButton( tr( "Make Pieces" ) );
	m_pBuild->setObjectName( QStringLiteral( "splineBuild" ) );
	m_pBuild->setToolTip( tr( "Make the strip of displacements (Enter)" ) );
	connect( m_pBuild, &QPushButton::clicked, this, [ this ] { Build(); } );
	m_pNewPath = new QPushButton( tr( "New Path" ) );
	m_pNewPath->setObjectName( QStringLiteral( "splineNewPath" ) );
	m_pNewPath->setToolTip( tr( "Start another path, leaving this one as it is (Escape)" ) );
	connect( m_pNewPath, &QPushButton::clicked, this, [ this ] {
		// Laying out terrain, nothing picked: the next click starts a path joined to none.
		if ( m_bTerrain )
		{
			ClearPicked();
			UpdateStatus();
			Refresh();
			return;
		}
		m_Spline = Spline_t{};
		m_Undo.clear();
		m_Redo.clear();
		ClearPicked();
		ReadPanel();
		Refresh();
	} );
	m_pDelete = new QPushButton( tr( "Delete Spline" ) );
	m_pDelete->setObjectName( QStringLiteral( "splineDelete" ) );
	connect( m_pDelete, &QPushButton::clicked, this, &CMapSplineTool::DeleteSpline );
	m_pBackToBlock = new QPushButton( tr( "Block Tool" ) );
	m_pBackToBlock->setObjectName( QStringLiteral( "splineBackToBlock" ) );
	m_pBackToBlock->setToolTip( tr( "Back to the block tool and the Terrain Generator's box (Escape with nothing picked)" ) );
	connect( m_pBackToBlock, &QPushButton::clicked, this, [ this ] { m_Editor.SetTool( MapTool_t::MAP_TOOL_BLOCK ); } );
	m_pBackToBlock->hide();
	pButtons->addWidget( m_pBuild );
	pButtons->addWidget( m_pNewPath );
	pButtons->addWidget( m_pDelete );
	pButtons->addWidget( m_pBackToBlock );
	pLayout->addLayout( pButtons );
	m_pStatus = new QLabel;
	m_pStatus->setObjectName( QStringLiteral( "splineStatus" ) );
	m_pStatus->setWordWrap( true );
	pLayout->addWidget( m_pStatus );
	pLayout->addStretch();

	connect( &m_Editor.GetDocument(), &CMapDocument::SceneEdited, this, &CMapSplineTool::SceneEdited );
	ReadPanel();
}

//-----------------------------------------------------------------------------
// Purpose: On choosing the tool, a selected piece's spline is taken up for editing.
//-----------------------------------------------------------------------------
void CMapSplineTool::SetActive( bool bActive )
{
	if ( bActive == m_bActive )
	{
		return;
	}
	m_bActive = bActive;
	m_nDragging.reset();
	m_DraggingHandle.reset();
	m_DraggingSize.reset();
	if ( m_Modal )
	{
		EndModal( false );
	}
	if ( !bActive && m_bTerrain )
	{
		LeaveTerrain();
	}
	if ( bActive && !m_bTerrain )
	{
		// A selected spline's piece takes up its spline; a terrain's piece (one the map keeps
		// with its points) takes up the terrain.
		const std::vector<std::uint32_t> selection( m_Editor.GetDocument().GetSelection().begin(), m_Editor.GetDocument().GetSelection().end() );
		const bool bSpline = std::ranges::any_of( selection, [ this ]( std::uint32_t nObject ) { return EditSplineOf( nObject ); } );
		if ( !bSpline )
		{
			std::ranges::any_of( selection, [ this ]( std::uint32_t nObject ) { return m_Editor.EditTerrainOf( nObject ); } );
		}
	}
	if ( bActive && m_bTerrain )
	{
		emit m_Editor.StatusMessage( tr( "Spline: laying out the terrain's points. Click to place one joined to the picked point, Ctrl+click another to join it; Enter makes the terrain." ) );
	}
	else if ( bActive )
	{
		emit m_Editor.StatusMessage( tr( "Spline: click to place points, Enter makes the pieces, Escape starts over." ) );
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapSplineTool::EditSplineOf( std::uint32_t nObject )
{
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( !pScene || !pScene->IsSolidObject( nObject ) )
	{
		return false;
	}
	for ( const std::uint32_t nSolid : ObjectsOf( *pScene, { nObject } ).m_Solids )
	{
		if ( const Spline_t *pSpline = SplineOfSolid( pScene->m_Map, pScene->m_Map.m_Solids[ nSolid ].m_nId ) )
		{
			m_Spline = *pSpline;
			m_Undo.clear();
			m_Redo.clear();
			ClearPicked();
			WritePanel();
			UpdateStatus();
			Refresh();
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: The panel's values into the path; an edited spline is made again with them.
//-----------------------------------------------------------------------------
void CMapSplineTool::ReadPanel()
{
	if ( m_bPanelUpdating || m_bTerrain )
	{
		return;
	}
	const Spline_t before = m_Spline;
	m_Spline.m_flWidth = m_pWidth->value();
	m_Spline.m_flPieceLength = m_pPieceLength->value();
	m_Spline.m_nPower = m_pPower->value();
	m_Spline.m_flThickness = m_pThickness->value();
	m_Spline.m_flTextureScale = m_pScale->value();
	m_Spline.m_bClosed = m_pClosed->isChecked();
	m_Spline.m_bGroup = m_pGroup->isChecked();
	const QString szMaterial = m_pMaterial->text().trimmed().toUpper();
	if ( !szMaterial.isEmpty() )
	{
		m_Spline.m_szMaterial = szMaterial.toStdString();
	}
	if ( IsEditing() && !( m_Spline == before ) )
	{
		Rebuild();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: The path's settings onto the panel.
//-----------------------------------------------------------------------------
void CMapSplineTool::WritePanel()
{
	m_bPanelUpdating = true;
	m_pWidth->setValue( m_Spline.m_flWidth );
	m_pPieceLength->setValue( m_Spline.m_flPieceLength );
	m_pPower->setValue( m_Spline.m_nPower );
	m_pThickness->setValue( m_Spline.m_flThickness );
	m_pScale->setValue( m_Spline.m_flTextureScale );
	m_pClosed->setChecked( m_Spline.m_bClosed );
	m_pGroup->setChecked( m_Spline.m_bGroup );
	m_pMaterial->setText( QString::fromStdString( m_Spline.m_szMaterial ) );
	m_bPanelUpdating = false;
}

//-----------------------------------------------------------------------------
// Purpose: The texture browser, as the texture tool bar's Browse opens it.
//-----------------------------------------------------------------------------
void CMapSplineTool::BrowseMaterial()
{
	const std::optional<vt::vfs::CGameInfo> &game = m_Editor.GetDocument().GetGame();
	if ( !game )
	{
		emit m_Editor.StatusMessage( tr( "Open a game to browse its textures" ) );
		return;
	}
	QStringList used;
	if ( const CScene *pScene = m_Editor.GetDocument().GetScene() )
	{
		for ( const std::string &szMaterial : pScene->m_Materials )
		{
			used << QString::fromStdString( szMaterial );
		}
	}
	if ( const std::optional<QString> szPicked = CMaterialBrowser::Pick( this, *game, used, m_pMaterial->text().trimmed() ) )
	{
		m_pMaterial->setText( szPicked->toLower() );
		ReadPanel();
	}
}

//-----------------------------------------------------------------------------
// Purpose: What the path is and what Enter will do.
//-----------------------------------------------------------------------------
void CMapSplineTool::UpdateStatus()
{
	m_pDelete->setEnabled( IsEditing() );
	m_pAutoHandle->setEnabled( m_nSelected && *m_nSelected < m_Spline.m_Points.size() && m_Spline.m_Points[ *m_nSelected ].m_Handle );
	const bool bTerrainMade = m_bTerrain && m_Editor.GetTerrain().GetEditingTerrain() != 0;
	m_pBuild->setText( m_bTerrain ? ( bTerrainMade ? tr( "Make Terrain Again" ) : tr( "Make Terrain" ) ) : IsEditing() ? tr( "Make Again" )
																													   : tr( "Make Pieces" ) );
	m_pBuild->setToolTip( m_bTerrain ? tr( "Make the terrain from these points, kept in the map with them; made before, it is made again in place (Enter)" ) : tr( "Make the strip of displacements (Enter)" ) );
	WriteNode();
	if ( m_bTerrain )
	{
		const std::vector<Path_t> &paths = Paths();
		const auto nPaths = static_cast<int>( std::ranges::count_if( paths, []( const Path_t &path ) { return !path.m_bBranch; } ) );
		const auto nBranches = static_cast<int>( paths.size() ) - nPaths;
		// Kept short (Verd 2026-12-09): what is being edited, the counts, and the one key
		// the panel's fields don't show.
		const auto count = []( qsizetype n, const QString &szOne, const QString &szMany ) { return n == 1 ? szOne : szMany.arg( n ); };
		QStringList lines;
		lines << ( bTerrainMade ? tr( "Editing terrain %1" ).arg( m_Editor.GetTerrain().GetEditingTerrain() ) : tr( "New terrain" ) );
		lines << count( static_cast<qsizetype>( m_Spline.m_Points.size() ), tr( "1 point" ), tr( "%1 points" ) );
		lines << count( nPaths, tr( "1 path" ), tr( "%1 paths" ) );
		lines << tr( "%1 branches and joins" ).arg( nBranches );
		lines << tr( "Ctrl+click to join picked points to another or separate them." );
		m_pStatus->setText( lines.join( u'\n' ) );
		return;
	}
	const CSplineCurve curve( m_Spline );
	if ( m_Spline.m_Points.size() < 2 )
	{
		m_pStatus->setText( m_Spline.m_Points.empty() ? tr( "No points yet." ) : tr( "One point: place another." ) );
		return;
	}
	const auto nPieces = static_cast<int>( std::max( 1.0, std::round( curve.GetLength() / std::max( 1.0, m_Spline.m_flPieceLength ) ) ) );
	m_pStatus->setText( ( IsEditing() ? tr( "Editing spline %1: " ).arg( m_Spline.m_nId ) : QString{} ) +
		tr( "%n point(s), %1 units long, %2 pieces.", nullptr, static_cast<int>( m_Spline.m_Points.size() ) ).arg( std::lround( curve.GetLength() ) ).arg( nPieces ) );
}

//-----------------------------------------------------------------------------
// Purpose: A new path's points kept before they change, for Ctrl+Z; an edited spline undoes
//          through the map instead.
//-----------------------------------------------------------------------------
void CMapSplineTool::Remember()
{
	if ( IsEditing() )
	{
		return;
	}
	m_Undo.push_back( Snap() );
	if ( m_Undo.size() > UNDO_DEPTH )
	{
		m_Undo.erase( m_Undo.begin() );
	}
	m_Redo.clear();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapSplineTool::Undo()
{
	if ( IsEditing() || m_Undo.empty() || m_Modal )
	{
		return false;
	}
	m_Redo.push_back( Snap() );
	Restore( std::move( m_Undo.back() ) );
	m_Undo.pop_back();
	ClearPicked();
	UpdateStatus();
	Refresh();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapSplineTool::Redo()
{
	if ( IsEditing() || m_Redo.empty() || m_Modal )
	{
		return false;
	}
	m_Undo.push_back( Snap() );
	Restore( std::move( m_Redo.back() ) );
	m_Redo.pop_back();
	ClearPicked();
	UpdateStatus();
	Refresh();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::ClearPicked()
{
	m_Picked.clear();
	m_nSelected.reset();
	m_bPlacing = false;
}

//-----------------------------------------------------------------------------
// Purpose: A point picked alone, or added to (or, picked already, taken from) the others.
//-----------------------------------------------------------------------------
void CMapSplineTool::Pick( std::size_t nPoint, bool bAdd )
{
	if ( nPoint >= m_Spline.m_Points.size() )
	{
		return;
	}
	m_bPlacing = false;
	if ( !bAdd )
	{
		m_Picked = { nPoint };
		m_nSelected = nPoint;
	}
	else if ( m_Picked.erase( nPoint ) > 0 )
	{
		if ( m_nSelected == nPoint )
		{
			m_nSelected = m_Picked.empty() ? std::nullopt : std::optional<std::size_t>{ *m_Picked.rbegin() };
		}
	}
	else
	{
		m_Picked.insert( nPoint );
		m_nSelected = nPoint;
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::AddPoint( const Point_t &point )
{
	Remember();
	if ( m_bTerrain )
	{
		// Joined to the picked point: on from a path's end, or a branch off its middle.
		TerrainControlPoint_t node;
		node.m_nParent = m_nSelected && *m_nSelected < m_Spline.m_Points.size() ? static_cast<int>( *m_nSelected ) : -1;
		m_Nodes.push_back( node );
	}
	m_Spline.m_Points.push_back( { point, 0.0, std::nullopt } );
	m_Picked = { m_Spline.m_Points.size() - 1 };
	m_nSelected = m_Spline.m_Points.size() - 1;
	m_bPlacing = m_bTerrain;
	if ( IsEditing() )
	{
		Rebuild();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::InsertPoint( std::size_t nAfter, const Point_t &point )
{
	Remember();
	nAfter = std::min( nAfter, m_Spline.m_Points.size() - 1 );
	m_Spline.m_Points.insert( m_Spline.m_Points.begin() + static_cast<std::ptrdiff_t>( nAfter + 1 ), { point, 0.0, std::nullopt } );
	m_Picked = { nAfter + 1 };
	m_nSelected = nAfter + 1;
	if ( IsEditing() )
	{
		Rebuild();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: Moves a point; an edited spline is made again when the drag ends.
//-----------------------------------------------------------------------------
void CMapSplineTool::MovePoint( std::size_t nPoint, const Point_t &point )
{
	if ( nPoint < m_Spline.m_Points.size() )
	{
		m_Spline.m_Points[ nPoint ].m_Position = point;
		UpdateStatus();
		Refresh();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::RemovePoint( std::size_t nPoint )
{
	if ( nPoint >= m_Spline.m_Points.size() )
	{
		return;
	}
	if ( IsEditing() && m_Spline.m_Points.size() <= 2 )
	{
		emit m_Editor.StatusMessage( tr( "A spline keeps two points at least; Delete Spline takes it out." ) );
		return;
	}
	if ( m_bTerrain )
	{
		RemoveTerrainPoints( { nPoint } );
		return;
	}
	Remember();
	m_Spline.m_Points.erase( m_Spline.m_Points.begin() + static_cast<std::ptrdiff_t>( nPoint ) );
	ClearPicked();
	if ( IsEditing() )
	{
		Rebuild();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: The picked points moved, turned or scaled together, their handles turned with them.
//-----------------------------------------------------------------------------
void CMapSplineTool::TransformPicked( const Transform_t &transform )
{
	if ( m_Picked.empty() || transform.IsIdentity() )
	{
		return;
	}
	Remember();
	for ( const std::size_t i : m_Picked )
	{
		if ( i >= m_Spline.m_Points.size() )
		{
			continue;
		}
		SplinePoint_t &point = m_Spline.m_Points[ i ];
		point.m_Position = transform.Apply( point.m_Position );
		if ( point.m_Handle )
		{
			point.m_Handle = Flat( transform.Rotate( *point.m_Handle ) );
		}
	}
	if ( IsEditing() )
	{
		Rebuild();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::SetHandle( std::size_t nPoint, std::optional<Point_t> handle )
{
	if ( nPoint >= m_Spline.m_Points.size() )
	{
		return;
	}
	if ( handle )
	{
		handle = Flat( *handle );
	}
	if ( m_Spline.m_Points[ nPoint ].m_Handle == handle )
	{
		return;
	}
	Remember();
	m_Spline.m_Points[ nPoint ].m_Handle = handle;
	if ( IsEditing() )
	{
		Rebuild();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: A point's handle: its own, or a third of the curve's tangent as it leaves the point
//          (the end of a Bezier's control arm), flat on the ground; taken on the path the
//          point is in (a branch's first point is its own path's).
//-----------------------------------------------------------------------------
Point_t CMapSplineTool::HandleOf( std::size_t nPoint ) const
{
	if ( nPoint >= m_Spline.m_Points.size() )
	{
		return {};
	}
	if ( const auto &handle = m_Spline.m_Points[ nPoint ].m_Handle )
	{
		return *handle;
	}
	for ( const Path_t &path : Paths() )
	{
		for ( std::size_t k = path.m_bBranch ? 1 : 0; k < path.m_Points.size(); k++ )
		{
			if ( path.m_Points[ k ] == nPoint )
			{
				return CurveHandle( path.m_Spline, k );
			}
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapSplineTool::Snapshot_t CMapSplineTool::Snap() const
{
	return { m_Spline.m_Points, m_Nodes };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::Restore( Snapshot_t snapshot )
{
	m_Spline.m_Points = std::move( snapshot.m_Points );
	if ( m_bTerrain )
	{
		m_Nodes = std::move( snapshot.m_Nodes );
		m_Nodes.resize( m_Spline.m_Points.size() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Thinned to a point every 3 pixels (the curve's last kept), then drawn.
//-----------------------------------------------------------------------------
void CMapSplineTool::DrawCurve( QPainter &painter, const QPolygonF &points, bool bDashed )
{
	if ( points.size() < 2 )
	{
		return;
	}
	constexpr double flApartSq = 3.0 * 3.0;
	QPolygonF thin;
	thin.reserve( points.size() );
	thin << points.front();
	for ( qsizetype i = 1; i + 1 < points.size(); i++ )
	{
		const QPointF d = points[ i ] - thin.back();
		if ( d.x() * d.x() + d.y() * d.y() >= flApartSq )
		{
			thin << points[ i ];
		}
	}
	thin << points.back();
	painter.save();
	if ( bDashed )
	{
		painter.setRenderHint( QPainter::Antialiasing, false );
		painter.drawPolyline( thin );
	}
	else
	{
		painter.setRenderHint( QPainter::Antialiasing, true );
		QList<QLineF> lines;
		lines.reserve( thin.size() - 1 );
		for ( qsizetype i = 1; i < thin.size(); i++ )
		{
			lines << QLineF( thin[ i - 1 ], thin[ i ] );
		}
		painter.drawLines( lines );
	}
	painter.restore();
}

//-----------------------------------------------------------------------------
// Purpose: The tool's own path, or each path of the terrain's points as the terrain reads
//          them (TerrainControlChains), so what is drawn is what the ground will follow.
//-----------------------------------------------------------------------------
const std::vector<CMapSplineTool::Path_t> &CMapSplineTool::Paths() const
{
	std::vector<int> joins = JoinsKey();
	if ( m_PathsFor && std::get<0>( *m_PathsFor ) == m_Spline.m_Points && std::get<1>( *m_PathsFor ) == joins && std::get<2>( *m_PathsFor ) == m_Spline.m_flWidth && std::get<3>( *m_PathsFor ) == m_bTerrain )
	{
		return m_Paths;
	}
	m_PathsFor.emplace( m_Spline.m_Points, std::move( joins ), m_Spline.m_flWidth, m_bTerrain );
	m_Paths.clear();
	if ( !m_bTerrain )
	{
		Path_t &path = m_Paths.emplace_back();
		path.m_Spline = m_Spline;
		for ( std::size_t i = 0; i < m_Spline.m_Points.size(); i++ )
		{
			path.m_Points.push_back( i );
		}
	}
	else
	{
		const std::vector<TerrainControlPoint_t> points = TerrainPoints();
		for ( TerrainChain_t &chain : TerrainControlChains( points ) )
		{
			Path_t &path = m_Paths.emplace_back();
			path.m_Spline = TerrainChainSpline( points, chain, m_Spline.m_flWidth );
			path.m_bBranch = chain.m_bBranch;
			path.m_bJoin = chain.m_bJoin;
			path.m_Points = std::move( chain.m_Points );
		}
	}
	for ( Path_t &path : m_Paths )
	{
		path.m_pCurve = std::make_shared<const CSplineCurve>( path.m_Spline );
	}
	return m_Paths;
}

//-----------------------------------------------------------------------------
// Purpose: Each point's parent, then its joins counted and listed.
//-----------------------------------------------------------------------------
std::vector<int> CMapSplineTool::JoinsKey() const
{
	std::vector<int> joins;
	if ( !m_bTerrain )
	{
		return joins;
	}
	for ( const TerrainControlPoint_t &node : m_Nodes )
	{
		joins.push_back( node.m_nParent );
		joins.push_back( static_cast<int>( node.m_Links.size() ) );
		joins.insert( joins.end(), node.m_Links.begin(), node.m_Links.end() );
	}
	return joins;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<TerrainControlPoint_t> CMapSplineTool::TerrainPoints() const
{
	std::vector<TerrainControlPoint_t> points( m_Spline.m_Points.size() );
	for ( std::size_t i = 0; i < points.size(); i++ )
	{
		if ( i < m_Nodes.size() )
		{
			points[ i ] = m_Nodes[ i ];
		}
		points[ i ].m_Position = m_Spline.m_Points[ i ].m_Position;
		points[ i ].m_flWidth = m_Spline.m_Points[ i ].m_flWidth;
		points[ i ].m_Handle = m_Spline.m_Points[ i ].m_Handle;
	}
	return points;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::SetTerrainPoints( const std::vector<TerrainControlPoint_t> &points )
{
	m_Spline.m_Points.clear();
	m_Nodes = points;
	for ( const TerrainControlPoint_t &point : points )
	{
		m_Spline.m_Points.push_back( { point.m_Position, point.m_flWidth, point.m_Handle } );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The panel's points and its choice into the tool; the landform's width is the
//          paths' own.
//-----------------------------------------------------------------------------
void CMapSplineTool::PullTerrain()
{
	const CMapTerrainPanel &panel = m_Editor.GetTerrain();
	SetTerrainPoints( panel.GetControlPoints() );
	m_Spline.m_flWidth = panel.GetParams().m_flWidth;
	ClearPicked();
	for ( const int nPoint : panel.GetChosenControlPoints() )
	{
		m_Picked.insert( static_cast<std::size_t>( nPoint ) );
	}
	if ( const int nCurrent = panel.GetCurrentControlPoint(); nCurrent >= 0 )
	{
		m_nSelected = static_cast<std::size_t>( nCurrent );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The tool's points and picks handed to the panel, when they differ from its own
//          (each hand-over lays the panel's list out again and asks for the ground anew).
//-----------------------------------------------------------------------------
void CMapSplineTool::PushTerrain()
{
	if ( m_bPushing )
	{
		return;
	}
	CMapTerrainPanel &panel = m_Editor.GetTerrain();
	const std::vector<TerrainControlPoint_t> points = TerrainPoints();
	m_bPushing = true;
	if ( points != panel.GetControlPoints() )
	{
		panel.SetControlPoints( points );
	}
	std::vector<int> picked;
	// The current point first: the panel's current row is the first chosen one.
	if ( m_nSelected )
	{
		picked.push_back( static_cast<int>( *m_nSelected ) );
	}
	for ( const std::size_t i : m_Picked )
	{
		if ( !m_nSelected || i != *m_nSelected )
		{
			picked.push_back( static_cast<int>( i ) );
		}
	}
	if ( picked != panel.GetChosenControlPoints() || ( m_nSelected && panel.GetCurrentControlPoint() != static_cast<int>( *m_nSelected ) ) )
	{
		panel.ChooseControlPoints( picked );
		if ( m_nSelected )
		{
			panel.SetCurrentControlPoint( static_cast<int>( *m_nSelected ) );
		}
	}
	m_bPushing = false;
}

//-----------------------------------------------------------------------------
// Purpose: Typed into the panel's list (or its landform changed): taken up again, picks kept.
//-----------------------------------------------------------------------------
void CMapSplineTool::TerrainChanged()
{
	if ( !m_bTerrain || m_bPushing || m_nDragging || m_DraggingHandle || m_DraggingSize || m_Modal )
	{
		return;
	}
	const std::set<std::size_t> picked = m_Picked;
	const std::optional<std::size_t> nSelected = m_nSelected;
	const bool bSame = TerrainPoints().size() == m_Editor.GetTerrain().GetControlPoints().size();
	PullTerrain();
	if ( bSame && m_Picked.empty() )
	{
		m_Picked = picked;
		m_nSelected = nSelected;
	}
	UpdateStatus();
	for ( CMapView *pView : m_Editor.GetViews() )
	{
		pView->update();
	}
}

//-----------------------------------------------------------------------------
// Purpose: The path the tool had kept aside; the terrain's points stay the panel's.
//-----------------------------------------------------------------------------
void CMapSplineTool::EditTerrain()
{
	if ( !m_bTerrain )
	{
		m_Kept = std::move( m_Spline );
		m_KeptUndo = std::move( m_Undo );
		m_KeptRedo = std::move( m_Redo );
		m_Spline = Spline_t{};
		m_Undo.clear();
		m_Redo.clear();
		m_bTerrain = true;
	}
	PullTerrain();
	ShowMode();
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::LeaveTerrain()
{
	PushTerrain();
	m_bTerrain = false;
	m_Spline = std::move( m_Kept );
	m_Undo = std::move( m_KeptUndo );
	m_Redo = std::move( m_KeptRedo );
	m_Kept = Spline_t{};
	m_Nodes.clear();
	ClearPicked();
	ShowMode();
	WritePanel();
}

//-----------------------------------------------------------------------------
// Purpose: Laying out terrain, the pieces' settings mean nothing: hidden.
//-----------------------------------------------------------------------------
void CMapSplineTool::ShowMode()
{
	m_pSweep->setVisible( !m_bTerrain );
	m_pDelete->setVisible( !m_bTerrain );
	m_pBackToBlock->setVisible( m_bTerrain );
	m_pNode->setVisible( m_bTerrain );
	m_pNewPath->setToolTip( m_bTerrain ? tr( "Let go of the picked point, so the next click starts a path of its own (Escape)" ) : tr( "Start another path, leaving this one as it is (Escape)" ) );
}

//-----------------------------------------------------------------------------
// Purpose: The points taken out, numbers closing up after them; a point that joined one taken
//          out joins that one's own parent (the first of its line still there), so a path
//          stays whole round a removed bend; joins to them go.
//-----------------------------------------------------------------------------
void CMapSplineTool::RemoveTerrainPoints( std::vector<std::size_t> points )
{
	std::erase_if( points, [ this ]( std::size_t i ) { return i >= m_Spline.m_Points.size(); } );
	if ( points.empty() )
	{
		return;
	}
	Remember();
	std::vector<TerrainControlPoint_t> kept = TerrainPoints();
	RemoveTerrainControlPoints( kept, std::move( points ) );
	SetTerrainPoints( kept );
	ClearPicked();
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: The new point is numbered last (the others keep theirs). On a path it joins what
//          the point after it joined, which joins it in turn; on a join of two points, it
//          joins the first as its parent and the second by a join of its own.
//-----------------------------------------------------------------------------
void CMapSplineTool::InsertTerrainPoint( std::size_t nBefore, std::size_t nFrom, const Point_t &point )
{
	if ( nBefore >= m_Spline.m_Points.size() || nBefore >= m_Nodes.size() || nFrom >= m_Nodes.size() )
	{
		return;
	}
	Remember();
	const std::size_t nNew = m_Spline.m_Points.size();
	m_Spline.m_Points.push_back( { point, 0.0, std::nullopt } );
	TerrainControlPoint_t node;
	if ( m_Nodes[ nBefore ].m_nParent == static_cast<int>( nFrom ) || nFrom == nBefore )
	{
		node.m_nParent = m_Nodes[ nBefore ].m_nParent;
		m_Nodes[ nBefore ].m_nParent = static_cast<int>( nNew );
	}
	else
	{
		std::erase( m_Nodes[ nFrom ].m_Links, static_cast<int>( nBefore ) );
		std::erase( m_Nodes[ nBefore ].m_Links, static_cast<int>( nFrom ) );
		node.m_nParent = static_cast<int>( nFrom );
		node.m_Links = { static_cast<int>( nBefore ) };
	}
	m_Nodes.push_back( node );
	m_Picked = { nNew };
	m_nSelected = nNew;
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: Every picked point joined to the one clicked, as the core joins them (a parent
//          where that closes no circle, else a join of their own); all joined to it already,
//          all parted from it.
//-----------------------------------------------------------------------------
void CMapSplineTool::ToggleJoin( std::size_t nPoint )
{
	if ( !m_bTerrain || nPoint >= m_Spline.m_Points.size() )
	{
		return;
	}
	std::vector<std::size_t> picked;
	for ( const std::size_t i : m_Picked )
	{
		if ( i != nPoint && i < m_Spline.m_Points.size() )
		{
			picked.push_back( i );
		}
	}
	if ( picked.empty() )
	{
		return;
	}
	Remember();
	std::vector<TerrainControlPoint_t> points = TerrainPoints();
	const bool bPart = std::ranges::all_of( picked, [ & ]( std::size_t i ) { return TerrainPointsJoined( points, i, nPoint ); } );
	for ( const std::size_t i : picked )
	{
		if ( bPart || !TerrainPointsJoined( points, i, nPoint ) )
		{
			ToggleTerrainJoin( points, i, nPoint );
		}
	}
	SetTerrainPoints( points );
	m_bPlacing = false;
	const QString szWhich = picked.size() == 1 ? tr( "Point %1" ).arg( picked.front() + 1 ) : tr( "%1 points" ).arg( picked.size() );
	emit m_Editor.StatusMessage( bPart ? tr( "%1 parted from point %2" ).arg( szWhich ).arg( nPoint + 1 ) : tr( "%1 joined to point %2 (Ctrl+click again to part them)" ).arg( szWhich ).arg( nPoint + 1 ) );
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: What is typed into a Node field, given to every picked point, one Ctrl+Z each.
//-----------------------------------------------------------------------------
void CMapSplineTool::EditNodes( const std::function<void( SplinePoint_t &, TerrainControlPoint_t & )> &pfnEdit )
{
	if ( m_bPanelUpdating || !m_bTerrain || m_Picked.empty() )
	{
		return;
	}
	Remember();
	m_Nodes.resize( m_Spline.m_Points.size() );
	for ( const std::size_t i : m_Picked )
	{
		if ( i < m_Spline.m_Points.size() )
		{
			pfnEdit( m_Spline.m_Points[ i ], m_Nodes[ i ] );
		}
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: The roles the landform has, the z field named as it reads it, a cave's height, and
//          a field for each setting a point may have of its own: built again only when the
//          landform changes.
//-----------------------------------------------------------------------------
void CMapSplineTool::BuildNodeFields()
{
	const TerrainKind_t nKind = m_Editor.GetTerrain().GetKind();
	if ( m_nNodeKind == nKind )
	{
		return;
	}
	m_nNodeKind = nKind;
	const bool bWasUpdating = std::exchange( m_bPanelUpdating, true );
	m_pNodeRole->clear();
	for ( const TerrainRoleInfo_t &role : TerrainRolesFor( nKind ) )
	{
		m_pNodeRole->addItem( QCoreApplication::translate( "vt::map::Terrain", role.m_pszName ), static_cast<int>( role.m_nRole ) );
		m_pNodeRole->setItemData( m_pNodeRole->count() - 1, QCoreApplication::translate( "vt::map::Terrain", role.m_pszDescription ), Qt::ToolTipRole );
	}
	m_pNodeRole->setEnabled( m_pNodeRole->count() > 1 );
	const bool bCave = IsCaveKind( nKind );
	const TerrainControl_t nControl = TerrainControlFor( nKind );
	m_pNodeZLabel->setText( bCave ? tr( "Floor" ) : nControl == TerrainControl_t::TERRAIN_CONTROL_NETWORK ? tr( "Bed" )
																										  : tr( "Level" ) );
	m_pNodeAt[ 2 ]->setToolTip( bCave ? tr( "The floor's height there" ) : nControl == TerrainControl_t::TERRAIN_CONTROL_NETWORK ? tr( "The gorge's bed there" )
																																 : tr( "The course's height there (a river's bed, a ridge's crest)" ) );
	m_pNodeWidth->setToolTip( bCave ? tr( "A chamber this wide; Auto for a bend in the tunnels through it" ) : tr( "The landform this wide there; Auto for its own width" ) );
	m_pNodeHeight->setVisible( bCave );
	m_pNodeHeightLabel->setVisible( bCave );
	auto *pGrid = static_cast<QGridLayout *>( m_pNodeOptions->layout() );
	qDeleteAll( m_pNodeOptions->findChildren<QWidget *>( Qt::FindDirectChildrenOnly ) );
	m_NodeOptionFields.clear();
	const std::vector<TerrainOption_t> options = TerrainNodeOptions( nKind );
	for ( const TerrainOption_t &option : options )
	{
		auto *pSpin = new QDoubleSpinBox;
		double flScale = 1.0;
		double flStep = 0.05;
		if ( option.m_nKind == TerrainOptionKind_t::TERRAIN_OPTION_SHARE )
		{
			flScale = 100.0;
			flStep = 1.0;
			pSpin->setDecimals( 0 );
			pSpin->setSuffix( QStringLiteral( " %" ) );
		}
		else if ( option.m_nKind == TerrainOptionKind_t::TERRAIN_OPTION_UNITS )
		{
			flStep = 16.0;
			pSpin->setDecimals( 0 );
		}
		else
		{
			pSpin->setDecimals( 2 );
		}
		// A step under the least is Auto, the landform's own.
		pSpin->setRange( option.m_flMin * flScale - flStep, option.m_flMax * flScale );
		pSpin->setSingleStep( flStep );
		pSpin->setSpecialValueText( tr( "Auto" ) );
		pSpin->setValue( pSpin->minimum() );
		pSpin->setObjectName( QStringLiteral( "splineNodeOption_%1" ).arg( QLatin1String( option.m_pszKey ) ) );
		pSpin->setToolTip( tr( "%1 Its own here, fading to the next point's along the path; Auto for the landform's." ).arg( QCoreApplication::translate( "vt::map::Terrain", option.m_pszDescription ) ) );
		pSpin->setMinimumWidth( 60 );
		pSpin->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
		const std::string szKey = option.m_pszKey;
		connect( pSpin, &QDoubleSpinBox::valueChanged, this, [ this, pSpin, szKey, flScale ]( double fl ) {
			const bool bOwn = fl > pSpin->minimum();
			EditNodes( [ & ]( SplinePoint_t &, TerrainControlPoint_t &node ) {
				if ( bOwn )
				{
					node.m_Options[ szKey ] = fl / flScale;
				}
				else
				{
					node.m_Options.erase( szKey );
				}
			} );
		} );
		pSpin->setProperty( "vtScale", flScale );
		const auto nAt = static_cast<int>( m_NodeOptionFields.size() );
		auto *pLabel = new QLabel( QCoreApplication::translate( "vt::map::Terrain", option.m_pszName ) );
		pLabel->setToolTip( pSpin->toolTip() );
		pGrid->addWidget( pLabel, nAt / 2, ( nAt % 2 ) * 2 );
		pGrid->addWidget( pSpin, nAt / 2, ( nAt % 2 ) * 2 + 1 );
		m_NodeOptionFields.emplace_back( szKey, pSpin );
	}
	m_pNodeOptions->setVisible( !options.empty() );
	m_bPanelUpdating = bWasUpdating;
}

//-----------------------------------------------------------------------------
// Purpose: The Node fields from the last picked point, and whom it joins.
//-----------------------------------------------------------------------------
void CMapSplineTool::WriteNode()
{
	m_pNode->setVisible( m_bTerrain );
	if ( !m_bTerrain )
	{
		return;
	}
	BuildNodeFields();
	const bool bPicked = m_nSelected && *m_nSelected < m_Spline.m_Points.size();
	for ( QWidget *pField : std::initializer_list<QWidget *>{ m_pNodeAt[ 0 ], m_pNodeAt[ 1 ], m_pNodeAt[ 2 ], m_pNodeWidth, m_pNodeHeight, m_pNodeOptions } )
	{
		pField->setEnabled( bPicked );
	}
	m_pNodeRole->setEnabled( bPicked && m_pNodeRole->count() > 1 );
	if ( !bPicked )
	{
		m_pNodeTitle->setText( tr( "Node: pick a point to set its role and its own settings" ) );
		m_pNodeJoins->clear();
		return;
	}
	const bool bWasUpdating = std::exchange( m_bPanelUpdating, true );
	const std::size_t n = *m_nSelected;
	m_Nodes.resize( m_Spline.m_Points.size() );
	const TerrainControlPoint_t &node = m_Nodes[ n ];
	const SplinePoint_t &point = m_Spline.m_Points[ n ];
	m_pNodeTitle->setText( m_Picked.size() > 1 ? tr( "Node %1, with %2 others picked: what is typed sets them all" ).arg( n + 1 ).arg( m_Picked.size() - 1 ) : tr( "Node %1" ).arg( n + 1 ) );
	m_pNodeRole->setCurrentIndex( std::max( 0, m_pNodeRole->findData( static_cast<int>( node.m_nRole ) ) ) );
	for ( std::size_t a = 0; a < 3; a++ )
	{
		m_pNodeAt[ a ]->setValue( point.m_Position[ a ] );
	}
	m_pNodeWidth->setValue( point.m_flWidth );
	m_pNodeHeight->setValue( node.m_flHeight );
	for ( const auto &[ szKey, pSpin ] : m_NodeOptionFields )
	{
		const auto found = node.m_Options.find( szKey );
		pSpin->setValue( found != node.m_Options.end() ? found->second * pSpin->property( "vtScale" ).toDouble() : pSpin->minimum() );
	}
	// Numbered from 1, as the Terrain Generator's list numbers them.
	QStringList joins;
	if ( node.m_nParent >= 0 )
	{
		joins << QString::number( node.m_nParent + 1 );
	}
	for ( const int nLink : node.m_Links )
	{
		joins << QString::number( nLink + 1 );
	}
	for ( std::size_t i = 0; i < m_Nodes.size(); i++ )
	{
		if ( i != n && ( m_Nodes[ i ].m_nParent == static_cast<int>( n ) || std::ranges::find( m_Nodes[ i ].m_Links, static_cast<int>( n ) ) != m_Nodes[ i ].m_Links.end() ) )
		{
			joins << QString::number( i + 1 );
		}
	}
	m_pNodeJoins->setText( joins.isEmpty() ? tr( "None" ) : joins.join( QStringLiteral( ", " ) ) );
	m_bPanelUpdating = bWasUpdating;
}

//-----------------------------------------------------------------------------
// Purpose: A point's own width, else the path's.
//-----------------------------------------------------------------------------
double CMapSplineTool::WidthOf( std::size_t nPoint ) const
{
	const double flOwn = nPoint < m_Spline.m_Points.size() ? m_Spline.m_Points[ nPoint ].m_flWidth : 0.0;
	return flOwn > 0.0 ? flOwn : m_Spline.m_flWidth;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::SetWidth( std::size_t nPoint, double flWidth )
{
	if ( nPoint >= m_Spline.m_Points.size() || m_Spline.m_Points[ nPoint ].m_flWidth == flWidth )
	{
		return;
	}
	m_Spline.m_Points[ nPoint ].m_flWidth = flWidth;
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: Half the point's width out to the right of its handle (east when it has none).
//-----------------------------------------------------------------------------
Point_t CMapSplineTool::WidthEnd( std::size_t nPoint ) const
{
	const Point_t &at = m_Spline.m_Points[ nPoint ].m_Position;
	Point_t right{ 1.0, 0.0, 0.0 };
	if ( const Point_t handle = Flat( HandleOf( nPoint ) ); Length( handle ) > 1e-6 )
	{
		right = Normalized( Point_t{ handle[ 1 ], -handle[ 0 ], 0.0 } );
	}
	return Add( at, Scale( right, 0.5 * WidthOf( nPoint ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: A cave's hollow height over the point, in the 2D views that show height only.
//-----------------------------------------------------------------------------
std::optional<Point_t> CMapSplineTool::HeightEnd( CMapView &view, std::size_t nPoint ) const
{
	auto *p2D = qobject_cast<CMapView2D *>( &view );
	if ( !m_bTerrain || !p2D || ( p2D->GetAxisIndex( 0 ) != 2 && p2D->GetAxisIndex( 1 ) != 2 ) || nPoint >= m_Spline.m_Points.size() )
	{
		return std::nullopt;
	}
	const CMapTerrainPanel &panel = m_Editor.GetTerrain();
	if ( !IsCaveKind( panel.GetKind() ) )
	{
		return std::nullopt;
	}
	const double flOwn = nPoint < m_Nodes.size() ? m_Nodes[ nPoint ].m_flHeight : 0.0;
	const double flHeight = flOwn > 0.0 ? flOwn : TunnelHeight( panel.GetParams(), panel.GetBox() );
	return Add( m_Spline.m_Points[ nPoint ].m_Position, { 0.0, 0.0, flHeight } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<int> CMapSplineTool::SizeEndAt( CMapView &view, QPointF at ) const
{
	if ( !m_nSelected || *m_nSelected >= m_Spline.m_Points.size() )
	{
		return std::nullopt;
	}
	const auto near = [ & ]( const Point_t &end ) {
		const auto screen = Project( view, end );
		return screen && std::hypot( screen->x() - at.x(), screen->y() - at.y() ) <= HANDLE_REACH;
	};
	if ( ( m_Spline.m_Points.size() >= 2 || m_bTerrain ) && near( WidthEnd( *m_nSelected ) ) )
	{
		return 0;
	}
	if ( const auto top = HeightEnd( view, *m_nSelected ); top && near( *top ) )
	{
		return 1;
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: The edited spline's pieces made again, one undo step.
//-----------------------------------------------------------------------------
void CMapSplineTool::Rebuild()
{
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( !pScene || !IsEditing() )
	{
		return;
	}
	std::string szProblem;
	std::vector<std::uint32_t> added;
	auto edit = UpdateSpline( *pScene, m_Spline, &added, &szProblem );
	if ( !edit )
	{
		m_pStatus->setText( QString::fromStdString( szProblem ) );
		emit m_Editor.StatusMessage( QString::fromStdString( szProblem ) );
		return;
	}
	m_Editor.GetDocument().Edit( std::move( *edit ), tr( "Edit Spline" ), added );
}

//-----------------------------------------------------------------------------
// Purpose: A new path's pieces made (then it is edited), or the edited one's again.
//-----------------------------------------------------------------------------
bool CMapSplineTool::Build()
{
	if ( m_bTerrain )
	{
		// Made (or made again in place), kept in the map with its points; the points stay
		// up, so the next change is one more Enter.
		PushTerrain();
		const bool bMade = m_Editor.CreateTerrain();
		UpdateStatus();
		return bMade;
	}
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( !pScene )
	{
		return false;
	}
	if ( IsEditing() )
	{
		Rebuild();
		return true;
	}
	std::string szProblem;
	std::vector<std::uint32_t> added;
	auto edit = AddSpline( *pScene, m_Spline, &added, &szProblem );
	if ( !edit )
	{
		m_pStatus->setText( QString::fromStdString( szProblem ) );
		emit m_Editor.StatusMessage( QString::fromStdString( szProblem ) );
		return false;
	}
	const Spline_t made = edit->m_Splines->back();
	m_Editor.GetDocument().Edit( std::move( *edit ), tr( "Create Spline" ), added );
	m_Spline = made;
	// From here on the map's undo takes the spline back.
	m_Undo.clear();
	m_Redo.clear();
	UpdateStatus();
	Refresh();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: A new path's points dropped (Ctrl+Z brings them back); an edited spline put back as
//          the map has it.
//-----------------------------------------------------------------------------
void CMapSplineTool::Cancel()
{
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( IsEditing() && pScene )
	{
		if ( const Spline_t *pSpline = FindSpline( pScene->m_Map, m_Spline.m_nId ) )
		{
			m_Spline = *pSpline;
			WritePanel();
		}
	}
	else if ( !m_Spline.m_Points.empty() )
	{
		Remember();
		m_Spline.m_Points.clear();
	}
	ClearPicked();
	m_nDragging.reset();
	m_DraggingHandle.reset();
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::DeleteSpline()
{
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( !pScene || !IsEditing() )
	{
		return;
	}
	MapEdit_t edit = vt::map::DeleteSpline( *pScene, m_Spline.m_nId );
	m_Spline = Spline_t{};
	ClearPicked();
	ReadPanel();
	m_Editor.GetDocument().Edit( std::move( edit ), tr( "Delete Spline" ), std::vector<std::uint32_t>{} );
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: After any edit (an undo, say), an edited spline follows the map: it is taken from
//          the map again, or dropped when it is gone.
//-----------------------------------------------------------------------------
void CMapSplineTool::SceneEdited()
{
	if ( !IsEditing() || m_nDragging || m_DraggingHandle || m_Modal )
	{
		return;
	}
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	const Spline_t *pSpline = pScene ? FindSpline( pScene->m_Map, m_Spline.m_nId ) : nullptr;
	if ( !pSpline )
	{
		m_Spline.m_nId = 0;
		m_Spline.m_nGroup = 0;
		m_Spline.m_Pieces.clear();
	}
	else if ( !( *pSpline == m_Spline ) )
	{
		m_Spline = *pSpline;
		WritePanel();
	}
	std::erase_if( m_Picked, [ this ]( std::size_t i ) { return i >= m_Spline.m_Points.size(); } );
	if ( m_nSelected && *m_nSelected >= m_Spline.m_Points.size() )
	{
		m_nSelected.reset();
	}
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapSplineTool::Refresh()
{
	if ( m_bTerrain )
	{
		PushTerrain();
	}
	for ( CMapView *pView : m_Editor.GetViews() )
	{
		pView->update();
		for ( auto *pOverlay : pView->findChildren<CMapOverlay3D *>() )
		{
			pOverlay->update();
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: A point on the screen.
//-----------------------------------------------------------------------------
std::optional<QPointF> CMapSplineTool::Project( CMapView &view, const Point_t &point ) const
{
	if ( auto *p2D = qobject_cast<CMapView2D *>( &view ) )
	{
		return p2D->ToWidget( p2D->Flatten( point ) );
	}
	if ( auto *p3D = qobject_cast<CMapView3D *>( &view ) )
	{
		if ( const auto projected = p3D->GetSizedCamera().Project( point ) )
		{
			return QPointF( ( *projected )[ 0 ], ( *projected )[ 1 ] );
		}
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: Where the pointer puts a point: the surface under it in 3D, the grid in 2D with the
//          hidden axis kept from a point. On a flat face the point snaps along the face; on a
//          displacement (or a model) it snaps across the ground and is traced down onto it, so
//          it lands on the surface drawn rather than the brush face under it.
//-----------------------------------------------------------------------------
std::optional<Point_t> CMapSplineTool::PointerPoint( CMapView &view, QPointF at, bool bSnap, std::optional<std::size_t> nKeepFrom ) const
{
	const auto &settings = m_Editor.GetSettings();
	const double flGrid = bSnap && settings.m_bSnapToGrid && settings.m_nGridSize > 0 ? settings.m_nGridSize : 0.0;
	const auto snap = [ flGrid ]( double fl ) { return flGrid > 0.0 ? std::round( fl / flGrid ) * flGrid : fl; };
	if ( auto *p2D = qobject_cast<CMapView2D *>( &view ) )
	{
		const QPointF map = p2D->ToMap( at );
		Point_t point{};
		const int nHidden = 3 - p2D->GetAxisIndex( 0 ) - p2D->GetAxisIndex( 1 );
		// Laying out terrain, a new point's hidden axis is the picked point's (it joins it),
		// else from above the ground's height there.
		const std::optional<std::size_t> nFrom = nKeepFrom ? nKeepFrom : m_bTerrain ? m_nSelected
																					: std::nullopt;
		if ( nFrom && *nFrom < m_Spline.m_Points.size() )
		{
			point = m_Spline.m_Points[ *nFrom ].m_Position;
		}
		else if ( !m_Spline.m_Points.empty() && !m_bTerrain )
		{
			point[ nHidden ] = m_Spline.m_Points.back().m_Position[ nHidden ];
		}
		point[ p2D->GetAxisIndex( 0 ) ] = snap( map.x() );
		point[ p2D->GetAxisIndex( 1 ) ] = snap( map.y() );
		if ( m_bTerrain && !nFrom && nHidden == 2 )
		{
			point[ 2 ] = m_Editor.GetTerrain().DefaultControlHeight( point[ 0 ], point[ 1 ] );
		}
		return point;
	}
	auto *p3D = qobject_cast<CMapView3D *>( &view );
	const CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( !p3D || !pScene )
	{
		return std::nullopt;
	}
	const auto surface = p3D->SurfaceAt( at );
	if ( !surface )
	{
		return std::nullopt;
	}
	const auto hit = p3D->FaceAt( at );
	const bool bFlat = hit && hit->m_nSolid < pScene->m_Map.m_Solids.size() && hit->m_nSide < pScene->m_Map.m_Solids[ hit->m_nSolid ].m_Sides.size() && !pScene->m_Map.m_Solids[ hit->m_nSolid ].m_Sides[ hit->m_nSide ].m_pDisp;
	const FaceGeometry_t *pFace = bFlat ? pScene->m_Solids[ hit->m_nSolid ].FindFace( hit->m_nSide ) : nullptr;
	if ( pFace )
	{
		const auto [ from, direction ] = p3D->GetSizedCamera().Ray( at.x(), at.y() );
		const double flDot = Dot( direction, pFace->m_Plane.m_Normal );
		if ( std::abs( flDot ) < 1e-8 )
		{
			return std::nullopt;
		}
		Point_t point = Add( from, Scale( direction, -pFace->m_Plane.Distance( from ) / flDot ) );
		if ( flGrid > 0.0 )
		{
			// Snapped along the surface, then put back on it.
			int nNormal = 0;
			for ( int i = 1; i < 3; i++ )
			{
				if ( std::abs( pFace->m_Plane.m_Normal[ i ] ) > std::abs( pFace->m_Plane.m_Normal[ nNormal ] ) )
				{
					nNormal = i;
				}
			}
			double flRemaining = pFace->m_Plane.m_flDistance;
			for ( int i = 0; i < 3; i++ )
			{
				if ( i != nNormal )
				{
					point[ i ] = snap( point[ i ] );
					flRemaining -= pFace->m_Plane.m_Normal[ i ] * point[ i ];
				}
			}
			point[ nNormal ] = flRemaining / pFace->m_Plane.m_Normal[ nNormal ];
		}
		return point;
	}
	Point_t point = surface->first;
	if ( flGrid <= 0.0 )
	{
		return point;
	}
	// Snapped across the ground, then straight down onto whatever is drawn there; of what the
	// line passes through, the surface nearest the height clicked.
	const Point_t snapped{ snap( point[ 0 ] ), snap( point[ 1 ] ), point[ 2 ] };
	const MapFrame_t frame = p3D->MakeFrame( p3D->size() );
	const RasterScene_t scene = frame.MakeScene();
	constexpr double flAbove = 1024.0;
	const Point_t from{ snapped[ 0 ], snapped[ 1 ], point[ 2 ] + flAbove };
	std::optional<double> flBest;
	for ( const TraceHit_t &down : TraceScene( scene, settings.m_bToolTextures, settings.m_bNodraw, from, { 0, 0, -1 }, 2.0 * flAbove ) )
	{
		const double flHeight = from[ 2 ] - down.m_flDistance;
		if ( !flBest || std::abs( flHeight - point[ 2 ] ) < std::abs( *flBest - point[ 2 ] ) )
		{
			flBest = flHeight;
		}
	}
	return flBest ? Point_t{ snapped[ 0 ], snapped[ 1 ], *flBest } : point;
}

//-----------------------------------------------------------------------------
// Purpose: The pointer on the level of a height: in 3D where its ray meets that level, in 2D on
//          the view's grid (a handle only takes the part across the ground).
//-----------------------------------------------------------------------------
std::optional<Point_t> CMapSplineTool::GroundPoint( CMapView &view, QPointF at, double flHeight ) const
{
	if ( auto *p2D = qobject_cast<CMapView2D *>( &view ) )
	{
		const QPointF map = p2D->ToMap( at );
		Point_t point{ 0, 0, flHeight };
		point[ p2D->GetAxisIndex( 0 ) ] = map.x();
		point[ p2D->GetAxisIndex( 1 ) ] = map.y();
		return point;
	}
	auto *p3D = qobject_cast<CMapView3D *>( &view );
	if ( !p3D )
	{
		return std::nullopt;
	}
	const auto [ from, direction ] = p3D->GetSizedCamera().Ray( at.x(), at.y() );
	if ( std::abs( direction[ 2 ] ) < 1e-6 )
	{
		return std::nullopt;
	}
	const double t = ( flHeight - from[ 2 ] ) / direction[ 2 ];
	if ( t <= 0.0 )
	{
		return std::nullopt;
	}
	return Add( from, Scale( direction, t ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::size_t> CMapSplineTool::PointAt( CMapView &view, QPointF at ) const
{
	std::optional<std::size_t> nearest;
	double flNearest = HANDLE_REACH;
	for ( std::size_t i = 0; i < m_Spline.m_Points.size(); i++ )
	{
		if ( const auto screen = Project( view, m_Spline.m_Points[ i ].m_Position ) )
		{
			const double flDistance = std::hypot( screen->x() - at.x(), screen->y() - at.y() );
			if ( flDistance <= flNearest )
			{
				flNearest = flDistance;
				nearest = i;
			}
		}
	}
	return nearest;
}

//-----------------------------------------------------------------------------
// Purpose: The ends of the picked point's handle, ahead of it and behind it.
//-----------------------------------------------------------------------------
std::optional<std::pair<std::size_t, int>> CMapSplineTool::HandleEndAt( CMapView &view, QPointF at ) const
{
	if ( !m_nSelected || *m_nSelected >= m_Spline.m_Points.size() || m_Spline.m_Points.size() < 2 )
	{
		return std::nullopt;
	}
	const Point_t &point = m_Spline.m_Points[ *m_nSelected ].m_Position;
	const Point_t handle = HandleOf( *m_nSelected );
	for ( const int nSide : { 1, -1 } )
	{
		if ( const auto screen = Project( view, Add( point, Scale( handle, nSide ) ) ) )
		{
			if ( std::hypot( screen->x() - at.x(), screen->y() - at.y() ) <= HANDLE_REACH )
			{
				return std::pair{ *m_nSelected, nSide };
			}
		}
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: The nearest place on a curve's middle under the pointer, and the point it follows
//          (laying out terrain, the point it comes before).
//-----------------------------------------------------------------------------
std::optional<std::pair<std::size_t, Point_t>> CMapSplineTool::CurveAt( CMapView &view, QPointF at, std::size_t *pFrom ) const
{
	std::optional<std::pair<std::size_t, Point_t>> best;
	double flBest = CURVE_REACH;
	for ( const Path_t &path : Paths() )
	{
		const CSplineCurve &curve = *path.m_pCurve;
		if ( !curve.IsValid() )
		{
			continue;
		}
		const auto &samples = curve.Samples();
		std::optional<std::size_t> nBest;
		std::optional<QPointF> previous;
		for ( std::size_t i = 0; i < samples.size(); i++ )
		{
			const auto screen = Project( view, samples[ i ].m_Position );
			if ( screen && previous && DistanceToSegment( at, *previous, *screen ) <= flBest )
			{
				flBest = DistanceToSegment( at, *previous, *screen );
				nBest = i;
			}
			previous = screen;
		}
		if ( !nBest )
		{
			continue;
		}
		const double flDistance = samples[ *nBest ].m_flDistance;
		const auto &points = curve.PointDistances();
		std::size_t nAfter = 0;
		while ( nAfter + 1 < points.size() && points[ nAfter + 1 ] < flDistance )
		{
			nAfter++;
		}
		nAfter = std::min( nAfter, path.m_Points.size() - 1 );
		if ( m_bTerrain )
		{
			const std::size_t nNext = std::min( nAfter + 1, path.m_Points.size() - 1 );
			best = std::pair{ path.m_Points[ nNext ], samples[ *nBest ].m_Position };
			if ( pFrom )
			{
				*pFrom = path.m_Points[ nNext > 0 ? nNext - 1 : 0 ];
			}
		}
		else
		{
			best = std::pair{ path.m_Points[ nAfter ], samples[ *nBest ].m_Position };
		}
	}
	return best;
}

//-----------------------------------------------------------------------------
// Purpose: The keys the tool answers before the window's shortcuts: the views pass them on.
//-----------------------------------------------------------------------------
bool CMapSplineTool::WantsKey( const QKeyEvent &key ) const
{
	if ( !m_bActive )
	{
		return false;
	}
	if ( m_Modal )
	{
		return true;
	}
	if ( key.matches( QKeySequence::Undo ) )
	{
		return !IsEditing() && !m_Undo.empty();
	}
	if ( key.matches( QKeySequence::Redo ) || ( key.key() == Qt::Key_Y && key.modifiers() == Qt::ControlModifier ) )
	{
		return !IsEditing() && !m_Redo.empty();
	}
	if ( key.matches( QKeySequence::Cut ) )
	{
		return !m_Picked.empty();
	}
	if ( m_Picked.empty() )
	{
		return false;
	}
	const auto nAction = MapActionFor( key, MapKeyContext_t::MAP_KEY_CONTEXT_BRUSH );
	return nAction == MapAction_t::MAP_ACTION_BRUSH_MOVE || nAction == MapAction_t::MAP_ACTION_BRUSH_ROTATE || nAction == MapAction_t::MAP_ACTION_BRUSH_SCALE;
}

//-----------------------------------------------------------------------------
// Purpose: A typed transform of the picked points about their middle, from where the pointer
//          is (the keys and locks as Brush Edit's).
//-----------------------------------------------------------------------------
void CMapSplineTool::BeginModal( CMapView &view, MapGizmoMode_t nMode )
{
	if ( m_Picked.empty() || m_Modal )
	{
		return;
	}
	Point_t pivot{};
	std::size_t nCount = 0;
	for ( const std::size_t i : m_Picked )
	{
		if ( i < m_Spline.m_Points.size() )
		{
			pivot = Add( pivot, m_Spline.m_Points[ i ].m_Position );
			nCount++;
		}
	}
	if ( nCount == 0 )
	{
		return;
	}
	pivot = Scale( pivot, 1.0 / static_cast<double>( nCount ) );
	const std::array<Point_t, 3> axes{ { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } };
	m_ModalFrom = m_Spline.m_Points;
	m_pModalView = &view;
	m_Modal.emplace( nMode, pivot, axes, m_Editor.GetBrushEdit().Camera( view ), view.mapFromGlobal( QCursor::pos() ) );
	view.setFocus();
	m_Editor.SetActiveView( &view );
	PreviewModal( view, Qt::NoModifier );
}

//-----------------------------------------------------------------------------
// Purpose: The picked points where the typed transform puts them now (the map waits for the
//          end).
//-----------------------------------------------------------------------------
void CMapSplineTool::PreviewModal( CMapView &view, Qt::KeyboardModifiers modifiers )
{
	if ( !m_Modal )
	{
		return;
	}
	const auto &settings = m_Editor.GetSettings();
	const bool bFree = modifiers.testFlag( Qt::AltModifier );
	m_ModalTransform = m_Modal->Evaluate( m_Editor.GetBrushEdit().Camera( view ), bFree || !settings.m_bSnapToGrid ? 0 : settings.m_nGridSize, bFree ? 0 : CPreferences::Instance().GetMapPreferences().m_flRotationSnap );
	m_Spline.m_Points = m_ModalFrom;
	for ( const std::size_t i : m_Picked )
	{
		if ( i >= m_Spline.m_Points.size() )
		{
			continue;
		}
		SplinePoint_t &point = m_Spline.m_Points[ i ];
		point.m_Position = m_ModalTransform.Apply( point.m_Position );
		if ( point.m_Handle )
		{
			point.m_Handle = Flat( m_ModalTransform.Rotate( *point.m_Handle ) );
		}
	}
	emit m_Editor.StatusMessage( m_Modal->GetDescription() );
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: The typed transform kept (one rebuild of an edited spline, one Ctrl+Z step of a new
//          path) or the points put back.
//-----------------------------------------------------------------------------
void CMapSplineTool::EndModal( bool bApply )
{
	if ( !m_Modal )
	{
		return;
	}
	m_Modal.reset();
	m_pModalView = nullptr;
	const bool bChanged = !( m_Spline.m_Points == m_ModalFrom );
	if ( !bApply || !bChanged )
	{
		m_Spline.m_Points = m_ModalFrom;
	}
	else if ( IsEditing() )
	{
		Rebuild();
	}
	else
	{
		Snapshot_t before = Snap();
		before.m_Points = m_ModalFrom;
		m_Undo.push_back( std::move( before ) );
		m_Redo.clear();
	}
	m_ModalFrom.clear();
	UpdateStatus();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: While a transform is typed: X/Y/Z lock an axis (Shift: the plane across it), numbers
//          set the amount, the pointer drags it; Enter or a click applies, Escape or a right
//          click cancels.
//-----------------------------------------------------------------------------
bool CMapSplineTool::HandleModalEvent( CMapView &view, QEvent *pEvent )
{
	if ( pEvent->type() == QEvent::KeyPress )
	{
		auto *pKey = static_cast<QKeyEvent *>( pEvent );
		switch ( pKey->key() )
		{
			case Qt::Key_Escape: EndModal( false ); return true;
			case Qt::Key_Return:
			case Qt::Key_Enter: EndModal( true ); return true;
			case Qt::Key_X:
			case Qt::Key_Y:
			case Qt::Key_Z: m_Modal->LockAxis( pKey->key() - Qt::Key_X, pKey->modifiers().testFlag( Qt::ShiftModifier ) ); break;
			case Qt::Key_Backspace: m_Modal->Backspace(); break;
			default:
				for ( const QChar ch : pKey->text() )
				{
					static_cast<void>( m_Modal->Type( ch ) );
				}
				break;
		}
		PreviewModal( view, pKey->modifiers() );
		return true;
	}
	if ( pEvent->type() == QEvent::MouseMove )
	{
		auto *pMouse = static_cast<QMouseEvent *>( pEvent );
		m_Modal->MovePointer( pMouse->position(), pMouse->modifiers().testFlag( Qt::ShiftModifier ) );
		PreviewModal( view, pMouse->modifiers() );
		return true;
	}
	if ( pEvent->type() == QEvent::MouseButtonPress )
	{
		auto *pMouse = static_cast<QMouseEvent *>( pEvent );
		if ( pMouse->button() == Qt::LeftButton || pMouse->button() == Qt::RightButton )
		{
			EndModal( pMouse->button() == Qt::LeftButton );
			return true;
		}
	}
	return pEvent->type() == QEvent::MouseButtonRelease || pEvent->type() == QEvent::MouseButtonDblClick;
}

//-----------------------------------------------------------------------------
// Purpose: Clicks place, pick, drag, insert and remove points and drag the picked one's
//          handle; Enter makes the pieces.
//-----------------------------------------------------------------------------
bool CMapSplineTool::HandleEvent( CMapView &view, QEvent *pEvent )
{
	if ( m_Modal )
	{
		return HandleModalEvent( view, pEvent );
	}
	if ( pEvent->type() == QEvent::KeyPress )
	{
		auto *pKey = static_cast<QKeyEvent *>( pEvent );
		if ( pKey->matches( QKeySequence::Undo ) )
		{
			return Undo();
		}
		if ( pKey->matches( QKeySequence::Redo ) || ( pKey->key() == Qt::Key_Y && pKey->modifiers() == Qt::ControlModifier ) )
		{
			return Redo();
		}
		const bool bCut = pKey->matches( QKeySequence::Cut );
		if ( !m_Picked.empty() && !bCut )
		{
			const auto nAction = MapActionFor( *pKey, MapKeyContext_t::MAP_KEY_CONTEXT_BRUSH );
			if ( nAction == MapAction_t::MAP_ACTION_BRUSH_MOVE || nAction == MapAction_t::MAP_ACTION_BRUSH_ROTATE || nAction == MapAction_t::MAP_ACTION_BRUSH_SCALE )
			{
				BeginModal( view, nAction == MapAction_t::MAP_ACTION_BRUSH_MOVE ? MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE : nAction == MapAction_t::MAP_ACTION_BRUSH_ROTATE ? MapGizmoMode_t::MAP_GIZMO_MODE_ROTATE
																																											 : MapGizmoMode_t::MAP_GIZMO_MODE_SCALE );
				return true;
			}
		}
		if ( bCut || pKey->key() == Qt::Key_Delete || pKey->key() == Qt::Key_Backspace )
		{
			if ( !m_Picked.empty() )
			{
				// The picked points, the last first so the others keep their places.
				const std::vector<std::size_t> picked( m_Picked.rbegin(), m_Picked.rend() );
				if ( m_bTerrain )
				{
					RemoveTerrainPoints( picked );
					return true;
				}
				if ( IsEditing() && m_Spline.m_Points.size() < picked.size() + 2 )
				{
					emit m_Editor.StatusMessage( tr( "A spline keeps two points at least; Delete Spline takes it out." ) );
					return true;
				}
				Remember();
				for ( const std::size_t i : picked )
				{
					if ( i < m_Spline.m_Points.size() )
					{
						m_Spline.m_Points.erase( m_Spline.m_Points.begin() + static_cast<std::ptrdiff_t>( i ) );
					}
				}
				ClearPicked();
				if ( IsEditing() )
				{
					Rebuild();
				}
				UpdateStatus();
				Refresh();
			}
			else if ( !bCut && !m_Spline.m_Points.empty() )
			{
				RemovePoint( m_Spline.m_Points.size() - 1 );
			}
			return true;
		}
		switch ( pKey->key() )
		{
			case Qt::Key_Return:
			case Qt::Key_Enter: Build(); return true;
			case Qt::Key_Escape:
				if ( m_bTerrain )
				{
					// Let go of the picked point first (the next click starts a path of its
					// own), then back to the block tool.
					if ( m_Picked.empty() )
					{
						m_Editor.SetTool( MapTool_t::MAP_TOOL_BLOCK );
					}
					else
					{
						ClearPicked();
						UpdateStatus();
						Refresh();
					}
				}
				else if ( !IsEditing() && m_Spline.m_Points.empty() )
				{
					m_Editor.SetTool( MapTool_t::MAP_TOOL_SELECT );
				}
				else if ( IsEditing() )
				{
					m_Spline = Spline_t{};
					m_Undo.clear();
					m_Redo.clear();
					ClearPicked();
					ReadPanel();
				}
				else
				{
					Cancel();
				}
				return true;
			default: return false;
		}
	}
	if ( pEvent->type() == QEvent::MouseButtonDblClick )
	{
		auto *pMouse = static_cast<QMouseEvent *>( pEvent );
		if ( const auto end = HandleEndAt( view, pMouse->position() ); end && pMouse->button() == Qt::LeftButton )
		{
			m_DraggingHandle.reset();
			SetHandle( end->first, std::nullopt );
			return true;
		}
		// The width's diamond: back to the path's own width.
		if ( const auto nSize = SizeEndAt( view, pMouse->position() ); nSize == 0 && m_nSelected && pMouse->button() == Qt::LeftButton )
		{
			m_DraggingSize.reset();
			Remember();
			SetWidth( *m_nSelected, 0.0 );
			if ( IsEditing() )
			{
				Rebuild();
			}
			return true;
		}
		return false;
	}
	if ( pEvent->type() != QEvent::MouseButtonPress && pEvent->type() != QEvent::MouseMove && pEvent->type() != QEvent::MouseButtonRelease )
	{
		return false;
	}
	auto *pMouse = static_cast<QMouseEvent *>( pEvent );
	const QPointF at = pMouse->position();
	const bool bSnap = !pMouse->modifiers().testFlag( Qt::AltModifier );
	if ( pEvent->type() == QEvent::MouseMove )
	{
		if ( m_DraggingSize )
		{
			const auto [ nPoint, nKind ] = *m_DraggingSize;
			const Point_t &position = m_Spline.m_Points[ nPoint ].m_Position;
			const auto &settings = m_Editor.GetSettings();
			const double flGrid = bSnap && settings.m_bSnapToGrid && settings.m_nGridSize > 0 ? settings.m_nGridSize : 0.0;
			const auto snap = [ flGrid ]( double fl ) { return flGrid > 0.0 ? std::round( fl / flGrid ) * flGrid : fl; };
			if ( const auto ground = GroundPoint( view, at, position[ 2 ] ) )
			{
				if ( !m_bMoved )
				{
					Remember();
				}
				m_bMoved = true;
				if ( nKind == 0 )
				{
					// Across the path, both sides alike; a 2D view's hidden axis is the point's.
					Point_t pointer = *ground;
					if ( auto *p2D = qobject_cast<CMapView2D *>( &view ) )
					{
						const int nHidden = 3 - p2D->GetAxisIndex( 0 ) - p2D->GetAxisIndex( 1 );
						pointer[ nHidden ] = position[ nHidden ];
					}
					const Point_t right = Normalized( Subtract( WidthEnd( nPoint ), position ) );
					SetWidth( nPoint, std::max( snap( 2.0 * std::abs( Dot( Flat( Subtract( pointer, position ) ), right ) ) ), 8.0 ) );
				}
				else if ( nPoint < m_Nodes.size() )
				{
					m_Nodes[ nPoint ].m_flHeight = std::max( snap( ( *ground )[ 2 ] - position[ 2 ] ), 16.0 );
					UpdateStatus();
					Refresh();
				}
			}
			return true;
		}
		if ( m_DraggingHandle )
		{
			const auto [ nPoint, nSide ] = *m_DraggingHandle;
			const Point_t &position = m_Spline.m_Points[ nPoint ].m_Position;
			if ( const auto ground = GroundPoint( view, at, position[ 2 ] ) )
			{
				const Point_t handle = Flat( Scale( Subtract( *ground, position ), nSide ) );
				if ( !m_bMoved )
				{
					Remember();
				}
				m_bMoved = true;
				m_Spline.m_Points[ nPoint ].m_Handle = handle;
				UpdateStatus();
				Refresh();
			}
			return true;
		}
		if ( !m_nDragging )
		{
			return false; // the view's own looking round and hovering
		}
		if ( const auto point = PointerPoint( view, at, bSnap, m_nDragging ) )
		{
			if ( !( *point == m_Spline.m_Points[ *m_nDragging ].m_Position ) )
			{
				if ( !m_bMoved )
				{
					Remember();
				}
				m_bMoved = true;
			}
			MovePoint( *m_nDragging, *point );
		}
		return true;
	}
	if ( pEvent->type() == QEvent::MouseButtonRelease )
	{
		if ( ( !m_nDragging && !m_DraggingHandle && !m_DraggingSize ) || pMouse->button() != Qt::LeftButton )
		{
			return false;
		}
		const std::optional<std::size_t> nClicked = m_nDragging;
		m_nDragging.reset();
		m_DraggingHandle.reset();
		m_DraggingSize.reset();
		// A click on one of several picked points, not dragged: that point alone, as the
		// select tool does (the press kept them all for a drag).
		if ( nClicked && !m_bMoved && m_Picked.size() > 1 && pMouse->modifiers() == Qt::NoModifier )
		{
			Pick( *nClicked, false );
		}
		if ( m_bMoved && IsEditing() )
		{
			Rebuild();
		}
		return true;
	}
	// A press.
	if ( pMouse->button() == Qt::RightButton )
	{
		if ( const auto nPoint = PointAt( view, at ) )
		{
			RemovePoint( *nPoint );
			return true;
		}
		return false;
	}
	if ( pMouse->button() != Qt::LeftButton )
	{
		return false;
	}
	view.setFocus();
	m_Editor.SetActiveView( &view );
	if ( const auto end = HandleEndAt( view, at ) )
	{
		m_DraggingHandle = end;
		m_bMoved = false;
		return true;
	}
	if ( const auto nSize = SizeEndAt( view, at ); nSize && m_nSelected )
	{
		m_DraggingSize = std::pair{ *m_nSelected, *nSize };
		m_bMoved = false;
		return true;
	}
	if ( const auto nPoint = PointAt( view, at ) )
	{
		// Ctrl+click joins the picked point to another (or parts them); a path being placed
		// ends on a point clicked, joined to it, and the next click starts another.
		const bool bJoin = pMouse->modifiers().testFlag( Qt::ControlModifier );
		if ( m_bTerrain && m_nSelected && !m_Picked.contains( *nPoint ) && ( bJoin || ( m_bPlacing && !TerrainPointsJoined( TerrainPoints(), *m_nSelected, *nPoint ) ) ) )
		{
			ToggleJoin( *nPoint );
			if ( !bJoin )
			{
				ClearPicked();
				UpdateStatus();
				Refresh();
			}
			return true;
		}
		if ( pMouse->modifiers().testFlag( Qt::ShiftModifier ) )
		{
			Pick( *nPoint, true );
			return true;
		}
		if ( !m_Picked.contains( *nPoint ) || m_Picked.size() == 1 )
		{
			Pick( *nPoint, false );
		}
		m_nSelected = nPoint;
		m_nDragging = nPoint;
		m_bMoved = false;
		UpdateStatus();
		Refresh();
		return true;
	}
	std::size_t nFrom = 0;
	if ( const auto onCurve = CurveAt( view, at, &nFrom ) )
	{
		if ( m_bTerrain )
		{
			InsertTerrainPoint( onCurve->first, nFrom, onCurve->second );
		}
		else
		{
			InsertPoint( onCurve->first, onCurve->second );
		}
		m_nDragging = m_nSelected;
		m_bMoved = false;
		return true;
	}
	const auto point = PointerPoint( view, at, bSnap, std::nullopt );
	if ( !point )
	{
		emit m_Editor.StatusMessage( tr( "Spline: in 3D, place points on a surface." ) );
		return true;
	}
	AddPoint( *point );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The path as it will be swept: each piece's outline (its two edges and its ends) in
//          white as the block tool draws a new block, the middle line, the points (picked ones
//          orange) and the last picked point's handle; a typed transform's locked axis.
//-----------------------------------------------------------------------------
void CMapSplineTool::Paint( CMapView &view, QPainter &painter ) const
{
	if ( !m_bActive )
	{
		return;
	}
	painter.save();
	painter.setRenderHint( QPainter::Antialiasing );
	// Laying out terrain, the generator's box dashed: an end out past a side runs on out of it.
	if ( m_bTerrain )
	{
		const Box_t box = m_Editor.GetTerrain().GetBox();
		painter.setPen( QPen( SIZE_DIAMOND, 1.0, Qt::DashLine ) );
		const auto corner = [ & ]( int n ) { return Point_t{ ( n & 1 ) ? box.m_Maxs[ 0 ] : box.m_Mins[ 0 ], ( n & 2 ) ? box.m_Maxs[ 1 ] : box.m_Mins[ 1 ], ( n & 4 ) ? box.m_Maxs[ 2 ] : box.m_Mins[ 2 ] }; };
		for ( int n = 0; n < 8; n++ )
		{
			for ( const int nBit : { 1, 2, 4 } )
			{
				if ( ( n & nBit ) != 0 )
				{
					continue;
				}
				const auto a = Project( view, corner( n ) );
				const auto b = Project( view, corner( n | nBit ) );
				if ( a && b )
				{
					painter.drawLine( *a, *b );
				}
			}
		}
	}
	for ( const Path_t &path : Paths() )
	{
		const CSplineCurve &curve = *path.m_pCurve;
		if ( !curve.IsValid() )
		{
			continue;
		}
		// Each line broken only where a point can't be seen (behind a 3D camera), and drawn
		// thinned: a long path drawn a sample at a time took a view a few milliseconds, at
		// every step of a drag in every view.
		const auto polyline = [ & ]( auto &&pfnPoint, const QPen &pen ) {
			painter.setPen( pen );
			const bool bDashed = pen.style() != Qt::SolidLine;
			QPolygonF run;
			run.reserve( static_cast<qsizetype>( curve.Samples().size() ) );
			for ( const SplineFrame_t &frame : curve.Samples() )
			{
				if ( const auto screen = Project( view, pfnPoint( frame ) ) )
				{
					run << *screen;
					continue;
				}
				DrawCurve( painter, run, bDashed );
				run.clear();
			}
			DrawCurve( painter, run, bDashed );
		};
		// Laying out terrain, the width is the landform's: its edges dashed, no pieces.
		const QPen outline( OUTLINE, 1.5, m_bTerrain ? Qt::DashLine : Qt::SolidLine );
		polyline( []( const SplineFrame_t &frame ) { return Add( frame.m_Position, Scale( frame.m_Right, -0.5 * frame.m_flWidth ) ); }, outline );
		polyline( []( const SplineFrame_t &frame ) { return Add( frame.m_Position, Scale( frame.m_Right, 0.5 * frame.m_flWidth ) ); }, outline );
		if ( !m_bTerrain )
		{
			painter.setPen( outline );
			const auto nPieces = static_cast<std::size_t>( std::max( 1.0, std::round( curve.GetLength() / std::max( 1.0, m_Spline.m_flPieceLength ) ) ) );
			for ( std::size_t k = 0; k <= nPieces; k++ )
			{
				const double flDistance = curve.GetLength() * static_cast<double>( k ) / static_cast<double>( nPieces );
				const auto a = Project( view, curve.PointAt( flDistance, 0.0 ) );
				const auto b = Project( view, curve.PointAt( flDistance, 1.0 ) );
				if ( a && b )
				{
					painter.drawLine( *a, *b );
				}
			}
		}
		polyline( []( const SplineFrame_t &frame ) { return frame.m_Position; }, QPen( MIDDLE, 2.0 ) );
	}
	// The picked point's size: a diamond at the width's edge (and a cave's height's top).
	if ( m_nSelected && *m_nSelected < m_Spline.m_Points.size() )
	{
		const auto diamond = [ & ]( const Point_t &at ) {
			if ( const auto screen = Project( view, at ) )
			{
				constexpr double d = 5.0;
				painter.drawPolygon( QPolygonF{ { screen->x(), screen->y() - d }, { screen->x() + d, screen->y() }, { screen->x(), screen->y() + d }, { screen->x() - d, screen->y() } } );
			}
		};
		painter.setPen( QPen( Qt::black, 1.0 ) );
		painter.setBrush( SIZE_DIAMOND );
		if ( m_Spline.m_Points.size() >= 2 || m_bTerrain )
		{
			diamond( WidthEnd( *m_nSelected ) );
		}
		if ( const auto top = HeightEnd( view, *m_nSelected ) )
		{
			diamond( *top );
		}
		painter.setBrush( Qt::NoBrush );
	}
	// The last picked point's handle: a line through it with a dot at each end, bright when the
	// point has a handle of its own.
	if ( m_nSelected && *m_nSelected < m_Spline.m_Points.size() && m_Spline.m_Points.size() >= 2 )
	{
		const Point_t &position = m_Spline.m_Points[ *m_nSelected ].m_Position;
		const Point_t handle = HandleOf( *m_nSelected );
		const bool bOwn = m_Spline.m_Points[ *m_nSelected ].m_Handle.has_value();
		const QColor colour = bOwn ? QColor( 80, 200, 255 ) : QColor( 80, 200, 255, 120 );
		const auto ahead = Project( view, Add( position, handle ) );
		const auto behind = Project( view, Subtract( position, handle ) );
		painter.setPen( QPen( colour, 1.5 ) );
		if ( ahead && behind )
		{
			painter.drawLine( *behind, *ahead );
		}
		painter.setBrush( colour );
		for ( const auto &end : { ahead, behind } )
		{
			if ( end )
			{
				painter.drawEllipse( *end, 3.5, 3.5 );
			}
		}
		painter.setBrush( Qt::NoBrush );
	}
	for ( std::size_t i = 0; i < m_Spline.m_Points.size(); i++ )
	{
		if ( const auto screen = Project( view, m_Spline.m_Points[ i ].m_Position ) )
		{
			const bool bPicked = m_Picked.contains( i );
			painter.setPen( QPen( Qt::black, 1.0 ) );
			painter.setBrush( bPicked ? QColor( 255, 140, 0 ) : QColor( Qt::white ) );
			painter.drawRect( QRectF( *screen - QPointF( 4, 4 ), QSizeF( 8, 8 ) ) );
			// Numbered as the Terrain Generator's list.
			if ( m_bTerrain )
			{
				painter.setPen( SIZE_DIAMOND );
				painter.drawText( *screen + QPointF( 7, -5 ), QString::number( i + 1 ) );
			}
		}
	}
	if ( m_Modal && m_pModalView == &view )
	{
		const CViewCamera camera = m_Editor.GetBrushEdit().Camera( view );
		for ( const MapGizmoLine_t &line : m_Modal->GetLockLines( camera.m_flFar ) )
		{
			const QColor colour = line.m_nPart == 0 ? mapstyle::AXIS_X : line.m_nPart == 1 ? mapstyle::AXIS_Y
																						   : mapstyle::AXIS_Z;
			painter.setPen( QPen( colour, 1.0 ) );
			if ( auto *p3D = qobject_cast<CMapView3D *>( &view ) )
			{
				if ( const auto projected = p3D->GetSizedCamera().ProjectLine( line.m_From, line.m_To ) )
				{
					painter.drawLine( QPointF( projected->first[ 0 ], projected->first[ 1 ] ), QPointF( projected->second[ 0 ], projected->second[ 1 ] ) );
				}
			}
			else if ( const auto a = Project( view, line.m_From ), b = Project( view, line.m_To ); a && b )
			{
				painter.drawLine( *a, *b );
			}
		}
	}
	painter.restore();
}
