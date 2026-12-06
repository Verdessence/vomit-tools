//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See PreferencesDialog.h.
//
//===========================================================================//
#include "PreferencesDialog.h"

#include <cmath>
#include <utility>
#include <vector>

#include <QButtonGroup>
#include <QColorDialog>
#include <QScrollArea>
#include <QTabWidget>
#include <QCheckBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QStandardItemModel>
#include <QStyleFactory>
#include <QMessageBox>
#include <QFile>
#include <QPushButton>
#include <QDesktopServices>
#include <QDir>
#include <QGroupBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QRadioButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "CodeEdit.h"
#include "DebugLog.h"
#include "FileActions.h"
#include "FileDialogs.h"
#include "Graphics.h"
#include "HammerSetupPage.h"
#include "InterfaceMode.h"
#include "Preferences.h"
#include "SourceTools.h"
#include <QLineEdit>

#include "map/MapKeysPage.h"
#include <QFileInfo>

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A line under a setting saying what it does.
//-----------------------------------------------------------------------------
QLabel *Hint( const QString &szText )
{
	auto *pLabel = new QLabel( szText );
	pLabel->setWordWrap( true );
	pLabel->setForegroundRole( QPalette::PlaceholderText );
	return pLabel;
}

//-----------------------------------------------------------------------------
// Purpose: A page's layout: its settings from the top, the rest left empty.
//-----------------------------------------------------------------------------
QVBoxLayout *PageLayout( QWidget *pPage )
{
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->setContentsMargins( 12, 0, 0, 0 );
	return pLayout;
}

//-----------------------------------------------------------------------------
// Purpose: Keeps long settings pages usable when the window or screen is short.
//-----------------------------------------------------------------------------
QWidget *Scrollable( QWidget *pPage )
{
	auto *pScroll = new QScrollArea;
	pScroll->setWidgetResizable( true );
	pScroll->setFrameShape( QFrame::NoFrame );
	pScroll->setWidget( pPage );
	return pScroll;
}

//-----------------------------------------------------------------------------
// Purpose: A scrollable section within a preferences page.
//-----------------------------------------------------------------------------
QVBoxLayout *Section( QTabWidget *pTabs, const QString &szTitle, int nIndex = -1 )
{
	auto *pInside = new QWidget;
	pTabs->insertTab( nIndex, Scrollable( pInside ), szTitle );
	auto *pLayout = new QVBoxLayout( pInside );
	pLayout->setContentsMargins( 8, 8, 8, 8 );
	return pLayout;
}

//-----------------------------------------------------------------------------
// Purpose: Pages a local build adds.
//-----------------------------------------------------------------------------
std::vector<std::pair<QString, std::function<QWidget *()>>> &LocalPages()
{
	static std::vector<std::pair<QString, std::function<QWidget *()>>> pages;
	return pages;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CPreferencesDialog::CPreferencesDialog( QWidget *pParent )
	: QDialog( pParent )
{
	setObjectName( QStringLiteral( "preferences" ) );
	setWindowTitle( tr( "Preferences" ) );
	m_pPages = new QListWidget;
	m_pPages->setObjectName( QStringLiteral( "preferencesPages" ) );
	m_pPages->setMaximumWidth( 160 );
	m_pStack = new QStackedWidget;
	connect( m_pPages, &QListWidget::currentRowChanged, m_pStack, &QStackedWidget::setCurrentIndex );

	m_pInterfaceTabs = new QTabWidget;
	m_pInterfaceTabs->setObjectName( QStringLiteral( "preferencesInterfaceTabs" ) );
	m_pInterfaceTabs->addTab( Scrollable( BuildInterfacePage() ), tr( "General" ) );
	m_pInterfaceTabs->addTab( Scrollable( BuildTextEditorPage() ), tr( "Text Editor" ) );
	m_pGraphicsTabs = new QTabWidget;
	m_pGraphicsTabs->setObjectName( QStringLiteral( "preferencesGraphicsTabs" ) );
	m_pGraphicsTabs->addTab( Scrollable( BuildGraphicsPage() ), tr( "General" ) );
	m_pMapTabs = new QTabWidget;
	m_pMapTabs->setObjectName( QStringLiteral( "preferencesMapTabs" ) );
	// Maps > General holds it; it outlives the page being built again, and with it the game
	// and edits not saved yet.
	m_pHammer = new CHammerSetupPage( this );
	BuildMapSections();
	AddPage( tr( "Interface" ), m_pInterfaceTabs );
	AddPage( tr( "Graphics" ), m_pGraphicsTabs );
	AddPage( tr( "Materials" ), Scrollable( BuildMaterialsPage() ) );
	AddPage( tr( "Maps" ), BuildMapsPage() );
	m_pKeys = new CMapKeysPage;
	m_pKeys->SetStage( [ this ]( std::function<void()> pfnApply ) { Stage( QStringLiteral( "keys" ), std::move( pfnApply ) ); } );
	AddPage( tr( "Keybinds" ), m_pKeys );
	AddPage( tr( "Advanced" ), BuildAdvancedPage() );
	for ( const auto &[ szTitle, pfnMake ] : LocalPages() )
	{
		if ( QWidget *pPage = pfnMake() )
		{
			AddPage( szTitle, pPage );
		}
	}
	m_pPages->setCurrentRow( 0 );

	// Nothing takes effect until Apply (or OK, which closes too); Cancel or closing the window
	// drops what wasn't applied.
	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel );
	pButtons->setObjectName( QStringLiteral( "preferencesButtons" ) );
	connect( pButtons, &QDialogButtonBox::accepted, this, [ this ] {
		if ( Apply() )
			accept();
	} );
	connect( pButtons->button( QDialogButtonBox::Apply ), &QPushButton::clicked, this, &CPreferencesDialog::Apply );
	connect( pButtons, &QDialogButtonBox::rejected, this, &QDialog::reject );
	auto *pColumns = new QHBoxLayout;
	pColumns->addWidget( m_pPages );
	pColumns->addWidget( m_pStack, 1 );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->addLayout( pColumns, 1 );
	pLayout->addWidget( pButtons );
	resize( 620, 380 );
}

//-----------------------------------------------------------------------------
// Purpose: A change with a key replaces the one waiting with the same key, keeping its place;
//          one without (or with a new key) goes last.
//-----------------------------------------------------------------------------
void CPreferencesDialog::Stage( const QString &szKey, std::function<void()> pfnApply )
{
	if ( !szKey.isEmpty() )
	{
		for ( auto &[ szWaiting, pfnWaiting ] : m_Staged )
		{
			if ( szWaiting == szKey )
			{
				pfnWaiting = std::move( pfnApply );
				return;
			}
		}
	}
	m_Staged.emplace_back( szKey, std::move( pfnApply ) );
}

//-----------------------------------------------------------------------------
// Purpose: The waiting changes in the order they were made, then the Hammer section's entry.
//-----------------------------------------------------------------------------
bool CPreferencesDialog::Apply()
{
	std::vector<std::pair<QString, std::function<void()>>> staged;
	staged.swap( m_Staged );
	for ( const auto &[ szKey, pfnApply ] : staged )
		pfnApply();
	m_nMapEdits = 0;
	if ( m_pHammer->IsModified() )
	{
		QString szError;
		if ( !m_pHammer->Save( &szError ) )
		{
			QMessageBox::warning( this, windowTitle(), szError );
			return false;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CPreferencesDialog::HasChanges() const
{
	return !m_Staged.empty() || m_pHammer->IsModified();
}

//-----------------------------------------------------------------------------
// Purpose: What wasn't applied is dropped; the window shows the settings as they are when it
//          is made again (MainWindow makes it again after a Cancel).
//-----------------------------------------------------------------------------
void CPreferencesDialog::reject()
{
	m_Staged.clear();
	m_nMapEdits = 0;
	QDialog::reject();
}

//-----------------------------------------------------------------------------
// Purpose: Adds a page to Preferences from code a local build brings in.
//-----------------------------------------------------------------------------
void AddLocalPreferencesPage( const QString &szTitle, std::function<QWidget *()> pfnMake )
{
	LocalPages().emplace_back( szTitle, std::move( pfnMake ) );
}

//-----------------------------------------------------------------------------
// Purpose: Turns to a page by its title.
//-----------------------------------------------------------------------------
void CPreferencesDialog::ShowPage( const QString &szTitle )
{
	for ( int i = 0; i < m_pPages->count(); i++ )
	{
		if ( m_pPages->item( i )->text() == szTitle )
		{
			m_pPages->setCurrentRow( i );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CPreferencesDialog::AddPage( const QString &szTitle, QWidget *pPage )
{
	m_pPages->addItem( szTitle );
	m_pStack->addWidget( pPage );
}

//-----------------------------------------------------------------------------
// Purpose: The simple or regular interface.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildInterfacePage()
{
	auto *pPage = new QWidget;
	auto *pSimple = new QCheckBox( tr( "Simple interface" ) );
	pSimple->setObjectName( QStringLiteral( "preferencesSimple" ) );
	pSimple->setChecked( CInterfaceMode::Instance().IsSimple() );
	connect( pSimple, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "Simple" ), [ bOn ] { CInterfaceMode::Instance().SetSimple( bOn ); } ); } );
	connect( &CInterfaceMode::Instance(), &CInterfaceMode::Changed, pSimple, &QCheckBox::setChecked );
	QVBoxLayout *pLayout = PageLayout( pPage );
	pLayout->addWidget( pSimple );
	pSimple->setToolTip( tr( "Use plain labels and hide advanced settings at their defaults." ) );
	auto *pScale = new QSpinBox;
	pScale->setObjectName( QStringLiteral( "preferencesUiScale" ) );
	pScale->setRange( 50, 400 );
	pScale->setSingleStep( 25 );
	pScale->setSuffix( QStringLiteral( "%" ) );
	pScale->setValue( static_cast<int>( std::lround( CPreferences::Instance().GetUiScale() * 100.0 ) ) );
	connect( pScale, &QSpinBox::valueChanged, this, [ this ]( int nPercent ) { Stage( QStringLiteral( "UiScale" ), [ nPercent ] { CPreferences::Instance().SetUiScale( nPercent / 100.0 ); } ); } );
	auto *pScaleRow = new QFormLayout;
	pScaleRow->setContentsMargins( 0, 0, 0, 0 );
	pScaleRow->addRow( tr( "UI scale" ), pScale );
	pLayout->addLayout( pScaleRow );
	pScale->setToolTip( tr( "Scales the interface on top of the desktop scale. Takes effect after restarting." ) );
	// The app's look: Qt's style (Windows, Breeze, Union first, then whatever else this system
	// has) and light or dark, each taking effect at once.
	auto *pStyle = new QComboBox;
	pStyle->setObjectName( QStringLiteral( "preferencesStyle" ) );
	const QString szDesktop = CPreferences::GetDesktopStyle();
	pStyle->addItem( szDesktop.isEmpty() ? tr( "Desktop's" ) : tr( "Desktop's (%1)" ).arg( szDesktop ), QString{} );
	const QStringList available = QStyleFactory::keys();
	const auto has = [ & ]( const QString &szName ) { return available.contains( szName, Qt::CaseInsensitive ); };
	QStringList listed;
	for ( const QString &szName : { QStringLiteral( "Windows" ), QStringLiteral( "Breeze" ), QStringLiteral( "Union" ) } )
	{
		pStyle->addItem( szName, szName );
		listed << szName;
		if ( !has( szName ) )
		{
			// Shown so the choice is known, but not offered on a system without it.
			auto *pModel = qobject_cast<QStandardItemModel *>( pStyle->model() );
			if ( pModel )
				pModel->item( pStyle->count() - 1 )->setEnabled( false );
			pStyle->setItemData( pStyle->count() - 1, tr( "Not installed on this system" ), Qt::ToolTipRole );
		}
	}
	pStyle->insertSeparator( pStyle->count() );
	for ( const QString &szName : available )
		if ( !listed.contains( szName, Qt::CaseInsensitive ) )
			pStyle->addItem( szName, szName );
	{
		const QString szCurrent = CPreferences::Instance().GetThemeStyle();
		int nAt = 0;
		for ( int i = 0; i < pStyle->count(); i++ )
			if ( !szCurrent.isEmpty() && pStyle->itemData( i ).toString().compare( szCurrent, Qt::CaseInsensitive ) == 0 )
				nAt = i;
		pStyle->setCurrentIndex( nAt );
	}
	connect( pStyle, &QComboBox::currentIndexChanged, this, [ this, pStyle ] { Stage( QStringLiteral( "ThemeStyle" ), [ pStyle ] { CPreferences::Instance().SetThemeStyle( pStyle->currentData().toString() ); } ); } );
	auto *pScheme = new QComboBox;
	pScheme->setObjectName( QStringLiteral( "preferencesColorScheme" ) );
	pScheme->addItem( tr( "System" ), static_cast<int>( ThemeScheme_t::THEME_SCHEME_SYSTEM ) );
	pScheme->addItem( tr( "Light" ), static_cast<int>( ThemeScheme_t::THEME_SCHEME_LIGHT ) );
	pScheme->addItem( tr( "Dark" ), static_cast<int>( ThemeScheme_t::THEME_SCHEME_DARK ) );
	pScheme->setCurrentIndex( pScheme->findData( static_cast<int>( CPreferences::Instance().GetThemeScheme() ) ) );
	connect( pScheme, &QComboBox::currentIndexChanged, this, [ this, pScheme ] { Stage( QStringLiteral( "ThemeScheme" ), [ pScheme ] { CPreferences::Instance().SetThemeScheme( static_cast<ThemeScheme_t>( pScheme->currentData().toInt() ) ); } ); } );
	auto *pOwn = new QCheckBox( tr( "Use the app's own colours, not the desktop's (qt6ct, KDE)" ) );
	pOwn->setObjectName( QStringLiteral( "preferencesOwnPalette" ) );
	pOwn->setChecked( CPreferences::Instance().IsThemeOwnPalette() );
	pOwn->setToolTip( tr( "A desktop that hands the app a palette of its own (qt6ct, KDE's colour schemes) keeps it whatever the colour scheme says; with this, Light and Dark are the app's own." ) );
	connect( pOwn, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "ThemeOwnPalette" ), [ bOn ] { CPreferences::Instance().SetThemeOwnPalette( bOn ); } ); } );
	auto *pAppearance = new QGroupBox( tr( "Appearance" ) );
	pAppearance->setObjectName( QStringLiteral( "preferencesAppearance" ) );
	auto *pAppearanceLayout = new QFormLayout( pAppearance );
	pAppearanceLayout->addRow( tr( "Application style" ), pStyle );
	pAppearanceLayout->addRow( tr( "Color scheme" ), pScheme );
	pAppearanceLayout->addRow( pOwn );
	pLayout->addWidget( pAppearance );
	auto *pSingle = new QCheckBox( tr( "Open files in the window already open" ) );
	pSingle->setObjectName( QStringLiteral( "preferencesSingleWindow" ) );
	pSingle->setChecked( CPreferences::Instance().IsSingleWindow() );
	connect( pSingle, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "SingleWindow" ), [ bOn ] { CPreferences::Instance().SetSingleWindow( bOn ); } ); } );
	pLayout->addWidget( pSingle );
	pSingle->setToolTip( tr( "Send files opened from outside the app to the running window. Takes effect after restarting." ) );
	auto *pManifest = new QCheckBox( tr( "Offer to add saved files to the game's manifest" ) );
	pManifest->setObjectName( QStringLiteral( "preferencesManifestReminder" ) );
	pManifest->setChecked( CPreferences::Instance().IsManifestReminder() );
	connect( pManifest, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "ManifestReminder" ), [ bOn ] { CPreferences::Instance().SetManifestReminder( bOn ); } ); } );
	pLayout->addWidget( pManifest );
	pManifest->setToolTip( tr( "Ask when a saved soundscape, soundscript or particle file is missing from its manifest." ) );
	auto *pReopen = new QCheckBox( tr( "Continue where you left off" ) );
	pReopen->setObjectName( QStringLiteral( "preferencesReopenSession" ) );
	pReopen->setChecked( CPreferences::Instance().IsReopenSession() );
	connect( pReopen, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "ReopenSession" ), [ bOn ] { CPreferences::Instance().SetReopenSession( bOn ); } ); } );
	pLayout->addWidget( pReopen );
	pReopen->setToolTip( tr( "Restore the last session when starting without files." ) );
	auto *pWindows = new QCheckBox( tr( "Each kind of editor in a window of its own" ) );
	pWindows->setObjectName( QStringLiteral( "preferencesEditorWindows" ) );
	pWindows->setChecked( CPreferences::Instance().IsEditorWindows() );
	connect( pWindows, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "EditorWindows" ), [ bOn ] { CPreferences::Instance().SetEditorWindows( bOn ); } ); } );
	pLayout->addWidget( pWindows );
	pWindows->setToolTip( tr( "Open each kind of editor in a separate window with its own tabs." ) );
	auto *pGroups = new QCheckBox( tr( "Tab groups" ) );
	pGroups->setObjectName( QStringLiteral( "preferencesTabGroups" ) );
	pGroups->setChecked( CPreferences::Instance().IsTabGroups() );
	connect( pGroups, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "TabGroups" ), [ bOn ] { CPreferences::Instance().SetTabGroups( bOn ); } ); } );
	pLayout->addWidget( pGroups );
	pGroups->setToolTip( tr( "Filter tabs by group from the header. Right-click an editor tab to move it." ) );
	auto *pAllGroups = new QCheckBox( tr( "Show every group, even with no tabs open" ) );
	pAllGroups->setObjectName( QStringLiteral( "preferencesAllTabGroups" ) );
	pAllGroups->setChecked( CPreferences::Instance().IsAllTabGroups() );
	pAllGroups->setEnabled( CPreferences::Instance().IsTabGroups() );
	connect( pAllGroups, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "AllTabGroups" ), [ bOn ] { CPreferences::Instance().SetAllTabGroups( bOn ); } ); } );
	connect( pGroups, &QCheckBox::toggled, pAllGroups, &QCheckBox::setEnabled );
	pLayout->addWidget( pAllGroups );

	// Discord's Rich Presence: off unless asked for; the file open is a second step, as it
	// says more about what the user is working on.
	auto *pDiscord = new QCheckBox( tr( "Show what I'm doing on Discord" ) );
	pDiscord->setObjectName( QStringLiteral( "preferencesDiscord" ) );
	pDiscord->setChecked( CPreferences::Instance().IsDiscordPresence() );
	pDiscord->setToolTip( tr( "Shows vomit-tools and how long it has been open on your Discord profile, through the Discord app running on this computer (Vesktop's arRPC too)." ) );
	connect( pDiscord, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "DiscordPresence" ), [ bOn ] { CPreferences::Instance().SetDiscordPresence( bOn ); } ); } );
	pLayout->addWidget( pDiscord );
	auto *pDiscordFile = new QCheckBox( tr( "With the file open and its editor's icon" ) );
	pDiscordFile->setObjectName( QStringLiteral( "preferencesDiscordFile" ) );
	pDiscordFile->setChecked( CPreferences::Instance().IsDiscordShowFile() );
	pDiscordFile->setEnabled( CPreferences::Instance().IsDiscordPresence() );
	pDiscordFile->setToolTip( tr( "Adds what you are doing and the tab's file (Mapping dr_dust.vmf), with the editor's logo in the corner." ) );
	connect( pDiscordFile, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "DiscordShowFile" ), [ bOn ] { CPreferences::Instance().SetDiscordShowFile( bOn ); } ); } );
	connect( pDiscord, &QCheckBox::toggled, pDiscordFile, &QCheckBox::setEnabled );
	auto *pDiscordFileRow = new QHBoxLayout;
	pDiscordFileRow->addSpacing( 20 ); // under the switch it depends on
	pDiscordFileRow->addWidget( pDiscordFile );
	pLayout->addLayout( pDiscordFileRow );

	auto *pFooter = new QComboBox;
	pFooter->setObjectName( QStringLiteral( "preferencesFooterInfo" ) );
	pFooter->addItem( tr( "Full details" ) );
	pFooter->addItem( tr( "Version only" ) );
	pFooter->addItem( tr( "Hidden" ) );
	pFooter->setCurrentIndex( static_cast<int>( CPreferences::Instance().GetFooterInfo() ) );
	connect( pFooter, &QComboBox::currentIndexChanged, this, [ this ]( int nIndex ) {
		if ( nIndex >= 0 )
			Stage( QStringLiteral( "FooterInfo" ), [ nIndex ] { CPreferences::Instance().SetFooterInfo( static_cast<FooterInfo_t>( nIndex ) ); } );
	} );
	connect( &CPreferences::Instance(), &CPreferences::FooterInfoChanged, pFooter, [ pFooter ]( FooterInfo_t nInfo ) {
		pFooter->setCurrentIndex( static_cast<int>( nInfo ) );
	} );
	auto *pFooterRow = new QFormLayout;
	pFooterRow->setFieldGrowthPolicy( QFormLayout::FieldsStayAtSizeHint );
	pFooterRow->addRow( tr( "Bottom-right info" ), pFooter );
	pLayout->addLayout( pFooterRow );
#ifdef VOMIT_TOOLS_PORTAL
	auto *pChooser = new QCheckBox( tr( "Use the desktop's file chooser" ) );
	pChooser->setObjectName( QStringLiteral( "preferencesDesktopFileChooser" ) );
	pChooser->setChecked( CPreferences::Instance().IsDesktopFileChooser() );
	connect( pChooser, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "DesktopFileChooser" ), [ bOn ] { CPreferences::Instance().SetDesktopFileChooser( bOn ); } ); } );
	pLayout->addWidget( pChooser );
	pChooser->setToolTip( tr( "Use the system file chooser through the desktop portal." ) );
#endif
	pLayout->addStretch();
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: What the previews draw with.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildGraphicsPage()
{
	auto *pPage = new QWidget;
	// Inline choices avoid reusing a popup whose Wayland blur effect can outlive its surface
	// with Kvantum and KWindowSystem versions before 6.32.
	auto *pApi = new QButtonGroup( pPage );
	pApi->setObjectName( QStringLiteral( "preferencesGraphics" ) );
	auto *pApis = new QVBoxLayout;
	pApis->setContentsMargins( 0, 0, 0, 0 );
	for ( GraphicsApi_t nApi : CGraphics::Choices() )
	{
		auto *pChoice = new QRadioButton( GraphicsApiName( nApi ) );
		pApi->addButton( pChoice, static_cast<int>( nApi ) );
		pApis->addWidget( pChoice );
	}
	QAbstractButton *pChosen = pApi->button( static_cast<int>( CPreferences::Instance().GetGraphicsApi() ) );
	( pChosen ? pChosen : pApi->buttons().front() )->setChecked( true );
	const CGraphics &graphics = CGraphics::Instance();
	QString szNow = tr( "Now: %1" ).arg( graphics.GetDescription() );
	if ( !graphics.GetProblem().isEmpty() )
	{
		szNow += u'\n' + tr( "Not used:\n%1" ).arg( graphics.GetProblem() );
	}
	auto *pNow = new QLabel( szNow );
	pNow->setObjectName( QStringLiteral( "preferencesGraphicsNow" ) );
	pNow->setWordWrap( true );
	pNow->setTextInteractionFlags( Qt::TextSelectableByMouse );
	auto *pRestart = Hint( tr( "Takes effect the next time vomit-tools starts." ) );
	pRestart->setVisible( false );
	connect( pApi, &QButtonGroup::idClicked, this, [ this, pRestart ]( int nApi ) {
		Stage( QStringLiteral( "GraphicsApi" ), [ nApi ] { CPreferences::Instance().SetGraphicsApi( static_cast<GraphicsApi_t>( nApi ) ); } );
		pRestart->setVisible( true );
	} );
	auto *pForm = new QFormLayout;
	pForm->setContentsMargins( 0, 0, 0, 0 );
	pForm->addRow( tr( "Graphics Backend" ), pApis );
	QVBoxLayout *pLayout = PageLayout( pPage );
	pLayout->addLayout( pForm );
	pLayout->addWidget( pNow );
	pLayout->addWidget( pRestart );
	auto *pParticles = new QGroupBox( tr( "Particles" ) );
	auto *pParticleLayout = new QVBoxLayout( pParticles );
	auto *pAll = new QCheckBox( tr( "Animate every system in the grid preview" ) );
	pAll->setObjectName( QStringLiteral( "preferencesGridAnimation" ) );
	pAll->setChecked( CPreferences::Instance().IsGridAnimatingAll() );
	connect( pAll, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "GridAnimatingAll" ), [ bOn ] { CPreferences::Instance().SetGridAnimatingAll( bOn ); } ); } );
	pParticleLayout->addWidget( pAll );
	pLayout->addWidget( pParticles );
	pLayout->addStretch();
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: The material editor: a list of parameters or the text.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildMaterialsPage()
{
	auto *pPage = new QWidget;
	auto *pVisual = new QRadioButton( tr( "Edit materials as a list of parameters" ) );
	pVisual->setObjectName( QStringLiteral( "preferencesMaterialVisual" ) );
	auto *pText = new QRadioButton( tr( "Edit materials as text" ) );
	pText->setObjectName( QStringLiteral( "preferencesMaterialText" ) );
	( CPreferences::Instance().IsMaterialVisual() ? pVisual : pText )->setChecked( true );
	connect( pVisual, &QRadioButton::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "MaterialVisual" ), [ bOn ] { CPreferences::Instance().SetMaterialVisual( bOn ); } ); } );
	connect( &CPreferences::Instance(), &CPreferences::MaterialEditingChanged, pPage, [ pVisual, pText ] {
		( CPreferences::Instance().IsMaterialVisual() ? pVisual : pText )->setChecked( true );
	} );
	auto *pLive = new QCheckBox( tr( "Redraw the preview at each edit in the list" ) );
	pLive->setObjectName( QStringLiteral( "preferencesMaterialLive" ) );
	pLive->setChecked( CPreferences::Instance().IsMaterialLive() );
	connect( pLive, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "MaterialLive" ), [ bOn ] { CPreferences::Instance().SetMaterialLive( bOn ); } ); } );
	connect( &CPreferences::Instance(), &CPreferences::MaterialEditingChanged, pLive, [ pLive ] { pLive->setChecked( CPreferences::Instance().IsMaterialLive() ); } );
	QVBoxLayout *pLayout = PageLayout( pPage );
	pLayout->addWidget( pVisual );
	pLayout->addWidget( pText );
	pLayout->addSpacing( 12 );
	pLayout->addWidget( pLive );
	pLayout->addStretch();
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: The text editors (Stripper configs, materials' text): colours, font, suggestions.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildTextEditorPage()
{
	auto *pPage = new QWidget;
	CPreferences &preferences = CPreferences::Instance();
	auto *pScheme = new QComboBox;
	pScheme->setObjectName( QStringLiteral( "preferencesCodeScheme" ) );
	for ( int i = 0; i < static_cast<int>( CodeScheme_t::CODE_SCHEME_COUNT ); i++ )
	{
		pScheme->addItem( CodeSchemeName( static_cast<CodeScheme_t>( i ) ) );
	}
	pScheme->setCurrentIndex( static_cast<int>( preferences.GetCodeScheme() ) );
	connect( pScheme, &QComboBox::currentIndexChanged, this, [ this ]( int nIndex ) { Stage( QStringLiteral( "CodeScheme" ), [ nIndex ] { CPreferences::Instance().SetCodeScheme( static_cast<CodeScheme_t>( nIndex ) ); } ); } );

	auto *pSystemFont = new QCheckBox( tr( "The system's fixed-width font" ) );
	pSystemFont->setObjectName( QStringLiteral( "preferencesCodeSystemFont" ) );
	auto *pFont = new QFontComboBox;
	pFont->setObjectName( QStringLiteral( "preferencesCodeFont" ) );
	pFont->setFontFilters( QFontComboBox::MonospacedFonts );
	pFont->setCurrentFont( preferences.GetCodeFont() );
	auto *pSize = new QSpinBox;
	pSize->setObjectName( QStringLiteral( "preferencesCodeFontSize" ) );
	pSize->setRange( 0, 72 );
	pSize->setSpecialValueText( tr( "System" ) );
	pSize->setSuffix( tr( " pt" ) );
	pSize->setValue( preferences.GetCodeFontSize() );
	pSystemFont->setChecked( preferences.GetCodeFontFamily().isEmpty() );
	pFont->setEnabled( !pSystemFont->isChecked() );
	const auto applyFont = [ this, pSystemFont, pFont, pSize ] {
		pFont->setEnabled( !pSystemFont->isChecked() );
		Stage( QStringLiteral( "CodeFont" ), [ szFamily = pSystemFont->isChecked() ? QString{} : pFont->currentFont().family(), nSize = pSize->value() ] { CPreferences::Instance().SetCodeFont( szFamily, nSize ); } );
	};
	connect( pSystemFont, &QCheckBox::toggled, this, applyFont );
	connect( pFont, &QFontComboBox::currentFontChanged, this, applyFont );
	connect( pSize, &QSpinBox::valueChanged, this, applyFont );
	auto *pFontRow = new QHBoxLayout;
	pFontRow->setContentsMargins( 0, 0, 0, 0 );
	pFontRow->addWidget( pFont, 1 );
	pFontRow->addWidget( pSize );

	auto *pForm = new QFormLayout;
	pForm->setContentsMargins( 0, 0, 0, 0 );
	pForm->addRow( tr( "Colours" ), pScheme );
	pForm->addRow( QString{}, pSystemFont );
	pForm->addRow( tr( "Font" ), pFontRow );

	auto *pCompletion = new QCheckBox( tr( "Suggest words as they're typed" ) );
	pCompletion->setObjectName( QStringLiteral( "preferencesCodeCompletion" ) );
	pCompletion->setChecked( preferences.IsCodeCompletion() );
	connect( pCompletion, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "CodeCompletion" ), [ bOn ] { CPreferences::Instance().SetCodeCompletion( bOn ); } ); } );

	QVBoxLayout *pLayout = PageLayout( pPage );
	pLayout->addLayout( pForm );
	pLayout->addSpacing( 12 );
	pLayout->addWidget( pCompletion );
	pLayout->addStretch();
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: Map settings shown alongside the other controls they affect.
//-----------------------------------------------------------------------------
void CPreferencesDialog::BuildMapSections()
{
	// As they will be once Apply is pressed, after a restore; else as they are.
	const MapPreferences_t &current = m_MapShown ? *m_MapShown : CPreferences::Instance().GetMapPreferences();
	// Each edit of the map's settings applies on its own, after those before it, so edits of
	// different settings in one Apply all count.
	auto change = [ this ]( auto pfnEdit ) {
		Stage( QStringLiteral( "map:%1" ).arg( m_nMapEdits++ ), [ pfnEdit ] {
			MapPreferences_t preferences = CPreferences::Instance().GetMapPreferences();
			pfnEdit( preferences );
			CPreferences::Instance().SetMapPreferences( preferences );
		} );
	};
	auto spin = [ & ]( const QString &szName, double flValue, double flLowest, double flHighest, double flStep, int nDecimals, auto pfnStore ) {
		auto *pSpin = new QDoubleSpinBox;
		pSpin->setObjectName( szName );
		pSpin->setRange( flLowest, flHighest );
		pSpin->setSingleStep( flStep );
		pSpin->setDecimals( nDecimals );
		pSpin->setValue( flValue );
		connect( pSpin, &QDoubleSpinBox::valueChanged, this, [ change, pfnStore ]( double flNew ) { change( [ = ]( MapPreferences_t &preferences ) { pfnStore( preferences, flNew ); } ); } );
		return pSpin;
	};
	auto whole = [ & ]( const QString &szName, int nValue, int nLowest, int nHighest, const QString &szSuffix, auto pfnStore ) {
		auto *pSpin = new QSpinBox;
		pSpin->setObjectName( szName );
		pSpin->setRange( nLowest, nHighest );
		pSpin->setValue( nValue );
		pSpin->setSuffix( szSuffix );
		connect( pSpin, &QSpinBox::valueChanged, this, [ change, pfnStore ]( int nNew ) { change( [ = ]( MapPreferences_t &preferences ) { pfnStore( preferences, nNew ); } ); } );
		return pSpin;
	};
	auto check = [ & ]( const QString &szName, const QString &szText, bool bValue, auto pfnStore ) {
		auto *pCheck = new QCheckBox( szText );
		pCheck->setObjectName( szName );
		pCheck->setChecked( bValue );
		connect( pCheck, &QCheckBox::toggled, this, [ change, pfnStore ]( bool bOn ) { change( [ = ]( MapPreferences_t &preferences ) { pfnStore( preferences, bOn ); } ); } );
		return pCheck;
	};
	auto choice = [ & ]( const QString &szName, const std::vector<std::pair<QString, int>> &items, int nValue, auto pfnStore ) {
		auto *pCombo = new QComboBox;
		pCombo->setObjectName( szName );
		for ( const auto &[ szText, nData ] : items )
		{
			pCombo->addItem( szText, nData );
		}
		pCombo->setCurrentIndex( std::max( 0, pCombo->findData( nValue ) ) );
		connect( pCombo, &QComboBox::currentIndexChanged, this, [ pCombo, change, pfnStore ] { change( [ = ]( MapPreferences_t &preferences ) { pfnStore( preferences, pCombo->currentData().toInt() ); } ); } );
		return pCombo;
	};
	// A swatch that opens a colour picker.
	auto colour = [ & ]( const QString &szName, const QColor &value, bool bAlpha, auto pfnStore ) {
		auto *pButton = new QPushButton;
		pButton->setObjectName( szName );
		auto show = [ pButton ]( const QColor &color ) {
			QPixmap swatch( 32, 16 );
			swatch.fill( color );
			pButton->setIcon( QIcon( swatch ) );
			pButton->setIconSize( swatch.size() );
			pButton->setText( color.name( color.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb ) );
			pButton->setProperty( "color", color );
		};
		show( value );
		connect( pButton, &QPushButton::clicked, this, [ this, pButton, show, bAlpha, change, pfnStore ] {
			const QColor picked = QColorDialog::getColor( pButton->property( "color" ).value<QColor>(), this, pButton->toolTip(), bAlpha ? QColorDialog::ShowAlphaChannel : QColorDialog::ColorDialogOptions{} );
			if ( picked.isValid() )
			{
				show( picked );
				change( [ = ]( MapPreferences_t &preferences ) { pfnStore( preferences, picked ); } );
			}
		} );
		return pButton;
	};
	// General: textures, and the game's Hammer entry (its game data and default entities are
	// what maps read too).
	{
		QVBoxLayout *pLayout = Section( m_pMapTabs, tr( "General" ), 0 );
		auto *pForm = new QFormLayout;
		std::vector<std::pair<QString, int>> sizes;
		for ( const int nSize : { 256, 512, 1024, 2048, 4096 } )
		{
			sizes.emplace_back( QString::number( nSize ), nSize );
		}
		pForm->addRow( tr( "Largest texture size" ), choice( QStringLiteral( "preferencesMapTextureSize" ), sizes, current.m_nTextureSize, []( MapPreferences_t &p, int n ) { p.m_nTextureSize = n; } ) );
		pLayout->addLayout( pForm );
		auto *pHammer = new QGroupBox( tr( "Hammer configuration (game data, default entities, compilers)" ) );
		pHammer->setObjectName( QStringLiteral( "preferencesMapHammer" ) );
		auto *pHammerLayout = new QVBoxLayout( pHammer );
		pHammerLayout->addWidget( m_pHammer );
		m_pHammer->show();
		pLayout->addWidget( pHammer );
		pLayout->addStretch();
	}

	// The 3D views.
	{
		QVBoxLayout *pLayout = Section( m_pGraphicsTabs, tr( "3D View" ) );
		auto *pForm = new QFormLayout;
		pForm->addRow( tr( "Field of view" ), spin( QStringLiteral( "preferencesMapFov" ), current.m_flFov, 30, 150, 5, 0, []( MapPreferences_t &p, double fl ) { p.m_flFov = fl; } ) );
		pForm->addRow( tr( "Mouse look speed" ), spin( QStringLiteral( "preferencesMapSensitivity" ), current.m_flSensitivity, 0.05, 5, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flSensitivity = fl; } ) );
		pForm->addRow( tr( "Flying speed (units a second)" ), spin( QStringLiteral( "preferencesMapSpeed" ), current.m_flForwardSpeed, 100, 10000, 100, 0, []( MapPreferences_t &p, double fl ) { p.m_flForwardSpeed = fl; } ) );
		pForm->addRow( tr( "Wheel step (units a notch)" ), spin( QStringLiteral( "preferencesMapWheelStep" ), current.m_flWheelStep, 1, 1024, 8, 0, []( MapPreferences_t &p, double fl ) { p.m_flWheelStep = fl; } ) );
		pForm->addRow( tr( "Right-drag (units a pixel)" ), spin( QStringLiteral( "preferencesMapPanScale" ), current.m_flPanScale, 0.1, 16, 0.25, 2, []( MapPreferences_t &p, double fl ) { p.m_flPanScale = fl; } ) );
		pForm->addRow( tr( "Render distance" ), spin( QStringLiteral( "preferencesMapDistance" ), current.m_flRenderDistance, 1024, 131072, 1024, 0, []( MapPreferences_t &p, double fl ) { p.m_flRenderDistance = fl; } ) );
		pForm->addRow( tr( "Detail props drawn to" ), spin( QStringLiteral( "preferencesMapDetailDistance" ), current.m_flDetailDistance, 256, 65536, 256, 0, []( MapPreferences_t &p, double fl ) { p.m_flDetailDistance = fl; } ) );
		pForm->addRow( tr( "Keys 1 and 2 change it by" ), spin( QStringLiteral( "preferencesMapFarStep" ), current.m_flFarStep, 1.05, 4, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flFarStep = fl; } ) );
		pForm->addRow( tr( "Texture filtering" ), choice( QStringLiteral( "preferencesMapTextureFilter" ), { { tr( "Bilinear" ), static_cast<int>( MapTextureFilter_t::MAP_TEXTURE_FILTER_BILINEAR ) }, { tr( "Trilinear" ), static_cast<int>( MapTextureFilter_t::MAP_TEXTURE_FILTER_TRILINEAR ) }, { tr( "Anisotropic 2×" ), static_cast<int>( MapTextureFilter_t::MAP_TEXTURE_FILTER_ANISOTROPIC_2X ) }, { tr( "Anisotropic 4×" ), static_cast<int>( MapTextureFilter_t::MAP_TEXTURE_FILTER_ANISOTROPIC_4X ) }, { tr( "Anisotropic 8×" ), static_cast<int>( MapTextureFilter_t::MAP_TEXTURE_FILTER_ANISOTROPIC_8X ) }, { tr( "Anisotropic 16×" ), static_cast<int>( MapTextureFilter_t::MAP_TEXTURE_FILTER_ANISOTROPIC_16X ) } }, static_cast<int>( current.m_nTextureFilter ), []( MapPreferences_t &p, int n ) { p.m_nTextureFilter = static_cast<MapTextureFilter_t>( n ); } ) );
		pForm->addRow( tr( "Selection tint" ), spin( QStringLiteral( "preferencesMapSelectionTint" ), current.m_flSelectionTint, 0, 1, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flSelectionTint = fl; } ) );
		pForm->addRow( tr( "Broken solids' tint" ), spin( QStringLiteral( "preferencesMapInvalidTint" ), current.m_flInvalidTint, 0, 1, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flInvalidTint = fl; } ) );
		pForm->addRow( tr( "Instances' tint" ), spin( QStringLiteral( "preferencesMapInstanceTint" ), current.m_flInstanceTint, 0, 1, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flInstanceTint = fl; } ) );
		pForm->addRow( tr( "Selected models show" ), choice( QStringLiteral( "preferencesMapSelectedModels" ), { { tr( "Their edges if props (prop_…), else their box" ), static_cast<int>( MapSelectedModels_t::MAP_SELECTED_MODELS_PROPS ) }, { tr( "Their edges" ), static_cast<int>( MapSelectedModels_t::MAP_SELECTED_MODELS_EDGES ) }, { tr( "Their box" ), static_cast<int>( MapSelectedModels_t::MAP_SELECTED_MODELS_BOX ) } }, static_cast<int>( current.m_nSelectedModels ), []( MapPreferences_t &p, int n ) { p.m_nSelectedModels = static_cast<MapSelectedModels_t>( n ); } ) );
		pForm->addRow( tr( "Textured Shaded: faces along x" ), spin( QStringLiteral( "preferencesMapFaceShadeX" ), current.m_flFaceShadeX, 0, 1, 0.05, 3, []( MapPreferences_t &p, double fl ) { p.m_flFaceShadeX = fl; } ) );
		pForm->addRow( tr( "Textured Shaded: faces along y" ), spin( QStringLiteral( "preferencesMapFaceShadeY" ), current.m_flFaceShadeY, 0, 1, 0.05, 3, []( MapPreferences_t &p, double fl ) { p.m_flFaceShadeY = fl; } ) );
		pForm->addRow( tr( "Textured Shaded: faces along z" ), spin( QStringLiteral( "preferencesMapFaceShadeZ" ), current.m_flFaceShadeZ, 0, 1, 0.05, 3, []( MapPreferences_t &p, double fl ) { p.m_flFaceShadeZ = fl; } ) );
		pForm->addRow( tr( "Textured Shaded: faces along -x" ), spin( QStringLiteral( "preferencesMapFaceShadeBackX" ), current.m_flFaceShadeBackX, 0, 1, 0.05, 3, []( MapPreferences_t &p, double fl ) { p.m_flFaceShadeBackX = fl; } ) );
		pForm->addRow( tr( "Textured Shaded: faces along -y" ), spin( QStringLiteral( "preferencesMapFaceShadeBackY" ), current.m_flFaceShadeBackY, 0, 1, 0.05, 3, []( MapPreferences_t &p, double fl ) { p.m_flFaceShadeBackY = fl; } ) );
		pForm->addRow( tr( "Textured Shaded: faces along -z" ), spin( QStringLiteral( "preferencesMapFaceShadeBackZ" ), current.m_flFaceShadeBackZ, 0, 1, 0.05, 3, []( MapPreferences_t &p, double fl ) { p.m_flFaceShadeBackZ = fl; } ) );
		pForm->addRow( tr( "Lightmap grid's darker squares" ), spin( QStringLiteral( "preferencesMapLightmapGridShade" ), current.m_flLightmapGridShade, 0, 1, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flLightmapGridShade = fl; } ) );
		pForm->addRow( tr( "Lighting preview's brightness" ), spin( QStringLiteral( "preferencesMapLightBrightness" ), current.m_flLightBrightness, 0.1, 8, 0.1, 2, []( MapPreferences_t &p, double fl ) { p.m_flLightBrightness = fl; } ) );
		pForm->addRow( tr( "Lighting preview's bounces" ), whole( QStringLiteral( "preferencesMapLightBounces" ), current.m_nLightBounces, 0, 8, QString{}, []( MapPreferences_t &p, int n ) { p.m_nLightBounces = n; } ) );
		pForm->addRow( tr( "Lighting preview's luxels at most" ), whole( QStringLiteral( "preferencesMapLightLuxels" ), current.m_nLightLuxels, 1, 64, tr( " million" ), []( MapPreferences_t &p, int n ) { p.m_nLightLuxels = n; } ) );
		pForm->addRow( tr( "Gizmo's size (pixels)" ), spin( QStringLiteral( "preferencesMapGizmoPixels" ), current.m_flGizmoPixels, 40, 400, 10, 0, []( MapPreferences_t &p, double fl ) { p.m_flGizmoPixels = fl; } ) );
		pForm->addRow( tr( "Gizmo's line thickness (times)" ), spin( QStringLiteral( "preferencesMapGizmoThickness" ), current.m_flGizmoThickness, 0.25, 4, 0.25, 2, []( MapPreferences_t &p, double fl ) { p.m_flGizmoThickness = fl; } ) );
		pForm->addRow( tr( "Gizmo's opacity" ), whole( QStringLiteral( "preferencesMapGizmoAlpha" ), current.m_nGizmoAlpha, 32, 255, QString{}, []( MapPreferences_t &p, int n ) { p.m_nGizmoAlpha = n; } ) );
		pLayout->addLayout( pForm );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapGizmoFollowsHandles" ), tr( "3D gizmo follows the 2D handle mode" ), current.m_bGizmoFollowsHandles, []( MapPreferences_t &p, bool b ) { p.m_bGizmoFollowsHandles = b; } ) );
		pForm->addRow( tr( "Default 3D gizmo" ), choice( QStringLiteral( "preferencesMapGizmoDefault" ), { { tr( "Move" ), 0 }, { tr( "All" ), 1 } }, current.m_bGizmoAll ? 1 : 0, []( MapPreferences_t &p, int n ) { p.m_bGizmoAll = n != 0; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapLightHdr" ), tr( "Lighting preview as the game with HDR (auto exposure, the lights' HDR values)" ), current.m_bLightHdr, []( MapPreferences_t &p, bool b ) { p.m_bLightHdr = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapBothButtons" ), tr( "Left and right buttons together, in any tool: forward and back, and sideways" ), current.m_bBothButtonsStrafe, []( MapPreferences_t &p, bool b ) { p.m_bBothButtonsStrafe = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapSkybox3D" ), tr( "Draw the 3D skybox" ), current.m_bSkybox3D, []( MapPreferences_t &p, bool b ) { p.m_bSkybox3D = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapFovHorPlus" ), tr( "Field of view across a 4:3 frame, wider views seeing more (Source's Hor+)" ), current.m_bFovHorPlus, []( MapPreferences_t &p, bool b ) { p.m_bFovHorPlus = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapSkyFaces" ), tr( "Draw the sky on sky faces (off: tools/toolsskybox itself)" ), current.m_bSkyFaces, []( MapPreferences_t &p, bool b ) { p.m_bSkyFaces = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapSky2D" ), tr( "Draw the 2D sky behind everything in the 3D view" ), current.m_bSky2D, []( MapPreferences_t &p, bool b ) { p.m_bSky2D = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapOriginAxes" ), tr( "Draw the world's axes at 0 0 0 in the 3D view" ), current.m_bOriginAxes, []( MapPreferences_t &p, bool b ) { p.m_bOriginAxes = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapPropertiesFollow" ), tr( "Show Object Properties when an entity is selected" ), current.m_bPropertiesFollowSelection, []( MapPreferences_t &p, bool b ) { p.m_bPropertiesFollowSelection = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapPropertiesFit" ), tr( "Object Properties: names and values share the width half and half, cut short in the middle" ), current.m_bPropertiesFitColumns, []( MapPreferences_t &p, bool b ) { p.m_bPropertiesFitColumns = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapAnimateModels" ), tr( "Play models' animations in the 3D views (prop_dynamic's DefaultAnim, when it loops)" ), current.m_bAnimateModels, []( MapPreferences_t &p, bool b ) { p.m_bAnimateModels = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapOutputsAsText" ), tr( "Object Properties: outputs as JSON-like text (with the same suggestions), not a list" ), current.m_bPropertiesOutputsAsText, []( MapPreferences_t &p, bool b ) { p.m_bPropertiesOutputsAsText = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapFog" ), tr( "Draw the map's fog (env_fog_controller)" ), current.m_bFog, []( MapPreferences_t &p, bool b ) { p.m_bFog = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapSprites" ), tr( "Draw sprites (else entities' boxes)" ), current.m_bSprites, []( MapPreferences_t &p, bool b ) { p.m_bSprites = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapWireframeModels" ), tr( "Draw models' edges in the wireframe view" ), current.m_bWireframeModels, []( MapPreferences_t &p, bool b ) { p.m_bWireframeModels = b; } ) );
		pLayout->addStretch();
	}

	// Map editing defaults.
	{
		QVBoxLayout *pLayout = Section( m_pMapTabs, tr( "Editing" ), 1 );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapArrowsNudge" ), tr( "Arrow keys move the selection (in the 2D views)" ), current.m_bArrowsNudge, []( MapPreferences_t &p, bool b ) { p.m_bArrowsNudge = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapTextureLock" ), tr( "Texture lock on when a map opens" ), current.m_bTextureLock, []( MapPreferences_t &p, bool b ) { p.m_bTextureLock = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapScaleLock" ), tr( "Texture scale lock on when a map opens (textures stretch with resized faces)" ), current.m_bScaleLock, []( MapPreferences_t &p, bool b ) { p.m_bScaleLock = b; } ) );
		auto *pEditing = new QFormLayout;
		pEditing->addRow( tr( "Autosave every" ), whole( QStringLiteral( "preferencesMapAutosaveMinutes" ), current.m_nAutosaveMinutes, 1, 120, tr( " min" ), []( MapPreferences_t &p, int n ) { p.m_nAutosaveMinutes = n; } ) );
		pEditing->addRow( tr( "Rotation snaps to" ), spin( QStringLiteral( "preferencesMapRotationSnap" ), current.m_flRotationSnap, 1, 90, 1, 0, []( MapPreferences_t &p, double fl ) { p.m_flRotationSnap = fl; } ) );
		pEditing->addRow( tr( "Carve cuts" ), choice( QStringLiteral( "preferencesMapCarve" ), { { tr( "Blocks and wedges into slabs, other shapes into a fan round them" ), static_cast<int>( MapCarve_t::MAP_CARVE_AUTO ) }, { tr( "By the carver's faces in turn (Hammer)" ), static_cast<int>( MapCarve_t::MAP_CARVE_HAMMER ) }, { tr( "By the carver's box first (no cut runs past it)" ), static_cast<int>( MapCarve_t::MAP_CARVE_BOX_FIRST ) }, { tr( "Into a fan round the carver (arch segments round a cylinder)" ), static_cast<int>( MapCarve_t::MAP_CARVE_FAN ) } }, static_cast<int>( current.m_nCarve ), []( MapPreferences_t &p, int n ) { p.m_nCarve = static_cast<MapCarve_t>( n ); } ) );
		pEditing->addRow( tr( "When a shape comes out concave" ), choice( QStringLiteral( "preferencesMapBrushConcave" ), { { tr( "Split into convex brushes" ), 0 }, { tr( "Keep it as it is" ), 1 } }, current.m_bBrushKeepConcave ? 1 : 0, []( MapPreferences_t &p, int n ) { p.m_bBrushKeepConcave = n == 1; } ) );
		pLayout->addLayout( pEditing );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapAutosave" ), tr( "Autosave changed maps to <map>.vmf.autosave (offered back when the map opens after a crash)" ), current.m_bAutosave, []( MapPreferences_t &p, bool b ) { p.m_bAutosave = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapOnePanel" ), tr( "One side panel at a time: a tab shows its panel alone (Blender), else the panels stack" ), current.m_bOnePanel, []( MapPreferences_t &p, bool b ) { p.m_bOnePanel = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapColoredIcons" ), tr( "Coloured icons: each in a colour by what it is for (selection, brushes, entities, textures...)" ), current.m_bColoredIcons, []( MapPreferences_t &p, bool b ) { p.m_bColoredIcons = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapDisplacementBrush" ), tr( "Show the paint brush while the Displacement tab is open" ), current.m_bShowDisplacementBrush, []( MapPreferences_t &p, bool b ) { p.m_bShowDisplacementBrush = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapGroupCarve" ), tr( "Group the pieces Carve leaves of each brush" ), current.m_bGroupCarve, []( MapPreferences_t &p, bool b ) { p.m_bGroupCarve = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapPivot" ), tr( "Pivot on when a map opens (turns go about a point dragged in the 2D views; Ctrl+P)" ), current.m_bPivot, []( MapPreferences_t &p, bool b ) { p.m_bPivot = b; } ) );
		pLayout->addStretch();
	}

	// The 2D views.
	{
		QVBoxLayout *pLayout = Section( m_pGraphicsTabs, tr( "2D Views" ) );
		const QString szPixels = tr( " px" );
		auto *pForm = new QFormLayout;
		pForm->addRow( tr( "Brighter grid line every" ), whole( QStringLiteral( "preferencesMapHighlight" ), current.m_nHighlightEvery, 2, 64, QString{}, []( MapPreferences_t &p, int n ) { p.m_nHighlightEvery = n; } ) );
		pForm->addRow( tr( "Grid lines closer than this are hidden" ), spin( QStringLiteral( "preferencesMapHideGridBelow" ), current.m_flHideGridBelow, 1, 32, 1, 1, []( MapPreferences_t &p, double fl ) { p.m_flHideGridBelow = fl; } ) );
		pForm->addRow( tr( "Corner dots' size" ), whole( QStringLiteral( "preferencesMapVertexSize" ), current.m_nVertexSize, 1, 8, szPixels, []( MapPreferences_t &p, int n ) { p.m_nVertexSize = n; } ) );
		pForm->addRow( tr( "Corners on brushes from" ), whole( QStringLiteral( "preferencesMapVerticesFrom" ), current.m_nVerticesFromPixels, 0, 256, szPixels, []( MapPreferences_t &p, int n ) { p.m_nVerticesFromPixels = n; } ) );
		pForm->addRow( tr( "Handles' size" ), whole( QStringLiteral( "preferencesMapHandleSize" ), current.m_nHandleSize, 3, 32, szPixels, []( MapPreferences_t &p, int n ) { p.m_nHandleSize = n; } ) );
		pForm->addRow( tr( "Handles take the mouse within" ), whole( QStringLiteral( "preferencesMapHandleReach" ), current.m_nHandleReach, 0, 16, szPixels, []( MapPreferences_t &p, int n ) { p.m_nHandleReach = n; } ) );
		pForm->addRow( tr( "Centre handles on objects from" ), whole( QStringLiteral( "preferencesMapCenterHandlesFrom" ), current.m_nCenterHandlesFromPixels, 0, 256, szPixels, []( MapPreferences_t &p, int n ) { p.m_nCenterHandlesFromPixels = n; } ) );
		pForm->addRow( tr( "Models drawn from" ), whole( QStringLiteral( "preferencesMapModelsFrom" ), current.m_nModelsFromPixels, 0, 512, szPixels, []( MapPreferences_t &p, int n ) { p.m_nModelsFromPixels = n; } ) );
		pForm->addRow( tr( "Names shown once 16 units are" ), whole( QStringLiteral( "preferencesMapNamesFrom" ), current.m_nNamesFromPixels, 1, 512, szPixels, []( MapPreferences_t &p, int n ) { p.m_nNamesFromPixels = n; } ) );
		pForm->addRow( tr( "The camera's size" ), whole( QStringLiteral( "preferencesMapCameraPixels" ), current.m_nCameraPixels, 8, 256, szPixels, []( MapPreferences_t &p, int n ) { p.m_nCameraPixels = n; } ) );
		pForm->addRow( tr( "The 3D camera shows" ), choice( QStringLiteral( "preferencesMapCamera2D" ), { { tr( "Always, as a pyramid" ), static_cast<int>( MapCamera2D_t::MAP_CAMERA_2D_PYRAMID ) }, { tr( "With the camera tool, as an eye and a line (Hammer++)" ), static_cast<int>( MapCamera2D_t::MAP_CAMERA_2D_EYE ) } }, static_cast<int>( current.m_nCamera2D ), []( MapPreferences_t &p, int n ) { p.m_nCamera2D = static_cast<MapCamera2D_t>( n ); } ) );
		pForm->addRow( tr( "Group colours" ), choice( QStringLiteral( "preferencesMapGroupColorsFrom" ), { { tr( "A colour for each group" ), static_cast<int>( MapGroupColors_t::MAP_GROUP_COLORS_RANDOM ) }, { tr( "The colour saved in the map" ), static_cast<int>( MapGroupColors_t::MAP_GROUP_COLORS_SAVED ) }, { tr( "None" ), static_cast<int>( MapGroupColors_t::MAP_GROUP_COLORS_NONE ) } }, static_cast<int>( current.m_nGroupColors ), []( MapPreferences_t &p, int n ) { p.m_nGroupColors = static_cast<MapGroupColors_t>( n ); } ) );
		pForm->addRow( tr( "Wheel zoom (times a notch)" ), spin( QStringLiteral( "preferencesMapWheelZoom" ), current.m_flWheelZoom, 1.05, 4, 0.05, 2, []( MapPreferences_t &p, double fl ) { p.m_flWheelZoom = fl; } ) );
		pForm->addRow( tr( "Keypad + and − zoom (times)" ), spin( QStringLiteral( "preferencesMapKeyZoom" ), current.m_flKeyZoom, 1.05, 8, 0.25, 2, []( MapPreferences_t &p, double fl ) { p.m_flKeyZoom = fl; } ) );
		pForm->addRow( tr( "Arrow keys scroll" ), whole( QStringLiteral( "preferencesMapScrollStep" ), current.m_nScrollStep, 1, 1024, szPixels, []( MapPreferences_t &p, int n ) { p.m_nScrollStep = n; } ) );
		pForm->addRow( tr( "Furthest zoom (pixels a unit)" ), spin( QStringLiteral( "preferencesMapZoomSmallest" ), current.m_flZoomSmallest, 0.001, 1, 0.001, 3, []( MapPreferences_t &p, double fl ) { p.m_flZoomSmallest = fl; } ) );
		pForm->addRow( tr( "Closest zoom (pixels a unit)" ), spin( QStringLiteral( "preferencesMapZoomLargest" ), current.m_flZoomLargest, 1, 1024, 8, 0, []( MapPreferences_t &p, double fl ) { p.m_flZoomLargest = fl; } ) );
		pLayout->addLayout( pForm );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapHideSmallGrid" ), tr( "Hide grid lines that come too close together" ), current.m_bHideSmallGrid, []( MapPreferences_t &p, bool b ) { p.m_bHideSmallGrid = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapGridBeyond" ), tr( "Draw the grid past the map's size too, in its own colour (Interface → Map Colours)" ), current.m_bGridBeyond, []( MapPreferences_t &p, bool b ) { p.m_bGridBeyond = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapVertices" ), tr( "Draw brushes' corners" ), current.m_bDrawVertices, []( MapPreferences_t &p, bool b ) { p.m_bDrawVertices = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapCenterHandles" ), tr( "Draw centre handles" ), current.m_bCenterHandles, []( MapPreferences_t &p, bool b ) { p.m_bCenterHandles = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapCenterHandlesOwnColor" ), tr( "Centre handles in their object's colour (else Interface → Map Colours')" ), current.m_bCenterHandlesOwnColor, []( MapPreferences_t &p, bool b ) { p.m_bCenterHandlesOwnColor = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapModels2D" ), tr( "Draw models" ), current.m_bModels2D, []( MapPreferences_t &p, bool b ) { p.m_bModels2D = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapTexturedModels2D" ), tr( "Draw selected models textured (else their edges); the rest show their edges" ), current.m_bTexturedModels2D, []( MapPreferences_t &p, bool b ) { p.m_bTexturedModels2D = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapModelColor2D" ), tr( "Draw models' edges in the model colour (Interface → Map Colours), not the entity's" ), current.m_bModelColor2D, []( MapPreferences_t &p, bool b ) { p.m_bModelColor2D = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapSphereColor" ), tr( "Draw radii (sphere helpers) in the radius colour (Interface → Map Colours), not the entity's" ), current.m_bSphereColor, []( MapPreferences_t &p, bool b ) { p.m_bSphereColor = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapBrushColors" ), tr( "Draw world brushes in their own colour (else the world brushes' colour)" ), current.m_bBrushColors, []( MapPreferences_t &p, bool b ) { p.m_bBrushColors = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapGroupColors" ), tr( "Draw objects in their group's colour" ), current.m_bGroupColors, []( MapPreferences_t &p, bool b ) { p.m_bGroupColors = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapVisgroupColors" ), tr( "Draw objects in their visgroup's colour" ), current.m_bVisgroupColors, []( MapPreferences_t &p, bool b ) { p.m_bVisgroupColors = b; } ) );
		pLayout->addWidget( check( QStringLiteral( "preferencesMapInstanceColor2D" ), tr( "Draw instances' contents in the instance colour (Interface → Map Colours), not the func_instance's" ), current.m_bInstanceColor2D, []( MapPreferences_t &p, bool b ) { p.m_bInstanceColor2D = b; } ) );
		pLayout->addStretch();
	}

	// Colours.
	{
		QVBoxLayout *pLayout = Section( m_pInterfaceTabs, tr( "Map Colours" ) );
		auto *pForm = new QFormLayout;
		struct Colour_t
		{
			const char *m_pszName;
			QString m_szLabel;
			QColor MapColors_t::*m_pMember;
			bool m_bAlpha;
		};
		const std::vector<Colour_t> colours = {
			{ "Background", tr( "2D background" ), &MapColors_t::m_Background, false },
			{ "Grid", tr( "Grid" ), &MapColors_t::m_Grid, false },
			{ "GridHighlight", tr( "Brighter grid lines" ), &MapColors_t::m_GridHighlight, false },
			{ "Grid1024", tr( "Grid every 1024 units" ), &MapColors_t::m_Grid1024, false },
			{ "GridBeyond", tr( "Grid past the map's size" ), &MapColors_t::m_GridBeyond, false },
			{ "Axis", tr( "Axes" ), &MapColors_t::m_Axis, false },
			{ "Brush", tr( "World brushes" ), &MapColors_t::m_Brush, false },
			{ "Entity", tr( "Entities without a colour of their own" ), &MapColors_t::m_Entity, false },
			{ "Invalid", tr( "Broken solids" ), &MapColors_t::m_Invalid, false },
			{ "Vertex", tr( "Brushes' corners" ), &MapColors_t::m_Vertex, false },
			{ "CenterHandle", tr( "Centre handles" ), &MapColors_t::m_CenterHandle, false },
			{ "Selection", tr( "2D selection" ), &MapColors_t::m_Selection, false },
			{ "SelectionFill", tr( "2D selection's fill" ), &MapColors_t::m_SelectionFill, true },
			{ "ToolSelection", tr( "Selection box (under the selection's dashes)" ), &MapColors_t::m_ToolSelection, false },
			{ "ToolBlock", tr( "New block's box" ), &MapColors_t::m_ToolBlock, false },
			{ "EntityMarker", tr( "New entity's marker" ), &MapColors_t::m_EntityMarker, false },
			{ "Pivot", tr( "The pivot" ), &MapColors_t::m_Pivot, false },
			{ "Pointfile", tr( "A leak's line" ), &MapColors_t::m_Pointfile, false },
			{ "Cordon", tr( "The cordon's box" ), &MapColors_t::m_Cordon, false },
			{ "Model2D", tr( "Models' edges in 2D" ), &MapColors_t::m_Model2D, false },
			{ "Sphere", tr( "Radii (sphere helpers)" ), &MapColors_t::m_Sphere, false },
			{ "CameraEye", tr( "The camera tool's eye" ), &MapColors_t::m_CameraEye, false },
			{ "Camera", tr( "The 3D camera in 2D" ), &MapColors_t::m_Camera, false },
			{ "Instance2D", tr( "Instances' contents in 2D" ), &MapColors_t::m_Instance2D, false },
			{ "Background3D", tr( "3D background" ), &MapColors_t::m_Background3D, false },
			{ "Selection3D", tr( "3D selection's tint" ), &MapColors_t::m_Selection3D, false },
			{ "SelectionEdge3D", tr( "3D selection's edges" ), &MapColors_t::m_SelectionEdge3D, false },
			{ "Instance", tr( "Instances' tint in 3D" ), &MapColors_t::m_Instance, false },
		};
		for ( const Colour_t &entry : colours )
		{
			QPushButton *pButton = colour( QStringLiteral( "preferencesMapColor%1" ).arg( QLatin1String( entry.m_pszName ) ), current.m_Colors.*entry.m_pMember, entry.m_bAlpha, [ pMember = entry.m_pMember ]( MapPreferences_t &p, const QColor &color ) { p.m_Colors.*pMember = color; } );
			pButton->setToolTip( entry.m_szLabel );
			pForm->addRow( entry.m_szLabel, pButton );
		}
		pForm->addRow( tr( "Handles' and sizes' colour" ), colour( QStringLiteral( "preferencesMapHandleColor" ), current.m_Colors.m_ToolHandle, false, []( MapPreferences_t &p, const QColor &color ) { p.m_Colors.m_ToolHandle = color; } ) );
		pLayout->addLayout( pForm );
		pLayout->addStretch();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Put a preset's map settings in the controls across the pages that share them.
//-----------------------------------------------------------------------------
void CPreferencesDialog::ResetMapSettings( MapPreset_t nPreset )
{
	// What older settings named apart from the Hammer entry isn't one of these choices; the
	// Hammer section shows it and a save there clears it.
	MapPreferences_t preferences = MapPresetPreferences( nPreset );
	const MapPreferences_t &before = CPreferences::Instance().GetMapPreferences();
	preferences.m_Fgds = before.m_Fgds;
	preferences.m_szDefaultPointEntity = before.m_szDefaultPointEntity;
	preferences.m_szDefaultBrushEntity = before.m_szDefaultBrushEntity;
	// The map's edits waiting before it (and the keys') give way to it.
	std::erase_if( m_Staged, []( const auto &staged ) { return staged.first.startsWith( u"map:" ) || staged.first == u"keys"; } );
	Stage( QStringLiteral( "map-reset" ), [ preferences ] { CPreferences::Instance().SetMapPreferences( preferences ); } );
	m_pKeys->Show( preferences );
	m_MapShown = preferences;
	const int nMapTab = m_pMapTabs->currentIndex();
	// Out of General before it goes.
	m_pHammer->setParent( this );
	m_pHammer->hide();
	for ( QTabWidget *pTabs : { m_pInterfaceTabs, m_pGraphicsTabs, m_pMapTabs } )
	{
		const int nKeep = pTabs == m_pInterfaceTabs ? 2 : pTabs == m_pGraphicsTabs ? 1
																				   : 0;
		const int nEnd = pTabs->count() - ( pTabs == m_pMapTabs ? 1 : 0 );
		for ( int i = nEnd - 1; i >= nKeep; i-- )
		{
			QWidget *pSection = pTabs->widget( i );
			pTabs->removeTab( i );
			pSection->deleteLater();
		}
	}
	BuildMapSections();
	m_pMapTabs->setCurrentIndex( nMapTab );
}

//-----------------------------------------------------------------------------
// Purpose: Map game data, editing defaults and compiler paths.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildMapsPage()
{
	auto *pPage = new QWidget;
	pPage->setObjectName( QStringLiteral( "preferencesMaps" ) );
	m_pMapTabs->addTab( Scrollable( BuildSourceToolsPage() ), tr( "Source Tools" ) );
	// Two starting points: vomit-tools' own, and Hammer++'s look as near as it goes.
	auto *pReset = new QPushButton( tr( "vomit-tools Preset" ) );
	pReset->setObjectName( QStringLiteral( "preferencesMapReset" ) );
	pReset->setToolTip( tr( "Every map setting back to vomit-tools' own: Hammer++'s, but for textured models in 2D, the camera's pyramid, radii in the entity's colour, stronger shading, the sky on sky faces, and a wider view (120° across) with the side's one-panel tabs" ) );
	connect( pReset, &QPushButton::clicked, this, [ this ] { ResetMapSettings( MapPreset_t::MAP_PRESET_VOMIT_TOOLS ); } );
	auto *pHammer = new QPushButton( tr( "Hammer++ Preset" ) );
	pHammer->setObjectName( QStringLiteral( "preferencesMapResetHammer" ) );
	pHammer->setToolTip( tr( "Every map setting as Hammer++ has it, as near as vomit-tools goes" ) );
	connect( pHammer, &QPushButton::clicked, this, [ this ] { ResetMapSettings( MapPreset_t::MAP_PRESET_HAMMER_PLUS_PLUS ); } );
	auto *pButtons = new QHBoxLayout;
	pButtons->addStretch();
	pButtons->addWidget( pHammer );
	pButtons->addWidget( pReset );
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->addWidget( m_pMapTabs, 1 );
	pLayout->addLayout( pButtons );
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CPreferencesDialog::SetGame( const std::filesystem::path &gameDir, const QString &szGameName, const std::function<std::vector<std::string>()> &pfnMaterials )
{
	m_pHammer->SetGame( gameDir, szGameName, pfnMaterials );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CHammerSetupPage *CPreferencesDialog::GetHammerPage() const
{
	return m_pHammer;
}

//-----------------------------------------------------------------------------
// Purpose: For testing: the debug log.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildAdvancedPage()
{
	auto *pPage = new QWidget;
	auto *pLog = new QCheckBox( tr( "Debug log" ) );
	pLog->setObjectName( QStringLiteral( "preferencesDebugLog" ) );
	pLog->setChecked( CPreferences::Instance().IsDebugLog() );
	connect( pLog, &QCheckBox::toggled, this, [ this ]( bool bOn ) { Stage( QStringLiteral( "DebugLog" ), [ bOn ] { CPreferences::Instance().SetDebugLog( bOn ); } ); } );
	auto *pShow = new QPushButton( tr( "Show Log File" ) );
	pShow->setObjectName( QStringLiteral( "preferencesShowLog" ) );
	connect( pShow, &QPushButton::clicked, this, [] { RevealInFileManager( DebugLogPath() ); } );
	QVBoxLayout *pLayout = PageLayout( pPage );
	pLayout->addWidget( pLog );
	auto *pRow = new QHBoxLayout;
	pRow->addWidget( pShow );
	auto *pOpen = new QPushButton( tr( "Open Settings File" ) );
	pOpen->setToolTip( tr( "Open vomit-tools.nut in your text editor." ) );
	connect( pOpen, &QPushButton::clicked, this, [] { QDesktopServices::openUrl( QUrl::fromLocalFile( CPreferences::Instance().GetConfigPath() ) ); } );
	pRow->addWidget( pOpen );
	pRow->addStretch();
	pLayout->addLayout( pRow );
	pLayout->addStretch();
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: Lets users supply stock tools, ++ replacements, or native wrapper executables.
//-----------------------------------------------------------------------------
QWidget *CPreferencesDialog::BuildSourceToolsPage()
{
	auto *pPage = new QWidget;
	auto *pLayout = PageLayout( pPage );
	for ( auto nTool : SOURCE_TOOLS )
	{
		pLayout->addWidget( new QLabel( SourceToolLabel( nTool ) ) );
		auto *pRow = new QHBoxLayout;
		auto *pPath = new QLineEdit( CPreferences::Instance().GetSourceToolPath( nTool ) );
		pPath->setObjectName( SourceToolBaseName( nTool ) + QStringLiteral( "Path" ) );
		pPath->setPlaceholderText( tr( "Automatic discovery" ) );
		pPath->setToolTip( tr( "When empty, searches beside the game, in its configured tool folders and in PATH." ) );
		auto *pBrowse = new QPushButton( tr( "Browse…" ) );
		pRow->addWidget( pPath, 1 );
		pRow->addWidget( pBrowse );
		pLayout->addLayout( pRow );
		connect( pPath, &QLineEdit::textChanged, pPage, [ this, nTool ]( const QString &szPath ) { Stage( QStringLiteral( "SourceTool%1" ).arg( static_cast<int>( nTool ) ), [ nTool, szPath ] { CPreferences::Instance().SetSourceToolPath( nTool, szPath ); } ); } );
		connect( pBrowse, &QPushButton::clicked, pPage, [ this, pPath ] {
			const QString szFile = AskOpenFile( this, tr( "Select Source Tool" ), pPath->text() );
			if ( !szFile.isEmpty() )
				pPath->setText( szFile );
		} );
	}
	{
		// Hammer's $bspdir: where Run Map copies the compiled map.
		pLayout->addWidget( new QLabel( tr( "Compiled maps go to" ) ) );
		auto *pRow = new QHBoxLayout;
		auto *pPath = new QLineEdit( CPreferences::Instance().GetBspDir() );
		pPath->setObjectName( QStringLiteral( "bspDirPath" ) );
		pPath->setPlaceholderText( tr( "The game's maps folder" ) );
		auto *pBrowse = new QPushButton( tr( "Browse…" ) );
		pRow->addWidget( pPath, 1 );
		pRow->addWidget( pBrowse );
		pLayout->addLayout( pRow );
		connect( pPath, &QLineEdit::textChanged, pPage, [ this ]( const QString &szPath ) { Stage( QStringLiteral( "BspDir" ), [ szPath ] { CPreferences::Instance().SetBspDir( szPath ); } ); } );
		connect( pBrowse, &QPushButton::clicked, pPage, [ this, pPath ] {
			const QString szFolder = AskFolder( this, tr( "Compiled Maps Folder" ), pPath->text() );
			if ( !szFolder.isEmpty() )
			{
				pPath->setText( szFolder );
			}
		} );
	}
	pLayout->addStretch();
	return pPage;
}
