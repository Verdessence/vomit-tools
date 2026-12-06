//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See HomePage.h.
//
//===========================================================================//
#include "HomePage.h"

#include <algorithm>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTextBrowser>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "BuildInfo.h"
#include "FileIcons.h"
#include "LogoPlaceholder.h"
#include "NewPanel.h"

namespace
{

// Which view the recent files were last shown in.
constexpr char VIEW_KEY[] = "home/recentView";
// The columns' widths as dragged (QSettings): a Home with only its cards, and one with a
// workspace's own card (the Models home's browser), which wants a wider right column.
constexpr char COLUMNS_KEY[] = "home/columns";
constexpr char SIDE_COLUMNS_KEY[] = "home/columnsSide";

// A gap between Home's columns that can be dragged: it draws nothing, so the page's
// background (and the cards' shadows) show through. A style sheet would do the same, but
// it would put every widget on the page under Qt's style sheet style.
class CHomeColumnHandle : public QSplitterHandle
{
public:
	using QSplitterHandle::QSplitterHandle;

protected:
	void paintEvent( QPaintEvent * ) override {}
};

// Home's columns, with handles that draw nothing.
class CHomeColumns : public QSplitter
{
public:
	CHomeColumns()
		: QSplitter( Qt::Horizontal )
	{}

protected:
	QSplitterHandle *createHandle() override { return new CHomeColumnHandle( orientation(), this ); }
};
// The path each row stands for, and the folder the list shows beside its name.
constexpr int PATH_ROLE = Qt::UserRole;
constexpr int FOLDER_ROLE = Qt::UserRole + 2;
// The details' columns that hold a date sort by it, not by its text.
constexpr int SORT_ROLE = Qt::UserRole + 1;
// The Continue card's tab rows hold their tab.
constexpr int TAB_ROLE = Qt::UserRole + 3;
constexpr int SHADOW_SPREAD = HOME_CARD_SHADOW;
// The name under the logo, and the line under the name.
constexpr char TITLE_FONT[] = "Liberation Sans";
constexpr char APP_NAME[] = "Vomit Tools";
constexpr char APP_MARK[] = ":/assets/logo_text_condensed.png";
constexpr char APP_SINK[] = ":/assets/logo-bg-sink-mask.jxl";
// Where the project lives, and who to add on Discord (its button copies the name).
constexpr char GITHUB_URL[] = "https://github.com/Verdessence/vomit-tools";
constexpr char DISCORD_USER[] = "verdessence";

// The details' columns.
enum DetailsColumn_t
{
	DETAILS_COLUMN_NAME,
	DETAILS_COLUMN_KIND,
	DETAILS_COLUMN_FOLDER,
	DETAILS_COLUMN_OPENED,
	DETAILS_COLUMN_SAVED,
	DETAILS_COLUMN_COUNT,
};

// A details row that sorts dates as dates.
class CRecentItem final : public QTreeWidgetItem
{
public:
	using QTreeWidgetItem::QTreeWidgetItem;

	//-----------------------------------------------------------------------------
	// Purpose: By the column's date where it has one, else by its text.
	//-----------------------------------------------------------------------------
	bool operator<( const QTreeWidgetItem &other ) const override
	{
		const int nColumn = treeWidget() ? treeWidget()->sortColumn() : 0;
		const QVariant mine = data( nColumn, SORT_ROLE );
		const QVariant theirs = other.data( nColumn, SORT_ROLE );
		if ( mine.isValid() || theirs.isValid() )
			return mine.toDateTime() < theirs.toDateTime();
		return text( nColumn ).compare( other.text( nColumn ), Qt::CaseInsensitive ) < 0;
	}
};

// The list's rows: the icon and the name in the left half, the folder in the right, each cut
// short in its middle rather than scrolled to. The grid draws as Qt does.
class CRecentDelegate final : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	void paint( QPainter *pPainter, const QStyleOptionViewItem &option, const QModelIndex &index ) const override
	{
		const auto *pList = qobject_cast<const QListView *>( option.widget );
		if ( !pList || pList->viewMode() != QListView::ListMode )
		{
			QStyledItemDelegate::paint( pPainter, option, index );
			return;
		}
		QStyleOptionViewItem item = option;
		initStyleOption( &item, index );
		const QWidget *pWidget = option.widget;
		QStyle *pStyle = pWidget ? pWidget->style() : QApplication::style();
		// The row's background and selection, without its text.
		item.text.clear();
		item.icon = {};
		pStyle->drawControl( QStyle::CE_ItemViewItem, &item, pPainter, pWidget );

		const QRect row = option.rect.adjusted( 4, 0, -4, 0 );
		const int nIcon = option.decorationSize.width();
		const int nHalf = row.width() / 2;
		const QRect icon( row.left(), row.center().y() - nIcon / 2, nIcon, nIcon );
		const QRect name( icon.right() + 6, row.top(), nHalf - nIcon - 10, row.height() );
		const QRect folder( row.left() + nHalf + 4, row.top(), row.width() - nHalf - 4, row.height() );
		index.data( Qt::DecorationRole ).value<QIcon>().paint( pPainter, icon );
		const bool bSelected = option.state.testFlag( QStyle::State_Selected );
		const QPalette &colors = option.palette;
		pPainter->save();
		pPainter->setFont( option.font );
		pPainter->setPen( colors.color( bSelected ? QPalette::HighlightedText : QPalette::Text ) );
		pPainter->drawText( name, Qt::AlignVCenter | Qt::AlignLeft, option.fontMetrics.elidedText( index.data( Qt::DisplayRole ).toString(), Qt::ElideMiddle, name.width() ) );
		pPainter->setPen( colors.color( bSelected ? QPalette::HighlightedText : QPalette::PlaceholderText ) );
		pPainter->drawText( folder, Qt::AlignVCenter | Qt::AlignLeft, option.fontMetrics.elidedText( index.data( FOLDER_ROLE ).toString(), Qt::ElideMiddle, folder.width() ) );
		pPainter->restore();
	}
};

//-----------------------------------------------------------------------------
// Purpose: A recent file's name as the list shows it: a game by its folder.
//-----------------------------------------------------------------------------
QString DisplayName( const QFileInfo &info )
{
	if ( info.fileName().compare( u"gameinfo.txt", Qt::CaseInsensitive ) == 0 )
		return QCoreApplication::translate( "CHomePage", "%1 (game)" ).arg( info.dir().dirName() );
	return info.fileName();
}

//-----------------------------------------------------------------------------
// Purpose: A date short enough for a column, or nothing.
//-----------------------------------------------------------------------------
QString ShortDate( const QDateTime &when )
{
	return when.isValid() ? QLocale{}.toString( when, QLocale::ShortFormat ) : QString{};
}

//-----------------------------------------------------------------------------
// Purpose: A card: what it holds, its title above. The page paints it (a panel with rounded
//          corners in the base colour, and its shadow): a style sheet here would reach its
//          scroll bars and tooltips and draw them in Qt's own look, not the desktop's.
//-----------------------------------------------------------------------------
QWidget *MakeCard( const QString &szObject, QVBoxLayout **ppLayout )
{
	auto *pCard = new QWidget;
	pCard->setObjectName( szObject );
	auto *pLayout = new QVBoxLayout( pCard );
	pLayout->setContentsMargins( 10, 8, 10, 10 );
	pLayout->setSpacing( 6 );
	*ppLayout = pLayout;
	return pCard;
}

//-----------------------------------------------------------------------------
// Purpose: A card title's font, from the widget's own.
//-----------------------------------------------------------------------------
QFont CardTitleFont( QFont font )
{
	font.setBold( true );
	font.setPointSizeF( font.pointSizeF() * 1.15 );
	return font;
}

//-----------------------------------------------------------------------------
// Purpose: A card's title.
//-----------------------------------------------------------------------------
QLabel *CardTitle( const QString &szText )
{
	auto *pTitle = new QLabel( szText );
	pTitle->setFont( CardTitleFont( pTitle->font() ) );
	return pTitle;
}

//-----------------------------------------------------------------------------
// Purpose: A view inside a card: no frame and no background of its own, the card's showing
//          through. A base colour that is partly see-through (translucent themes) would
//          otherwise be laid twice, the view lighter than its card.
//-----------------------------------------------------------------------------
void Flatten( QAbstractScrollArea *pView )
{
	pView->setFrameShape( QFrame::NoFrame );
	pView->viewport()->setAutoFillBackground( false );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: A card lifted off what is under it: a soft shadow a little below, drawn only
//          outside the card (a fill that lets some through would show it under the card,
//          darker than the lists on it), then the card itself.
//-----------------------------------------------------------------------------
void PaintCard( QPainter &painter, const QRectF &card, const QRect &area, const QBrush &fill, const QColor &edge )
{
	const bool bDark = fill.color().lightnessF() < 0.5;
	const int nAlpha = bDark ? 22 : 12;
	QPainterPath outside;
	outside.addRect( area );
	QPainterPath inside;
	inside.addRoundedRect( card, HOME_CARD_RADIUS, HOME_CARD_RADIUS );
	painter.save();
	painter.setClipPath( outside.subtracted( inside ) );
	painter.setPen( Qt::NoPen );
	for ( int i = HOME_CARD_SHADOW; i > 0; i-- )
	{
		painter.setBrush( QColor( 0, 0, 0, nAlpha * ( HOME_CARD_SHADOW - i + 1 ) / HOME_CARD_SHADOW ) );
		painter.drawRoundedRect( card.translated( 0, 3 ).adjusted( -i, -i, i, i ), HOME_CARD_RADIUS + i, HOME_CARD_RADIUS + i );
	}
	painter.restore();
	painter.save();
	painter.setPen( edge );
	painter.setBrush( fill );
	painter.drawRoundedRect( card, HOME_CARD_RADIUS, HOME_CARD_RADIUS );
	painter.restore();
}

//-----------------------------------------------------------------------------
// Purpose: The left column's cards, the logo with its name, and the changelog's card.
//-----------------------------------------------------------------------------
CHomePage::CHomePage( QWidget *pParent )
	: QWidget( pParent )
{
	setObjectName( QStringLiteral( "homePage" ) );

	// Recent and Continue: one card, two tabs, the Open button at its foot.
	QVBoxLayout *pCardLayout = nullptr;
	QWidget *pRecent = MakeCard( QStringLiteral( "homeRecent" ), &pCardLayout );
	auto *pTitleRow = new QHBoxLayout;
	m_pTabBar = new QTabBar;
	m_pTabBar->setObjectName( QStringLiteral( "homeTabs" ) );
	m_pTabBar->setDrawBase( false );
	m_pTabBar->setExpanding( false );
	m_pTabBar->setDocumentMode( true );
	// Two short names: shown whole, never scrolled.
	m_pTabBar->setUsesScrollButtons( false );
	m_pTabBar->setElideMode( Qt::ElideNone );
	m_pTabBar->setFont( CardTitleFont( m_pTabBar->font() ) );
	m_pTabBar->addTab( tr( "Recent" ) );
	m_pTabBar->addTab( tr( "Continue" ) );
	m_pTabBar->setTabVisible( HOME_TAB_CONTINUE, false );
	pTitleRow->addWidget( m_pTabBar );
	pTitleRow->addStretch( 1 );
	// The view buttons are the recent files' only.
	m_pViewButtons = new QWidget;
	auto *pViewRow = new QHBoxLayout( m_pViewButtons );
	pViewRow->setContentsMargins( 0, 0, 0, 0 );
	pViewRow->setSpacing( 0 );
	pTitleRow->addWidget( m_pViewButtons );
	m_pViews = new QButtonGroup( this );
	m_pViews->setExclusive( true );
	struct ViewButton_t
	{
		RecentView_t m_nView;
		const char *m_pszIcon;
		const char *m_pszName;
		const char *m_pszObject;
	};
	const ViewButton_t buttons[] = {
		{ RecentView_t::RECENT_VIEW_LIST, "view-list-text", QT_TR_NOOP( "List" ), "homeViewList" },
		{ RecentView_t::RECENT_VIEW_GRID, "view-list-icons", QT_TR_NOOP( "Grid" ), "homeViewGrid" },
		{ RecentView_t::RECENT_VIEW_DETAILS, "view-list-details", QT_TR_NOOP( "Details" ), "homeViewDetails" },
	};
	for ( const ViewButton_t &button : buttons )
	{
		auto *pButton = new QToolButton;
		pButton->setObjectName( QLatin1String( button.m_pszObject ) );
		pButton->setCheckable( true );
		pButton->setAutoRaise( true );
		pButton->setToolTip( tr( button.m_pszName ) );
		const QIcon icon = QIcon::fromTheme( QLatin1String( button.m_pszIcon ) );
		if ( icon.isNull() )
			pButton->setText( tr( button.m_pszName ) );
		else
			pButton->setIcon( ForegroundIcon( icon ) ); // the theme's own may be drawn for the other tone
		m_pViews->addButton( pButton, static_cast<int>( button.m_nView ) );
		pViewRow->addWidget( pButton );
	}
	connect( m_pViews, &QButtonGroup::idClicked, this, [ this ]( int nId ) { SetView( static_cast<RecentView_t>( nId ) ); } );
	pCardLayout->addLayout( pTitleRow );
	auto *pRecentPage = new QWidget;
	auto *pRecentLayout = new QVBoxLayout( pRecentPage );
	pRecentLayout->setContentsMargins( 0, 0, 0, 0 );
	pRecentLayout->setSpacing( 6 );

	m_pFilter = new QLineEdit;
	m_pFilter->setObjectName( QStringLiteral( "homeRecentFilter" ) );
	m_pFilter->setPlaceholderText( tr( "Filter recent files…" ) );
	m_pFilter->setClearButtonEnabled( true );
	connect( m_pFilter, &QLineEdit::textChanged, this, &CHomePage::Fill );
	pRecentLayout->addWidget( m_pFilter );

	m_pList = new QListWidget;
	m_pList->setObjectName( QStringLiteral( "homeRecentList" ) );
	m_pList->setUniformItemSizes( true );
	m_pList->setContextMenuPolicy( Qt::CustomContextMenu );
	m_pList->setItemDelegate( new CRecentDelegate( m_pList ) );
	Flatten( m_pList );
	m_pDetails = new QTreeWidget;
	m_pDetails->setObjectName( QStringLiteral( "homeRecentDetails" ) );
	m_pDetails->setColumnCount( DETAILS_COLUMN_COUNT );
	m_pDetails->setHeaderLabels( { tr( "Name" ), tr( "Kind" ), tr( "Folder" ), tr( "Opened" ), tr( "Saved here" ) } );
	m_pDetails->setRootIsDecorated( false );
	m_pDetails->setUniformRowHeights( true );
	m_pDetails->setSortingEnabled( true );
	m_pDetails->setTextElideMode( Qt::ElideMiddle );
	m_pDetails->setContextMenuPolicy( Qt::CustomContextMenu );
	m_pDetails->header()->setStretchLastSection( false );
	m_pDetails->header()->setSectionResizeMode( DETAILS_COLUMN_FOLDER, QHeaderView::Stretch );
	Flatten( m_pDetails );

	const auto open = [ this ]( const QString &szPath ) {
		if ( !szPath.isEmpty() )
			emit OpenRequested( szPath );
	};
	connect( m_pList, &QListWidget::itemActivated, this, [ open ]( QListWidgetItem *pItem ) { open( pItem->data( PATH_ROLE ).toString() ); } );
	connect( m_pDetails, &QTreeWidget::itemActivated, this, [ open ]( QTreeWidgetItem *pItem ) { open( pItem->data( 0, PATH_ROLE ).toString() ); } );
	connect( m_pList, &QWidget::customContextMenuRequested, this, [ this ]( const QPoint &at ) {
		if ( const QListWidgetItem *pItem = m_pList->itemAt( at ) )
			ShowMenu( pItem->data( PATH_ROLE ).toString(), m_pList->viewport()->mapToGlobal( at ) );
	} );
	connect( m_pDetails, &QWidget::customContextMenuRequested, this, [ this ]( const QPoint &at ) {
		if ( const QTreeWidgetItem *pItem = m_pDetails->itemAt( at ) )
			ShowMenu( pItem->data( 0, PATH_ROLE ).toString(), m_pDetails->viewport()->mapToGlobal( at ) );
	} );

	m_pStack = new QStackedWidget;
	m_pStack->addWidget( m_pList );
	m_pStack->addWidget( m_pDetails );
	pRecentLayout->addWidget( m_pStack, 1 );

	// Continue: the tabs open now, by workspace.
	m_pContinue = new QTreeWidget;
	m_pContinue->setObjectName( QStringLiteral( "homeContinueTabs" ) );
	m_pContinue->setHeaderHidden( true );
	m_pContinue->setRootIsDecorated( false );
	m_pContinue->setIndentation( 14 );
	m_pContinue->setTextElideMode( Qt::ElideMiddle );
	m_pContinue->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	Flatten( m_pContinue );
	connect( m_pContinue, &QTreeWidget::itemClicked, this, [ this ]( QTreeWidgetItem *pItem ) {
		if ( QWidget *pTab = pItem->data( 0, TAB_ROLE ).value<QPointer<QWidget>>() )
			emit ContinueRequested( pTab );
	} );

	m_pPages = new QStackedWidget;
	m_pPages->addWidget( pRecentPage );
	m_pPages->addWidget( m_pContinue );
	connect( m_pTabBar, &QTabBar::currentChanged, this, [ this ]( int nTab ) {
		m_pPages->setCurrentIndex( std::max( 0, nTab ) );
		m_pViewButtons->setVisible( nTab == HOME_TAB_RECENT );
	} );
	pCardLayout->addWidget( m_pPages, 1 );

	// Open: on a workspace's Home, a file window that lists only the kinds the workspace opens,
	// for files not yet among the recent ones.
	m_pOpen = new QWidget;
	m_pOpen->setObjectName( QStringLiteral( "homeOpen" ) );
	auto *pOpenLayout = new QHBoxLayout( m_pOpen );
	pOpenLayout->setContentsMargins( 0, 0, 0, 0 );
	auto *pOpen = new QPushButton( tr( "Open…" ) );
	pOpen->setObjectName( QStringLiteral( "homeOpenButton" ) );
	if ( const QIcon icon = QIcon::fromTheme( QStringLiteral( "document-open" ) ); !icon.isNull() )
		pOpen->setIcon( ForegroundIcon( icon ) );
	connect( pOpen, &QPushButton::clicked, this, &CHomePage::BrowseRequested );
	pOpenLayout->addWidget( pOpen, 1 );
	m_pOpen->hide();
	pCardLayout->addWidget( m_pOpen );

	auto *pLeft = new QVBoxLayout;
	pLeft->setSpacing( 2 * SHADOW_SPREAD );
	pLeft->addWidget( pRecent, 1 );

	// The middle: the logo, then its name and a line at the bottom.
	m_pLogo = new CLogoPlaceholder;
	m_pLogo->setObjectName( QStringLiteral( "homeLogo" ) );
	// The logo is the page's, centred on all of it (the page runs from the file tree to the
	// window's edge) and under the cards, not on the middle column, whose width the columns'
	// splitter and a workspace's own card change.
	m_pLogo->SetPaintedBy( this );
	m_pLogo->SetMark( QLatin1String( APP_MARK ), QLatin1String( APP_SINK ) );
	m_pName = new QLabel( QLatin1String( APP_NAME ) );
	m_pName->setObjectName( QStringLiteral( "homeName" ) );
	m_pName->setAlignment( Qt::AlignHCenter );
	QFont nameFont( QString::fromLatin1( TITLE_FONT ) );
	nameFont.setBold( true );
	nameFont.setPointSizeF( font().pointSizeF() * 2.0 );
	m_pName->setFont( nameFont );
	m_pSplash = new QLabel;
	m_pSplash->setObjectName( QStringLiteral( "homeSplash" ) );
	m_pSplash->setAlignment( Qt::AlignHCenter );
	m_pSplash->setWordWrap( true );
	QFont splashFont( QString::fromLatin1( TITLE_FONT ) );
	splashFont.setPointSizeF( font().pointSizeF() * 1.1 );
	m_pSplash->setFont( splashFont );
	auto *pMiddle = new QVBoxLayout;
	pMiddle->setSpacing( 4 );
	pMiddle->addWidget( m_pLogo, 1 );
	pMiddle->addWidget( m_pName );
	pMiddle->addWidget( m_pSplash );
	pMiddle->addSpacing( 8 );

	// What's new: this version's part of the changelog.
	QVBoxLayout *pNewsLayout = nullptr;
	QWidget *pNews = MakeCard( QStringLiteral( "homeChangelog" ), &pNewsLayout );
	m_pNewsCard = pNews;
	QString szChangelog;
	if ( QFile file{ QStringLiteral( ":/docs/CHANGELOG.md" ) }; file.open( QIODevice::ReadOnly ) )
		szChangelog = QString::fromUtf8( file.readAll() );
	const auto [ szHeading, szMarkdown ] = ChangelogSection( szChangelog, QString::fromUtf8( buildinfo::version ) );
	pNewsLayout->addWidget( CardTitle( tr( "What's New" ) ) );
	if ( !szHeading.isEmpty() )
	{
		auto *pVersion = new QLabel( szHeading );
		pVersion->setObjectName( QStringLiteral( "homeChangelogVersion" ) );
		pVersion->setWordWrap( true );
		QPalette dim = pVersion->palette();
		dim.setColor( QPalette::WindowText, dim.color( QPalette::PlaceholderText ) );
		pVersion->setPalette( dim );
		pNewsLayout->addWidget( pVersion );
	}
	m_pChangelog = new QTextBrowser;
	m_pChangelog->setObjectName( QStringLiteral( "homeChangelogText" ) );
	m_pChangelog->setOpenExternalLinks( true );
	m_pChangelog->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	Flatten( m_pChangelog );
	m_pChangelog->setMarkdown( szMarkdown.isEmpty() ? tr( "No changelog in this build." ) : szMarkdown );
	pNewsLayout->addWidget( m_pChangelog, 1 );

	// The game mounted, and where the project lives.
	QVBoxLayout *pAboutLayout = nullptr;
	QWidget *pAbout = MakeCard( QStringLiteral( "homeLinks" ), &pAboutLayout );
	auto *pAboutRow = new QHBoxLayout;
	pAboutRow->setSpacing( 6 );
	m_pGameIcon = new QLabel;
	m_pGameIcon->setObjectName( QStringLiteral( "homeGameIcon" ) );
	m_pGameText = new QLabel( tr( "No game mounted" ) );
	m_pGameText->setObjectName( QStringLiteral( "homeGameText" ) );
	pAboutRow->addWidget( m_pGameIcon );
	pAboutRow->addWidget( m_pGameText );
	pAboutRow->addStretch( 1 );
	const auto link = [ pAboutRow ]( const char *pszObject, const char *pszIcon, const QString &szTip ) {
		auto *pButton = new QToolButton;
		pButton->setObjectName( QLatin1String( pszObject ) );
		pButton->setAutoRaise( true );
		pButton->setIcon( ForegroundIcon( QIcon( QLatin1String( pszIcon ) ) ) );
		pButton->setIconSize( QSize( 20, 20 ) );
		pButton->setToolTip( szTip );
		pAboutRow->addWidget( pButton );
		return pButton;
	};
	const QString szDiscord = QString::fromLatin1( DISCORD_USER );
	QToolButton *pDiscord = link( "homeDiscord", ":/assets/icons/discord.svg", tr( "Discord: %1\nClick to copy the username" ).arg( szDiscord ) );
	connect( pDiscord, &QToolButton::clicked, pDiscord, [ pDiscord, szDiscord ] {
		QApplication::clipboard()->setText( szDiscord );
		QToolTip::showText( pDiscord->mapToGlobal( QPoint( 0, pDiscord->height() ) ), QCoreApplication::translate( "CHomePage", "Copied %1" ).arg( szDiscord ), pDiscord );
	} );
	const QString szGitHub = QString::fromLatin1( GITHUB_URL );
	QToolButton *pGitHub = link( "homeGitHub", ":/assets/icons/github.svg", tr( "GitHub" ) + u'\n' + szGitHub );
	connect( pGitHub, &QToolButton::clicked, pGitHub, [ szGitHub ] { QDesktopServices::openUrl( QUrl( szGitHub ) ); } );
	pAboutLayout->addLayout( pAboutRow );
	// Things to make, a workspace's at a time.
	QVBoxLayout *pNewLayout = nullptr;
	QWidget *pNewCard = MakeCard( QStringLiteral( "homeNew" ), &pNewLayout );
	m_pNewCard = pNewCard;
	pNewLayout->addWidget( CardTitle( tr( "New" ) ) );
	m_pNew = new CNewPanel;
	pNewLayout->addWidget( m_pNew );
	// A workspace's: its own kinds only, no workspaces to pick from.
	QVBoxLayout *pWorkspaceNewLayout = nullptr;
	m_pWorkspaceNewCard = MakeCard( QStringLiteral( "homeWorkspaceNew" ), &pWorkspaceNewLayout );
	pWorkspaceNewLayout->addWidget( CardTitle( tr( "New" ) ) );
	m_pWorkspaceNew = new CNewPanel;
	m_pWorkspaceNew->setObjectName( QStringLiteral( "workspaceNewPanel" ) );
	m_pWorkspaceNew->SetFixedWorkspace( {} );
	pWorkspaceNewLayout->addWidget( m_pWorkspaceNew );
	m_pWorkspaceNewCard->setSizePolicy( QSizePolicy::Preferred, QSizePolicy::Maximum ); // its few kinds, no more
	m_pWorkspaceNewCard->hide();

	// A workspace's settings, where the app's Home has its changelog.
	QVBoxLayout *pQuickLayout = nullptr;
	m_pQuickCard = MakeCard( QStringLiteral( "homeQuickSettings" ), &pQuickLayout );
	pQuickLayout->addWidget( CardTitle( tr( "Quick Settings" ) ) );
	m_pQuickList = new QWidget;
	m_pQuickList->setObjectName( QStringLiteral( "homeQuickSettingsList" ) );
	auto *pQuickList = new QVBoxLayout( m_pQuickList );
	pQuickList->setContentsMargins( 0, 0, 0, 0 );
	pQuickList->setSpacing( 4 );
	pQuickLayout->addWidget( m_pQuickList );
	pQuickLayout->addStretch( 1 );
	auto *pAll = new QPushButton( tr( "All Preferences…" ) );
	pAll->setObjectName( QStringLiteral( "homeAllPreferences" ) );
	connect( pAll, &QPushButton::clicked, this, &CHomePage::PreferencesRequested );
	auto *pAllRow = new QHBoxLayout;
	pAllRow->addStretch( 1 );
	pAllRow->addWidget( pAll );
	pQuickLayout->addLayout( pAllRow );
	m_pQuickCard->hide();

	// A workspace's own card (the Models home's model browser).
	QVBoxLayout *pSideLayout = nullptr;
	m_pSideCard = MakeCard( QStringLiteral( "homeSideCard" ), &pSideLayout );
	m_pSideTitle = CardTitle( {} );
	pSideLayout->addWidget( m_pSideTitle );
	m_pSideCard->hide();

	auto *pRight = new QVBoxLayout;
	m_pRight = pRight;
	pRight->setSpacing( 2 * SHADOW_SPREAD );
	pRight->addWidget( pNewCard );
	pRight->addWidget( m_pWorkspaceNewCard );
	pRight->addWidget( m_pSideCard, 3 );
	pRight->addWidget( pNews, 1 );
	pRight->addWidget( m_pQuickCard, 1 );
	pRight->addWidget( pAbout );

	m_Cards = { pRecent, pNewCard, m_pWorkspaceNewCard, m_pSideCard, pNews, m_pQuickCard, pAbout };

	// The columns sit in a splitter, so the right one can be made wider (the Models home's
	// browser) or narrower; its handles are the gaps between the cards.
	pRecent->setMinimumWidth( 260 );
	pNews->setMinimumWidth( 260 );
	m_pQuickCard->setMinimumWidth( 260 );
	m_pColumns = new CHomeColumns;
	m_pColumns->setObjectName( QStringLiteral( "homeColumns" ) );
	m_pColumns->setChildrenCollapsible( false );
	m_pColumns->setHandleWidth( 2 * SHADOW_SPREAD );
	for ( QLayout *pColumn : std::initializer_list<QLayout *>{ pLeft, pMiddle, pRight } )
	{
		auto *pHolder = new QWidget;
		pColumn->setContentsMargins( 0, 0, 0, 0 );
		pHolder->setLayout( pColumn );
		m_pColumns->addWidget( pHolder );
	}
	m_pColumns->widget( 1 )->setMinimumWidth( 120 );
	connect( m_pColumns, &QSplitter::splitterMoved, this, [ this ] {
		QVariantList sizes;
		for ( const int nSize : m_pColumns->sizes() )
			sizes.push_back( nSize );
		QSettings{}.setValue( QLatin1String( m_pSideWidget ? SIDE_COLUMNS_KEY : COLUMNS_KEY ), sizes );
		update();
	} );

	auto *pLayout = new QHBoxLayout( this );
	pLayout->setContentsMargins( 2 * SHADOW_SPREAD, 2 * SHADOW_SPREAD, 2 * SHADOW_SPREAD, 2 * SHADOW_SPREAD );
	pLayout->addWidget( m_pColumns );
	ApplyColumns();

	const int nView = QSettings{}.value( QLatin1String( VIEW_KEY ), static_cast<int>( RecentView_t::RECENT_VIEW_LIST ) ).toInt();
	SetView( nView >= 0 && nView <= static_cast<int>( RecentView_t::RECENT_VIEW_DETAILS ) ? static_cast<RecentView_t>( nView ) : RecentView_t::RECENT_VIEW_LIST );
	PickSplash();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CHomePage::SetEntries( const std::vector<RecentEntry_t> &entries )
{
	m_Entries.clear();
	for ( const RecentEntry_t &entry : entries )
	{
		if ( QFileInfo::exists( entry.m_szPath ) )
			m_Entries.push_back( entry );
	}
	Fill();
}

//-----------------------------------------------------------------------------
// Purpose: The list and the grid are the same widget in two modes; the details a table.
//-----------------------------------------------------------------------------
void CHomePage::SetView( RecentView_t nView )
{
	m_nView = nView;
	QSettings{}.setValue( QLatin1String( VIEW_KEY ), static_cast<int>( nView ) );
	if ( QAbstractButton *pButton = m_pViews->button( static_cast<int>( nView ) ) )
		pButton->setChecked( true );
	if ( nView == RecentView_t::RECENT_VIEW_GRID )
	{
		m_pList->setViewMode( QListView::IconMode );
		m_pList->setIconSize( QSize( 48, 48 ) );
		m_pList->setGridSize( QSize( 112, 96 ) );
		m_pList->setResizeMode( QListView::Adjust );
		m_pList->setMovement( QListView::Static );
		m_pList->setWordWrap( true );
		m_pList->setWrapping( true );
		m_pList->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	}
	else
	{
		m_pList->setViewMode( QListView::ListMode );
		m_pList->setIconSize( QSize( 16, 16 ) );
		m_pList->setGridSize( {} );
		m_pList->setWordWrap( false );
		m_pList->setWrapping( false );
		// The rows cut their text short to fit: nothing to scroll to sideways.
		m_pList->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	}
	m_pStack->setCurrentWidget( nView == RecentView_t::RECENT_VIEW_DETAILS ? static_cast<QWidget *>( m_pDetails ) : m_pList );
	Fill();
}

//-----------------------------------------------------------------------------
// Purpose: The entries the filter lets through, in the view shown.
//-----------------------------------------------------------------------------
void CHomePage::Fill()
{
	const QString szFilter = m_pFilter->text().trimmed();
	m_pList->clear();
	m_pDetails->clear();
	const bool bDetails = m_nView == RecentView_t::RECENT_VIEW_DETAILS;
	const bool bGrid = m_nView == RecentView_t::RECENT_VIEW_GRID;
	for ( const RecentEntry_t &entry : m_Entries )
	{
		const QFileInfo info{ entry.m_szPath };
		const QString szName = DisplayName( info );
		const QString szFolder = QDir::toNativeSeparators( info.absolutePath() );
		if ( !szFilter.isEmpty() && !szName.contains( szFilter, Qt::CaseInsensitive ) && !szFolder.contains( szFilter, Qt::CaseInsensitive ) )
			continue;
		if ( m_Workspace.m_pfnTakes && !m_Workspace.m_pfnTakes( entry.m_szPath ) )
			continue;
		const QIcon icon = info.isDir() ? FolderIcon() : FileIcon( info.fileName() );
		QString szTip = QDir::toNativeSeparators( entry.m_szPath );
		if ( entry.m_Opened.isValid() )
			szTip += u'\n' + tr( "Opened %1" ).arg( ShortDate( entry.m_Opened ) );
		if ( entry.m_Saved.isValid() )
			szTip += u'\n' + tr( "Edited here, saved %1" ).arg( ShortDate( entry.m_Saved ) );
		if ( bDetails )
		{
			auto *pItem = new CRecentItem( m_pDetails );
			pItem->setIcon( DETAILS_COLUMN_NAME, icon );
			pItem->setText( DETAILS_COLUMN_NAME, szName );
			pItem->setText( DETAILS_COLUMN_KIND, info.isDir() ? FolderKind() : FileKind( info.fileName() ) );
			pItem->setText( DETAILS_COLUMN_FOLDER, szFolder );
			pItem->setText( DETAILS_COLUMN_OPENED, ShortDate( entry.m_Opened ) );
			pItem->setData( DETAILS_COLUMN_OPENED, SORT_ROLE, entry.m_Opened );
			pItem->setText( DETAILS_COLUMN_SAVED, ShortDate( entry.m_Saved ) );
			pItem->setData( DETAILS_COLUMN_SAVED, SORT_ROLE, entry.m_Saved );
			pItem->setData( 0, PATH_ROLE, entry.m_szPath );
			for ( int i = 0; i < DETAILS_COLUMN_COUNT; i++ )
				pItem->setToolTip( i, szTip );
			continue;
		}
		auto *pItem = new QListWidgetItem( icon, szName, m_pList );
		pItem->setData( PATH_ROLE, entry.m_szPath );
		pItem->setData( FOLDER_ROLE, szFolder );
		pItem->setToolTip( szTip );
		if ( bGrid )
			pItem->setTextAlignment( Qt::AlignHCenter | Qt::AlignTop );
	}
	if ( bDetails )
	{
		for ( int i = 0; i < DETAILS_COLUMN_COUNT; i++ )
		{
			if ( i != DETAILS_COLUMN_FOLDER )
				m_pDetails->resizeColumnToContents( i );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CHomePage::SetOpenTabs( const std::vector<OpenTab_t> &tabs )
{
	m_Tabs = tabs;
	FillContinue();
}

//-----------------------------------------------------------------------------
// Purpose: The tabs under their workspaces' headings, or a plain list without workspaces
//          and on a workspace's Home (its own tabs only).
//-----------------------------------------------------------------------------
void CHomePage::FillContinue()
{
	const bool bOneWorkspace = !m_Workspace.m_szGroup.isEmpty();
	m_pContinue->clear();
	QHash<QString, QTreeWidgetItem *> groups;
	bool bGrouped = false;
	for ( const OpenTab_t &tab : m_Tabs )
	{
		if ( !tab.m_pTab || ( bOneWorkspace && tab.m_szGroup != m_Workspace.m_szGroup ) )
			continue;
		QTreeWidgetItem *pParent = nullptr;
		if ( !tab.m_szGroup.isEmpty() && !bOneWorkspace )
		{
			bGrouped = true;
			pParent = groups.value( tab.m_szGroup );
			if ( !pParent )
			{
				pParent = new QTreeWidgetItem( m_pContinue, { tab.m_szGroup } );
				pParent->setIcon( 0, tab.m_GroupIcon );
				pParent->setFlags( Qt::ItemIsEnabled );
				QFont font = pParent->font( 0 );
				font.setBold( true );
				pParent->setFont( 0, font );
				groups.insert( tab.m_szGroup, pParent );
			}
		}
		auto *pItem = pParent ? new QTreeWidgetItem( pParent, { tab.m_szText } ) : new QTreeWidgetItem( m_pContinue, { tab.m_szText } );
		pItem->setIcon( 0, tab.m_Icon );
		pItem->setToolTip( 0, tab.m_szText );
		pItem->setData( 0, TAB_ROLE, QVariant::fromValue( tab.m_pTab ) );
	}
	m_pContinue->setIndentation( bGrouped ? 14 : 0 );
	m_pContinue->expandAll();
	// The Continue tab only while there is something to go back to.
	const bool bAny = m_pContinue->topLevelItemCount() > 0;
	if ( !bAny && m_pTabBar->currentIndex() == HOME_TAB_CONTINUE )
		m_pTabBar->setCurrentIndex( HOME_TAB_RECENT );
	if ( m_pTabBar->isTabVisible( HOME_TAB_CONTINUE ) != bAny )
	{
		m_pTabBar->setTabVisible( HOME_TAB_CONTINUE, bAny );
		// The bar's width changes with it; its row isn't told otherwise.
		m_pTabBar->updateGeometry();
	}
	update();
}

//-----------------------------------------------------------------------------
// Purpose: The page becomes a workspace's Home (its logo and name, its files, tabs and
//          kinds, its settings in the changelog's place) or the app's again.
//-----------------------------------------------------------------------------
void CHomePage::SetWorkspace( HomeWorkspace_t workspace )
{
	m_Workspace = std::move( workspace );
	const bool bApp = m_Workspace.m_szGroup.isEmpty();
	m_pLogo->SetMark( bApp ? QLatin1String( APP_MARK ) : m_Workspace.m_szMark, bApp || m_Workspace.m_szSink.isEmpty() ? QLatin1String( APP_SINK ) : m_Workspace.m_szSink );
	// Only the app's Home has its name and a line under the logo: a workspace's logo stands
	// alone, centred in its column.
	m_pName->setVisible( bApp );
	m_pSplash->setVisible( bApp );
	m_pFilter->setPlaceholderText( bApp ? tr( "Filter recent files…" ) : tr( "Filter recent %1 files…" ).arg( m_Workspace.m_szGroup ) );
	m_pNewCard->setVisible( bApp );
	m_pOpen->setVisible( !bApp );
	m_pWorkspaceNewCard->setVisible( !bApp && CNewPanel::HasKinds( m_Workspace.m_szGroup ) );
	if ( !bApp )
		m_pWorkspaceNew->SetFixedWorkspace( m_Workspace.m_szGroup );
	m_pNewsCard->setVisible( bApp );
	m_pQuickCard->setVisible( !bApp );
	FillQuickSettings();
	Fill();
	FillContinue();
	update();
}

//-----------------------------------------------------------------------------
// Purpose: The card shows the widget given, the others it held hidden (they stay its
//          children, to show again).
//-----------------------------------------------------------------------------
void CHomePage::SetSideWidget( const QString &szTitle, QWidget *pWidget )
{
	if ( m_pSideWidget && m_pSideWidget != pWidget )
		m_pSideWidget->hide();
	m_pSideWidget = pWidget;
	m_pSideCard->setVisible( pWidget != nullptr );
	m_pRight->setStretchFactor( m_pQuickCard, pWidget ? 0 : 1 );
	if ( !pWidget )
	{
		ApplyColumns();
		update();
		return;
	}
	m_pSideTitle->setText( szTitle );
	// A browser wants room: the right column takes half the page from the logo, Quick Settings
	// only the height it needs.
	if ( pWidget->parentWidget() != m_pSideCard )
		m_pSideCard->layout()->addWidget( pWidget );
	if ( auto *pBox = qobject_cast<QBoxLayout *>( m_pSideCard->layout() ) )
		pBox->setStretchFactor( pWidget, 1 );
	pWidget->show();
	ApplyColumns();
	update();
}

//-----------------------------------------------------------------------------
// Purpose: The columns' widths: as last dragged for this kind of Home, else a share of the
//          page each (a workspace's own card takes half of it from the logo).
//-----------------------------------------------------------------------------
void CHomePage::ApplyColumns()
{
	const QVariantList kept = QSettings{}.value( QLatin1String( m_pSideWidget ? SIDE_COLUMNS_KEY : COLUMNS_KEY ) ).toList();
	QList<int> sizes;
	for ( const QVariant &value : kept )
		sizes.push_back( value.toInt() );
	if ( sizes.size() != 3 || std::any_of( sizes.begin(), sizes.end(), []( int n ) { return n <= 0; } ) )
		sizes = m_pSideWidget ? QList<int>{ 3000, 2000, 5000 } : QList<int>{ 3000, 4000, 3000 };
	m_pColumns->setSizes( sizes );
}

//-----------------------------------------------------------------------------
// Purpose: A box for each of the workspace's settings, showing it as it is now.
//-----------------------------------------------------------------------------
void CHomePage::FillQuickSettings()
{
	QLayout *pLayout = m_pQuickList->layout();
	while ( QLayoutItem *pItem = pLayout->takeAt( 0 ) )
	{
		delete pItem->widget();
		delete pItem;
	}
	for ( const QuickSetting_t &setting : m_Workspace.m_Settings )
	{
		auto *pBox = new QCheckBox( setting.m_szText );
		pBox->setToolTip( setting.m_szTip );
		pBox->setChecked( setting.m_pfnGet && setting.m_pfnGet() );
		if ( setting.m_pfnSet )
			connect( pBox, &QCheckBox::toggled, this, setting.m_pfnSet );
		else
			pBox->setEnabled( false );
		pLayout->addWidget( pBox );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The lines under the name: data/splashes.txt, one a line, // starting a comment.
//-----------------------------------------------------------------------------
QStringList CHomePage::SplashLines()
{
	QStringList lines;
	QFile file{ QStringLiteral( ":/data/splashes.txt" ) };
	if ( !file.open( QIODevice::ReadOnly ) )
		return lines;
	for ( const QString &szLine : QString::fromUtf8( file.readAll() ).split( u'\n' ) )
	{
		const QString szTrimmed = szLine.trimmed();
		if ( !szTrimmed.isEmpty() && !szTrimmed.startsWith( QLatin1String( "//" ) ) )
			lines.append( szTrimmed );
	}
	return lines;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CHomePage::GetSplash() const
{
	return m_pSplash->text();
}

//-----------------------------------------------------------------------------
// Purpose: Another line than the one shown, when there is another.
//-----------------------------------------------------------------------------
void CHomePage::PickSplash()
{
	static const QStringList lines = SplashLines();
	if ( lines.isEmpty() )
		return;
	QString szLine = m_pSplash->text();
	for ( int nTries = 0; nTries < 8 && ( szLine == m_pSplash->text() ); nTries++ )
		szLine = lines.at( QRandomGenerator::global()->bounded( static_cast<int>( lines.size() ) ) );
	m_pSplash->setText( szLine );
}

//-----------------------------------------------------------------------------
// Purpose: The section whose heading starts with the version, up to the next heading of its
//          level; the first section when none does.
//-----------------------------------------------------------------------------
std::pair<QString, QString> CHomePage::ChangelogSection( const QString &szChangelog, const QString &szVersion )
{
	const QStringList lines = szChangelog.split( u'\n' );
	int nStart = -1;
	int nFirst = -1;
	for ( int i = 0; i < lines.size(); i++ )
	{
		if ( !lines[ i ].startsWith( QLatin1String( "## " ) ) )
			continue;
		if ( nFirst < 0 )
			nFirst = i;
		const QString szHeading = lines[ i ].mid( 3 ).trimmed();
		if ( !szVersion.isEmpty() && ( szHeading == szVersion || szHeading.startsWith( szVersion + u' ' ) ) )
		{
			nStart = i;
			break;
		}
	}
	if ( nStart < 0 )
		nStart = nFirst;
	if ( nStart < 0 )
		return {};
	QStringList body;
	for ( int i = nStart + 1; i < lines.size() && !lines[ i ].startsWith( QLatin1String( "## " ) ); i++ )
		body.append( lines[ i ] );
	return { lines[ nStart ].mid( 3 ).trimmed(), body.join( u'\n' ).trimmed() };
}

//-----------------------------------------------------------------------------
// Purpose: Each visit, another line under the name.
//-----------------------------------------------------------------------------
void CHomePage::showEvent( QShowEvent *pEvent )
{
	QWidget::showEvent( pEvent );
	PickSplash();
	FillQuickSettings(); // changed elsewhere since
}

//-----------------------------------------------------------------------------
// Purpose: The cards, each over a soft shadow a little below it, so they look lifted off
//          the page.
//-----------------------------------------------------------------------------
void CHomePage::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	m_pLogo->PaintLogo( painter, QRectF( rect() ).center() );
	painter.setRenderHint( QPainter::Antialiasing );
	// The lists' own base colour (item views can have a palette of their own), so a card and
	// what it holds are one panel.
	for ( const QWidget *pCard : m_Cards )
		if ( pCard->isVisible() )
			PaintCard( painter, QRectF( QRect( pCard->mapTo( this, QPoint() ), pCard->size() ) ).adjusted( 0.5, 0.5, -0.5, -0.5 ), rect(), m_pList->palette().brush( QPalette::Base ), palette().color( QPalette::Mid ) );
}

//-----------------------------------------------------------------------------
// Purpose: A recent file's right-click: open it, its folder, its path, or leave the list.
//-----------------------------------------------------------------------------
void CHomePage::ShowMenu( const QString &szPath, const QPoint &globalAt )
{
	if ( szPath.isEmpty() )
		return;
	QMenu menu;
	menu.addAction( tr( "Open" ), this, [ this, szPath ] { emit OpenRequested( szPath ); } );
	menu.addAction( tr( "Open Containing Folder" ), this, [ szPath ] {
		QDesktopServices::openUrl( QUrl::fromLocalFile( QFileInfo( szPath ).absolutePath() ) );
	} );
	menu.addAction( tr( "Copy Path" ), this, [ szPath ] { QApplication::clipboard()->setText( QDir::toNativeSeparators( szPath ) ); } );
	menu.addSeparator();
	menu.addAction( tr( "Remove from Recent" ), this, [ this, szPath ] { emit RemoveRequested( szPath ); } );
	menu.exec( globalAt );
}

//-----------------------------------------------------------------------------
// Purpose: The game card's left side: the game's icon and what it holds.
//-----------------------------------------------------------------------------
void CHomePage::SetGame( const QIcon &icon, const QString &szText, const QString &szTip )
{
	m_pGameIcon->setPixmap( icon.isNull() ? QPixmap{} : icon.pixmap( QSize( 20, 20 ), devicePixelRatioF() ) );
	m_pGameIcon->setVisible( !icon.isNull() );
	m_pGameIcon->setToolTip( szTip );
	m_pGameText->setText( szText );
	m_pGameText->setToolTip( szTip );
}
