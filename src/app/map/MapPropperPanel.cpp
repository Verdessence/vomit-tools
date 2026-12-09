//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapPropperPanel.h.
//
//===========================================================================//
#include "MapPropperPanel.h"

#include <algorithm>

#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QUndoStack>
#include <QUrl>
#include <QVBoxLayout>

#include "Preferences.h"
#include "map/Edit.h"
#include "map/MapDocument.h"
#include "map/MapEditor.h"
#include "vfs/Vfs.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A scale box: negative values mirror the model along that axis.
//-----------------------------------------------------------------------------
QDoubleSpinBox *ScaleBox( const QString &szObjectName )
{
	auto *pBox = new QDoubleSpinBox;
	pBox->setObjectName( szObjectName );
	pBox->setRange( -100.0, 100.0 );
	pBox->setDecimals( 3 );
	pBox->setSingleStep( 0.25 );
	pBox->setToolTip( QObject::tr( "Negative values mirror the model along this axis" ) );
	pBox->setButtonSymbols( QAbstractSpinBox::NoButtons ); // three across a narrow panel
	return pBox;
}

//-----------------------------------------------------------------------------
// Purpose: Writes a file, its folders made first; false when it couldn't be.
//-----------------------------------------------------------------------------
bool WriteFile( const QString &szPath, const std::string &szText )
{
	QDir().mkpath( QFileInfo( szPath ).absolutePath() );
	QSaveFile file( szPath );
	return file.open( QIODevice::WriteOnly ) && file.write( szText.data(), static_cast<qint64>( szText.size() ) ) == static_cast<qint64>( szText.size() ) && file.commit();
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapPropperPanel::CMapPropperPanel( CMapEditor &editor, QWidget *pParent )
	: QWidget( pParent ),
	  m_Editor( editor )
{
	auto *pLayout = new QVBoxLayout( this );
	auto *pGrid = new QGridLayout;
	pGrid->setColumnStretch( 1, 1 );
	int nRow = 0;
	const auto row = [ & ]( const QString &szLabel, QWidget *pField, const QString &szTip ) {
		auto *pLabel = new QLabel( szLabel );
		pLabel->setBuddy( pField );
		pLabel->setToolTip( szTip );
		pField->setToolTip( szTip );
		pGrid->addWidget( pLabel, nRow, 0 );
		pGrid->addWidget( pField, nRow, 1, 1, 3 );
		nRow++;
	};
	const auto line = [ this ]( const QString &szObjectName, const QString &szPlaceholder = {} ) {
		auto *pLine = new QLineEdit;
		pLine->setObjectName( szObjectName );
		pLine->setPlaceholderText( szPlaceholder );
		connect( pLine, &QLineEdit::editingFinished, this, &CMapPropperPanel::StorePreferences );
		return pLine;
	};

	m_pModelName = line( QStringLiteral( "propperModelName" ) );
	row( tr( "Model" ), m_pModelName, tr( "The model's path and name under the game's models folder; $vmf is the map's name" ) );
	m_pSuffix = new QCheckBox( tr( "Add _0, _1… when the name is taken" ) );
	m_pSuffix->setObjectName( QStringLiteral( "propperSuffix" ) );
	m_pSuffix->setToolTip( tr( "A model of that name already in the game keeps its files: the new one is numbered" ) );
	pGrid->addWidget( m_pSuffix, nRow++, 1, 1, 3 );
	m_pSourcePath = line( QStringLiteral( "propperSourcePath" ) );
	m_pExplore = new QPushButton( tr( "Explore" ) );
	m_pExplore->setObjectName( QStringLiteral( "propperExplore" ) );
	m_pExplore->setToolTip( tr( "Open the source folder" ) );
	{
		const QString szTip = tr( "Where the QC and SMDs go: under the game folder, or a full path; $vmf is the map's name" );
		auto *pLabel = new QLabel( tr( "Sources" ) );
		pLabel->setBuddy( m_pSourcePath );
		pLabel->setToolTip( szTip );
		m_pSourcePath->setToolTip( szTip );
		pGrid->addWidget( pLabel, nRow, 0 );
		pGrid->addWidget( m_pSourcePath, nRow, 1, 1, 2 );
		pGrid->addWidget( m_pExplore, nRow, 3 );
		nRow++;
	}
	m_pMaterialPath = line( QStringLiteral( "propperMaterialPath" ) );
	row( tr( "Materials" ), m_pMaterialPath, tr( "Where converted materials go, under the game's materials folder; $vmf is the map's name" ) );
	m_pPhysMesh = line( QStringLiteral( "propperPhysMesh" ), tr( "no collision" ) );
	row( tr( "Physics mesh" ), m_pPhysMesh, tr( "The entity whose brushes are the collision model: $self for the model's own, blank for none" ) );
	m_pClass = line( QStringLiteral( "propperClass" ) );
	row( tr( "Entity" ), m_pClass, tr( "The class of the entity put in the selection's place after compiling" ) );
	m_pSurfaceprop = line( QStringLiteral( "propperSurfaceprop" ), tr( "from the materials" ) );
	row( tr( "Surfaceprop" ), m_pSurfaceprop, tr( "The model's $surfaceprop; blank: that of the material covering the most area" ) );
	{
		m_pScaleX = ScaleBox( QStringLiteral( "propperScaleX" ) );
		m_pScaleY = ScaleBox( QStringLiteral( "propperScaleY" ) );
		m_pScaleZ = ScaleBox( QStringLiteral( "propperScaleZ" ) );
		auto *pLabel = new QLabel( tr( "Scale" ) );
		pLabel->setBuddy( m_pScaleX );
		pLabel->setToolTip( tr( "The model's scale along the map's x, y and z; negative values mirror it" ) );
		pGrid->addWidget( pLabel, nRow, 0 );
		pGrid->addWidget( m_pScaleX, nRow, 1 );
		pGrid->addWidget( m_pScaleY, nRow, 2 );
		pGrid->addWidget( m_pScaleZ, nRow, 3 );
		nRow++;
		for ( QDoubleSpinBox *pBox : { m_pScaleX, m_pScaleY, m_pScaleZ } )
			connect( pBox, &QDoubleSpinBox::valueChanged, this, &CMapPropperPanel::StorePreferences );
	}
	m_pMass = line( QStringLiteral( "propperMass" ), QStringLiteral( "$automass" ) );
	row( tr( "Mass" ), m_pMass, tr( "The model's mass in kilograms; blank: studiomdl works it out ($automass)" ) );
	m_pSmoothAngle = new QDoubleSpinBox;
	m_pSmoothAngle->setObjectName( QStringLiteral( "propperSmoothAngle" ) );
	m_pSmoothAngle->setRange( 0.0, 180.0 );
	m_pSmoothAngle->setDecimals( 1 );
	m_pSmoothAngle->setSuffix( QStringLiteral( "°" ) );
	connect( m_pSmoothAngle, &QDoubleSpinBox::valueChanged, this, &CMapPropperPanel::StorePreferences );
	row( tr( "Smoothing" ), m_pSmoothAngle, tr( "Faces meeting at less than this angle are shaded smooth across their edge (as vrad's -smooth); 0: all flat" ) );
	pLayout->addLayout( pGrid );

	auto *pChecks = new QGridLayout;
	const auto check = [ this ]( const QString &szText, const QString &szObjectName, const QString &szTip ) {
		auto *pCheck = new QCheckBox( szText );
		pCheck->setObjectName( szObjectName );
		pCheck->setToolTip( szTip );
		connect( pCheck, &QCheckBox::toggled, this, &CMapPropperPanel::StorePreferences );
		return pCheck;
	};
	m_pRelocate = check( tr( "Relocate materials" ), QStringLiteral( "propperRelocate" ), tr( "Converted materials are written under the material path, leaving the brushes' own as they are" ) );
	m_pRenameShaders = check( tr( "Rename shaders" ), QStringLiteral( "propperRenameShaders" ), tr( "LightmappedGeneric, WorldVertexTransition and Water become VertexLitGeneric, which models need" ) );
	m_pStripBumpmap = check( tr( "No $bumpmap/$phong" ), QStringLiteral( "propperStripBumpmap" ), tr( "Remove $bumpmap and $phong: without them a prop_static can be lit per vertex" ) );
	m_pConcave = check( tr( "$concave collision" ), QStringLiteral( "propperConcave" ), tr( "Each brush its own convex piece; off, studiomdl wraps the whole model in one" ) );
	m_pRemove2D = check( tr( "$remove2d" ), QStringLiteral( "propperRemove2D" ), tr( "Remove bad collision faces: tiny and thin faces left out of the collision model" ) );
	m_pSkipNodraw = check( tr( "Skip nodraw faces" ), QStringLiteral( "propperSkipNodraw" ), tr( "tools/toolsnodraw faces aren't drawn (they still collide)" ) );
	m_pCreateEntity = check( tr( "Create entity" ), QStringLiteral( "propperCreateEntity" ), tr( "After compiling, an entity with the model is put where the selection was" ) );
	m_pMoveVisgroup = check( tr( "Hide in 'Propper'" ), QStringLiteral( "propperMoveVisgroup" ), tr( "After compiling, the selection is kept in the hidden Propper visgroup, to get it back from" ) );
	m_pCastTextureShadows = check( tr( "$casttextureshadows" ), QStringLiteral( "propperCastTextureShadows" ), tr( "vrad's -textureshadows sees through the model's translucent textures without lights.rad" ) );
	const QList<QCheckBox *> checks{ m_pRelocate, m_pRenameShaders, m_pStripBumpmap, m_pConcave, m_pRemove2D, m_pSkipNodraw, m_pCreateEntity, m_pMoveVisgroup, m_pCastTextureShadows };
	for ( int i = 0; i < checks.size(); i++ )
		pChecks->addWidget( checks[ i ], i / 2, i % 2, Qt::AlignLeft );
	pLayout->addLayout( pChecks );

	m_pSummary = new QLabel;
	m_pSummary->setObjectName( QStringLiteral( "propperSummary" ) );
	m_pSummary->setWordWrap( true );
	pLayout->addWidget( m_pSummary );

	auto *pButtons = new QHBoxLayout;
	m_pBuildCompile = new QPushButton( tr( "Build + Compile" ) );
	m_pBuildCompile->setObjectName( QStringLiteral( "propperBuildCompile" ) );
	m_pBuildCompile->setToolTip( tr( "Write the model's sources, compile them and put the model in the selection's place" ) );
	m_pBuildOnly = new QPushButton( tr( "Build Only" ) );
	m_pBuildOnly->setObjectName( QStringLiteral( "propperBuildOnly" ) );
	m_pBuildOnly->setToolTip( tr( "Write the QC, SMDs and materials, to edit before compiling" ) );
	m_pCompileOnly = new QPushButton( tr( "Compile Only" ) );
	m_pCompileOnly->setObjectName( QStringLiteral( "propperCompileOnly" ) );
	m_pCompileOnly->setToolTip( tr( "Compile the QCs already written and put the model in the selection's place" ) );
	pButtons->addWidget( m_pBuildCompile );
	pButtons->addWidget( m_pBuildOnly );
	pButtons->addWidget( m_pCompileOnly );
	pLayout->addLayout( pButtons );

	m_pLog = new QPlainTextEdit;
	m_pLog->setObjectName( QStringLiteral( "propperLog" ) );
	m_pLog->setReadOnly( true );
	m_pLog->setMaximumBlockCount( 5000 );
	m_pLog->setMinimumHeight( 80 );
	m_pLog->setVisible( false );
	pLayout->addWidget( m_pLog, 1 );
	pLayout->addStretch( 0 );

	connect( m_pBuildCompile, &QPushButton::clicked, this, &CMapPropperPanel::BuildAndCompile );
	connect( m_pBuildOnly, &QPushButton::clicked, this, &CMapPropperPanel::Build );
	connect( m_pCompileOnly, &QPushButton::clicked, this, &CMapPropperPanel::Compile );
	connect( m_pExplore, &QPushButton::clicked, this, &CMapPropperPanel::Explore );
	connect( &m_Runner, &CSourceToolRunner::Output, this, [ this ]( const QString &szText ) { Log( szText.trimmed() ); } );
	connect( &m_Runner, &CSourceToolRunner::Finished, this, [ this ]( bool bSuccess ) {
		if ( !bSuccess )
		{
			m_Queue.clear();
			m_Compiling.reset();
			Log( tr( "studiomdl failed: the selection stays as it was" ) );
			SetBusy( false );
			emit CompileFinished( false );
			return;
		}
		CompileNext();
	} );
	connect( &m_Editor.GetDocument(), &CMapDocument::SelectionChanged, this, &CMapPropperPanel::UpdateSummary );
	connect( &CPreferences::Instance(), &CPreferences::MapPreferencesChanged, this, &CMapPropperPanel::LoadPreferences );
	LoadPreferences();
	UpdateSummary();
}

//-----------------------------------------------------------------------------
// Purpose: A compile under way is stopped with the panel.
//-----------------------------------------------------------------------------
CMapPropperPanel::~CMapPropperPanel()
{
	m_Queue.clear();
	m_Runner.Cancel();
}

//-----------------------------------------------------------------------------
// Purpose: The fields from the map preferences.
//-----------------------------------------------------------------------------
void CMapPropperPanel::LoadPreferences()
{
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	m_bLoading = true;
	m_pModelName->setText( preferences.m_szPropperModelName );
	m_pSuffix->setChecked( preferences.m_bPropperSuffix );
	m_pSourcePath->setText( preferences.m_szPropperSourcePath );
	m_pMaterialPath->setText( preferences.m_szPropperMaterialPath );
	m_pPhysMesh->setText( preferences.m_szPropperPhysMesh );
	m_pClass->setText( preferences.m_szPropperClass );
	m_pSurfaceprop->setText( preferences.m_szPropperSurfaceprop );
	m_pScaleX->setValue( preferences.m_flPropperScaleX );
	m_pScaleY->setValue( preferences.m_flPropperScaleY );
	m_pScaleZ->setValue( preferences.m_flPropperScaleZ );
	m_pMass->setText( preferences.m_szPropperMass );
	m_pSmoothAngle->setValue( preferences.m_flPropperSmoothAngle );
	m_pRelocate->setChecked( preferences.m_bPropperRelocate );
	m_pRenameShaders->setChecked( preferences.m_bPropperRenameShaders );
	m_pStripBumpmap->setChecked( preferences.m_bPropperStripBumpmap );
	m_pConcave->setChecked( preferences.m_bPropperConcave );
	m_pRemove2D->setChecked( preferences.m_bPropperRemove2D );
	m_pSkipNodraw->setChecked( preferences.m_bPropperSkipNodraw );
	m_pCreateEntity->setChecked( preferences.m_bPropperCreateEntity );
	m_pMoveVisgroup->setChecked( preferences.m_bPropperMoveVisgroup );
	m_pCastTextureShadows->setChecked( preferences.m_bPropperCastTextureShadows );
	m_bLoading = false;
}

//-----------------------------------------------------------------------------
// Purpose: The fields kept in the map preferences, for the next map and run.
//-----------------------------------------------------------------------------
void CMapPropperPanel::StorePreferences()
{
	if ( m_bLoading )
		return;
	MapPreferences_t preferences = CPreferences::Instance().GetMapPreferences();
	preferences.m_szPropperModelName = m_pModelName->text();
	preferences.m_bPropperSuffix = m_pSuffix->isChecked();
	preferences.m_szPropperSourcePath = m_pSourcePath->text();
	preferences.m_szPropperMaterialPath = m_pMaterialPath->text();
	preferences.m_szPropperPhysMesh = m_pPhysMesh->text();
	preferences.m_szPropperClass = m_pClass->text();
	preferences.m_szPropperSurfaceprop = m_pSurfaceprop->text();
	preferences.m_flPropperScaleX = m_pScaleX->value();
	preferences.m_flPropperScaleY = m_pScaleY->value();
	preferences.m_flPropperScaleZ = m_pScaleZ->value();
	preferences.m_szPropperMass = m_pMass->text();
	preferences.m_flPropperSmoothAngle = m_pSmoothAngle->value();
	preferences.m_bPropperRelocate = m_pRelocate->isChecked();
	preferences.m_bPropperRenameShaders = m_pRenameShaders->isChecked();
	preferences.m_bPropperStripBumpmap = m_pStripBumpmap->isChecked();
	preferences.m_bPropperConcave = m_pConcave->isChecked();
	preferences.m_bPropperRemove2D = m_pRemove2D->isChecked();
	preferences.m_bPropperSkipNodraw = m_pSkipNodraw->isChecked();
	preferences.m_bPropperCreateEntity = m_pCreateEntity->isChecked();
	preferences.m_bPropperMoveVisgroup = m_pMoveVisgroup->isChecked();
	preferences.m_bPropperCastTextureShadows = m_pCastTextureShadows->isChecked();
	m_bLoading = true; // the change comes back as MapPreferencesChanged
	CPreferences::Instance().SetMapPreferences( preferences );
	m_bLoading = false;
}

//-----------------------------------------------------------------------------
// Purpose: The options as the fields have them.
//-----------------------------------------------------------------------------
vt::map::PropperOptions_t CMapPropperPanel::GetOptions() const
{
	vt::map::PropperOptions_t options;
	options.m_szModelName = m_pModelName->text().trimmed().toStdString();
	options.m_szMaterialPath = m_pMaterialPath->text().trimmed().toStdString();
	options.m_szPhysMeshName = m_pPhysMesh->text().trimmed().toStdString();
	options.m_szEntityClass = m_pClass->text().trimmed().toStdString();
	options.m_szSurfaceprop = m_pSurfaceprop->text().trimmed().toStdString();
	options.m_szMass = m_pMass->text().trimmed().toStdString();
	options.m_Scale = { m_pScaleX->value(), m_pScaleY->value(), m_pScaleZ->value() };
	options.m_flSmoothAngle = m_pSmoothAngle->value();
	options.m_bSuffixConflictingName = m_pSuffix->isChecked();
	options.m_bRelocateMaterials = m_pRelocate->isChecked();
	options.m_bRenameShaders = m_pRenameShaders->isChecked();
	options.m_bStripBumpmap = m_pStripBumpmap->isChecked();
	options.m_bSkipNodraw = m_pSkipNodraw->isChecked();
	options.m_bConcave = m_pConcave->isChecked();
	options.m_bRemove2D = m_pRemove2D->isChecked();
	options.m_bCastTextureShadows = m_pCastTextureShadows->isChecked();
	return options;
}

//-----------------------------------------------------------------------------
// Purpose: The map's name: its file's, without the extension ("untitled" before it has one).
//-----------------------------------------------------------------------------
QString CMapPropperPanel::GetMapName() const
{
	const QString szName = QFileInfo( m_Editor.GetPath() ).completeBaseName();
	return szName.isEmpty() ? QStringLiteral( "untitled" ) : szName;
}

//-----------------------------------------------------------------------------
// Purpose: The source folder, made absolute under the game folder.
//-----------------------------------------------------------------------------
QString CMapPropperPanel::GetSourceFolder() const
{
	const QString szPath = QString::fromStdString( vt::map::PropperPath( m_pSourcePath->text().trimmed().toStdString(), GetMapName().toStdString() ) );
	if ( QDir::isAbsolutePath( szPath ) )
		return QDir::cleanPath( szPath );
	const auto &game = m_Editor.GetDocument().GetGame();
	if ( !game )
		return {};
	return QDir::cleanPath( QDir( QString::fromStdString( vt::vfs::ToUtf8( game->m_GameDir ) ) ).filePath( szPath ) );
}

//-----------------------------------------------------------------------------
// Purpose: The game's files, mounted once per game.
//-----------------------------------------------------------------------------
std::shared_ptr<const vt::vfs::CFileSystem> CMapPropperPanel::GetFiles()
{
	const auto &game = m_Editor.GetDocument().GetGame();
	if ( !game )
		return nullptr;
	const QString szFor = QString::fromStdString( vt::vfs::ToUtf8( game->m_File ) );
	if ( !m_pFiles || m_szFilesFor != szFor )
	{
		auto pFiles = std::make_shared<vt::vfs::CFileSystem>();
		pFiles->Mount( *game );
		m_pFiles = std::move( pFiles );
		m_szFilesFor = szFor;
	}
	return m_pFiles;
}

//-----------------------------------------------------------------------------
// Purpose: How many models the selection makes.
//-----------------------------------------------------------------------------
void CMapPropperPanel::UpdateSummary()
{
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	const std::size_t nModels = pScene ? vt::map::PropperGroups( *pScene, m_Editor.GetDocument().GetSelection() ).size() : 0;
	if ( nModels == 0 )
		m_pSummary->setText( tr( "No selected brushes or models to convert" ) );
	else if ( nModels == 1 )
		m_pSummary->setText( tr( "The selection makes one model" ) );
	else
		m_pSummary->setText( tr( "Mass conversion: the selection makes %1 models, one per group, entity or lone brush (numbered _0, _1…)" ).arg( nModels ) );
	const bool bBusy = IsCompiling();
	m_pBuildCompile->setEnabled( nModels > 0 && !bBusy );
	m_pBuildOnly->setEnabled( nModels > 0 && !bBusy );
	m_pCompileOnly->setEnabled( nModels > 0 && !bBusy );
}

//-----------------------------------------------------------------------------
// Purpose: The selection's build; with bSuffix, names already in the game are numbered past.
//-----------------------------------------------------------------------------
std::optional<vt::map::PropperBuild_t> CMapPropperPanel::MakeBuild( bool bSuffix )
{
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	const auto &game = m_Editor.GetDocument().GetGame();
	if ( !pScene || !game )
	{
		Log( tr( "Propper needs a game: set one in Preferences > Maps" ) );
		return std::nullopt;
	}
	const std::shared_ptr<const vt::vfs::CFileSystem> pFiles = GetFiles();
	const vt::map::PropperReader_t read = [ pFiles ]( std::string_view szPath ) { return pFiles->Read( szPath ); };
	std::function<bool( std::string_view )> exists;
	if ( bSuffix )
		exists = [ pFiles ]( std::string_view szName ) { return pFiles->Resolve( "models/" + std::string{ szName } + ".mdl" ) != nullptr; };
	vt::map::PropperBuild_t build = vt::map::BuildPropper( *pScene, m_Editor.GetDocument().GetSelection(), GetOptions(), GetMapName().toStdString(), read, exists );
	for ( const std::string &szNote : build.m_Notes )
		Log( QString::fromStdString( szNote ) );
	if ( !build.m_szError.empty() )
	{
		Log( QString::fromStdString( build.m_szError ) );
		return std::nullopt;
	}
	return build;
}

//-----------------------------------------------------------------------------
// Purpose: Writes the selection's sources and converted materials.
//-----------------------------------------------------------------------------
bool CMapPropperPanel::Build()
{
	if ( IsCompiling() )
		return false;
	m_pLog->clear();
	std::optional<vt::map::PropperBuild_t> build = MakeBuild( m_pSuffix->isChecked() );
	if ( !build )
		return false;
	const QString szSources = GetSourceFolder();
	const QString szGame = QString::fromStdString( vt::vfs::ToUtf8( m_Editor.GetDocument().GetGame()->m_GameDir ) );
	for ( const auto &[ szName, szText ] : build->m_SourceFiles )
	{
		const QString szPath = QDir( szSources ).filePath( QString::fromStdString( szName ) );
		if ( !WriteFile( szPath, szText ) )
		{
			Log( tr( "Couldn't write %1" ).arg( szPath ) );
			return false;
		}
	}
	for ( const auto &[ szName, szText ] : build->m_GameFiles )
	{
		const QString szPath = QDir( szGame ).filePath( QString::fromStdString( szName ) );
		if ( !WriteFile( szPath, szText ) )
		{
			Log( tr( "Couldn't write %1" ).arg( szPath ) );
			return false;
		}
	}
	for ( const vt::map::PropperModel_t &model : build->m_Models )
		Log( tr( "Built models/%1.mdl: %2 triangles, %3 collision pieces" ).arg( QString::fromStdString( model.m_szName ) ).arg( model.m_nTriangles ).arg( model.m_nPieces ) );
	Log( tr( "Sources in %1" ).arg( szSources ) );
	m_LastBuild = std::move( build );
	m_LastSelection = m_Editor.GetDocument().GetSelection();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Compiles the last build's QCs (or those the selection would have) one after another.
//-----------------------------------------------------------------------------
bool CMapPropperPanel::Compile()
{
	if ( IsCompiling() )
		return false;
	const auto &game = m_Editor.GetDocument().GetGame();
	if ( !game )
	{
		Log( tr( "Propper needs a game: set one in Preferences > Maps" ) );
		return false;
	}
	if ( m_LastBuild && m_LastSelection == m_Editor.GetDocument().GetSelection() )
		m_Compiling = m_LastBuild;
	else
		m_Compiling = MakeBuild( false ); // the names Build gave, which the files already have
	if ( !m_Compiling )
		return false;
	m_szCompiler = FindSourceTool( SourceTool_t::SOURCE_TOOL_STUDIOMDL, *game, CPreferences::Instance().GetSourceToolPath( SourceTool_t::SOURCE_TOOL_STUDIOMDL ) );
	if ( m_szCompiler.isEmpty() || !QFileInfo( m_szCompiler ).isExecutable() )
	{
		Log( tr( "No studiomdl found: set it in Preferences > Source Tools" ) );
		m_Compiling.reset();
		return false;
	}
	m_szGameDir = QString::fromStdString( vt::vfs::ToUtf8( game->m_GameDir ) );
	m_Queue.clear();
	const QString szSources = GetSourceFolder();
	for ( const vt::map::PropperModel_t &model : m_Compiling->m_Models )
	{
		const QString szQc = QDir( szSources ).filePath( QString::fromStdString( model.m_szQc ) );
		if ( !QFileInfo::exists( szQc ) )
		{
			Log( tr( "%1 isn't there: Build first" ).arg( szQc ) );
			m_Compiling.reset();
			return false;
		}
		m_Queue << szQc;
	}
	m_pLog->setVisible( true );
	SetBusy( true );
	CompileNext();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Build, then Compile when it wrote everything.
//-----------------------------------------------------------------------------
bool CMapPropperPanel::BuildAndCompile()
{
	return Build() && Compile();
}

//-----------------------------------------------------------------------------
// Purpose: The next QC to studiomdl; with none left, the selection replaced.
//-----------------------------------------------------------------------------
void CMapPropperPanel::CompileNext()
{
	if ( m_Queue.isEmpty() )
	{
		Log( tr( "Compiled." ) );
		ReplaceSelection();
		m_Compiling.reset();
		SetBusy( false );
		emit CompileFinished( true );
		return;
	}
	const QString szQc = m_Queue.takeFirst();
	Log( tr( "Compiling %1" ).arg( QFileInfo( szQc ).fileName() ) );
	if ( !m_Runner.Start( m_szCompiler, { QStringLiteral( "-nop4" ), QStringLiteral( "-game" ), m_szGameDir, szQc }, QFileInfo( szQc ).absolutePath(), m_szGameDir ) )
	{
		m_Queue.clear();
		m_Compiling.reset();
		Log( tr( "studiomdl couldn't be started" ) );
		SetBusy( false );
		emit CompileFinished( false );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The compiled models put in the selection's place, and the selection kept in the
//          hidden Propper visgroup: one step to undo.
//-----------------------------------------------------------------------------
void CMapPropperPanel::ReplaceSelection()
{
	CMapDocument &document = m_Editor.GetDocument();
	const vt::map::CScene *pScene = document.GetScene();
	if ( !pScene || !m_Compiling || document.IsReadOnly() )
		return;
	std::vector<std::uint32_t> objects;
	for ( const vt::map::PropperModel_t &model : m_Compiling->m_Models )
		objects.insert( objects.end(), model.m_Objects.begin(), model.m_Objects.end() );
	std::erase_if( objects, [ pScene ]( std::uint32_t nObject ) { return nObject >= pScene->GetObjectCount() || pScene->IsDeleted( nObject ); } );
	if ( !m_pCreateEntity->isChecked() && !m_pMoveVisgroup->isChecked() )
		return;
	// The new models are in the game now: what reads them must see the files.
	m_pFiles.reset();

	QUndoStack *pUndo = document.GetUndoStack();
	pUndo->beginMacro( tr( "Propper" ) );
	std::optional<std::vector<std::uint32_t>> selectAfter;
	if ( m_pCreateEntity->isChecked() )
	{
		std::vector<vt::map::Entity_t> entities;
		for ( const vt::map::PropperModel_t &model : m_Compiling->m_Models )
			entities.push_back( vt::map::MakePropperEntity( pScene->m_Map, pScene->m_pFgd.get(), model, m_pClass->text().trimmed().toStdString() ) );
		std::vector<std::uint32_t> added;
		vt::map::MapEdit_t edit = vt::map::AddObjects( *pScene, {}, std::move( entities ), &added );
		document.Edit( std::move( edit ), tr( "Propper" ), added );
		selectAfter = added;
	}
	int nVisgroup = 0;
	if ( m_pMoveVisgroup->isChecked() && !objects.empty() )
	{
		pScene = document.GetScene();
		const std::string szName = "Propper";
		const auto found = std::ranges::find_if( pScene->m_Map.m_Visgroups, [ & ]( const vt::map::Visgroup_t &group ) { return group.m_szName == szName; } );
		vt::map::MapEdit_t edit;
		if ( found != pScene->m_Map.m_Visgroups.end() )
		{
			nVisgroup = found->m_nId;
			edit = vt::map::JoinVisgroup( *pScene, objects, nVisgroup );
		}
		else
		{
			edit = vt::map::NewVisgroup( *pScene, szName, objects, &nVisgroup );
		}
		// Hidden in their own notes too, so they stay hidden in the saved map, as Hammer++ leaves them.
		for ( auto &[ nSolid, solid ] : edit.m_Solids )
			solid.m_Editor.m_bVisgroupShown = false;
		for ( auto &[ nEntity, entity ] : edit.m_Entities )
			entity.m_Editor.m_bVisgroupShown = false;
		if ( !edit.IsEmpty() )
			document.Edit( std::move( edit ), tr( "Propper" ), selectAfter );
	}
	pUndo->endMacro();
	if ( nVisgroup != 0 )
		document.SetVisgroupShown( nVisgroup, false );
}

//-----------------------------------------------------------------------------
// Purpose: A line in the log, which shows from then on.
//-----------------------------------------------------------------------------
void CMapPropperPanel::Log( const QString &szText )
{
	if ( szText.isEmpty() )
		return;
	m_pLog->setVisible( true );
	m_pLog->appendPlainText( szText );
}

//-----------------------------------------------------------------------------
// Purpose: The log as it stands, for tests.
//-----------------------------------------------------------------------------
QString CMapPropperPanel::GetLog() const
{
	return m_pLog->toPlainText();
}

//-----------------------------------------------------------------------------
// Purpose: The buttons off while studiomdl runs.
//-----------------------------------------------------------------------------
void CMapPropperPanel::SetBusy( bool bBusy )
{
	m_pBuildCompile->setEnabled( !bBusy );
	m_pBuildOnly->setEnabled( !bBusy );
	m_pCompileOnly->setEnabled( !bBusy );
	if ( !bBusy )
		UpdateSummary();
}

//-----------------------------------------------------------------------------
// Purpose: The source folder in the desktop's file manager (made first, so there is one).
//-----------------------------------------------------------------------------
void CMapPropperPanel::Explore()
{
	const QString szFolder = GetSourceFolder();
	if ( szFolder.isEmpty() )
	{
		Log( tr( "Propper needs a game: set one in Preferences > Maps" ) );
		return;
	}
	QDir().mkpath( szFolder );
	QDesktopServices::openUrl( QUrl::fromLocalFile( szFolder ) );
}
