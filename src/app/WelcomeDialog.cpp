//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The first start's setup: look, game, map editor.
//
//===========================================================================//
#include "WelcomeDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStyle>
#include <QVBoxLayout>

#include "FileDialogs.h"
#include "Preferences.h"
#include "QtPaths.h"

namespace
{

constexpr char COMPLETED_KEY[] = "welcome/completed";
constexpr int GAME_PATH_ROLE = Qt::UserRole;

//-----------------------------------------------------------------------------
// Purpose: A page's explanation: wrapped, in the window's text colour.
//-----------------------------------------------------------------------------
QLabel *Explanation( const QString &szText )
{
	auto *pLabel = new QLabel( szText );
	pLabel->setWordWrap( true );
	pLabel->setTextFormat( Qt::RichText );
	pLabel->setOpenExternalLinks( false );
	return pLabel;
}

//-----------------------------------------------------------------------------
// Purpose: A radio button with a quieter line under it saying what it means.
//-----------------------------------------------------------------------------
QWidget *Choice( QButtonGroup *pGroup, int nId, const QString &szName, const QString &szNote, const QString &szObjectName )
{
	auto *pBox = new QWidget;
	auto *pLayout = new QVBoxLayout( pBox );
	pLayout->setContentsMargins( 0, 0, 0, 4 );
	pLayout->setSpacing( 0 );
	auto *pButton = new QRadioButton( szName );
	pButton->setObjectName( szObjectName );
	pGroup->addButton( pButton, nId );
	pLayout->addWidget( pButton );
	if ( !szNote.isEmpty() )
	{
		auto *pNote = new QLabel( szNote );
		pNote->setWordWrap( true );
		pNote->setForegroundRole( QPalette::PlaceholderText );
		const int nIndent = pButton->style()->pixelMetric( QStyle::PM_ExclusiveIndicatorWidth ) + pButton->style()->pixelMetric( QStyle::PM_RadioButtonLabelSpacing );
		pNote->setContentsMargins( nIndent, 0, 0, 0 );
		pLayout->addWidget( pNote );
	}
	return pBox;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The pages, each starting from the preferences as they are.
//-----------------------------------------------------------------------------
CWelcomeDialog::CWelcomeDialog( const std::vector<vt::vfs::SteamGame_t> &games, const QString &szCurrentGame, QWidget *pParent )
	: QWizard( pParent )
{
	setObjectName( QStringLiteral( "welcomeDialog" ) );
	setWindowTitle( tr( "Welcome to vomit-tools" ) );
	setWizardStyle( QWizard::ModernStyle );
	setOption( QWizard::NoBackButtonOnStartPage );
	setButtonText( QWizard::FinishButton, tr( "Start" ) );
	setButtonText( QWizard::CancelButton, tr( "Skip" ) );
	addPage( BuildLookPage() );
	addPage( BuildGamePage( games, szCurrentGame ) );
	addPage( BuildMapPage() );
	addPage( BuildDonePage() );
	resize( 620, 520 );
}

//-----------------------------------------------------------------------------
// Purpose: Light or dark, and the plainer interface. The scheme is taken as it is picked, so
//          the setup itself shows it.
//-----------------------------------------------------------------------------
QWizardPage *CWelcomeDialog::BuildLookPage()
{
	auto *pPage = new QWizardPage;
	pPage->setObjectName( QStringLiteral( "welcomeLookPage" ) );
	pPage->setTitle( tr( "Welcome" ) );
	pPage->setSubTitle( tr( "A modding tool for Source games: maps, models, particles, materials, sounds and more." ) );
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->addWidget( Explanation( tr( "A few questions to set things up. Everything here can be changed later in <b>Edit &gt; Preferences</b>, and this setup runs again from <b>Help &gt; Welcome Setup…</b>" ) ) );
	pLayout->addSpacing( 8 );
	pLayout->addWidget( Explanation( tr( "<b>Colours</b>" ) ) );
	m_pScheme = new QButtonGroup( pPage );
	pLayout->addWidget( Choice( m_pScheme, static_cast<int>( ThemeScheme_t::THEME_SCHEME_SYSTEM ), tr( "The desktop's" ), tr( "Light or dark as the desktop is, and following it when it changes." ), QStringLiteral( "welcomeSchemeSystem" ) ) );
	pLayout->addWidget( Choice( m_pScheme, static_cast<int>( ThemeScheme_t::THEME_SCHEME_LIGHT ), tr( "Light" ), {}, QStringLiteral( "welcomeSchemeLight" ) ) );
	pLayout->addWidget( Choice( m_pScheme, static_cast<int>( ThemeScheme_t::THEME_SCHEME_DARK ), tr( "Dark" ), {}, QStringLiteral( "welcomeSchemeDark" ) ) );
	if ( QAbstractButton *pCurrent = m_pScheme->button( static_cast<int>( CPreferences::Instance().GetThemeScheme() ) ) )
	{
		pCurrent->setChecked( true );
	}
	connect( m_pScheme, &QButtonGroup::idClicked, this, []( int nId ) { CPreferences::Instance().SetThemeScheme( static_cast<ThemeScheme_t>( nId ) ); } );
	pLayout->addSpacing( 8 );
	m_pSimple = new QCheckBox( tr( "Simple interface: fewer, plainer controls" ) );
	m_pSimple->setObjectName( QStringLiteral( "welcomeSimple" ) );
	m_pSimple->setChecked( CPreferences::Instance().IsSimpleInterface() );
	connect( m_pSimple, &QCheckBox::toggled, this, []( bool bOn ) { CPreferences::Instance().SetSimpleInterface( bOn ); } );
	pLayout->addWidget( m_pSimple );
	pLayout->addStretch( 1 );
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: The game whose files the browser, the previews and the map editor read: the ones
//          Steam has installed, or a gameinfo.txt anywhere.
//-----------------------------------------------------------------------------
QWizardPage *CWelcomeDialog::BuildGamePage( const std::vector<vt::vfs::SteamGame_t> &games, const QString &szCurrentGame )
{
	auto *pPage = new QWizardPage;
	pPage->setObjectName( QStringLiteral( "welcomeGamePage" ) );
	pPage->setTitle( tr( "Your game" ) );
	pPage->setSubTitle( tr( "Its files are mounted the way the game mounts them: browsing, previews, textures and models in maps all come from there." ) );
	auto *pLayout = new QVBoxLayout( pPage );
	m_pGames = new QListWidget;
	m_pGames->setObjectName( QStringLiteral( "welcomeGames" ) );
	m_pGames->setAlternatingRowColors( true );
	auto *pNone = new QListWidgetItem( tr( "None for now" ), m_pGames );
	pNone->setData( GAME_PATH_ROLE, QString{} );
	m_pGames->setCurrentItem( pNone );
	const auto add = [ this, &szCurrentGame ]( const QString &szName, const QString &szPath ) {
		auto *pItem = new QListWidgetItem( QStringLiteral( "%1  (%2)" ).arg( szName, QFileInfo{ szPath }.dir().dirName() ), m_pGames );
		pItem->setData( GAME_PATH_ROLE, szPath );
		pItem->setToolTip( QDir::toNativeSeparators( szPath ) );
		if ( !szCurrentGame.isEmpty() && QFileInfo{ szPath } == QFileInfo{ szCurrentGame } )
		{
			m_pGames->setCurrentItem( pItem );
		}
		return pItem;
	};
	bool bCurrentListed = szCurrentGame.isEmpty();
	for ( const vt::vfs::SteamGame_t &game : games )
	{
		const QString szPath = ToQString( game.m_GameInfo );
		bCurrentListed = bCurrentListed || QFileInfo{ szPath } == QFileInfo{ szCurrentGame };
		add( QString::fromStdString( game.m_szName ), szPath );
	}
	if ( !bCurrentListed )
	{
		add( QFileInfo{ szCurrentGame }.dir().dirName(), szCurrentGame );
	}
	pLayout->addWidget( m_pGames, 1 );
	auto *pBrowse = new QPushButton( tr( "Browse for gameinfo.txt…" ) );
	pBrowse->setObjectName( QStringLiteral( "welcomeBrowseGame" ) );
	connect( pBrowse, &QPushButton::clicked, this, &CWelcomeDialog::BrowseForGame );
	auto *pBrowseRow = new QHBoxLayout;
	pBrowseRow->addWidget( Explanation( games.empty() ? tr( "No Source games were found in Steam's libraries." ) : tr( "Found in Steam's libraries. A mod or a game elsewhere:" ) ), 1 );
	pBrowseRow->addWidget( pBrowse );
	pLayout->addLayout( pBrowseRow );
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: The map editor's keys (whose habits the hands already have) and its icons.
//-----------------------------------------------------------------------------
QWizardPage *CWelcomeDialog::BuildMapPage()
{
	const MapPreferences_t &map = CPreferences::Instance().GetMapPreferences();
	auto *pPage = new QWizardPage;
	pPage->setObjectName( QStringLiteral( "welcomeMapPage" ) );
	pPage->setTitle( tr( "The map editor" ) );
	pPage->setSubTitle( tr( "Hammer maps (.vmf), and compiled ones (.bsp) opened as maps." ) );
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->addWidget( Explanation( tr( "<b>Keys</b>" ) ) );
	m_pKeys = new QButtonGroup( pPage );
	pLayout->addWidget( Choice( m_pKeys, static_cast<int>( MapKeyPreset_t::MAP_KEY_PRESET_HAMMER_PLUS_PLUS ), tr( "Hammer++" ), tr( "Hammer's keys with Hammer++'s additions." ), QStringLiteral( "welcomeKeysHammerPlusPlus" ) ) );
	pLayout->addWidget( Choice( m_pKeys, static_cast<int>( MapKeyPreset_t::MAP_KEY_PRESET_HAMMER ), tr( "Hammer" ), tr( "The Source SDK's Hammer as it shipped." ), QStringLiteral( "welcomeKeysHammer" ) ) );
	pLayout->addWidget( Choice( m_pKeys, static_cast<int>( MapKeyPreset_t::MAP_KEY_PRESET_BLENDER ), tr( "Blender" ), tr( "Hammer++'s, with Blender's mesh keys in Brush Edit: E extrude, S scale, Ctrl+B bevel, Ctrl+R loop cut, 1 2 3 for vertices, edges and faces." ), QStringLiteral( "welcomeKeysBlender" ) ) );
	const MapKeyPreset_t nPreset = map.m_nKeyPreset == MapKeyPreset_t::MAP_KEY_PRESET_CUSTOM ? MapKeyPreset_t::MAP_KEY_PRESET_HAMMER_PLUS_PLUS : map.m_nKeyPreset;
	if ( QAbstractButton *pCurrent = m_pKeys->button( static_cast<int>( nPreset ) ) )
	{
		pCurrent->setChecked( true );
	}
	if ( map.m_nKeyPreset == MapKeyPreset_t::MAP_KEY_PRESET_CUSTOM )
	{
		// Keys of one's own stay unless another set is picked.
		m_pKeys->setExclusive( false );
		for ( QAbstractButton *pButton : m_pKeys->buttons() )
			pButton->setChecked( false );
		m_pKeys->setExclusive( true );
		pLayout->addWidget( Explanation( tr( "Your own keys are kept unless you pick one of these." ) ) );
	}
	pLayout->addSpacing( 8 );
	m_pColoredIcons = new QCheckBox( tr( "Coloured icons: each in a colour by what it is for" ) );
	m_pColoredIcons->setObjectName( QStringLiteral( "welcomeColoredIcons" ) );
	m_pColoredIcons->setChecked( map.m_bColoredIcons );
	pLayout->addWidget( m_pColoredIcons );
	m_pBothButtons = new QCheckBox( tr( "Both mouse buttons held move the camera in any tool (Hammer: only with the camera tool)" ) );
	m_pBothButtons->setObjectName( QStringLiteral( "welcomeBothButtons" ) );
	m_pBothButtons->setChecked( map.m_bBothButtonsStrafe );
	pLayout->addWidget( m_pBothButtons );
	pLayout->addStretch( 1 );
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: Where things are, once set up.
//-----------------------------------------------------------------------------
QWizardPage *CWelcomeDialog::BuildDonePage()
{
	auto *pPage = new QWizardPage;
	pPage->setObjectName( QStringLiteral( "welcomeDonePage" ) );
	pPage->setTitle( tr( "Ready" ) );
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->addWidget( Explanation( tr( "<p><b>Home</b> has what you opened lately and buttons for new files.</p>"
										 "<p><b>File &gt; Open</b> opens anything the app knows: maps, models, textures, materials, particles, soundscapes, demos, archives. Files can be dropped on the window too.</p>"
										 "<p>The <b>game browser</b> on the left lists the game's files as the game sees them; double-click one to open it, or pick it for a preview.</p>"
										 "<p><b>Edit &gt; Preferences</b> has the rest: the compilers for Run Map, graphics, fonts and every map editor setting.</p>" ) ) );
	pLayout->addStretch( 1 );
	return pPage;
}

//-----------------------------------------------------------------------------
// Purpose: A gameinfo.txt from anywhere, added to the list and picked.
//-----------------------------------------------------------------------------
void CWelcomeDialog::BrowseForGame()
{
	const QString szFile = AskOpenFile( this, tr( "Open gameinfo.txt" ), {}, tr( "Game info (gameinfo.txt);;All files (*)" ) );
	if ( szFile.isEmpty() )
	{
		return;
	}
	for ( int i = 0; i < m_pGames->count(); i++ )
	{
		if ( QFileInfo{ m_pGames->item( i )->data( GAME_PATH_ROLE ).toString() } == QFileInfo{ szFile } )
		{
			m_pGames->setCurrentRow( i );
			return;
		}
	}
	auto *pItem = new QListWidgetItem( QStringLiteral( "%1  (%2)" ).arg( QFileInfo{ szFile }.dir().dirName(), QDir::toNativeSeparators( QFileInfo{ szFile }.absolutePath() ) ), m_pGames );
	pItem->setData( GAME_PATH_ROLE, szFile );
	m_pGames->setCurrentItem( pItem );
}

//-----------------------------------------------------------------------------
// Purpose: The map page's choices into the preferences: one change, so open maps take it once.
//-----------------------------------------------------------------------------
void CWelcomeDialog::ApplyMapChoices()
{
	MapPreferences_t map = CPreferences::Instance().GetMapPreferences();
	if ( const int nKeys = m_pKeys->checkedId(); nKeys >= 0 )
	{
		map.m_nKeyPreset = static_cast<MapKeyPreset_t>( nKeys );
	}
	map.m_bColoredIcons = m_pColoredIcons->isChecked();
	map.m_bBothButtonsStrafe = m_pBothButtons->isChecked();
	if ( !( map == CPreferences::Instance().GetMapPreferences() ) )
	{
		CPreferences::Instance().SetMapPreferences( map );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The game picked, or empty.
//-----------------------------------------------------------------------------
QString CWelcomeDialog::GetChosenGame() const
{
	const QListWidgetItem *pItem = m_pGames->currentItem();
	return pItem ? pItem->data( GAME_PATH_ROLE ).toString() : QString{};
}

//-----------------------------------------------------------------------------
// Purpose: Finishing takes the map page's choices; skipping keeps what was set on the way
//          (the look is taken as it is picked). Either way the first start is over.
//-----------------------------------------------------------------------------
void CWelcomeDialog::done( int nResult )
{
	if ( nResult == QDialog::Accepted )
	{
		ApplyMapChoices();
	}
	MarkCompleted();
	QWizard::done( nResult );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CWelcomeDialog::HasCompleted()
{
	return QSettings{}.value( QLatin1String( COMPLETED_KEY ), false ).toBool();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CWelcomeDialog::MarkCompleted()
{
	QSettings{}.setValue( QLatin1String( COMPLETED_KEY ), true );
}
