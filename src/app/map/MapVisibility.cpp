//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map viewer's visibility preview: its background compile and its panel
//          (MapVisibility.h).
//
//===========================================================================//
#include "MapVisibility.h"

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

#include "Preferences.h"
#include "SourceTools.h"
#include "bsp/Vis.h"
#include "map/Cordon.h"
#include "map/Edit.h"
#include "map/MapConstants.h"
#include "map/MapDocument.h"
#include "map/MapEditor.h"
#include "map/MapRenderData.h"

namespace
{

// How long after the last edit an automatic compile starts.
constexpr int COMPILE_AFTER_EDIT_MS = 1500;
// How often the panel shows the last frame's counts while it is open.
constexpr int PANEL_REFRESH_MS = 250;

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapVisibility::CMapVisibility( CMapEditor &editor )
	: QObject( &editor ),
	  m_Editor( editor )
{
	m_bAutomatic = QSettings().value( QStringLiteral( "map/visibilityAutomatic" ), false ).toBool();
	m_pAfterEdit = new QTimer( this );
	m_pAfterEdit->setSingleShot( true );
	m_pAfterEdit->setInterval( COMPILE_AFTER_EDIT_MS );
	connect( m_pAfterEdit, &QTimer::timeout, this, [ this ] {
		if ( IsCompiling() )
			m_pAfterEdit->start(); // after this one
		else
			Compile();
	} );
	connect( &editor.GetDocument(), &CMapDocument::SceneEdited, this, [ this ] {
		if ( m_bAutomatic && m_pVis )
			m_pAfterEdit->start();
		emit Changed();
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapVisibility::~CMapVisibility()
{
	Cancel();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapVisibility::IsCompiling() const
{
	return m_pProcess != nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapVisibility::IsOutOfDate() const
{
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	return m_pVis && pScene && pScene->m_nRevision != m_nCompiledRevision;
}

//-----------------------------------------------------------------------------
// Purpose: The map as the compilers should see it (cordoned and with faces on one plane
//          merged, as Run Map compiles it) is written to a folder of its own, so the map's
//          own folder and its .bsp are left alone; vbsp, then vvis's quick pass, run there.
//-----------------------------------------------------------------------------
bool CMapVisibility::Compile()
{
	if ( IsCompiling() )
		return false;
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	const std::optional<vt::vfs::CGameInfo> &game = m_Editor.GetDocument().GetGame();
	if ( !pScene || !game )
	{
		m_szStatus = tr( "Open the game the map is for first: the compilers need its folders." );
		emit Changed();
		return false;
	}
	const CPreferences &preferences = CPreferences::Instance();
	const QString szVbsp = FindSourceTool( SourceTool_t::SOURCE_TOOL_VBSP, *game, preferences.GetSourceToolPath( SourceTool_t::SOURCE_TOOL_VBSP ) );
	const QString szVvis = FindSourceTool( SourceTool_t::SOURCE_TOOL_VVIS, *game, preferences.GetSourceToolPath( SourceTool_t::SOURCE_TOOL_VVIS ) );
	if ( szVbsp.isEmpty() || szVvis.isEmpty() || !QFileInfo::exists( szVbsp ) || !QFileInfo::exists( szVvis ) )
	{
		m_szStatus = tr( "vbsp and vvis weren't found: set them in Preferences > Source Tools." );
		emit Changed();
		return false;
	}
	auto pFolder = std::make_unique<QTemporaryDir>( QDir::temp().filePath( QStringLiteral( "vomit-tools-visibility-XXXXXX" ) ) );
	if ( !pFolder->isValid() )
	{
		m_szStatus = tr( "No folder could be made to compile in." );
		emit Changed();
		return false;
	}
	std::size_t nMerged = 0;
	const vt::map::MapEdit_t merge = vt::map::MergeCoplanarSides( *pScene, &nMerged );
	const std::shared_ptr<const vt::map::CScene> pMerged = nMerged > 0 ? vt::map::ApplyEdit( *pScene, merge ) : nullptr;
	vt::map::MapCopy_t copy;
	const QFileInfo map( m_Editor.GetPath() );
	if ( !m_Editor.GetPath().isEmpty() )
		copy.m_Instances.m_MapFile = map.absoluteFilePath().toStdString();
	if ( const std::optional<std::filesystem::path> path = GameInstancePath( *game ) )
		copy.m_Instances.m_SearchPaths.push_back( *path );
	copy.m_CopyFolder = pFolder->path().toStdString();
	const QString szName = m_Editor.GetPath().isEmpty() ? QStringLiteral( "untitled" ) : map.completeBaseName();
	const QString szCopy = QDir( pFolder->path() ).filePath( szName + QStringLiteral( ".vmf" ) );
	const std::string szText = vt::map::CordonedMapText( pMerged ? *pMerged : *pScene, mapstyle::CORDON_MATERIAL, copy );
	QFile file( szCopy );
	if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) || file.write( szText.data(), static_cast<qint64>( szText.size() ) ) != static_cast<qint64>( szText.size() ) )
	{
		m_szStatus = tr( "The copy to compile couldn't be written." );
		emit Changed();
		return false;
	}
	file.close();
	m_szGameDir = QString::fromStdString( game->m_GameDir.string() );
	m_Programs = { szVbsp, szVvis };
	m_Arguments = { { QStringLiteral( "-game" ), m_szGameDir, szCopy }, { QStringLiteral( "-fast" ), QStringLiteral( "-game" ), m_szGameDir, szCopy } };
	m_szBsp = QDir( pFolder->path() ).filePath( szName + QStringLiteral( ".bsp" ) );
	m_pFolder = std::move( pFolder );
	m_nStep = 0;
	m_nCompilingRevision = pScene->m_nRevision;
	m_bLeaked = false;
	m_szLog.clear();
	m_Clock.start();
	RunStep();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapVisibility::RunStep()
{
	m_pProcess = new QProcess( this );
	m_pProcess->setWorkingDirectory( m_pFolder->path() );
	m_pProcess->setProcessChannelMode( QProcess::MergedChannels );
	connect( m_pProcess, &QProcess::readyRead, this, [ this ] {
		const QString szText = QString::fromLocal8Bit( m_pProcess->readAll() );
		m_szLog += szText;
		m_bLeaked = m_bLeaked || szText.contains( QStringLiteral( "LEAKED" ), Qt::CaseInsensitive );
	} );
	connect( m_pProcess, &QProcess::finished, this, [ this ]( int nExitCode, QProcess::ExitStatus nStatus ) { StepDone( nStatus == QProcess::NormalExit ? nExitCode : -1 ); } );
	connect( m_pProcess, &QProcess::errorOccurred, this, [ this ]( QProcess::ProcessError nError ) {
		if ( nError == QProcess::FailedToStart )
			StepDone( -1 );
	} );
	m_szStatus = m_nStep == 0 ? tr( "Compiling: vbsp…" ) : tr( "Compiling: vvis…" );
	emit Changed();
	m_pProcess->start( m_Programs[ static_cast<qsizetype>( m_nStep ) ], m_Arguments[ m_nStep ] );
}

//-----------------------------------------------------------------------------
// Purpose: A leak leaves vbsp's map without areas and vvis nothing to work on: what was made
//          is still read (the tree), and the status says why the rest is missing.
//-----------------------------------------------------------------------------
void CMapVisibility::StepDone( int nExitCode )
{
	QProcess *pProcess = m_pProcess;
	if ( !pProcess )
		return;
	m_pProcess = nullptr;
	pProcess->disconnect( this );
	pProcess->deleteLater();
	const QString szProgram = QFileInfo( m_Programs[ static_cast<qsizetype>( m_nStep ) ] ).fileName();
	if ( nExitCode == 0 && !m_bLeaked && m_nStep + 1 < static_cast<std::size_t>( m_Programs.size() ) )
	{
		m_nStep++;
		RunStep();
		return;
	}
	QFile bsp( m_szBsp );
	std::shared_ptr<const vt::bsp::CCompiledVis> pVis;
	if ( bsp.open( QIODevice::ReadOnly ) )
	{
		const QByteArray bytes = bsp.readAll();
		pVis = vt::bsp::CCompiledVis::Read( { reinterpret_cast<const std::byte *>( bytes.constData() ), static_cast<std::size_t>( bytes.size() ) } );
	}
	const QString szTime = tr( "%1 s" ).arg( static_cast<double>( m_Clock.elapsed() ) / 1000.0, 0, 'f', 1 );
	if ( m_bLeaked )
		Finish( pVis, tr( "The map leaks, so it has no visibility or areas (%1). Run Map shows where the leak is." ).arg( szTime ) );
	else if ( nExitCode != 0 )
		Finish( nullptr, tr( "%1 failed (exit %2): see its log." ).arg( szProgram ).arg( nExitCode ) );
	else if ( !pVis )
		Finish( nullptr, tr( "The compiled map couldn't be read." ) );
	else
		Finish( pVis, tr( "Compiled in %1." ).arg( szTime ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapVisibility::Finish( std::shared_ptr<const vt::bsp::CCompiledVis> pVis, const QString &szStatus )
{
	m_pFolder.reset();
	m_szStatus = szStatus;
	if ( pVis )
	{
		m_nCompiledRevision = m_nCompilingRevision;
		Take( std::move( pVis ) );
	}
	emit Changed();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapVisibility::Take( std::shared_ptr<const vt::bsp::CCompiledVis> pVis )
{
	m_pVis = std::move( pVis );
	m_Editor.GetRenderData().SetCompiledVis( m_pVis );
	m_Editor.SettingsChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapVisibility::Cancel()
{
	m_pAfterEdit->stop();
	if ( QProcess *pProcess = m_pProcess )
	{
		m_pProcess = nullptr;
		pProcess->disconnect( this );
		pProcess->kill();
		pProcess->waitForFinished( 2000 );
		pProcess->deleteLater();
		m_pFolder.reset();
		m_szStatus = tr( "Compile cancelled." );
		emit Changed();
	}
}

//-----------------------------------------------------------------------------
// Purpose: A map compiled elsewhere matches the scene only as far as it was compiled from
//          this map as it is; its entities are matched by their Hammer ids.
//-----------------------------------------------------------------------------
bool CMapVisibility::ReadCompiled( const QString &szPath )
{
	QFile bsp( szPath );
	std::shared_ptr<const vt::bsp::CCompiledVis> pVis;
	std::string szError;
	if ( bsp.open( QIODevice::ReadOnly ) )
	{
		const QByteArray bytes = bsp.readAll();
		pVis = vt::bsp::CCompiledVis::Read( { reinterpret_cast<const std::byte *>( bytes.constData() ), static_cast<std::size_t>( bytes.size() ) }, &szError );
	}
	if ( !pVis )
	{
		m_szStatus = tr( "%1 couldn't be read%2" ).arg( QFileInfo( szPath ).fileName(), szError.empty() ? QStringLiteral( "." ) : QStringLiteral( ": " ) + QString::fromStdString( szError ) );
		emit Changed();
		return false;
	}
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	m_nCompiledRevision = pScene ? pScene->m_nRevision : 0;
	m_szStatus = tr( "Read from %1 (%2)." ).arg( QFileInfo( szPath ).fileName(), QFileInfo( szPath ).lastModified().toString( QStringLiteral( "yyyy-MM-dd hh:mm" ) ) );
	Take( std::move( pVis ) );
	emit Changed();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapVisibilityPanel::CMapVisibilityPanel( CMapEditor &editor, QWidget *pParent )
	: QWidget( pParent ),
	  m_Editor( editor )
{
	auto *pLayout = new QVBoxLayout( this );
	m_pOn = new QCheckBox( tr( "Enabled" ) );
	m_pOn->setObjectName( QStringLiteral( "mapVisibilityOn" ) );
	m_pOn->setToolTip( tr( "The 3D views leave out what the game wouldn't draw from the camera. In 3D Wireframe (Camera menu) the edges show through walls in mat_wireframe's colours: world brushes pink, models cyan, displacements and sprites green, overlays and decals yellow." ) );
	pLayout->addWidget( m_pOn );

	pLayout->addWidget( new QLabel( tr( "Toggle" ) ) );
	auto *pToggleRow = new QHBoxLayout;
	m_pAreaportals = new QCheckBox( tr( "Areaportals" ) );
	m_pAreaportals->setObjectName( QStringLiteral( "mapVisibilityAreaportals" ) );
	m_pAreaportals->setToolTip( tr( "Closed areaportals show black; with a compile, the areas behind them aren't drawn" ) );
	m_pOccluders = new QCheckBox( tr( "Occluders" ) );
	m_pOccluders->setObjectName( QStringLiteral( "mapVisibilityOccluders" ) );
	m_pOccluders->setToolTip( tr( "Entities wholly behind an active func_occluder aren't drawn (never the world, as in the game)" ) );
	m_pVis = new QCheckBox( tr( "Visclusters" ) );
	m_pVis->setObjectName( QStringLiteral( "mapVisibilityVis" ) );
	m_pVis->setToolTip( tr( "Needs a compile: what lies in no cluster the camera's cluster can see isn't drawn. Hint and skip brushes shape the clusters." ) );
	for ( QCheckBox *pBox : { m_pAreaportals, m_pOccluders, m_pVis } )
		pToggleRow->addWidget( pBox );
	pToggleRow->addStretch();
	pLayout->addLayout( pToggleRow );
	m_pHintSkip = new QCheckBox( tr( "Show hint and skip brushes" ) );
	m_pHintSkip->setObjectName( QStringLiteral( "mapVisibilityHintSkip" ) );
	m_pHintSkip->setToolTip( tr( "The game draws neither; shown, they are orange in the wireframe" ) );
	pLayout->addWidget( m_pHintSkip );

	auto *pCompileRow = new QHBoxLayout;
	m_pCompile = new QPushButton( tr( "Compile Visibility" ) );
	m_pCompile->setObjectName( QStringLiteral( "mapVisibilityCompile" ) );
	m_pCompile->setToolTip( tr( "Runs vbsp and a quick vvis on a copy of the map, in the background" ) );
	m_pCancel = new QPushButton( tr( "Cancel" ) );
	m_pReadBsp = new QPushButton( tr( "Use the Map's BSP" ) );
	m_pReadBsp->setObjectName( QStringLiteral( "mapVisibilityReadBsp" ) );
	m_pReadBsp->setToolTip( tr( "Reads visibility from the .bsp beside the map, from your last full compile" ) );
	pCompileRow->addWidget( m_pCompile );
	pCompileRow->addWidget( m_pCancel );
	pCompileRow->addWidget( m_pReadBsp );
	pCompileRow->addStretch();
	pLayout->addLayout( pCompileRow );
	m_pAutomatic = new QCheckBox( tr( "Compile again after edits" ) );
	m_pAutomatic->setObjectName( QStringLiteral( "mapVisibilityAutomatic" ) );
	pLayout->addWidget( m_pAutomatic );
	m_pStatus = new QLabel;
	m_pStatus->setObjectName( QStringLiteral( "mapVisibilityStatus" ) );
	m_pStatus->setWordWrap( true );
	pLayout->addWidget( m_pStatus );
	m_pCounts = new QLabel;
	m_pCounts->setObjectName( QStringLiteral( "mapVisibilityCounts" ) );
	m_pCounts->setWordWrap( true );
	m_pCounts->setTextInteractionFlags( Qt::TextSelectableByMouse );
	pLayout->addWidget( m_pCounts );
	pLayout->addStretch();

	for ( QCheckBox *pBox : { m_pOn, m_pAreaportals, m_pOccluders, m_pVis, m_pHintSkip } )
		connect( pBox, &QCheckBox::toggled, this, &CMapVisibilityPanel::Choose );
	CMapVisibility &visibility = editor.GetVisibility();
	connect( m_pCompile, &QPushButton::clicked, this, [ this, &visibility ] {
		// Asking for a compile asks for the preview it is for.
		if ( !m_Editor.GetSettings().m_bPortalCull )
			m_pOn->setChecked( true );
		visibility.Compile();
	} );
	connect( m_pCancel, &QPushButton::clicked, &visibility, &CMapVisibility::Cancel );
	connect( m_pReadBsp, &QPushButton::clicked, this, [ this, &visibility ] {
		const QFileInfo map( m_Editor.GetPath() );
		if ( !m_pOn->isChecked() )
			m_pOn->setChecked( true );
		visibility.ReadCompiled( map.absoluteDir().filePath( map.completeBaseName() + QStringLiteral( ".bsp" ) ) );
	} );
	connect( m_pAutomatic, &QCheckBox::toggled, this, [ &visibility ]( bool bOn ) {
		visibility.SetAutomatic( bOn );
		QSettings().setValue( QStringLiteral( "map/visibilityAutomatic" ), bOn );
	} );
	connect( &visibility, &CMapVisibility::Changed, this, &CMapVisibilityPanel::Refresh );
	// The counts follow the camera: read again while the panel shows.
	m_pRefresh = new QTimer( this );
	m_pRefresh->setInterval( PANEL_REFRESH_MS );
	connect( m_pRefresh, &QTimer::timeout, this, [ this ] {
		if ( isVisible() )
			Refresh();
	} );
	m_pRefresh->start();
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: The panel's choices into the editor's settings (saved, and the views redrawn).
//-----------------------------------------------------------------------------
void CMapVisibilityPanel::Choose()
{
	MapViewSettings_t choices = m_Editor.GetSettings();
	choices.m_bPortalCull = m_pOn->isChecked();
	choices.m_bCullAreaportals = m_pAreaportals->isChecked();
	choices.m_bCullOccluders = m_pOccluders->isChecked();
	choices.m_bCullVis = m_pVis->isChecked();
	choices.m_bShowHintSkip = m_pHintSkip->isChecked();
	m_Editor.SetCullChoices( choices );
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapVisibilityPanel::Refresh()
{
	const MapViewSettings_t &settings = m_Editor.GetSettings();
	{
		const QSignalBlocker blockers[] = { QSignalBlocker( m_pOn ), QSignalBlocker( m_pAreaportals ), QSignalBlocker( m_pOccluders ), QSignalBlocker( m_pVis ), QSignalBlocker( m_pHintSkip ), QSignalBlocker( m_pAutomatic ) };
		m_pOn->setChecked( settings.m_bPortalCull );
		m_pAreaportals->setChecked( settings.m_bCullAreaportals );
		m_pOccluders->setChecked( settings.m_bCullOccluders );
		m_pVis->setChecked( settings.m_bCullVis );
		m_pHintSkip->setChecked( settings.m_bShowHintSkip );
		m_pAutomatic->setChecked( m_Editor.GetVisibility().IsAutomatic() );
	}
	const CMapVisibility &visibility = m_Editor.GetVisibility();
	m_pCompile->setEnabled( !visibility.IsCompiling() );
	m_pCancel->setEnabled( visibility.IsCompiling() );
	const QFileInfo map( m_Editor.GetPath() );
	m_pReadBsp->setEnabled( !m_Editor.GetPath().isEmpty() && QFileInfo::exists( map.absoluteDir().filePath( map.completeBaseName() + QStringLiteral( ".bsp" ) ) ) );
	QString szStatus = visibility.GetStatus();
	if ( !visibility.GetVis() && !visibility.IsCompiling() && szStatus.isEmpty() )
		szStatus = tr( "No compile yet: areaportals and occluders are worked out from the map alone." );
	else if ( visibility.IsOutOfDate() && !visibility.IsCompiling() )
		szStatus += QLatin1Char( ' ' ) + tr( "The map has changed since." );
	m_pStatus->setText( szStatus );
	m_pStatus->setToolTip( visibility.GetLog().right( 4000 ) );

	const MapCullCounts_t &counts = m_Editor.GetRenderData().GetCullCounts();
	if ( !settings.m_bPortalCull || !counts.m_bOn )
	{
		m_pCounts->clear();
		return;
	}
	QStringList lines;
	lines << tr( "Drawn: %1 of %2 objects" ).arg( counts.m_nDrawn ).arg( counts.m_nShown );
	if ( settings.m_bCullAreaportals )
		lines << tr( "Closed areaportals: %1; left out behind them: %2" ).arg( counts.m_nPortals ).arg( counts.m_nByAreas );
	if ( settings.m_bCullOccluders )
		lines << tr( "Behind occluders: %1" ).arg( counts.m_nOccluded );
	if ( settings.m_bCullVis && visibility.GetVis() )
		lines << tr( "Out of sight (vis): %1" ).arg( counts.m_nByClusters );
	if ( !settings.m_bShowHintSkip )
		lines << tr( "Hint and skip brushes: %1" ).arg( counts.m_nHints );
	if ( visibility.GetVis() )
	{
		if ( counts.m_nCluster >= 0 )
			lines << tr( "Camera in cluster %1, which sees %2 of %3; area %4, which reaches %5 of %6" ).arg( counts.m_nCluster ).arg( counts.m_nSeenClusters ).arg( counts.m_nClusters ).arg( counts.m_nArea ).arg( counts.m_nReachedAreas ).arg( counts.m_nAreas );
		else
			lines << tr( "Camera outside the map or in solid: the game draws everything" );
	}
	m_pCounts->setText( lines.join( QLatin1Char( '\n' ) ) );
}
