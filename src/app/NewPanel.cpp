//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See NewPanel.h.
//
//===========================================================================//
#include "NewPanel.h"

#include <algorithm>
#include <iterator>

#include <QButtonGroup>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

#include "HomePage.h"
#include "TabGroups.h"

namespace
{

// The workspace the list was last narrowed to.
constexpr char WORKSPACE_KEY[] = "new/workspace";
constexpr int KIND_ROLE = Qt::UserRole;

// A kind: its name, the workspace its tab opens in (a CTabGroups kind), and what its name
// field takes.
struct NewKind_t
{
	NewFile_t m_nKind;
	const char *m_pszName;
	const char *m_pszGroup;
	const char *m_pszPlaceholder; // nullptr: "Optional"
	bool m_bNameRequired = false;
	bool m_bAsksName = true;
	bool m_bImport = false; // asks for files next: its button reads "Import…"
};

constexpr NewKind_t KINDS[] = {
	{ NewFile_t::NEW_FILE_MAP, QT_TRANSLATE_NOOP( "CNewPanel", "Map (VMF)" ), "Maps", nullptr },
	{ NewFile_t::NEW_FILE_PARTICLES, QT_TRANSLATE_NOOP( "CNewPanel", "Particle file (PCF)" ), "Particles", nullptr },
	{ NewFile_t::NEW_FILE_SKY, QT_TRANSLATE_NOOP( "CNewPanel", "Skybox" ), "Skies", nullptr },
	{ NewFile_t::NEW_FILE_DETAILS, QT_TRANSLATE_NOOP( "CNewPanel", "Detail file (VBSP)" ), "Details", "detail.vbsp" },
	{ NewFile_t::NEW_FILE_SOUNDSCAPE, QT_TRANSLATE_NOOP( "CNewPanel", "Soundscape" ), "Sounds", QT_TRANSLATE_NOOP( "CNewPanel", "Required" ), true },
	{ NewFile_t::NEW_FILE_SOUNDSCRIPT, QT_TRANSLATE_NOOP( "CNewPanel", "Soundscript" ), "Sounds", QT_TRANSLATE_NOOP( "CNewPanel", "Required" ), true },
	{ NewFile_t::NEW_FILE_SCRIPT, QT_TRANSLATE_NOOP( "CNewPanel", "Script" ), "Scripts", "script.nut" },
	{ NewFile_t::NEW_FILE_STRIPPER, QT_TRANSLATE_NOOP( "CNewPanel", "Stripper config" ), "Scripts", QT_TRANSLATE_NOOP( "CNewPanel", "The map's name" ), true },
	{ NewFile_t::NEW_FILE_TEXTURE, QT_TRANSLATE_NOOP( "CNewPanel", "Import Images" ), "Textures", nullptr, false, true, true },
	{ NewFile_t::NEW_FILE_BATCH, QT_TRANSLATE_NOOP( "CNewPanel", "Import Folder" ), "Textures", nullptr, false, false, true },
};

//-----------------------------------------------------------------------------
// Purpose: A kind's entry, by what it makes.
//-----------------------------------------------------------------------------
const NewKind_t *Find( int nKind )
{
	for ( const NewKind_t &kind : KINDS )
		if ( static_cast<int>( kind.m_nKind ) == nKind )
			return &kind;
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: A workspace's name as the strip shows it.
//-----------------------------------------------------------------------------
QString GroupName( const char *pszGroup )
{
	return QCoreApplication::translate( "CTabGroups", pszGroup );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The kinds on the left, the name and Create under them; the workspaces' icons in a
//          column on the right, All at the top.
//-----------------------------------------------------------------------------
CNewPanel::CNewPanel( QWidget *pParent )
	: QWidget( pParent )
{
	setObjectName( QStringLiteral( "newPanel" ) );

	m_pKinds = new QListWidget;
	m_pKinds->setObjectName( QStringLiteral( "newKinds" ) );
	m_pKinds->setFrameShape( QFrame::NoFrame );
	m_pKinds->viewport()->setAutoFillBackground( false );
	m_pKinds->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	m_pKinds->setTextElideMode( Qt::ElideMiddle );
	m_pKinds->setIconSize( QSize( 16, 16 ) );
	connect( m_pKinds, &QListWidget::currentItemChanged, this, &CNewPanel::Update );
	connect( m_pKinds, &QListWidget::itemActivated, this, &CNewPanel::Create );

	m_pName = new QLineEdit;
	m_pName->setObjectName( QStringLiteral( "newName" ) );
	m_pName->setClearButtonEnabled( true );
	connect( m_pName, &QLineEdit::textChanged, this, &CNewPanel::Update );
	connect( m_pName, &QLineEdit::returnPressed, this, &CNewPanel::Create );
	m_pCreate = new QPushButton;
	m_pCreate->setObjectName( QStringLiteral( "newCreate" ) );
	connect( m_pCreate, &QPushButton::clicked, this, &CNewPanel::Create );
	auto *pNameRow = new QHBoxLayout;
	pNameRow->setSpacing( 6 );
	pNameRow->addWidget( m_pName, 1 );
	pNameRow->addWidget( m_pCreate );

	auto *pLeft = new QVBoxLayout;
	pLeft->setContentsMargins( 0, 0, 0, 0 );
	pLeft->setSpacing( 6 );
	pLeft->addWidget( m_pKinds, 1 );
	pLeft->addLayout( pNameRow );

	// One button a workspace that has something to make, in the strip's order.
	m_pWorkspaces = new QButtonGroup( this );
	m_pWorkspaces->setExclusive( true );
	m_pWorkspaceColumn = new QWidget;
	auto *pRight = new QVBoxLayout( m_pWorkspaceColumn );
	pRight->setContentsMargins( 0, 0, 0, 0 );
	pRight->setSpacing( 2 );
	QStringList groups{ QString{} };
	for ( const NewKind_t &kind : KINDS )
		if ( !groups.contains( GroupName( kind.m_pszGroup ) ) )
			groups << GroupName( kind.m_pszGroup );
	for ( const QString &szGroup : groups )
	{
		auto *pButton = new QToolButton;
		pButton->setObjectName( szGroup.isEmpty() ? QStringLiteral( "newWorkspaceAll" ) : QStringLiteral( "newWorkspace" ) + szGroup );
		pButton->setAutoRaise( true );
		pButton->setCheckable( true );
		pButton->setIcon( CTabGroups::IconOf( szGroup.isEmpty() ? QString::fromLatin1( CTabGroups::ALL ) : szGroup ) );
		pButton->setIconSize( QSize( 20, 20 ) );
		pButton->setToolTip( szGroup.isEmpty() ? tr( "Everything" ) : szGroup );
		m_pWorkspaces->addButton( pButton );
		connect( pButton, &QToolButton::clicked, this, [ this, szGroup ] {
			SetWorkspace( szGroup );
			QSettings{}.setValue( QLatin1String( WORKSPACE_KEY ), szGroup );
		} );
		pRight->addWidget( pButton );
	}
	pRight->addStretch( 1 );

	auto *pLayout = new QHBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->setSpacing( 6 );
	pLayout->addLayout( pLeft, 1 );
	pLayout->addWidget( m_pWorkspaceColumn );

	SetWorkspace( QSettings{}.value( QLatin1String( WORKSPACE_KEY ) ).toString() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CNewPanel::SetWorkspace( const QString &szGroup )
{
	bool bKnown = false;
	for ( const NewKind_t &kind : KINDS )
		bKnown |= GroupName( kind.m_pszGroup ) == szGroup;
	m_szWorkspace = bKnown ? szGroup : QString{};
	const QString szObject = m_szWorkspace.isEmpty() ? QStringLiteral( "newWorkspaceAll" ) : QStringLiteral( "newWorkspace" ) + m_szWorkspace;
	for ( QAbstractButton *pButton : m_pWorkspaces->buttons() )
		pButton->setChecked( pButton->objectName() == szObject );
	Fill();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CNewPanel::SetFixedWorkspace( const QString &szGroup )
{
	m_bFixed = true;
	m_pWorkspaceColumn->hide();
	SetWorkspace( szGroup );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CNewPanel::HasKinds( const QString &szGroup )
{
	return std::ranges::any_of( KINDS, [ & ]( const NewKind_t &kind ) { return GroupName( kind.m_pszGroup ) == szGroup; } );
}

//-----------------------------------------------------------------------------
// Purpose: The kinds the workspace has, the one picked before kept if it is among them.
//-----------------------------------------------------------------------------
void CNewPanel::Fill()
{
	const QListWidgetItem *pCurrent = m_pKinds->currentItem();
	const int nKeep = pCurrent ? pCurrent->data( KIND_ROLE ).toInt() : -1;
	m_pKinds->clear();
	for ( const NewKind_t &kind : KINDS )
	{
		const QString szGroup = GroupName( kind.m_pszGroup );
		if ( !m_szWorkspace.isEmpty() && szGroup != m_szWorkspace )
			continue;
		auto *pItem = new QListWidgetItem( CTabGroups::IconOf( szGroup ), tr( kind.m_pszName ), m_pKinds );
		pItem->setData( KIND_ROLE, static_cast<int>( kind.m_nKind ) );
		pItem->setToolTip( szGroup );
		if ( static_cast<int>( kind.m_nKind ) == nKeep )
			m_pKinds->setCurrentItem( pItem );
	}
	if ( !m_pKinds->currentItem() && m_pKinds->count() > 0 )
		m_pKinds->setCurrentRow( 0 );
	// Tall enough for all of them, so narrowing it doesn't make the card jump; kept to one
	// workspace, just its own.
	const int nRows = m_bFixed ? std::max( 1, m_pKinds->count() ) : static_cast<int>( std::size( KINDS ) );
	m_pKinds->setMinimumHeight( std::max( 1, m_pKinds->sizeHintForRow( 0 ) ) * nRows + 4 );
	m_pKinds->setMaximumHeight( m_bFixed ? m_pKinds->minimumHeight() : QWIDGETSIZE_MAX );
	updateGeometry();
	Update();
}

//-----------------------------------------------------------------------------
// Purpose: The name field and the button for the kind picked.
//-----------------------------------------------------------------------------
void CNewPanel::Update()
{
	const QListWidgetItem *pItem = m_pKinds->currentItem();
	const NewKind_t *pKind = pItem ? Find( pItem->data( KIND_ROLE ).toInt() ) : nullptr;
	m_pName->setVisible( !pKind || pKind->m_bAsksName );
	m_pName->setPlaceholderText( pKind && pKind->m_pszPlaceholder ? tr( pKind->m_pszPlaceholder ) : tr( "Name (optional)" ) );
	m_pCreate->setText( pKind && pKind->m_bImport ? tr( "Import…" ) : tr( "Create" ) );
	const QString szName = m_pName->text().trimmed();
	static const QRegularExpression invalid( QStringLiteral( R"([/\\:*?"<>|])" ) );
	m_pCreate->setEnabled( pKind && ( !pKind->m_bAsksName || ( ( !pKind->m_bNameRequired || !szName.isEmpty() ) && !invalid.match( szName ).hasMatch() ) ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CNewPanel::Create()
{
	const QListWidgetItem *pItem = m_pKinds->currentItem();
	if ( !pItem || !m_pCreate->isEnabled() )
	{
		m_pName->setFocus();
		return;
	}
	const QString szName = m_pName->isVisible() ? m_pName->text().trimmed() : QString{};
	m_pName->clear();
	emit CreateRequested( static_cast<NewFile_t>( pItem->data( KIND_ROLE ).toInt() ), szName );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CNewPanel::SetKind( NewFile_t nKind )
{
	if ( const NewKind_t *pKind = Find( static_cast<int>( nKind ) ); !m_bFixed && pKind && !m_szWorkspace.isEmpty() && GroupName( pKind->m_pszGroup ) != m_szWorkspace )
		SetWorkspace( {} );
	for ( int i = 0; i < m_pKinds->count(); ++i )
		if ( m_pKinds->item( i )->data( KIND_ROLE ).toInt() == static_cast<int>( nKind ) )
			m_pKinds->setCurrentRow( i );
	FocusName();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CNewPanel::FocusName()
{
	if ( m_pName->isVisible() )
		m_pName->setFocus();
	else
		m_pKinds->setFocus();
}

//-----------------------------------------------------------------------------
// Purpose: A popup with no frame of its own: the card it paints is its frame. Making
//          something closes it.
//-----------------------------------------------------------------------------
CNewPopup::CNewPopup( QWidget *pParent )
	: QWidget( pParent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint )
{
	setObjectName( QStringLiteral( "newFilePopup" ) );
	setAttribute( Qt::WA_TranslucentBackground );
	m_pPanel = new CNewPanel;
	auto *pTitle = new QLabel( tr( "New" ) );
	QFont font = pTitle->font();
	font.setBold( true );
	font.setPointSizeF( font.pointSizeF() * 1.15 );
	pTitle->setFont( font );
	auto *pLayout = new QVBoxLayout( this );
	// Room round the card for its shadow.
	pLayout->setContentsMargins( HOME_CARD_SHADOW + 10, HOME_CARD_SHADOW + 8, HOME_CARD_SHADOW + 10, HOME_CARD_SHADOW + 10 );
	pLayout->setSpacing( 6 );
	pLayout->addWidget( pTitle );
	pLayout->addWidget( m_pPanel );
	connect( m_pPanel, &CNewPanel::CreateRequested, this, &QWidget::close );
	resize( 460, 320 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CNewPopup::ShowOver( QWidget *pWindow )
{
	const QRect area = pWindow->rect();
	QRect frame( QPoint{}, size() );
	frame.moveCenter( pWindow->mapToGlobal( area.center() ) );
	move( frame.topLeft() );
	show();
	m_pPanel->FocusName();
}

//-----------------------------------------------------------------------------
// Purpose: A card as Home draws them. A popup's fill is solid, whatever the theme lets
//          through: nothing of the window under it should show.
//-----------------------------------------------------------------------------
void CNewPopup::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	painter.setRenderHint( QPainter::Antialiasing );
	QColor fill = palette().color( QPalette::Base );
	fill.setAlpha( 255 );
	const QRectF card = QRectF( rect() ).adjusted( HOME_CARD_SHADOW + 0.5, HOME_CARD_SHADOW + 0.5, -HOME_CARD_SHADOW - 0.5, -HOME_CARD_SHADOW - 0.5 );
	PaintCard( painter, card, rect(), fill, palette().color( QPalette::Mid ) );
}
