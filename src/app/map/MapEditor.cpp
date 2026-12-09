//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapEditor.h.
//
//===========================================================================//
#include "MapEditor.h"

#include "FoldHeader.h"

#include "LoadingView.h"
#include "MapBrushEdit.h"
#include "map/BrushOperations.h"

#include "kv1/Kv1.h"
#include "SoundPlayer.h"
#include "map/Check.h"
#include "map/VoidFaces.h"
#include "map/Cordon.h"
#include "map/DispEdit.h"
#include "bsp/Stripper.h"
#include "map/MapAutosave.h"
#include "map/Stripper.h"
#include "map/MapToolBars.h"
#include "map/MapReports.h"
#include "map/Write.h"
#include "map/MapGame.h"
#include "map/MapHeightmap.h"
#include "map/MapPhysics.h"
#include "map/MapModelProperties.h"
#include "map/MapSplineTool.h"
#include "map/MapSprinkle.h"
#include "map/MapBuilding.h"
#include "map/MapTerrain.h"
#include "map/Walk.h"
#include "map/MapPropperPanel.h"
#include "map/MapAnimations.h"
#include "map/MapFieldGrid.h"
#include "map/Materials.h"
#include "texture/Vtf.h"
#include "sky/Sky.h"
#include "sound/SoundSchema.h"
#include "vfs/Vfs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <limits>
#include <utility>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QAction>
#include <QCryptographicHash>
#include <QDateTime>
#include <QSettings>
#include <QScrollArea>
#include <QScrollBar>
#include <QCheckBox>
#include <QRegularExpression>
#include <QStringListModel>
#include "MaterialPictures.h"
#include <QSignalBlocker>
#include <QSaveFile>
#include <QPushButton>
#include <QActionGroup>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QApplication>
#include <QInputDialog>
#include <QMenu>
#include <QLabel>
#include <QLocale>
#include <QLockFile>
#include <QFile>
#include <QFrame>
#include <QPainter>
#include <QPainterPath>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolBar>
#include <QToolButton>
#include <QClipboard>
#include <QComboBox>
#include <QSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QCompleter>
#include <QFormLayout>
#include <QGridLayout>
#include <QAbstractSpinBox>
#include <QAbstractItemView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QRandomGenerator>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QDir>
#include <QMessageBox>
#include <QHideEvent>
#include <QShowEvent>
#include <QTimer>
#include <QUndoStack>
#include <QVBoxLayout>

#include "FileDialogs.h"
#include "Preferences.h"
#include "map/MapConstants.h"
#include "map/Compile.h"
#include "map/MapCompileDialog.h"
#include "DebugLog.h"
#include "map/MapFaceEdit.h"
#include "map/MapFilterControl.h"
#include "PanelColumn.h"
#include "TabGroups.h"
#include "ModelBrowser.h"
#include "map/MaterialBrowser.h"
#include "map/MapScreenEffect.h"
#include "map/MapScreenEffectPanel.h"
#include "map/ParticleBrowser.h"
#include "map/MapPanes.h"
#include "map/MapProperties.h"
#include "map/MapRecent.h"
#include "map/MapLighting.h"
#include "map/MapParticles.h"
#include "map/MapFogPanel.h"
#include "map/MapLightingPanel.h"
#include "map/MapVisibility.h"
#include "map/MapCutPanel.h"
#include "map/MapRadar.h"
#include "map/MapResources.h"
#include "map/MapView2D.h"
#include "map/MapView3D.h"
#include "map/Entities.h"
#include "map/Primitives.h"
#include "map/Overlay.h"
#include "map/InstanceEdit.h"
#include "util/Memory.h"

namespace
{

// How often the animation timer ticks: materials' proxies run about twenty times a second,
// particles about sixty, as the game draws them.
constexpr int MATERIAL_FRAME_MS = 50;
constexpr int PARTICLE_FRAME_MS = 16;
constexpr int MODEL_FRAME_MS = 33;
// The side panels' order, which are shown and which folded (CPanelColumn::GetState).
constexpr char SIDE_PANELS_SETTING[] = "maps/sidePanels";
constexpr char WORLD_GRID_SETTING[] = "maps/worldGrid";
constexpr char WORLD_GRID_PLANE_SETTING[] = "maps/worldGridPlane"; // twelve numbers: the origin, then the three axes
// The side's width, as last dragged.
constexpr char SIDE_WIDTH_SETTING[] = "maps/sideWidth";
// Where the side is split between the Filter Control and the panels, as last dragged.
constexpr char SIDE_SPLIT_SETTING[] = "maps/sideSplit";

//-----------------------------------------------------------------------------
// Purpose: A power of two the grid can be, nearest to a map's saved spacing.
//-----------------------------------------------------------------------------
int GridSizeFor( int nSpacing )
{
	int nSize = 1;
	while ( nSize < nSpacing && nSize < mapstyle::GRID_LARGEST )
	{
		nSize *= 2;
	}
	return std::clamp( nSize, mapstyle::GRID_SMALLEST, mapstyle::GRID_LARGEST );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapEditor::CMapEditor( const QString &szPath, bool bFromGame, QWidget *pParent )
	: QWidget( pParent ),
	  m_szPath( szPath ),
	  m_bFromGame( bFromGame )
{
	setObjectName( QStringLiteral( "mapEditor" ) );
	m_pDocument = new CMapDocument( this );
	m_pRenderData = std::make_unique<CMapRenderData>( *m_pDocument );
	m_pVisibility = new CMapVisibility( *this );
	m_pResources = new CMapResources( this );
	m_pRenderData->SetResources( m_pResources );
	connect( m_pResources, &CMapResources::Arrived, this, &CMapEditor::ResourcesArrived );
	connect( m_pResources, &CMapResources::Finished, this, [ this ] {
		unsetCursor();
		m_pRenderData->CompactEntityBoxes();
		if ( m_pProperties && m_pProperties->GetModelProperties().isVisible() )
			RepaintViews();
	} );
	connect( m_pResources, &CMapResources::Finished, this, &CMapEditor::UpdateGameStatus );
	// The models are in: those that play start to.
	connect( m_pResources, &CMapResources::Finished, this, [ this ] {
		if ( IsAnimatingModels() && !m_pAnimationTimer->isActive() )
			m_pAnimationTimer->start();
	} );
	m_pParticles = new CMapParticles( this );
	m_pRenderData->SetParticles( m_pParticles );
	connect( m_pParticles, &CMapParticles::Ready, this, [ this ] {
		m_pProperties->GetModelProperties().SetFiles( m_pParticles->GetFileSystem() );
		m_pAnimations->SetFiles( m_pParticles->GetFileSystem() );
		if ( ( m_pParticles->IsPlaying() || IsAnimatingModels() ) && !m_pAnimationTimer->isActive() )
			m_pAnimationTimer->start();
		RepaintViews();
		UpdateGameStatus();
	} );
	m_pLighting = new CMapLighting( this );
	m_pLightingTimer = new QTimer( this );
	m_pLightingTimer->setSingleShot( true );
	connect( m_pLightingTimer, &QTimer::timeout, this, &CMapEditor::StartLighting );
	connect( m_pLighting, &CMapLighting::Progress, this, &CMapEditor::UpdateGameStatus );
	connect( m_pLighting, &CMapLighting::Baked, this, &CMapEditor::LightingBaked );
	// Bakes made before every material was read guessed what reflects and blocks: lighting
	// preview views draw again, which asks for a bake with them all.
	connect( m_pResources, &CMapResources::Finished, this, [ this ] {
		for ( CMapView *pView : GetViews() )
		{
			if ( auto *p3D = qobject_cast<CMapView3D *>( pView ); p3D && p3D->GetType() == MapViewType_t::MAP_VIEW_TYPE_3D_LIGHTING )
			{
				p3D->Redraw();
			}
		}
	} );
	// Reading textures and models frees as much as it keeps.
	connect( m_pResources, &CMapResources::Finished, this, [] { QTimer::singleShot( 0, QCoreApplication::instance(), [] { vt::ReleaseFreedMemory(); } ); } );
	TakePreferences();
	m_nGizmoChosen = m_nGizmoMode = CPreferences::Instance().GetMapPreferences().m_bGizmoAll ? MapGizmoMode_t::MAP_GIZMO_MODE_ALL : MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE;
	connect( &CPreferences::Instance(), &CPreferences::MapPreferencesChanged, this, &CMapEditor::PreferencesChanged );

	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->setSpacing( 0 );
	BuildToolBars();
	// An autosave newer than the file is offered back here rather than in a box: the map opens
	// either way (also while a session is reopened), and the choice can wait.
	m_pRecoveryBar = new QFrame;
	m_pRecoveryBar->setObjectName( QStringLiteral( "mapRecoveryBar" ) );
	m_pRecoveryBar->setStyleSheet( QStringLiteral( "#mapRecoveryBar { background: rgba(230, 160, 40, 70); border-bottom: 1px solid rgba(230, 160, 40, 160); }" ) );
	{
		auto *pBarLayout = new QHBoxLayout( m_pRecoveryBar );
		pBarLayout->setContentsMargins( 8, 4, 8, 4 );
		m_pRecoveryText = new QLabel;
		m_pRecoveryText->setWordWrap( true );
		auto *pRecover = new QPushButton( tr( "Recover" ) );
		pRecover->setObjectName( QStringLiteral( "mapRecover" ) );
		auto *pDelete = new QPushButton( tr( "Delete Autosave" ) );
		pDelete->setObjectName( QStringLiteral( "mapDeleteAutosave" ) );
		connect( pRecover, &QPushButton::clicked, this, &CMapEditor::RecoverAutosave );
		connect( pDelete, &QPushButton::clicked, this, &CMapEditor::DeleteOfferedAutosave );
		pBarLayout->addWidget( m_pRecoveryText, 1 );
		pBarLayout->addWidget( pRecover );
		pBarLayout->addWidget( pDelete );
	}
	m_pRecoveryBar->hide();
	pLayout->addWidget( m_pRecoveryBar );
	// Proxies (AnimatedTexture, TextureScroll...) move materials as the game does: about twenty
	// times a second, while there are any and a textured 3D view shows them.
	m_pAnimations = std::make_unique<CMapAnimations>();
	m_pAnimationTimer = new QTimer( this );
	m_pAnimationTimer->setObjectName( QStringLiteral( "mapAnimationTimer" ) );
	m_pAnimationTimer->setInterval( MATERIAL_FRAME_MS );
	connect( m_pAnimationTimer, &QTimer::timeout, this, &CMapEditor::AnimateMaterials );
	m_AnimationClock.start();
	m_pAutosaveTimer = new QTimer( this );
	connect( m_pAutosaveTimer, &QTimer::timeout, this, &CMapEditor::Autosave );
	UpdateAutosaveTimer();

	// Hammer's default panes: the camera top left (Textured Shaded), then top, front and side;
	// each pane as it was last left, when that was a view of the same kind (3D or 2D).
	{
		std::array<MapViewType_t, 4> types{ MapViewType_t::MAP_VIEW_TYPE_3D_TEXTURED_SHADED, MapViewType_t::MAP_VIEW_TYPE_TOP, MapViewType_t::MAP_VIEW_TYPE_FRONT, MapViewType_t::MAP_VIEW_TYPE_SIDE };
		const QList<QVariant> saved = QSettings().value( QStringLiteral( "map/paneTypes" ) ).toList();
		for ( std::size_t i = 0; i < types.size() && i < static_cast<std::size_t>( saved.size() ); i++ )
		{
			const int nSaved = saved[ static_cast<qsizetype>( i ) ].toInt();
			if ( nSaved >= 0 && nSaved <= static_cast<int>( MapViewType_t::MAP_VIEW_TYPE_3D_LIGHTING ) && Is2DView( static_cast<MapViewType_t>( nSaved ) ) == Is2DView( types[ i ] ) )
				types[ i ] = static_cast<MapViewType_t>( nSaved );
		}
		m_Panes = {
			new CMapPane( *this, types[ 0 ] ),
			new CMapPane( *this, types[ 1 ] ),
			new CMapPane( *this, types[ 2 ] ),
			new CMapPane( *this, types[ 3 ] ),
		};
	}
	m_pSplitter = new CMapQuadSplitter( m_Panes );
	m_pSplitter->setObjectName( QStringLiteral( "mapPanes" ) );
	m_pLoading = new CLoadingView( m_pSplitter, LoadingLayout_t::LOADING_LAYOUT_PANES );
	m_pLoading->setObjectName( QStringLiteral( "mapLoading" ) );

	// Hammer docks the Filter Control at the side and opens Object Properties as a window of
	// its own. Here the side is laid out as Blender's: the Filter Control on top where its
	// outliner is, and below it a column of panels (Object Properties, New Objects, Texture),
	// any of them shown at once by the tabs down its side, folded, and dragged into an order.
	m_pSidePanel = new QSplitter( Qt::Vertical );
	m_pSidePanel->setObjectName( QStringLiteral( "mapSidePanel" ) );
	m_pSidePanel->setChildrenCollapsible( false );
	m_pFilter = new CMapFilterControl( *m_pDocument );
	// A new cordon starts round the selection, else where the last block was.
	m_pFilter->SetNewBoxSource( [ this ]() -> std::optional<vt::map::Box_t> {
		const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
		return bounds.IsEmpty() ? m_LastBox : bounds;
	} );
	connect( m_pFilter, &CMapFilterControl::CordonEditing, this, [ this ] {
		if ( m_nTool == MapTool_t::MAP_TOOL_CORDON )
		{
			CommitCordon();
		}
	} );
	connect( m_pFilter, &CMapFilterControl::CordonPicked, this, [ this ] {
		m_nCordonPick = m_pFilter->GetPickedCordon();
		m_nCordonBoxPick = m_pFilter->GetPickedBox();
		if ( m_nTool == MapTool_t::MAP_TOOL_CORDON )
		{
			SetNewBox( GetCordonBox() );
		}
	} );
	connect( m_pFilter, &CMapFilterControl::CordonEditWanted, this, [ this ] { SetTool( MapTool_t::MAP_TOOL_CORDON ); } );
	m_pProperties = new CMapProperties( *m_pDocument );
	connect( &m_pProperties->GetModelProperties(), &CMapModelProperties::OpenMaterialRequested, this, &CMapEditor::OpenModelMaterialRequested );
	connect( &m_pProperties->GetModelProperties(), &CMapModelProperties::PreviewChanged, this, [ this ] {
		for ( CMapView *pView : GetViews() )
			if ( auto *p3D = qobject_cast<CMapView3D *>( pView ); p3D && p3D->isVisible() )
				p3D->Redraw();
	} );
	connect( m_pProperties, &CMapProperties::FacePickRequested, this, &CMapEditor::SetFacePickKey );
	connect( m_pProperties, &CMapProperties::FacesHighlighted, this, &CMapEditor::HighlightSides );
	connect( this, &CMapEditor::FacePickChanged, m_pProperties, &CMapProperties::SetFacePickKey );
	m_pFaceEdit = new CMapFaceEdit( *this );
	// Face Edit is the texture tool's: folded under the Texture panel while the tool is on (the
	// panel, and Face Edit with it, can go into a window of its own, as Hammer's sheet is).
	m_pFaceEditHolder = new QWidget;
	m_pFaceEditHolder->setObjectName( QStringLiteral( "mapFaceEditPanel" ) );
	auto *pHolderLayout = new QVBoxLayout( m_pFaceEditHolder );
	pHolderLayout->setContentsMargins( 0, 0, 0, 0 );
	pHolderLayout->addWidget( m_pFaceEdit );
	connect( m_pFaceEdit, &CMapFaceEdit::PaintModeChanged, this, [ this ] {
		for ( CMapView *pView : GetViews() )
		{
			if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
			{
				p3D->UpdateCursor();
			}
		}
		RepaintTools();
	} );
	{
		auto *pBox = new QWidget;
		auto *pBoxLayout = new QVBoxLayout( pBox );
		pBoxLayout->setContentsMargins( 4, 4, 4, 4 );
		auto *pTitle = new QLabel( tr( "Filter Control" ) );
		QFont font = pTitle->font();
		font.setBold( true );
		pTitle->setFont( font );
		pBoxLayout->addWidget( pTitle );
		pBoxLayout->addWidget( m_pFilter, 1 );
		m_pSidePanel->addWidget( pBox );
	}
	m_pPanels = new CPanelColumn;
	m_pPanels->setObjectName( QStringLiteral( "mapPanels" ) );
	// The keys' table and the lights' want room to be of use; they share what the other
	// panels leave.
	m_pProperties->setMinimumHeight( 260 );
	m_pPanels->AddPanel( QStringLiteral( "properties" ), tr( "Object Properties" ), EditorIcon( MapIcon_t::MAP_ICON_PROPERTIES ), m_pProperties, true );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "properties" ) ), MapIcon_t::MAP_ICON_PROPERTIES );
	m_pBrushEdit = new CMapBrushEdit( *this );
	m_pPanels->AddPanel( QStringLiteral( "brushEdit" ), tr( "Brush Edit" ), EditorIcon( MapIcon_t::MAP_ICON_VERTEX ), m_pBrushEdit );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "brushEdit" ) ), MapIcon_t::MAP_ICON_VERTEX );
	m_pPanels->SetAvailable( QStringLiteral( "brushEdit" ), false );
	m_pSprinkle = new CMapSprinklePanel;
	m_pPanels->AddPanel( QStringLiteral( "sprinkle" ), tr( "Sprinkle" ), EditorIcon( MapIcon_t::MAP_ICON_SPRINKLE ), m_pSprinkle );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "sprinkle" ) ), MapIcon_t::MAP_ICON_SPRINKLE );
	m_pPanels->SetAvailable( QStringLiteral( "sprinkle" ), false );
	m_pSplineTool = new CMapSplineTool( *this );
	m_pPanels->AddPanel( QStringLiteral( "spline" ), tr( "Spline" ), EditorIcon( MapIcon_t::MAP_ICON_SPLINE ), m_pSplineTool );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "spline" ) ), MapIcon_t::MAP_ICON_SPLINE );
	m_pPanels->SetAvailable( QStringLiteral( "spline" ), false ); // the spline tool's, there only with it
	m_pPhysicsTool = new CMapPhysicsTool( *this );
	m_pPanels->AddPanel( QStringLiteral( "physics" ), tr( "Physics Simulation" ), EditorIcon( MapIcon_t::MAP_ICON_PHYSICS ), m_pPhysicsTool );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "physics" ) ), MapIcon_t::MAP_ICON_PHYSICS );
	m_pPanels->SetAvailable( QStringLiteral( "physics" ), false );
	// Propper: the selection made into models (Tools > Propper, Ctrl+Shift+P).
	m_pPropper = new CMapPropperPanel( *this );
	m_pPropper->setObjectName( QStringLiteral( "mapPropperPanel" ) );
	m_pPropper->layout()->setContentsMargins( 0, 0, 0, 0 );
	m_pPanels->AddPanel( QStringLiteral( "propper" ), tr( "Propper" ), CTabGroups::IconOf( QCoreApplication::translate( "CTabGroups", "Models" ) ), m_pPropper );
	m_pPanels->SetHiddenByDefault( QStringLiteral( "propper" ) );
	m_pBuilding = new CMapBuildingPanel;
	connect( m_pBuilding, &CMapBuildingPanel::CreateRequested, this, &CMapEditor::CreateBuilding );
	m_pTerrain = new CMapTerrainPanel;
	connect( m_pTerrain, &CMapTerrainPanel::CreateRequested, this, &CMapEditor::CreateTerrain );
	connect( m_pTerrain, &CMapTerrainPanel::SuggestRequested, this, &CMapEditor::SuggestTerrain );
	connect( m_pTerrain, &CMapTerrainPanel::Changed, this, &CMapEditor::AskTerrainLines );
	// Control points moved or chosen show at once; the lines follow from their thread.
	connect( m_pTerrain, &CMapTerrainPanel::Changed, this, [ this ] {
		m_pSplineTool->TerrainChanged();
		if ( GetTerrainControlPoints() )
			RepaintTools();
	} );
	// The spline tool lays the points out; Enter or Escape there comes back to the block tool.
	connect( m_pTerrain, &CMapTerrainPanel::SplineToolRequested, this, [ this ] {
		m_pSplineTool->EditTerrain();
		SetTool( MapTool_t::MAP_TOOL_SPLINE );
	} );
	// Its box typed in moves the block tool's.
	connect( m_pTerrain, &CMapTerrainPanel::BoxEdited, this, [ this ] {
		if ( m_nTool == MapTool_t::MAP_TOOL_BLOCK && m_NewBox && !m_NewBoxPlane )
			SetNewBox( m_pTerrain->GetBox() );
	} );
	m_pTerrain->SetSiteSource( [ this ]( const vt::map::Box_t &box ) { return ProbeTerrainSite( box ); } );
	connect( m_pDocument, &CMapDocument::SceneEdited, m_pTerrain, [ this ] {
		m_pTerrain->ForgetSite();
		// The terrain edited is gone (its making undone): Create makes a new one.
		const vt::map::CScene *pScene = m_pDocument->GetScene();
		if ( m_pTerrain->GetEditingTerrain() != 0 && ( !pScene || !vt::map::FindTerrain( pScene->m_Map, m_pTerrain->GetEditingTerrain() ) ) )
			m_pTerrain->StopEditing();
	} );
	m_pTerrainLinesTimer = new QTimer( this );
	m_pTerrainLinesTimer->setSingleShot( true );
	m_pTerrainLinesTimer->setInterval( 30 );
	connect( m_pTerrainLinesTimer, &QTimer::timeout, this, &CMapEditor::UpdateTerrainLines );
	m_pTerrainLinesJobs = new CTerrainJobs( this );
	m_pWorldProperties = new CMapProperties( *m_pDocument );
	m_pWorldProperties->setObjectName( QStringLiteral( "mapWorldProperties" ) );
	m_pWorldProperties->SetWorld( true );
	// Browse beside sound, particle, model, sprite and material keys.
	for ( CMapProperties *pSheet : { m_pProperties, m_pWorldProperties } )
	{
		pSheet->SetNameSource( [ this ]( const std::string &szType ) { return KeyNames( szType ); } );
		pSheet->SetSoundPreview( [ this ]( const QString &szName, std::optional<double> pitch, std::optional<double> volume ) { PlayPropertySound( szName, pitch, volume ); }, [ this ] { StopPropertySound(); } );
		pSheet->SetOpener( [ this ]( MapAsset_t nAsset, const QString &szValue ) { OpenKeyAsset( nAsset, szValue ); } );
		pSheet->SetPicker( [ this ]( const std::string &szType, const QString &szCurrent ) -> std::optional<QString> {
			if ( szType == "particlesystem" )
				return CParticleBrowser::Pick( this, *m_pParticles, szCurrent, [ this ]( const QString &szSystem ) { OpenKeyAsset( MapAsset_t::MAP_ASSET_PARTICLE, szSystem ); } );
			const std::optional<vt::vfs::CGameInfo> &game = m_pDocument->GetGame();
			if ( !game )
				return std::nullopt;
			if ( szType == "studio" )
			{
				std::optional<QString> picked = CModelBrowser::Pick( this, *game, szCurrent, [ this ]( const QString &szModel ) { OpenKeyAsset( MapAsset_t::MAP_ASSET_MODEL, szModel ); } );
				if ( picked )
					m_pRecent->AddModel( *picked );
				return picked;
			}
			QStringList used;
			for ( const std::string &szMaterial : m_pDocument->GetScene() ? m_pDocument->GetScene()->m_Materials : std::vector<std::string>{} )
				used << QString::fromStdString( szMaterial );
			if ( szType == "sprite" )
				return CMaterialBrowser::PickSprite( this, *game, used, szCurrent );
			return CMaterialBrowser::Pick( this, *game, used, szCurrent );
		} );
	}
	m_pPanels->AddPanel( QStringLiteral( "mapProperties" ), tr( "Map Properties" ), EditorIcon( MapIcon_t::MAP_ICON_MAP_PROPERTIES ), m_pWorldProperties );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "mapProperties" ) ), MapIcon_t::MAP_ICON_MAP_PROPERTIES );
	m_pPanels->SetHiddenByDefault( QStringLiteral( "mapProperties" ) );
	m_pPanels->SetPinned( QStringLiteral( "mapProperties" ) ); // its tab apart, at the top
	// The world's sheet follows edits only while it shows.
	connect( m_pDocument, &CMapDocument::SceneEdited, m_pWorldProperties, [ this ] {
		if ( m_pWorldProperties->isVisible() )
			m_pDocument->MeasureEditListener( tr( "Map Properties" ), [ this ] { m_pWorldProperties->Refresh(); } );
	} );
	{
		// New Objects with a toggle on top: a primitive, a building or terrain is what Enter
		// makes of the block tool's box (Verd 2026-12-09: Enter made a block when he meant the
		// terrain he was looking at), and only the chosen kind's settings show.
		auto *pNewObjects = new QWidget;
		auto *pNewLayout = new QVBoxLayout( pNewObjects );
		pNewLayout->setContentsMargins( 0, 0, 0, 0 );
		auto *pKinds = new QHBoxLayout;
		pKinds->setSpacing( 0 );
		m_pNewObjectKinds = new QButtonGroup( this );
		m_pNewObjectKinds->setExclusive( true );
		const auto kindButton = [ & ]( NewObjectKind_t nKind, const QString &szText, const char *pszName, const QString &szTip ) {
			auto *pButton = new QToolButton;
			pButton->setText( szText );
			pButton->setObjectName( QString::fromLatin1( pszName ) );
			pButton->setToolTip( szTip );
			pButton->setCheckable( true );
			pButton->setAutoRaise( false );
			pButton->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
			m_pNewObjectKinds->addButton( pButton, static_cast<int>( nKind ) );
			pKinds->addWidget( pButton );
		};
		kindButton( NewObjectKind_t::NEW_OBJECT_KIND_PRIMITIVE, tr( "Primitive" ), "mapNewKindPrimitive", tr( "Enter makes the block tool's box a block, wedge, cylinder, spike, sphere or torus" ) );
		kindButton( NewObjectKind_t::NEW_OBJECT_KIND_BUILDING, tr( "Building" ), "mapNewKindBuilding", tr( "Enter makes the Building Generator's rooms, corridors or stairs in the block tool's box (Tools > Building Generator)" ) );
		kindButton( NewObjectKind_t::NEW_OBJECT_KIND_TERRAIN, tr( "Terrain" ), "mapNewKindTerrain", tr( "Enter makes the Terrain Generator's ground in the block tool's box, as displacements (Tools > Terrain Generator)" ) );
		pNewLayout->addLayout( pKinds );
		pNewLayout->addWidget( BuildNewObjects() );
		pNewLayout->addWidget( m_pBuilding );
		pNewLayout->addWidget( m_pTerrain );
		pNewLayout->addStretch();
		connect( m_pNewObjectKinds, &QButtonGroup::idClicked, this, [ this ]( int nId ) { SetNewObjectKind( static_cast<NewObjectKind_t>( nId ) ); } );
		const int nSaved = QSettings().value( QStringLiteral( "map/newObjectsKind" ), 0 ).toInt();
		SetNewObjectKind( nSaved >= 0 && nSaved <= 2 ? static_cast<NewObjectKind_t>( nSaved ) : NewObjectKind_t::NEW_OBJECT_KIND_PRIMITIVE );
		m_pPanels->AddPanel( QStringLiteral( "newObjects" ), tr( "New Objects" ), EditorIcon( MapIcon_t::MAP_ICON_BLOCK ), pNewObjects );
		TagIcon( m_pPanels->GetTab( QStringLiteral( "newObjects" ) ), MapIcon_t::MAP_ICON_BLOCK );
	}
	m_pPanels->AddPanel( QStringLiteral( "texture" ), tr( "Texture" ), EditorIcon( MapIcon_t::MAP_ICON_MATERIAL ), BuildTexturePanel() );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "texture" ) ), MapIcon_t::MAP_ICON_MATERIAL );
	// What was used lately, a click away: the side's spare height goes to its lists.
	m_pRecent = new CMapRecentPanel;
	m_pPanels->AddPanel( QStringLiteral( "recent" ), tr( "Recent" ), EditorIcon( MapIcon_t::MAP_ICON_RECENT ), m_pRecent, true );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "recent" ) ), MapIcon_t::MAP_ICON_RECENT );
	connect( m_pRecent, &CMapRecentPanel::TexturePicked, this, &CMapEditor::SetCurrentMaterial );
	connect( m_pRecent, &CMapRecentPanel::ClassPicked, this, [ this ]( const QString &szClass ) {
		m_pObjectCategory->setCurrentIndex( 0 );
		m_pEntityClass->setCurrentText( szClass );
		emit StatusMessage( tr( "The entity tool places %1" ).arg( szClass ) );
	} );
	connect( m_pRecent, &CMapRecentPanel::ModelPicked, this, &CMapEditor::ApplyModel );
	auto *pLighting = new CMapLightingPanel( *this );
	pLighting->setObjectName( QStringLiteral( "mapLightingPanel" ) );
	pLighting->layout()->setContentsMargins( 0, 0, 0, 0 );
	pLighting->setMinimumHeight( 320 );
	m_pPanels->AddPanel( QStringLiteral( "lighting" ), tr( "Lighting" ), EditorIcon( MapIcon_t::MAP_ICON_LIGHT ), pLighting, true );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "lighting" ) ), MapIcon_t::MAP_ICON_LIGHT );
	m_pPanels->SetMenu( QStringLiteral( "lighting" ), [ pLighting ]( QMenu &menu ) { menu.addAction( tr( "Reset to Default" ), pLighting, &CMapLightingPanel::ResetToDefault ); } );
	auto *pVisibility = new CMapVisibilityPanel( *this );
	pVisibility->setObjectName( QStringLiteral( "mapVisibilityPanel" ) );
	pVisibility->layout()->setContentsMargins( 0, 0, 0, 0 );
	m_pPanels->AddPanel( QStringLiteral( "visibility" ), tr( "Visibility" ), EditorIcon( MapIcon_t::MAP_ICON_PORTAL_CULL ), pVisibility );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "visibility" ) ), MapIcon_t::MAP_ICON_PORTAL_CULL );
	m_pPanels->SetHiddenByDefault( QStringLiteral( "visibility" ) );
	// What the 2D views keep between two heights (or places across): one storey's wireframe.
	auto *pCut = new CMapCutPanel( *this );
	pCut->setObjectName( QStringLiteral( "mapCutPanel" ) );
	pCut->layout()->setContentsMargins( 0, 0, 0, 0 );
	m_pPanels->AddPanel( QStringLiteral( "cut2D" ), tr( "2D Cut" ), EditorIcon( MapIcon_t::MAP_ICON_CLIP ), pCut );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "cut2D" ) ), MapIcon_t::MAP_ICON_CLIP );
	auto *pFog = new CMapFogPanel( *this );
	pFog->setObjectName( QStringLiteral( "mapFogPanel" ) );
	pFog->layout()->setContentsMargins( 0, 0, 0, 0 );
	m_pPanels->AddPanel( QStringLiteral( "fog" ), tr( "Fog" ), EditorIcon( MapIcon_t::MAP_ICON_FOG ), pFog );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "fog" ) ), MapIcon_t::MAP_ICON_FOG );
	auto *pScreenEffect = new CMapScreenEffectPanel( *this );
	pScreenEffect->setObjectName( QStringLiteral( "mapScreenEffectPanel" ) );
	pScreenEffect->layout()->setContentsMargins( 0, 0, 0, 0 );
	m_pPanels->AddPanel( QStringLiteral( "screenEffect" ), tr( "Screenspace Shaders" ), EditorIcon( MapIcon_t::MAP_ICON_SCREEN_EFFECT ), pScreenEffect );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "screenEffect" ) ), MapIcon_t::MAP_ICON_SCREEN_EFFECT );
	m_pGameLog = new CMapGameLogPanel( this );
	m_pPanels->AddPanel( QStringLiteral( "gameLog" ), tr( "Game Log" ), EditorIcon( MapIcon_t::MAP_ICON_SCRIPT ), m_pGameLog, true );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "gameLog" ) ), MapIcon_t::MAP_ICON_SCRIPT );
	m_pPanels->SetHiddenByDefault( QStringLiteral( "gameLog" ) );
	m_pCheck = new CMapCheckPanel( *this );
	m_pPanels->AddPanel( QStringLiteral( "problems" ), tr( "Check for Problems" ), EditorIcon( MapIcon_t::MAP_ICON_PROBLEMS ), m_pCheck, true );
	TagIcon( m_pPanels->GetTab( QStringLiteral( "problems" ) ), MapIcon_t::MAP_ICON_PROBLEMS );
	m_pPanels->SetHiddenByDefault( QStringLiteral( "problems" ) );
	// The tab shows how many errors the last check found (or warnings, when there are none).
	connect( m_pCheck, &CMapCheckPanel::CountsChanged, this, [ this ]( int nErrors, int nWarnings ) {
		m_nProblemErrors = nErrors;
		m_nProblemWarnings = nWarnings;
		UpdateProblemsTab();
	} );
	// In their own windows, Object Properties and Map Properties are Hammer's dialogs: away
	// until a command (Alt+Enter, right-click > Properties, a double-click) asks for them.
	m_pPanels->SetOnDemand( QStringLiteral( "properties" ) );
	m_pPanels->SetOnDemand( QStringLiteral( "mapProperties" ) );
	// Lighting, Fog and the 2D Cut start folded: their headers are there, their settings out of the way until wanted.
	m_pPanels->SetState( QSettings{}.value( QLatin1String( SIDE_PANELS_SETTING ), QVariantMap{ { QStringLiteral( "folded" ), QStringList{ QStringLiteral( "lighting" ), QStringLiteral( "cut2D" ), QStringLiteral( "fog" ), QStringLiteral( "screenEffect" ) } } } ).toMap() );
	m_pPanels->SetOnePanel( CPreferences::Instance().GetMapPreferences().m_bOnePanel );
	PlaceFaceEdit();
	connect( m_pPanels, &CPanelColumn::StateChanged, this, [ this ] { QSettings{}.setValue( QLatin1String( SIDE_PANELS_SETTING ), m_pPanels->GetState() ); if ( !m_bApplyingSideState ) { m_SideState = GetSideState(); emit SideStateChanged(); } } );
	m_pSidePanel->addWidget( m_pPanels );
	m_pSidePanel->setStretchFactor( 0, 1 );
	m_pSidePanel->setStretchFactor( 1, 3 );
	if ( const QByteArray split = QSettings{}.value( QLatin1String( SIDE_SPLIT_SETTING ) ).toByteArray(); !split.isEmpty() )
		m_pSidePanel->restoreState( split );
	connect( m_pSidePanel, &QSplitter::splitterMoved, this, [ this ] { QSettings{}.setValue( QLatin1String( SIDE_SPLIT_SETTING ), m_pSidePanel->saveState() ); if ( !m_bApplyingSideState ) { m_SideState = GetSideState(); emit SideStateChanged(); } } );

	auto *pMiddle = new QSplitter( Qt::Horizontal );
	pMiddle->addWidget( m_pSplitter );
	pMiddle->addWidget( m_pSidePanel );
	pMiddle->setStretchFactor( 0, 1 );
	pMiddle->setStretchFactor( 1, 0 );
	// The side as wide as it was last left (dragged), else as narrow as its panels allow.
	const int nSideWidth = QSettings{}.value( QLatin1String( SIDE_WIDTH_SETTING ), 0 ).toInt();
	pMiddle->setSizes( { 1000, std::max( nSideWidth, m_pSidePanel->minimumSizeHint().width() ) } );
	connect( pMiddle, &QSplitter::splitterMoved, this, [ this, pMiddle ] {
		if ( const QList<int> sizes = pMiddle->sizes(); sizes.size() == 2 && sizes[ 1 ] > 0 )
			QSettings{}.setValue( QLatin1String( SIDE_WIDTH_SETTING ), sizes[ 1 ] );
		if ( !m_bApplyingSideState )
		{
			m_SideState = GetSideState();
			emit SideStateChanged();
		}
	} );

	connect( m_pPanels->findChild<QScrollArea *>()->verticalScrollBar(), &QScrollBar::valueChanged, this, [ this ] {
		if ( !m_bApplyingSideState && isVisible() )
		{
			m_SideState = GetSideState();
			emit SideStateChanged();
		}
	} );

	m_pTools = new QActionGroup( this );
	const struct
	{
		MapTool_t m_nTool;
		MapIcon_t m_nIcon;
		QString m_szName;
		MapAction_t m_nKey;
	} tools[] = {
		{ MapTool_t::MAP_TOOL_SELECT, MapIcon_t::MAP_ICON_SELECT, tr( "Selection Tool" ), MapAction_t::MAP_ACTION_TOOL_SELECT },
		{ MapTool_t::MAP_TOOL_MAGNIFY, MapIcon_t::MAP_ICON_MAGNIFY, tr( "Magnify" ), MapAction_t::MAP_ACTION_TOOL_MAGNIFY },
		{ MapTool_t::MAP_TOOL_CAMERA, MapIcon_t::MAP_ICON_CAMERA, tr( "Camera" ), MapAction_t::MAP_ACTION_TOOL_CAMERA },
		{ MapTool_t::MAP_TOOL_ENTITY, MapIcon_t::MAP_ICON_ENTITY, tr( "Entity Tool" ), MapAction_t::MAP_ACTION_TOOL_ENTITY },
		{ MapTool_t::MAP_TOOL_POLYGON, MapIcon_t::MAP_ICON_POLYGON, tr( "Polygon Tool" ), MapAction_t::MAP_ACTION_TOOL_POLYGON },
		{ MapTool_t::MAP_TOOL_SPLINE, MapIcon_t::MAP_ICON_SPLINE, tr( "Spline Tool" ), MapAction_t::MAP_ACTION_TOOL_SPLINE },
		{ MapTool_t::MAP_TOOL_PHYSICS, MapIcon_t::MAP_ICON_PHYSICS, tr( "Physics Tool" ), MapAction_t::MAP_ACTION_TOOL_PHYSICS },
		{ MapTool_t::MAP_TOOL_BLOCK, MapIcon_t::MAP_ICON_BLOCK, tr( "Block Tool" ), MapAction_t::MAP_ACTION_TOOL_BLOCK },
		{ MapTool_t::MAP_TOOL_TEXTURE, MapIcon_t::MAP_ICON_TEXTURE, tr( "Texture Application" ), MapAction_t::MAP_ACTION_TOOL_TEXTURE },
		{ MapTool_t::MAP_TOOL_OVERLAY, MapIcon_t::MAP_ICON_OVERLAY, tr( "Overlay Tool" ), MapAction_t::MAP_ACTION_TOOL_OVERLAY },
		{ MapTool_t::MAP_TOOL_DECAL, MapIcon_t::MAP_ICON_DECAL, tr( "Apply Decals" ), MapAction_t::MAP_ACTION_TOOL_DECAL },
		{ MapTool_t::MAP_TOOL_CLIP, MapIcon_t::MAP_ICON_CLIP, tr( "Clipping Tool" ), MapAction_t::MAP_ACTION_TOOL_CLIP },
		{ MapTool_t::MAP_TOOL_VERTEX, MapIcon_t::MAP_ICON_VERTEX, tr( "Vertex Tool" ), MapAction_t::MAP_ACTION_TOOL_VERTEX },
		{ MapTool_t::MAP_TOOL_SPRINKLE, MapIcon_t::MAP_ICON_SPRINKLE, tr( "Sprinkle Tool" ), MapAction_t::MAP_ACTION_TOOL_SPRINKLE },
		{ MapTool_t::MAP_TOOL_CORDON, MapIcon_t::MAP_ICON_CORDON, tr( "Edit Cordon Bounds" ), MapAction_t::MAP_ACTION_TOOL_CORDON },
	};
	MapToolBarSpec_t toolSpec{ QStringLiteral( "mapTools" ), tr( "Tools" ), Qt::LeftToolBarArea, {} };
	for ( const auto &tool : tools )
	{
		auto *pAction = new QAction( tool.m_szName, this );
		TagIcon( pAction, tool.m_nIcon );
		pAction->setCheckable( true );
		pAction->setChecked( tool.m_nTool == m_nTool );
		SetKeyTip( pAction, tool.m_szName, tool.m_nKey );
		pAction->setData( static_cast<int>( tool.m_nTool ) );
		pAction->setObjectName( QStringLiteral( "mapTool%1" ).arg( static_cast<int>( tool.m_nTool ) ) );
		m_pTools->addAction( pAction );
		m_ToolBarActions.append( pAction );
		toolSpec.m_Actions.append( pAction->objectName() );
	}
	connect( m_pTools, &QActionGroup::triggered, this, [ this ]( QAction *pAction ) { SetTool( static_cast<MapTool_t>( pAction->data().toInt() ) ); } );
	m_ToolBarSpecs.insert( m_ToolBarSpecs.begin(), toolSpec );
	m_pToolHost = new CMapToolHost( std::move( m_ToolBarSpecs ), m_ToolBarActions );
	m_ToolBarSpecs.clear();
	if ( auto *pBar = m_pToolHost->GetBar( QStringLiteral( "mapTools" ) ) )
	{
		// Edit Mode's tools: the whole section shows only while Brush Edit is the tool (SetTool).
		QAction *pSectionGap = pBar->addSeparator();
		pSectionGap->setProperty( "mapToolSection", true );
		pSectionGap->setVisible( false );
		// Each button with what says it is on (none: a button that acts once).
		QList<QPair<QAction *, std::function<bool()>>> brushActions;
		auto add = [ & ]( MapIcon_t nIcon, const QString &szName, const std::function<void()> &pfnAction, std::function<bool()> pfnChecked, MapAction_t nKey = MapAction_t::MAP_ACTION_COUNT ) {
			const int nIndex = brushActions.size();
			auto *pAction = new QAction( szName, this );
			TagIcon( pAction, nIcon );
			pAction->setProperty( "brushEditAction", true );
			pAction->setProperty( "mapToolSection", true );
			pAction->setVisible( false );
			SetKeyTip( pAction, szName, nKey );
			pAction->setCheckable( static_cast<bool>( pfnChecked ) );
			pAction->setObjectName( QStringLiteral( "brushToolAction%1" ).arg( nIndex ) );
			brushActions.append( { pAction, std::move( pfnChecked ) } );
			// Buttons of the bar's own, under the tools: a bar too short for them all puts the
			// rest behind its arrow.
			pBar->addAction( pAction );
			connect( pAction, &QAction::triggered, this, [ this, pfnAction ] {if(GetTool()!=MapTool_t::MAP_TOOL_BRUSH_EDIT)SetTool(MapTool_t::MAP_TOOL_BRUSH_EDIT);pfnAction(); } );
		};
		const auto operation = [ this ]( int nOperation ) { return [ this, nOperation ] { return m_pBrushEdit->GetOperation() == nOperation; }; };
		const auto model = [ & ]( MapIcon_t nIcon, int nOperation, MapAction_t nKey = MapAction_t::MAP_ACTION_COUNT ) { add( nIcon, CMapBrushEdit::OperationName( nOperation ), [ this, nOperation ] { m_pBrushEdit->ApplyOperation( nOperation ); }, operation( nOperation ), nKey ); };
		// Move, Rotate and Scale are the 3D Gizmo bar's (and G, R, E), which start Brush Edit's
		// own while it is on.
		add( MapIcon_t::MAP_ICON_BRUSH_SPLIT, tr( "Split Face" ), [ this ] { m_pBrushEdit->ApplyOperation( 0 ); }, operation( 0 ), MapAction_t::MAP_ACTION_BRUSH_SPLIT_FACE );
		add( MapIcon_t::MAP_ICON_BRUSH_INSET, tr( "Inset" ), [ this ] { m_pBrushEdit->ApplyOperation( 1 ); }, operation( 1 ), MapAction_t::MAP_ACTION_BRUSH_INSET );
		// One Cut Ring: its axis is the panel's Cut Ring section.
		add( MapIcon_t::MAP_ICON_BRUSH_RING, tr( "Cut Ring" ), [ this ] { m_pBrushEdit->ApplyCutRing(); }, [ this ] { return m_pBrushEdit->GetOperation() >= 2 && m_pBrushEdit->GetOperation() <= 4; } );
		// Merge Vertices as the panel's Merge Vertices section says.
		add( MapIcon_t::MAP_ICON_VERTEX_MERGE, tr( "Merge Vertices" ), [ this ] { m_pBrushEdit->MergeVerticesAsSet(); }, {} );
		add( MapIcon_t::MAP_ICON_MODEL_EXTRUDE, tr( "Extrude" ), [ this ] { m_pBrushEdit->ApplyOperation( 5 ); }, operation( 5 ), MapAction_t::MAP_ACTION_BRUSH_EXTRUDE );
		model( MapIcon_t::MAP_ICON_MODEL_BEVEL, 6, MapAction_t::MAP_ACTION_BRUSH_BEVEL );
		model( MapIcon_t::MAP_ICON_MODEL_LOOP, 7, MapAction_t::MAP_ACTION_BRUSH_LOOP_CUT );
		add( MapIcon_t::MAP_ICON_MODEL_KNIFE, tr( "Knife" ), [ this ] { m_pBrushEdit->ApplyOperation( 8 ); }, operation( 8 ), MapAction_t::MAP_ACTION_BRUSH_KNIFE );
		model( MapIcon_t::MAP_ICON_MODEL_DISSOLVE, 9 );
		model( MapIcon_t::MAP_ICON_MODEL_HULL, 10 );
		model( MapIcon_t::MAP_ICON_MODEL_INTERSECT, 11 );
		model( MapIcon_t::MAP_ICON_MODEL_BRIDGE, 12 );
		model( MapIcon_t::MAP_ICON_MODEL_MIRROR, 13 );
		model( MapIcon_t::MAP_ICON_MODEL_ARRAY, 14 );
		model( MapIcon_t::MAP_ICON_MODEL_SPIN, 15 );
		model( MapIcon_t::MAP_ICON_MODEL_FLATTEN, 16 );
		model( MapIcon_t::MAP_ICON_MODEL_ALIGN_FACE, 17 );
		connect( m_pBrushEdit, &CMapBrushEdit::ToolChanged, this, [ brushActions ] {
			for ( const auto &[ pAction, pfnChecked ] : brushActions )
				if ( pfnChecked )
					pAction->setChecked( pfnChecked() );
		} );
	}
	auto *pModeBar = new QWidget;
	pModeBar->setObjectName( QStringLiteral( "brushModeBar" ) );
	auto *pModes = new QHBoxLayout( pModeBar );
	pModes->setContentsMargins( 4, 2, 4, 2 );
	pModes->setSpacing( 2 );
	auto *pMode = new QComboBox( pModeBar );
	pMode->setObjectName( QStringLiteral( "brushEditingMode" ) );
	pMode->addItems( { tr( "Brush Mode" ), tr( "Edit Mode" ) } );
	pMode->setToolTip( tr( "Select whole brushes or edit their parts" ) );
	pModes->addWidget( pMode );
	QList<QToolButton *> partButtons;
	const MapIcon_t partIcons[]{ MapIcon_t::MAP_ICON_VERTEX, MapIcon_t::MAP_ICON_BRUSH_EDGE, MapIcon_t::MAP_ICON_BRUSH_FACE };
	const QStringList partNames{ tr( "Vertices" ), tr( "Edges" ), tr( "Faces" ) };
	for ( int i = 0; i < 3; ++i )
	{
		auto *pButton = new QToolButton( pModeBar );
		pButton->setObjectName( QStringLiteral( "brushPartButton%1" ).arg( i + 1 ) );
		TagIcon( pButton, partIcons[ i ] );
		pButton->setIconSize( QSize( 24, 24 ) );
		pButton->setToolTip( partNames[ i ] );
		pButton->setCheckable( true );
		pButton->setAutoRaise( true );
		pModes->addWidget( pButton );
		partButtons.append( pButton );
		connect( pButton, &QToolButton::clicked, this, [ this, i ] {SetTool(MapTool_t::MAP_TOOL_BRUSH_EDIT);m_pBrushEdit->SetMode(i+1); } );
	}
	pModes->addStretch();
	connect( pMode, &QComboBox::currentIndexChanged, this, [ this ]( int nMode ) { SetTool( nMode ? MapTool_t::MAP_TOOL_BRUSH_EDIT : MapTool_t::MAP_TOOL_SELECT ); } );
	auto syncMode = [ this, pMode, partButtons ] {
		const bool bEdit = GetTool() == MapTool_t::MAP_TOOL_BRUSH_EDIT;
		const QSignalBlocker blocker( pMode );
		pMode->setCurrentIndex( bEdit ? 1 : 0 );
		for ( int i = 0; i < partButtons.size(); ++i )
			partButtons[ i ]->setChecked( bEdit && m_pBrushEdit->GetMode() == i + 1 );
	};
	connect( m_pBrushEdit, &CMapBrushEdit::ToolChanged, this, syncMode );
	syncMode();
	if ( auto *pSelectBar = m_pToolHost->GetBar( QStringLiteral( "mapSelectBar" ) ) )
	{
		auto *pModeAction = pSelectBar->insertWidget( pSelectBar->actions().isEmpty() ? nullptr : pSelectBar->actions().front(), pModeBar );
		pModeAction->setProperty( "mapToolPrefix", true );
	}
	m_pToolHost->setCentralWidget( pMiddle );
	pLayout->addWidget( m_pToolHost, 1 );

	// Hammer's status bar: what is selected, its size, the cursor, the zoom, the grid.
	auto *pStatus = new QWidget;
	pStatus->setObjectName( QStringLiteral( "mapStatus" ) );
	auto *pStatusLayout = new QHBoxLayout( pStatus );
	pStatusLayout->setContentsMargins( 6, 2, 6, 2 );
	auto label = [ & ]( const char *pszName, int nMinimum ) {
		auto *pLabel = new QLabel;
		pLabel->setObjectName( QString::fromLatin1( pszName ) );
		pLabel->setMinimumWidth( nMinimum );
		pLabel->setFrameShape( QFrame::StyledPanel );
		pLabel->setContentsMargins( 4, 0, 4, 0 );
		return pLabel;
	};
	m_pStatusSelection = label( "mapStatusSelection", 200 );
	m_pStatusSize = label( "mapStatusSize", 140 );
	m_pStatusCursor = label( "mapStatusCursor", 120 );
	m_pStatusZoom = label( "mapStatusZoom", 90 );
	m_pStatusGrid = label( "mapStatusGrid", 160 );
	m_pStatusGame = label( "mapStatusGame", 0 );
	// The two that stretch share what room is left and cut their text short rather than widen
	// the window past the screen; their tool tips hold all of it.
	m_pStatusSelection->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	m_pStatusGame->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	pStatusLayout->addWidget( m_pStatusSelection, 1 );
	pStatusLayout->addWidget( m_pStatusGame, 1 );
	pStatusLayout->addWidget( m_pStatusSize );
	pStatusLayout->addWidget( m_pStatusCursor );
	pStatusLayout->addWidget( m_pStatusZoom );
	pStatusLayout->addWidget( m_pStatusGrid );
	pLayout->addWidget( pStatus );

	connect( m_pDocument, &CMapDocument::LoadProgress, this, [ this ]( int nPercent, const QString &szStage ) {
		m_pLoading->SetProgress( tr( "Reading the map… %1% (%2)" ).arg( nPercent ).arg( szStage ), nPercent );
	} );
	connect( m_pDocument, &CMapDocument::Loaded, this, &CMapEditor::Loaded );
	// A map (or an edit) with renderfx that move keeps the views drawing as time goes on.
	const auto startFx = [ this ] {
		if ( m_pRenderData->HasRenderFx() && !m_pAnimationTimer->isActive() )
			m_pAnimationTimer->start();
	};
	connect( m_pDocument, &CMapDocument::Loaded, this, startFx );
	connect( m_pDocument, &CMapDocument::SceneEdited, this, startFx );
	connect( m_pDocument, &CMapDocument::LoadFailed, this, [ this ]( const QString &szError ) {
		m_pLoading->Fail( tr( "This map can't be read:\n%1" ).arg( szError ) );
	} );
	auto repaint = [ this ] {
		RepaintViews();
		UpdateStatus();
	};
	connect( m_pDocument, &CMapDocument::SelectionChanged, this, [ this, repaint ] {
		// Something else selected: the pivot goes back to the centre.
		if ( m_Pivot && m_PivotSelection != m_pDocument->GetSelection() )
		{
			m_Pivot.reset();
			m_PivotSelection.clear();
		}
		FollowSelectionWithProperties();
		repaint();
	} );
	connect( m_pDocument, &CMapDocument::VisibilityChanged, this, repaint );
	connect( m_pDocument, &CMapDocument::SceneEdited, this, [ this ]( const std::vector<std::uint32_t> &changed ) { m_pDocument->MeasureEditListener( tr( "Editor and views" ), [ & ] { SceneEdited( changed ); } ); } );
	connect( m_pDocument, &CMapDocument::ScenePreviewed, this, [ this ]( const std::vector<std::uint32_t> &changed ) {
		for ( CMapView *pView : GetViews() )
		{
			if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
			{
				p2D->ObjectsChanged( changed );
			}
			else if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
			{
				p3D->Redraw();
			}
		}
	} );
	connect( m_pDocument, &CMapDocument::CamerasChanged, this, [ this ] {
		SyncMapCameras();
		RepaintTools();
	} );
	connect( m_pDocument, &CMapDocument::ModifiedChanged, this, &CMapEditor::TitleChanged );
	connect( m_pDocument, &CMapDocument::PointfileChanged, this, &CMapEditor::RepaintTools );
	connect( m_pDocument, &CMapDocument::PortalsChanged, this, &CMapEditor::RepaintTools );
	UpdateStatus();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapEditor::~CMapEditor()
{
	StopWork();
	// The tab only goes once its changes were saved or let go (ConfirmClose); a crash never gets
	// here, which leaves the autosave for the next start.
	RemoveAutosave();
	// The views first, while everything they report to is still here.
	delete m_pSplitter;
	m_pSplitter = nullptr;
	m_Panes = {};
	m_pActiveView = nullptr;
	// Once the map itself is gone (with the tab's children, after this), the memory it took goes
	// back to the system rather than staying with the process.
	QTimer::singleShot( 0, QCoreApplication::instance(), [] { vt::ReleaseFreedMemory(); } );
}

//-----------------------------------------------------------------------------
// Purpose: Every view drawn again (what they show of the map's state changed).
//-----------------------------------------------------------------------------
void CMapEditor::RepaintViews()
{
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->Redraw();
		}
		pView->update();
	}
}

//-----------------------------------------------------------------------------
// Purpose: The tools' box or marker moved: the 3D views draw only what goes over the picture.
//-----------------------------------------------------------------------------
void CMapEditor::RepaintTools()
{
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->RedrawLabels();
		}
		else
		{
			pView->update();
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's New Objects and current texture, together: the class the entity tool places
//          and the material new blocks get.
//-----------------------------------------------------------------------------
QWidget *CMapEditor::BuildNewObjects()
{
	auto *pBox = new QWidget;
	auto *pForm = new CFieldGrid( pBox );
	pForm->setContentsMargins( 0, 0, 0, 0 );
	m_pEntityClass = new QComboBox;
	m_pEntityClass->setObjectName( QStringLiteral( "mapNewEntityClass" ) );
	m_pEntityClass->setEditable( true );
	m_pEntityClass->setInsertPolicy( QComboBox::NoInsert );
	SetKeyTip( m_pEntityClass, tr( "The class the entity tool places" ), MapAction_t::MAP_ACTION_TOOL_ENTITY );
	m_pEntityClass->addItem( QString::fromStdString( m_pDocument->GetDefaults().m_szPointEntity ) );
	m_pObjectCategory = new QComboBox;
	m_pObjectCategory->setObjectName( QStringLiteral( "mapNewObjectCategory" ) );
	m_pObjectCategory->addItems( { tr( "Entities" ), tr( "Prefabs" ) } );
	m_pPrefabLibrary = new QComboBox;
	m_pPrefabLibrary->setObjectName( QStringLiteral( "mapPrefabLibrary" ) );
	m_pPrefabObjects = new QComboBox;
	m_pPrefabObjects->setObjectName( QStringLiteral( "mapPrefabObjects" ) );
	m_pObjectChoices = new QStackedWidget;
	m_pObjectChoices->addWidget( m_pEntityClass );
	m_pObjectChoices->addWidget( m_pPrefabObjects );
	// As tall as its box: the side's spare height isn't the class name's to sit in the middle of.
	m_pObjectChoices->setSizePolicy( QSizePolicy::Preferred, QSizePolicy::Fixed );
	m_pMaterial = new QLineEdit( QStringLiteral( "DEV/DEV_MEASUREGENERIC01" ) );
	connect( m_pMaterial, &QLineEdit::editingFinished, this, [ this ] { SetCurrentMaterial( m_pMaterial->text() ); } );
	m_pMaterial->setObjectName( QStringLiteral( "mapNewMaterial" ) );
	SetKeyTip( m_pMaterial, tr( "The material the block tool gives new blocks" ), MapAction_t::MAP_ACTION_TOOL_BLOCK );
	// Hammer's Objects box: the block tool's shape, and its Faces box for the round ones.
	m_pPrimitive = new QComboBox;
	m_pPrimitive->setObjectName( QStringLiteral( "mapNewPrimitive" ) );
	m_pPrimitive->addItem( tr( "block" ), static_cast<int>( vt::map::Primitive_t::PRIMITIVE_BLOCK ) );
	m_pPrimitive->addItem( tr( "wedge" ), static_cast<int>( vt::map::Primitive_t::PRIMITIVE_WEDGE ) );
	m_pPrimitive->addItem( tr( "cylinder" ), static_cast<int>( vt::map::Primitive_t::PRIMITIVE_CYLINDER ) );
	m_pPrimitive->addItem( tr( "spike" ), static_cast<int>( vt::map::Primitive_t::PRIMITIVE_SPIKE ) );
	m_pPrimitive->addItem( tr( "sphere" ), static_cast<int>( vt::map::Primitive_t::PRIMITIVE_SPHERE ) );
	m_pPrimitive->addItem( tr( "torus" ), static_cast<int>( vt::map::Primitive_t::PRIMITIVE_TORUS ) );
	m_pPrimitive->setToolTip( tr( "The shape the block tool makes in its box" ) );
	m_pSides = new QSpinBox;
	m_pSides->setObjectName( QStringLiteral( "mapNewSides" ) );
	m_pSides->setRange( 3, 64 );
	m_pSides->setValue( 8 );
	m_pSides->setToolTip( tr( "How many sides a cylinder or spike gets, how many slices a sphere, and how many pieces a torus (and sides its tube)" ) );
	auto enableSides = [ this ]() {
		const auto nKind = static_cast<vt::map::Primitive_t>( m_pPrimitive->currentData().toInt() );
		m_pSides->setEnabled( nKind != vt::map::Primitive_t::PRIMITIVE_BLOCK && nKind != vt::map::Primitive_t::PRIMITIVE_WEDGE );
		// Hammer++ starts a spike at 4 sides and the round shapes at 8; a number typed in stays
		// until the shape changes.
		if ( nKind == vt::map::Primitive_t::PRIMITIVE_SPIKE )
			m_pSides->setValue( 4 );
		else if ( nKind == vt::map::Primitive_t::PRIMITIVE_CYLINDER || nKind == vt::map::Primitive_t::PRIMITIVE_SPHERE || nKind == vt::map::Primitive_t::PRIMITIVE_TORUS )
			m_pSides->setValue( 8 );
	};
	connect( m_pPrimitive, &QComboBox::currentIndexChanged, this, enableSides );
	enableSides();
	m_pPrimitivePreview = new CBuildingPreview;
	m_pPrimitivePreview->setObjectName( QStringLiteral( "mapPrimitivePreview" ) );
	m_pPrimitivePreview->setToolTip( tr( "The block tool's shape in its box" ) );
	m_pPrimitivePreview->setFixedHeight( 130 );
	m_pPrimitivePreviewTimer = new QTimer( this );
	m_pPrimitivePreviewTimer->setSingleShot( true );
	m_pPrimitivePreviewTimer->setInterval( 30 );
	connect( m_pPrimitivePreviewTimer, &QTimer::timeout, this, &CMapEditor::UpdatePrimitivePreview );
	connect( m_pPrimitive, &QComboBox::currentIndexChanged, this, &CMapEditor::AskPrimitivePreview );
	connect( m_pSides, &QSpinBox::valueChanged, this, &CMapEditor::AskPrimitivePreview );
	AskPrimitivePreview();
	// Two to a row: the category and what of it, the shape and its faces, the overlay kind
	// and making a prefab; a prefab's library on a row of its own, there only for prefabs.
	m_pOverlayKind = new QComboBox;
	m_pOverlayKind->setObjectName( QStringLiteral( "mapNewOverlayKind" ) );
	m_pOverlayKind->addItem( tr( "Overlay" ), false );
	m_pOverlayKind->addItem( tr( "Water transition" ), true );
	auto *pCreatePrefab = new QPushButton( tr( "Create Prefab..." ) );
	pCreatePrefab->setObjectName( QStringLiteral( "mapCreatePrefab" ) );
	m_pRandomYaw = new QCheckBox( tr( "Random yaw" ) );
	m_pRandomYaw->setObjectName( QStringLiteral( "mapNewRandomYaw" ) );
	m_pRandomYaw->setToolTip( tr( "Entities placed with the entity tool face a random way" ) );
	pForm->AddField( tr( "Categories" ), m_pObjectCategory );
	pForm->AddField( tr( "Objects" ), m_pObjectChoices );
	pForm->AddWide( tr( "Library" ), m_pPrefabLibrary );
	pForm->AddField( tr( "Primitive" ), m_pPrimitive );
	pForm->AddField( tr( "Faces" ), m_pSides );
	pForm->AddWide( m_pPrimitivePreview );
	pForm->AddField( tr( "Overlay" ), m_pOverlayKind );
	pForm->AddField( {}, pCreatePrefab );
	pForm->AddField( {}, m_pRandomYaw );
	connect( pCreatePrefab, &QPushButton::clicked, this, &CMapEditor::CreatePrefab );
	connect( m_pPrefabLibrary, &QComboBox::currentIndexChanged, this, &CMapEditor::FillPrefabObjects );
	auto categoryChanged = [ this ] {
		const bool bPrefab = m_pObjectCategory->currentIndex() == 1;
		m_pObjectChoices->setCurrentIndex( bPrefab ? 1 : 0 );
		CFieldGrid::SetFieldVisible( m_pPrefabLibrary, bPrefab );
		if ( bPrefab )
			FillPrefabs();
	};
	connect( m_pObjectCategory, &QComboBox::currentIndexChanged, this, categoryChanged );
	categoryChanged();
	return pBox;
}

//-----------------------------------------------------------------------------
// Purpose: One current texture for all creation tools and Face Edit, with its source dimensions.
//-----------------------------------------------------------------------------
QWidget *CMapEditor::BuildTexturePanel()
{
	auto *pPanel = new QWidget;
	pPanel->setObjectName( "mapTexturePanel" );
	auto *pLayout = new QVBoxLayout( pPanel );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	// The picture on the left, everything else in a column beside it: no row is the
	// picture's alone.
	auto *pRow = new QHBoxLayout;
	auto *pPicture = new QLabel;
	pPicture->setObjectName( "mapTexturePicture" );
	pPicture->setFixedSize( 64, 64 );
	pPicture->setAlignment( Qt::AlignCenter );
	pRow->addWidget( pPicture, 0, Qt::AlignTop );
	auto *pColumn = new QVBoxLayout;
	pColumn->setSpacing( 4 );
	m_pRecentMaterials = new QComboBox;
	m_pRecentMaterials->setObjectName( "mapTextureName" );
	m_pRecentMaterials->setEditable( true );
	m_pRecentMaterials->setInsertPolicy( QComboBox::NoInsert );
	m_pRecentMaterials->setLineEdit( m_pMaterial );
	pColumn->addWidget( m_pRecentMaterials );
	connect( m_pRecentMaterials, &QComboBox::textActivated, this, &CMapEditor::SetCurrentMaterial );
	auto *pButtons = new QHBoxLayout;
	auto *pBrowse = new QPushButton( tr( "Browse..." ) );
	pBrowse->setObjectName( "mapTextureBrowse" );
	auto *pReplace = new QPushButton( tr( "Replace..." ) );
	pReplace->setObjectName( "mapTextureReplace" );
	// The current texture's material and its VTF, in the material editor's tab.
	auto *pEdit = new QPushButton( tr( "Edit..." ) );
	pEdit->setObjectName( "mapTextureEdit" );
	pEdit->setToolTip( tr( "Open the current texture's material and VTF in the material editor" ) );
	pButtons->addWidget( pBrowse );
	pButtons->addWidget( pReplace );
	pButtons->addWidget( pEdit );
	pColumn->addLayout( pButtons );
	connect( pEdit, &QPushButton::clicked, this, [ this ] {
		const QString szName = GetCurrentMaterial().trimmed().toLower();
		if ( !szName.isEmpty() )
			emit OpenModelMaterialRequested( QStringLiteral( "materials/" ) + szName + QStringLiteral( ".vmt" ) );
	} );
	connect( pBrowse, &QPushButton::clicked, this, &CMapEditor::BrowseMaterial );
	connect( pReplace, &QPushButton::clicked, this, [ this ] { ShowReplaceTextures( true ); } );
	auto *pLast = new QHBoxLayout;
	auto *pHide = new QCheckBox( tr( "Hide Mask" ) );
	pHide->setObjectName( "mapTextureHideMask" );
	auto *pSize = new QLabel;
	pSize->setObjectName( "mapTextureSize" );
	pLast->addWidget( pHide );
	pLast->addStretch( 1 );
	pLast->addWidget( pSize );
	pColumn->addLayout( pLast );
	connect( pHide, &QCheckBox::toggled, this, [ this ]( bool bHide ) { m_bHideFaceMask = bHide; RepaintTools(); } );
	// Face Edit's Mode and Apply, with the texture they put on faces: shown with any tool (Apply
	// puts the texture on the selected brushes outside the texture tool). It takes the side's
	// width rather than setting it, as Face Edit does below.
	m_pFaceEdit->GetModeRow()->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	pColumn->addWidget( m_pFaceEdit->GetModeRow() );
	pRow->addLayout( pColumn, 1 );
	pLayout->addLayout( pRow );
	// Face Edit under it, with the texture tool, folded.
	m_pFaceEditFold = new CFoldHeader( tr( "Face Edit" ) );
	m_pFaceEditFold->setObjectName( QStringLiteral( "mapFaceEditFold" ) );
	m_pFaceEditFold->setToolTip( tr( "The selected faces' alignment, scale and material (the texture tool's)" ) );
	const bool bOpen = QSettings().value( QStringLiteral( "map/faceEditOpen" ), true ).toBool();
	m_pFaceEditFold->setChecked( bOpen );
	connect( m_pFaceEditFold, &QToolButton::toggled, this, [ this ]( bool bOpenNow ) {
		m_pFaceEditHolder->setVisible( bOpenNow && m_nTool == MapTool_t::MAP_TOOL_TEXTURE );
		QSettings().setValue( QStringLiteral( "map/faceEditOpen" ), bOpenNow );
	} );
	pLayout->addWidget( m_pFaceEditFold );
	// It takes the side's width rather than setting it: the side stays as wide as it was when
	// the tool comes and goes.
	m_pFaceEditHolder->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	pLayout->addWidget( m_pFaceEditHolder );
	// Height the panel is given beyond what it needs goes under everything, not between the
	// texture's rows or between them and Face Edit.
	pLayout->addStretch( 1 );
	m_pFaceEditFold->hide();
	m_pFaceEditHolder->hide();
	auto *pLoader = new CMaterialPictureLoader( pPanel );
	connect( pLoader, &CMaterialPictureLoader::Ready, pPanel, [ pPicture, pSize ]( const QImage &image, QSize size ) {
		pPicture->setPixmap( QPixmap::fromImage( image.scaled( 64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation ) ) );
		pSize->setText( QStringLiteral( "%1×%2" ).arg( size.width() ).arg( size.height() ) );
	} );
	auto refresh = [ this, pLoader, pPicture, pSize ]( const QString &szName ) {
		pLoader->Cancel();
		pPicture->clear();
		pSize->clear();
		if ( const auto &game = m_pDocument->GetGame(); game )
			pLoader->Request( *game, szName );
	};
	connect( this, &CMapEditor::CurrentMaterialChanged, pPanel, refresh );
	connect( this, &CMapEditor::TextureGameChanged, pPanel, [ this, refresh ] { refresh( GetCurrentMaterial() ); } );
	return pPanel;
}

//-----------------------------------------------------------------------------
// Purpose: Side-list focus is independent of the face picker and the texture tool's selection.
//-----------------------------------------------------------------------------
void CMapEditor::HighlightSides( const QString &szKey, const QString &szValue )
{
	m_HighlightedSides.clear();
	m_bSecondarySides = szKey == "sides2";
	if ( const auto *pScene = m_pDocument->GetScene(); pScene && !szKey.isEmpty() )
		for ( const auto &szId : szValue.split( QRegularExpression( "\\s+" ), Qt::SkipEmptyParts ) )
		{
			bool bNumber = false;
			const int nId = szId.toInt( &bNumber );
			if ( const auto face = bNumber ? pScene->FindSide( nId ) : std::nullopt )
				m_HighlightedSides.push_back( *face );
		}
	std::ranges::sort( m_HighlightedSides );
	m_HighlightedSides.erase( std::unique( m_HighlightedSides.begin(), m_HighlightedSides.end() ), m_HighlightedSides.end() );
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose: The game data's point classes for the entity tool (the game's default picked), and the
//          map's materials offered as the texture is typed.
//-----------------------------------------------------------------------------
void CMapEditor::FillNewObjects()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return;
	}
	QStringList classes;
	if ( pScene->m_pFgd )
	{
		for ( const auto &[ szLower, fgdClass ] : pScene->m_pFgd->GetClasses() )
		{
			if ( fgdClass.IsPointClass() )
			{
				classes << QString::fromStdString( fgdClass.m_szName );
			}
		}
	}
	const QString szDefault = QString::fromStdString( m_pDocument->GetDefaults().m_szPointEntity );
	const QString szWas = m_pEntityClass->currentText();
	m_pEntityClass->clear();
	m_pEntityClass->addItems( classes );
	m_pEntityClass->completer()->setCaseSensitivity( Qt::CaseInsensitive );
	m_pEntityClass->completer()->setFilterMode( Qt::MatchContains );
	const int nDefault = m_pEntityClass->findText( szDefault, Qt::MatchFixedString );
	m_pEntityClass->setCurrentIndex( nDefault );
	m_pEntityClass->setCurrentText( nDefault >= 0 ? m_pEntityClass->itemText( nDefault ) : szDefault.isEmpty() ? szWas
																											   : szDefault );

	QStringList materials;
	for ( const std::string &szMaterial : pScene->m_Materials )
	{
		materials << QString::fromStdString( szMaterial ).toLower();
	}
	auto *pCompleter = new QCompleter( materials, m_pMaterial );
	pCompleter->setCaseSensitivity( Qt::CaseInsensitive );
	pCompleter->setFilterMode( Qt::MatchContains );
	delete m_pMaterial->completer();
	m_pMaterial->setCompleter( pCompleter );
	const QString szBefore = GetCurrentMaterial();
	QStringList recent = QSettings{}.value( QStringLiteral( "mapTextures/" ) + GetCameraKey() ).toStringList();
	// Lists kept before names were shown in lower case have them in capitals.
	for ( QString &szName : recent )
		szName = szName.toLower();
	recent.removeDuplicates();
	{
		const QSignalBlocker blocker( m_pRecentMaterials );
		m_pRecentMaterials->clear();
		m_pRecentMaterials->addItems( recent );
	}
	SetCurrentMaterial( recent.empty() ? szBefore : recent.front() );
	FillPrefabs();
	LoadSprinkleTypes();
}

//-----------------------------------------------------------------------------
// Purpose: The toggle's kind: its button checked, its settings alone shown (the primitive's
//          rows, the Building Generator or the Terrain Generator), the ground's lines asked
//          for or dropped.
//-----------------------------------------------------------------------------
void CMapEditor::SetNewObjectKind( NewObjectKind_t nKind )
{
	m_nNewObjectKind = nKind;
	if ( QAbstractButton *pButton = m_pNewObjectKinds->button( static_cast<int>( nKind ) ) )
		pButton->setChecked( true );
	const bool bPrimitive = nKind == NewObjectKind_t::NEW_OBJECT_KIND_PRIMITIVE;
	CFieldGrid::SetFieldVisible( m_pPrimitive, bPrimitive );
	CFieldGrid::SetFieldVisible( m_pSides, bPrimitive );
	CFieldGrid::SetFieldVisible( m_pPrimitivePreview, bPrimitive );
	m_pBuilding->setVisible( nKind == NewObjectKind_t::NEW_OBJECT_KIND_BUILDING );
	m_pTerrain->setVisible( nKind == NewObjectKind_t::NEW_OBJECT_KIND_TERRAIN );
	QSettings().setValue( QStringLiteral( "map/newObjectsKind" ), static_cast<int>( nKind ) );
	AskTerrainLines();
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose: The block tool's box made what the toggle says.
//-----------------------------------------------------------------------------
void CMapEditor::CreateNewObject()
{
	switch ( m_nNewObjectKind )
	{
		case NewObjectKind_t::NEW_OBJECT_KIND_BUILDING:
			if ( m_NewBox && !m_NewBoxPlane )
				m_pBuilding->SetBox( *m_NewBox );
			CreateBuilding();
			return;
		case NewObjectKind_t::NEW_OBJECT_KIND_TERRAIN:
			if ( m_NewBox && !m_NewBoxPlane )
				m_pTerrain->SetBox( *m_NewBox );
			CreateTerrain();
			return;
		case NewObjectKind_t::NEW_OBJECT_KIND_PRIMITIVE:
			break;
	}
	CreateBlock();
}

//-----------------------------------------------------------------------------
// Purpose: New Objects shown with Building chosen in its toggle. Without a box or a
//          selection, a 256 unit room's worth at the grid's origin.
//-----------------------------------------------------------------------------
void CMapEditor::ShowBuildingGenerator()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	vt::map::Box_t box{ { 0, 0, 0 }, { 256, 256, 128 } };
	if ( GetNewBox() && !GetNewBox()->IsEmpty() )
		box = *GetNewBox();
	else if ( m_ParkedBox && !m_ParkedBoxPlane && !m_ParkedBox->IsEmpty() )
		box = *m_ParkedBox;
	else if ( !m_pDocument->GetSelection().empty() && !m_pDocument->GetSelectionBounds().IsEmpty() )
		box = m_pDocument->GetSelectionBounds();
	m_pBuilding->SetBox( box );
	SetNewObjectKind( NewObjectKind_t::NEW_OBJECT_KIND_BUILDING );
	m_pPanels->Reveal( QStringLiteral( "newObjects" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::IsWalkLogicOn()
{
	return QSettings().value( QStringLiteral( "map/walkLogic" ), true ).toBool();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetWalkLogicOn( bool bOn )
{
	QSettings().setValue( QStringLiteral( "map/walkLogic" ), bOn );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::WalkGameChanged( CMapGame *pGame )
{
	if ( m_pGameLog )
		m_pGameLog->SetGame( pGame );
}

//-----------------------------------------------------------------------------
// Purpose: The converter takes the map as it is now; it stays open beside the map (an edit
//          after it opened isn't in it).
//-----------------------------------------------------------------------------
void CMapEditor::ShowHeightmapConverter()
{
	auto *pDialog = new CHeightmapDialog( m_pDocument->GetSharedScene(), m_pDocument->GetSelection(), this );
	pDialog->setAttribute( Qt::WA_DeleteOnClose );
	pDialog->show();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::Walk()
{
	auto *p3D = qobject_cast<CMapView3D *>( m_pActiveView ? m_pActiveView : qobject_cast<CMapView *>( focusWidget() ) );
	for ( std::size_t i = 0; !p3D && i < m_Panes.size(); i++ )
		p3D = m_Panes[ i ] ? qobject_cast<CMapView3D *>( m_Panes[ i ]->GetView() ) : nullptr;
	if ( !p3D )
	{
		emit StatusMessage( tr( "Show a 3D view to walk in" ) );
		return false;
	}
	p3D->setFocus();
	return p3D->SetWalking( true );
}

//-----------------------------------------------------------------------------
// Purpose: New Objects shown with Terrain chosen in its toggle, given the box the
//          block tool or the selection has; without either, the panel's own.
//-----------------------------------------------------------------------------
void CMapEditor::ShowTerrainGenerator()
{
	if ( !m_pDocument->GetScene() )
		return;
	std::optional<vt::map::Box_t> start;
	if ( GetNewBox() && !GetNewBox()->IsEmpty() )
		start = *GetNewBox();
	else if ( m_ParkedBox && !m_ParkedBoxPlane && !m_ParkedBox->IsEmpty() )
		start = *m_ParkedBox;
	else if ( !m_pDocument->GetSelection().empty() && !m_pDocument->GetSelectionBounds().IsEmpty() )
		start = m_pDocument->GetSelectionBounds();
	SetNewObjectKind( NewObjectKind_t::NEW_OBJECT_KIND_TERRAIN );
	m_pPanels->Reveal( QStringLiteral( "newObjects" ) );
	if ( m_nTool != MapTool_t::MAP_TOOL_BLOCK )
		SetTool( MapTool_t::MAP_TOOL_BLOCK );
	if ( start )
	{
		m_pTerrain->SetBox( *start );
		SetNewBox( *start );
	}
	emit StatusMessage( start ? tr( "Terrain Generator: Create in its panel (or the box's menu) makes the ground shown" )
							  : tr( "Terrain Generator: drag its box in a 2D view" ) );
}

//-----------------------------------------------------------------------------
// Purpose: The map around the panel's box looked at, and the numbers that suit them.
//-----------------------------------------------------------------------------
void CMapEditor::SuggestTerrain()
{
	const vt::map::Box_t box = m_pTerrain->GetBox();
	const vt::map::TerrainSite_t site = ProbeTerrainSite( box ).value_or( vt::map::TerrainSite_t{} );
	m_pTerrain->ApplySuggestion( vt::map::SuggestTerrain( box, site, m_pTerrain->GetParams() ) );
}

//-----------------------------------------------------------------------------
// Purpose: The walk world of the scene shown, built once per edit.
//-----------------------------------------------------------------------------
std::optional<vt::map::TerrainSite_t> CMapEditor::ProbeTerrainSite( const vt::map::Box_t &box )
{
	const std::shared_ptr<const vt::map::CScene> pScene = m_pDocument->GetSharedScene();
	if ( !pScene )
		return std::nullopt;
	if ( pScene != m_pTerrainWorldScene || !m_pTerrainWorld )
	{
		m_pTerrainWorldScene = pScene;
		m_pTerrainWorld = std::make_unique<vt::map::CWalkWorld>( *pScene );
	}
	return vt::map::ProbeTerrainSite( *m_pTerrainWorld, box );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::AskTerrainLines()
{
	// A moment after the first change, not the last: restarted at every change, a drag (the
	// pointer moves more often than the moment) showed no new lines until it stopped. The
	// thread works only on the newest ask, so asking during a drag costs nothing.
	if ( m_pTerrainLinesTimer && !m_pTerrainLinesTimer->isActive() )
		m_pTerrainLinesTimer->start();
}

//-----------------------------------------------------------------------------
// Purpose: The ground over the block tool's box while the panel shows with Preview checked,
//          or over the panel's box while the spline tool lays out its points; nothing
//          otherwise. Worked out on a thread: a network landform's lines take a tenth
//          of a second on a big box, at every step of a drag. Nothing to show is asked of the
//          thread too, so lines still being worked out can't come back after it.
//-----------------------------------------------------------------------------
void CMapEditor::UpdateTerrainLines()
{
	std::optional<std::pair<vt::map::TerrainParams_t, vt::map::Box_t>> ground;
	if ( m_nTool == MapTool_t::MAP_TOOL_BLOCK && m_pTerrain->IsPreviewing() && m_pTerrain->isVisible() && GetNewBox() && !GetNewBox()->IsEmpty() )
		ground.emplace( m_pTerrain->GetParams(), *GetNewBox() );
	// Laying the points out with the spline tool, the ground follows them in the panel's box.
	else if ( m_nTool == MapTool_t::MAP_TOOL_SPLINE && m_pSplineTool->IsEditingTerrain() && m_pTerrain->IsPreviewing() && !m_pTerrain->GetBox().IsEmpty() )
		ground.emplace( m_pTerrain->GetParams(), m_pTerrain->GetBox() );
	if ( !ground && m_TerrainLines.empty() && !m_bTerrainLinesAsked )
		return;
	m_bTerrainLinesAsked = ground.has_value();
	m_pTerrainLinesJobs->Ask( [ this, ground = std::move( ground ) ]() -> std::function<void()> {
		auto lines = ground ? vt::map::TerrainWireframe( ground->first, ground->second ) : std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>>{};
		return [ this, lines = std::move( lines ) ]() mutable {
			if ( lines.empty() && m_TerrainLines.empty() )
				return;
			m_TerrainLines = std::move( lines );
			RepaintTools();
		};
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const std::vector<vt::map::TerrainControlPoint_t> *CMapEditor::GetTerrainControlPoints() const
{
	if ( m_nTool != MapTool_t::MAP_TOOL_BLOCK || !m_pTerrain->isVisible() || !GetNewBox() || GetNewBox()->IsEmpty() || vt::map::TerrainControlFor( m_pTerrain->GetKind() ) == vt::map::TerrainControl_t::TERRAIN_CONTROL_NONE )
		return nullptr;
	return &m_pTerrain->GetControlPoints();
}

//-----------------------------------------------------------------------------
// Purpose: The panel's displacements, one group with the terrain kept beside them in one
//          undo step; a new one uses the block tool's box up, and the panel goes on editing
//          it, so the next Create (or Enter in the spline tool) makes it again in place.
//-----------------------------------------------------------------------------
bool CMapEditor::CreateTerrain()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return false;
	int nReplace = m_pTerrain->GetEditingTerrain();
	if ( nReplace != 0 && !vt::map::FindTerrain( pScene->m_Map, nReplace ) )
	{
		m_pTerrain->StopEditing();
		nReplace = 0;
	}
	// Made again, it keeps the faces it was made with. The faces only view the material's
	// name, so it lives here until the terrain is made.
	vt::map::FaceDefaults_t faces;
	std::string szMaterial;
	if ( nReplace != 0 )
	{
		const vt::map::TerrainMade_t &made = m_pTerrain->GetEditingFaces();
		szMaterial = made.m_szMaterial;
		faces.m_szMaterial = szMaterial;
		faces.m_flTextureScale = made.m_flTextureScale;
		faces.m_nLightmapScale = made.m_nLightmapScale;
	}
	else
	{
		const vt::map::HammerDefaults_t &defaults = m_pDocument->GetDefaults();
		szMaterial = GetCurrentMaterial().trimmed().toUpper().toStdString();
		if ( !szMaterial.empty() )
			faces.m_szMaterial = szMaterial;
		faces.m_flTextureScale = defaults.m_flTextureScale;
		faces.m_nLightmapScale = defaults.m_nLightmapScale;
	}
	const vt::map::Box_t box = m_pTerrain->GetBox();
	const vt::map::TerrainParams_t params = m_pTerrain->GetParams();
	std::string szError;
	std::vector<std::uint32_t> added;
	int nId = 0;
	QApplication::setOverrideCursor( Qt::WaitCursor );
	std::optional<vt::map::MapEdit_t> edit = vt::map::AddTerrain( *pScene, box, params, faces, &added, &szError, nReplace, &nId );
	QApplication::restoreOverrideCursor();
	if ( !edit )
	{
		emit StatusMessage( QString::fromStdString( szError ) );
		return false;
	}
	m_pDocument->Edit( std::move( *edit ), nReplace != 0 ? tr( "Make Terrain Again" ) : tr( "Terrain Generator" ), added );
	if ( nReplace == 0 )
	{
		if ( m_nTool == MapTool_t::MAP_TOOL_BLOCK )
		{
			SetNewBox( std::nullopt );
			m_ParkedBox.reset();
			m_ParkedBoxPlane.reset();
		}
		else
		{
			// Back in the block tool, the box is the terrain's, so the panel goes on with it.
			m_ParkedBox = box;
			m_ParkedBoxPlane.reset();
		}
	}
	if ( const vt::map::CScene *pNow = m_pDocument->GetScene() )
	{
		if ( const vt::map::TerrainRecord_t *pRecord = vt::map::FindTerrain( pNow->m_Map, nId ) )
		{
			if ( const std::optional<vt::map::TerrainMade_t> made = vt::map::TerrainFromKeys( pRecord->m_Keys ) )
				m_pTerrain->MarkEditing( nId, *made );
		}
	}
	emit StatusMessage( nReplace != 0 ? tr( "Terrain %1 made again: %2 displacements" ).arg( nId ).arg( added.size() )
			: added.size() == 1       ? tr( "Terrain Generator: 1 displacement added" )
									  : tr( "Terrain Generator: %1 displacements added" ).arg( added.size() ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The first of the object's solids that is a kept terrain's piece.
//-----------------------------------------------------------------------------
bool CMapEditor::EditTerrainOf( std::uint32_t nObject )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || !pScene->IsSolidObject( nObject ) )
		return false;
	for ( const std::uint32_t nSolid : vt::map::ObjectsOf( *pScene, { nObject } ).m_Solids )
	{
		const vt::map::TerrainRecord_t *pRecord = vt::map::TerrainOfSolid( pScene->m_Map, pScene->m_Map.m_Solids[ nSolid ].m_nId );
		if ( !pRecord )
			continue;
		const std::optional<vt::map::TerrainMade_t> made = vt::map::TerrainFromKeys( pRecord->m_Keys );
		if ( !made )
			continue;
		m_pTerrain->EditTerrain( pRecord->m_nId, *made );
		SetNewObjectKind( NewObjectKind_t::NEW_OBJECT_KIND_TERRAIN );
		// Back in the block tool, the box is the terrain's.
		m_ParkedBox = made->m_Box;
		m_ParkedBoxPlane.reset();
		m_pSplineTool->EditTerrain();
		emit StatusMessage( tr( "Terrain %1 taken up: Enter makes it again in place" ).arg( pRecord->m_nId ) );
		return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: The Propper panel shown and unfolded, with what the selection makes.
//-----------------------------------------------------------------------------
void CMapEditor::ShowPropper()
{
	m_pPropper->UpdateSummary();
	m_pPanels->Reveal( QStringLiteral( "propper" ) );
}

//-----------------------------------------------------------------------------
// Purpose: The panel's brushes, one group in one undo step; the block tool's box is used up.
//-----------------------------------------------------------------------------
void CMapEditor::CreateBuilding()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	const vt::map::HammerDefaults_t &defaults = m_pDocument->GetDefaults();
	const std::string szMaterial = GetCurrentMaterial().trimmed().toUpper().toStdString();
	vt::map::FaceDefaults_t faces;
	if ( !szMaterial.empty() )
		faces.m_szMaterial = szMaterial;
	faces.m_flTextureScale = defaults.m_flTextureScale;
	faces.m_nLightmapScale = defaults.m_nLightmapScale;
	std::string szError;
	std::vector<vt::map::Solid_t> solids = vt::map::GenerateBuilding( pScene->m_Map, m_pBuilding->GetKind(), m_pBuilding->GetBox(), m_pBuilding->GetParams(), faces, &szError );
	if ( solids.empty() )
	{
		emit StatusMessage( QString::fromStdString( szError ) );
		return;
	}
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::AddObjects( *pScene, std::move( solids ), {}, &added );
	QUndoStack *pUndo = m_pDocument->GetUndoStack();
	pUndo->beginMacro( tr( "Building Generator" ) );
	m_pDocument->Edit( std::move( edit ), tr( "Building Generator" ), added );
	if ( added.size() > 1 )
	{
		vt::map::MapEdit_t group = vt::map::GroupObjects( *m_pDocument->GetScene(), added, nullptr );
		if ( !group.IsEmpty() )
			m_pDocument->Edit( std::move( group ), tr( "Group" ), added );
	}
	pUndo->endMacro();
	SetNewBox( std::nullopt );
	m_ParkedBox.reset();
	m_ParkedBoxPlane.reset();
}

//-----------------------------------------------------------------------------
// Purpose: The definitions of the game the map is edited for.
//-----------------------------------------------------------------------------
void CMapEditor::LoadSprinkleTypes()
{
	const auto &game = m_pDocument->GetGame();
	m_pSprinkle->Load( game ? std::optional<std::filesystem::path>{ game->m_GameDir } : std::nullopt );
}

//-----------------------------------------------------------------------------
// Purpose: Rescan Source's prefab roots when the category is opened or a prefab is saved.
//-----------------------------------------------------------------------------
void CMapEditor::FillPrefabs()
{
	const auto szWas = m_pPrefabLibrary->currentText();
	const QSignalBlocker blocker( m_pPrefabLibrary );
	m_PrefabLibraries = m_pDocument->GetGame() ? vt::map::FindPrefabs( vt::map::PrefabFolders( m_pDocument->GetGame()->m_GameDir ) ) : std::vector<vt::map::PrefabLibrary_t>{};
	m_pPrefabLibrary->clear();
	for ( const auto &library : m_PrefabLibraries )
		m_pPrefabLibrary->addItem( QString::fromStdString( library.m_szName ) );
	const int nWas = m_pPrefabLibrary->findText( szWas );
	if ( nWas >= 0 )
		m_pPrefabLibrary->setCurrentIndex( nWas );
	FillPrefabObjects();
}

//-----------------------------------------------------------------------------
// Purpose: Each library offers its VMFs by name, keeping the selected file when possible.
//-----------------------------------------------------------------------------
void CMapEditor::FillPrefabObjects()
{
	const auto szWas = m_pPrefabObjects->currentData().toString();
	m_pPrefabObjects->clear();
	const int nLibrary = m_pPrefabLibrary->currentIndex();
	if ( nLibrary < 0 || static_cast<std::size_t>( nLibrary ) >= m_PrefabLibraries.size() )
		return;
	for ( const auto &prefab : m_PrefabLibraries[ nLibrary ].m_Prefabs )
		m_pPrefabObjects->addItem( QString::fromStdString( prefab.m_szName ), QString::fromStdString( prefab.m_File.string() ) );
	const int nWas = m_pPrefabObjects->findData( szWas );
	if ( nWas >= 0 )
		m_pPrefabObjects->setCurrentIndex( nWas );
}

//-----------------------------------------------------------------------------
// Purpose: The commands the bars across the top hold (Hammer's selection modes, the view
//          toggles...), each with an icon and a name the saved layout goes by. The bars
//          themselves are made with the tools' bar, round the views.
//-----------------------------------------------------------------------------
void CMapEditor::BuildToolBars()
{
	MapToolBarSpec_t *pSpec = nullptr;
	auto bar = [ this, &pSpec ]( const char *pszName, const QString &szTitle ) {
		m_ToolBarSpecs.push_back( { QString::fromLatin1( pszName ), szTitle, Qt::TopToolBarArea, {} } );
		pSpec = &m_ToolBarSpecs.back();
	};
	auto add = [ this, &pSpec ]( QAction *pAction ) {
		m_ToolBarActions.append( pAction );
		pSpec->m_Actions.append( pAction->objectName() );
		return pAction;
	};
	auto make = [ this ]( MapIcon_t nIcon, const QString &szName, const QString &szObjectName ) {
		auto *pAction = new QAction( szName, this );
		TagIcon( pAction, nIcon );
		pAction->setObjectName( szObjectName );
		return pAction;
	};

	bar( "mapSelectBar", tr( "Selection Mode" ) );
	m_pModes = new QActionGroup( this );
	const struct
	{
		MapSelectMode_t m_nMode;
		MapIcon_t m_nIcon;
		QString m_szName;
		QString m_szTip;
	} modes[] = {
		{ MapSelectMode_t::MAP_SELECT_MODE_GROUPS, MapIcon_t::MAP_ICON_SELECT_GROUPS, tr( "Groups" ), tr( "Clicking picks whole groups" ) },
		{ MapSelectMode_t::MAP_SELECT_MODE_OBJECTS, MapIcon_t::MAP_ICON_SELECT_OBJECTS, tr( "Objects" ), tr( "Clicking picks an entity with its solids, or a world solid" ) },
		{ MapSelectMode_t::MAP_SELECT_MODE_SOLIDS, MapIcon_t::MAP_ICON_SELECT_SOLIDS, tr( "Solids" ), tr( "Clicking picks single solids, even inside entities" ) },
	};
	for ( const auto &mode : modes )
	{
		QAction *pAction = add( make( mode.m_nIcon, mode.m_szName, QStringLiteral( "mapSelectMode%1" ).arg( static_cast<int>( mode.m_nMode ) ) ) );
		pAction->setCheckable( true );
		pAction->setToolTip( QStringLiteral( "%1: %2" ).arg( mode.m_szName, mode.m_szTip ) );
		pAction->setChecked( mode.m_nMode == m_pDocument->GetSelectMode() );
		pAction->setData( static_cast<int>( mode.m_nMode ) );
		m_pModes->addAction( pAction );
	}
	connect( m_pModes, &QActionGroup::triggered, this, [ this ]( QAction *pAction ) { m_pDocument->SetSelectMode( static_cast<MapSelectMode_t>( pAction->data().toInt() ) ); } );

	auto command = [ & ]( MapIcon_t nIcon, const QString &szName, MapAction_t nAction, const char *pszObjectName, bool bCheckable = false, bool bChecked = false ) {
		QAction *pAction = add( make( nIcon, szName, QString::fromLatin1( pszObjectName ) ) );
		SetKeyTip( pAction, szName, nAction );
		pAction->setCheckable( bCheckable );
		pAction->setChecked( bChecked );
		connect( pAction, &QAction::triggered, this, [ this, nAction ] { RunAction( nAction, m_pActiveView ); } );
		return pAction;
	};
	// Toggles keep their buttons in step with the settings, however they are changed.
	auto toggle = [ & ]( MapIcon_t nIcon, const QString &szName, MapAction_t nAction, const char *pszObjectName, const bool &bSetting ) {
		QAction *pAction = command( nIcon, szName, nAction, pszObjectName, true, bSetting );
		m_SettingActions.emplace_back( pAction, &bSetting );
		return pAction;
	};

	bar( "mapGizmoBar", tr( "3D Gizmo" ) );
	m_pGizmoModes = new QActionGroup( this );
	for ( const auto &[ nIcon, szName, nMode ] : std::array<std::tuple<MapIcon_t, QString, MapGizmoMode_t>, 5>{ { { MapIcon_t::MAP_ICON_GIZMO_MOVE, tr( "Move" ), MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE },
			  { MapIcon_t::MAP_ICON_GIZMO_ROTATE, tr( "Rotate" ), MapGizmoMode_t::MAP_GIZMO_MODE_ROTATE },
			  { MapIcon_t::MAP_ICON_GIZMO_SCALE, tr( "Scale" ), MapGizmoMode_t::MAP_GIZMO_MODE_SCALE },
			  { MapIcon_t::MAP_ICON_GIZMO_SHEAR, tr( "Shear" ), MapGizmoMode_t::MAP_GIZMO_MODE_SHEAR },
			  { MapIcon_t::MAP_ICON_GIZMO_ALL, tr( "All" ), MapGizmoMode_t::MAP_GIZMO_MODE_ALL } } } )
	{
		QAction *pAction = add( make( nIcon, szName, QStringLiteral( "mapGizmoMode%1" ).arg( static_cast<int>( nMode ) ) ) );
		pAction->setToolTip( tr( "3D gizmo: %1" ).arg( szName ) );
		pAction->setCheckable( true );
		pAction->setData( static_cast<int>( nMode ) );
		pAction->setChecked( nMode == m_nGizmoMode );
		m_pGizmoModes->addAction( pAction );
		const MapGizmoMode_t nThis = nMode;
		connect( pAction, &QAction::triggered, this, [ this, nThis ] {
			// With Brush Edit on, Move, Rotate and Scale start its transform of the parts.
			const bool bBrushTransform = nThis == MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE || nThis == MapGizmoMode_t::MAP_GIZMO_MODE_ROTATE || nThis == MapGizmoMode_t::MAP_GIZMO_MODE_SCALE;
			if ( bBrushTransform && m_nTool == MapTool_t::MAP_TOOL_BRUSH_EDIT && m_pBrushEdit )
				m_pBrushEdit->BeginTransform( nThis );
			SetGizmoMode( nThis );
		} );
	}

	bar( "mapGridBar", tr( "Grid" ) );
	command( MapIcon_t::MAP_ICON_GRID_SMALLER, tr( "Smaller Grid" ), MapAction_t::MAP_ACTION_GRID_SMALLER, "mapGridSmaller" );
	command( MapIcon_t::MAP_ICON_GRID_LARGER, tr( "Bigger Grid" ), MapAction_t::MAP_ACTION_GRID_LARGER, "mapGridLarger" );
	toggle( MapIcon_t::MAP_ICON_GRID, tr( "Grid" ), MapAction_t::MAP_ACTION_TOGGLE_GRID, "mapToggleGrid", m_Settings.m_bShowGrid );
	toggle( MapIcon_t::MAP_ICON_GRID_3D, tr( "3D Grid" ), MapAction_t::MAP_ACTION_TOGGLE_3D_GRID, "mapToggle3DGrid", m_Settings.m_bShow3DGrid );
	{
		// The world grid's button also holds where its plane is.
		QAction *pWorldGrid = toggle( MapIcon_t::MAP_ICON_WORLD_GRID, tr( "World Grid" ), MapAction_t::MAP_ACTION_TOGGLE_WORLD_GRID, "mapToggleWorldGrid", m_Settings.m_bWorldGrid );
		auto *pMenu = new QMenu( this );
		QAction *pEdit = pMenu->addAction( tr( "Move or Turn" ), this, [ this ] { RunAction( MapAction_t::MAP_ACTION_WORLD_GRID_EDIT, m_pActiveView ); } );
		pEdit->setObjectName( QStringLiteral( "mapWorldGridEdit" ) );
		pEdit->setCheckable( true );
		pEdit->setToolTip( tr( "A gizmo on the grid in the 3D views: drag it (or G and R) to move and turn the plane, double-click a surface to lay the grid on it" ) );
		connect( pMenu, &QMenu::aboutToShow, pEdit, [ this, pEdit ] { pEdit->setChecked( IsWorldGridEdited() ); } );
		pMenu->addSeparator();
		pMenu->addAction( tr( "Height…" ), this, [ this ] { RunAction( MapAction_t::MAP_ACTION_WORLD_GRID_HEIGHT, m_pActiveView ); } );
		pMenu->addAction( tr( "Under the Selection" ), this, [ this ] {
			if ( const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds(); !bounds.IsEmpty() )
				SetWorldGrid( true, bounds.m_Mins[ 2 ] );
		} );
		pMenu->addAction( tr( "Level at Height 0" ), this, [ this ] {
			m_Settings.m_bWorldGrid = true;
			SetWorldGridPlane( MapGridPlane_t{} );
		} );
		pWorldGrid->setMenu( pMenu );
	}
	toggle( MapIcon_t::MAP_ICON_SNAP, tr( "Snap to Grid" ), MapAction_t::MAP_ACTION_TOGGLE_SNAP, "mapToggleSnap", m_Settings.m_bSnapToGrid );

	bar( "mapLockBar", tr( "Locks" ) );
	toggle( MapIcon_t::MAP_ICON_TEXTURE_LOCK, tr( "Texture Lock" ), MapAction_t::MAP_ACTION_TOGGLE_TEXTURE_LOCK, "mapToggleTextureLock", m_Settings.m_bTextureLock );
	toggle( MapIcon_t::MAP_ICON_SCALE_LOCK, tr( "Scale Lock" ), MapAction_t::MAP_ACTION_TOGGLE_SCALE_LOCK, "mapToggleScaleLock", m_Settings.m_bScaleLock );
	toggle( MapIcon_t::MAP_ICON_PIVOT, tr( "Pivot" ), MapAction_t::MAP_ACTION_TOGGLE_PIVOT, "mapTogglePivot", m_Settings.m_bPivot );

	bar( "mapShowBar", tr( "Show" ) );
	toggle( MapIcon_t::MAP_ICON_MODELS_2D, tr( "Models in 2D" ), MapAction_t::MAP_ACTION_TOGGLE_MODELS_2D, "mapToggleModels2D", m_Settings.m_bModels2D );
	toggle( MapIcon_t::MAP_ICON_NAMES, tr( "Entity Names" ), MapAction_t::MAP_ACTION_TOGGLE_NAMES, "mapToggleNames", m_Settings.m_bNames );
	toggle( MapIcon_t::MAP_ICON_HELPERS, tr( "Helpers" ), MapAction_t::MAP_ACTION_TOGGLE_HELPERS, "mapToggleHelpers", m_Settings.m_bHelpers );
	toggle( MapIcon_t::MAP_ICON_TOOL_TEXTURES, tr( "Tool Textures" ), MapAction_t::MAP_ACTION_TOGGLE_TOOL_TEXTURES, "mapToggleToolTextures", m_Settings.m_bToolTextures );
	toggle( MapIcon_t::MAP_ICON_NODRAW, tr( "Nodraw" ), MapAction_t::MAP_ACTION_TOGGLE_NODRAW, "mapToggleNodraw", m_Settings.m_bNodraw );
	toggle( MapIcon_t::MAP_ICON_SKYBOX, tr( "3D Skybox" ), MapAction_t::MAP_ACTION_TOGGLE_SKYBOX_3D, "mapToggleSkybox3D", m_Settings.m_bSkybox3D );
	toggle( MapIcon_t::MAP_ICON_SKY_FACES, tr( "Sky on Sky Faces" ), MapAction_t::MAP_ACTION_TOGGLE_SKY_FACES, "mapToggleSkyFaces", m_Settings.m_bSkyFaces );
	toggle( MapIcon_t::MAP_ICON_SKY_2D, tr( "2D Sky" ), MapAction_t::MAP_ACTION_TOGGLE_SKY_2D, "mapToggleSky2D", m_Settings.m_bSky2D );
	toggle( MapIcon_t::MAP_ICON_ORIGIN_AXES, tr( "Origin Axes" ), MapAction_t::MAP_ACTION_TOGGLE_ORIGIN_AXES, "mapToggleOriginAxes", m_Settings.m_bOriginAxes );
	toggle( MapIcon_t::MAP_ICON_ENTITY_ANGLES, tr( "Entity Angles" ), MapAction_t::MAP_ACTION_TOGGLE_ENTITY_ANGLES, "mapToggleEntityAngles", m_Settings.m_bEntityAngles );
	toggle( MapIcon_t::MAP_ICON_NAMES, tr( "Entity Names in 3D" ), MapAction_t::MAP_ACTION_TOGGLE_ENTITY_LABELS, "mapToggleEntityLabels", m_Settings.m_bEntityLabels );
	toggle( MapIcon_t::MAP_ICON_NAMES_FRONT, tr( "Entity Names over Walls" ), MapAction_t::MAP_ACTION_TOGGLE_ENTITY_LABELS_FRONT, "mapToggleEntityLabelsFront", m_Settings.m_bEntityLabelsFront );
	toggle( MapIcon_t::MAP_ICON_FOG, tr( "Fog" ), MapAction_t::MAP_ACTION_TOGGLE_FOG, "mapToggleFog", m_Settings.m_bFog );
	toggle( MapIcon_t::MAP_ICON_WALKABLE, tr( "Walkable" ), MapAction_t::MAP_ACTION_TOGGLE_WALKABLE, "mapToggleWalkable", m_Settings.m_bWalkable );
	toggle( MapIcon_t::MAP_ICON_PARTICLES, tr( "Particles" ), MapAction_t::MAP_ACTION_TOGGLE_PARTICLES, "mapToggleParticles", m_Settings.m_bParticles );
	toggle( MapIcon_t::MAP_ICON_PARTICLES_SELECTED, tr( "Selected Particles Only" ), MapAction_t::MAP_ACTION_TOGGLE_PARTICLES_SELECTED, "mapToggleParticlesSelected", m_Settings.m_bParticlesSelected );
	toggle( MapIcon_t::MAP_ICON_DETAIL_PROPS, tr( "Detail Props" ), MapAction_t::MAP_ACTION_TOGGLE_DETAIL_PROPS, "mapToggleDetailProps", m_Settings.m_bDetailProps );

	bar( "mapObjectBar", tr( "Objects" ) );
	command( MapIcon_t::MAP_ICON_GROUP, tr( "Merge Brushes" ), MapAction_t::MAP_ACTION_MERGE_BRUSHES, "mapMergeBrushes" );
	command( MapIcon_t::MAP_ICON_CARVE, tr( "Carve" ), MapAction_t::MAP_ACTION_CARVE, "mapCarve" );
	command( MapIcon_t::MAP_ICON_HOLLOW, tr( "Hollow" ), MapAction_t::MAP_ACTION_HOLLOW, "mapHollow" );
	command( MapIcon_t::MAP_ICON_GROUP, tr( "Group" ), MapAction_t::MAP_ACTION_GROUP, "mapGroup" );
	command( MapIcon_t::MAP_ICON_UNGROUP, tr( "Ungroup" ), MapAction_t::MAP_ACTION_UNGROUP, "mapUngroup" );
	command( MapIcon_t::MAP_ICON_TIE, tr( "Tie to Entity" ), MapAction_t::MAP_ACTION_TIE_TO_ENTITY, "mapTieToEntity" );
	command( MapIcon_t::MAP_ICON_MOVE_TO_WORLD, tr( "Move to World" ), MapAction_t::MAP_ACTION_MOVE_TO_WORLD, "mapMoveToWorld" );
	command( MapIcon_t::MAP_ICON_HIDE, tr( "Hide Selected" ), MapAction_t::MAP_ACTION_QUICK_HIDE, "mapQuickHide" );
	command( MapIcon_t::MAP_ICON_HIDE_OTHERS, tr( "Hide Unselected" ), MapAction_t::MAP_ACTION_QUICK_HIDE_OTHERS, "mapQuickHideOthers" );
	command( MapIcon_t::MAP_ICON_UNHIDE, tr( "Unhide All" ), MapAction_t::MAP_ACTION_QUICK_UNHIDE, "mapQuickUnhide" );
	// Rarely wanted: there to put on the bar (Customize), not on it.
	QAction *pStripper = add( make( MapIcon_t::MAP_ICON_STRIPPER, tr( "Import Stripper Config…" ), QStringLiteral( "mapStripperButton" ) ) );
	connect( pStripper, &QAction::triggered, this, &CMapEditor::ImportStripperConfig );
	pSpec->m_Actions.back().prepend( QLatin1Char( '!' ) );

	bar( "mapViewBar", tr( "Views" ) );
	command( MapIcon_t::MAP_ICON_CENTER, tr( "Center on Selection" ), MapAction_t::MAP_ACTION_CENTER_2D, "mapCenter" );
	command( MapIcon_t::MAP_ICON_GO_TO_BRUSH, tr( "Go to Brush…" ), MapAction_t::MAP_ACTION_GO_TO_BRUSH, "mapGoToBrush" );
	command( MapIcon_t::MAP_ICON_AUTOSIZE, tr( "Autosize Views" ), MapAction_t::MAP_ACTION_AUTOSIZE, "mapAutosize" );

	bar( "mapCompileBar", tr( "Compile" ) );
	command( MapIcon_t::MAP_ICON_RUN_MAP, tr( "Run Map…" ), MapAction_t::MAP_ACTION_RUN_MAP, "mapRunMap" );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::Load( CMapDocument::Source_t source )
{
	StopPropertySound();
	// Reload metadata needs no copy of the VMF; clear() would retain its full allocation.
	std::vector<char> text;
	text.swap( source.m_Text );
	m_LastSource = source;
	source.m_Text.swap( text );
	m_LastSource.m_bRecovered = false;
	m_pLoading->Begin( tr( "Reading the map…" ) );
	m_pDocument->Load( std::move( source ) );
}

//-----------------------------------------------------------------------------
// Purpose: The map is built: the views draw it and the grid takes the map's own settings.
//-----------------------------------------------------------------------------
void CMapEditor::Loaded()
{
	const vt::map::CScene &scene = *m_pDocument->GetScene();
	m_LastCameras = scene.m_Map.m_Cameras;
	m_nLastActiveCamera = scene.m_Map.m_nActiveCamera;
	m_RememberedCamera = RecallCamera();
	m_Settings.m_nGridSize = GridSizeFor( scene.m_Map.m_ViewSettings.m_nGridSpacing );
	m_Settings.m_bShowGrid = scene.m_Map.m_ViewSettings.m_bShowGrid;
	m_Settings.m_bShow3DGrid = scene.m_Map.m_ViewSettings.m_bShow3DGrid;
	m_Settings.m_bWorldGrid = QSettings{}.value( QLatin1String( WORLD_GRID_SETTING ), false ).toBool();
	{
		// The plane as it was left; anything that isn't twelve numbers is the level one.
		const QStringList numbers = QSettings{}.value( QLatin1String( WORLD_GRID_PLANE_SETTING ) ).toString().split( QLatin1Char( ' ' ), Qt::SkipEmptyParts );
		MapGridPlane_t plane;
		bool bOk = numbers.size() == 12;
		for ( int n = 0; bOk && n < 12; n++ )
		{
			const double flValue = numbers[ n ].toDouble( &bOk );
			( n < 3 ? plane.m_Origin : plane.m_Axes[ static_cast<std::size_t>( n / 3 - 1 ) ] )[ static_cast<std::size_t>( n % 3 ) ] = flValue;
		}
		m_Settings.m_WorldGrid = bOk ? plane : MapGridPlane_t{};
	}
	m_Settings.m_bSnapToGrid = scene.m_Map.m_ViewSettings.m_bSnapToGrid;
	m_pLoading->End();
	OfferRecovery();
	m_pParticles->Start( m_pDocument->GetGame(), QFileInfo{ m_szPath }.completeBaseName().toStdString() );
	m_pParticles->SetScene( m_pDocument->GetSharedScene() );
	m_pWorldProperties->Refresh();
	m_pLighting->Clear();
	m_pLighting->SetRadSources( m_pDocument->GetGame(), m_szPath.toStdString() );
	m_pLightingTimer->stop();
	m_pLightingScene.reset();
	m_pRenderData->SetLighting( nullptr );
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
		{
			p2D->Rebuild();
			p2D->Fit();
		}
		else if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->ResetCamera();
		}
		pView->update();
	}
	if ( auto *pGrid = findChild<QAction *>( QStringLiteral( "mapToggleGrid" ) ) )
	{
		pGrid->setChecked( m_Settings.m_bShowGrid );
	}
	if ( auto *pGrid = findChild<QAction *>( QStringLiteral( "mapToggle3DGrid" ) ) )
	{
		pGrid->setChecked( m_Settings.m_bShow3DGrid );
	}
	StartResources();
	UpdateGameStatus();
	FillNewObjects();
	std::size_t nErrors = 0;
	for ( const vt::map::Diagnostic_t &diagnostic : scene.m_Map.m_Diagnostics )
	{
		nErrors += diagnostic.m_nSeverity == vt::map::Diagnostic_t::Severity_t::SEVERITY_ERROR ? 1 : 0;
	}
	emit StatusMessage( tr( "%1: %2 solids, %3 entities%4" ).arg( GetTabTitle() ).arg( scene.m_Map.m_Solids.size() ).arg( scene.m_Map.m_Entities.size() ).arg( nErrors ? tr( ", %n problem(s) reading it", nullptr, static_cast<int>( nErrors ) ) : QString{} ) );
	UpdateStatus();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetTool( MapTool_t nTool )
{
	const bool bToolChanged = nTool != m_nTool;
	if ( nTool != m_nTool )
		m_pBrushEdit->Cancel();
	m_pPanels->SetAvailable( QStringLiteral( "brushEdit" ), nTool == MapTool_t::MAP_TOOL_BRUSH_EDIT );
	if ( nTool == MapTool_t::MAP_TOOL_BRUSH_EDIT )
		m_pPanels->ScrollTo( QStringLiteral( "brushEdit" ) );
	// A box the block tool was drawing waits while another tool is used, and comes back with it.
	const bool bLeavingBlock = m_nTool == MapTool_t::MAP_TOOL_BLOCK && nTool != MapTool_t::MAP_TOOL_BLOCK;
	const bool bEnteringBlock = m_nTool != MapTool_t::MAP_TOOL_BLOCK && nTool == MapTool_t::MAP_TOOL_BLOCK;
	if ( bLeavingBlock )
	{
		m_ParkedBox = m_NewBox;
		m_ParkedBoxPlane = m_NewBoxPlane;
	}
	AskTerrainLines();
	// Leaving the cordon tool keeps the box it drew (Hammer: pick another tool to finish); taking
	// it up shows the cordon there is.
	if ( m_nTool == MapTool_t::MAP_TOOL_CORDON && nTool != MapTool_t::MAP_TOOL_CORDON )
	{
		CommitCordon();
	}
	SetFacePickKey( {} );
	const bool bEnteringTexture = nTool == MapTool_t::MAP_TOOL_TEXTURE && m_nTool != MapTool_t::MAP_TOOL_TEXTURE;
	if ( bEnteringTexture )
		m_nToolBeforeTexture = m_nTool;
	m_nTool = nTool;
	if ( nTool == MapTool_t::MAP_TOOL_CORDON )
	{
		SetNewBox( GetCordonBox() );
	}
	const bool bTexture = nTool == MapTool_t::MAP_TOOL_TEXTURE;
	PlaceFaceEdit();
	if ( !bTexture && nTool != MapTool_t::MAP_TOOL_BRUSH_EDIT && !m_SelectedFaces.empty() )
	{
		SetSelectedFaces( {} );
	}
	if ( bEnteringTexture && m_SelectedFaces.empty() && m_pDocument->GetScene() )
	{
		// A brush picked before opening Face Edit supplies its faces, as in Hammer. Otherwise
		// its selection tint would promise painting permission the face selection didn't hold.
		SetSelectedFaces( vt::map::FacesOf( *m_pDocument->GetScene(), m_pDocument->GetSelection() ), true );
	}
	if ( bTexture )
	{
		m_pFaceEdit->Refresh();
	}
	// What a tool was making goes with it.
	if ( nTool != MapTool_t::MAP_TOOL_BLOCK && nTool != MapTool_t::MAP_TOOL_CORDON )
	{
		SetNewBox( std::nullopt );
	}
	if ( bEnteringBlock )
	{
		SetNewBox( std::exchange( m_ParkedBox, std::nullopt ), std::exchange( m_ParkedBoxPlane, std::nullopt ) );
	}
	// The block and entity tools make what New Objects picks: its tab comes up with them, as
	// Texture does with the texture tool.
	if ( bToolChanged && ( nTool == MapTool_t::MAP_TOOL_BLOCK || nTool == MapTool_t::MAP_TOOL_ENTITY ) )
	{
		m_pPanels->Reveal( QStringLiteral( "newObjects" ) );
	}
	if ( nTool != MapTool_t::MAP_TOOL_ENTITY )
	{
		SetEntityMarker( std::nullopt );
	}
	if ( nTool != MapTool_t::MAP_TOOL_CLIP )
	{
		SetClipLine( std::nullopt );
	}
	if ( nTool != MapTool_t::MAP_TOOL_VERTEX && !m_VertexHandles.empty() )
	{
		SetVertexHandles( {} );
	}
	for ( QAction *pAction : m_pTools->actions() )
	{
		pAction->setChecked( pAction->data().toInt() == static_cast<int>( nTool ) );
	}
	// Edit Mode's tools show only in Edit Mode; the rest of the time the tool bar ends at the
	// tools above them.
	const bool bBrushEdit = nTool == MapTool_t::MAP_TOOL_BRUSH_EDIT;
	if ( QToolBar *pBar = m_pToolHost->GetBar( QStringLiteral( "mapTools" ) ) )
		for ( QAction *pAction : pBar->actions() )
			if ( pAction->property( "mapToolSection" ).toBool() )
				pAction->setVisible( bBrushEdit );
	// The sprinkle settings are its tool's panel, as Face Edit is the texture tool's.
	const bool bSprinkle = nTool == MapTool_t::MAP_TOOL_SPRINKLE;
	const bool bWasSprinkle = m_pPanels->IsAvailable( QStringLiteral( "sprinkle" ) );
	m_pPanels->SetAvailable( QStringLiteral( "sprinkle" ), bSprinkle );
	if ( bSprinkle && !bWasSprinkle )
	{
		m_pSprinkle->SetEditorGrid( m_Settings.m_nGridSize );
		m_pPanels->ScrollTo( QStringLiteral( "sprinkle" ) );
	}
	// The spline tool's panel likewise; choosing the tool takes up a selected spline.
	const bool bSpline = nTool == MapTool_t::MAP_TOOL_SPLINE;
	const bool bWasSpline = m_pPanels->IsAvailable( QStringLiteral( "spline" ) );
	m_pPanels->SetAvailable( QStringLiteral( "spline" ), bSpline );
	m_pSplineTool->SetActive( bSpline );
	if ( bSpline && !bWasSpline )
	{
		m_pPanels->ScrollTo( QStringLiteral( "spline" ) );
	}
	// The physics tool's: leaving it stops a simulation, keeping where things landed.
	const bool bPhysics = nTool == MapTool_t::MAP_TOOL_PHYSICS;
	const bool bWasPhysics = m_pPanels->IsAvailable( QStringLiteral( "physics" ) );
	m_pPanels->SetAvailable( QStringLiteral( "physics" ), bPhysics );
	m_pPhysicsTool->SetActive( bPhysics );
	if ( bPhysics && !bWasPhysics )
	{
		m_pPanels->ScrollTo( QStringLiteral( "physics" ) );
	}
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->UpdateCursor();
		}
		else if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
		{
			if ( nTool != MapTool_t::MAP_TOOL_CAMERA )
				p2D->CancelCameraDrag();
			if ( bToolChanged )
				p2D->ToolChanged();
		}
	}
	emit m_pBrushEdit->ToolChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::showEvent( QShowEvent *pEvent )
{
	QWidget::showEvent( pEvent );
	if ( !m_SideState.isEmpty() )
		SetSideState( m_SideState );
	PlaceFaceEdit();
}

//-----------------------------------------------------------------------------
// Purpose: Stop a looping preview when the user leaves the map tab.
//-----------------------------------------------------------------------------
void CMapEditor::hideEvent( QHideEvent *pEvent )
{
	StopPropertySound();
	QWidget::hideEvent( pEvent );
}

//-----------------------------------------------------------------------------
// Purpose: The palette changed (the desktop went light or dark): the icons follow its text.
//-----------------------------------------------------------------------------
void CMapEditor::changeEvent( QEvent *pEvent )
{
	QWidget::changeEvent( pEvent );
	if ( pEvent->type() == QEvent::PaletteChange )
	{
		RefreshIcons();
	}
}

//-----------------------------------------------------------------------------
// Purpose: A box on the side (the block tool's Faces, the material, a panel's number) passes
//          Enter on once it has taken what was typed. It then means what it means in a view
//          (create the block, place the entity, clip), and the keys go back to the view,
//          instead of the box keeping them with its text selected. Object Properties keeps
//          Enter for its own keys, and lists keep it for their editors.
//-----------------------------------------------------------------------------
void CMapEditor::keyPressEvent( QKeyEvent *pEvent )
{
	QWidget *pFocus = QApplication::focusWidget();
	const bool bEnter = ( pEvent->key() == Qt::Key_Return || pEvent->key() == Qt::Key_Enter ) && ( pEvent->modifiers() & ~Qt::KeypadModifier ) == Qt::NoModifier;
	const bool bBox = qobject_cast<QLineEdit *>( pFocus ) || qobject_cast<QAbstractSpinBox *>( pFocus ) || qobject_cast<QComboBox *>( pFocus );
	bool bOwn = false;
	for ( QWidget *p = pFocus; p && p != this; p = p->parentWidget() )
	{
		bOwn = bOwn || qobject_cast<CMapProperties *>( p ) || qobject_cast<QAbstractItemView *>( p );
	}
	CMapView *pView = m_pActiveView;
	if ( !pView && !GetViews().empty() )
	{
		pView = GetViews().front();
	}
	if ( !bEnter || !bBox || bOwn || !pView || !m_pSidePanel->isAncestorOf( pFocus ) )
	{
		QWidget::keyPressEvent( pEvent );
		return;
	}
	pView->setFocus( Qt::OtherFocusReason );
	if ( !pView->Run( MapAction_t::MAP_ACTION_ENTER ) )
	{
		RunAction( MapAction_t::MAP_ACTION_ENTER, pView );
	}
	pEvent->accept();
}

//-----------------------------------------------------------------------------
// Purpose: An icon of ours in the colour it is drawn in now.
//-----------------------------------------------------------------------------
QIcon CMapEditor::EditorIcon( MapIcon_t nIcon ) const
{
	return MakeMapIcon( nIcon, MapIconColor( nIcon, palette().buttonText().color() ) );
}

//-----------------------------------------------------------------------------
// Purpose: Gives an action or a button its icon and remembers which it is, for RefreshIcons.
//-----------------------------------------------------------------------------
QIcon CMapEditor::TagIcon( QObject *pObject, MapIcon_t nIcon )
{
	const QIcon icon = EditorIcon( nIcon );
	if ( !pObject )
	{
		return icon;
	}
	pObject->setProperty( "mapIcon", static_cast<int>( nIcon ) );
	if ( auto *pAction = qobject_cast<QAction *>( pObject ) )
	{
		pAction->setIcon( icon );
	}
	else if ( auto *pButton = qobject_cast<QAbstractButton *>( pObject ) )
	{
		pButton->setIcon( icon );
	}
	return icon;
}

//-----------------------------------------------------------------------------
// Purpose: Draws every tagged icon again: the palette or the coloured icons preference changed.
//-----------------------------------------------------------------------------
void CMapEditor::RefreshIcons()
{
	for ( QObject *pObject : findChildren<QObject *>() )
	{
		const QVariant icon = pObject->property( "mapIcon" );
		if ( icon.isValid() )
		{
			TagIcon( pObject, static_cast<MapIcon_t>( icon.toInt() ) );
		}
	}
	UpdateProblemsTab();
}

//-----------------------------------------------------------------------------
// Purpose: The Check for Problems tab shows how many errors the last check found (or warnings,
//          when there are none) on its icon.
//-----------------------------------------------------------------------------
void CMapEditor::UpdateProblemsTab()
{
	QToolButton *pTab = m_pPanels->GetTab( QStringLiteral( "problems" ) );
	if ( !pTab )
		return;
	const QIcon base = EditorIcon( MapIcon_t::MAP_ICON_PROBLEMS );
	const int nCount = m_nProblemErrors > 0 ? m_nProblemErrors : m_nProblemWarnings;
	if ( nCount == 0 )
	{
		pTab->setIcon( base );
		return;
	}
	QPixmap pixmap = base.pixmap( 32, 32 );
	QPainter painter( &pixmap );
	painter.setRenderHint( QPainter::Antialiasing );
	const QRectF badge( 15, 15, 17, 17 );
	painter.setPen( Qt::NoPen );
	painter.setBrush( m_nProblemErrors > 0 ? mapstyle::PROBLEM_ERROR : mapstyle::PROBLEM_WARNING );
	painter.drawEllipse( badge );
	QFont font = painter.font();
	font.setPixelSize( 11 );
	font.setBold( true );
	painter.setFont( font );
	painter.setPen( Qt::white );
	painter.drawText( badge, Qt::AlignCenter, nCount > 99 ? QStringLiteral( "99" ) : QString::number( nCount ) );
	painter.end();
	pTab->setIcon( QIcon( pixmap ) );
	pTab->setToolTip( tr( "Check for Problems: %1, %2" ).arg( tr( "%n error(s)", nullptr, m_nProblemErrors ), tr( "%n warning(s)", nullptr, m_nProblemWarnings ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: Face Edit is the texture tool's: under the Texture panel (in the side, or in its
//          window) only with its tool, the panel brought up when the tool comes on. It is far
//          wider than the other panels; while it is away the side needn't be.
//-----------------------------------------------------------------------------
void CMapEditor::PlaceFaceEdit()
{
	if ( !m_pFaceEditFold )
		return; // the panels aren't made yet
	const bool bTexture = m_nTool == MapTool_t::MAP_TOOL_TEXTURE;
	const bool bWasThere = m_pFaceEditFold->isVisibleTo( m_pFaceEditFold->parentWidget() );
	m_pFaceEditFold->setVisible( bTexture );
	m_pFaceEditHolder->setVisible( bTexture && m_pFaceEditFold->isChecked() );
	if ( bTexture && !bWasThere )
	{
		m_pPanels->Reveal( QStringLiteral( "texture" ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The window Face Edit is in when the Texture panel is in one of its own, else none.
//-----------------------------------------------------------------------------
QWidget *CMapEditor::GetFaceEditWindow() const
{
	return m_pPanels->GetWindow( QStringLiteral( "texture" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapPane *CMapEditor::GetPane( int nIndex ) const
{
	return m_Panes[ static_cast<std::size_t>( nIndex ) ];
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<CMapView *> CMapEditor::GetViews() const
{
	std::vector<CMapView *> views;
	for ( CMapPane *pPane : m_Panes )
	{
		if ( pPane && pPane->GetView() )
		{
			views.push_back( pPane->GetView() );
		}
	}
	return views;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapPane *CMapEditor::PaneOf( const CMapView *pView ) const
{
	for ( CMapPane *pPane : m_Panes )
	{
		if ( pPane->GetView() == pView )
		{
			return pPane;
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetActiveView( CMapView *pView )
{
	m_pActiveView = pView;
	if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
	{
		ShowZoom( p2D->GetZoom() );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ViewTypeChanged( CMapView *pView )
{
	if ( CMapPane *pPane = PaneOf( pView ) )
	{
		pPane->UpdateCaption();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ShowCursor( const QString &szAt )
{
	m_pStatusCursor->setText( szAt );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ShowZoom( double flZoom )
{
	m_pStatusZoom->setText( tr( "Zoom: %1" ).arg( flZoom, 0, 'f', flZoom < 1.0 ? 3 : 2 ) );
}

//-----------------------------------------------------------------------------
// Purpose: The selection as Hammer's status bar puts it, and its size.
//-----------------------------------------------------------------------------
void CMapEditor::UpdateStatus()
{
	m_pStatusGrid->setText( tr( "Snap: %1 Grid: %2" ).arg( m_Settings.m_bSnapToGrid ? tr( "On" ) : tr( "Off" ) ).arg( m_Settings.m_nGridSize ) );
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	if ( !pScene || selection.empty() )
	{
		m_pStatusSelection->clear();
		m_pStatusSize->clear();
		return;
	}
	// One object, or one entity with its solids, is named; more are counted.
	std::vector<int> entities;
	bool bWorld = false;
	for ( const std::uint32_t n : selection )
	{
		const int nEntity = pScene->GetObjectEntity( n );
		if ( nEntity < 0 )
		{
			bWorld = true;
		}
		else if ( std::ranges::find( entities, nEntity ) == entities.end() )
		{
			entities.push_back( nEntity );
		}
	}
	if ( !bWorld && entities.size() == 1 )
	{
		const vt::map::Entity_t &entity = pScene->m_Map.m_Entities[ static_cast<std::size_t>( entities.front() ) ];
		const std::string_view szClass = entity.GetClassname();
		const std::string_view szName = entity.GetValue( "targetname" );
		QString szText = QString::fromUtf8( szClass.data(), static_cast<qsizetype>( szClass.size() ) );
		if ( !szName.empty() )
		{
			szText += QStringLiteral( " - " ) + QString::fromUtf8( szName.data(), static_cast<qsizetype>( szName.size() ) );
		}
		m_pStatusSelection->setText( szText );
	}
	else if ( bWorld && entities.empty() && selection.size() == 1 )
	{
		m_pStatusSelection->setText( tr( "solid (id %1)" ).arg( pScene->GetObjectId( selection.front() ) ) );
	}
	else
	{
		m_pStatusSelection->setText( tr( "%n object(s) selected", nullptr, static_cast<int>( selection.size() ) ) );
	}
	m_pStatusSelection->setToolTip( m_pStatusSelection->text() );
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	if ( !bounds.IsEmpty() )
	{
		const vt::map::Point_t size = bounds.GetSize();
		m_pStatusSize->setText( QStringLiteral( "%1w %2l %3h" ).arg( std::lround( size[ 0 ] ) ).arg( std::lround( size[ 1 ] ) ).arg( std::lround( size[ 2 ] ) ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetFogController( int nId )
{
	if ( m_Settings.m_nFogController == nId )
		return;
	m_Settings.m_nFogController = nId;
	SettingsChanged();
	emit FogControllerChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetCullChoices( const MapViewSettings_t &choices )
{
	m_Settings.m_bPortalCull = choices.m_bPortalCull;
	m_Settings.m_bCullAreaportals = choices.m_bCullAreaportals;
	m_Settings.m_bCullOccluders = choices.m_bCullOccluders;
	m_Settings.m_bCullVis = choices.m_bCullVis;
	m_Settings.m_bShowHintSkip = choices.m_bShowHintSkip;
	QSettings settings;
	settings.setValue( QStringLiteral( "map/portalCull" ), m_Settings.m_bPortalCull );
	settings.setValue( QStringLiteral( "map/cullAreaportals" ), m_Settings.m_bCullAreaportals );
	settings.setValue( QStringLiteral( "map/cullOccluders" ), m_Settings.m_bCullOccluders );
	settings.setValue( QStringLiteral( "map/cullVis" ), m_Settings.m_bCullVis );
	settings.setValue( QStringLiteral( "map/cullShowHintSkip" ), m_Settings.m_bShowHintSkip );
	SettingsChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetCut2D( const MapViewCut_t &cut )
{
	if ( cut == m_Settings.m_Cut2D )
		return;
	m_Settings.m_Cut2D = cut;
	// The 3D views draw everything: only the 2D ones change.
	for ( CMapView *pView : GetViews() )
		if ( qobject_cast<CMapView2D *>( pView ) )
			pView->update();
	emit Cut2DChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SettingsChanged()
{
	for ( const auto &[ pAction, pSetting ] : m_SettingActions )
	{
		pAction->setChecked( *pSetting );
	}
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->Redraw();
			p3D->RedrawLabels();
		}
		pView->update();
	}
	UpdateStatus();
}

//-----------------------------------------------------------------------------
// Purpose: Preferences > Maps: the 2D views' options and the 3D skybox (the views' own toggles
//          start over from them), and how big textures are read.
//-----------------------------------------------------------------------------
void CMapEditor::TakePreferences()
{
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	m_Settings.m_bDrawVertices = preferences.m_bDrawVertices;
	m_Settings.m_bCenterHandles = preferences.m_bCenterHandles;
	m_Settings.m_bTextureLock = preferences.m_bTextureLock;
	m_Settings.m_bScaleLock = preferences.m_bScaleLock;
	m_Settings.m_bPivot = preferences.m_bPivot;
	m_Settings.m_bModels2D = preferences.m_bModels2D;
	m_Settings.m_bUseGroupColors = preferences.m_bGroupColors;
	m_Settings.m_bSkybox3D = preferences.m_bSkybox3D;
	m_Settings.m_bSky2D = preferences.m_bSky2D;
	m_Settings.m_bSkyFaces = preferences.m_bSkyFaces;
	m_Settings.m_bOriginAxes = preferences.m_bOriginAxes;
	m_Settings.m_bEntityLabels = QSettings().value( QStringLiteral( "map/entityLabels3D" ), false ).toBool();
	m_Settings.m_bEntityLabelsFront = QSettings().value( QStringLiteral( "map/entityLabelsFront" ), false ).toBool();
	{
		const QSettings settings;
		m_Settings.m_bPortalCull = settings.value( QStringLiteral( "map/portalCull" ), false ).toBool();
		m_Settings.m_bCullAreaportals = settings.value( QStringLiteral( "map/cullAreaportals" ), true ).toBool();
		m_Settings.m_bCullOccluders = settings.value( QStringLiteral( "map/cullOccluders" ), true ).toBool();
		m_Settings.m_bCullVis = settings.value( QStringLiteral( "map/cullVis" ), true ).toBool();
		m_Settings.m_bShowHintSkip = settings.value( QStringLiteral( "map/cullShowHintSkip" ), false ).toBool();
	}
	m_Settings.m_bFog = preferences.m_bFog;
	m_Settings.m_bHideSmallGrid = preferences.m_bHideSmallGrid;
	m_Settings.m_nHighlightEvery = preferences.m_nHighlightEvery;
	m_nTextureSize = preferences.m_nTextureSize;
}

//-----------------------------------------------------------------------------
// Purpose: The preferences changed while the map is open.
//-----------------------------------------------------------------------------
void CMapEditor::PreferencesChanged()
{
	const int nTextureSize = m_nTextureSize;
	TakePreferences();
	PlaceFaceEdit();
	m_pPanels->SetOnePanel( CPreferences::Instance().GetMapPreferences().m_bOnePanel );
	// Models switched to play start now; switched off, the next frame stands them still.
	if ( IsAnimatingModels() && !m_pAnimationTimer->isActive() )
		m_pAnimationTimer->start();
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->ApplyPreferences();
		}
	}
	if ( nTextureSize != m_nTextureSize && m_pDocument->IsLoaded() )
	{
		StartResources();
	}
	UpdateAutosaveTimer();
	RefreshKeyTips();
	RefreshIcons();
	SettingsChanged();
}

//-----------------------------------------------------------------------------
// Purpose: A tooltip that names the action's key, kept up to date as the keys change.
//-----------------------------------------------------------------------------
void CMapEditor::SetKeyTip( QObject *pObject, const QString &szName, MapAction_t nAction )
{
	pObject->setProperty( "mapKeyName", szName );
	pObject->setProperty( "mapKeyAction", static_cast<int>( nAction ) );
	const QString szTip = nAction == MapAction_t::MAP_ACTION_COUNT ? szName : MapActionTip( szName, nAction );
	if ( auto *pAction = qobject_cast<QAction *>( pObject ) )
		pAction->setToolTip( szTip );
	else if ( auto *pWidget = qobject_cast<QWidget *>( pObject ) )
		pWidget->setToolTip( szTip );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::RefreshKeyTips()
{
	for ( QObject *pObject : findChildren<QObject *>() )
	{
		const QVariant action = pObject->property( "mapKeyAction" );
		if ( action.isValid() )
			SetKeyTip( pObject, pObject->property( "mapKeyName" ).toString(), static_cast<MapAction_t>( action.toInt() ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::UpdateAutosaveTimer()
{
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	if ( !preferences.m_bAutosave )
	{
		m_pAutosaveTimer->stop();
		return;
	}
	const int nInterval = std::max( 1, preferences.m_nAutosaveMinutes ) * 60 * 1000;
	if ( !m_pAutosaveTimer->isActive() || m_pAutosaveTimer->interval() != nInterval )
	{
		m_pAutosaveTimer->start( nInterval );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A new map gets its autosave's name (and the lock that marks it in use) when it is
//          first written.
//-----------------------------------------------------------------------------
QString CMapEditor::GetAutosavePath() const
{
	// A compiled map's autosave goes with the game files' (not beside the map, in a game's folder).
	return MapAutosavePath( m_szPath, m_bFromGame || IsCompiled(), m_szNewAutosaveKey );
}

//-----------------------------------------------------------------------------
// Purpose: The text written is what Save would write, so recovering it is as lossless as
//          opening the saved map.
//-----------------------------------------------------------------------------
bool CMapEditor::Autosave()
{
	if ( !m_pDocument->IsLoaded() || !m_pDocument->IsModified() || m_pDocument->IsPreviewing() || IsOfferingRecovery() )
	{
		return false;
	}
	if ( m_szPath.isEmpty() && m_szNewAutosaveKey.isEmpty() )
	{
		AdoptAutosave( MapAutosavePath( {}, false, NewMapAutosaveKey() ) );
	}
	const std::string szText = vt::map::WriteVmf( m_pDocument->GetScene()->m_Map );
	QString szError;
	if ( !WriteMapAutosave( GetAutosavePath(), szText, &szError ) )
	{
		emit StatusMessage( tr( "Could not autosave %1: %2" ).arg( QDir::fromNativeSeparators( GetAutosavePath() ), szError ) );
		return false;
	}
	m_bAutosaveOurs = true;
	emit StatusMessage( tr( "Autosaved %1" ).arg( GetFileName() ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::AdoptAutosave( const QString &szAutosave )
{
	QString szKey = QFileInfo{ szAutosave }.fileName();
	szKey.chop( static_cast<qsizetype>( std::string_view{ ".vmf.autosave" }.size() ) );
	m_szNewAutosaveKey = szKey;
	QDir{}.mkpath( QFileInfo{ szAutosave }.absolutePath() );
	m_pAutosaveLock = std::make_unique<QLockFile>( szAutosave + QStringLiteral( ".lock" ) );
	m_pAutosaveLock->setStaleLockTime( 0 );
	static_cast<void>( m_pAutosaveLock->tryLock( 0 ) );
	m_bAutosaveOurs = true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::IsOfferingRecovery() const
{
	return !m_szOfferedAutosave.isEmpty();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::OfferRecovery()
{
	m_szOfferedAutosave.clear();
	m_pRecoveryBar->hide();
	if ( m_pDocument->IsRecovered() )
	{
		return;
	}
	const QString szAutosave = RecoverableAutosave( m_szPath, m_bFromGame );
	if ( szAutosave.isEmpty() )
	{
		return;
	}
	m_szOfferedAutosave = szAutosave;
	const QDateTime when = QFileInfo{ szAutosave }.lastModified();
	m_pRecoveryText->setText( tr( "There is an autosave of %1 from %2, newer than the file: the map wasn't saved before the last close (a crash?). "
								  "Autosave waits until you choose." )
			.arg( GetFileName(), QLocale{}.toString( when, QLocale::ShortFormat ) ) );
	m_pRecoveryBar->show();
}

//-----------------------------------------------------------------------------
// Purpose: The autosave read as the map, marked modified until it is saved over the file.
//-----------------------------------------------------------------------------
void CMapEditor::RecoverAutosave()
{
	if ( m_szOfferedAutosave.isEmpty() )
	{
		return;
	}
	QFile file( m_szOfferedAutosave );
	if ( !file.open( QIODevice::ReadOnly ) )
	{
		QMessageBox::warning( this, tr( "Recover" ), tr( "Could not read %1:\n%2" ).arg( QDir::fromNativeSeparators( m_szOfferedAutosave ), file.errorString() ) );
		return;
	}
	const QByteArray bytes = file.readAll();
	CMapDocument::Source_t source = m_LastSource;
	source.m_Text.assign( bytes.begin(), bytes.end() );
	source.m_bRecovered = true;
	m_szOfferedAutosave.clear();
	m_pRecoveryBar->hide();
	m_bAutosaveOurs = true;
	Load( std::move( source ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::DeleteOfferedAutosave()
{
	if ( !m_szOfferedAutosave.isEmpty() )
	{
		QFile::remove( m_szOfferedAutosave );
	}
	m_szOfferedAutosave.clear();
	m_pRecoveryBar->hide();
}

//-----------------------------------------------------------------------------
// Purpose: An autosave this tab didn't write (one still offered) is left alone.
//-----------------------------------------------------------------------------
void CMapEditor::RemoveAutosave()
{
	if ( m_bAutosaveOurs )
	{
		QFile::remove( GetAutosavePath() );
		m_bAutosaveOurs = false;
	}
	if ( m_pAutosaveLock )
	{
		m_pAutosaveLock->unlock();
		m_pAutosaveLock.reset();
	}
	m_szNewAutosaveKey.clear();
}

//-----------------------------------------------------------------------------
// Purpose: The window starts where the configs are: the map's addons/stripper/maps, else the
//          game's.
//-----------------------------------------------------------------------------
void CMapEditor::ImportStripperConfig()
{
	if ( !m_pDocument->IsLoaded() )
	{
		return;
	}
	std::filesystem::path start;
	if ( !m_szPath.isEmpty() && !m_bFromGame )
	{
		start = vt::bsp::StripperMapConfigPath( m_szPath.toStdString() ).parent_path();
	}
	if ( ( start.empty() || !std::filesystem::is_directory( start ) ) && m_pDocument->GetGame() )
	{
		const std::filesystem::path game = m_pDocument->GetGame()->m_GameDir;
		start = std::filesystem::is_directory( game / "addons/stripper/maps" ) ? game / "addons/stripper/maps" : std::filesystem::is_directory( game / "addons/stripper" ) ? game / "addons/stripper"
																																										   : std::filesystem::path{};
	}
	const QStringList files = AskOpenFiles( this, tr( "Import Stripper Config" ), start.empty() ? QString{} : QString::fromStdString( start.string() ), tr( "Stripper:Source configs (*.cfg);;All files (*)" ) );
	if ( files.isEmpty() )
	{
		return;
	}
	QString szMessage;
	if ( !ImportStripperFiles( files, &szMessage ) )
	{
		QMessageBox::information( this, tr( "Import Stripper Config" ), szMessage );
		return;
	}
	emit StatusMessage( szMessage );
}

//-----------------------------------------------------------------------------
// Purpose: One undo step; the added entities end up selected, the filtered ones hidden.
//-----------------------------------------------------------------------------
bool CMapEditor::ImportStripperFiles( QStringList files, QString *pMessage )
{
	const auto say = [ pMessage ]( const QString &szText ) {
		if ( pMessage )
			*pMessage = szText;
	};
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || files.isEmpty() )
	{
		say( tr( "Nothing to import." ) );
		return false;
	}
	// Stripper reads the global filters before the map's own.
	std::ranges::stable_partition( files, []( const QString &szFile ) { return QFileInfo{ szFile }.fileName().compare( QStringLiteral( "global_filters.cfg" ), Qt::CaseInsensitive ) == 0; } );
	std::vector<vt::bsp::StripperConfig_t> configs;
	QStringList names;
	QStringList problems;
	for ( const QString &szFile : files )
	{
		QFile file( szFile );
		if ( !file.open( QIODevice::ReadOnly ) )
		{
			say( tr( "Could not read %1: %2" ).arg( QDir::fromNativeSeparators( szFile ), file.errorString() ) );
			return false;
		}
		const QByteArray bytes = file.readAll();
		const QString szName = QFileInfo{ szFile }.fileName();
		configs.push_back( vt::bsp::ParseStripper( std::string_view{ bytes.constData(), static_cast<std::size_t>( bytes.size() ) }, szName.toStdString() ) );
		for ( const std::string &szProblem : configs.back().m_Problems )
			problems << QString::fromStdString( szProblem );
		names << szName;
	}
	const vt::map::StripperImport_t import = vt::map::ImportStripper( *pScene, configs, names.join( QStringLiteral( ", " ) ).toStdString() );
	if ( import.m_Edit.IsEmpty() )
	{
		say( tr( "%1 changes nothing in this map." ).arg( names.join( QStringLiteral( ", " ) ) ) + ( problems.isEmpty() ? QString{} : QLatin1Char( '\n' ) + problems.join( QLatin1Char( '\n' ) ) ) );
		return false;
	}
	m_pDocument->Edit( import.m_Edit, tr( "Import Stripper Config" ), import.m_Added.empty() ? std::nullopt : std::optional{ import.m_Added } );
	say( tr( "Stripper (%1): %2 added, %3 modified, %4 filtered out (hidden in their visgroup)" ).arg( names.join( QStringLiteral( ", " ) ) ).arg( import.m_nAdded ).arg( import.m_nModified ).arg( import.m_nRemoved ) + ( problems.isEmpty() ? QString{} : tr( "; %n problem(s) reading it", nullptr, static_cast<int>( problems.size() ) ) ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's Go to Brush Number: selects the solid (or entity) with that id.
//-----------------------------------------------------------------------------
void CMapEditor::GoToBrush()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return;
	}
	bool bOk = false;
	const int nId = QInputDialog::getInt( this, tr( "Go to Brush Number" ), tr( "Solid or entity id:" ), 0, 0, std::numeric_limits<int>::max(), 1, &bOk );
	if ( !bOk )
	{
		return;
	}
	GoToObjectId( nId );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetClipLine( std::optional<ClipLine_t> line )
{
	m_ClipLine = line;
	m_pClipPreview.reset();
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( const std::optional<vt::map::Plane_t> plane = GetClipPlane(); plane && pScene && !m_pDocument->GetSelection().empty() )
	{
		// What the cut would leave, for the views to outline in white.
		const vt::map::MapEdit_t edit = vt::map::ClipObjects( *pScene, m_pDocument->GetSelection(), *plane, m_nClipMode, nullptr );
		if ( !edit.IsEmpty() )
		{
			m_pClipPreview = vt::map::ApplyEdit( *pScene, edit );
		}
	}
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetClipMode( vt::map::ClipKeep_t nMode )
{
	m_nClipMode = nMode;
	SetClipLine( m_ClipLine );
	emit StatusMessage( nMode == vt::map::ClipKeep_t::CLIP_KEEP_FRONT ? tr( "Clip: keeping the front" ) : nMode == vt::map::ClipKeep_t::CLIP_KEEP_BACK ? tr( "Clip: keeping the back" )
																																					   : tr( "Clip: keeping both (split)" ) );
}

//-----------------------------------------------------------------------------
// Purpose: The plane through the line, standing on the view's plane: its normal is the line's
//          direction turned a quarter in that plane (to the line's left as drawn), so the
//          front is to the left of a line drawn left to right... from the line's start toward
//          its end, the front lies to the left.
//-----------------------------------------------------------------------------
std::optional<vt::map::Plane_t> CMapEditor::GetClipPlane() const
{
	if ( !m_ClipLine )
	{
		return std::nullopt;
	}
	vt::map::Point_t axis{};
	if ( m_ClipLine->m_bThreePoints )
	{
		if ( !m_ClipLine->m_Third )
			return std::nullopt;
		axis = vt::map::Subtract( *m_ClipLine->m_Third, m_ClipLine->m_From );
	}
	else if ( m_ClipLine->m_NormalAxis )
		axis = *m_ClipLine->m_NormalAxis;
	else
		axis[ static_cast<std::size_t>( std::clamp( m_ClipLine->m_nAxis, 0, 2 ) ) ] = 1.0;
	const vt::map::Point_t along = vt::map::Subtract( m_ClipLine->m_To, m_ClipLine->m_From );
	if ( vt::map::Length( along ) < 1e-6 )
	{
		return std::nullopt;
	}
	const auto cross = vt::map::Cross( axis, along );
	if ( vt::map::Length( cross ) < 1e-6 )
		return std::nullopt;
	const vt::map::Point_t normal = vt::map::Normalized( cross );
	return vt::map::Plane_t{ normal, vt::map::Dot( normal, m_ClipLine->m_From ) };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ApplyClip()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::optional<vt::map::Plane_t> plane = GetClipPlane();
	if ( !pScene || !plane || m_pDocument->GetSelection().empty() )
	{
		return;
	}
	std::vector<std::uint32_t> after = m_pDocument->GetSelection();
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::ClipObjects( *pScene, m_pDocument->GetSelection(), *plane, m_nClipMode, &added );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( tr( "The clip line misses the selection" ) );
		return;
	}
	after.insert( after.end(), added.begin(), added.end() );
	SetClipLine( std::nullopt );
	m_pDocument->Edit( std::move( edit ), m_nClipMode == vt::map::ClipKeep_t::CLIP_KEEP_BOTH ? tr( "Split" ) : tr( "Clip" ), std::move( after ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::Carve()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_pDocument->GetSelection().empty() )
	{
		return;
	}
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	vt::map::CarveOptions_t options;
	options.m_nStyle = preferences.m_nCarve == MapCarve_t::MAP_CARVE_BOX_FIRST ? vt::map::CarveStyle_t::CARVE_STYLE_BOX_FIRST : preferences.m_nCarve == MapCarve_t::MAP_CARVE_HAMMER ? vt::map::CarveStyle_t::CARVE_STYLE_HAMMER
		: preferences.m_nCarve == MapCarve_t::MAP_CARVE_FAN                                                                                                                          ? vt::map::CarveStyle_t::CARVE_STYLE_FAN
																																													 : vt::map::CarveStyle_t::CARVE_STYLE_AUTO;
	options.m_bGroup = preferences.m_bGroupCarve;
	options.m_flGrid = m_Settings.m_bSnapToGrid ? static_cast<double>( m_Settings.m_nGridSize ) : 0.0;
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::CarveObjects( *pScene, m_pDocument->GetSelection(), &added, options );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( WhyNothingCarved( *pScene ) );
		return;
	}
	m_pDocument->Edit( std::move( edit ), tr( "Carve" ), m_pDocument->GetSelection() );
}

//-----------------------------------------------------------------------------
// Purpose: Carve cuts the selection out of what isn't selected. When it cut nothing, the two
//          usual reasons: the brush to cut was selected too, or the carving brush only touches
//          it (a shape drawn on a face in the 3D view stands on the face, out of the brush).
//-----------------------------------------------------------------------------
QString CMapEditor::WhyNothingCarved( const vt::map::CScene &scene ) const
{
	const std::vector<std::uint32_t> carving = vt::map::ObjectsOf( scene, m_pDocument->GetSelection() ).m_Solids;
	// Overlapping by more than a hair on every axis; touching shares a face or an edge only.
	const auto overlaps = []( const vt::map::Box_t &a, const vt::map::Box_t &b ) {
		for ( std::size_t i = 0; i < 3; i++ )
			if ( std::min( a.m_Maxs[ i ], b.m_Maxs[ i ] ) - std::max( a.m_Mins[ i ], b.m_Mins[ i ] ) <= 1e-3 )
				return false;
		return true;
	};
	bool bTouching = false;
	bool bSelectedOverlap = false;
	for ( std::uint32_t nSolid = 0; nSolid < scene.m_Map.m_Solids.size(); nSolid++ )
	{
		if ( scene.m_Map.m_Solids[ nSolid ].m_bDeleted )
			continue;
		const bool bSelected = std::ranges::find( carving, nSolid ) != carving.end();
		for ( const std::uint32_t nCarver : carving )
		{
			if ( nCarver == nSolid )
				continue;
			const vt::map::Box_t &a = scene.m_Solids[ nCarver ].m_Bounds;
			const vt::map::Box_t &b = scene.m_Solids[ nSolid ].m_Bounds;
			if ( bSelected && overlaps( a, b ) )
				bSelectedOverlap = true;
			else if ( !bSelected && a.Intersects( b ) )
				bTouching = true;
		}
	}
	if ( bSelectedOverlap )
		return tr( "Nothing carved: Carve cuts the selection out of the brushes not selected. Select only the brush to cut with" );
	if ( bTouching )
		return tr( "Nothing carved: the selection only touches the brushes beside it. Move it into the brush to cut (a shape drawn on a face in the 3D view stands on it)" );
	return tr( "The selection overlaps nothing to carve" );
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's dialog: one number, the wall's width (negative builds outward).
//-----------------------------------------------------------------------------
void CMapEditor::MakeHollow()
{
	if ( m_pDocument->GetSelection().empty() )
	{
		return;
	}
	bool bOk = false;
	const int nWidth = QInputDialog::getInt( this, tr( "Make Hollow" ), tr( "Wall width (a negative width builds the walls outside):" ), 32, -4096, 4096, 1, &bOk );
	if ( bOk )
	{
		MakeHollow( nWidth );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::MakeHollow( double flWallWidth )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_pDocument->GetSelection().empty() )
	{
		return;
	}
	std::vector<std::uint32_t> after = m_pDocument->GetSelection();
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::HollowObjects( *pScene, m_pDocument->GetSelection(), flWallWidth, &added );
	if ( edit.IsEmpty() )
	{
		return;
	}
	after.insert( after.end(), added.begin(), added.end() );
	m_pDocument->Edit( std::move( edit ), tr( "Make Hollow" ), std::move( after ) );
}

//-----------------------------------------------------------------------------
// Purpose: Hammer asks which class with Object Properties; a list of the game data's brush
//          classes does here, the configuration's default (func_detail) first.
//-----------------------------------------------------------------------------
void CMapEditor::TieToEntity()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	if ( !pScene || selection.empty() )
	{
		return;
	}
	QStringList classes;
	for ( const auto &[ szLower, fgdClass ] : pScene->m_pFgd ? pScene->m_pFgd->GetClasses() : std::map<std::string, vt::map::FgdClass_t>{} )
	{
		if ( fgdClass.m_nKind == vt::map::FgdClassKind_t::FGD_CLASS_KIND_SOLID )
		{
			classes << QString::fromStdString( fgdClass.m_szName );
		}
	}
	const QString szDefault = QString::fromStdString( m_pDocument->GetDefaults().m_szSolidEntity );
	classes.removeAll( szDefault );
	classes.prepend( szDefault );
	bool bOk = false;
	const QString szClass = QInputDialog::getItem( this, tr( "Tie to Entity" ), tr( "Class:" ), classes, 0, true, &bOk ).trimmed();
	if ( bOk && !szClass.isEmpty() )
	{
		TieToEntity( szClass );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::TieToEntity( const QString &szClass )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	if ( !pScene || selection.empty() )
	{
		return;
	}
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::TieToEntity( *pScene, selection, szClass.toStdString(), &added );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( tr( "Select brushes to tie to an entity" ) );
		return;
	}
	m_pDocument->Edit( std::move( edit ), tr( "Tie to Entity" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::MoveToWorld()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_pDocument->GetSelection().empty() )
	{
		return;
	}
	vt::map::MapEdit_t edit = vt::map::MoveToWorld( *pScene, m_pDocument->GetSelection() );
	std::vector<std::uint32_t> keep;
	for ( const auto &[ nSolid, solid ] : edit.m_Solids )
	{
		keep.push_back( pScene->SolidObject( nSolid ) );
	}
	if ( !edit.IsEmpty() )
	{
		m_pDocument->Edit( std::move( edit ), tr( "Move to World" ), std::move( keep ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::GroupSelection( bool bGroup )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_pDocument->GetSelection().empty() )
	{
		return;
	}
	vt::map::MapEdit_t edit = bGroup ? vt::map::GroupObjects( *pScene, m_pDocument->GetSelection(), nullptr ) : vt::map::UngroupObjects( *pScene, m_pDocument->GetSelection() );
	if ( !edit.IsEmpty() )
	{
		m_pDocument->Edit( std::move( edit ), bGroup ? tr( "Group" ) : tr( "Ungroup" ), m_pDocument->GetSelection() );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::GoToObjectId( int nId )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	for ( std::uint32_t n = 0; pScene && n < pScene->GetObjectCount(); n++ )
	{
		if ( pScene->GetObjectId( n ) == nId && !pScene->IsDeleted( n ) )
		{
			m_pDocument->SetSelection( m_pDocument->Expand( n ) );
			RunAction( MapAction_t::MAP_ACTION_CENTER_2D, m_pActiveView );
			RunAction( MapAction_t::MAP_ACTION_CENTER_3D, m_pActiveView );
			return true;
		}
	}
	emit StatusMessage( tr( "No solid or entity has the id %1." ).arg( nId ) );
	return false;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::CenterViewsOn( const vt::map::Point_t &point )
{
	vt::map::Box_t box;
	box.Add( vt::map::Subtract( point, { 64, 64, 64 } ) );
	box.Add( vt::map::Add( point, { 64, 64, 64 } ) );
	for ( CMapView *pView : GetViews() )
	{
		pView->CenterOn( box );
	}
}

//-----------------------------------------------------------------------------
// Purpose: One compile window per map, kept while the map is open.
//-----------------------------------------------------------------------------
void CMapEditor::RunMap()
{
	if ( !m_pDocument->IsLoaded() )
	{
		return;
	}
	if ( !m_pCompileDialog )
	{
		m_pCompileDialog = new CMapCompileDialog( *this );
		m_pCompileDialog->setAttribute( Qt::WA_DeleteOnClose );
	}
	m_pCompileDialog->show();
	m_pCompileDialog->raise();
	m_pCompileDialog->activateWindow();
}

//-----------------------------------------------------------------------------
// Purpose: The .lin beside the map, or one chosen.
//-----------------------------------------------------------------------------
void CMapEditor::LoadPointfile()
{
	const QFileInfo map( m_szPath );
	const QString szDefault = m_szPath.isEmpty() || m_bFromGame ? QString{} : map.absolutePath() + QLatin1Char( '/' ) + map.completeBaseName() + QStringLiteral( ".lin" );
	const QString szFile = AskOpenFile( this, tr( "Load Pointfile" ), szDefault, tr( "Pointfiles (*.lin);;All files (*)" ) );
	if ( szFile.isEmpty() )
	{
		return;
	}
	QFile file( szFile );
	if ( !file.open( QIODevice::ReadOnly ) )
	{
		emit StatusMessage( tr( "Could not read %1" ).arg( QDir::fromNativeSeparators( szFile ) ) );
		return;
	}
	const std::vector<vt::map::Point_t> points = vt::map::ReadPointfile( file.readAll().toStdString() );
	if ( points.size() < 2 )
	{
		emit StatusMessage( tr( "%1 holds no line" ).arg( QDir::fromNativeSeparators( szFile ) ) );
		return;
	}
	m_pDocument->SetPointfile( points );
	GoToLeak();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::UnloadPointfile()
{
	m_pDocument->SetPointfile( std::nullopt );
}

//-----------------------------------------------------------------------------
// Purpose: Offer the portal file beside the map or let the user pick another.
//-----------------------------------------------------------------------------
void CMapEditor::LoadPortalFile()
{
	const QFileInfo map( m_szPath );
	const QString szDefault = m_szPath.isEmpty() || m_bFromGame ? QString{} : map.absoluteDir().filePath( map.completeBaseName() + QStringLiteral( ".prt" ) );
	const QString szFile = AskOpenFile( this, tr( "Load Portal File" ), szDefault, tr( "Portal files (*.prt);;All files (*)" ) );
	if ( !szFile.isEmpty() )
		LoadPortalFile( szFile );
}

//-----------------------------------------------------------------------------
// Purpose: Read portals from disk for inspection, without modifying the VMF.
//-----------------------------------------------------------------------------
bool CMapEditor::LoadPortalFile( const QString &szFile )
{
	QFile file( szFile );
	if ( !file.open( QIODevice::ReadOnly ) )
	{
		emit StatusMessage( tr( "Could not read %1" ).arg( QDir::fromNativeSeparators( szFile ) ) );
		return false;
	}
	auto portals = vt::map::ReadPortalFile( file.readAll().toStdString() );
	if ( portals.empty() )
	{
		emit StatusMessage( tr( "No portals found in %1" ).arg( QDir::fromNativeSeparators( szFile ) ) );
		return false;
	}
	m_szPortalPath = QFileInfo( szFile ).absoluteFilePath();
	const int nPortals = static_cast<int>( portals.size() );
	m_pDocument->SetPortals( std::move( portals ) );
	emit StatusMessage( tr( "%n portal(s) loaded. Double-click an outline to inspect its leaves.", nullptr, nPortals ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Clear the portal overlay and its file association.
//-----------------------------------------------------------------------------
void CMapEditor::UnloadPortalFile()
{
	m_szPortalPath.clear();
	m_pDocument->SetPortals( {} );
}

//-----------------------------------------------------------------------------
// Purpose: The line's end is the entity vbsp named; the hole is somewhere along it.
//-----------------------------------------------------------------------------
void CMapEditor::GoToLeak()
{
	const std::optional<std::vector<vt::map::Point_t>> &points = m_pDocument->GetPointfile();
	if ( !points || points->empty() )
	{
		emit StatusMessage( tr( "No pointfile is loaded: compile the map, or Map > Load Pointfile" ) );
		return;
	}
	CenterViewsOn( points->back() );
}

//-----------------------------------------------------------------------------
// Purpose: The block tool's menu on its box: first what Enter makes of it (New Objects'
//          toggle), then the other kinds.
//-----------------------------------------------------------------------------
void CMapEditor::ShowBlockMenu( QWidget *pView, QPoint globalAt )
{
	QMenu menu( pView );
	menu.setObjectName( QStringLiteral( "mapBlockMenu" ) );
	// What Enter makes, as New Objects' toggle says; the others a click away.
	const std::array<std::pair<NewObjectKind_t, QString>, 3> kinds{ { { NewObjectKind_t::NEW_OBJECT_KIND_PRIMITIVE, tr( "Create Object" ) },
		{ NewObjectKind_t::NEW_OBJECT_KIND_BUILDING, tr( "Create Building" ) }, { NewObjectKind_t::NEW_OBJECT_KIND_TERRAIN, tr( "Create Terrain" ) } } };
	for ( const auto &[ nKind, szText ] : kinds )
	{
		if ( nKind != m_nNewObjectKind )
			continue;
		QAction *pAction = menu.addAction( szText, this, &CMapEditor::CreateNewObject );
		pAction->setShortcut( QKeySequence( Qt::Key_Return ) );
	}
	menu.addSeparator();
	for ( const auto &[ nKind, szText ] : kinds )
	{
		if ( nKind == m_nNewObjectKind )
			continue;
		menu.addAction( szText, this, [ this, nKind ] {
			const NewObjectKind_t nWas = m_nNewObjectKind;
			m_nNewObjectKind = nKind;
			CreateNewObject();
			m_nNewObjectKind = nWas;
		} );
	}
	menu.exec( globalAt );
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's commands at the cursor, each the editor's own action (with its key shown).
//          A right click on something not selected selects it (with its group) first, as a
//          left click would; on nothing, the selection stays.
//-----------------------------------------------------------------------------
void CMapEditor::ShowObjectMenu( CMapView *pView, QPoint globalAt, std::optional<std::uint32_t> nObject, std::optional<vt::map::FaceRef_t> face )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	if ( nObject && !std::ranges::binary_search( m_pDocument->GetSelection(), *nObject ) )
		m_pDocument->SetSelection( m_pDocument->Expand( *nObject ) );
	const bool bSelection = !m_pDocument->GetSelection().empty();
	QMenu menu( pView );
	menu.setObjectName( QStringLiteral( "mapObjectMenu" ) );
	const auto add = [ & ]( const QString &szText, MapAction_t nAction, bool bEnabled = true ) {
		QAction *pAction = menu.addAction( szText, this, [ this, nAction, pView ] { RunAction( nAction, pView ); } );
		pAction->setShortcut( MapActionKey( nAction ) );
		pAction->setShortcutVisibleInContextMenu( true );
		pAction->setEnabled( bEnabled );
		return pAction;
	};
	add( tr( "Cut" ), MapAction_t::MAP_ACTION_CUT, bSelection );
	add( tr( "Copy" ), MapAction_t::MAP_ACTION_COPY, bSelection );
	add( tr( "Paste" ), MapAction_t::MAP_ACTION_PASTE );
	add( tr( "Paste Special…" ), MapAction_t::MAP_ACTION_PASTE_SPECIAL );
	add( tr( "Delete" ), MapAction_t::MAP_ACTION_DELETE, bSelection );
	if ( bSelection )
	{
		menu.addSeparator();
		add( tr( "Group" ), MapAction_t::MAP_ACTION_GROUP );
		add( tr( "Ungroup" ), MapAction_t::MAP_ACTION_UNGROUP );
		add( tr( "Tie to Entity" ), MapAction_t::MAP_ACTION_TIE_TO_ENTITY );
		add( tr( "Move to World" ), MapAction_t::MAP_ACTION_MOVE_TO_WORLD );
		menu.addSeparator();
		add( tr( "Merge Brushes" ), MapAction_t::MAP_ACTION_MERGE_BRUSHES );
		add( tr( "Carve" ), MapAction_t::MAP_ACTION_CARVE );
		add( tr( "Hollow" ), MapAction_t::MAP_ACTION_HOLLOW );
		add( tr( "Transform…" ), MapAction_t::MAP_ACTION_TRANSFORM );
		{
			QMenu *pAlign = menu.addMenu( tr( "Align" ) );
			const auto addAlign = [ & ]( const QString &szText, MapAction_t nAction ) {
				QAction *pAction = pAlign->addAction( szText, this, [ this, nAction, pView ] { RunAction( nAction, pView ); } );
				pAction->setShortcut( MapActionKey( nAction ) );
				pAction->setShortcutVisibleInContextMenu( true );
			};
			for ( const auto &[ szText, nAction ] : MapAlignActions() )
			{
				if ( szText.isEmpty() )
					pAlign->addSeparator();
				else
					addAlign( szText, nAction );
			}
		}
		menu.addSeparator();
		add( tr( "Hide" ), MapAction_t::MAP_ACTION_QUICK_HIDE );
		add( tr( "Hide Others" ), MapAction_t::MAP_ACTION_QUICK_HIDE_OTHERS );
	}
	add( tr( "Unhide All" ), MapAction_t::MAP_ACTION_QUICK_UNHIDE );
	if ( bSelection )
	{
		menu.addSeparator();
		add( tr( "Centre 2D Views on Selection" ), MapAction_t::MAP_ACTION_CENTER_2D );
		add( tr( "Centre 3D View on Selection" ), MapAction_t::MAP_ACTION_CENTER_3D );
		// The class of the entity clicked (or of the one selected entity).
		std::optional<std::uint32_t> nOne = nObject;
		if ( !nOne && m_pDocument->GetSelection().size() == 1 )
			nOne = m_pDocument->GetSelection().front();
		const int nEntity = nOne ? pScene->GetObjectEntity( *nOne ) : -1;
		if ( nEntity >= 0 )
		{
			const QString szClass = QString::fromUtf8( pScene->m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ].GetClassname() );
			menu.addAction( tr( "Select All %1" ).arg( szClass ), this, [ this, szClass ] { SelectClass( szClass ); } );
		}
		add( tr( "Clear Selection" ), MapAction_t::MAP_ACTION_CLEAR_SELECTION );
	}
	if ( face && face->m_nSolid < pScene->m_Map.m_Solids.size() && face->m_nSide < pScene->m_Map.m_Solids[ face->m_nSolid ].m_Sides.size() )
	{
		menu.addSeparator();
		const QString szMaterial = QString::fromUtf8( pScene->m_Map.m_Solids[ face->m_nSolid ].m_Sides[ face->m_nSide ].m_szMaterial );
		const vt::map::FaceRef_t at = *face;
		menu.addAction( tr( "Apply Current Texture to Face" ), this, [ this, at ] { ApplyToFace( at, false ); } );
		menu.addAction( tr( "Use %1" ).arg( szMaterial ), this, [ this, szMaterial ] { SetCurrentMaterial( szMaterial ); } )->setObjectName( QStringLiteral( "mapPickMaterial" ) );
	}
	if ( bSelection )
	{
		menu.addSeparator();
		add( tr( "Properties" ), MapAction_t::MAP_ACTION_PROPERTIES );
	}
	menu.exec( globalAt );
}

//-----------------------------------------------------------------------------
// Purpose: The names Browse offers for a key type, read once from the game as the particles
//          mounted it: soundscripts' entries and the sound files (as sound/ keys write them),
//          and the particle systems.
//-----------------------------------------------------------------------------
QStringList CMapEditor::KeyNames( const std::string &szType )
{
	const std::shared_ptr<const vt::vfs::CFileSystem> pFileSystem = m_pParticles->GetFileSystem();
	if ( pFileSystem.get() != m_pKeyNamesFor )
	{
		m_KeyNames.clear();
		m_pKeyNamesFor = pFileSystem.get();
	}
	if ( const auto found = m_KeyNames.find( szType ); found != m_KeyNames.end() )
		return found->second;
	QStringList names;
	const auto add = [ & ]( const std::vector<std::string> &paths, int nPrefix ) {
		for ( const std::string &szPath : paths )
			names << QString::fromStdString( szPath ).mid( nPrefix );
	};
	if ( szType == "particlesystem" )
	{
		for ( const std::string &szName : m_pParticles->GetSystemNames() )
			names << QString::fromStdString( szName );
	}
	else if ( pFileSystem && szType == "sky" )
	{
		for ( const std::string &szName : vt::sky::SkyNames( *pFileSystem ) )
			names << QString::fromStdString( szName );
	}
	else if ( pFileSystem && szType == "sound" )
	{
		QApplication::setOverrideCursor( Qt::WaitCursor );
		LoadPropertySounds( pFileSystem );
		for ( const auto &[ szName, node ] : m_SoundScripts )
			names << QString::fromStdString( node.GetKey() );
		for ( const char *pszExtension : { ".wav", ".mp3" } )
			add( pFileSystem->Find( "sound", pszExtension, true ), static_cast<int>( std::string_view{ "sound/" }.size() ) );
		QApplication::restoreOverrideCursor();
	}
	m_KeyNames[ szType ] = names;
	return names;
}

//-----------------------------------------------------------------------------
// Purpose: Models, details and materials are files of their own; a particle system is found
//          in the file the map's particles read it from; soundscapes and soundscript entries in
//          the files the engine reads them from, the map's own first; vscripts' first script
//          under scripts/vscripts/ (.nut when it names none).
//-----------------------------------------------------------------------------
void CMapEditor::OpenKeyAsset( MapAsset_t nAsset, const QString &szValue )
{
	const QString szName = szValue.trimmed();
	if ( szName.isEmpty() )
		return;
	const auto normalized = []( const QString &szPath ) { return QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) ); };
	switch ( nAsset )
	{
		case MapAsset_t::MAP_ASSET_MODEL:
		case MapAsset_t::MAP_ASSET_DETAIL:
			emit OpenAssetRequested( nAsset, normalized( szName ), {} );
			return;
		case MapAsset_t::MAP_ASSET_SKY:
			emit OpenAssetRequested( nAsset, {}, szName );
			return;
		case MapAsset_t::MAP_ASSET_MATERIAL:
		{
			QString szPath = normalized( szName );
			if ( !szPath.startsWith( u"materials/" ) )
				szPath.prepend( QStringLiteral( "materials/" ) );
			if ( !szPath.endsWith( u".vmt" ) )
				szPath += QStringLiteral( ".vmt" );
			emit OpenAssetRequested( nAsset, szPath, {} );
			return;
		}
		case MapAsset_t::MAP_ASSET_SCRIPT:
		{
			QString szPath = normalized( szName.split( QRegularExpression( QStringLiteral( "\\s+" ) ), Qt::SkipEmptyParts ).value( 0 ) );
			if ( !szPath.startsWith( u"scripts/vscripts/" ) )
				szPath.prepend( QStringLiteral( "scripts/vscripts/" ) );
			if ( QFileInfo( szPath ).suffix().isEmpty() )
				szPath += QStringLiteral( ".nut" );
			emit OpenAssetRequested( nAsset, szPath, {} );
			return;
		}
		case MapAsset_t::MAP_ASSET_PARTICLE:
		{
			const auto source = m_pParticles->GetSystemSource( szName.toStdString() );
			if ( !source || source->m_szFile.empty() )
			{
				emit StatusMessage( tr( "No particle file in the game has a system named %1." ).arg( szName ) );
				return;
			}
			emit OpenAssetRequested( nAsset, QString::fromStdString( source->m_szFile ), szName );
			return;
		}
		case MapAsset_t::MAP_ASSET_SOUND:
		case MapAsset_t::MAP_ASSET_SOUNDSCAPE:
		{
			const std::shared_ptr<const vt::vfs::CFileSystem> pFiles = m_pParticles->GetFileSystem();
			if ( !pFiles )
			{
				emit StatusMessage( tr( "Open the map's game to find its sounds." ) );
				return;
			}
			const bool bSoundscape = nAsset == MapAsset_t::MAP_ASSET_SOUNDSCAPE;
			const auto found = vt::sound::FindEntry( bSoundscape ? vt::sound::FileKind_t::FILE_KIND_SOUNDSCAPE : vt::sound::FileKind_t::FILE_KIND_SOUNDSCRIPT, szName.toStdString(), QFileInfo( m_szPath ).completeBaseName().toStdString(), [ pFiles ]( const std::string &szPath ) { return pFiles->ReadText( szPath ); } );
			if ( !found )
			{
				emit StatusMessage( bSoundscape ? tr( "No soundscape file in the game has %1." ).arg( szName ) : tr( "No soundscript in the game has %1." ).arg( szName ) );
				return;
			}
			emit OpenAssetRequested( nAsset, QString::fromStdString( found->m_szFile ), szName );
			return;
		}
		case MapAsset_t::MAP_ASSET_NONE:
			return;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Index mounted soundscripts once for both preview and the sound picker.
//-----------------------------------------------------------------------------
void CMapEditor::LoadPropertySounds( std::shared_ptr<const vt::vfs::CFileSystem> pFiles )
{
	if ( pFiles == m_pSoundFiles )
		return;
	StopPropertySound();
	m_pPropertySound.reset();
	m_pSoundFiles = std::move( pFiles );
	m_SoundScripts.clear();
	if ( !m_pSoundFiles )
		return;
	const auto readScript = [ this ]( const std::string &szPath ) {
		if ( const auto text = m_pSoundFiles->ReadText( szPath ) )
			for ( auto &node : vt::kv1::Parse( *text ).m_Document.m_Roots )
				if ( node.IsBlock() )
				{
					const std::string szName = vt::vfs::NormalizePath( node.GetKey() );
					m_SoundScripts.insert_or_assign( szName, std::move( node ) );
				}
	};
	if ( const auto manifest = m_pSoundFiles->ReadText( "scripts/game_sounds_manifest.txt" ) )
		for ( const auto &root : vt::kv1::Parse( *manifest ).m_Document.m_Roots )
			if ( root.IsBlock() )
				for ( const auto &file : root.GetChildren() )
					if ( file.IsPair() )
						readScript( file.GetValue() );
	const QString szMap = QFileInfo( m_szPath ).completeBaseName();
	if ( !szMap.isEmpty() )
		readScript( "maps/" + szMap.toStdString() + "_level_sounds.txt" );
}

//-----------------------------------------------------------------------------
// Purpose: A wave or soundscript entry as the game would play it (a soundscript's wave chosen
//          at random among its rndwave's, as the game picks one); nullopt with no game mounted
//          or nothing to play, *pszWhy saying which.
//-----------------------------------------------------------------------------
std::optional<vt::sound::PlayRequest_t> CMapEditor::SoundRequest( const QString &szSound, QString *pszWhy )
{
	LoadPropertySounds( m_pParticles->GetFileSystem() );
	if ( !m_pSoundFiles )
	{
		if ( pszWhy )
			*pszWhy = tr( "Open the map's game to preview its sounds." );
		return std::nullopt;
	}
	vt::sound::PlayRequest_t request;
	request.m_szWave = szSound.trimmed().toStdString();
	const std::string szKey = vt::vfs::NormalizePath( request.m_szWave );
	if ( const auto found = m_SoundScripts.find( szKey ); found != m_SoundScripts.end() )
	{
		static std::mt19937 random( std::random_device{}() );
		auto play = vt::sound::PlayBlock( vt::sound::FileKind_t::FILE_KIND_SOUNDSCRIPT, found->second, nullptr, random );
		if ( !play )
		{
			if ( pszWhy )
				*pszWhy = tr( "%1 has no wave to play." ).arg( szSound );
			return std::nullopt;
		}
		return play;
	}
	if ( szKey.starts_with( "sound/" ) )
		request.m_szWave = szKey.substr( 6 );
	request.m_szGamePath = vt::sound::WaveGamePath( request.m_szWave );
	return request;
}

//-----------------------------------------------------------------------------
// Purpose: Preview a wave or soundscript with the entity's overrides and the wave's loop points.
//-----------------------------------------------------------------------------
void CMapEditor::PlayPropertySound( const QString &szSound, std::optional<double> pitch, std::optional<double> volume )
{
	QString szWhy;
	std::optional<vt::sound::PlayRequest_t> found = SoundRequest( szSound, &szWhy );
	if ( !found )
	{
		emit StatusMessage( szWhy );
		return;
	}
	vt::sound::PlayRequest_t request = std::move( *found );
	if ( pitch && std::isfinite( *pitch ) && *pitch > 0.0 )
		request.m_flPitch = std::clamp( *pitch, 1.0, 255.0 );
	if ( volume && std::isfinite( *volume ) )
		request.m_flVolume = std::clamp( *volume, 0.0, 1.0 );
	if ( !m_pPropertySound )
	{
		m_pPropertySound = std::make_unique<CSoundPlayer>( *m_pSoundFiles, this, m_nAudioOutput );
		connect( m_pPropertySound.get(), &CSoundPlayer::Stopped, this, [ this ] {
			m_pProperties->SetSoundPlaying( false );
			m_pWorldProperties->SetSoundPlaying( false );
		} );
		connect( m_pPropertySound.get(), &CSoundPlayer::Failed, this, &CMapEditor::StatusMessage );
	}
	if ( m_pPropertySound->Play( std::move( request ), {}, true ) )
	{
		m_pProperties->SetSoundPlaying( true );
		m_pWorldProperties->SetSoundPlaying( true );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Stop the Object Properties preview, including any file loop.
//-----------------------------------------------------------------------------
void CMapEditor::StopPropertySound()
{
	if ( m_pPropertySound )
		m_pPropertySound->Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SelectClass( const QString &szClass )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	const std::string szWanted = szClass.toStdString();
	std::vector<std::uint32_t> objects;
	for ( std::size_t e = 0; e < pScene->m_Map.m_Entities.size(); e++ )
	{
		const vt::map::Entity_t &entity = pScene->m_Map.m_Entities[ e ];
		const std::uint32_t nObject = pScene->EntityObject( e );
		if ( !entity.m_bDeleted && m_pDocument->IsShown( nObject ) && vt::kv1::EqualsIgnoreCase( entity.GetClassname(), szWanted ) )
			objects.push_back( nObject );
	}
	std::ranges::sort( objects );
	m_pDocument->SetSelection( std::move( objects ) );
}

//-----------------------------------------------------------------------------
// Purpose: Each pane's view, for the next map opened (map/paneTypes).
//-----------------------------------------------------------------------------
void CMapEditor::SavePaneTypes() const
{
	if ( m_Panes.size() != 4 || std::ranges::any_of( m_Panes, []( const CMapPane *pPane ) { return !pPane || !pPane->GetView(); } ) )
		return; // still being made
	QList<QVariant> types;
	for ( const CMapPane *pPane : m_Panes )
		types << static_cast<int>( pPane->GetType() );
	QSettings().setValue( QStringLiteral( "map/paneTypes" ), types );
}

//-----------------------------------------------------------------------------
// Purpose: The commands that act on more than one view.
//-----------------------------------------------------------------------------
bool CMapEditor::RunAction( MapAction_t nAction, CMapView *pFrom )
{
	CMapPane *pPane = PaneOf( pFrom );
	auto switchTo = [ & ]( MapViewType_t nType ) {
		if ( pPane )
		{
			pPane->SetType( nType );
			pPane->GetView()->setFocus();
		}
		return true;
	};
	auto toggle = [ this ]( bool &bSetting ) {
		bSetting = !bSetting;
		SettingsChanged();
		return true;
	};
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	switch ( nAction )
	{
		case MapAction_t::MAP_ACTION_NEXT_HIT:
		case MapAction_t::MAP_ACTION_PREVIOUS_HIT:
			if ( m_nTool == MapTool_t::MAP_TOOL_CAMERA )
			{
				StepCamera( nAction == MapAction_t::MAP_ACTION_PREVIOUS_HIT ? 1 : -1 );
				return true;
			}
			return false;
		case MapAction_t::MAP_ACTION_VIEW_TOP: return switchTo( MapViewType_t::MAP_VIEW_TYPE_TOP );
		case MapAction_t::MAP_ACTION_VIEW_SIDE: return switchTo( MapViewType_t::MAP_VIEW_TYPE_SIDE );
		case MapAction_t::MAP_ACTION_VIEW_FRONT: return switchTo( MapViewType_t::MAP_VIEW_TYPE_FRONT );
		case MapAction_t::MAP_ACTION_VIEW_TEXTURED: return switchTo( MapViewType_t::MAP_VIEW_TYPE_3D_TEXTURED );
		case MapAction_t::MAP_ACTION_VIEW_TEXTURED_SHADED: return switchTo( MapViewType_t::MAP_VIEW_TYPE_3D_TEXTURED_SHADED );
		case MapAction_t::MAP_ACTION_WALK:
			if ( auto *p3D = qobject_cast<CMapView3D *>( pPane ? pPane->GetView() : pFrom ); p3D && p3D->IsWalking() )
				return p3D->SetWalking( false );
			Walk();
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_ORTHOGRAPHIC:
			if ( auto *p3D = qobject_cast<CMapView3D *>( pPane ? pPane->GetView() : pFrom ) )
			{
				p3D->SetOrthographic( !p3D->IsOrthographic() );
				return true;
			}
			return false;
		case MapAction_t::MAP_ACTION_NEXT_PANE:
		case MapAction_t::MAP_ACTION_PREVIOUS_PANE:
		{
			const int nFrom = pPane ? m_pSplitter->IndexOf( pPane ) : 0;
			const int nTo = ( nFrom + ( nAction == MapAction_t::MAP_ACTION_NEXT_PANE ? 1 : 3 ) ) % 4;
			if ( m_pSplitter->GetMaximized() >= 0 )
			{
				m_pSplitter->SetMaximized( nTo );
			}
			m_Panes[ static_cast<std::size_t>( nTo ) ]->GetView()->setFocus();
			return true;
		}
		case MapAction_t::MAP_ACTION_GRID_SMALLER:
			m_Settings.m_nGridSize = std::max( mapstyle::GRID_SMALLEST, m_Settings.m_nGridSize / 2 );
			SettingsChanged();
			return true;
		case MapAction_t::MAP_ACTION_GRID_LARGER:
			m_Settings.m_nGridSize = std::min( mapstyle::GRID_LARGEST, m_Settings.m_nGridSize * 2 );
			SettingsChanged();
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_GRID:
			toggle( m_Settings.m_bShowGrid );
			if ( auto *pGrid = findChild<QAction *>( QStringLiteral( "mapToggleGrid" ) ) )
			{
				pGrid->setChecked( m_Settings.m_bShowGrid );
			}
			return true;
		case MapAction_t::MAP_ACTION_MAXIMIZE:
			m_pSplitter->SetMaximized( m_pSplitter->GetMaximized() >= 0 || !pPane ? -1 : m_pSplitter->IndexOf( pPane ) );
			if ( pFrom )
			{
				pFrom->setFocus();
			}
			return true;
		case MapAction_t::MAP_ACTION_AUTOSIZE:
			m_pSplitter->Autosize();
			return true;
		case MapAction_t::MAP_ACTION_CENTER_2D:
		case MapAction_t::MAP_ACTION_CENTER_3D:
		{
			const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
			for ( CMapView *pView : GetViews() )
			{
				if ( Is2DView( pView->GetType() ) == ( nAction == MapAction_t::MAP_ACTION_CENTER_2D ) )
				{
					pView->CenterOn( bounds );
				}
			}
			return true;
		}
		case MapAction_t::MAP_ACTION_ESCAPE:
			if ( !m_szFacePickKey.isEmpty() )
			{
				SetFacePickKey( {} );
				return true;
			}
			// A box or marker being made goes first, then the tool (back to selecting, the
			// selection kept: Verd), then the selection; the cordon tool's box goes back to the
			// cordon as saved.
			if ( m_nTool == MapTool_t::MAP_TOOL_CORDON )
			{
				SetNewBox( GetCordonBox() );
				return true;
			}
			if ( m_NewBox || m_EntityMarker || m_ClipLine )
			{
				SetNewBox( std::nullopt );
				SetEntityMarker( std::nullopt );
				SetClipLine( std::nullopt );
				return true;
			}
			if ( m_nTool != MapTool_t::MAP_TOOL_SELECT )
			{
				SetTool( MapTool_t::MAP_TOOL_SELECT );
				return true;
			}
			m_pDocument->ClearSelection();
			return true;
		case MapAction_t::MAP_ACTION_CLEAR_SELECTION:
			m_pDocument->ClearSelection();
			return true;
		case MapAction_t::MAP_ACTION_ENTER:
			if ( m_nTool == MapTool_t::MAP_TOOL_CORDON )
			{
				CommitCordon();
				return true;
			}
			if ( m_nTool == MapTool_t::MAP_TOOL_BLOCK && m_NewBox )
			{
				CreateNewObject();
				return true;
			}
			if ( m_nTool == MapTool_t::MAP_TOOL_ENTITY && m_EntityMarker )
			{
				PlaceEntity( *m_EntityMarker );
				return true;
			}
			if ( m_nTool == MapTool_t::MAP_TOOL_CLIP && m_ClipLine )
			{
				ApplyClip();
				return true;
			}
			return false;
		case MapAction_t::MAP_ACTION_QUICK_HIDE:
			m_pDocument->QuickHide( selection );
			return true;
		case MapAction_t::MAP_ACTION_QUICK_HIDE_OTHERS:
			m_pDocument->QuickHideAllBut( selection );
			return true;
		case MapAction_t::MAP_ACTION_QUICK_UNHIDE:
			m_pDocument->QuickUnhideAll();
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_SNAP: return toggle( m_Settings.m_bSnapToGrid );
		case MapAction_t::MAP_ACTION_TOGGLE_3D_GRID:
			toggle( m_Settings.m_bShow3DGrid );
			if ( auto *pGrid = findChild<QAction *>( QStringLiteral( "mapToggle3DGrid" ) ) )
				pGrid->setChecked( m_Settings.m_bShow3DGrid );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_WORLD_GRID:
			m_Settings.m_bWorldGrid = !m_Settings.m_bWorldGrid;
			SetWorldGridPlane( m_Settings.m_WorldGrid );
			return true;
		case MapAction_t::MAP_ACTION_WORLD_GRID_HEIGHT:
		{
			bool bOk = false;
			const double flHeight = QInputDialog::getDouble( this, tr( "World Grid" ), tr( "The grid's height (Z):" ), m_Settings.m_WorldGrid.m_Origin[ 2 ], -65536.0, 65536.0, 2, &bOk );
			if ( bOk )
				SetWorldGrid( true, flHeight );
			return true;
		}
		case MapAction_t::MAP_ACTION_WORLD_GRID_EDIT:
			SetWorldGridEdited( !IsWorldGridEdited() );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_TEXTURE_LOCK: return toggle( m_Settings.m_bTextureLock );
		case MapAction_t::MAP_ACTION_TOGGLE_SCALE_LOCK: return toggle( m_Settings.m_bScaleLock );
		case MapAction_t::MAP_ACTION_TOGGLE_PIVOT: return toggle( m_Settings.m_bPivot );
		case MapAction_t::MAP_ACTION_EDIT_MODE:
			SetEditMode( m_nEditMode == MapEditMode_t::MAP_EDIT_MODE_RESIZE ? MapEditMode_t::MAP_EDIT_MODE_ROTATE : m_nEditMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE ? MapEditMode_t::MAP_EDIT_MODE_SHEAR
																																									   : MapEditMode_t::MAP_EDIT_MODE_RESIZE );
			return true;
		case MapAction_t::MAP_ACTION_DELETE:
			if ( m_nTool == MapTool_t::MAP_TOOL_CAMERA )
			{
				DeleteCamera();
				return true;
			}
			if ( !selection.empty() && m_pDocument->GetScene() )
			{
				m_pDocument->Edit( vt::map::DeleteObjects( *m_pDocument->GetScene(), selection ), tr( "Delete" ), std::vector<std::uint32_t>{} );
			}
			return true;
		case MapAction_t::MAP_ACTION_COPY:
		case MapAction_t::MAP_ACTION_CUT:
			if ( !selection.empty() && m_pDocument->GetScene() )
			{
				QGuiApplication::clipboard()->setText( QString::fromStdString( vt::map::ObjectsToText( *m_pDocument->GetScene(), selection ) ) );
				if ( nAction == MapAction_t::MAP_ACTION_CUT )
				{
					m_pDocument->Edit( vt::map::DeleteObjects( *m_pDocument->GetScene(), selection ), tr( "Cut" ), std::vector<std::uint32_t>{} );
				}
			}
			return true;
		case MapAction_t::MAP_ACTION_PASTE:
			Paste( pFrom );
			return true;
		case MapAction_t::MAP_ACTION_PASTE_SPECIAL:
			ShowPasteSpecialDialog();
			return true;
		case MapAction_t::MAP_ACTION_REPLACE_TEXTURES:
			ShowReplaceTextures();
			return true;
		case MapAction_t::MAP_ACTION_FIND_ENTITIES:
			ShowFindEntities();
			return true;
		case MapAction_t::MAP_ACTION_ENTITY_REPORT:
			ShowEntityReport();
			return true;
		case MapAction_t::MAP_ACTION_CHECK_PROBLEMS:
			ShowCheckForProblems();
			return true;
		case MapAction_t::MAP_ACTION_NODRAW_VOID_FACES:
		{
			QString szLeak;
			if ( NodrawVoidFaces( &szLeak ) < 0 )
				QMessageBox::warning( this, tr( "Nodraw Faces Facing the Void" ), szLeak );
			return true;
		}
		case MapAction_t::MAP_ACTION_TRANSFORM:
			ShowTransformDialog();
			return true;
		case MapAction_t::MAP_ACTION_FLIP_HORIZONTAL:
		case MapAction_t::MAP_ACTION_FLIP_VERTICAL:
		{
			const bool bVertical = nAction == MapAction_t::MAP_ACTION_FLIP_VERTICAL;
			const auto *p2D = qobject_cast<CMapView2D *>( pFrom ? pFrom : m_pActiveView );
			FlipSelection( p2D ? static_cast<std::size_t>( p2D->GetAxisIndex( bVertical ? 1 : 0 ) ) : bVertical ? 2
																												: 0 );
			return true;
		}
		case MapAction_t::MAP_ACTION_SELECT_ALL:
		{
			std::vector<std::uint32_t> all;
			for ( std::uint32_t n = 0; m_pDocument->GetScene() && n < m_pDocument->GetScene()->GetObjectCount(); n++ )
			{
				if ( m_pDocument->IsShown( n ) )
				{
					all.push_back( n );
				}
			}
			m_pDocument->SetSelection( std::move( all ) );
			return true;
		}
		case MapAction_t::MAP_ACTION_SNAP_SELECTION:
			SnapSelection();
			return true;
		case MapAction_t::MAP_ACTION_ALIGN_LEFT:
		case MapAction_t::MAP_ACTION_ALIGN_RIGHT:
		case MapAction_t::MAP_ACTION_ALIGN_TOP:
		case MapAction_t::MAP_ACTION_ALIGN_BOTTOM:
		case MapAction_t::MAP_ACTION_ALIGN_CENTER_HORIZONTAL:
		case MapAction_t::MAP_ACTION_ALIGN_CENTER_VERTICAL:
		case MapAction_t::MAP_ACTION_DISTRIBUTE_HORIZONTAL:
		case MapAction_t::MAP_ACTION_DISTRIBUTE_VERTICAL:
		case MapAction_t::MAP_ACTION_DISTRIBUTE_DIAGONAL:
			AlignSelection( nAction, pFrom ? pFrom : m_pActiveView );
			return true;
		case MapAction_t::MAP_ACTION_MOVE_TO_FLOOR:
		case MapAction_t::MAP_ACTION_MOVE_TO_CEILING:
			DropSelection( nAction == MapAction_t::MAP_ACTION_MOVE_TO_CEILING );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_HELPERS: return toggle( m_Settings.m_bHelpers );
		case MapAction_t::MAP_ACTION_TOGGLE_MODELS_2D: return toggle( m_Settings.m_bModels2D );
		case MapAction_t::MAP_ACTION_TOGGLE_NAMES: return toggle( m_Settings.m_bNames );
		case MapAction_t::MAP_ACTION_TOGGLE_TOOL_TEXTURES: return toggle( m_Settings.m_bToolTextures );
		case MapAction_t::MAP_ACTION_TOGGLE_NODRAW: return toggle( m_Settings.m_bNodraw );
		case MapAction_t::MAP_ACTION_TOGGLE_SKYBOX_3D: return toggle( m_Settings.m_bSkybox3D );
		case MapAction_t::MAP_ACTION_TOGGLE_SKY_2D: return toggle( m_Settings.m_bSky2D );
		case MapAction_t::MAP_ACTION_TOGGLE_SKY_FACES: return toggle( m_Settings.m_bSkyFaces );
		case MapAction_t::MAP_ACTION_TOGGLE_ORIGIN_AXES: return toggle( m_Settings.m_bOriginAxes );
		case MapAction_t::MAP_ACTION_TOGGLE_ENTITY_ANGLES: return toggle( m_Settings.m_bEntityAngles );
		case MapAction_t::MAP_ACTION_TOGGLE_ENTITY_LABELS:
			toggle( m_Settings.m_bEntityLabels );
			QSettings().setValue( QStringLiteral( "map/entityLabels3D" ), m_Settings.m_bEntityLabels );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_ENTITY_LABELS_FRONT:
			// Asking for names over walls asks for the names.
			m_Settings.m_bEntityLabelsFront = !m_Settings.m_bEntityLabelsFront;
			if ( m_Settings.m_bEntityLabelsFront )
				m_Settings.m_bEntityLabels = true;
			SettingsChanged();
			QSettings().setValue( QStringLiteral( "map/entityLabels3D" ), m_Settings.m_bEntityLabels );
			QSettings().setValue( QStringLiteral( "map/entityLabelsFront" ), m_Settings.m_bEntityLabelsFront );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_PORTAL_CULL:
			toggle( m_Settings.m_bPortalCull );
			QSettings().setValue( QStringLiteral( "map/portalCull" ), m_Settings.m_bPortalCull );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_FOG: return toggle( m_Settings.m_bFog );
		case MapAction_t::MAP_ACTION_TOGGLE_WALKABLE: return toggle( m_Settings.m_bWalkable );
		case MapAction_t::MAP_ACTION_TOGGLE_PARTICLES: return toggle( m_Settings.m_bParticles );
		case MapAction_t::MAP_ACTION_TOGGLE_PARTICLES_SELECTED: return toggle( m_Settings.m_bParticlesSelected );
		case MapAction_t::MAP_ACTION_TOGGLE_DETAIL_PROPS: return toggle( m_Settings.m_bDetailProps );
		case MapAction_t::MAP_ACTION_GO_TO_BRUSH:
			GoToBrush();
			return true;
		case MapAction_t::MAP_ACTION_PROPERTIES:
			ShowProperties();
			return true;
		case MapAction_t::MAP_ACTION_TOOL_SELECT:
			SetTool( MapTool_t::MAP_TOOL_SELECT );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_MAGNIFY:
			SetTool( MapTool_t::MAP_TOOL_MAGNIFY );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_CAMERA:
			SetTool( MapTool_t::MAP_TOOL_CAMERA );
			return true;
		case MapAction_t::MAP_ACTION_GIZMO_ALL: SetGizmoMode( MapGizmoMode_t::MAP_GIZMO_MODE_ALL ); return true;
		case MapAction_t::MAP_ACTION_GIZMO_TRANSLATE: SetGizmoMode( MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE ); return true;
		case MapAction_t::MAP_ACTION_GIZMO_ROTATE: SetGizmoMode( MapGizmoMode_t::MAP_GIZMO_MODE_ROTATE ); return true;
		case MapAction_t::MAP_ACTION_GIZMO_SCALE: SetGizmoMode( MapGizmoMode_t::MAP_GIZMO_MODE_SCALE ); return true;
		case MapAction_t::MAP_ACTION_GIZMO_ORIENTATION: SetGizmoLocal( !m_bGizmoLocal ); return true;
		case MapAction_t::MAP_ACTION_TOOL_ENTITY:
			SetTool( MapTool_t::MAP_TOOL_ENTITY );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_BLOCK:
			SetTool( MapTool_t::MAP_TOOL_BLOCK );
			return true;
		case MapAction_t::MAP_ACTION_CREATE_PREFAB:
			CreatePrefab();
			return true;
		case MapAction_t::MAP_ACTION_TOOL_OVERLAY:
			SetTool( MapTool_t::MAP_TOOL_OVERLAY );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_DECAL:
			SetTool( MapTool_t::MAP_TOOL_DECAL );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_SPRINKLE:
			SetTool( MapTool_t::MAP_TOOL_SPRINKLE );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_TEXTURE:
			// Shift+A again puts Face Edit away, back to the tool it was opened from.
			SetTool( m_nTool == MapTool_t::MAP_TOOL_TEXTURE ? m_nToolBeforeTexture : MapTool_t::MAP_TOOL_TEXTURE );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_CLIP:
			// Shift+X again goes round Hammer's modes: keep the front, the back, both.
			if ( m_nTool == MapTool_t::MAP_TOOL_CLIP )
			{
				SetClipMode( m_nClipMode == vt::map::ClipKeep_t::CLIP_KEEP_FRONT ? vt::map::ClipKeep_t::CLIP_KEEP_BACK : m_nClipMode == vt::map::ClipKeep_t::CLIP_KEEP_BACK ? vt::map::ClipKeep_t::CLIP_KEEP_BOTH
																																											: vt::map::ClipKeep_t::CLIP_KEEP_FRONT );
			}
			else
			{
				SetTool( MapTool_t::MAP_TOOL_CLIP );
			}
			return true;
		case MapAction_t::MAP_ACTION_TOOL_CORDON:
			SetTool( MapTool_t::MAP_TOOL_CORDON );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_BRUSH_EDIT:
			SetTool( MapTool_t::MAP_TOOL_BRUSH_EDIT );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_VERTEX:
			// Shift+V again goes round Hammer's handle modes.
			if ( m_nTool == MapTool_t::MAP_TOOL_VERTEX )
			{
				SetVertexMode( static_cast<MapVertexMode_t>( ( static_cast<int>( m_nVertexMode ) + 1 ) % 3 ) );
			}
			else
			{
				SetTool( MapTool_t::MAP_TOOL_VERTEX );
			}
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_CORDON:
			ToggleCordon();
			return true;
		case MapAction_t::MAP_ACTION_TOOL_POLYGON:
			SetTool( MapTool_t::MAP_TOOL_POLYGON );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_SPLINE:
			SetTool( MapTool_t::MAP_TOOL_SPLINE );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_PHYSICS:
			SetTool( MapTool_t::MAP_TOOL_PHYSICS );
			return true;
		case MapAction_t::MAP_ACTION_TOOL_PROPPER:
			ShowPropper();
			return true;
		case MapAction_t::MAP_ACTION_MERGE_BRUSHES:
			MergeBrushes();
			return true;
		case MapAction_t::MAP_ACTION_CARVE:
			Carve();
			return true;
		case MapAction_t::MAP_ACTION_HOLLOW:
			MakeHollow();
			return true;
		case MapAction_t::MAP_ACTION_APPLY_TEXTURE:
			ApplyCurrentTexture( false );
			return true;
		case MapAction_t::MAP_ACTION_RUN_MAP:
			RunMap();
			return true;
		case MapAction_t::MAP_ACTION_TIE_TO_ENTITY:
			TieToEntity();
			return true;
		case MapAction_t::MAP_ACTION_MOVE_TO_WORLD:
			MoveToWorld();
			return true;
		case MapAction_t::MAP_ACTION_GROUP:
			GroupSelection( true );
			return true;
		case MapAction_t::MAP_ACTION_UNGROUP:
			GroupSelection( false );
			return true;
		case MapAction_t::MAP_ACTION_TOGGLE_GROUP_IGNORE:
			// Hammer's "ignore groups": Objects mode, and back to Groups.
			m_pDocument->SetSelectMode( m_pDocument->GetSelectMode() == MapSelectMode_t::MAP_SELECT_MODE_GROUPS ? MapSelectMode_t::MAP_SELECT_MODE_OBJECTS : MapSelectMode_t::MAP_SELECT_MODE_GROUPS );
			for ( QAction *pAction : m_pModes->actions() )
			{
				pAction->setChecked( pAction->data().toInt() == static_cast<int>( m_pDocument->GetSelectMode() ) );
			}
			return true;
		case MapAction_t::MAP_ACTION_ZOOM_IN_ALL:
		case MapAction_t::MAP_ACTION_ZOOM_OUT_ALL:
			for ( CMapView *pView : GetViews() )
			{
				if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
				{
					p2D->Zoom( nAction == MapAction_t::MAP_ACTION_ZOOM_IN_ALL ? CPreferences::Instance().GetMapPreferences().m_flKeyZoom : 1.0 / CPreferences::Instance().GetMapPreferences().m_flKeyZoom );
				}
			}
			return true;
		default:
			return false;
	}
}

//-----------------------------------------------------------------------------
// Purpose: The selection moved (or copied, the copies selected) by offset, with the texture lock.
//-----------------------------------------------------------------------------
void CMapEditor::MoveSelection( vt::map::Point_t offset, bool bClone )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	if ( !pScene || selection.empty() )
	{
		return;
	}
	vt::map::Transform_t move;
	move.m_Offset = offset;
	if ( bClone )
	{
		std::vector<std::uint32_t> added;
		vt::map::MapEdit_t edit = vt::map::CopyObjects( *pScene, selection, move, m_Settings.m_bTextureLock, &added );
		m_pDocument->Edit( std::move( edit ), tr( "Clone" ), std::move( added ) );
		return;
	}
	TransformSelection( move, tr( "Move" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::TransformSelection( const vt::map::Transform_t &transform, const QString &szName )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	if ( !pScene || selection.empty() || transform.IsIdentity() )
	{
		return;
	}
	m_pDocument->Edit( vt::map::TransformObjects( *pScene, selection, transform, m_Settings.m_bTextureLock, m_Settings.m_bScaleLock ), szName, selection );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<vt::map::Point_t> CMapEditor::GetPivot() const
{
	const std::vector<std::uint32_t> &selection = m_pDocument->GetSelection();
	if ( !m_Settings.m_bPivot || selection.empty() )
	{
		return std::nullopt;
	}
	if ( m_Pivot && m_PivotSelection == selection )
	{
		return m_Pivot;
	}
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	return bounds.IsEmpty() ? std::nullopt : std::optional{ bounds.GetCenter() };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetPivot( const vt::map::Point_t &at )
{
	m_Pivot = at;
	m_PivotSelection = m_pDocument->GetSelection();
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetGizmoShown( bool bShown )
{
	m_bGizmo = bShown;
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetGizmoMode( MapGizmoMode_t nMode )
{
	m_nGizmoChosen = m_nGizmoMode = nMode;
	if ( m_pGizmoModes )
		for ( auto *pAction : m_pGizmoModes->actions() )
			pAction->setChecked( pAction->data().toInt() == static_cast<int>( nMode ) );
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetGizmoLocal( bool bLocal )
{
	m_bGizmoLocal = bLocal;
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's cycle of what the selection's handles do; the views draw the handles anew.
//-----------------------------------------------------------------------------
void CMapEditor::SetEditMode( MapEditMode_t nMode )
{
	if ( nMode == m_nEditMode )
	{
		return;
	}
	m_nEditMode = nMode;
	if ( CPreferences::Instance().GetMapPreferences().m_bGizmoFollowsHandles )
	{
		m_nGizmoMode = nMode == MapEditMode_t::MAP_EDIT_MODE_ROTATE ? MapGizmoMode_t::MAP_GIZMO_MODE_ROTATE : nMode == MapEditMode_t::MAP_EDIT_MODE_SHEAR ? MapGizmoMode_t::MAP_GIZMO_MODE_SHEAR
																																						  : m_nGizmoChosen;
		if ( m_pGizmoModes )
			for ( auto *pAction : m_pGizmoModes->actions() )
				pAction->setChecked( pAction->data().toInt() == static_cast<int>( m_nGizmoMode ) );
		RepaintTools();
	}
	for ( CMapView *pView : GetViews() )
	{
		pView->update();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetVertexMode( MapVertexMode_t nMode )
{
	m_nVertexMode = nMode;
	// Handles of the kind no longer shown go.
	std::erase_if( m_VertexHandles, [ nMode ]( const vt::map::VertexRef_t &h ) { return ( nMode == MapVertexMode_t::MAP_VERTEX_MODE_VERTICES && h.m_bEdge ) || ( nMode == MapVertexMode_t::MAP_VERTEX_MODE_EDGES && !h.m_bEdge ); } );
	m_pBrushEdit->SyncLegacyParts();
	emit StatusMessage( nMode == MapVertexMode_t::MAP_VERTEX_MODE_BOTH ? tr( "Vertex tool: vertices and edges" ) : nMode == MapVertexMode_t::MAP_VERTEX_MODE_VERTICES ? tr( "Vertex tool: vertices only" )
																																									  : tr( "Vertex tool: edges only" ) );
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetVertexHandles( std::vector<vt::map::VertexRef_t> handles )
{
	std::ranges::sort( handles );
	handles.erase( std::ranges::unique( handles ).begin(), handles.end() );
	m_VertexHandles = std::move( handles );
	m_pBrushEdit->SyncLegacyParts();
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ToggleVertexHandle( const vt::map::VertexRef_t &handle )
{
	std::vector<vt::map::VertexRef_t> handles = m_VertexHandles;
	if ( const auto it = std::ranges::find( handles, handle ); it != handles.end() )
	{
		handles.erase( it );
	}
	else
	{
		handles.push_back( handle );
	}
	SetVertexHandles( std::move( handles ) );
}

//-----------------------------------------------------------------------------
// Purpose: The handles keep their numbers through the move (a corner stays the same corner), so
//          they stay picked.
//-----------------------------------------------------------------------------
void CMapEditor::MoveVertexHandles( const vt::map::Point_t &offset )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_VertexHandles.empty() || offset == vt::map::Point_t{} )
	{
		return;
	}
	m_pBrushEdit->SyncLegacyParts();
	m_pBrushEdit->Transform( vt::map::Transform_t::Translation( offset ) );
}

//-----------------------------------------------------------------------------
// Purpose: Every solid the selection holds (a brush entity's with it), with its handles.
//-----------------------------------------------------------------------------
std::vector<std::pair<std::uint32_t, vt::map::SolidVertices_t>> CMapEditor::GetSelectedVertices() const
{
	std::vector<std::pair<std::uint32_t, vt::map::SolidVertices_t>> out;
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return out;
	}
	const vt::map::ObjectSet_t set = vt::map::ObjectsOf( *pScene, m_pDocument->GetSelection() );
	for ( const std::uint32_t nSolid : set.m_Solids )
	{
		if ( nSolid < pScene->m_Solids.size() )
		{
			out.emplace_back( pScene->SolidObject( nSolid ), vt::map::VerticesOf( pScene->m_Solids[ nSolid ] ) );
		}
	}
	return out;
}

//-----------------------------------------------------------------------------
// Purpose: The picked cordon's picked box (its first when the pick is past its last).
//-----------------------------------------------------------------------------
std::optional<vt::map::Box_t> CMapEditor::GetCordonBox() const
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_nCordonPick >= pScene->m_Map.m_Cordons.size() )
	{
		return std::nullopt;
	}
	const std::vector<vt::map::Box_t> &boxes = pScene->m_Map.m_Cordons[ m_nCordonPick ].m_Boxes;
	const std::size_t nBox = m_nCordonBoxPick < boxes.size() ? m_nCordonBoxPick : 0;
	return nBox < boxes.size() && !boxes[ nBox ].IsEmpty() ? std::optional{ boxes[ nBox ] } : std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: With no cordon yet, the box makes Hammer's one, "cordon", switched on.
//-----------------------------------------------------------------------------
std::vector<vt::map::Cordon_t> CMapEditor::CordonsWithBox( const vt::map::Box_t &box ) const
{
	std::vector<vt::map::Cordon_t> cordons = m_pDocument->GetScene()->m_Map.m_Cordons;
	if ( m_nCordonPick >= cordons.size() )
	{
		vt::map::Cordon_t cordon;
		cordon.m_szName = "cordon";
		cordon.m_bActive = true;
		cordon.m_Boxes.push_back( box );
		cordons.push_back( cordon );
		return cordons;
	}
	std::vector<vt::map::Box_t> &boxes = cordons[ m_nCordonPick ].m_Boxes;
	if ( m_nCordonBoxPick < boxes.size() )
	{
		boxes[ m_nCordonBoxPick ] = box;
	}
	else if ( boxes.empty() )
	{
		boxes.push_back( box );
	}
	else
	{
		boxes.front() = box;
	}
	return cordons;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::IsCordonActive() const
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	return pScene && pScene->m_Map.m_bCordonsActive && !vt::map::ActiveCordonBoxes( pScene->m_Map ).empty();
}

//-----------------------------------------------------------------------------
// Purpose: The tool's box into the map, one undo step, when it differs from the cordon there.
//-----------------------------------------------------------------------------
void CMapEditor::CommitCordon()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || !m_NewBox || m_NewBox == GetCordonBox() )
	{
		return;
	}
	m_pDocument->Edit( vt::map::SetCordons( *pScene, CordonsWithBox( *m_NewBox ), pScene->m_Map.m_bCordonsActive ), tr( "Edit Cordon" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's Toggle Cordon State; nothing to turn on without a box.
//-----------------------------------------------------------------------------
void CMapEditor::ToggleCordon()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return;
	}
	const std::optional<vt::map::Box_t> box = m_nTool == MapTool_t::MAP_TOOL_CORDON && m_NewBox ? m_NewBox : GetCordonBox();
	if ( !box )
	{
		emit StatusMessage( tr( "Draw the cordon's box first (Edit Cordon Bounds)" ) );
		return;
	}
	const bool bOn = !pScene->m_Map.m_bCordonsActive;
	m_pDocument->Edit( vt::map::SetCordons( *pScene, CordonsWithBox( *box ), bOn ), bOn ? tr( "Cordon On" ) : tr( "Cordon Off" ) );
	emit StatusMessage( bOn ? tr( "Cordon on: only what is inside it is shown and compiled" ) : tr( "Cordon off" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetNewBox( std::optional<vt::map::Box_t> box, std::optional<MapGridPlane_t> plane )
{
	if ( !box )
	{
		plane.reset();
	}
	if ( box == m_NewBox && plane == m_NewBoxPlane )
	{
		return;
	}
	m_NewBox = box;
	m_NewBoxPlane = plane;
	// The Terrain Generator takes the block tool's box (along the world's axes) as its own.
	if ( m_nTool == MapTool_t::MAP_TOOL_BLOCK && box && !plane && m_pTerrain )
	{
		// A box drawn away from the terrain being edited is for a new one.
		if ( m_pTerrain->GetEditingTerrain() != 0 && !box->Intersects( m_pTerrain->GetEditingFaces().m_Box ) )
			m_pTerrain->StopEditing();
		m_pTerrain->SetBox( *box );
	}
	// The Building Generator too, while it is the kind Enter makes.
	if ( m_nTool == MapTool_t::MAP_TOOL_BLOCK && box && !plane && m_pBuilding && m_nNewObjectKind == NewObjectKind_t::NEW_OBJECT_KIND_BUILDING )
		m_pBuilding->SetBox( *box );
	RepaintTools();
	AskPrimitivePreview();
	AskTerrainLines();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::AskPrimitivePreview()
{
	if ( m_pPrimitivePreviewTimer )
	{
		m_pPrimitivePreviewTimer->start();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Made on a map of its own, as the building generator's preview, in the box being
//          drawn, else the last one made, else a block's worth; a box on a turned plane shows
//          in its plane's own measures.
//-----------------------------------------------------------------------------
void CMapEditor::UpdatePrimitivePreview()
{
	if ( !m_pPrimitivePreview )
	{
		return;
	}
	vt::map::Box_t box{ { 0, 0, 0 }, { 128, 128, 128 } };
	if ( m_NewBox )
	{
		box = *m_NewBox;
	}
	else if ( !m_LastBox.IsEmpty() )
	{
		box = m_LastBox;
	}
	const vt::map::Point_t size = box.GetSize();
	if ( size[ 0 ] <= 0.0 || size[ 1 ] <= 0.0 || size[ 2 ] <= 0.0 )
	{
		m_pPrimitivePreview->SetShapes( {}, box );
		return;
	}
	const vt::map::CMap scratch;
	const auto nKind = static_cast<vt::map::Primitive_t>( m_pPrimitive->currentData().toInt() );
	std::vector<vt::map::SolidGeometry_t> shapes;
	for ( const vt::map::Solid_t &solid : vt::map::MakePrimitiveSolids( scratch, nKind, box, {}, m_pSides->value(), m_NewBoxView ) )
	{
		shapes.push_back( vt::map::BuildSolid( solid ) );
	}
	m_pPrimitivePreview->SetShapes( std::move( shapes ), box );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::pair<double, double> CMapEditor::GetNewBoxDepth( int nAxis ) const
{
	const auto a = static_cast<std::size_t>( nAxis );
	// A turned box's measures are its plane's, not the world's.
	if ( m_NewBox && !m_NewBoxPlane )
	{
		return { m_NewBox->m_Mins[ a ], m_NewBox->m_Maxs[ a ] };
	}
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	if ( !bounds.IsEmpty() && bounds.m_Maxs[ a ] > bounds.m_Mins[ a ] )
	{
		return { bounds.m_Mins[ a ], bounds.m_Maxs[ a ] };
	}
	return { m_LastBox.m_Mins[ a ], m_LastBox.m_Maxs[ a ] };
}

//-----------------------------------------------------------------------------
// Purpose: Each new solid gets an editor colour of its own, as Hammer gives one: no red, green
//          and blue from 100 up (what the maps it saved hold).
//-----------------------------------------------------------------------------
void CMapEditor::CreateBlock()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || !m_NewBox )
	{
		return;
	}
	const vt::map::Box_t box = *m_NewBox;
	const std::optional<MapGridPlane_t> plane = m_NewBoxPlane;
	for ( std::size_t a = 0; a < 3; a++ )
	{
		if ( box.m_Maxs[ a ] - box.m_Mins[ a ] <= 0.0 )
		{
			emit StatusMessage( tr( "The box is flat: drag its sides apart in another view first" ) );
			return;
		}
	}
	const vt::map::HammerDefaults_t &defaults = m_pDocument->GetDefaults();
	// Hammer writes material names in capitals.
	const std::string szMaterial = GetCurrentMaterial().trimmed().toUpper().toStdString();
	vt::map::FaceDefaults_t faces;
	if ( !szMaterial.empty() )
	{
		faces.m_szMaterial = szMaterial;
	}
	faces.m_flTextureScale = defaults.m_flTextureScale;
	faces.m_nLightmapScale = defaults.m_nLightmapScale;
	QRandomGenerator *pRandom = QRandomGenerator::global();
	faces.m_Color = { 0, static_cast<std::uint8_t>( pRandom->bounded( 100, 256 ) ), static_cast<std::uint8_t>( pRandom->bounded( 100, 256 ) ) };
	std::vector<std::uint32_t> added;
	const auto nKind = static_cast<vt::map::Primitive_t>( m_pPrimitive->currentData().toInt() );
	std::vector<vt::map::Solid_t> solids = vt::map::MakePrimitiveSolids( pScene->m_Map, nKind, box, faces, m_pSides->value(), m_NewBoxView );
	if ( plane )
	{
		// Made along the world's axes, then stood on the plane: its textures turn with it, so
		// they lie on its faces as they would on a block not turned.
		vt::map::Transform_t placement;
		for ( std::size_t nRow = 0; nRow < 3; nRow++ )
			for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
				placement.m_Rotation[ nRow * 3 + nAxis ] = plane->m_Axes[ nAxis ][ nRow ];
		placement.m_Offset = plane->m_Origin;
		for ( vt::map::Solid_t &solid : solids )
			solid = vt::map::TransformSolid( solid, placement, true );
	}
	vt::map::MapEdit_t edit = vt::map::AddObjects( *pScene, std::move( solids ), {}, &added );
	if ( !plane )
	{
		m_LastBox = box;
	}
	SetNewBox( std::nullopt );
	AskPrimitivePreview();
	const QString szName = tr( "Create %1" ).arg( m_pPrimitive->currentText() );
	if ( added.size() <= 1 )
	{
		m_pDocument->Edit( std::move( edit ), szName, std::move( added ) );
		return;
	}
	// A torus's pieces, grouped so a click takes the whole ring, as the building generator's.
	QUndoStack *pUndo = m_pDocument->GetUndoStack();
	pUndo->beginMacro( szName );
	m_pDocument->Edit( std::move( edit ), szName, added );
	vt::map::MapEdit_t group = vt::map::GroupObjects( *m_pDocument->GetScene(), added, nullptr );
	if ( !group.IsEmpty() )
		m_pDocument->Edit( std::move( group ), tr( "Group" ), added );
	pUndo->endMacro();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetEntityMarker( std::optional<vt::map::Point_t> at )
{
	if ( at == m_EntityMarker )
	{
		return;
	}
	m_EntityMarker = at;
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose: Camera changes are editor metadata and never rebuild or invalidate brush geometry.
//-----------------------------------------------------------------------------
void CMapEditor::SetCameras( std::vector<vt::map::Camera_t> cameras, int nActive, const QString &szName )
{
	for ( auto *pView : GetViews() )
		if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
			p2D->CancelCameraDrag();
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	nActive = std::clamp( nActive, -1, static_cast<int>( cameras.size() ) - 1 );
	if ( cameras == pScene->m_Map.m_Cameras && nActive == pScene->m_Map.m_nActiveCamera )
		return;
	vt::map::MapEdit_t edit;
	edit.m_Cameras = std::pair{ std::move( cameras ), nActive };
	m_pDocument->Edit( std::move( edit ), szName );
}

//-----------------------------------------------------------------------------
// Purpose: PgUp advances and PgDn goes back, from either a 2D or a 3D camera-tool view.
//-----------------------------------------------------------------------------
void CMapEditor::StepCamera( int nDirection )
{
	for ( auto *pView : GetViews() )
		if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
			p2D->CancelCameraDrag();
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene || pScene->m_Map.m_Cameras.empty() )
		return;
	const int nCount = static_cast<int>( pScene->m_Map.m_Cameras.size() );
	const int nOld = pScene->m_Map.m_nActiveCamera;
	const int nActive = nOld < 0 ? ( nDirection > 0 ? 0 : nCount - 1 ) : ( nOld + nCount + nDirection ) % nCount;
	SetCameras( pScene->m_Map.m_Cameras, nActive, tr( "Activate Camera" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Hammer keeps an origin camera after deleting the last saved viewpoint (VDC).
//-----------------------------------------------------------------------------
void CMapEditor::DeleteCamera()
{
	for ( auto *pView : GetViews() )
		if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
			p2D->CancelCameraDrag();
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene || pScene->m_Map.m_Cameras.empty() )
		return;
	auto cameras = pScene->m_Map.m_Cameras;
	const int nActive = std::clamp( pScene->m_Map.m_nActiveCamera, 0, static_cast<int>( cameras.size() ) - 1 );
	cameras.erase( cameras.begin() + nActive );
	if ( cameras.empty() )
		cameras.push_back( { {}, { 0, 64, 0 } } );
	const int nNext = std::min( nActive, static_cast<int>( cameras.size() ) - 1 );
	SetCameras( std::move( cameras ), nNext, tr( "Delete Camera" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Only edited camera metadata drives the live view; ordinary edits preserve free flight.
//-----------------------------------------------------------------------------
void CMapEditor::SyncMapCameras()
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene || ( m_LastCameras == pScene->m_Map.m_Cameras && m_nLastActiveCamera == pScene->m_Map.m_nActiveCamera ) )
		return;
	m_LastCameras = pScene->m_Map.m_Cameras;
	m_nLastActiveCamera = pScene->m_Map.m_nActiveCamera;
	if ( m_nLastActiveCamera < 0 || static_cast<std::size_t>( m_nLastActiveCamera ) >= m_LastCameras.size() )
		return;
	const auto &saved = m_LastCameras[ m_nLastActiveCamera ];
	for ( auto *pView : GetViews() )
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			auto camera = p3D->GetCamera();
			camera.LookAt( saved.m_Position, saved.m_Look );
			p3D->SetCamera( camera );
		}
}

//-----------------------------------------------------------------------------
// Purpose: A prefab VMF is the selection at its current coordinates, referenced to map origin.
//-----------------------------------------------------------------------------
bool CMapEditor::SavePrefab( const QString &szPath, QString *pError ) const
{
	const auto *pScene = m_pDocument->GetScene();
	const auto szText = pScene ? vt::map::SelectionToPrefab( *pScene, m_pDocument->GetSelection() ) : std::string{};
	if ( szText.empty() )
	{
		if ( pError )
			*pError = tr( "Select objects to create a prefab" );
		return false;
	}
	QSaveFile file( szPath );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( szText.data(), static_cast<qint64>( szText.size() ) ) != static_cast<qint64>( szText.size() ) || !file.commit() )
	{
		if ( pError )
			*pError = file.errorString();
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Save through the shared chooser, starting in this game's dedicated prefab folder.
//-----------------------------------------------------------------------------
void CMapEditor::CreatePrefab()
{
	if ( m_pDocument->GetSelection().empty() )
	{
		emit StatusMessage( tr( "Select objects to create a prefab" ) );
		return;
	}
	QString szStart = QStringLiteral( "selection.vmf" );
	if ( const auto &game = m_pDocument->GetGame(); game )
	{
		const auto folder = game->m_GameDir / "prefabs";
		QDir{}.mkpath( QString::fromStdString( folder.string() ) );
		szStart = QString::fromStdString( ( folder / "selection.vmf" ).string() );
	}
	auto szFile = AskSaveFile( this, tr( "Create Prefab" ), szStart, tr( "Hammer prefabs (*.vmf)" ) );
	if ( szFile.isEmpty() )
		return;
	if ( !szFile.endsWith( QStringLiteral( ".vmf" ), Qt::CaseInsensitive ) )
		szFile += QStringLiteral( ".vmf" );
	QString szError;
	if ( !SavePrefab( szFile, &szError ) )
	{
		emit StatusMessage( szError );
		return;
	}
	FillPrefabs();
	emit StatusMessage( tr( "Prefab saved to %1" ).arg( QDir::fromNativeSeparators( szFile ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The Entity tool inserts a chosen prefab at the marker or traced surface, at full size.
//-----------------------------------------------------------------------------
void CMapEditor::PlacePrefab( const vt::map::Point_t &at )
{
	const auto *pScene = m_pDocument->GetScene();
	const auto szFile = m_pPrefabObjects->currentData().toString();
	if ( !pScene || szFile.isEmpty() )
	{
		emit StatusMessage( tr( "Choose a prefab from a library" ) );
		return;
	}
	std::vector<std::uint32_t> added;
	std::string szError;
	auto edit = vt::map::PlacePrefab( *pScene, std::filesystem::path{ szFile.toStdString() }, at, &added, &szError );
	if ( !szError.empty() )
	{
		emit StatusMessage( QString::fromStdString( szError ) );
		return;
	}
	m_pDocument->Edit( std::move( edit ), tr( "Insert Prefab" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose: Open the selected instance's actual source file, using the viewer's resolver.
//-----------------------------------------------------------------------------
void CMapEditor::EditInstance()
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	for ( const auto nObject : m_pDocument->GetSelection() )
	{
		if ( pScene->IsSolidObject( nObject ) )
			continue;
		const auto &entity = pScene->m_Map.m_Entities[ pScene->GetIndex( nObject ) ];
		if ( entity.GetClassname() != "func_instance" )
			continue;
		if ( const auto path = vt::map::FindInstanceFile( entity.GetValue( "file" ), pScene->m_InstanceOptions ) )
			emit OpenInstanceRequested( QString::fromStdString( path->string() ) );
		else
			emit StatusMessage( tr( "The instance map could not be found" ) );
		return;
	}
	emit StatusMessage( tr( "Select a func_instance to edit its map" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Replace selected or all instances atomically with the objects the viewer resolved.
//-----------------------------------------------------------------------------
void CMapEditor::CollapseInstances( bool bAll )
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	auto objects = m_pDocument->GetSelection();
	if ( bAll )
	{
		objects.clear();
		for ( std::uint32_t e = 0; e < pScene->m_Map.m_Entities.size(); ++e )
			if ( !pScene->m_Map.m_Entities[ e ].m_bDeleted && pScene->m_Map.m_Entities[ e ].GetClassname() == "func_instance" )
				objects.push_back( pScene->EntityObject( e ) );
	}
	std::vector<std::uint32_t> added;
	std::string szError;
	auto edit = vt::map::CollapseInstances( *pScene, objects, &added, &szError );
	if ( !szError.empty() )
	{
		emit StatusMessage( QString::fromStdString( szError ) );
		return;
	}
	m_pDocument->Edit( std::move( edit ), tr( "Collapse Instances" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose: Place one overlay on its first face; the handles and Properties add the rest.
//-----------------------------------------------------------------------------
void CMapEditor::PlaceOverlay( const vt::map::Point_t &origin, const vt::map::Point_t &normal, vt::map::FaceRef_t face )
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene || face.m_nSolid >= pScene->m_Map.m_Solids.size() )
		return;
	const auto &solid = pScene->m_Map.m_Solids[ face.m_nSolid ];
	if ( face.m_nSide >= solid.m_Sides.size() )
		return;
	std::vector<std::uint32_t> added;
	auto overlay = vt::map::MakeOverlay( pScene->m_Map, origin, normal, solid.m_Sides[ face.m_nSide ].m_nId, GetCurrentMaterial().trimmed().toUpper().toStdString(), { 64, 64 }, m_pOverlayKind->currentData().toBool() );
	auto edit = vt::map::AddObjects( *pScene, {}, { std::move( overlay ) }, &added );
	m_pDocument->Edit( std::move( edit ), tr( "Create Overlay" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose: The face picker changes assignments while keeping the overlay itself selected.
//-----------------------------------------------------------------------------
void CMapEditor::AssignOverlayFace( vt::map::FaceRef_t face, const QString &szKey, bool bToggle, bool bReplace )
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene || face.m_nSolid >= pScene->m_Map.m_Solids.size() || face.m_nSide >= pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides.size() )
		return;
	const int nSide = pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ].m_nId;
	const std::string szSides = szKey.toStdString();
	auto edit = vt::map::EditEntities( *pScene, m_pDocument->GetSelection(), [ & ]( vt::map::Entity_t &entity ) {
		if ( entity.GetClassname() == "info_overlay" || entity.GetClassname() == "info_overlay_transition" )
			vt::map::AssignOverlayFace( pScene->m_Map, entity, szSides, nSide, bToggle, bReplace );
	} );
	m_pDocument->Edit( std::move( edit ), tr( "Assign Overlay Face" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Enter or leave Properties' face assignment mode without changing the selected tool.
//-----------------------------------------------------------------------------
void CMapEditor::SetFacePickKey( const QString &szKey )
{
	if ( m_szFacePickKey == szKey )
		return;
	m_szFacePickKey = szKey;
	emit FacePickChanged( szKey );
	for ( auto *pView : GetViews() )
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
			p3D->UpdateCursor();
}

//-----------------------------------------------------------------------------
// Purpose: Stamp the current material exactly on the picked floor, wall or ceiling.
//-----------------------------------------------------------------------------
void CMapEditor::PlaceDecal( const vt::map::Point_t &origin )
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	std::vector<std::uint32_t> added;
	auto edit = vt::map::AddObjects( *pScene, {}, { vt::map::MakeDecal( pScene->m_Map, origin, GetCurrentMaterial().trimmed().toUpper().toStdString() ) }, &added );
	m_pDocument->Edit( std::move( edit ), tr( "Create Decal" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose: Only point classes: a brush entity is made from brushes (Tie to Entity).
//-----------------------------------------------------------------------------
void CMapEditor::PlaceEntity( const vt::map::Point_t &origin )
{
	if ( m_pObjectCategory->currentIndex() == 1 )
	{
		PlacePrefab( origin );
		return;
	}
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::string szClass = GetEntityClass().trimmed().toStdString();
	if ( !pScene )
	{
		return;
	}
	if ( szClass.empty() )
	{
		emit StatusMessage( tr( "Pick a class for the entity tool to place" ) );
		return;
	}
	const vt::map::FgdClass_t *pClass = pScene->m_pFgd ? pScene->m_pFgd->Find( szClass ) : nullptr;
	if ( pClass && !pClass->IsPointClass() )
	{
		emit StatusMessage( tr( "%1 is a brush entity: make its brushes, then tie them to it" ).arg( QString::fromStdString( pClass->m_szName ) ) );
		return;
	}
	std::vector<std::uint32_t> added;
	vt::map::Entity_t entity = vt::map::MakePointEntity( pScene->m_Map, pScene->m_pFgd.get(), szClass, origin );
	if ( m_pRandomYaw && m_pRandomYaw->isChecked() )
	{
		const std::string szAngles = "0 " + std::to_string( QRandomGenerator::global()->bounded( 360 ) ) + " 0";
		auto it = std::ranges::find_if( entity.m_Keys, []( const auto &key ) { return vt::kv1::EqualsIgnoreCase( key.m_szKey, "angles" ); } );
		if ( it != entity.m_Keys.end() )
			it->m_szValue = pScene->m_Map.Store( szAngles );
		else
			entity.m_Keys.push_back( { "angles", pScene->m_Map.Store( szAngles ), {} } );
	}
	vt::map::MapEdit_t edit = vt::map::AddObjects( *pScene, {}, { std::move( entity ) }, &added );
	m_pDocument->Edit( std::move( edit ), tr( "Create Entity" ), std::move( added ) );
	m_pRecent->AddClass( QString::fromStdString( szClass ) );
}

//-----------------------------------------------------------------------------
// Purpose: A model from the Recent panel onto the selected entities, one step to undo; with
//          none selected it is copied, to paste where it's wanted.
//-----------------------------------------------------------------------------
void CMapEditor::ApplyModel( const QString &szModel )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	std::vector<std::uint32_t> entities;
	for ( const std::uint32_t nObject : m_pDocument->GetSelection() )
	{
		if ( pScene && !pScene->IsSolidObject( nObject ) && !pScene->IsDeleted( nObject ) )
			entities.push_back( nObject );
	}
	if ( entities.empty() )
	{
		QGuiApplication::clipboard()->setText( szModel );
		emit StatusMessage( tr( "Copied %1: select entities to give them a model" ).arg( szModel ) );
		return;
	}
	const std::string szValue = szModel.toStdString();
	m_pDocument->Edit( vt::map::EditEntities( *pScene, entities, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetKeyValue( pScene->m_Map, entity, "model", szValue ); } ), tr( "Change model" ) );
	m_pRecent->AddModel( szModel );
}

//-----------------------------------------------------------------------------
// Purpose: The origin goes out from the surface by as much as the class's box reaches behind it,
//          so the box rests on the surface; on a floor, wall or ceiling the grid places it along
//          the surface.
//-----------------------------------------------------------------------------
void CMapEditor::PlaceEntityOn( const vt::map::Point_t &point, const vt::map::Point_t &normal )
{
	if ( m_pObjectCategory->currentIndex() == 1 )
	{
		PlacePrefab( point );
		return;
	}
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return;
	}
	const std::string szClass = GetEntityClass().trimmed().toStdString();
	vt::map::Entity_t probe;
	probe.m_Keys.push_back( { "classname", szClass, {} } );
	const vt::map::Box_t box = vt::map::DescribeEntity( probe, pScene->m_pFgd.get() ).m_Box;
	double flBehind = std::numeric_limits<double>::max();
	for ( int nCorner = 0; nCorner < 8; nCorner++ )
	{
		const vt::map::Point_t corner{ ( nCorner & 1 ) ? box.m_Maxs[ 0 ] : box.m_Mins[ 0 ], ( nCorner & 2 ) ? box.m_Maxs[ 1 ] : box.m_Mins[ 1 ], ( nCorner & 4 ) ? box.m_Maxs[ 2 ] : box.m_Mins[ 2 ] };
		flBehind = std::min( flBehind, vt::map::Dot( corner, normal ) );
	}
	vt::map::Point_t origin = vt::map::Subtract( point, vt::map::Scale( normal, flBehind ) );
	std::size_t nFacing = 0;
	for ( std::size_t a = 1; a < 3; a++ )
	{
		nFacing = std::abs( normal[ a ] ) > std::abs( normal[ nFacing ] ) ? a : nFacing;
	}
	if ( m_Settings.m_bSnapToGrid && std::abs( normal[ nFacing ] ) > 0.999 )
	{
		const auto flGrid = static_cast<double>( m_Settings.m_nGridSize );
		for ( std::size_t a = 0; a < 3; a++ )
		{
			if ( a != nFacing )
			{
				origin[ a ] = std::round( origin[ a ] / flGrid ) * flGrid;
			}
		}
	}
	PlaceEntity( origin );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapEditor::GetCurrentMaterial() const
{
	return m_pMaterial ? m_pMaterial->text() : QString{};
}

//-----------------------------------------------------------------------------
// Purpose: Shown in lower case, as Hammer++ shows material names; what goes into the map is
//          written in capitals, as Hammer++ writes them.
//-----------------------------------------------------------------------------
void CMapEditor::SetCurrentMaterial( const QString &szMaterial )
{
	const QString szClean = szMaterial.trimmed().toLower();
	if ( szClean.isEmpty() )
	{
		return;
	}
	if ( m_pRecentMaterials )
	{
		QStringList recent;
		recent << szClean;
		for ( int i = 0; i < m_pRecentMaterials->count() && recent.size() < 10; ++i )
			if ( m_pRecentMaterials->itemText( i ) != szClean )
				recent << m_pRecentMaterials->itemText( i );
		const QSignalBlocker blocker( m_pRecentMaterials );
		m_pRecentMaterials->clear();
		m_pRecentMaterials->addItems( recent );
		QSettings{}.setValue( QStringLiteral( "mapTextures/" ) + GetCameraKey(), recent );
		if ( m_pRecent )
			m_pRecent->SetTextures( recent );
	}
	QStringList suggestions;
	for ( const auto &szName : m_pDocument->GetScene() ? m_pDocument->GetScene()->m_Materials : std::vector<std::string>{} )
		suggestions << QString::fromStdString( szName ).toLower();
	if ( m_pRecentMaterials )
		for ( int i = 0; i < m_pRecentMaterials->count(); ++i )
			suggestions << m_pRecentMaterials->itemText( i );
	suggestions.removeDuplicates();
	if ( auto *pCompleter = m_pMaterial->completer() )
		if ( auto *pModel = qobject_cast<QStringListModel *>( pCompleter->model() ) )
			pModel->setStringList( suggestions );
	m_pMaterial->setText( szClean );
	emit CurrentMaterialChanged( szClean );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::BrowseMaterial()
{
	const std::optional<vt::vfs::CGameInfo> &game = m_pDocument->GetGame();
	if ( !game )
	{
		emit StatusMessage( tr( "Open a game to browse its textures" ) );
		return;
	}
	QStringList used;
	for ( const std::string &szMaterial : m_pDocument->GetScene() ? m_pDocument->GetScene()->m_Materials : std::vector<std::string>{} )
	{
		used << QString::fromStdString( szMaterial );
	}
	if ( const std::optional<QString> szPicked = CMaterialBrowser::Pick( this, *game, used, GetCurrentMaterial() ) )
	{
		SetCurrentMaterial( *szPicked );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetSelectedFaces( std::vector<vt::map::FaceRef_t> faces, bool bLiftFirst )
{
	std::ranges::sort( faces );
	faces.erase( std::ranges::unique( faces ).begin(), faces.end() );
	m_SelectedFaces = std::move( faces );
	const auto *pScene = m_pDocument->GetScene();
	if ( bLiftFirst && m_pFaceEdit->GetMode() == FaceEditMode_t::FACE_EDIT_MODE_LIFT_SELECT && pScene && !m_SelectedFaces.empty() )
	{
		const auto &face = m_SelectedFaces.front();
		if ( face.m_nSolid < pScene->m_Map.m_Solids.size() && face.m_nSide < pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides.size() )
			m_pFaceEdit->LiftFrom( pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ] );
	}
	m_pFaceEdit->Refresh();
	RepaintTools();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ToggleFace( const vt::map::FaceRef_t &face )
{
	std::vector<vt::map::FaceRef_t> faces = m_SelectedFaces;
	if ( const auto it = std::ranges::find( faces, face ); it != faces.end() )
	{
		faces.erase( it );
	}
	else
	{
		faces.push_back( face );
	}
	SetSelectedFaces( std::move( faces ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::EditSelectedFaces( const QString &szName, const std::function<void( vt::map::Side_t &, const vt::map::Point_t &, const std::vector<vt::map::Point_t> & )> &pfnEdit )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || m_SelectedFaces.empty() )
	{
		return;
	}
	vt::map::MapEdit_t edit = vt::map::EditFaces( *pScene, m_SelectedFaces, [ & ]( vt::map::Side_t &side, const std::vector<vt::map::Point_t> &points ) {
		const std::optional<vt::map::Plane_t> plane = vt::map::PlaneFromPoints( side.m_Plane );
		pfnEdit( side, plane ? plane->m_Normal : vt::map::Point_t{ 0, 0, 1 }, points );
	} );
	if ( !edit.IsEmpty() )
	{
		m_pDocument->Edit( std::move( edit ), szName );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<vt::map::FaceRef_t> CMapEditor::GetFaceTargets() const
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return {};
	}
	return !m_SelectedFaces.empty() ? m_SelectedFaces : vt::map::FacesOf( *pScene, m_pDocument->GetSelection() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::EditDisplacementFaces( const QString &szName, const std::function<bool( std::vector<vt::map::DispFace_t> & )> &pfnEdit, const QString &szNothing )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::vector<vt::map::FaceRef_t> faces = GetFaceTargets();
	if ( !pScene || faces.empty() )
	{
		emit StatusMessage( tr( "Select faces (or objects) first" ) );
		return;
	}
	vt::map::MapEdit_t edit = vt::map::EditDisplacements( *pScene, faces, pfnEdit );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( szNothing );
		return;
	}
	m_pDocument->Edit( std::move( edit ), szName );
	m_pFaceEdit->Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's Create: faces that already have one, or aren't four-sided, are left.
//-----------------------------------------------------------------------------
void CMapEditor::CreateDisplacements( int nPower )
{
	EditDisplacementFaces( tr( "Create Displacement" ), [ nPower ]( std::vector<vt::map::DispFace_t> &refs ) {
		bool bMade = false;
		for ( vt::map::DispFace_t &ref : refs )
		{
			if ( ref.m_pDisp || !ref.m_pFace )
			{
				continue;
			}
			if ( std::optional<vt::map::DispInfo_t> disp = vt::map::MakeDisplacement( *ref.m_pFace, nPower ) )
			{
				ref.m_pSide->m_pDisp = std::make_unique<vt::map::DispInfo_t>( std::move( *disp ) );
				bMade = true;
			}
		}
		return bMade; }, tr( "No four-sided face without a displacement is selected" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::DestroyDisplacements()
{
	EditDisplacementFaces( tr( "Destroy Displacement" ), []( std::vector<vt::map::DispFace_t> &refs ) {
		bool bGone = false;
		for ( vt::map::DispFace_t &ref : refs )
		{
			if ( ref.m_pDisp )
			{
				ref.m_pSide->m_pDisp.reset();
				bGone = true;
			}
		}
		return bGone; }, tr( "No selected face has a displacement" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SewDisplacements()
{
	EditDisplacementFaces( tr( "Sew" ), []( std::vector<vt::map::DispFace_t> &refs ) { return vt::map::SewDisplacements( refs ); }, tr( "Nothing to sew: no selected displacement's edge meets another selected face's" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SubdivideDisplacements()
{
	EditDisplacementFaces( tr( "Subdivide" ), []( std::vector<vt::map::DispFace_t> &refs ) { return vt::map::SubdivideDisplacements( refs ); }, tr( "Nothing to subdivide among the selected faces" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::NoiseDisplacements( double flMin, double flMax )
{
	const std::uint32_t nSeed = QRandomGenerator::global()->generate();
	EditDisplacementFaces( tr( "Noise" ), [ = ]( std::vector<vt::map::DispFace_t> &refs ) {
		bool bAny = false;
		std::uint32_t n = 0;
		for ( vt::map::DispFace_t &ref : refs )
		{
			if ( ref.m_pDisp && ref.m_pFace )
			{
				vt::map::AddNoise( *ref.m_pDisp, flMin, flMax, ref.m_pFace->m_Plane.m_Normal, nSeed + n++ );
				bAny = true;
			}
		}
		return bAny; }, tr( "No selected face has a displacement" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::InvertDisplacementAlpha()
{
	EditDisplacementFaces( tr( "Invert Alpha" ), []( std::vector<vt::map::DispFace_t> &refs ) {
		bool bAny = false;
		for ( vt::map::DispFace_t &ref : refs )
		{
			if ( ref.m_pDisp )
			{
				vt::map::InvertAlpha( *ref.m_pDisp );
				bAny = true;
			}
		}
		return bAny; }, tr( "No selected face has a displacement" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SetDisplacementAttributes( int nPower, double flElevation, double flScale, std::optional<int> nFlags )
{
	EditDisplacementFaces( tr( "Displacement Attributes" ), [ = ]( std::vector<vt::map::DispFace_t> &refs ) {
		bool bAny = false;
		for ( vt::map::DispFace_t &ref : refs )
		{
			if ( !ref.m_pDisp || ( ref.m_pDisp->m_nPower == nPower && ref.m_pDisp->m_flElevation == flElevation && flScale == 1.0 && ( !nFlags || ref.m_pDisp->m_nFlags == *nFlags ) ) )
			{
				continue;
			}
			vt::map::SetDisplacementPower( *ref.m_pDisp, nPower );
			ref.m_pDisp->m_flElevation = flElevation;
			if ( flScale != 1.0 )
			{
				vt::map::ScaleDisplacement( *ref.m_pDisp, flScale );
			}
			if ( nFlags )
			{
				ref.m_pDisp->m_nFlags = *nFlags;
			}
			bAny = true;
		}
		return bAny; }, tr( "The selected displacements have those already" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<vt::map::FaceRef_t> CMapEditor::GetPaintFaces( const std::optional<vt::map::FaceRef_t> & ) const
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return {};
	}
	if ( m_pFaceEdit->IsSelectedOnly() )
	{
		return vt::map::DisplacementFaces( *pScene, m_SelectedFaces );
	}
	std::vector<vt::map::FaceRef_t> faces;
	for ( std::uint32_t nSolid = 0; nSolid < pScene->m_Map.m_Solids.size(); ++nSolid )
	{
		if ( !m_pDocument->IsShown( pScene->SolidObject( nSolid ) ) || pScene->m_Map.m_Solids[ nSolid ].m_bDeleted )
		{
			continue;
		}
		const auto &sides = pScene->m_Map.m_Solids[ nSolid ].m_Sides;
		for ( std::uint32_t nSide = 0; nSide < sides.size(); ++nSide )
		{
			if ( sides[ nSide ].m_pDisp )
			{
				faces.push_back( { nSolid, nSide } );
			}
		}
	}
	return faces;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::CommitDisplacements( const vt::map::CScene &scene, const std::vector<std::pair<vt::map::FaceRef_t, vt::map::DispInfo_t>> &painted, const QString &szName )
{
	std::vector<vt::map::FaceRef_t> faces;
	for ( const auto &[ face, disp ] : painted )
	{
		faces.push_back( face );
	}
	vt::map::MapEdit_t edit = vt::map::EditDisplacements( scene, faces, [ & ]( std::vector<vt::map::DispFace_t> &refs ) {
		for ( vt::map::DispFace_t &ref : refs )
		{
			for ( const auto &[ face, disp ] : painted )
			{
				if ( face == ref.m_Ref && ref.m_pDisp )
				{
					*ref.m_pDisp = disp;
				}
			}
		}
		// Hammer's Autosew: the painted displacements sewn after the stroke.
		if ( m_pFaceEdit->IsAutosew() && ( szName == tr( "Paint Geometry" ) || szName == tr( "Sculpt" ) ) )
		{
			vt::map::SewDisplacements( refs );
		}
		return true;
	} );
	if ( !edit.IsEmpty() )
	{
		if ( m_pDocument->IsPreviewing() )
		{
			if ( m_pFaceEdit->IsAutosew() )
				m_pDocument->Preview( edit, true );
			m_pDocument->CommitDisplacementPreview( std::move( edit ), szName );
		}
		else
			m_pDocument->Edit( std::move( edit ), szName );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ApplyCurrentTexture( bool bValues )
{
	ApplyMaterial( GetCurrentMaterial(), bValues );
}

//-----------------------------------------------------------------------------
// Purpose: Every shown face whose material is the current texture becomes the face selection
//          (Hammer's Mark), in the texture tool so the faces show picked.
//-----------------------------------------------------------------------------
void CMapEditor::MarkCurrentTexture()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::string szMaterial = GetCurrentMaterial().trimmed().toStdString();
	if ( !pScene || szMaterial.empty() )
		return;
	std::vector<vt::map::FaceRef_t> faces;
	for ( std::size_t s = 0; s < pScene->m_Map.m_Solids.size(); s++ )
	{
		const vt::map::Solid_t &solid = pScene->m_Map.m_Solids[ s ];
		if ( solid.m_bDeleted || !m_pDocument->IsShown( pScene->SolidObject( s ) ) )
			continue;
		for ( std::size_t i = 0; i < solid.m_Sides.size(); i++ )
			if ( vt::kv1::EqualsIgnoreCase( solid.m_Sides[ i ].m_szMaterial, szMaterial ) )
				faces.push_back( { static_cast<std::uint32_t>( s ), static_cast<std::uint32_t>( i ) } );
	}
	if ( m_nTool != MapTool_t::MAP_TOOL_TEXTURE )
		SetTool( MapTool_t::MAP_TOOL_TEXTURE );
	SetSelectedFaces( std::move( faces ) );
	m_pFaceEdit->Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: See MapEditor.h.
//-----------------------------------------------------------------------------
void CMapEditor::ApplyMaterial( const QString &szName, bool bValues )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::string szMaterial = szName.trimmed().toUpper().toStdString();
	if ( !pScene || szMaterial.empty() )
	{
		return;
	}
	const std::vector<vt::map::FaceRef_t> faces = !m_SelectedFaces.empty() ? m_SelectedFaces : vt::map::FacesOf( *pScene, m_pDocument->GetSelection() );
	vt::map::MapEdit_t edit = vt::map::EditFaces( *pScene, faces, [ & ]( vt::map::Side_t &side, const std::vector<vt::map::Point_t> & ) {
		vt::map::SetMaterial( pScene->m_Map, side, szMaterial );
		if ( bValues )
		{
			m_pFaceEdit->ApplyValuesTo( side );
		}
	} );
	if ( !edit.IsEmpty() )
	{
		m_pDocument->Edit( std::move( edit ), tr( "Apply Texture" ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's modes: Ctrl adds or removes the face, Shift takes the whole brush
//          (Ctrl+Shift adds it); Lift puts the face's texture and values in the sheet.
//-----------------------------------------------------------------------------
void CMapEditor::ClickFace( const vt::map::FaceRef_t &face, Qt::KeyboardModifiers modifiers )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || face.m_nSolid >= pScene->m_Map.m_Solids.size() )
	{
		return;
	}
	const FaceEditMode_t nMode = m_pFaceEdit->GetMode();
	if ( nMode == FaceEditMode_t::FACE_EDIT_MODE_APPLY || nMode == FaceEditMode_t::FACE_EDIT_MODE_APPLY_VALUES )
	{
		ApplyToFace( face, nMode == FaceEditMode_t::FACE_EDIT_MODE_APPLY_VALUES );
		return;
	}
	if ( nMode != FaceEditMode_t::FACE_EDIT_MODE_SELECT )
	{
		m_pFaceEdit->LiftFrom( pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ] );
	}
	if ( nMode == FaceEditMode_t::FACE_EDIT_MODE_LIFT )
	{
		return;
	}
	std::vector<vt::map::FaceRef_t> picked{ face };
	if ( modifiers.testFlag( Qt::ShiftModifier ) )
	{
		picked = vt::map::FacesOf( *pScene, { pScene->SolidObject( face.m_nSolid ) } );
	}
	if ( modifiers.testFlag( Qt::ControlModifier ) )
	{
		std::vector<vt::map::FaceRef_t> faces = m_SelectedFaces;
		for ( const vt::map::FaceRef_t &one : picked )
		{
			if ( const auto it = std::ranges::find( faces, one ); it != faces.end() && picked.size() == 1 )
			{
				faces.erase( it );
			}
			else if ( it == faces.end() )
			{
				faces.push_back( one );
			}
		}
		SetSelectedFaces( std::move( faces ), modifiers.testFlag( Qt::ShiftModifier ) );
		return;
	}
	SetSelectedFaces( std::move( picked ), modifiers.testFlag( Qt::ShiftModifier ) );
}

//-----------------------------------------------------------------------------
// Purpose: The right button's apply: the current texture onto the face under it.
//-----------------------------------------------------------------------------
void CMapEditor::ApplyToFace( const vt::map::FaceRef_t &face, bool bValues, bool bScale )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::string szMaterial = GetCurrentMaterial().trimmed().toUpper().toStdString();
	if ( !pScene || szMaterial.empty() )
	{
		return;
	}
	vt::map::MapEdit_t edit = vt::map::EditFaces( *pScene, { face }, [ & ]( vt::map::Side_t &side, const std::vector<vt::map::Point_t> & ) {
		vt::map::SetMaterial( pScene->m_Map, side, szMaterial );
		if ( bValues )
		{
			m_pFaceEdit->ApplyValuesTo( side );
		}
		else if ( bScale )
		{
			m_pFaceEdit->ApplyScaleTo( side );
		}
	} );
	if ( !edit.IsEmpty() )
	{
		m_pDocument->Edit( std::move( edit ), tr( "Apply Texture" ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::array<int, 2> CMapEditor::GetMaterialSize( std::uint32_t nMaterial ) const
{
	const MapFrame_t frame = m_pRenderData->GetShared();
	if ( frame.m_pMaterials && nMaterial < frame.m_pMaterials->size() )
	{
		const vt::map::ShadeMaterial_t &shade = ( *frame.m_pMaterials )[ nMaterial ].m_Shade;
		const int nWidth = shade.m_pBase ? shade.m_pBase->m_nWidth : shade.m_nWidth;
		const int nHeight = shade.m_pBase ? shade.m_pBase->m_nHeight : shade.m_nHeight;
		if ( nWidth > 0 && nHeight > 0 )
		{
			return { nWidth, nHeight };
		}
	}
	return { 128, 128 };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapEditor::GetEntityClass() const
{
	return m_pEntityClass->currentText();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ShowTransformDialog()
{
	if ( m_pDocument->GetSelection().empty() )
	{
		emit StatusMessage( tr( "Select something to transform first" ) );
		return;
	}
	CMapTransformDialog dialog( this );
	dialog.SetPivotAvailable( GetPivot().has_value() );
	if ( dialog.exec() == QDialog::Accepted )
	{
		ApplyTransformValues( dialog.GetValues() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Turns go x, then y, then z, as Paste Special's do.
//-----------------------------------------------------------------------------
void CMapEditor::ApplyTransformValues( const TransformValues_t &values )
{
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	if ( bounds.IsEmpty() )
	{
		return;
	}
	// Hammer++'s "Use pivot": turns and scales about the pivot rather than the centre.
	const std::optional<vt::map::Point_t> pivot = values.m_bUsePivot ? GetPivot() : std::nullopt;
	const vt::map::Point_t centre = pivot.value_or( bounds.GetCenter() );
	const std::array<double, 3> &v = values.m_Values;
	switch ( values.m_nMode )
	{
		case TransformMode_t::TRANSFORM_MODE_ROTATE:
		{
			vt::map::Transform_t turn = vt::map::Transform_t::Rotation( centre, 2, v[ 2 ] ) * vt::map::Transform_t::Rotation( centre, 1, v[ 1 ] ) * vt::map::Transform_t::Rotation( centre, 0, v[ 0 ] );
			turn.m_Pivot = centre;
			TransformSelection( turn, tr( "Rotate" ) );
			break;
		}
		case TransformMode_t::TRANSFORM_MODE_SCALE:
			if ( v[ 0 ] != 0.0 && v[ 1 ] != 0.0 && v[ 2 ] != 0.0 )
			{
				TransformSelection( vt::map::Transform_t::Scaling( centre, { v[ 0 ], v[ 1 ], v[ 2 ] } ), tr( "Scale" ) );
			}
			else
			{
				emit StatusMessage( tr( "A scale of 0 would flatten the selection" ) );
			}
			break;
		case TransformMode_t::TRANSFORM_MODE_MOVE:
			TransformSelection( vt::map::Transform_t::Translation( { v[ 0 ], v[ 1 ], v[ 2 ] } ), tr( "Move" ) );
			break;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::FlipSelection( std::size_t nAxis )
{
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	if ( bounds.IsEmpty() || nAxis > 2 )
	{
		return;
	}
	vt::map::Point_t factors{ 1, 1, 1 };
	factors[ nAxis ] = -1;
	TransformSelection( vt::map::Transform_t::Scaling( bounds.GetCenter(), factors ), nAxis == 2 ? tr( "Flip Vertical" ) : tr( "Flip Horizontal" ) );
}

//-----------------------------------------------------------------------------
// Purpose: The dialog remembers its last answers for the session.
//-----------------------------------------------------------------------------
void CMapEditor::ShowPasteSpecialDialog()
{
	if ( QGuiApplication::clipboard()->text().isEmpty() )
	{
		emit StatusMessage( tr( "Nothing on the clipboard to paste into a map" ) );
		return;
	}
	static vt::map::PasteSpecial_t s_Last;
	static bool s_bLastAtView = false;
	CMapPasteSpecialDialog dialog( this );
	dialog.SetValues( s_Last, s_bLastAtView );
	// Only a pivot dragged somewhere: one at the selection's centre isn't the pasted copies'.
	const std::optional<vt::map::Point_t> pivot = m_Settings.m_bPivot && m_Pivot && m_PivotSelection == m_pDocument->GetSelection() ? m_Pivot : std::nullopt;
	dialog.SetPivotAvailable( pivot.has_value() );
	if ( dialog.exec() == QDialog::Accepted )
	{
		s_Last = dialog.GetValues();
		s_bLastAtView = dialog.IsStartAtView();
		// The pivot is where it is now, so it isn't kept with the other answers.
		vt::map::PasteSpecial_t how = s_Last;
		how.m_Pivot = dialog.IsUsingPivot() ? pivot : std::nullopt;
		PasteSpecial( how, s_bLastAtView );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Starting at the view's centre keeps the objects' own place along the view's depth axis.
//-----------------------------------------------------------------------------
void CMapEditor::PasteSpecial( vt::map::PasteSpecial_t how, bool bStartAtView )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::string szText = QGuiApplication::clipboard()->text().toStdString();
	if ( !pScene || szText.empty() )
	{
		return;
	}
	if ( bStartAtView )
	{
		const vt::map::Box_t bounds = vt::map::BoundsOfText( szText );
		vt::map::Point_t start = bounds.IsEmpty() ? vt::map::Point_t{} : bounds.GetCenter();
		if ( const auto *p2D = qobject_cast<CMapView2D *>( m_pActiveView ) )
		{
			start[ static_cast<std::size_t>( p2D->GetAxisIndex( 0 ) ) ] = p2D->GetCenter().x();
			start[ static_cast<std::size_t>( p2D->GetAxisIndex( 1 ) ) ] = p2D->GetCenter().y();
		}
		how.m_Start = start;
	}
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::PasteSpecial( *pScene, szText, how, &added );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( tr( "Nothing on the clipboard to paste into a map" ) );
		return;
	}
	m_pDocument->Edit( std::move( edit ), tr( "Paste Special" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose: The dialog remembers its last answers for the session.
//-----------------------------------------------------------------------------
void CMapEditor::ShowReplaceTextures( bool bCurrentAsNew )
{
	static vt::map::ReplaceTextures_t s_Last;
	static bool s_bMarkOnly = false, s_bSelectedOnly = false, s_bHiddenToo = false;
	CMapReplaceTexturesDialog dialog( *this );
	if ( s_Last.m_szFind.empty() && !m_SelectedFaces.empty() && m_pDocument->GetScene() )
	{
		// Starts from the face under the texture tool, as Hammer's does from the current texture.
		const vt::map::CScene &scene = *m_pDocument->GetScene();
		const vt::map::FaceRef_t &face = m_SelectedFaces.front();
		if ( face.m_nSolid < scene.m_Map.m_Solids.size() && face.m_nSide < scene.m_Map.m_Solids[ face.m_nSolid ].m_Sides.size() )
		{
			s_Last.m_szFind = std::string{ scene.m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ].m_szMaterial };
		}
	}
	if ( bCurrentAsNew )
		s_Last.m_szReplace = GetCurrentMaterial().toStdString();
	dialog.SetValues( s_Last, s_bMarkOnly, s_bSelectedOnly, s_bHiddenToo );
	if ( dialog.exec() != QDialog::Accepted )
	{
		return;
	}
	s_Last = dialog.GetValues();
	s_bMarkOnly = dialog.IsMarkOnly();
	s_bSelectedOnly = dialog.IsSelectedOnly();
	s_bHiddenToo = dialog.IsHiddenToo();
	const std::size_t nFaces = ReplaceTextures( s_Last, s_bMarkOnly, s_bSelectedOnly, s_bHiddenToo );
	emit StatusMessage( s_bMarkOnly ? tr( "%n face(s) marked", nullptr, static_cast<int>( nFaces ) ) : tr( "%n face(s) replaced", nullptr, static_cast<int>( nFaces ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: Sizes for rescaling come from the materials the map has loaded, else from the game's
//          files (the VMT's base texture's VTF header).
//-----------------------------------------------------------------------------
std::size_t CMapEditor::ReplaceTextures( const vt::map::ReplaceTextures_t &how, bool bMarkOnly, bool bSelectedOnly, bool bHiddenToo )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene || how.m_szFind.empty() )
	{
		return 0;
	}
	std::vector<std::uint32_t> objects;
	if ( bSelectedOnly )
	{
		objects = m_pDocument->GetSelection();
		if ( objects.empty() )
		{
			return 0;
		}
	}
	else
	{
		for ( std::uint32_t n = 0; n < pScene->GetObjectCount(); n++ )
		{
			if ( !pScene->IsDeleted( n ) && ( bHiddenToo || m_pDocument->IsShown( n ) ) )
			{
				objects.push_back( n );
			}
		}
	}
	const bool bPartial = how.m_nHow != vt::map::ReplaceHow_t::REPLACE_EXACT;
	std::vector<vt::map::FaceRef_t> faces = vt::map::FindFaces( *pScene, objects, how.m_szFind, bPartial );
	if ( bMarkOnly )
	{
		SetSelectedFaces( faces );
		if ( !faces.empty() )
		{
			SetTool( MapTool_t::MAP_TOOL_TEXTURE );
		}
		return faces.size();
	}
	std::optional<vt::vfs::CFileSystem> files;
	if ( how.m_bRescale && m_pDocument->GetGame() )
	{
		files.emplace();
		files->Mount( *m_pDocument->GetGame() );
	}
	auto size = [ & ]( std::string_view szName ) -> std::array<int, 2> {
		for ( std::size_t i = 0; i < pScene->m_Materials.size(); i++ )
		{
			if ( vt::kv1::EqualsIgnoreCase( pScene->m_Materials[ i ], szName ) )
			{
				return GetMaterialSize( static_cast<std::uint32_t>( i ) );
			}
		}
		if ( files )
		{
			const vt::material::Reader_t read = [ & ]( std::string_view szPath ) { return files->Read( szPath ); };
			const vt::map::MaterialInfo_t info = vt::map::ReadMaterialInfo( szName, read );
			if ( info.m_bFound && !info.m_szTexture.empty() )
			{
				if ( const auto data = files->Read( "materials/" + info.m_szTexture + ".vtf" ) )
				{
					if ( const std::optional<vt::texture::CVtf> vtf = vt::texture::ReadVtf( *data ) )
					{
						return { vtf->m_Info.m_nWidth, vtf->m_Info.m_nHeight };
					}
				}
			}
		}
		return { 0, 0 };
	};
	std::size_t nChanged = 0;
	vt::map::MapEdit_t edit = vt::map::ReplaceTextures( *pScene, faces, how, how.m_bRescale ? size : std::function<std::array<int, 2>( std::string_view )>{}, &nChanged );
	if ( !edit.IsEmpty() )
	{
		m_pDocument->Edit( std::move( edit ), tr( "Replace Textures" ) );
	}
	return nChanged;
}

//-----------------------------------------------------------------------------
// Purpose: The faces found from the map as it is now; a leak is said (and the view sent to the
//          entity the outside reaches) instead, as nothing could be told apart from the void.
//-----------------------------------------------------------------------------
int CMapEditor::NodrawVoidFaces( QString *pszLeak )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return 0;
	vt::map::VoidFaces_t found;
	{
		QApplication::setOverrideCursor( Qt::WaitCursor );
		found = vt::map::FindVoidFaces( *pScene );
		QApplication::restoreOverrideCursor();
	}
	if ( found.m_bLeaks )
	{
		const auto &at = found.m_LeakAt;
		const QString szWhere = QStringLiteral( "%1 %2 %3" ).arg( std::lround( at[ 0 ] ) ).arg( std::lround( at[ 1 ] ) ).arg( std::lround( at[ 2 ] ) );
		emit StatusMessage( tr( "The map leaks: nothing given nodraw" ) );
		if ( pszLeak )
			*pszLeak = tr( "The map leaks: the outside reaches %1 at %2, so its inside can't be told from the void. Seal it first (a compile's pointfile shows where)." ).arg( QString::fromStdString( found.m_szLeakEntity ), szWhere );
		return -1;
	}
	if ( found.m_bNothingInside )
	{
		emit StatusMessage( tr( "No entity inside the map: nothing given nodraw" ) );
		if ( pszLeak )
			*pszLeak = tr( "No entity is inside the map, so its inside can't be told from the void. Place one (a player start) inside first." );
		return -1;
	}
	if ( found.m_Faces.empty() )
	{
		emit StatusMessage( tr( "No faces face the void" ) );
		return 0;
	}
	m_pDocument->Edit( vt::map::NodrawFaces( *pScene, found.m_Faces ), tr( "Nodraw Faces Facing the Void" ) );
	const int nFaces = static_cast<int>( found.m_Faces.size() );
	emit StatusMessage( tr( "%n face(s) facing the void given nodraw", nullptr, nFaces ) );
	return nFaces;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapEntityReport *CMapEditor::ShowEntityReport()
{
	if ( !m_pEntityReport )
	{
		m_pEntityReport = new CMapEntityReport( *this );
	}
	m_pEntityReport->show();
	m_pEntityReport->raise();
	m_pEntityReport->activateWindow();
	return m_pEntityReport;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapRadarDialog *CMapEditor::ShowRadarGenerator()
{
	if ( !m_pRadar )
		m_pRadar = new CMapRadarDialog( *this, this );
	m_pRadar->setWindowFlag( Qt::Window );
	m_pRadar->show();
	m_pRadar->raise();
	m_pRadar->activateWindow();
	return m_pRadar;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapCheckPanel *CMapEditor::ShowCheckForProblems()
{
	OpenSide();
	m_pPanels->Reveal( QStringLiteral( "problems" ) );
	m_pCheck->Run();
	return m_pCheck;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ShowFindEntities()
{
	bool bOk = false;
	const QString szName = QInputDialog::getText( this, tr( "Find Entities" ), tr( "Entity name (targetname):" ), QLineEdit::Normal, QString(), &bOk ).trimmed();
	if ( bOk && !szName.isEmpty() && !FindEntitiesByName( szName ) )
	{
		emit StatusMessage( tr( "No entity is named %1" ).arg( szName ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::FindEntitiesByName( const QString &szName )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	if ( !pScene )
	{
		return false;
	}
	std::vector<std::uint32_t> found = vt::map::FindEntities( *pScene, szName.toStdString() );
	if ( found.empty() )
	{
		return false;
	}
	m_pDocument->SetSelection( std::move( found ) );
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	if ( !bounds.IsEmpty() )
	{
		CenterViewsOn( bounds.GetCenter() );
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: What Edit > Copy put on the clipboard (or VMF text from anywhere, Hammer's too), a grid
//          step along the view's axes from where it was, selected.
//-----------------------------------------------------------------------------
void CMapEditor::Paste( CMapView *pFrom )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	const std::string szText = QGuiApplication::clipboard()->text().toStdString();
	if ( !pScene || szText.empty() )
	{
		return;
	}
	vt::map::Transform_t move;
	const auto nGrid = static_cast<double>( m_Settings.m_nGridSize );
	const auto *p2D = qobject_cast<CMapView2D *>( pFrom );
	move.m_Offset[ p2D ? static_cast<std::size_t>( p2D->GetAxisIndex( 0 ) ) : 0 ] = nGrid;
	move.m_Offset[ p2D ? static_cast<std::size_t>( p2D->GetAxisIndex( 1 ) ) : 1 ] = nGrid;
	std::vector<std::uint32_t> added;
	vt::map::MapEdit_t edit = vt::map::ObjectsFromText( *pScene, szText, move, &added );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( tr( "Nothing on the clipboard to paste into a map" ) );
		return;
	}
	m_pDocument->Edit( std::move( edit ), tr( "Paste" ), std::move( added ) );
}

//-----------------------------------------------------------------------------
// Purpose: Ctrl+B: the selection moved so its box's lowest corner is on the grid.
//-----------------------------------------------------------------------------
void CMapEditor::SnapSelection()
{
	const vt::map::Box_t bounds = m_pDocument->GetSelectionBounds();
	if ( bounds.IsEmpty() )
	{
		return;
	}
	const auto nGrid = static_cast<double>( m_Settings.m_nGridSize );
	vt::map::Point_t offset{};
	for ( std::size_t a = 0; a < 3; a++ )
	{
		offset[ a ] = std::round( bounds.m_Mins[ a ] / nGrid ) * nGrid - bounds.m_Mins[ a ];
	}
	if ( offset != vt::map::Point_t{} )
	{
		MoveSelection( offset, false );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapEditor::GetTabTitle() const
{
	// A compiled map opened without recovery (CMainWindow::OpenMapFile) can sit beside the
	// recovered one.
	const QString szAsStored = property( "vtAsStored" ).toBool() ? tr( " (as stored)" ) : QString{};
	return ( m_pDocument->IsModified() ? QStringLiteral( "*" ) : QString{} ) + GetFileName() + szAsStored;
}

//-----------------------------------------------------------------------------
// Purpose: A new map is "Untitled" until it is saved.
//-----------------------------------------------------------------------------
QString CMapEditor::GetFileName() const
{
	if ( !m_szPath.isEmpty() )
		return QFileInfo{ m_szPath }.fileName();
	return m_szUnsavedName.isEmpty() ? tr( "Untitled" ) : m_szUnsavedName;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QUndoStack *CMapEditor::GetUndoStack() const
{
	return m_pDocument->GetUndoStack();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::ConfirmClose()
{
	if ( !m_pDocument->IsModified() )
	{
		return true;
	}
	const auto nAnswer = QMessageBox::question( this, tr( "Save Changes" ), tr( "%1 has changes that aren't saved. Save them?" ).arg( GetFileName() ), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	return nAnswer == QMessageBox::Discard || ( nAnswer == QMessageBox::Save && Save() );
}

//-----------------------------------------------------------------------------
// Purpose: The first 3D view's camera as the map's cameras hold one: where it stands and a point
//          ahead of it. The saved one stays as it is when the view hasn't moved off it.
//-----------------------------------------------------------------------------
std::optional<vt::map::Camera_t> CMapEditor::ViewCameraToSave() const
{
	// How far ahead the look point is put; Hammer's camera tool draws the line to it.
	constexpr double LOOK_DISTANCE = 64.0;

	const CMapView3D *p3D = nullptr;
	for ( auto *pView : GetViews() )
		if ( ( p3D = qobject_cast<CMapView3D *>( pView ) ) )
			break;
	if ( !p3D )
		return std::nullopt;
	const auto &camera = p3D->GetCamera();
	const vt::map::Point_t forward = camera.GetForward();

	// A view still where the saved camera put it leaves that camera as it was written.
	const auto *pScene = m_pDocument->GetScene();
	if ( pScene )
	{
		const int nActive = pScene->m_Map.m_nActiveCamera;
		if ( nActive >= 0 && static_cast<std::size_t>( nActive ) < pScene->m_Map.m_Cameras.size() )
		{
			const auto &saved = pScene->m_Map.m_Cameras[ nActive ];
			vt::map::CViewCamera there = camera;
			there.LookAt( saved.m_Position, saved.m_Look );
			const vt::map::Point_t savedForward = there.GetForward();
			double flDot = 0.0, flMove = 0.0;
			for ( int i = 0; i < 3; ++i )
			{
				flDot += savedForward[ i ] * forward[ i ];
				flMove = std::max( flMove, std::abs( saved.m_Position[ i ] - camera.m_Eye[ i ] ) );
			}
			if ( flMove < 0.01 && flDot > 0.99999 )
				return std::nullopt;
		}
		// Hammer's start without one (the origin, facing east) isn't worth a camera of its own:
		// the map would gain a block nobody chose.
		else if ( camera.m_Eye == vt::map::Point_t{} && camera.m_flYaw == 0.0 && camera.m_flPitch == 0.0 )
			return std::nullopt;
	}

	vt::map::Camera_t view{ camera.m_Eye, camera.m_Eye };
	for ( int i = 0; i < 3; ++i )
		view.m_Look[ i ] += forward[ i ] * LOOK_DISTANCE;
	return view;
}

//-----------------------------------------------------------------------------
// Purpose: After a save that wrote the 3D view's camera, the map's cameras are taken as already
//          shown, so the view isn't moved to where it already is.
//-----------------------------------------------------------------------------
void CMapEditor::NoteSavedCameras()
{
	if ( const auto *pScene = m_pDocument->GetScene() )
	{
		m_LastCameras = pScene->m_Map.m_Cameras;
		m_nLastActiveCamera = pScene->m_Map.m_nActiveCamera;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Over the file it was read from; a map from the game's files, or a new one, is saved
//          as a file of its own (Save As).
//-----------------------------------------------------------------------------
bool CMapEditor::Save()
{
	// A manifest is shown as one map, and a compiled map read back is one: each is saved as a
	// VMF, never over the file it was read from.
	if ( m_bFromGame || m_szPath.isEmpty() || !m_pDocument->IsLoaded() || IsManifest() || IsCompiled() )
	{
		return m_pDocument->IsLoaded() && SaveAs();
	}
	if ( !m_pBrushEdit->CommitPendingOperation() )
		return false;
	QString szError;
	if ( !m_pDocument->Save( std::filesystem::path{ m_szPath.toStdString() }, &szError, ViewCameraToSave() ) )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( QDir::fromNativeSeparators( m_szPath ), szError ) );
		return false;
	}
	NoteSavedCameras();
	RemoveAutosave();
	emit StatusMessage( tr( "Saved %1" ).arg( QDir::fromNativeSeparators( m_szPath ) ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapEditor::SaveAs()
{
	if ( !m_pDocument->IsLoaded() )
	{
		return false;
	}
	// A bare name starts in the folder the last file window finished in.
	QString szStart = m_szPath.isEmpty() ? ( m_szUnsavedName.isEmpty() ? QStringLiteral( "untitled.vmf" ) : m_szUnsavedName ) : m_bFromGame ? QFileInfo{ m_szPath }.fileName()
																																			: m_szPath;
	if ( IsManifest() || IsCompiled() )
		szStart = szStart.chopped( 4 ) + QStringLiteral( ".vmf" );
	const QString szFile = AskSaveFile( this, tr( "Save Map As" ), szStart, tr( "Hammer maps (*.vmf)" ) );
	if ( szFile.isEmpty() )
	{
		return false;
	}
	if ( szFile.endsWith( u".bsp", Qt::CaseInsensitive ) )
	{
		QMessageBox::warning( this, tr( "Save failed" ), tr( "A map is saved as a Hammer map: choose a .vmf name." ) );
		return false;
	}
	if ( IsManifest() && szFile.endsWith( u".vmm", Qt::CaseInsensitive ) )
	{
		QMessageBox::warning( this, tr( "Save failed" ), tr( "A manifest is saved as one map: choose a .vmf name." ) );
		return false;
	}
	if ( !m_pBrushEdit->CommitPendingOperation() )
		return false;
	QString szError;
	if ( !m_pDocument->Save( std::filesystem::path{ szFile.toStdString() }, &szError, ViewCameraToSave() ) )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( QDir::fromNativeSeparators( szFile ), szError ) );
		return false;
	}
	NoteSavedCameras();
	RemoveAutosave();
	m_szPath = QFileInfo{ szFile }.absoluteFilePath();
	m_bFromGame = false;
	QStringList recent;
	for ( int i = 0; m_pRecentMaterials && i < m_pRecentMaterials->count(); ++i )
		recent << m_pRecentMaterials->itemText( i );
	QSettings{}.setValue( QStringLiteral( "mapTextures/" ) + GetCameraKey(), recent );
	emit TitleChanged();
	emit StatusMessage( tr( "Saved %1" ).arg( QDir::fromNativeSeparators( m_szPath ) ) );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::SceneEdited( const std::vector<std::uint32_t> &changed )
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	m_pParticles->SetScene( m_pDocument->GetSharedScene() );
	if ( m_pParticles->IsPlaying() && !m_pAnimationTimer->isActive() )
		m_pAnimationTimer->start();
	// Materials the edit brought in: read into the places kept for them, or everything again
	// when those are used up.
	std::vector<std::uint32_t> added;
	for ( std::uint32_t n = m_nMaterialsRead; pScene && n < pScene->m_Materials.size(); n++ )
	{
		added.push_back( n );
	}
	if ( pScene )
	{
		m_nMaterialsRead = static_cast<std::uint32_t>( pScene->m_Materials.size() );
	}
	// Another sky (Map Properties): everything is read again, the sky with it.
	const bool bSkyChanged = pScene && std::string_view{ m_szSkyRead } != pScene->m_Map.m_World.GetValue( "skyname" );
	if ( bSkyChanged || ( !added.empty() && !m_pResources->LoadMaterials( m_pDocument->GetSharedScene(), added ) ) )
	{
		StartResources();
	}
	// Projected textures also depend on the receiving solids, including decals not selected.
	// A preview's steps leave them as they were (as a move's own preview does); its end says
	// the scene was edited, with everything it changed.
	else if ( pScene && !changed.empty() && !m_pDocument->IsPreviewing() )
	{
		m_pResources->Refresh( m_pDocument->GetSharedScene(), changed );
	}
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p2D = qobject_cast<CMapView2D *>( pView ) )
		{
			p2D->ObjectsChanged( changed );
		}
		else if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->Redraw();
		}
		pView->update();
	}
	// The sheets catch up when a preview ends: its end says the scene was edited too.
	if ( !m_pDocument->IsPreviewing() )
	{
		m_pDocument->MeasureEditListener( tr( "Object Properties" ), [ this ] { m_pProperties->Refresh(); } );
		m_pDocument->MeasureEditListener( tr( "Face Edit" ), [ this ] { m_pFaceEdit->Refresh(); } );
	}
	UpdateStatus();
}

//-----------------------------------------------------------------------------
// Purpose: Hammer opens the world's properties as a window; so does this.
//-----------------------------------------------------------------------------
void CMapEditor::ShowMapProperties()
{
	if ( !m_pDocument->IsLoaded() )
	{
		return;
	}
	m_pWorldProperties->Refresh();
	m_pPanels->Reveal( QStringLiteral( "mapProperties" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapEditor::GetSessionEntry() const
{
	if ( m_szPath.isEmpty() )
	{
		return {}; // a new map has nothing to open again
	}
	return QStringLiteral( "map\t%1\t%2" ).arg( m_bFromGame ? QStringLiteral( "game" ) : QStringLiteral( "disk" ), m_szPath );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::StopWork()
{
	m_pLoading->End();
	unsetCursor();
	StopPropertySound();
	RememberCamera();
	m_pDocument->Stop();
	m_pResources->Stop();
	m_pParticles->Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::GameChanged( const vt::vfs::CGameInfo *pGame )
{
	LoadPropertySounds( {} );
	m_pProperties->GetModelProperties().SetFiles( {} );
	m_pAnimations->SetFiles( {} );
	m_KeyNames.clear();
	m_pDocument->SetGame( pGame ? std::optional<vt::vfs::CGameInfo>{ *pGame } : std::nullopt );
	m_pLighting->SetRadSources( m_pDocument->GetGame(), m_szPath.toStdString() );
	if ( m_pDocument->IsLoaded() )
	{
		StartResources();
		m_pParticles->Start( m_pDocument->GetGame(), QFileInfo( m_szPath ).completeBaseName().toStdString() );
		m_pParticles->SetScene( m_pDocument->GetSharedScene() );
		m_pFaceEdit->Refresh();
	}
	LoadSprinkleTypes();
	emit TextureGameChanged();
}

//-----------------------------------------------------------------------------
// Purpose: The models that play, posed at the time, then the Model tab's pose (over them, for
//          what it previews), in this 3D frame only.
//-----------------------------------------------------------------------------
void CMapEditor::ApplyModelPreview( MapFrame_t &frame )
{
	if ( CPreferences::Instance().GetMapPreferences().m_bAnimateModels )
		m_pAnimations->Apply( frame, *m_pResources, static_cast<double>( m_AnimationClock.elapsed() ) / 1000.0 );
	if ( m_pProperties )
		m_pProperties->GetModelProperties().ApplyPreview( frame, *m_pResources );
}

//-----------------------------------------------------------------------------
// Purpose: Whether the preference has models play and the map has any that do.
//-----------------------------------------------------------------------------
bool CMapEditor::IsAnimatingModels()
{
	return CPreferences::Instance().GetMapPreferences().m_bAnimateModels && m_pAnimations->HasAnimated( m_pDocument->GetSharedScene(), *m_pResources );
}

//-----------------------------------------------------------------------------
// Purpose: More textures: the 3D views draw with them.
//-----------------------------------------------------------------------------
void CMapEditor::ResourcesArrived()
{
	if ( m_pResources->HasAnimated() )
	{
		// Arriving materials start as they are now, not as read.
		m_pResources->Animate( static_cast<float>( m_AnimationClock.elapsed() ) / 1000.0f );
		if ( !m_pAnimationTimer->isActive() )
			m_pAnimationTimer->start();
	}
	m_pRenderData->SetMaterials( m_pResources->GetMaterials(), m_pResources->GetTextures(), m_pResources->GetEntityMaterial() );
	m_pRenderData->SetSky( m_pResources->GetSky(), m_pResources->GetSkyTransforms() );
	m_pRenderData->SetEnvMap( m_pResources->GetEnvMap() );
	m_pParticles->SetDetailTypes( m_pResources->GetDetailTypes() );
	m_pRenderData->SetProps( m_pResources->GetProps(), m_pResources->GetPropObjects(), m_pResources->GetPropParts() );
	m_pRenderData->SetSprites( m_pResources->GetSprites() );
	m_pRenderData->SetOverlays( m_pResources->GetOverlays(), m_pResources->GetOverlayParts() );
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->Redraw();
		}
		else
		{
			// The props' models, once they come.
			pView->update();
		}
	}
	UpdateGameStatus();
}

//-----------------------------------------------------------------------------
// Purpose: Animate visible textured 3D views and the selected sprites pictured in 2D.
//-----------------------------------------------------------------------------
void CMapEditor::AnimateMaterials()
{
	const bool bParticles = m_Settings.m_bParticles && m_pParticles->IsPlaying();
	// Particles move every frame in the game: stepped twenty times a second they jerk, so
	// while any play the views are drawn about sixty times a second (materials and effects go
	// by the clock, so they don't mind).
	// Models playing their sequences: about thirty frames a second, as smooth as they need.
	const bool bModels = IsAnimatingModels();
	const int nInterval = bParticles ? PARTICLE_FRAME_MS : bModels ? MODEL_FRAME_MS
																   : MATERIAL_FRAME_MS;
	if ( m_pAnimationTimer->interval() != nInterval )
		m_pAnimationTimer->setInterval( nInterval );
	// A screen effect its proxies move needs drawing again as time passes.
	const bool bEffect = GetShownScreenEffect() && GetShownScreenEffect()->IsAnimated();
	// Entities whose renderfx pulses, strobes or fades (map/RenderFx.h), or world texts in a
	// rainbow.
	const bool bFx = m_pRenderData->HasRenderFx();
	const bool bRainbow = bFx && m_pRenderData->HasRainbowText();
	if ( !m_pResources->HasAnimated() && !m_pParticles->IsPlaying() && !bEffect && !bFx && !bModels )
	{
		m_pAnimationTimer->stop();
		return;
	}
	const float flNow = static_cast<float>( m_AnimationClock.elapsed() ) / 1000.0f;
	if ( bFx )
		m_pRenderData->SetFxTime( flNow );
	const float flStep = std::clamp( flNow - m_flAnimatedAt, 0.0f, 0.25f );
	m_flAnimatedAt = flNow;
	std::vector<CMapView3D *> shown;
	for ( CMapView *pView : GetViews() )
	{
		auto *p3D = qobject_cast<CMapView3D *>( pView );
		if ( p3D && p3D->isVisible() && ( bEffect || bRainbow || ( p3D->GetType() != MapViewType_t::MAP_VIEW_TYPE_3D_WIREFRAME && p3D->GetType() != MapViewType_t::MAP_VIEW_TYPE_3D_FLAT ) ) )
			shown.push_back( p3D );
	}
	const auto &pSprites = m_pRenderData->GetSprites();
	const auto pMaterials = m_pResources->GetMaterials();
	const bool bSelectedSprites = pMaterials && pSprites && !m_pDocument->GetSelection().empty() &&
		std::ranges::any_of( *pSprites, [ & ]( const auto &sprite ) {
			return sprite.m_nMaterial < pMaterials->size() && ( *pMaterials )[ sprite.m_nMaterial ].m_bAnimated &&
				m_pDocument->IsSelected( sprite.m_nObject ) && m_pDocument->IsShown( sprite.m_nObject );
		} );
	std::vector<CMapView *> shown2D;
	if ( bSelectedSprites )
		for ( CMapView *pView : GetViews() )
			if ( qobject_cast<CMapView2D *>( pView ) && pView->isVisible() )
				shown2D.push_back( pView );
	if ( shown.empty() && shown2D.empty() )
		return;
	if ( bParticles && !shown.empty() )
	{
		// Only what a shown 3D view can see is simulated: in front of its camera, within its
		// field of view (and a margin for a particle system's size), or near it.
		struct Looking_t
		{
			vt::map::CViewCamera m_Camera;
			double m_flCos = -1.0; // the cone's half angle, as a cosine; -1: everything
		};
		std::vector<Looking_t> looking;
		for ( CMapView3D *p3D : shown )
		{
			const vt::map::CViewCamera camera = p3D->GetCamera();
			double flCos = -1.0;
			if ( camera.m_flOrthoScale <= 0.0 && p3D->width() > 0 )
			{
				const double flAspect = static_cast<double>( p3D->height() ) / p3D->width();
				const double flHalf = std::atan( std::tan( camera.GetHorizontalFov() * std::numbers::pi / 360.0 ) * std::sqrt( 1.0 + flAspect * flAspect ) );
				flCos = std::cos( std::min( flHalf + mapstyle::PARTICLE_SIGHT_MARGIN * std::numbers::pi / 180.0, std::numbers::pi / 2 ) );
			}
			looking.push_back( { camera, flCos } );
		}
		const bool bSelectedOnly = m_Settings.m_bParticlesSelected;
		m_pParticles->Advance( flStep, [ & ]( std::uint32_t nObject, const vt::CVec3 &vecAt, float flReach ) {
			if ( bSelectedOnly && !m_pDocument->IsSelected( nObject ) )
				return false;
			const vt::map::Point_t at{ vecAt.m_flX, vecAt.m_flY, vecAt.m_flZ };
			return std::ranges::any_of( looking, [ & ]( const Looking_t &view ) {
				const vt::map::Point_t to = vt::map::Subtract( at, view.m_Camera.m_Eye );
				const double flDistance = vt::map::Length( to );
				if ( flDistance < mapstyle::PARTICLE_SIGHT_NEAR + flReach || view.m_flCos <= -1.0 )
					return true;
				// Widened by the angle its particles' reach makes at that distance.
				const double flCone = std::acos( view.m_flCos ) + std::asin( std::min( 1.0, flReach / flDistance ) );
				return flDistance - flReach < view.m_Camera.m_flFar && ( flCone >= std::numbers::pi || vt::map::Dot( to, view.m_Camera.GetForward() ) / flDistance > std::cos( flCone ) );
			} );
		} );
	}
	const bool bMaterials = m_pResources->HasAnimated() && m_pResources->Animate( flNow );
	// Systems all out of sight wait (above) and need no frames: a map full of them would
	// otherwise be drawn sixty times a second looking at none.
	const bool bParticlesShown = bParticles && !shown.empty() && m_pParticles->HasSeenChanges();
	if ( !bMaterials && !bParticlesShown && !bEffect && !bFx && !bModels )
	{
		return;
	}
	if ( bMaterials )
	{
		m_pRenderData->SetMaterials( m_pResources->GetMaterials(), m_pResources->GetTextures(), m_pResources->GetEntityMaterial() );
		m_pRenderData->SetSky( m_pResources->GetSky(), m_pResources->GetSkyTransforms() );
		for ( CMapView *pView : shown2D )
			pView->update();
	}
	for ( CMapView3D *p3D : shown )
	{
		p3D->Redraw();
	}
}

//-----------------------------------------------------------------------------
// Purpose: The material read with its pixel shader through the game's files (mounted for it).
//-----------------------------------------------------------------------------
void CMapEditor::SetScreenEffect( const QString &szMaterial )
{
	QString szProblem;
	std::shared_ptr<const CMapScreenEffect> pEffect;
	if ( !szMaterial.trimmed().isEmpty() )
	{
		if ( const auto &game = m_pDocument->GetGame() )
		{
			QApplication::setOverrideCursor( Qt::WaitCursor );
			auto pFiles = std::make_shared<vt::vfs::CFileSystem>();
			pFiles->Mount( *game );
			const vt::material::Reader_t read = [ pFiles ]( std::string_view szPath ) { return pFiles->Read( szPath ); };
			pEffect = CMapScreenEffect::Load( szMaterial, read, &szProblem );
			QApplication::restoreOverrideCursor();
		}
		else
		{
			szProblem = tr( "No game is set up, so the material can't be read." );
		}
	}
	UseScreenEffect( std::move( pEffect ), szProblem );
}

//-----------------------------------------------------------------------------
// Purpose: Shown at once when it can be drawn.
//-----------------------------------------------------------------------------
void CMapEditor::UseScreenEffect( std::shared_ptr<const CMapScreenEffect> pEffect, const QString &szProblem )
{
	m_pScreenEffect = std::move( pEffect );
	m_szScreenEffectProblem = szProblem;
	m_bScreenEffectShown = m_pScreenEffect && m_pScreenEffect->CanRun();
	if ( m_pScreenEffect && m_pScreenEffect->IsAnimated() && !m_pAnimationTimer->isActive() )
		m_pAnimationTimer->start();
	for ( CMapView *pView : GetViews() )
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
			p3D->Redraw();
	emit ScreenEffectChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::ShowScreenEffect( bool bShown )
{
	bShown = bShown && m_pScreenEffect;
	if ( bShown == m_bScreenEffectShown )
		return;
	m_bScreenEffectShown = bShown;
	if ( bShown && m_pScreenEffect->IsAnimated() && !m_pAnimationTimer->isActive() )
		m_pAnimationTimer->start();
	for ( CMapView *pView : GetViews() )
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
			p3D->Redraw();
	emit ScreenEffectChanged();
}

//-----------------------------------------------------------------------------
// Purpose: A copy with the constants held (the views' frames keep the one they were made with).
//-----------------------------------------------------------------------------
void CMapEditor::SetScreenEffectOverrides( std::array<std::optional<std::array<float, 4>>, 4> overrides )
{
	if ( !m_pScreenEffect || overrides == m_pScreenEffect->GetOverrides() )
		return;
	m_pScreenEffect = m_pScreenEffect->WithOverrides( overrides );
	for ( CMapView *pView : GetViews() )
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
			p3D->Redraw();
	emit ScreenEffectChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
float CMapEditor::GetScreenEffectTime() const
{
	return static_cast<float>( m_AnimationClock.elapsed() ) / 1000.0f;
}

//-----------------------------------------------------------------------------
// Purpose: Where entities' looks come from, and how far the textures have got.
//-----------------------------------------------------------------------------
void CMapEditor::UpdateGameStatus()
{
	// Only what is missing or under way; where the game data came from is in the tooltip.
	const QString szFgd = m_pDocument->GetFgdSource();
	QStringList parts;
	if ( szFgd.isEmpty() )
	{
		parts << tr( "No game data: entities show as boxes" );
	}
	if ( !m_pDocument->GetGame() )
	{
		parts << tr( "open the game to see textures" );
	}
	else if ( !m_pResources->IsFinished() )
	{
		parts << tr( "textures %1 of %2" ).arg( m_pResources->GetLoaded() ).arg( m_pResources->GetTotal() );
	}
	else if ( m_pResources->GetModelsLoaded() < m_pResources->GetModelsTotal() )
	{
		// The others show as boxes.
		parts << tr( "%1 of %2 models read" ).arg( m_pResources->GetModelsLoaded() ).arg( m_pResources->GetModelsTotal() );
	}
	if ( m_pLighting->IsBaking() )
	{
		parts << tr( "lighting %1% (%2)" ).arg( m_pLighting->GetPercent() ).arg( m_pLighting->GetStage().toLower() );
	}
	if ( !m_pParticles->GetMissing().empty() )
	{
		QStringList missing;
		for ( const std::string &szName : m_pParticles->GetMissing() )
			missing << QString::fromStdString( szName );
		parts << tr( "%n particle system(s) not in the game's manifest: %1", nullptr, static_cast<int>( missing.size() ) ).arg( missing.join( QStringLiteral( ", " ) ) );
	}
	m_pStatusGame->setText( parts.join( QStringLiteral( "; " ) ) );
	m_pStatusGame->setToolTip( szFgd.isEmpty() ? parts.join( QStringLiteral( "; " ) ) : tr( "Entities from %1" ).arg( szFgd ) );
}

//-----------------------------------------------------------------------------
// Purpose: The world grid shown or not, and how high its plane is (its origin's z; its turn
//          stays).
//-----------------------------------------------------------------------------
void CMapEditor::SetWorldGrid( bool bShown, double flHeight )
{
	m_Settings.m_bWorldGrid = bShown;
	MapGridPlane_t plane = m_Settings.m_WorldGrid;
	plane.m_Origin[ 2 ] = flHeight;
	SetWorldGridPlane( plane );
}

//-----------------------------------------------------------------------------
// Purpose: Where the world grid's plane is; kept (with whether it shows) for the next map and
//          run: it is the editor's, not the map's, a VMF has no place for it.
//-----------------------------------------------------------------------------
void CMapEditor::SetWorldGridPlane( const MapGridPlane_t &plane, bool bKeep )
{
	m_Settings.m_WorldGrid = plane;
	if ( bKeep )
	{
		QStringList numbers;
		for ( const double flPart : plane.m_Origin )
			numbers << QString::number( flPart, 'g', 17 );
		for ( const vt::map::Point_t &axis : plane.m_Axes )
			for ( const double flPart : axis )
				numbers << QString::number( flPart, 'g', 17 );
		QSettings settings;
		settings.setValue( QLatin1String( WORLD_GRID_SETTING ), m_Settings.m_bWorldGrid );
		settings.setValue( QLatin1String( WORLD_GRID_PLANE_SETTING ), numbers.join( QLatin1Char( ' ' ) ) );
	}
	SettingsChanged();
}

//-----------------------------------------------------------------------------
// Purpose: The 3D views' gizmo on the world grid or back on the selection. The plane's lines
//          are the same counted from any of their crossings, so the gizmo starts at the one
//          nearest what the 3D view looks at (or a little ahead of it), not wherever the
//          plane's origin was left.
//-----------------------------------------------------------------------------
void CMapEditor::SetWorldGridEdited( bool bEdited )
{
	m_bWorldGridEdit = bEdited;
	if ( !bEdited )
	{
		emit StatusMessage( QString{} );
		SettingsChanged();
		return;
	}
	m_Settings.m_bWorldGrid = true;
	MapGridPlane_t plane = m_Settings.m_WorldGrid;
	const auto *pActive = qobject_cast<const CMapView3D *>( m_pActiveView );
	std::optional<vt::map::CViewCamera> camera = pActive ? std::optional{ pActive->GetCamera() } : GetCamera();
	if ( camera )
	{
		const vt::map::Point_t forward = camera->GetForward();
		const double flAlong = vt::map::Dot( forward, plane.m_Axes[ 2 ] );
		const double flGap = vt::map::Dot( vt::map::Subtract( plane.m_Origin, camera->m_Eye ), plane.m_Axes[ 2 ] );
		const double t = std::abs( flAlong ) > 1e-6 ? flGap / flAlong : -1.0;
		const vt::map::Point_t ahead = vt::map::Add( camera->m_Eye, vt::map::Scale( forward, t > 0.0 && t < 4096.0 ? t : 256.0 ) );
		vt::map::Point_t local = plane.ToLocal( ahead );
		const double flGrid = std::max( 1, m_Settings.m_nGridSize );
		local = { std::round( local[ 0 ] / flGrid ) * flGrid, std::round( local[ 1 ] / flGrid ) * flGrid, 0.0 };
		plane.m_Origin = plane.ToWorld( local );
	}
	SetWorldGridPlane( plane );
	emit StatusMessage( tr( "World grid: drag the gizmo to move or turn it (G, R, then X, Y or Z), double-click a surface to lay it there; Escape when done" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Bakes again only when what a bake is made from changed: the scene (an edit), the
//          materials once they have all been read, or the lighting preferences. Edits wait a
//          moment, so a drag bakes once when it stops.
//-----------------------------------------------------------------------------
void CMapEditor::WantLighting()
{
	if ( !m_pDocument->IsLoaded() )
	{
		return;
	}
	std::shared_ptr<const vt::map::CScene> pScene = m_pDocument->GetSharedScene();
	// Materials, props and overlays arrive in batches: they count once they all have.
	const bool bFinished = m_pResources->IsFinished();
	const void *pMaterials = bFinished ? m_pResources->GetLightMaterials().get() : nullptr;
	const MapFrame_t shared = m_pRenderData->GetShared();
	const std::array<const void *, 5> extras = bFinished ? std::array<const void *, 5>{ shared.m_pPropMesh.get(), shared.m_pPropParts.get(), shared.m_pOverlayMesh.get(), shared.m_pOverlayParts.get(), m_pResources->GetSprites().get() } : std::array<const void *, 5>{};
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	const std::array<int, 8> wanted{ preferences.m_bLightSmoothShadows ? 1 : 0, preferences.m_nLightBounces, preferences.m_nLightLuxels, preferences.m_bLightHdr ? 1 : 0, preferences.m_bLightPropShadows ? 1 : 0, preferences.m_bLightInRadius ? 1 : 0, static_cast<int>( preferences.m_flLightRadius ), preferences.m_nLightSkySamples };
	const bool bFirst = !m_pLightingScene;
	if ( !bFirst && !preferences.m_bLightAutoBake )
	{
		return;
	}
	if ( pScene == m_pLightingScene && pMaterials == m_pLightingMaterials && wanted == m_LightingPreferences && extras == m_LightingExtras )
	{
		return;
	}
	// An edit alone: the bake lights again only what it can have changed. So do the props,
	// overlays and sprites placed again after one: the bake reads each prop's shadow as a face
	// of its own (a moved prop_static is lit again where its shadow falls; a light's editor
	// model casts none), and lights the new meshes. Materials read or a setting bake
	// everything.
	if ( pMaterials != m_pLightingMaterials || wanted != m_LightingPreferences )
	{
		if ( !bFirst )
		{
			DebugLog() << "lighting: everything bakes again;" << ( pMaterials != m_pLightingMaterials ? "materials" : "" ) << ( wanted != m_LightingPreferences ? "settings" : "" ) << "changed";
		}
		m_bLightingWhole = true;
	}
	m_pLightingScene = std::move( pScene );
	m_pLightingMaterials = pMaterials;
	m_LightingPreferences = wanted;
	m_LightingExtras = extras;
	m_pLightingTimer->start( bFirst ? 0 : std::max( 0, preferences.m_nLightDelay ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::BakeLightingNow()
{
	if ( !m_pDocument->IsLoaded() )
	{
		return;
	}
	m_pLightingScene = m_pDocument->GetSharedScene();
	m_bLightingWhole = true;
	m_bLightingFresh = true;
	m_pLightingTimer->start( 0 );
}

//-----------------------------------------------------------------------------
// Purpose: The Lighting panel, shown, open and scrolled to.
//-----------------------------------------------------------------------------
void CMapEditor::ShowLighting()
{
	OpenSide();
	m_pPanels->Reveal( QStringLiteral( "lighting" ) );
}

//-----------------------------------------------------------------------------
// Purpose: The extras are what the views draw: props and overlays in parts when they are drawn
//          in parts, and each sprite's entity at its origin.
//-----------------------------------------------------------------------------
void CMapEditor::StartLighting()
{
	if ( !m_pLightingScene )
	{
		return;
	}
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	vt::map::LightingOptions_t options;
	options.m_bHdr = preferences.m_bLightHdr;
	options.m_nBounces = std::max( 0, preferences.m_nLightBounces );
	options.m_nMaxLuxels = static_cast<std::size_t>( std::max( 1, preferences.m_nLightLuxels ) ) << 20;
	options.m_nSkySamples = std::max( 1, preferences.m_nLightSkySamples );
	options.m_bSmoothShadows = preferences.m_bLightSmoothShadows;
	if ( const std::optional<vt::map::CViewCamera> camera = GetCamera() )
	{
		// A bake after an edit lights what is nearest the view first.
		options.m_ViewPoint = camera->m_Eye;
		if ( preferences.m_bLightInRadius )
		{
			options.m_Centre = camera->m_Eye;
			options.m_flRadius = std::max( 1.0, preferences.m_flLightRadius );
		}
	}
	vt::map::LightingExtras_t extras;
	extras.m_bPropShadows = preferences.m_bLightPropShadows;
	auto add = []( std::vector<std::shared_ptr<const vt::map::CMapMesh>> &out, const std::shared_ptr<const vt::map::CMapMesh> &pMesh, const std::shared_ptr<const vt::map::MeshParts_t> &pParts ) {
		if ( pParts )
		{
			for ( const auto &[ nObject, pPart ] : *pParts )
			{
				out.push_back( pPart );
			}
		}
		else if ( pMesh )
		{
			out.push_back( pMesh );
		}
	};
	const MapFrame_t shared = m_pRenderData->GetShared();
	add( extras.m_Props, shared.m_pPropMesh, shared.m_pPropParts );
	add( extras.m_Overlays, shared.m_pOverlayMesh, shared.m_pOverlayParts );
	if ( const auto pSprites = m_pResources->GetSprites() )
	{
		for ( const vt::map::SpritePlacement_t &sprite : *pSprites )
		{
			extras.m_Points.emplace_back( sprite.m_nObject, sprite.m_Origin );
		}
	}
	// An edit starts from the bake before; more than that changed, from an earlier bake only
	// if one read just the same; Bake Lighting bakes everything, whatever was baked before.
	const bool bWhole = std::exchange( m_bLightingWhole, false );
	const bool bFresh = std::exchange( m_bLightingFresh, false );
	m_pLighting->SetKeepBakes( preferences.m_bLightKeepBakes );
	m_pLighting->Bake( m_pLightingScene, m_pResources->GetLightMaterials(), options, std::move( extras ), bFresh ? CMapLighting::Start_t::START_NOTHING : bWhole ? CMapLighting::Start_t::START_EARLIER
																																								 : CMapLighting::Start_t::START_LAST,
		m_pResources->IsFinished() );
	UpdateGameStatus();
}

//-----------------------------------------------------------------------------
// Purpose: A bake finished: the lighting preview views draw with it.
//-----------------------------------------------------------------------------
void CMapEditor::LightingBaked()
{
	m_pRenderData->SetLighting( m_pLighting->GetLighting() );
	for ( CMapView *pView : GetViews() )
	{
		if ( auto *p3D = qobject_cast<CMapView3D *>( pView ) )
		{
			p3D->Redraw();
		}
	}
	UpdateGameStatus();
	if ( const auto &pLighting = m_pLighting->GetLighting(); pLighting && !m_pLighting->IsBaking() )
	{
		qDebug( "Lighting preview: %zu lights, %d by %d luxels (every %d), in %.0f ms", pLighting->m_nLights, pLighting->m_nWidth, pLighting->m_nHeight, pLighting->m_nStep, m_pLighting->GetBakeMs() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An entity newly selected brings Object Properties forward, as the panels hidden
//          until called up come; not while a tool's own panel is in charge, while something is
//          being typed elsewhere, or when the preference is off.
//-----------------------------------------------------------------------------
void CMapEditor::FollowSelectionWithProperties()
{
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	std::vector<std::uint32_t> entities;
	if ( pScene )
	{
		entities = vt::map::ObjectsOf( *pScene, m_pDocument->GetSelection() ).m_Entities;
		std::ranges::sort( entities );
	}
	const bool bNew = !entities.empty() && std::ranges::any_of( entities, [ this ]( std::uint32_t n ) { return !std::ranges::binary_search( m_FollowedEntities, n ); } );
	m_FollowedEntities = std::move( entities );
	if ( !bNew || !CPreferences::Instance().GetMapPreferences().m_bPropertiesFollowSelection )
	{
		return;
	}
	// In its own window it opens only when asked for (a double-click, Alt+Enter, Properties).
	if ( m_pPanels->IsOnDemandWindow( QStringLiteral( "properties" ) ) )
	{
		return;
	}
	switch ( m_nTool )
	{
		case MapTool_t::MAP_TOOL_TEXTURE:
		case MapTool_t::MAP_TOOL_BRUSH_EDIT:
		case MapTool_t::MAP_TOOL_VERTEX:
		case MapTool_t::MAP_TOOL_SPLINE:
		case MapTool_t::MAP_TOOL_PHYSICS: return;
		default: break;
	}
	QWidget *pFocus = QApplication::focusWidget();
	const bool bTyping = qobject_cast<QLineEdit *>( pFocus ) || qobject_cast<QTextEdit *>( pFocus ) || qobject_cast<QPlainTextEdit *>( pFocus ) || qobject_cast<QAbstractSpinBox *>( pFocus );
	if ( bTyping && !m_pProperties->isAncestorOf( pFocus ) )
	{
		return;
	}
	if ( CPanel *pPanel = m_pPanels->GetPanel( QStringLiteral( "properties" ) ); pPanel && m_pPanels->IsShown( QStringLiteral( "properties" ) ) && !pPanel->IsFolded() && !pPanel->visibleRegion().isEmpty() )
	{
		return; // already in view: the side isn't scrolled under the pointer
	}
	OpenSide();
	m_pPanels->Reveal( QStringLiteral( "properties" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Alt+Enter: Object Properties, brought out if the side was dragged shut or the panel
//          hidden or folded.
//-----------------------------------------------------------------------------
void CMapEditor::ShowProperties()
{
	OpenSide();
	m_pPanels->Reveal( QStringLiteral( "properties" ) );
	// In a window of its own, it takes the keys (a reveal on selecting doesn't).
	if ( QWidget *pWindow = m_pPanels->GetWindow( QStringLiteral( "properties" ) ) )
		pWindow->activateWindow();
	m_pProperties->FocusKeys();
}

//-----------------------------------------------------------------------------
// Purpose: The side brought out if it was dragged shut.
//-----------------------------------------------------------------------------
void CMapEditor::OpenSide()
{
	if ( auto *pMiddle = qobject_cast<QSplitter *>( m_pSidePanel->parentWidget() ) )
	{
		QList<int> sizes = pMiddle->sizes();
		if ( sizes.size() == 2 && sizes[ 1 ] == 0 )
		{
			const int nSide = m_pSidePanel->minimumSizeHint().width();
			pMiddle->setSizes( { std::max( sizes[ 0 ] - nSide, 0 ), nSide } );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<vt::map::CViewCamera> CMapEditor::GetCamera() const
{
	for ( CMapView *pView : GetViews() )
	{
		if ( const auto *p3D = qobject_cast<const CMapView3D *>( pView ) )
		{
			// With the view's shape, for the 2D views' drawing of what it sees.
			vt::map::CViewCamera camera = p3D->GetCamera();
			camera.m_nWidth = std::max( 1, p3D->width() );
			camera.m_nHeight = std::max( 1, p3D->height() );
			return camera;
		}
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const CMapView3D *CMapEditor::GetWalkingView() const
{
	for ( CMapView *pView : GetViews() )
		if ( const auto *p3D = qobject_cast<const CMapView3D *>( pView ); p3D && p3D->IsWalking() )
			return p3D;
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: The settings key a map's camera is kept under: its file, on disk or in the game.
//-----------------------------------------------------------------------------
QString CMapEditor::GetCameraKey() const
{
	const QString szWhere = m_bFromGame ? QStringLiteral( "game:" ) + m_szPath : QStringLiteral( "disk:" ) + QFileInfo( m_szPath ).absoluteFilePath();
	return QStringLiteral( "mapCameras/" ) + QString::fromLatin1( QCryptographicHash::hash( szWhere.toUtf8(), QCryptographicHash::Md5 ).toHex() );
}

//-----------------------------------------------------------------------------
// Purpose: Keeps where the 3D camera is, as Hammer++ keeps it in the map when it saves; here it
//          goes in the settings, so a map that isn't saved keeps one too. Only the most recent
//          maps' are kept, and none for a map that has no file yet.
//-----------------------------------------------------------------------------
void CMapEditor::RememberCamera() const
{
	const std::optional<vt::map::CViewCamera> camera = GetCamera();
	if ( !camera || !m_pDocument->IsLoaded() || m_szPath.isEmpty() )
	{
		return;
	}
	constexpr int MAX_MAPS = 64;
	QSettings settings;
	const QVariantList entry{ camera->m_Eye[ 0 ], camera->m_Eye[ 1 ], camera->m_Eye[ 2 ], camera->m_flYaw, camera->m_flPitch, QDateTime::currentMSecsSinceEpoch() };
	settings.setValue( GetCameraKey(), entry );
	settings.beginGroup( QStringLiteral( "mapCameras" ) );
	QStringList keys = settings.childKeys();
	if ( keys.size() > MAX_MAPS )
	{
		std::ranges::sort( keys, [ & ]( const QString &a, const QString &b ) { return settings.value( a ).toList().value( 5 ).toLongLong() < settings.value( b ).toList().value( 5 ).toLongLong(); } );
		for ( qsizetype i = 0; i < keys.size() - MAX_MAPS; i++ )
		{
			settings.remove( keys[ i ] );
		}
	}
	settings.endGroup();
}

//-----------------------------------------------------------------------------
// Purpose: The camera kept for this map, if it is newer than the file on disk.
//-----------------------------------------------------------------------------
std::optional<vt::map::CViewCamera> CMapEditor::RecallCamera() const
{
	const QVariantList entry = m_szPath.isEmpty() ? QVariantList{} : QSettings{}.value( GetCameraKey() ).toList();
	if ( entry.size() < 6 )
	{
		return std::nullopt;
	}
	if ( !m_bFromGame )
	{
		const QDateTime modified = QFileInfo( m_szPath ).lastModified();
		if ( modified.isValid() && modified.toMSecsSinceEpoch() > entry[ 5 ].toLongLong() )
		{
			return std::nullopt;
		}
	}
	vt::map::CViewCamera camera;
	camera.m_Eye = { entry[ 0 ].toDouble(), entry[ 1 ].toDouble(), entry[ 2 ].toDouble() };
	camera.m_flYaw = entry[ 3 ].toDouble();
	camera.m_flPitch = std::clamp( entry[ 4 ].toDouble(), -89.0, 89.0 );
	return camera;
}

//-----------------------------------------------------------------------------
// Purpose: Whether any 3D view draws in software, which needs the textures decoded (the card
//          takes the VTFs' DXT mips as they are, at a fraction of the memory). Tests that compare
//          the two set VOMIT_TOOLS_DECODE_TEXTURES.
//-----------------------------------------------------------------------------
bool CMapEditor::NeedsDecodedTextures() const
{
	if ( qEnvironmentVariableIsSet( "VOMIT_TOOLS_DECODE_TEXTURES" ) )
	{
		return true;
	}
	for ( CMapView *pView : GetViews() )
	{
		if ( const auto *p3D = qobject_cast<const CMapView3D *>( pView ); p3D && !p3D->IsUsingGpu() )
		{
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::StartResources()
{
	if ( const vt::map::CScene *pScene = m_pDocument->GetScene() )
	{
		m_szSkyRead = std::string{ pScene->m_Map.m_World.GetValue( "skyname" ) };
	}
	const vt::map::CScene *pScene = m_pDocument->GetScene();
	m_nMaterialsRead = pScene ? static_cast<std::uint32_t>( pScene->m_Materials.size() ) : 0;
	setCursor( Qt::BusyCursor );
	m_pResources->Start( m_pDocument->GetSharedScene(), m_pDocument->GetGame(), m_nTextureSize, NeedsDecodedTextures() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapEditor::RendererChanged()
{
	if ( m_pDocument->IsLoaded() && !m_pResources->IsDecoded() && NeedsDecodedTextures() )
	{
		StartResources();
	}
}

//-----------------------------------------------------------------------------
// Purpose: The 2D views draw the camera, so they follow it.
//-----------------------------------------------------------------------------
void CMapEditor::CameraMoved( CMapView *pView )
{
	for ( CMapView *pOther : GetViews() )
	{
		if ( pOther != pView && Is2DView( pOther->GetType() ) )
		{
			pOther->update();
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: The shared layout, apart from each panel's document and tool availability.
//-----------------------------------------------------------------------------
QVariantMap CMapEditor::GetSideState() const
{
	if ( !isVisible() && !m_SideState.isEmpty() )
	{
		QVariantMap state = m_SideState;
		state[ QStringLiteral( "panels" ) ] = m_pPanels->GetState();
		return state;
	}
	const auto *pMiddle = qobject_cast<QSplitter *>( m_pSidePanel->parentWidget() );
	return { { QStringLiteral( "panels" ), m_pPanels->GetState() },
		{ QStringLiteral( "split" ), m_pSidePanel->saveState() },
		{ QStringLiteral( "width" ), pMiddle->sizes().value( 1 ) },
		{ QStringLiteral( "scroll" ), m_pPanels->findChild<QScrollArea *>()->verticalScrollBar()->value() } };
}

//-----------------------------------------------------------------------------
// Purpose: Apply another tab's layout without broadcasting the changes back to it.
//-----------------------------------------------------------------------------
void CMapEditor::SetSideState( const QVariantMap &state )
{
	m_SideState = state;
	m_bApplyingSideState = true;
	const bool bOnePanel = m_pPanels->IsOnePanel();
	m_pPanels->SetOnePanel( false );
	m_pPanels->SetState( state.value( QStringLiteral( "panels" ) ).toMap() );
	m_pPanels->SetOnePanel( bOnePanel );
	m_pSidePanel->restoreState( state.value( QStringLiteral( "split" ) ).toByteArray() );
	auto *pMiddle = qobject_cast<QSplitter *>( m_pSidePanel->parentWidget() );
	const int nWidth = state.value( QStringLiteral( "width" ) ).toInt();
	pMiddle->setSizes( { std::max( 0, pMiddle->width() - pMiddle->handleWidth() - nWidth ), nWidth } );
	m_pPanels->findChild<QScrollArea *>()->verticalScrollBar()->setValue( state.value( QStringLiteral( "scroll" ) ).toInt() );
	m_bApplyingSideState = false;
}

//-----------------------------------------------------------------------------
// Purpose: Merge only a convex union and keep the surviving brush selected in one undo step.
//-----------------------------------------------------------------------------
void CMapEditor::MergeBrushes()
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return;
	std::string szProblem;
	auto edit = vt::map::MergeBrushes( *pScene, m_pDocument->GetSelection(), &szProblem );
	if ( edit.IsEmpty() )
	{
		emit StatusMessage( QString::fromStdString( szProblem ) );
		return;
	}
	const auto nObject = pScene->SolidObject( edit.m_Solids.front().first );
	m_pDocument->Edit( std::move( edit ), tr( "Merge Brushes" ), std::vector<std::uint32_t>{ nObject } );
}
//-----------------------------------------------------------------------------
// Purpose: Add a convex polygon prism with the current material and the game's face defaults.
//-----------------------------------------------------------------------------
bool CMapEditor::CreatePolygon( const std::vector<vt::map::Point_t> &points, int nAxis, double flDepth )
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene )
		return false;
	vt::map::FaceDefaults_t faces;
	const auto &defaults = m_pDocument->GetDefaults();
	const std::string szMaterial = GetCurrentMaterial().trimmed().toUpper().toStdString();
	if ( !szMaterial.empty() )
		faces.m_szMaterial = szMaterial;
	faces.m_flTextureScale = defaults.m_flTextureScale;
	faces.m_nLightmapScale = defaults.m_nLightmapScale;
	std::string szProblem;
	auto solid = vt::map::MakePolygonPrism( pScene->m_Map, points, nAxis, flDepth, faces, &szProblem );
	if ( !solid )
	{
		emit StatusMessage( QString::fromStdString( szProblem ) );
		return false;
	}
	std::vector<std::uint32_t> added;
	auto edit = vt::map::AddObjects( *pScene, { std::move( *solid ) }, {}, &added );
	m_pDocument->Edit( std::move( edit ), tr( "Create Polygon Brush" ), added );
	return true;
}
//-----------------------------------------------------------------------------
// Purpose: A drag that joins corners needs a choice before changing topology permanently.
//-----------------------------------------------------------------------------
bool CMapEditor::ConfirmVertexMerge( const std::vector<vt::map::BrushPart_t> &parts, const vt::map::Transform_t &transform )
{
	const auto *pScene = m_pDocument->GetScene();
	if ( !pScene || !vt::map::PartsWouldMerge( *pScene, parts, transform ) )
		return true;
	return QMessageBox::question( this, tr( "Merge Vertices" ), tr( "This move joins vertices. Merge them and apply the move?" ), QMessageBox::Yes | QMessageBox::No, QMessageBox::No ) == QMessageBox::Yes;
}
