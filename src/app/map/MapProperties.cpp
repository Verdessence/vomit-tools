//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapProperties.h.
//
//===========================================================================//
#include "MapProperties.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <optional>
#include <set>

#include <QClipboard>
#include <QColorDialog>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPainter>
#include <QStackedWidget>
#include <QPixmap>
#include <QComboBox>
#include <QDialog>
#include <QTextBrowser>
#include <QGuiApplication>
#include <QAbstractItemView>
#include <QKeyEvent>
#include <QMenu>
#include <QCompleter>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeySequence>
#include <QShortcut>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include "kv1/Kv1.h"
#include "map/MapNamePicker.h"
#include "map/MapModelProperties.h"
#include "map/DispEdit.h"
#include "map/Instance.h"
#include "CodeEdit.h"
#include "FileDialogs.h"
#include "Preferences.h"
#include "util/Numbers.h"

namespace
{

constexpr int ROLE_ROW = Qt::UserRole;        // the sheet's row (or output) the item shows
constexpr int ROLE_VALUE = Qt::UserRole + 1;  // a key's value as stored, behind a choice's name
constexpr int ROLE_DISPLACEMENT = Qt::UserRole + 3;
constexpr int ROLE_OBJECT = Qt::UserRole + 2; // an output's entity
constexpr int ROLE_GROUP = Qt::UserRole + 4;  // a group header's name (its rows are its children)
// A group header's row: past every sheet's rows, so nothing takes it for a key.
constexpr qulonglong NO_ROW = ~qulonglong{ 0 };

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString FromStd( const std::string &sz )
{
	return QString::fromUtf8( sz.data(), static_cast<qsizetype>( sz.size() ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString FromView( std::string_view sz )
{
	return QString::fromUtf8( sz.data(), static_cast<qsizetype>( sz.size() ) );
}

//-----------------------------------------------------------------------------
// Purpose: Whether a key's FGD type is a colour: color255 ("255 128 0", a brightness after it
//          for lights) or color1 ("1 0.5 0").
//-----------------------------------------------------------------------------
bool IsColorType( const std::string &szType )
{
	return szType == "color255" || szType == "color1";
}

//-----------------------------------------------------------------------------
// Purpose: The colour a value's first three numbers give, and what follows them.
//-----------------------------------------------------------------------------
std::optional<std::pair<QColor, QString>> ParseColor( const QString &szValue, bool bUnit )
{
	const QStringList parts = szValue.simplified().split( QLatin1Char( ' ' ), Qt::SkipEmptyParts );
	if ( parts.size() < 3 )
		return std::nullopt;
	std::array<int, 3> channels{};
	for ( std::size_t i = 0; i < 3; i++ )
	{
		bool bOk = false;
		const double fl = parts[ static_cast<qsizetype>( i ) ].toDouble( &bOk );
		if ( !bOk )
			return std::nullopt;
		channels[ i ] = std::clamp( static_cast<int>( std::lround( bUnit ? fl * 255.0 : fl ) ), 0, 255 );
	}
	return std::pair{ QColor( channels[ 0 ], channels[ 1 ], channels[ 2 ] ), parts.mid( 3 ).join( QLatin1Char( ' ' ) ) };
}

//-----------------------------------------------------------------------------
// Purpose: A colour written back as the key's type has it, with what followed it before.
//-----------------------------------------------------------------------------
QString FormatColor( const QColor &color, bool bUnit, const QString &szRest )
{
	auto channel = [ bUnit ]( int n ) { return bUnit ? QString::number( n / 255.0, 'g', 4 ) : QString::number( n ); };
	QString sz = QStringLiteral( "%1 %2 %3" ).arg( channel( color.red() ), channel( color.green() ), channel( color.blue() ) );
	if ( !szRest.isEmpty() )
		sz += QLatin1Char( ' ' ) + szRest;
	return sz;
}

//-----------------------------------------------------------------------------
// Purpose: A list with a header row.
//-----------------------------------------------------------------------------
QTreeWidget *MakeList( const QString &szName, const QStringList &columns )
{
	auto *pList = new QTreeWidget;
	pList->setObjectName( szName );
	pList->setColumnCount( static_cast<int>( columns.size() ) );
	pList->setHeaderLabels( columns );
	pList->setHeaderHidden( columns.size() < 2 );
	pList->setRootIsDecorated( false );
	pList->setUniformRowHeights( true );
	pList->setAlternatingRowColors( true );
	pList->header()->setStretchLastSection( true );
	pList->setEditTriggers( QAbstractItemView::DoubleClicked | QAbstractItemView::SelectedClicked | QAbstractItemView::EditKeyPressed );
	return pList;
}

//-----------------------------------------------------------------------------
// Purpose: Outputs and inputs sort by the header clicked (a third click puts them back in the
//          map's order); numbers by value, words ignoring case, ties in the map's order.
//-----------------------------------------------------------------------------
class CConnectionItem : public QTreeWidgetItem
{
public:
	using QTreeWidgetItem::QTreeWidgetItem;

	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	bool operator<( const QTreeWidgetItem &other ) const override
	{
		const qulonglong nRow = data( 0, ROLE_ROW ).toULongLong();
		const qulonglong nOtherRow = other.data( 0, ROLE_ROW ).toULongLong();
		const int nColumn = treeWidget() ? treeWidget()->header()->sortIndicatorSection() : -1;
		if ( nColumn < 0 || nColumn >= columnCount() )
			return nRow < nOtherRow;
		// Qt sorts descending by asking the other way round: ties then keep the map's order
		// only if they are answered the other way round too.
		const bool bDescending = treeWidget()->header()->sortIndicatorOrder() == Qt::DescendingOrder;
		const bool bRowFirst = bDescending ? nRow > nOtherRow : nRow < nOtherRow;
		bool bNumber = false;
		bool bOtherNumber = false;
		const double flValue = text( nColumn ).toDouble( &bNumber );
		const double flOther = other.text( nColumn ).toDouble( &bOtherNumber );
		if ( bNumber && bOtherNumber && flValue != flOther )
			return flValue < flOther;
		if ( const int nOrder = text( nColumn ).compare( other.text( nColumn ), Qt::CaseInsensitive ); nOrder != 0 && !( bNumber && bOtherNumber ) )
			return nOrder < 0;
		return bRowFirst;
	}
};

//-----------------------------------------------------------------------------
// Purpose: An outputs or inputs list that sorts by its header, starting in the map's order.
//-----------------------------------------------------------------------------
QTreeWidget *MakeConnectionList( const QString &szName, const QStringList &columns )
{
	QTreeWidget *pList = MakeList( szName, columns );
	pList->header()->setSortIndicatorClearable( true );
	pList->header()->setSortIndicator( -1, Qt::AscendingOrder );
	pList->setSortingEnabled( true );
	QObject::connect( pList->header(), &QHeaderView::sortIndicatorChanged, pList, [ pList ]( int nColumn ) {
		// Unsorted: the rows go back to the map's order, which the items' order then follows.
		if ( nColumn < 0 )
			pList->invisibleRootItem()->sortChildren( 0, Qt::AscendingOrder );
	} );
	return pList;
}

//-----------------------------------------------------------------------------
// Purpose: A list with buttons under it.
//-----------------------------------------------------------------------------
QWidget *WithButtons( QTreeWidget *pList, const std::vector<QPushButton *> &buttons )
{
	auto *pPage = new QWidget;
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->setContentsMargins( 2, 2, 2, 2 );
	pLayout->addWidget( pList, 1 );
	auto *pRow = new QHBoxLayout;
	pRow->addStretch( 1 );
	for ( QPushButton *pButton : buttons )
	{
		pRow->addWidget( pButton );
	}
	pLayout->addLayout( pRow );
	return pPage;
}

// The outputs' text: its keys, in the order they are written.
constexpr const char *OUTPUT_TEXT_KEYS[] = { "output", "target", "input", "parameter", "delay", "refires" };
// The targets every output may name besides the map's entities.
constexpr const char *SPECIAL_TARGETS[] = { "!self", "!activator", "!caller", "!player", "!pvsplayer", "!picker" };

//-----------------------------------------------------------------------------
// Purpose: Refires as the list shows them: -1 for every time, else how many times after the
//          first (0: only once). The file keeps how many times in all.
//-----------------------------------------------------------------------------
int RefiresOf( int nTimes )
{
	return nTimes < 0 ? -1 : std::max( 0, nTimes - 1 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int TimesOf( int nRefires )
{
	return nRefires < 0 ? -1 : nRefires + 1;
}

//-----------------------------------------------------------------------------
// Purpose: A string as JSON writes it, quotes and escapes included.
//-----------------------------------------------------------------------------
QString Quoted( const QString &szText )
{
	QString szArray = QString::fromUtf8( QJsonDocument( QJsonArray{ szText } ).toJson( QJsonDocument::Compact ) );
	return szArray.mid( 1, szArray.size() - 2 );
}

// The outputs' text in colour: keys, strings, numbers.
class COutputTextHighlighter final : public CCodeHighlighter
{
public:
	using CCodeHighlighter::CCodeHighlighter;

protected:
	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	void highlightBlock( const QString &szText ) override
	{
		static const QRegularExpression string( QStringLiteral( R"re("(?:[^"\\]|\\.)*"(\s*:)?)re" ) );
		static const QRegularExpression number( QStringLiteral( R"(-?\b\d+(\.\d+)?\b)" ) );
		for ( auto it = number.globalMatch( szText ); it.hasNext(); )
		{
			const QRegularExpressionMatch match = it.next();
			setFormat( static_cast<int>( match.capturedStart() ), static_cast<int>( match.capturedLength() ), Format( Colors().m_Number ) );
		}
		for ( auto it = string.globalMatch( szText ); it.hasNext(); )
		{
			const QRegularExpressionMatch match = it.next();
			const bool bKey = match.capturedLength( 1 ) > 0;
			setFormat( static_cast<int>( match.capturedStart() ), static_cast<int>( match.capturedLength() ), Format( bKey ? Colors().m_Key : Colors().m_String ) );
		}
	}
};

//-----------------------------------------------------------------------------
// Purpose: Tab in a line with a completer, as a shell's menu completion: the suggestions for
//          what is typed, the first put in, each Tab after it the next (Shift+Tab back); a lone
//          one is taken outright, and with none Tab moves on as usual. Follows the line's
//          completer, which may be replaced.
//-----------------------------------------------------------------------------
class CTabCompletion : public QObject
{
public:
	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	explicit CTabCompletion( QLineEdit &line )
		: QObject( &line ),
		  m_Line( line )
	{
		line.installEventFilter( this );
	}

	//-----------------------------------------------------------------------------
	// Purpose: The completer's popup has the keyboard while it shows, so it is watched too
	//          (after the completer's own filter, so this one sees Tab first).
	//-----------------------------------------------------------------------------
	void Follow( QCompleter &completer ) { completer.popup()->installEventFilter( this ); }

	//-----------------------------------------------------------------------------
	// Purpose: One Tab (or Shift+Tab back): false when there is nothing to complete, so Tab
	//          does what it would have.
	//-----------------------------------------------------------------------------
	bool Complete( bool bBackward )
	{
		QCompleter *pCompleter = m_Line.completer();
		if ( !pCompleter || m_Line.isReadOnly() )
			return false;
		QAbstractItemView *pPopup = pCompleter->popup();
		if ( !pPopup->isVisible() )
		{
			pCompleter->setCompletionPrefix( m_Line.text() );
			const int nCount = pCompleter->completionCount();
			if ( nCount == 0 )
				return false;
			if ( nCount == 1 )
			{
				const QString szOnly = pCompleter->completionModel()->index( 0, 0 ).data().toString();
				// Already whole: Tab moves on.
				if ( szOnly == m_Line.text() )
					return false;
				m_Line.setText( szOnly );
				return true;
			}
			pCompleter->complete();
			Select( *pCompleter, bBackward ? nCount - 1 : 0 );
			return true;
		}
		const int nCount = pCompleter->completionCount();
		if ( nCount == 0 )
			return false;
		const QModelIndex current = pPopup->currentIndex();
		const int nRow = current.isValid() ? ( current.row() + ( bBackward ? nCount - 1 : 1 ) ) % nCount : ( bBackward ? nCount - 1 : 0 );
		Select( *pCompleter, nRow );
		return true;
	}

	// Tab or Shift+Tab, without Ctrl or Alt.
	[[nodiscard]] static bool IsTab( const QEvent &event )
	{
		if ( event.type() != QEvent::KeyPress )
			return false;
		const auto &key = static_cast<const QKeyEvent &>( event );
		return ( key.key() == Qt::Key_Tab || key.key() == Qt::Key_Backtab ) && !( key.modifiers() & ( Qt::ControlModifier | Qt::AltModifier ) );
	}

protected:
	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	bool eventFilter( QObject *pObject, QEvent *pEvent ) override
	{
		if ( !IsTab( *pEvent ) )
			return false;
		const QCompleter *pCompleter = m_Line.completer();
		if ( !pCompleter || ( pObject != &m_Line && pObject != pCompleter->popup() ) )
			return false;
		return Complete( static_cast<QKeyEvent *>( pEvent )->key() == Qt::Key_Backtab );
	}

private:
	//-----------------------------------------------------------------------------
	// Purpose: A suggestion picked out in the popup and put in the line.
	//-----------------------------------------------------------------------------
	void Select( QCompleter &completer, int nRow )
	{
		const QModelIndex index = completer.completionModel()->index( nRow, 0 );
		completer.popup()->setCurrentIndex( index );
		m_Line.setText( index.data().toString() );
	}

	QLineEdit &m_Line;
};

//-----------------------------------------------------------------------------
// Purpose: Every automatic visgroup that holds the object itself, as its path under Auto
//          ("Brush Entities / func_door").
//-----------------------------------------------------------------------------
void AutoVisgroupsOf( const vt::map::AutoVisgroup_t &group, std::uint32_t nObject, const QString &szPath, QStringList &paths )
{
	if ( std::ranges::binary_search( group.m_Objects, nObject ) && !szPath.isEmpty() )
		paths << szPath;
	for ( const vt::map::AutoVisgroup_t &child : group.m_Children )
	{
		const QString szName = QString::fromStdString( child.m_szName );
		AutoVisgroupsOf( child, nObject, szPath.isEmpty() ? szName : szPath + QStringLiteral( " / " ) + szName, paths );
	}
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CPropertyDelegate::CPropertyDelegate( CMapProperties &panel, QTreeWidget &list )
	: QStyledItemDelegate( &list ),
	  m_Panel( panel ),
	  m_List( list )
{
}

//-----------------------------------------------------------------------------
// Purpose: The outputs' and inputs' cells with a line down their right and along their
//          bottom; the keys keep their own look.
//-----------------------------------------------------------------------------
void CPropertyDelegate::paint( QPainter *pPainter, const QStyleOptionViewItem &option, const QModelIndex &index ) const
{
	QStyledItemDelegate::paint( pPainter, option, index );
	if ( &m_List == m_Panel.GetKeys() )
		return;
	QColor line = option.palette.color( QPalette::Mid );
	line.setAlphaF( 0.6f );
	pPainter->save();
	pPainter->setPen( line );
	pPainter->drawLine( option.rect.topRight(), option.rect.bottomRight() );
	pPainter->drawLine( option.rect.bottomLeft(), option.rect.bottomRight() );
	pPainter->restore();
}

//-----------------------------------------------------------------------------
// Purpose: A combo for a choice, a line for anything else.
//-----------------------------------------------------------------------------
QWidget *CPropertyDelegate::createEditor( QWidget *pParent, const QStyleOptionViewItem &, const QModelIndex &index ) const
{
	const auto nRow = static_cast<std::size_t>( index.data( ROLE_ROW ).toULongLong() );
	// With SmartEdit the left column holds the game data's word for a key ("Name" for
	// targetname): not a key to rename to, as Hammer has it.
	if ( &m_List == m_Panel.GetKeys() && index.column() == 0 && m_Panel.IsSmartEdit() )
		return nullptr;
	const std::vector<std::pair<std::string, std::string>> choices = &m_List == m_Panel.GetKeys() ? m_Panel.GetKeyChoices( nRow ) : m_Panel.GetOutputChoices( nRow, index.column() );
	if ( choices.empty() )
	{
		auto *pLine = new QLineEdit( pParent );
		if ( &m_List == m_Panel.GetKeys() && index.column() == 1 )
			connect( pLine, &QLineEdit::textChanged, &m_Panel, [ this, nRow ]( const QString &szValue ) { m_Panel.PreviewSides( nRow, szValue ); } );
		return pLine;
	}
	auto *pCombo = new QComboBox( pParent );
	pCombo->setEditable( true );
	pCombo->setInsertPolicy( QComboBox::NoInsert );
	for ( const auto &[ szValue, szName ] : choices )
	{
		pCombo->addItem( FromStd( szName ), FromStd( szValue ) );
	}
	// Typing narrows the choices to those holding it anywhere, whatever the case.
	pCombo->completer()->setCompletionMode( QCompleter::PopupCompletion );
	pCombo->completer()->setFilterMode( Qt::MatchContains );
	pCombo->completer()->setCaseSensitivity( Qt::CaseInsensitive );
	( new CTabCompletion( *pCombo->lineEdit() ) )->Follow( *pCombo->completer() );
	return pCombo;
}

//-----------------------------------------------------------------------------
// Purpose: Tab in a cell with suggestions completes, as in the class box; with nothing to
//          complete it moves to the next cell, as the list would have it.
//-----------------------------------------------------------------------------
bool CPropertyDelegate::eventFilter( QObject *pObject, QEvent *pEvent )
{
	if ( CTabCompletion::IsTab( *pEvent ) )
	{
		auto *pCombo = qobject_cast<QComboBox *>( pObject );
		for ( QObject *pChild : pCombo && pCombo->lineEdit() ? pCombo->lineEdit()->children() : QObjectList{} )
			if ( auto *pTab = dynamic_cast<CTabCompletion *>( pChild ); pTab && pTab->Complete( static_cast<QKeyEvent *>( pEvent )->key() == Qt::Key_Backtab ) )
				return true;
	}
	return QStyledItemDelegate::eventFilter( pObject, pEvent );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CPropertyDelegate::setEditorData( QWidget *pEditor, const QModelIndex &index ) const
{
	const QString szValue = index.data( ROLE_VALUE ).isValid() ? index.data( ROLE_VALUE ).toString() : index.data( Qt::DisplayRole ).toString();
	if ( auto *pCombo = qobject_cast<QComboBox *>( pEditor ) )
	{
		const int nChoice = pCombo->findData( szValue );
		if ( nChoice >= 0 )
		{
			pCombo->setCurrentIndex( nChoice );
		}
		else
		{
			pCombo->setCurrentText( szValue );
		}
	}
	else if ( auto *pLine = qobject_cast<QLineEdit *>( pEditor ) )
	{
		pLine->setText( szValue );
		pLine->selectAll();
	}
}

//-----------------------------------------------------------------------------
// Purpose: The value goes to the panel as an edit; the list is filled again from the map.
//-----------------------------------------------------------------------------
void CPropertyDelegate::setModelData( QWidget *pEditor, QAbstractItemModel *, const QModelIndex &index ) const
{
	QString szValue;
	if ( auto *pCombo = qobject_cast<QComboBox *>( pEditor ) )
	{
		// A name picked from the list means its value; anything typed is taken as it is.
		const int nChoice = pCombo->findText( pCombo->currentText() );
		szValue = nChoice >= 0 ? pCombo->itemData( nChoice ).toString() : pCombo->currentText();
	}
	else if ( auto *pLine = qobject_cast<QLineEdit *>( pEditor ) )
	{
		szValue = pLine->text();
	}
	const auto nRow = static_cast<std::size_t>( index.data( ROLE_ROW ).toULongLong() );
	if ( &m_List == m_Panel.GetKeys() )
	{
		if ( index.column() == 0 )
		{
			m_Panel.RenameKey( nRow, szValue.toStdString() );
		}
		else
		{
			m_Panel.CommitKey( nRow, szValue.toStdString() );
		}
	}
	else
	{
		m_Panel.CommitOutput( nRow, index.column(), szValue.toStdString() );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapProperties::CMapProperties( CMapDocument &document, QWidget *pParent )
	: QWidget( pParent ),
	  m_Document( document )
{
	setObjectName( QStringLiteral( "mapProperties" ) );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );

	auto *pTop = new QHBoxLayout;
	pTop->addWidget( new QLabel( tr( "Class:" ) ) );
	m_pClass = new QLineEdit;
	m_pClass->setObjectName( QStringLiteral( "mapPropertiesClass" ) );
	m_pClass->setPlaceholderText( tr( "Nothing selected" ) );
	m_pClass->setToolTip( tr( "The entities' class; type another to change it (Tab goes through the classes it could be)" ) );
	new CTabCompletion( *m_pClass );
	pTop->addWidget( m_pClass, 1 );
	m_pSmartEdit = new QToolButton;
	m_pSmartEdit->setObjectName( QStringLiteral( "mapPropertiesSmartEdit" ) );
	m_pSmartEdit->setText( tr( "SmartEdit" ) );
	m_pSmartEdit->setToolTip( tr( "Show keys and choices by the names the game data gives them; off, the keys as the file has them, to add and change" ) );
	m_pSmartEdit->setCheckable( true );
	m_pSmartEdit->setChecked( true );
	pTop->addWidget( m_pSmartEdit );
	m_pReferenceButton = new QToolButton;
	m_pReferenceButton->setObjectName( QStringLiteral( "mapPropertiesReference" ) );
	m_pReferenceButton->setText( tr( "Help" ) );
	m_pReferenceButton->setToolTip( tr( "The class as the game data describes it: what it is, its keys and their values, flags, inputs and outputs" ) );
	connect( m_pReferenceButton, &QToolButton::clicked, this, &CMapProperties::ShowReference );
	pTop->addWidget( m_pReferenceButton );
	m_pFitColumns = new QToolButton;
	m_pFitColumns->setObjectName( QStringLiteral( "mapPropertiesFitColumns" ) );
	m_pFitColumns->setText( tr( "Fit" ) );
	m_pFitColumns->setToolTip( tr( "Names and values share the list's width half and half, long ones cut short in the middle; off, the names as wide as the longest and the list scrolls" ) );
	m_pFitColumns->setCheckable( true );
	m_pFitColumns->setChecked( CPreferences::Instance().GetMapPreferences().m_bPropertiesFitColumns );
	connect( m_pFitColumns, &QToolButton::toggled, this, []( bool bFit ) {
		MapPreferences_t preferences = CPreferences::Instance().GetMapPreferences();
		if ( preferences.m_bPropertiesFitColumns == bFit )
			return;
		preferences.m_bPropertiesFitColumns = bFit;
		CPreferences::Instance().SetMapPreferences( preferences );
	} );
	pTop->addWidget( m_pFitColumns );
	// Hammer++'s keyvalue copy and paste, through the clipboard so they go between maps too;
	// one small button with both in its menu, so the side keeps its width.
	m_pKeysButton = new QToolButton;
	m_pKeysButton->setObjectName( QStringLiteral( "mapPropertiesKeysMenu" ) );
	m_pKeysButton->setText( tr( "Keys" ) );
	m_pKeysButton->setToolTip( tr( "Copy the entity's keys and values, or set copied ones on every selected entity" ) );
	m_pKeysButton->setPopupMode( QToolButton::InstantPopup );
	auto *pKeysMenu = new QMenu( m_pKeysButton );
	m_pCopyKeys = pKeysMenu->addAction( tr( "Copy Keyvalues" ), this, [ this ] { CopyKeys(); } );
	m_pCopyKeys->setObjectName( QStringLiteral( "mapPropertiesCopyKeys" ) );
	m_pPasteKeys = pKeysMenu->addAction( tr( "Paste Keyvalues" ), this, [ this ] { PasteKeys(); } );
	m_pPasteKeys->setObjectName( QStringLiteral( "mapPropertiesPasteKeys" ) );
	m_pPasteKeys->setToolTip( tr( "Their class and origin stay" ) );
	m_pKeysButton->setMenu( pKeysMenu );
	pTop->addWidget( m_pKeysButton );
	pLayout->addLayout( pTop );

	m_pTabs = new QTabWidget;
	m_pTabs->setObjectName( QStringLiteral( "mapPropertiesTabs" ) );
	m_pTabs->setObjectName( QStringLiteral( "mapPropertiesTabs" ) );
	auto *pInfo = new QWidget;
	auto *pInfoLayout = new QVBoxLayout( pInfo );
	pInfoLayout->setContentsMargins( 2, 2, 2, 2 );
	m_pKeys = MakeList( QStringLiteral( "mapPropertiesKeys" ), { tr( "Property Name" ), tr( "Value" ) } );
	auto *pDelegate = new CPropertyDelegate( *this, *m_pKeys );
	m_pKeys->setItemDelegate( pDelegate );
	connect( pDelegate, &QAbstractItemDelegate::closeEditor, this, [ this ] { ShowHelp(); } );
	pInfoLayout->addWidget( m_pKeys, 1 );
	auto *pKeyButtons = new QHBoxLayout;
	m_pBrowseInstance = new QPushButton( tr( "Browse..." ) );
	m_pBrowseInstance->setObjectName( QStringLiteral( "mapPropertiesBrowseInstance" ) );
	m_pBrowseInstance->hide();
	pKeyButtons->addWidget( m_pBrowseInstance );
	connect( m_pBrowseInstance, &QPushButton::clicked, this, &CMapProperties::BrowseInstanceFile );
	m_pBrowseKey = new QPushButton( tr( "Browse…" ) );
	m_pBrowseKey->setObjectName( QStringLiteral( "mapPropertiesBrowseKey" ) );
	m_pBrowseKey->setToolTip( tr( "Pick a sound, particle system, model, sprite or material for the key" ) );
	m_pBrowseKey->hide();
	pKeyButtons->addWidget( m_pBrowseKey );
	connect( m_pBrowseKey, &QPushButton::clicked, this, [ this ] {
		if ( const QTreeWidgetItem *pItem = m_pKeys->currentItem() )
			BrowseKey( pItem->data( 0, ROLE_ROW ).toULongLong() );
	} );
	m_pOpenKey = new QPushButton;
	m_pOpenKey->setObjectName( QStringLiteral( "mapPropertiesOpenKey" ) );
	m_pOpenKey->hide();
	pKeyButtons->addWidget( m_pOpenKey );
	connect( m_pOpenKey, &QPushButton::clicked, this, [ this ] {
		if ( const QTreeWidgetItem *pItem = m_pKeys->currentItem() )
			OpenKey( pItem->data( 0, ROLE_ROW ).toULongLong() );
	} );
	m_pPlaySound = new QPushButton( tr( "Play Sound" ) );
	m_pPlaySound->setObjectName( QStringLiteral( "mapPropertiesPlaySound" ) );
	m_pPlaySound->hide();
	pKeyButtons->addWidget( m_pPlaySound );
	connect( m_pPlaySound, &QPushButton::clicked, this, [ this ] {
		if ( m_bSoundPlaying )
		{
			m_pfnStopSound();
			return;
		}
		if ( const auto *pItem = m_pKeys->currentItem() )
		{
			const auto nRow = pItem->data( 0, ROLE_ROW ).toULongLong();
			if ( nRow < m_Sheet.m_Rows.size() )
				PreviewSound( FromStd( m_Sheet.m_Rows[ nRow ].m_szValue ) );
		}
	} );
	m_pPickFaces = new QPushButton( tr( "Pick..." ) );
	m_pPickFaces->setObjectName( QStringLiteral( "mapPropertiesPickFaces" ) );
	m_pPickFaces->setCheckable( true );
	m_pPickFaces->hide();
	pKeyButtons->addWidget( m_pPickFaces );
	connect( m_pPickFaces, &QPushButton::toggled, this, [ this ]( bool bOn ) {
		const auto *pItem = m_pKeys->currentItem();
		const std::size_t nRow = pItem ? pItem->data( 0, ROLE_ROW ).toULongLong() : m_Sheet.m_Rows.size();
		emit FacePickRequested( bOn && nRow < m_Sheet.m_Rows.size() ? FromStd( m_Sheet.m_Rows[ nRow ].m_szKey ) : QString{} );
	} );
	pKeyButtons->addStretch( 1 );
	m_pAddKey = new QPushButton( tr( "Add Key" ) );
	m_pAddKey->setObjectName( QStringLiteral( "mapPropertiesAddKey" ) );
	m_pRemoveKey = new QPushButton( tr( "Remove Key" ) );
	m_pRemoveKey->setObjectName( QStringLiteral( "mapPropertiesRemoveKey" ) );
	pKeyButtons->addWidget( m_pAddKey );
	pKeyButtons->addWidget( m_pRemoveKey );
	pInfoLayout->addLayout( pKeyButtons );
	m_pHelp = new QLabel;
	m_pHelp->setObjectName( QStringLiteral( "mapPropertiesHelp" ) );
	m_pHelp->setWordWrap( true );
	m_pHelp->setTextFormat( Qt::PlainText );
	m_pHelp->setTextInteractionFlags( Qt::TextSelectableByMouse );
	pInfoLayout->addWidget( m_pHelp );
	m_pMissingSides = new QLabel;
	m_pMissingSides->setObjectName( "mapPropertiesMissingSides" );
	m_pMissingSides->setWordWrap( true );
	pInfoLayout->addWidget( m_pMissingSides );
	pInfoLayout->addWidget( new QLabel( tr( "Comments:" ) ) );
	m_pComments = new QPlainTextEdit;
	m_pComments->setObjectName( QStringLiteral( "mapPropertiesComments" ) );
	m_pComments->setMaximumHeight( 60 );
	m_pComments->installEventFilter( this );
	pInfoLayout->addWidget( m_pComments );
	m_pTabs->addTab( pInfo, tr( "Class Info" ) );

	m_pOutputs = MakeConnectionList( QStringLiteral( "mapPropertiesOutputs" ), { tr( "My Output" ), tr( "Target Entity" ), tr( "Target Input" ), tr( "Parameter" ), tr( "Delay" ), tr( "Refires" ) } );
	m_pOutputs->headerItem()->setToolTip( 5, tr( "How many more times it fires after the first: -1 every time, 0 only once" ) );
	m_pOutputs->setItemDelegate( new CPropertyDelegate( *this, *m_pOutputs ) );
	m_pOutputs->setSelectionMode( QAbstractItemView::ExtendedSelection );
	// No button of its own for each (the side would have to widen): the keys and the right-click.
	m_pOutputs->setToolTip( tr( "Ctrl+X, Ctrl+C and Ctrl+V cut, copy and paste the selected outputs; Ctrl+D duplicates them; right-click for the same" ) );
	m_pOutputs->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( m_pOutputs, &QWidget::customContextMenuRequested, this, [ this ]( const QPoint &at ) { ShowOutputMenu( m_pOutputs->viewport()->mapToGlobal( at ) ); } );
	m_pOutputs->installEventFilter( this );
	// The text view: the same outputs, one a line, typed with the same suggestions.
	m_pOutputText = new CCodeEdit;
	m_pOutputText->setObjectName( QStringLiteral( "mapPropertiesOutputText" ) );
	m_pOutputText->setLineWrapMode( CPreferences::Instance().GetMapPreferences().m_bPropertiesOutputsWrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap );
	m_pOutputText->SetTabCycles( true );
	new COutputTextHighlighter( m_pOutputText );
	m_pOutputText->SetCompletionSource( [ this ]( const QTextCursor &cursor ) {
		CodeCompletion_t completion;
		const QString szLine = cursor.block().text();
		const QString szBefore = szLine.left( cursor.positionInBlock() );
		static const QRegularExpression value( QStringLiteral( R"re("(\w+)"\s*:\s*"([^"]*)$)re" ) );
		static const QRegularExpression key( QStringLiteral( R"re([{,]\s*"(\w*)$)re" ) );
		if ( const QRegularExpressionMatch match = value.match( szBefore ); match.hasMatch() )
		{
			const QString szKey = match.captured( 1 );
			if ( szKey == u"output" )
				for ( const std::string &szName : m_Sheet.m_OutputNames )
					completion.m_Words << FromStd( szName );
			else if ( szKey == u"target" )
				completion.m_Words = GetTargetNames();
			else if ( szKey == u"input" )
			{
				static const QRegularExpression target( QStringLiteral( R"re("target"\s*:\s*"([^"]*)")re" ) );
				completion.m_Words = InputsFor( target.match( szLine ).captured( 1 ).toStdString() );
			}
			completion.m_nStart = cursor.position() - static_cast<int>( match.capturedLength( 2 ) );
			completion.m_szSuffix = QStringLiteral( "\"" );
		}
		else if ( const QRegularExpressionMatch keyMatch = key.match( szBefore ); keyMatch.hasMatch() )
		{
			for ( const char *pszKey : OUTPUT_TEXT_KEYS )
				completion.m_Words << QLatin1String( pszKey );
			completion.m_nStart = cursor.position() - static_cast<int>( keyMatch.capturedLength( 1 ) );
			completion.m_szSuffix = QStringLiteral( "\": " );
		}
		return completion;
	} );
	connect( m_pOutputText, &QPlainTextEdit::textChanged, this, &CMapProperties::CheckOutputText );
	m_pTextNote = new QLabel;
	m_pTextNote->setObjectName( QStringLiteral( "mapPropertiesOutputTextNote" ) );
	m_pTextNote->setWordWrap( true );
	auto *pTextPage = new QWidget;
	auto *pTextLayout = new QVBoxLayout( pTextPage );
	pTextLayout->setContentsMargins( 0, 0, 0, 0 );
	pTextLayout->addWidget( m_pOutputText, 1 );
	pTextLayout->addWidget( m_pTextNote );
	m_pOutputPages = new QStackedWidget;
	m_pOutputPages->addWidget( m_pOutputs );
	m_pOutputPages->addWidget( pTextPage );

	m_pOutputsAsText = new QToolButton;
	m_pOutputsAsText->setObjectName( QStringLiteral( "mapPropertiesOutputsAsText" ) );
	m_pOutputsAsText->setText( tr( "Text" ) );
	m_pOutputsAsText->setToolTip( tr( "The outputs as text, one a line, typed with the same suggestions; off, as a list" ) );
	m_pOutputsAsText->setCheckable( true );
	m_pOutputsAsText->setChecked( CPreferences::Instance().GetMapPreferences().m_bPropertiesOutputsAsText );
	connect( m_pOutputsAsText, &QToolButton::toggled, this, []( bool bText ) {
		MapPreferences_t preferences = CPreferences::Instance().GetMapPreferences();
		if ( preferences.m_bPropertiesOutputsAsText == bText )
			return;
		preferences.m_bPropertiesOutputsAsText = bText;
		CPreferences::Instance().SetMapPreferences( preferences );
	} );
	m_pOutputsWrap = new QToolButton;
	m_pOutputsWrap->setObjectName( QStringLiteral( "mapPropertiesOutputsWrap" ) );
	m_pOutputsWrap->setText( tr( "Wrap" ) );
	m_pOutputsWrap->setToolTip( tr( "Long outputs wrap at the box's width; off, they run on and the box scrolls sideways" ) );
	m_pOutputsWrap->setCheckable( true );
	m_pOutputsWrap->setChecked( CPreferences::Instance().GetMapPreferences().m_bPropertiesOutputsWrap );
	connect( m_pOutputsWrap, &QToolButton::toggled, this, [ this ]( bool bWrap ) {
		m_pOutputText->setLineWrapMode( bWrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap );
		MapPreferences_t preferences = CPreferences::Instance().GetMapPreferences();
		if ( preferences.m_bPropertiesOutputsWrap == bWrap )
			return;
		preferences.m_bPropertiesOutputsWrap = bWrap;
		CPreferences::Instance().SetMapPreferences( preferences );
	} );
	auto *pAddOutput = new QPushButton( tr( "Add" ) );
	pAddOutput->setObjectName( QStringLiteral( "mapPropertiesAddOutput" ) );
	auto *pRemoveOutput = new QPushButton( tr( "Delete" ) );
	pRemoveOutput->setObjectName( QStringLiteral( "mapPropertiesRemoveOutput" ) );
	auto *pMarkTargets = new QPushButton( tr( "Mark" ) );
	pMarkTargets->setObjectName( QStringLiteral( "mapPropertiesMarkTarget" ) );
	pMarkTargets->setToolTip( tr( "Select the entities the output is sent to" ) );
	m_pApplyText = new QPushButton( tr( "Apply" ) );
	m_pApplyText->setObjectName( QStringLiteral( "mapPropertiesApplyOutputText" ) );
	m_pApplyText->setToolTip( tr( "Put the outputs as the text has them into the map" ) );
	connect( m_pApplyText, &QPushButton::clicked, this, &CMapProperties::ApplyOutputText );
	auto *pOutputsPage = new QWidget;
	auto *pOutputsLayout = new QVBoxLayout( pOutputsPage );
	pOutputsLayout->setContentsMargins( 2, 2, 2, 2 );
	pOutputsLayout->addWidget( m_pOutputPages, 1 );
	auto *pOutputButtons = new QHBoxLayout;
	pOutputButtons->addWidget( m_pOutputsAsText );
	pOutputButtons->addWidget( m_pOutputsWrap );
	pOutputButtons->addStretch( 1 );
	for ( QPushButton *pButton : { pAddOutput, pRemoveOutput, pMarkTargets, m_pApplyText } )
		pOutputButtons->addWidget( pButton );
	pOutputsLayout->addLayout( pOutputButtons );
	m_pTabs->addTab( pOutputsPage, tr( "Outputs" ) );
	m_pInputs = MakeConnectionList( QStringLiteral( "mapPropertiesInputs" ), { tr( "Source Entity" ), tr( "Output" ), tr( "My Input" ), tr( "Parameter" ), tr( "Delay" ), tr( "Refires" ) } );
	m_pInputs->setEditTriggers( QAbstractItemView::NoEditTriggers );
	m_pInputs->setItemDelegate( new CPropertyDelegate( *this, *m_pInputs ) );
	auto *pMarkSources = new QPushButton( tr( "Mark" ) );
	pMarkSources->setObjectName( QStringLiteral( "mapPropertiesMarkSource" ) );
	pMarkSources->setToolTip( tr( "Select the entity the output comes from" ) );
	m_pTabs->addTab( WithButtons( m_pInputs, { pMarkSources } ), tr( "Inputs" ) );

	m_pFlags = MakeList( QStringLiteral( "mapPropertiesFlags" ), { tr( "Flags" ) } );
	m_pFlags->setEditTriggers( QAbstractItemView::NoEditTriggers );
	m_pTabs->addTab( m_pFlags, tr( "Flags" ) );
	m_pVisgroups = MakeList( QStringLiteral( "mapPropertiesVisgroups" ), { tr( "Visgroups" ) } );
	m_pVisgroups->setEditTriggers( QAbstractItemView::NoEditTriggers );
	m_pVisgroups->setToolTip( tr( "Tick a visgroup to put the selection in it, untick to take it out" ) );
	auto *pNewVisgroup = new QPushButton( tr( "New Visgroup…" ) );
	pNewVisgroup->setObjectName( QStringLiteral( "mapPropertiesNewVisgroup" ) );
	pNewVisgroup->setToolTip( tr( "Make a visgroup and put the selection in it" ) );
	connect( pNewVisgroup, &QPushButton::clicked, this, [ this ] {
		bool bOk = false;
		const QString szName = QInputDialog::getText( this, tr( "New Visgroup" ), tr( "Name:" ), QLineEdit::Normal, tr( "Visgroup" ), &bOk ).trimmed();
		if ( bOk && !szName.isEmpty() )
			AddToNewVisgroup( szName );
	} );
	m_pAddToVisgroup = new QPushButton( tr( "Add to" ) );
	m_pAddToVisgroup->setObjectName( QStringLiteral( "mapPropertiesAddToVisgroup" ) );
	m_pAddToVisgroup->setToolTip( tr( "Put the selection in a visgroup the map has" ) );
	connect( m_pAddToVisgroup, &QPushButton::clicked, this, &CMapProperties::ShowAddToVisgroupMenu );
	m_pVisgroupsPage = new QWidget;
	{
		auto *pVisLayout = new QVBoxLayout( m_pVisgroupsPage );
		pVisLayout->setContentsMargins( 2, 2, 2, 2 );
		pVisLayout->addWidget( m_pVisgroups, 1 );
		auto *pRow = new QHBoxLayout;
		pRow->addStretch( 1 );
		pRow->addWidget( m_pAddToVisgroup );
		pRow->addWidget( pNewVisgroup );
		pVisLayout->addLayout( pRow );
	}
	m_pTabs->addTab( m_pVisgroupsPage, tr( "VisGroup" ) );
	connect( m_pVisgroups, &QTreeWidget::itemChanged, this, [ this ]( QTreeWidgetItem *pItem ) {
		if ( !m_bFilling && pItem->data( 0, ROLE_ROW ).isValid() && pItem->checkState( 0 ) != Qt::PartiallyChecked )
			SetInVisgroup( pItem->data( 0, ROLE_ROW ).toInt(), pItem->checkState( 0 ) == Qt::Checked );
	} );
	m_pModel = new CMapModelProperties( m_Document, m_pTabs );
	m_pTabs->addTab( m_pModel, tr( "Model" ) );
	m_pTabs->setTabVisible( m_pTabs->indexOf( m_pModel ), false );

	m_pInfo = MakeList( QStringLiteral( "mapPropertiesInfo" ), { tr( "Name" ), tr( "Value" ) } );
	m_pInfo->setEditTriggers( QAbstractItemView::NoEditTriggers );
	m_pInfo->setSelectionMode( QAbstractItemView::ExtendedSelection );
	m_pInfo->setRootIsDecorated( true );
	m_pInfo->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( m_pInfo, &QWidget::customContextMenuRequested, this, [ this ]( const QPoint &at ) {
		QMenu menu( this );
		if ( QTreeWidgetItem *pItem = m_pInfo->itemAt( at ); pItem && !pItem->text( 1 ).isEmpty() )
		{
			const QString szValue = pItem->text( 1 );
			menu.addAction( tr( "Copy Value" ), this, [ szValue ] { QGuiApplication::clipboard()->setText( szValue ); } );
		}
		menu.addAction( tr( "Copy" ), QKeySequence::Copy, this, [ this ] { CopyInfo(); } );
		menu.addAction( tr( "Copy All" ), this, [ this ] { CopyInfo( true ); } );
		menu.exec( m_pInfo->viewport()->mapToGlobal( at ) );
	} );
	auto *pCopyShortcut = new QShortcut( QKeySequence::Copy, m_pInfo, nullptr, nullptr, Qt::WidgetShortcut );
	connect( pCopyShortcut, &QShortcut::activated, this, [ this ] { CopyInfo(); } );
	auto *pCopyInfo = new QPushButton( tr( "Copy" ) );
	pCopyInfo->setObjectName( QStringLiteral( "mapPropertiesCopyInfo" ) );
	pCopyInfo->setToolTip( tr( "The rows picked, or all of them, as text" ) );
	connect( pCopyInfo, &QPushButton::clicked, this, [ this ] { CopyInfo(); } );
	m_pInfoPage = WithButtons( m_pInfo, { pCopyInfo } );
	m_pTabs->addTab( m_pInfoPage, tr( "Info" ) );
	pLayout->addWidget( m_pTabs, 1 );

	connect( m_pSmartEdit, &QToolButton::toggled, this, &CMapProperties::Refresh );
	connect( &CPreferences::Instance(), &CPreferences::MapPreferencesChanged, this, [ this ] {
		const QSignalBlocker block( m_pFitColumns );
		m_pFitColumns->setChecked( CPreferences::Instance().GetMapPreferences().m_bPropertiesFitColumns );
		ApplyColumnFit();
		const QSignalBlocker blockText( m_pOutputsAsText );
		m_pOutputsAsText->setChecked( CPreferences::Instance().GetMapPreferences().m_bPropertiesOutputsAsText );
		m_pOutputsWrap->setChecked( CPreferences::Instance().GetMapPreferences().m_bPropertiesOutputsWrap );
		ApplyOutputView();
	} );
	ApplyOutputView();
	// A group folded or unfolded stays so for the next selection.
	connect( m_pKeys, &QTreeWidget::itemCollapsed, this, [ this ]( QTreeWidgetItem *pItem ) {
		if ( !m_bFilling && pItem->data( 0, ROLE_GROUP ).isValid() )
			m_FoldedGroups.insert( pItem->data( 0, ROLE_GROUP ).toString() );
	} );
	connect( m_pKeys, &QTreeWidget::itemExpanded, this, [ this ]( QTreeWidgetItem *pItem ) {
		if ( !m_bFilling && pItem->data( 0, ROLE_GROUP ).isValid() )
			m_FoldedGroups.remove( pItem->data( 0, ROLE_GROUP ).toString() );
	} );
	connect( m_pKeys, &QTreeWidget::currentItemChanged, this, &CMapProperties::ShowHelp );
	m_pKeys->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( m_pKeys, &QTreeWidget::customContextMenuRequested, this, [ this ]( const QPoint &at ) {
		QTreeWidgetItem *pItem = m_pKeys->itemAt( at );
		if ( pItem )
			m_pKeys->setCurrentItem( pItem );
		ShowKeyMenu( pItem ? std::optional<std::size_t>{ pItem->data( 0, ROLE_ROW ).toULongLong() } : std::nullopt, m_pKeys->viewport()->mapToGlobal( at ) );
	} );
	connect( m_pClass, &QLineEdit::editingFinished, this, [ this ] { CommitClass( m_pClass->text().trimmed().toStdString() ); } );
	connect( m_pAddKey, &QPushButton::clicked, this, &CMapProperties::AddKey );
	connect( m_pRemoveKey, &QPushButton::clicked, this, &CMapProperties::RemoveKey );
	connect( m_pFlags, &QTreeWidget::itemChanged, this, &CMapProperties::FlagChanged );
	connect( pAddOutput, &QPushButton::clicked, this, &CMapProperties::AddOutput );
	connect( pRemoveOutput, &QPushButton::clicked, this, &CMapProperties::RemoveOutput );
	connect( pMarkTargets, &QPushButton::clicked, this, [ this ] { Mark( m_pOutputs ); } );
	connect( pMarkSources, &QPushButton::clicked, this, [ this ] { Mark( m_pInputs ); } );
	connect( m_pInputs, &QTreeWidget::itemDoubleClicked, this, [ this ] { Mark( m_pInputs ); } );
	// A preview (a drag of brush parts) changes the selection with each step; the sheet follows
	// once it ends, when the document says the scene was edited.
	connect( &m_Document, &CMapDocument::SelectionChanged, this, [ this ] {
		if ( !m_Document.IsPreviewing() )
			Refresh();
	} );
	connect( &m_Document, &CMapDocument::Loaded, this, &CMapProperties::Refresh );
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose: Fitted, the keys' two columns take half the width each and say what does not
//          fit with an ellipsis in its middle (a key's start and end tell keys apart, as
//          a path's do); else the names are as wide as the longest and the list scrolls.
//-----------------------------------------------------------------------------
void CMapProperties::ApplyColumnFit()
{
	const bool bFit = m_pFitColumns->isChecked();
	// The Info tab's name and value columns as the keys' are.
	for ( QTreeWidget *pList : { m_pKeys, m_pInfo } )
	{
		QHeaderView *pHeader = pList->header();
		pList->setTextElideMode( bFit ? Qt::ElideMiddle : Qt::ElideRight );
		pList->setHorizontalScrollBarPolicy( bFit ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded );
		pHeader->setSectionResizeMode( 0, bFit ? QHeaderView::Stretch : QHeaderView::Interactive );
		pHeader->setSectionResizeMode( 1, bFit ? QHeaderView::Stretch : QHeaderView::Interactive );
		if ( !bFit )
			pList->resizeColumnToContents( 0 );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapProperties::IsSmartEdit() const
{
	return m_pSmartEdit->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::SetSmartEdit( bool bSmartEdit )
{
	m_pSmartEdit->setChecked( bSmartEdit );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::SetWorld( bool bWorld )
{
	m_bWorld = bWorld;
	m_pClass->setEnabled( !bWorld );
	// Which tabs show follows the selection (Refresh); the world has none of these.
	Refresh();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::Refresh()
{
	QString szCurrent;
	if ( const auto *pItem = m_pKeys->currentItem() )
	{
		const auto nRow = pItem->data( 0, ROLE_ROW ).toULongLong();
		if ( nRow < m_Sheet.m_Rows.size() )
			szCurrent = FromStd( m_Sheet.m_Rows[ nRow ].m_szKey );
	}
	const vt::map::CScene *pScene = m_Document.GetScene();
	m_Sheet = !pScene ? vt::map::PropertySheet_t{} : m_bWorld ? vt::map::DescribeWorld( *pScene, IsSmartEdit() )
															  : vt::map::DescribeSelection( *pScene, m_Document.GetSelection(), IsSmartEdit() );
	m_bFilling = true;
	const bool bEntities = m_Sheet.m_nEntities > 0;
	if ( !bEntities )
	{
		const std::size_t nBrushes = m_Sheet.m_nWorldSolids;
		m_pClass->setText( nBrushes == 0 ? QString{} : nBrushes == 1 ? tr( "1 world brush" )
																	 : tr( "%1 world brushes" ).arg( nBrushes ) );
	}
	else
	{
		m_pClass->setText( m_Sheet.m_szClass.empty() ? tr( "(several classes)" ) : FromStd( m_Sheet.m_szClass ) );
	}
	m_pClass->setReadOnly( !bEntities || m_bWorld );
	// Every class the game data knows, offered as one is typed. Refresh follows every edit, so
	// the list is made only when the game data is another.
	const std::shared_ptr<const vt::map::CFgd> pFgd = pScene ? pScene->m_pFgd : nullptr;
	if ( !m_bCompleterBuilt || m_pCompleterFgd.lock() != pFgd )
	{
		QStringList classes;
		if ( pFgd )
		{
			for ( const auto &[ szLower, fgdClass ] : pFgd->GetClasses() )
			{
				if ( fgdClass.m_nKind != vt::map::FgdClassKind_t::FGD_CLASS_KIND_BASE )
				{
					classes << FromStd( fgdClass.m_szName );
				}
			}
		}
		delete m_pClass->completer();
		auto *pCompleter = new QCompleter( classes, m_pClass );
		pCompleter->setCaseSensitivity( Qt::CaseInsensitive );
		pCompleter->setFilterMode( Qt::MatchContains );
		m_pClass->setCompleter( pCompleter );
		for ( QObject *pChild : m_pClass->children() )
			if ( auto *pTab = dynamic_cast<CTabCompletion *>( pChild ) )
				pTab->Follow( *pCompleter );
		m_pCompleterFgd = pFgd;
		m_bCompleterBuilt = true;
	}

	m_pKeys->clear();
	m_pKeys->setHeaderLabels( IsSmartEdit() ? QStringList{ tr( "Property Name" ), tr( "Value" ) } : QStringList{ tr( "Key" ), tr( "Value" ) } );
	// With SmartEdit, the keys go under the class that declares them in the game data: the
	// groups holding the name and the parent first (what mappers reach for most), then the
	// class's own, then its other bases' (Angles, RenderFields...) as the game data lists them,
	// then keys it doesn't know. One group alone is shown without a header.
	std::vector<std::string> groups;
	if ( IsSmartEdit() )
	{
		for ( const vt::map::PropertyRow_t &row : m_Sheet.m_Rows )
			if ( std::ranges::find( groups, row.m_szGroup ) == groups.end() )
				groups.push_back( row.m_szGroup );
		const auto rank = [ this ]( const std::string &szGroup ) {
			const auto holds = [ & ]( std::string_view szKey ) { return !szGroup.empty() && std::ranges::any_of( m_Sheet.m_Rows, [ & ]( const vt::map::PropertyRow_t &row ) { return row.m_szGroup == szGroup && vt::kv1::EqualsIgnoreCase( row.m_szKey, szKey ); } ); };
			return holds( "targetname" ) ? 0 : holds( "parentname" )      ? 1
				: vt::kv1::EqualsIgnoreCase( szGroup, m_Sheet.m_szClass ) ? 2
				: szGroup.empty()                                         ? 4
																		  : 3;
		};
		std::ranges::stable_sort( groups, {}, rank );
	}
	const bool bGroups = groups.size() > 1;
	m_pKeys->setRootIsDecorated( bGroups );
	std::map<std::string, QTreeWidgetItem *> headers;
	for ( const std::string &szGroup : bGroups ? groups : std::vector<std::string>{} )
	{
		const QString szName = szGroup.empty() ? tr( "Other Keys" ) : FromStd( szGroup );
		auto *pHeader = new QTreeWidgetItem( QStringList{ szName } );
		pHeader->setData( 0, ROLE_ROW, NO_ROW );
		pHeader->setData( 1, ROLE_ROW, NO_ROW );
		pHeader->setData( 0, ROLE_GROUP, szName );
		pHeader->setFlags( Qt::ItemIsEnabled );
		QFont font = pHeader->font( 0 );
		font.setBold( true );
		pHeader->setFont( 0, font );
		pHeader->setToolTip( 0, szGroup.empty() ? tr( "Keys the game data doesn't list for this class" ) : vt::kv1::EqualsIgnoreCase( szGroup, m_Sheet.m_szClass ) ? tr( "The class's own keys" )
																																								   : tr( "Keys the class takes from %1" ).arg( szName ) );
		m_pKeys->addTopLevelItem( pHeader );
		pHeader->setFirstColumnSpanned( true );
		pHeader->setExpanded( !m_FoldedGroups.contains( szName ) );
		headers[ szGroup ] = pHeader;
	}
	for ( std::size_t i = 0; i < m_Sheet.m_Rows.size(); i++ )
	{
		const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ i ];
		auto *pItem = new QTreeWidgetItem( QStringList{ FromStd( row.m_szName ), FromStd( row.m_szShown ) } );
		pItem->setData( 0, ROLE_ROW, static_cast<qulonglong>( i ) );
		pItem->setData( 1, ROLE_ROW, static_cast<qulonglong>( i ) );
		pItem->setData( 1, ROLE_VALUE, FromStd( row.m_szValue ) );
		// A rename starts from the key itself, whatever the left column shows.
		pItem->setData( 0, ROLE_VALUE, FromStd( row.m_szKey ) );
		pItem->setFlags( pItem->flags() | Qt::ItemIsEditable );
		if ( IsColorType( row.m_szType ) && !row.m_bDiffers )
		{
			if ( const auto color = ParseColor( FromStd( row.m_szValue ), row.m_szType == "color1" ) )
			{
				QPixmap swatch( 14, 14 );
				swatch.fill( color->first );
				pItem->setIcon( 1, QIcon( swatch ) );
			}
		}
		if ( row.m_bDefault )
		{
			// Not in the map: what the game data says it defaults to.
			QFont font = pItem->font( 1 );
			font.setItalic( true );
			pItem->setFont( 1, font );
			pItem->setToolTip( 1, tr( "Not set in the map; the game data's default" ) );
		}
		if ( row.m_bDiffers )
		{
			pItem->setToolTip( 1, tr( "The selected entities differ; a value typed here goes to all of them" ) );
		}
		if ( const auto header = headers.find( row.m_szGroup ); header != headers.end() )
			header->second->addChild( pItem );
		else
			m_pKeys->addTopLevelItem( pItem );
		if ( FromStd( row.m_szKey ) == szCurrent )
			m_pKeys->setCurrentItem( pItem );
	}
	ApplyColumnFit();
	m_pReferenceButton->setEnabled( pScene && pScene->m_pFgd && pScene->m_pFgd->Find( m_bWorld ? std::string_view{ "worldspawn" } : std::string_view{ m_Sheet.m_szClass } ) );
	RefreshReference();
	m_pAddKey->setVisible( !IsSmartEdit() );
	m_pRemoveKey->setVisible( !IsSmartEdit() );
	m_pAddKey->setEnabled( bEntities );
	m_pRemoveKey->setEnabled( bEntities );

	m_pFlags->clear();
	for ( const vt::map::PropertyFlag_t &flag : m_Sheet.m_Flags )
	{
		auto *pItem = new QTreeWidgetItem( QStringList{ FromStd( flag.m_szName ) } );
		pItem->setFlags( Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable );
		pItem->setCheckState( 0, flag.m_nState == vt::map::PropertyFlagState_t::PROPERTY_FLAG_STATE_ON ? Qt::Checked : flag.m_nState == vt::map::PropertyFlagState_t::PROPERTY_FLAG_STATE_MIXED ? Qt::PartiallyChecked
																																																: Qt::Unchecked );
		pItem->setData( 0, ROLE_ROW, flag.m_nBit );
		pItem->setToolTip( 0, QString::number( flag.m_nBit ) );
		m_pFlags->addTopLevelItem( pItem );
	}
	const std::vector<vt::map::FaceRef_t> displacements = pScene && !m_bWorld ? vt::map::DisplacementFaces( *pScene, vt::map::FacesOf( *pScene, m_Document.GetSelection() ) ) : std::vector<vt::map::FaceRef_t>{};
	if ( !displacements.empty() )
	{
		for ( const auto &[ nBit, szName ] : std::vector<std::pair<int, QString>>{ { vt::map::DISP_FLAG_NO_PHYSICS, tr( "Displacement: No Physics Collision" ) }, { vt::map::DISP_FLAG_NO_HULL, tr( "Displacement: No Hull Collision" ) }, { vt::map::DISP_FLAG_NO_RAY, tr( "Displacement: No Ray Collision" ) } } )
		{
			std::size_t nOn = 0;
			for ( const vt::map::FaceRef_t &face : displacements )
			{
				nOn += ( pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ].m_pDisp->m_nFlags & nBit ) != 0;
			}
			auto *pItem = new QTreeWidgetItem( QStringList{ szName } );
			pItem->setFlags( Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable );
			pItem->setData( 0, ROLE_ROW, nBit );
			pItem->setData( 0, ROLE_DISPLACEMENT, true );
			pItem->setCheckState( 0, nOn == 0 ? Qt::Unchecked : nOn == displacements.size() ? Qt::Checked
																							: Qt::PartiallyChecked );
			m_pFlags->addTopLevelItem( pItem );
		}
	}
	// A tab with nothing for this selection isn't shown, rather than greyed.
	m_pTabs->setTabVisible( m_pTabs->indexOf( m_pFlags ), !m_bWorld && m_pFlags->topLevelItemCount() > 0 );

	auto fill = [ this ]( QTreeWidget *pList, const std::vector<vt::map::PropertyConnection_t> &rows, bool bInputs ) {
		pList->clear();
		for ( std::size_t i = 0; i < rows.size(); i++ )
		{
			const vt::map::PropertyConnection_t &row = rows[ i ];
			const QString szDelay = QString::number( row.m_flDelay, 'f', 2 );
			const QString szOnce = QString::number( RefiresOf( row.m_nTimes ) );
			QStringList columns = bInputs ? QStringList{ FromStd( row.m_szEntity ), FromStd( row.m_szOutput ), FromStd( row.m_szInput ), FromStd( row.m_szParameter ), szDelay, szOnce }
										  : QStringList{ FromStd( row.m_szOutput ), FromStd( row.m_szEntity ), FromStd( row.m_szInput ), FromStd( row.m_szParameter ), szDelay, szOnce };
			auto *pItem = new CConnectionItem( columns );
			for ( int c = 0; c < columns.size(); c++ )
			{
				pItem->setData( c, ROLE_ROW, static_cast<qulonglong>( i ) );
				pItem->setData( c, ROLE_OBJECT, row.m_nObject );
			}
			if ( !bInputs )
			{
				pItem->setFlags( pItem->flags() | Qt::ItemIsEditable );
				pItem->setData( 5, ROLE_VALUE, szOnce );
				if ( !TargetExists( row.m_szEntity ) )
				{
					// Hammer's red: nothing in the map answers to the name.
					pItem->setForeground( 1, QBrush{ QColor{ 220, 0, 0 } } );
					pItem->setToolTip( 1, tr( "No entity in the map has this name" ) );
				}
			}
			pList->addTopLevelItem( pItem );
		}
	};
	fill( m_pOutputs, m_Sheet.m_Outputs, false );
	fill( m_pInputs, m_Sheet.m_Inputs, true );
	FillOutputText();
	m_pComments->setPlainText( FromStd( m_Sheet.m_szComments ) );
	m_pComments->setReadOnly( m_Sheet.m_nEntities != 1 );
	m_pTabs->setTabVisible( m_pTabs->indexOf( m_pModel ), !m_bWorld && m_pModel->RefreshSelection() );
	RefreshVisgroups();
	RefreshInfo();
	m_pCopyKeys->setEnabled( m_Sheet.m_nEntities == 1 || m_bWorld );
	m_pPasteKeys->setEnabled( m_Sheet.m_nEntities > 0 || m_bWorld );
	m_bFilling = false;
	ShowHelp();
}

//-----------------------------------------------------------------------------
// Purpose: The map's visgroups as their tree, each ticked when every selected object is in it
//          (half when some are). Called while the panel fills, so the ticks aren't edits.
//-----------------------------------------------------------------------------
void CMapProperties::RefreshVisgroups()
{
	m_pVisgroups->clear();
	const vt::map::CScene *pScene = m_Document.GetScene();
	const std::vector<std::uint32_t> &selection = m_Document.GetSelection();
	const bool bShown = pScene && !m_bWorld && !selection.empty();
	m_pTabs->setTabVisible( m_pTabs->indexOf( m_pVisgroupsPage ), bShown );
	if ( !bShown )
		return;
	const std::vector<vt::map::Visgroup_t> &visgroups = pScene->m_Map.m_Visgroups;
	std::vector<QTreeWidgetItem *> items( visgroups.size(), nullptr );
	// Parents come before their children in the file, but not always: place them as found.
	const std::function<QTreeWidgetItem *( std::size_t )> place = [ & ]( std::size_t i ) -> QTreeWidgetItem * {
		if ( items[ i ] )
			return items[ i ];
		const vt::map::Visgroup_t &group = visgroups[ i ];
		std::size_t nIn = 0;
		std::size_t nCounted = 0;
		for ( const std::uint32_t nObject : selection )
		{
			if ( nObject >= pScene->GetObjectCount() || pScene->IsDeleted( nObject ) )
				continue;
			nCounted++;
			const std::vector<int> &member = pScene->GetObjectEditor( nObject ).m_Visgroups;
			nIn += std::ranges::find( member, group.m_nId ) != member.end();
		}
		auto *pItem = new QTreeWidgetItem( QStringList{ FromStd( std::string{ group.m_szName } ) } );
		pItem->setFlags( Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable );
		pItem->setData( 0, ROLE_ROW, group.m_nId );
		pItem->setCheckState( 0, nIn == 0 ? Qt::Unchecked : nIn == nCounted ? Qt::Checked
																			: Qt::PartiallyChecked );
		QPixmap swatch( 10, 10 );
		swatch.fill( QColor{ group.m_Color.m_nR, group.m_Color.m_nG, group.m_Color.m_nB } );
		pItem->setIcon( 0, QIcon{ swatch } );
		items[ i ] = pItem;
		const int nParent = group.m_nParent;
		if ( nParent >= 0 && static_cast<std::size_t>( nParent ) < visgroups.size() && static_cast<std::size_t>( nParent ) != i )
			place( static_cast<std::size_t>( nParent ) )->addChild( pItem );
		else
			m_pVisgroups->addTopLevelItem( pItem );
		return pItem;
	};
	for ( std::size_t i = 0; i < visgroups.size(); i++ )
		place( i );
	// Hammer's automatic groups the selection falls in, below the map's own. They come from
	// what the objects are, so they are shown ticked but can't be ticked or unticked.
	std::vector<std::uint32_t> counted;
	for ( const std::uint32_t nObject : selection )
		if ( nObject < pScene->GetObjectCount() && !pScene->IsDeleted( nObject ) )
			counted.push_back( nObject );
	std::ranges::sort( counted );
	// Each returns the selected objects it holds, its children's with its own (an object can be
	// in more than one group: a class's, and one an FGD's @AutoVisgroup adds).
	const std::function<std::vector<std::uint32_t>( const vt::map::AutoVisgroup_t &, QTreeWidgetItem * )> placeAuto = [ & ]( const vt::map::AutoVisgroup_t &group, QTreeWidgetItem *pParent ) {
		std::vector<std::uint32_t> own;
		for ( const std::uint32_t nObject : counted )
			if ( std::ranges::binary_search( group.m_Objects, nObject ) )
				own.push_back( nObject );
		auto *pItem = new QTreeWidgetItem( QStringList{ QString::fromStdString( group.m_szName ) } );
		pItem->setFlags( Qt::ItemIsEnabled | Qt::ItemIsSelectable );
		pItem->setToolTip( 0, tr( "An automatic visgroup: it holds objects by what they are" ) );
		std::vector<std::uint32_t> held = own;
		for ( const vt::map::AutoVisgroup_t &child : group.m_Children )
		{
			const std::vector<std::uint32_t> theirs = placeAuto( child, pItem );
			std::vector<std::uint32_t> both;
			std::ranges::set_union( held, theirs, std::back_inserter( both ) );
			held = std::move( both );
		}
		if ( held.empty() )
		{
			delete pItem;
			return held;
		}
		pItem->setCheckState( 0, held.size() == counted.size() ? Qt::Checked : Qt::PartiallyChecked );
		pParent->addChild( pItem );
		return held;
	};
	auto *pAuto = new QTreeWidgetItem( QStringList{ tr( "Auto" ) } );
	pAuto->setFlags( Qt::ItemIsEnabled );
	pAuto->setToolTip( 0, tr( "Hammer's automatic visgroups, worked out from what the objects are and not saved in the map" ) );
	for ( const vt::map::AutoVisgroup_t &child : pScene->m_AutoVisgroups.m_Children )
		(void)placeAuto( child, pAuto );
	if ( pAuto->childCount() > 0 )
	{
		QFont font = pAuto->font( 0 );
		font.setItalic( true );
		pAuto->setFont( 0, font );
		m_pVisgroups->addTopLevelItem( pAuto );
	}
	else
		delete pAuto;
	m_pVisgroups->expandAll();

	m_pAddToVisgroup->setEnabled( !visgroups.empty() );
}

//-----------------------------------------------------------------------------
// Purpose: The map's visgroups in a menu (their tree as submenus); one picked takes the
//          selection in.
//-----------------------------------------------------------------------------
void CMapProperties::ShowAddToVisgroupMenu()
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene )
		return;
	const std::vector<vt::map::Visgroup_t> &visgroups = pScene->m_Map.m_Visgroups;
	QMenu menu( this );
	menu.setObjectName( QStringLiteral( "mapPropertiesAddToVisgroupMenu" ) );
	std::vector<QMenu *> submenus( visgroups.size(), nullptr );
	int nDepth = 0; // a file whose parents go round in a circle ends at the top
	const std::function<QMenu *( int )> parentMenu = [ & ]( int nParent ) -> QMenu * {
		if ( nParent < 0 || static_cast<std::size_t>( nParent ) >= visgroups.size() || nDepth > 64 )
			return &menu;
		if ( !submenus[ nParent ] )
		{
			// A parent is a group of its own too: its first entry puts the selection in it.
			nDepth++;
			QMenu *pAbove = parentMenu( visgroups[ nParent ].m_nParent == nParent ? -1 : visgroups[ nParent ].m_nParent );
			nDepth--;
			submenus[ nParent ] = pAbove->addMenu( FromStd( std::string{ visgroups[ nParent ].m_szName } ) );
			const int nId = visgroups[ nParent ].m_nId;
			submenus[ nParent ]->addAction( tr( "This Visgroup" ), this, [ this, nId ] { SetInVisgroup( nId, true ); } );
			submenus[ nParent ]->addSeparator();
		}
		return submenus[ nParent ];
	};
	std::vector<bool> bParents( visgroups.size(), false );
	for ( const vt::map::Visgroup_t &group : visgroups )
		if ( group.m_nParent >= 0 && static_cast<std::size_t>( group.m_nParent ) < visgroups.size() )
			bParents[ group.m_nParent ] = true;
	for ( std::size_t i = 0; i < visgroups.size(); i++ )
	{
		if ( bParents[ i ] )
		{
			parentMenu( static_cast<int>( i ) );
			continue;
		}
		const int nId = visgroups[ i ].m_nId;
		const int nParent = visgroups[ i ].m_nParent == static_cast<int>( i ) ? -1 : visgroups[ i ].m_nParent;
		parentMenu( nParent )->addAction( FromStd( std::string{ visgroups[ i ].m_szName } ), this, [ this, nId ] { SetInVisgroup( nId, true ); } );
	}
	menu.exec( m_pAddToVisgroup->mapToGlobal( QPoint( 0, m_pAddToVisgroup->height() ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The selection (or the map, for the world) as rows under headings: what it is, its
//          ids, where it is and how big, what it holds.
//-----------------------------------------------------------------------------
void CMapProperties::RefreshInfo()
{
	m_pInfo->clear();
	const vt::map::CScene *pScene = m_Document.GetScene();
	std::vector<std::uint32_t> selection;
	if ( pScene )
		for ( const std::uint32_t nObject : m_Document.GetSelection() )
			if ( nObject < pScene->GetObjectCount() && !pScene->IsDeleted( nObject ) )
				selection.push_back( nObject );
	const bool bShown = pScene && ( m_bWorld || !selection.empty() );
	m_pTabs->setTabVisible( m_pTabs->indexOf( m_pInfoPage ), bShown );
	if ( !bShown )
		return;
	const vt::map::CMap &map = pScene->m_Map;
	QTreeWidgetItem *pHeading = nullptr;
	const auto heading = [ & ]( const QString &szName ) {
		pHeading = new QTreeWidgetItem( m_pInfo, { szName } );
		QFont font = pHeading->font( 0 );
		font.setBold( true );
		pHeading->setFont( 0, font );
		pHeading->setFirstColumnSpanned( true );
	};
	const auto row = [ & ]( const QString &szName, const QString &szValue ) {
		if ( szValue.isEmpty() )
			return;
		auto *pItem = new QTreeWidgetItem( pHeading, { szName, szValue } );
		pItem->setToolTip( 1, szValue );
	};
	const auto number = []( double fl ) {
		QString sz = QString::number( fl, 'f', 3 );
		while ( sz.contains( QLatin1Char( '.' ) ) && ( sz.endsWith( QLatin1Char( '0' ) ) || sz.endsWith( QLatin1Char( '.' ) ) ) )
			sz.chop( 1 );
		return sz == QStringLiteral( "-0" ) ? QStringLiteral( "0" ) : sz;
	};
	const auto point = [ & ]( const vt::map::Point_t &p ) { return QStringLiteral( "%1 %2 %3" ).arg( number( p[ 0 ] ), number( p[ 1 ] ), number( p[ 2 ] ) ); };
	const auto text = []( std::string_view sz ) { return QString::fromUtf8( sz.data(), static_cast<qsizetype>( sz.size() ) ); };
	const auto visgroupNames = [ & ]( const std::vector<int> &ids ) {
		QStringList names;
		for ( const int nId : ids )
		{
			const auto group = std::ranges::find( map.m_Visgroups, nId, &vt::map::Visgroup_t::m_nId );
			names << ( group != map.m_Visgroups.end() ? text( group->m_szName ) : QString::number( nId ) );
		}
		return names.join( QStringLiteral( ", " ) );
	};
	const auto autoNames = [ & ]( std::uint32_t nObject ) {
		QStringList paths;
		AutoVisgroupsOf( pScene->m_AutoVisgroups, nObject, QString{}, paths );
		return paths.join( QStringLiteral( ", " ) );
	};
	const auto bounds = [ & ]( const vt::map::Box_t &box ) {
		if ( box.IsEmpty() )
			return;
		heading( tr( "Bounds" ) );
		row( tr( "Mins" ), point( box.m_Mins ) );
		row( tr( "Maxs" ), point( box.m_Maxs ) );
		row( tr( "Size" ), point( vt::map::Subtract( box.m_Maxs, box.m_Mins ) ) );
		row( tr( "Centre" ), point( vt::map::Scale( vt::map::Add( box.m_Mins, box.m_Maxs ), 0.5 ) ) );
	};
	const auto entityName = [ & ]( const vt::map::Entity_t &entity ) {
		const std::string_view szName = entity.GetValue( "targetname" );
		return szName.empty() ? tr( "%1 (id %2)" ).arg( text( entity.GetClassname() ) ).arg( entity.m_nId ) : tr( "%1 \"%2\" (id %3)" ).arg( text( entity.GetClassname() ), text( szName ) ).arg( entity.m_nId );
	};

	if ( m_bWorld )
	{
		// Hammer++'s Map Information: the counts, then every material the faces use (here with
		// how many faces each).
		std::size_t nSolids = 0, nBrushEntities = 0, nPointEntities = 0, nFaces = 0, nDisplacements = 0;
		std::map<QString, std::size_t> materials;
		vt::map::Box_t all;
		for ( std::uint32_t nObject = 0; nObject < pScene->GetObjectCount(); nObject++ )
		{
			if ( pScene->IsDeleted( nObject ) )
				continue;
			if ( pScene->IsSolidObject( nObject ) )
			{
				const vt::map::Solid_t &solid = map.m_Solids[ pScene->GetIndex( nObject ) ];
				nSolids++;
				nFaces += solid.m_Sides.size();
				for ( const vt::map::Side_t &side : solid.m_Sides )
				{
					nDisplacements += side.m_pDisp ? 1 : 0;
					materials[ text( side.m_szMaterial ).toLower() ]++;
				}
				all.Add( m_Document.GetObjectBounds( nObject ) );
			}
			else
			{
				const vt::map::Entity_t &entity = map.m_Entities[ pScene->GetIndex( nObject ) ];
				( entity.m_Solids.empty() ? nPointEntities : nBrushEntities )++;
			}
		}
		heading( tr( "Map Information" ) );
		row( tr( "Solids" ), QString::number( nSolids ) );
		row( tr( "Faces" ), tr( "%1 (displacements: %2)" ).arg( nFaces ).arg( nDisplacements ) );
		row( tr( "Point entities" ), QString::number( nPointEntities ) );
		row( tr( "Solid entities" ), QString::number( nBrushEntities ) );
		row( tr( "Unique materials" ), QString::number( materials.size() ) );
		if ( !materials.empty() )
		{
			heading( tr( "Materials" ) );
			for ( const auto &[ szMaterial, nUses ] : materials )
				row( szMaterial, nUses == 1 ? tr( "1 face" ) : tr( "%1 faces" ).arg( nUses ) );
		}
		bounds( all );
	}
	else if ( selection.size() == 1 && !pScene->IsSolidObject( selection[ 0 ] ) )
	{
		const vt::map::Entity_t &entity = map.m_Entities[ pScene->GetIndex( selection[ 0 ] ) ];
		heading( tr( "Entity" ) );
		row( tr( "Class" ), text( entity.GetClassname() ) );
		row( tr( "Name" ), text( entity.GetValue( "targetname" ) ) );
		row( tr( "Hammer ID" ), QString::number( entity.m_nId ) );
		if ( entity.HasKey( "hammerid" ) )
			row( tr( "hammerid key" ), text( entity.GetValue( "hammerid" ) ) );
		row( tr( "Origin" ), text( entity.GetValue( "origin" ) ) );
		row( tr( "Angles" ), text( entity.GetValue( "angles" ) ) );
		row( tr( "Model" ), text( entity.GetValue( "model" ) ) );
		row( tr( "Parent" ), text( entity.GetValue( "parentname" ) ) );
		heading( tr( "Contents" ) );
		row( tr( "Keys" ), QString::number( std::ranges::count_if( entity.m_Keys, []( const vt::map::EntityKey_t &key ) { return !key.m_bDeleted; } ) ) );
		row( tr( "Outputs" ), QString::number( entity.m_Connections.size() ) );
		if ( !entity.m_Solids.empty() )
			row( tr( "Solids" ), QString::number( entity.m_Solids.size() ) );
		heading( tr( "Editor" ) );
		row( tr( "Visgroups" ), visgroupNames( entity.m_Editor.m_Visgroups ) );
		row( tr( "Auto visgroups" ), autoNames( selection[ 0 ] ) );
		row( tr( "Group" ), entity.m_Editor.m_nGroup ? QString::number( entity.m_Editor.m_nGroup ) : QString{} );
		row( tr( "Object" ), QString::number( selection[ 0 ] ) );
		bounds( m_Document.GetObjectBounds( selection[ 0 ] ) );
	}
	else if ( selection.size() == 1 )
	{
		const vt::map::Solid_t &solid = map.m_Solids[ pScene->GetIndex( selection[ 0 ] ) ];
		heading( tr( "Solid" ) );
		row( tr( "Hammer ID" ), QString::number( solid.m_nId ) );
		row( tr( "Belongs to" ), solid.m_nEntity >= 0 && static_cast<std::size_t>( solid.m_nEntity ) < map.m_Entities.size() ? entityName( map.m_Entities[ solid.m_nEntity ] ) : tr( "the world" ) );
		row( tr( "Faces" ), QString::number( solid.m_Sides.size() ) );
		const auto nDisplacements = std::ranges::count_if( solid.m_Sides, []( const vt::map::Side_t &side ) { return static_cast<bool>( side.m_pDisp ); } );
		if ( nDisplacements > 0 )
			row( tr( "Displacements" ), QString::number( nDisplacements ) );
		QStringList materials;
		for ( const vt::map::Side_t &side : solid.m_Sides )
			if ( const QString szMaterial = text( side.m_szMaterial ); !materials.contains( szMaterial, Qt::CaseInsensitive ) )
				materials << szMaterial;
		row( materials.size() == 1 ? tr( "Material" ) : tr( "Materials" ), materials.join( QStringLiteral( ", " ) ) );
		heading( tr( "Editor" ) );
		row( tr( "Visgroups" ), visgroupNames( solid.m_Editor.m_Visgroups ) );
		row( tr( "Auto visgroups" ), autoNames( selection[ 0 ] ) );
		row( tr( "Group" ), solid.m_Editor.m_nGroup ? QString::number( solid.m_Editor.m_nGroup ) : QString{} );
		row( tr( "Object" ), QString::number( selection[ 0 ] ) );
		bounds( m_Document.GetObjectBounds( selection[ 0 ] ) );
	}
	else
	{
		std::size_t nSolids = 0, nEntities = 0;
		QStringList ids;
		for ( const std::uint32_t nObject : selection )
		{
			const bool bSolid = pScene->IsSolidObject( nObject );
			( bSolid ? nSolids : nEntities )++;
			ids << QString::number( bSolid ? map.m_Solids[ pScene->GetIndex( nObject ) ].m_nId : map.m_Entities[ pScene->GetIndex( nObject ) ].m_nId );
		}
		heading( tr( "Selection" ) );
		row( tr( "Objects" ), tr( "%1 (%2 solids, %3 entities)" ).arg( selection.size() ).arg( nSolids ).arg( nEntities ) );
		row( tr( "Hammer IDs" ), ids.join( QStringLiteral( " " ) ) );
		bounds( m_Document.GetSelectionBounds() );
	}
	m_pInfo->expandAll();
	if ( !m_pFitColumns->isChecked() )
		m_pInfo->resizeColumnToContents( 0 );
}

//-----------------------------------------------------------------------------
// Purpose: A heading picked brings its rows along.
//-----------------------------------------------------------------------------
int CMapProperties::CopyInfo( bool bAll )
{
	const QList<QTreeWidgetItem *> picked = m_pInfo->selectedItems();
	const bool bEvery = bAll || picked.isEmpty();
	QStringList lines;
	for ( int i = 0; i < m_pInfo->topLevelItemCount(); i++ )
	{
		QTreeWidgetItem *pHeading = m_pInfo->topLevelItem( i );
		const bool bWhole = bEvery || picked.contains( pHeading );
		QStringList rows;
		for ( int j = 0; j < pHeading->childCount(); j++ )
		{
			QTreeWidgetItem *pRow = pHeading->child( j );
			if ( bWhole || picked.contains( pRow ) )
				rows << QStringLiteral( "%1: %2" ).arg( pRow->text( 0 ), pRow->text( 1 ) );
		}
		if ( rows.isEmpty() )
			continue;
		// A heading comes along when all its rows do.
		if ( bWhole )
			lines << pHeading->text( 0 );
		lines << rows;
	}
	if ( !lines.isEmpty() )
		QGuiApplication::clipboard()->setText( lines.join( QLatin1Char( '\n' ) ) + QLatin1Char( '\n' ) );
	return static_cast<int>( lines.size() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::AddToNewVisgroup( const QString &szName )
{
	Apply( tr( "New Visgroup" ), [ szName = szName.toStdString(), selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return vt::map::NewVisgroup( scene, szName, selection );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::SetInVisgroup( int nId, bool bIn )
{
	Apply( bIn ? tr( "Add to Visgroup" ) : tr( "Remove from Visgroup" ), [ nId, bIn, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return bIn ? vt::map::JoinVisgroup( scene, selection, nId ) : vt::map::LeaveVisgroup( scene, selection, nId );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapProperties::CopyKeys()
{
	if ( m_Sheet.m_nEntities != 1 && !m_bWorld )
		return 0;
	QString szText;
	int nCopied = 0;
	for ( const vt::map::PropertyRow_t &row : m_Sheet.m_Rows )
	{
		if ( row.m_szValue.empty() )
			continue;
		szText += QStringLiteral( "\"%1\" \"%2\"\n" ).arg( FromStd( row.m_szKey ), FromStd( row.m_szValue ) );
		nCopied++;
	}
	if ( nCopied > 0 )
		QGuiApplication::clipboard()->setText( szText );
	return nCopied;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapProperties::PasteKeys()
{
	static const QRegularExpression pair( QStringLiteral( R"re("([^"]+)"\s+"([^"]*)")re" ) );
	std::vector<std::pair<std::string, std::string>> keys;
	for ( auto it = pair.globalMatch( QGuiApplication::clipboard()->text() ); it.hasNext(); )
	{
		const QRegularExpressionMatch match = it.next();
		const QString szKey = match.captured( 1 );
		if ( szKey.compare( u"classname", Qt::CaseInsensitive ) == 0 || szKey.compare( u"origin", Qt::CaseInsensitive ) == 0 || szKey.compare( u"id", Qt::CaseInsensitive ) == 0 || szKey.compare( u"hammerid", Qt::CaseInsensitive ) == 0 )
			continue;
		keys.emplace_back( szKey.toStdString(), match.captured( 2 ).toStdString() );
	}
	if ( keys.empty() || ( m_Sheet.m_nEntities == 0 && !m_bWorld ) )
		return false;
	Apply( tr( "Paste Keyvalues" ), [ this, keys, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) {
			for ( const auto &[ szKey, szValue ] : keys )
				vt::map::SetKeyValue( scene.m_Map, entity, szKey, szValue );
		} );
	} );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The FGD types Browse picks for.
//-----------------------------------------------------------------------------
bool CMapProperties::IsBrowsable( const std::string &szType )
{
	return szType == "sound" || szType == "particlesystem" || szType == "studio" || szType == "sprite" || szType == "material" || szType == "decal";
}

//-----------------------------------------------------------------------------
// Purpose: A key's value picked by its type: materials, decals and sprites from the texture
//          browser, models from the model browser, particle systems from the particle browser,
//          sounds from the names the editor lists; the pick is one step to undo.
//-----------------------------------------------------------------------------
void CMapProperties::BrowseKey( std::size_t nRow )
{
	if ( nRow >= m_Sheet.m_Rows.size() )
		return;
	const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ nRow ];
	const QString szCurrent = FromStd( row.m_szValue );
	std::optional<QString> picked;
	if ( IsColorType( row.m_szType ) )
	{
		const bool bUnit = row.m_szType == "color1";
		const auto current = ParseColor( szCurrent, bUnit );
		const QColor color = QColorDialog::getColor( current ? current->first : QColor( Qt::white ), this, tr( "Pick %1" ).arg( FromStd( row.m_szName ) ) );
		if ( color.isValid() )
			picked = FormatColor( color, bUnit, current ? current->second : QString{} );
	}
	else if ( row.m_szType == "material" || row.m_szType == "decal" || row.m_szType == "sprite" || row.m_szType == "studio" || ( row.m_szType == "particlesystem" && m_pfnPick ) )
	{
		if ( m_pfnPick )
			picked = m_pfnPick( row.m_szType, szCurrent );
	}
	else if ( m_pfnNames && IsSoundKey( row ) )
	{
		CMapNamePicker picker( tr( "Sounds" ), m_pfnNames( "sound" ), szCurrent, this );
		if ( m_pfnPlaySound )
			picker.AddPreviewButtons( [ this ]( const QString &szName ) { PreviewSound( szName ); }, m_pfnStopSound );
		if ( picker.exec() == QDialog::Accepted && !picker.GetPicked().isEmpty() )
			picked = picker.GetPicked();
	}
	else if ( m_pfnNames )
	{
		picked = CMapNamePicker::Pick( this, tr( "Particle Systems" ), m_pfnNames( row.m_szType ), szCurrent );
	}
	if ( picked && *picked != szCurrent )
		CommitKey( nRow, picked->toStdString() );
}

//-----------------------------------------------------------------------------
// Purpose: Keys by their FGD type, and the few that name something by their class and key
//          alone (the FGDs type them as plain strings). A sound key naming a file rather than
//          a soundscript entry has nothing to open.
//-----------------------------------------------------------------------------
MapAsset_t CMapProperties::AssetOf( const vt::map::PropertyRow_t &row ) const
{
	using vt::kv1::EqualsIgnoreCase;
	const std::string &szKey = row.m_szKey;
	const std::string &szClass = m_Sheet.m_szClass;
	if ( row.m_szType == "studio" )
		return MapAsset_t::MAP_ASSET_MODEL;
	if ( row.m_szType == "particlesystem" )
		return MapAsset_t::MAP_ASSET_PARTICLE;
	if ( IsSoundKey( row ) )
	{
		const QString szValue = FromStd( row.m_szValue );
		for ( const char *pszExtension : { ".wav", ".mp3", ".ogg" } )
			if ( szValue.endsWith( QLatin1String( pszExtension ), Qt::CaseInsensitive ) )
				return MapAsset_t::MAP_ASSET_NONE;
		return MapAsset_t::MAP_ASSET_SOUND;
	}
	if ( row.m_szType == "material" || row.m_szType == "decal" || row.m_szType == "sprite" )
		return MapAsset_t::MAP_ASSET_MATERIAL;
	if ( EqualsIgnoreCase( szKey, "soundscape" ) && FromStd( szClass ).startsWith( u"env_soundscape", Qt::CaseInsensitive ) )
		return MapAsset_t::MAP_ASSET_SOUNDSCAPE;
	if ( EqualsIgnoreCase( szKey, "vscripts" ) )
		return MapAsset_t::MAP_ASSET_SCRIPT;
	if ( m_bWorld || EqualsIgnoreCase( szClass, "worldspawn" ) )
	{
		if ( EqualsIgnoreCase( szKey, "skyname" ) )
			return MapAsset_t::MAP_ASSET_SKY;
		if ( EqualsIgnoreCase( szKey, "detailvbsp" ) )
			return MapAsset_t::MAP_ASSET_DETAIL;
		if ( EqualsIgnoreCase( szKey, "detailmaterial" ) )
			return MapAsset_t::MAP_ASSET_MATERIAL;
	}
	return MapAsset_t::MAP_ASSET_NONE;
}

//-----------------------------------------------------------------------------
// Purpose: The editors as the game file browser's buttons name them.
//-----------------------------------------------------------------------------
QString CMapProperties::OpenText( MapAsset_t nAsset )
{
	switch ( nAsset )
	{
		case MapAsset_t::MAP_ASSET_MODEL: return tr( "Open in Model Viewer" );
		case MapAsset_t::MAP_ASSET_PARTICLE: return tr( "Open in Particle Editor" );
		case MapAsset_t::MAP_ASSET_SOUND: return tr( "Open Soundscript in Editor" );
		case MapAsset_t::MAP_ASSET_SOUNDSCAPE: return tr( "Open Soundscape in Editor" );
		case MapAsset_t::MAP_ASSET_SKY: return tr( "Open Sky in Editor" );
		case MapAsset_t::MAP_ASSET_DETAIL: return tr( "Open in Details Editor" );
		case MapAsset_t::MAP_ASSET_MATERIAL: return tr( "Edit Material" );
		case MapAsset_t::MAP_ASSET_SCRIPT: return tr( "Open in Script Editor" );
		case MapAsset_t::MAP_ASSET_NONE: break;
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: The row's value to its editor, through the map tab.
//-----------------------------------------------------------------------------
void CMapProperties::OpenKey( std::size_t nRow )
{
	if ( nRow >= m_Sheet.m_Rows.size() || !m_pfnOpen )
		return;
	const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ nRow ];
	const MapAsset_t nAsset = AssetOf( row );
	if ( nAsset != MapAsset_t::MAP_ASSET_NONE && !row.m_bDiffers && !row.m_szValue.empty() )
		m_pfnOpen( nAsset, FromStd( row.m_szValue ) );
}

//-----------------------------------------------------------------------------
// Purpose: Connect the sheet and its picker to the map tab's shared sound player.
//-----------------------------------------------------------------------------
void CMapProperties::SetSoundPreview( SoundPreview_t pfnPlay, std::function<void()> pfnStop )
{
	m_pfnPlaySound = std::move( pfnPlay );
	m_pfnStopSound = std::move( pfnStop );
}

//-----------------------------------------------------------------------------
// Purpose: Refresh the play button when its sound starts, stops or finishes.
//-----------------------------------------------------------------------------
void CMapProperties::SetSoundPlaying( bool bPlaying )
{
	m_bSoundPlaying = bPlaying;
	ShowHelp();
}

//-----------------------------------------------------------------------------
// Purpose: Some FGDs describe ambient_generic's message as a string.
//-----------------------------------------------------------------------------
bool CMapProperties::IsSoundKey( const vt::map::PropertyRow_t &row ) const
{
	return row.m_szType == "sound" || ( vt::kv1::EqualsIgnoreCase( row.m_szKey, "message" ) && vt::kv1::EqualsIgnoreCase( m_Sheet.m_szClass, "ambient_generic" ) );
}

//-----------------------------------------------------------------------------
// Purpose: Apply an ambient_generic's own pitch and volume to the preview.
//-----------------------------------------------------------------------------
void CMapProperties::PreviewSound( const QString &szName )
{
	if ( !m_pfnPlaySound || szName.isEmpty() )
		return;
	std::optional<double> pitch, volume;
	if ( vt::kv1::EqualsIgnoreCase( m_Sheet.m_szClass, "ambient_generic" ) )
	{
		for ( const auto &row : m_Sheet.m_Rows )
		{
			if ( row.m_bDiffers )
				continue;
			if ( vt::kv1::EqualsIgnoreCase( row.m_szKey, "pitch" ) )
				pitch = vt::ParseNumber<double>( row.m_szValue );
			else if ( vt::kv1::EqualsIgnoreCase( row.m_szKey, "health" ) )
				volume = vt::ParseNumber<double>( row.m_szValue );
		}
		if ( volume )
			volume = *volume / 10.0;
	}
	m_pfnPlaySound( szName, pitch, volume );
}

//-----------------------------------------------------------------------------
// Purpose: The item showing a sheet row, wherever its group put it.
//-----------------------------------------------------------------------------
QTreeWidgetItem *CMapProperties::GetKeyItem( std::size_t nRow ) const
{
	for ( QTreeWidgetItemIterator it( m_pKeys ); *it; ++it )
	{
		if ( ( *it )->data( 0, ROLE_ROW ).toULongLong() == nRow )
			return *it;
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: The reference window, made the first time, then shown and brought forward.
//-----------------------------------------------------------------------------
void CMapProperties::ShowReference()
{
	if ( !m_pReference )
	{
		m_pReference = new QDialog( this, Qt::Tool );
		m_pReference->setObjectName( QStringLiteral( "mapPropertiesReferenceWindow" ) );
		m_pReference->resize( 560, 640 );
		auto *pLayout = new QVBoxLayout( m_pReference );
		pLayout->setContentsMargins( 0, 0, 0, 0 );
		m_pReferenceText = new QTextBrowser;
		m_pReferenceText->setObjectName( QStringLiteral( "mapPropertiesReferenceText" ) );
		m_pReferenceText->setOpenLinks( false );
		pLayout->addWidget( m_pReferenceText );
	}
	m_pReference->show();
	RefreshReference();
	m_pReference->raise();
	m_pReference->activateWindow();
}

//-----------------------------------------------------------------------------
// Purpose: The open reference follows the selection's class.
//-----------------------------------------------------------------------------
void CMapProperties::RefreshReference()
{
	if ( !m_pReference || !m_pReference->isVisible() )
		return;
	const vt::map::CScene *pScene = m_Document.GetScene();
	const std::string szClass = m_bWorld ? std::string{ "worldspawn" } : m_Sheet.m_szClass;
	const vt::map::FgdClass_t *pClass = pScene && pScene->m_pFgd && !szClass.empty() ? pScene->m_pFgd->Find( szClass ) : nullptr;
	m_pReference->setWindowTitle( pClass ? tr( "%1 - Reference" ).arg( FromStd( pClass->m_szName ) ) : tr( "Reference" ) );
	m_pReferenceText->setHtml( pClass ? ReferenceHtml( *pClass ) : QStringLiteral( "<p>%1</p>" ).arg( m_Sheet.m_szClass.empty() && m_Sheet.m_nEntities > 1 ? tr( "The selected entities are of different classes." ) : szClass.empty() ? tr( "Select an entity to see its class here." )
																																																									   : tr( "The game data has no class %1." ).arg( FromStd( szClass ).toHtmlEscaped() ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The game data's word for the class, in a page: its description, then each key
//          (grouped by the class that declares it) with its type, default and what its
//          choices mean, the flags, the inputs and the outputs.
//-----------------------------------------------------------------------------
QString CMapProperties::ReferenceHtml( const vt::map::FgdClass_t &fgdClass )
{
	// FGD descriptions write line breaks as \n.
	const auto text = []( const std::string &sz ) { return FromStd( sz ).toHtmlEscaped().replace( QStringLiteral( "\\n" ), QStringLiteral( "<br>" ) ).replace( QStringLiteral( "\n" ), QStringLiteral( "<br>" ) ); };
	const auto kind = [ & ]() -> QString {
		switch ( fgdClass.m_nKind )
		{
			case vt::map::FgdClassKind_t::FGD_CLASS_KIND_SOLID: return tr( "Brush entity" );
			case vt::map::FgdClassKind_t::FGD_CLASS_KIND_NPC: return tr( "NPC" );
			case vt::map::FgdClassKind_t::FGD_CLASS_KIND_FILTER: return tr( "Filter" );
			case vt::map::FgdClassKind_t::FGD_CLASS_KIND_KEYFRAME: return tr( "Keyframe entity" );
			case vt::map::FgdClassKind_t::FGD_CLASS_KIND_MOVE: return tr( "Move entity" );
			case vt::map::FgdClassKind_t::FGD_CLASS_KIND_BASE: return tr( "Base class" );
			default: return tr( "Point entity" );
		}
	};
	QString szHtml;
	szHtml += QStringLiteral( "<h2>%1</h2><p><i>%2</i>" ).arg( FromStd( fgdClass.m_szName ).toHtmlEscaped(), kind() );
	if ( !fgdClass.m_Bases.empty() )
	{
		QStringList bases;
		for ( const std::string &szBase : fgdClass.m_Bases )
			bases << FromStd( szBase ).toHtmlEscaped();
		szHtml += QStringLiteral( " &middot; %1 %2" ).arg( tr( "takes from" ), bases.join( QStringLiteral( ", " ) ) );
	}
	szHtml += QStringLiteral( "</p>" );
	szHtml += fgdClass.m_szDescription.empty() ? QStringLiteral( "<p>%1</p>" ).arg( tr( "The game data doesn't describe this class." ) ) : QStringLiteral( "<p>%1</p>" ).arg( text( fgdClass.m_szDescription ) );

	// Keys, by the class that declares them: the class's own first.
	std::vector<std::string> groups;
	for ( const vt::map::FgdKey_t &key : fgdClass.m_Keys )
		if ( key.m_szType != "flags" && std::ranges::find( groups, key.m_szFrom ) == groups.end() )
			groups.push_back( key.m_szFrom );
	// As Object Properties orders them: the name's and the parent's groups first, then the class's own.
	const auto rank = [ & ]( const std::string &szGroup ) {
		const auto holds = [ & ]( std::string_view szKey ) { return std::ranges::any_of( fgdClass.m_Keys, [ & ]( const vt::map::FgdKey_t &key ) { return key.m_szFrom == szGroup && vt::kv1::EqualsIgnoreCase( key.m_szName, szKey ); } ); };
		return holds( "targetname" ) ? 0 : holds( "parentname" )      ? 1
			: vt::kv1::EqualsIgnoreCase( szGroup, fgdClass.m_szName ) ? 2
																	  : 3;
	};
	std::ranges::stable_sort( groups, {}, rank );
	if ( !groups.empty() )
		szHtml += QStringLiteral( "<h3>%1</h3>" ).arg( tr( "Keys" ) );
	for ( const std::string &szGroup : groups )
	{
		if ( groups.size() > 1 )
			szHtml += QStringLiteral( "<h4>%1</h4>" ).arg( FromStd( szGroup ).toHtmlEscaped() );
		szHtml += QStringLiteral( "<dl>" );
		for ( const vt::map::FgdKey_t &key : fgdClass.m_Keys )
		{
			if ( key.m_szType == "flags" || key.m_szFrom != szGroup )
				continue;
			const QString szName = FromStd( key.m_szDisplayName.empty() ? key.m_szName : key.m_szDisplayName ).toHtmlEscaped();
			QString szFacts = QStringLiteral( "<code>%1</code> &middot; %2" ).arg( FromStd( key.m_szName ).toHtmlEscaped(), FromStd( key.m_szType ).toHtmlEscaped() );
			if ( !key.m_szDefault.empty() )
				szFacts += QStringLiteral( " &middot; %1 <code>%2</code>" ).arg( tr( "default" ), FromStd( key.m_szDefault ).toHtmlEscaped() );
			if ( key.m_bReadOnly )
				szFacts += QStringLiteral( " &middot; %1" ).arg( tr( "read only" ) );
			szHtml += QStringLiteral( "<dt><b>%1</b> <small>%2</small></dt><dd>%3" ).arg( szName, szFacts, key.m_szDescription.empty() ? QString{} : text( key.m_szDescription ) );
			if ( !key.m_Choices.empty() )
			{
				szHtml += QStringLiteral( "<ul>" );
				for ( const vt::map::FgdChoice_t &choice : key.m_Choices )
				{
					szHtml += QStringLiteral( "<li><code>%1</code> %2%3</li>" ).arg( FromStd( choice.m_szValue ).toHtmlEscaped(), FromStd( choice.m_szName ).toHtmlEscaped(), choice.m_szDescription.empty() ? QString{} : QStringLiteral( ": " ) + text( choice.m_szDescription ) );
				}
				szHtml += QStringLiteral( "</ul>" );
			}
			szHtml += QStringLiteral( "</dd>" );
		}
		szHtml += QStringLiteral( "</dl>" );
	}

	// Flags: each bit, ticked on a new entity or not.
	for ( const vt::map::FgdKey_t &key : fgdClass.m_Keys )
	{
		if ( key.m_szType != "flags" || key.m_Choices.empty() )
			continue;
		szHtml += QStringLiteral( "<h3>%1</h3><ul>" ).arg( tr( "Flags" ) );
		for ( const vt::map::FgdChoice_t &choice : key.m_Choices )
		{
			szHtml += QStringLiteral( "<li><code>%1</code> <b>%2</b>%3%4</li>" ).arg( FromStd( choice.m_szValue ).toHtmlEscaped(), FromStd( choice.m_szName ).toHtmlEscaped(), choice.m_bDefault ? QStringLiteral( " <small>(%1)</small>" ).arg( tr( "on by default" ) ) : QString{}, choice.m_szDescription.empty() ? QString{} : QStringLiteral( ": " ) + text( choice.m_szDescription ) );
		}
		szHtml += QStringLiteral( "</ul>" );
	}

	const auto io = [ & ]( const QString &szTitle, const std::vector<vt::map::FgdIo_t> &list ) {
		if ( list.empty() )
			return;
		szHtml += QStringLiteral( "<h3>%1</h3><dl>" ).arg( szTitle );
		for ( const vt::map::FgdIo_t &entry : list )
		{
			const QString szType = entry.m_szType == "void" ? QString{} : QStringLiteral( " <small>(%1)</small>" ).arg( FromStd( entry.m_szType ).toHtmlEscaped() );
			szHtml += QStringLiteral( "<dt><b>%1</b>%2</dt><dd>%3</dd>" ).arg( FromStd( entry.m_szName ).toHtmlEscaped(), szType, text( entry.m_szDescription ) );
		}
		szHtml += QStringLiteral( "</dl>" );
	};
	io( tr( "Inputs" ), fgdClass.m_Inputs );
	io( tr( "Outputs" ), fgdClass.m_Outputs );
	return szHtml;
}

//-----------------------------------------------------------------------------
// Purpose: The selected key's help, or the class's when no key is picked.
//-----------------------------------------------------------------------------
void CMapProperties::ShowHelp()
{
	if ( m_bFilling )
		return;
	const QTreeWidgetItem *pItem = m_pKeys->currentItem();
	const std::size_t i = pItem ? pItem->data( 0, ROLE_ROW ).toULongLong() : m_Sheet.m_Rows.size();
	const bool bPlaying = m_bSoundPlaying;
	m_pPlaySound->setVisible( bPlaying );
	m_pPlaySound->setEnabled( bPlaying );
	m_pPlaySound->setText( bPlaying ? tr( "Stop Sound" ) : tr( "Play Sound" ) );
	if ( i < m_Sheet.m_Rows.size() )
	{
		const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ i ];
		m_pBrowseInstance->setVisible( row.m_szKey == "file" && m_Sheet.m_szClass == "func_instance" );
		const bool bSound = IsSoundKey( row );
		const bool bColor = IsColorType( row.m_szType );
		m_pBrowseKey->setVisible( bColor || ( ( bSound || IsBrowsable( row.m_szType ) ) && ( m_pfnNames || m_pfnPick ) ) );
		m_pBrowseKey->setText( bColor ? tr( "Pick Color…" ) : tr( "Browse…" ) );
		const MapAsset_t nAsset = m_pfnOpen ? AssetOf( row ) : MapAsset_t::MAP_ASSET_NONE;
		m_pOpenKey->setVisible( nAsset != MapAsset_t::MAP_ASSET_NONE );
		m_pOpenKey->setText( OpenText( nAsset ) );
		m_pOpenKey->setEnabled( !row.m_bDiffers && !row.m_szValue.empty() );
		m_pPlaySound->setVisible( bPlaying || ( bSound && static_cast<bool>( m_pfnPlaySound ) ) );
		m_pPlaySound->setEnabled( bPlaying || ( !row.m_bDiffers && !row.m_szValue.empty() ) );
		const bool bSides = ( row.m_szKey == "sides" || row.m_szKey == "sides2" ) && ( m_Sheet.m_szClass == "info_overlay" || m_Sheet.m_szClass == "info_overlay_transition" );
		m_pPickFaces->setVisible( bSides );
		PreviewSides( i, FromStd( row.m_szValue ) );
		if ( !m_szFacePickKey.isEmpty() && ( !bSides || m_szFacePickKey != FromStd( row.m_szKey ) ) )
			emit FacePickRequested( {} );
		m_pHelp->setText( row.m_szHelp.empty() ? FromStd( row.m_szKey ) : QStringLiteral( "%1: %2" ).arg( FromStd( row.m_szKey ), FromStd( row.m_szHelp ) ) );
		return;
	}
	m_pMissingSides->clear();
	emit FacesHighlighted( {}, {} );
	m_pPickFaces->hide();
	m_pBrowseInstance->hide();
	m_pBrowseKey->hide();
	m_pOpenKey->hide();
	if ( !m_szFacePickKey.isEmpty() )
		emit FacePickRequested( {} );
	m_pHelp->setText( FromStd( m_Sheet.m_szClassHelp ) );
}

//-----------------------------------------------------------------------------
// Purpose: Show receiving faces while a side list is current, including unfinished value edits.
//-----------------------------------------------------------------------------
void CMapProperties::PreviewSides( std::size_t nRow, const QString &szValue )
{
	const auto *pScene = m_Document.GetScene();
	const std::string szKey = nRow < m_Sheet.m_Rows.size() ? m_Sheet.m_Rows[ nRow ].m_szKey : "";
	if ( ( szKey != "sides" && szKey != "sides2" ) || !pScene )
	{
		m_pMissingSides->clear();
		emit FacesHighlighted( {}, {} );
		return;
	}
	QStringList missing;
	for ( const QString &szId : szValue.split( QRegularExpression( "\\s+" ), Qt::SkipEmptyParts ) )
	{
		bool bNumber = false;
		const int nId = szId.toInt( &bNumber );
		if ( bNumber && !pScene->FindSide( nId ) )
			missing << szId;
	}
	m_pMissingSides->setText( missing.empty() ? QString{} : tr( "Missing sides: %1" ).arg( missing.join( ", " ) ) );
	emit FacesHighlighted( FromStd( szKey ), szValue );
}

//-----------------------------------------------------------------------------
// Purpose: The instance file key uses the shared chooser and remains editable as a relative path.
//-----------------------------------------------------------------------------
void CMapProperties::BrowseInstanceFile()
{
	const auto szFile = AskOpenFile( this, tr( "Instance Map" ), {}, tr( "Hammer maps (*.vmf)" ) );
	if ( szFile.isEmpty() )
		return;
	for ( std::size_t n = 0; n < m_Sheet.m_Rows.size(); ++n )
		if ( m_Sheet.m_Rows[ n ].m_szKey == "file" )
		{
			std::string szValue = szFile.toStdString();
			if ( const auto *pScene = m_Document.GetScene(); pScene && !pScene->m_InstanceOptions.m_MapFile.empty() )
			{
				std::error_code error;
				const auto relative = std::filesystem::relative( std::filesystem::path{ szValue }, pScene->m_InstanceOptions.m_MapFile.parent_path(), error );
				if ( !error )
					szValue = relative.generic_string();
			}
			CommitKey( n, szValue );
			break;
		}
}

//-----------------------------------------------------------------------------
// Purpose: Keep the Pick button synchronized with Escape and the map's active face picker.
//-----------------------------------------------------------------------------
void CMapProperties::SetFacePickKey( const QString &szKey )
{
	m_szFacePickKey = szKey;
	const QSignalBlocker blocker( m_pPickFaces );
	m_pPickFaces->setChecked( !szKey.isEmpty() );
}

//-----------------------------------------------------------------------------
// Purpose: Selects the other end of the current output: the entities it is sent to, or the
//          one it comes from.
//-----------------------------------------------------------------------------
void CMapProperties::Mark( const QTreeWidget *pList )
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	const QTreeWidgetItem *pItem = pList->currentItem();
	if ( !pScene || !pItem )
	{
		return;
	}
	const std::size_t i = pItem->data( 0, ROLE_ROW ).toULongLong();
	std::vector<std::uint32_t> objects;
	if ( pList == m_pInputs && i < m_Sheet.m_Inputs.size() )
	{
		objects = m_Document.Expand( m_Sheet.m_Inputs[ i ].m_nObject );
	}
	else if ( pList == m_pOutputs && i < m_Sheet.m_Outputs.size() )
	{
		const std::string &szTarget = m_Sheet.m_Outputs[ i ].m_szEntity;
		for ( std::size_t e = 0; e < pScene->m_Map.m_Entities.size(); e++ )
		{
			const std::string_view szName = pScene->m_Map.m_Entities[ e ].GetValue( "targetname" );
			if ( !szName.empty() && vt::map::TargetMatches( szTarget, szName ) )
			{
				const std::vector<std::uint32_t> more = m_Document.Expand( pScene->EntityObject( e ) );
				objects.insert( objects.end(), more.begin(), more.end() );
			}
		}
	}
	if ( !objects.empty() )
	{
		m_Document.SetSelection( std::move( objects ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::FocusKeys()
{
	m_pTabs->setCurrentIndex( 0 );
	m_pKeys->setFocus();
	if ( !m_pKeys->currentItem() )
	{
		if ( QTreeWidgetItem *pFirst = GetKeyItem( 0 ) )
			m_pKeys->setCurrentItem( pFirst );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Made once the list is done with its editor: the list is filled again from the map
//          as the edit goes through, which mustn't happen under the editor's feet.
//-----------------------------------------------------------------------------
void CMapProperties::Apply( const QString &szName, std::function<vt::map::MapEdit_t( const vt::map::CScene & )> pfnEdit )
{
	QTimer::singleShot( 0, this, [ this, szName, pfnEdit = std::move( pfnEdit ) ] {
		const vt::map::CScene *pScene = m_Document.GetScene();
		if ( !pScene )
		{
			return;
		}
		vt::map::MapEdit_t edit = pfnEdit( *pScene );
		if ( !edit.IsEmpty() )
		{
			m_Document.Edit( std::move( edit ), szName );
		}
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The selected entities changed by pfnEdit, or the world when the panel shows it.
//-----------------------------------------------------------------------------
vt::map::MapEdit_t CMapProperties::EditShown( const vt::map::CScene &scene, const std::vector<std::uint32_t> &selection, const std::function<void( vt::map::Entity_t & )> &pfnEdit ) const
{
	return m_bWorld ? vt::map::EditWorld( scene, pfnEdit ) : vt::map::EditEntities( scene, selection, pfnEdit );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapProperties::TargetExists( const std::string &szTarget ) const
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene || szTarget.empty() )
	{
		return true;
	}
	for ( const vt::map::Entity_t &entity : pScene->m_Map.m_Entities )
	{
		if ( entity.m_bDeleted )
		{
			continue;
		}
		const std::string_view szName = entity.GetValue( "targetname" );
		if ( ( !szName.empty() && vt::map::TargetMatches( szTarget, szName ) ) || vt::kv1::EqualsIgnoreCase( entity.GetClassname(), szTarget ) )
		{
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: Every selected entity gets the value (an empty one on a key the game data knows
//          takes the key out, so its default holds again).
//-----------------------------------------------------------------------------
void CMapProperties::CommitKey( std::size_t nRow, const std::string &szValue )
{
	if ( nRow >= m_Sheet.m_Rows.size() )
	{
		return;
	}
	const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ nRow ];
	if ( !row.m_bDiffers && szValue == row.m_szValue )
	{
		return;
	}
	const std::string szKey = row.m_szKey;
	const bool bRemove = szValue.empty() && !row.m_szType.empty();
	Apply( tr( "Change %1" ).arg( FromStd( szKey ) ), [ this, szKey, szValue, bRemove, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) {
			if ( szKey.starts_with( '$' ) )
			{
				(void)vt::map::SetInstanceParameter( scene.m_Map, entity, szKey, szValue );
			}
			else if ( bRemove )
			{
				vt::map::RemoveKey( entity, szKey );
			}
			else
			{
				vt::map::SetKeyValue( scene.m_Map, entity, szKey, szValue );
			}
		} );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: SmartEdit off: the key itself changed; its value goes with it.
//-----------------------------------------------------------------------------
void CMapProperties::RenameKey( std::size_t nRow, const std::string &szKey )
{
	if ( nRow >= m_Sheet.m_Rows.size() || szKey.empty() || szKey == m_Sheet.m_Rows[ nRow ].m_szKey )
	{
		return;
	}
	const std::string szOld = m_Sheet.m_Rows[ nRow ].m_szKey;
	const std::string szValue = m_Sheet.m_Rows[ nRow ].m_szValue;
	Apply( tr( "Rename %1" ).arg( FromStd( szOld ) ), [ this, szOld, szKey, szValue, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) {
			vt::map::RemoveKey( entity, szOld );
			vt::map::SetKeyValue( scene.m_Map, entity, szKey, szValue );
		} );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::CommitClass( const std::string &szClass )
{
	if ( m_Sheet.m_nEntities == 0 || szClass.empty() || vt::kv1::EqualsIgnoreCase( szClass, m_Sheet.m_szClass ) )
	{
		return;
	}
	Apply( tr( "Change Class" ), [ this, szClass, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) { vt::map::ChangeClass( scene.m_Map, scene.m_pFgd.get(), entity, szClass ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: SmartEdit off: a key named newkey (a number on it when that is taken), to rename
//          and fill in.
//-----------------------------------------------------------------------------
void CMapProperties::AddKey()
{
	std::string szKey = "newkey";
	for ( int n = 2; std::ranges::any_of( m_Sheet.m_Rows, [ & ]( const vt::map::PropertyRow_t &row ) { return row.m_szKey == szKey; } ); n++ )
	{
		szKey = "newkey" + std::to_string( n );
	}
	Apply( tr( "Add Key" ), [ this, szKey, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetKeyValue( scene.m_Map, entity, szKey, "" ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::RemoveKey()
{
	RemoveKeyAt( m_pKeys->currentItem() ? std::optional<std::size_t>{ m_pKeys->currentItem()->data( 0, ROLE_ROW ).toULongLong() } : std::nullopt );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::string> CMapProperties::GetKeyDefault( std::size_t nRow ) const
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene || !pScene->m_pFgd || nRow >= m_Sheet.m_Rows.size() || m_Sheet.m_szClass.empty() )
		return std::nullopt;
	const vt::map::FgdClass_t *pClass = pScene->m_pFgd->Find( m_Sheet.m_szClass );
	const vt::map::FgdKey_t *pKey = pClass ? pClass->FindKey( m_Sheet.m_Rows[ nRow ].m_szKey ) : nullptr;
	if ( !pKey )
		return std::nullopt;
	return pKey->m_szDefault;
}

//-----------------------------------------------------------------------------
// Purpose: A key's row: its FGD default put back, its value copied or pasted over, the key
//          taken off; and every key copied as "key" "value" lines (a block's insides).
//-----------------------------------------------------------------------------
void CMapProperties::ShowKeyMenu( std::optional<std::size_t> nRow, const QPoint &globalAt )
{
	if ( m_Sheet.m_nEntities == 0 && !m_bWorld )
		return;
	if ( nRow && *nRow >= m_Sheet.m_Rows.size() )
		nRow.reset();
	QMenu menu( this );
	menu.setObjectName( QStringLiteral( "mapKeyMenu" ) );
	if ( nRow )
	{
		const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ *nRow ];
		const std::optional<std::string> szDefault = GetKeyDefault( *nRow );
		const std::size_t n = *nRow;
		if ( const MapAsset_t nAsset = m_pfnOpen ? AssetOf( row ) : MapAsset_t::MAP_ASSET_NONE; nAsset != MapAsset_t::MAP_ASSET_NONE )
		{
			QAction *pOpen = menu.addAction( OpenText( nAsset ), this, [ this, n ] { OpenKey( n ); } );
			pOpen->setObjectName( QStringLiteral( "mapKeyOpen" ) );
			pOpen->setEnabled( !row.m_bDiffers && !row.m_szValue.empty() );
			menu.addSeparator();
		}
		QAction *pReset = menu.addAction( szDefault ? tr( "Reset to Default (%1)" ).arg( FromStd( szDefault->empty() ? std::string{ "empty" } : *szDefault ) ) : tr( "Reset to Default" ), this, [ this, n, szDefault ] { CommitKey( n, *szDefault ); } );
		pReset->setObjectName( QStringLiteral( "mapKeyReset" ) );
		pReset->setEnabled( szDefault.has_value() && ( row.m_bDiffers || row.m_szValue != *szDefault || row.m_bDefault ) );
		menu.addAction( tr( "Copy Value" ), this, [ szValue = row.m_szValue ] { QGuiApplication::clipboard()->setText( FromStd( szValue ) ); } )->setObjectName( QStringLiteral( "mapKeyCopy" ) );
		const QString szClip = QGuiApplication::clipboard()->text();
		QAction *pPaste = menu.addAction( tr( "Paste Value" ), this, [ this, n, szClip ] { CommitKey( n, szClip.toStdString() ); } );
		pPaste->setObjectName( QStringLiteral( "mapKeyPaste" ) );
		pPaste->setEnabled( !szClip.isEmpty() && !szClip.contains( u'\n' ) && !szClip.contains( u'"' ) );
		menu.addAction( tr( "Remove Key" ), this, [ this, n ] { RemoveKeyAt( n ); } )->setEnabled( !row.m_bDefault );
		menu.addSeparator();
	}
	menu.addAction( tr( "Copy All Keys" ), this, [ this ] {
			QString szText;
			for ( const vt::map::PropertyRow_t &row : m_Sheet.m_Rows )
			{
				if ( !row.m_bDefault && !row.m_bDiffers )
					szText += QStringLiteral( "\"%1\" \"%2\"\n" ).arg( FromStd( row.m_szKey ), FromStd( row.m_szValue ) );
			}
			QGuiApplication::clipboard()->setText( szText );
		} )
		->setObjectName( QStringLiteral( "mapKeyCopyAll" ) );
	menu.addAction( tr( "Add Key" ), this, &CMapProperties::AddKey );
	menu.exec( globalAt );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::RemoveKeyAt( std::optional<std::size_t> nRowAt )
{
	const std::size_t nRow = nRowAt.value_or( m_Sheet.m_Rows.size() );
	if ( nRow >= m_Sheet.m_Rows.size() )
	{
		return;
	}
	const std::string szKey = m_Sheet.m_Rows[ nRow ].m_szKey;
	Apply( tr( "Remove %1" ).arg( FromStd( szKey ) ), [ this, szKey, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) { vt::map::RemoveKey( entity, szKey ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: A flag ticked or cleared on every selected entity.
//-----------------------------------------------------------------------------
void CMapProperties::FlagChanged( QTreeWidgetItem *pItem )
{
	if ( m_bFilling || !pItem )
	{
		return;
	}
	const auto nBit = pItem->data( 0, ROLE_ROW ).toUInt();
	const bool bOn = pItem->checkState( 0 ) == Qt::Checked;
	if ( pItem->data( 0, ROLE_DISPLACEMENT ).toBool() )
	{
		Apply( tr( "Displacement Flags" ), [ nBit, bOn, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
			return vt::map::EditDisplacements( scene, vt::map::DisplacementFaces( scene, vt::map::FacesOf( scene, selection ) ), [ nBit, bOn ]( std::vector<vt::map::DispFace_t> &faces ) {
				bool bChanged = false;
				for ( vt::map::DispFace_t &face : faces )
				{
					const int nWas = face.m_pDisp->m_nFlags;
					face.m_pDisp->m_nFlags = bOn ? nWas | static_cast<int>( nBit ) : nWas & ~static_cast<int>( nBit );
					bChanged = bChanged || nWas != face.m_pDisp->m_nFlags;
				}
				return bChanged;
			} );
		} );
		return;
	}
	Apply( tr( "Change Flags" ), [ this, nBit, bOn, nDefault = m_Sheet.m_nFlagsDefault, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetSpawnFlag( scene.m_Map, entity, nBit, bOn, nDefault ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The outputs of one entity, as the list shows them (a changed cell already in it).
//          Their text goes into the map's store, which every scene shares, so the views into
//          it hold until the edit is made.
//-----------------------------------------------------------------------------
std::vector<vt::map::Connection_t> CMapProperties::OutputsOf( std::uint32_t nObject ) const
{
	std::vector<vt::map::Connection_t> outputs;
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene )
	{
		return outputs;
	}
	auto store = [ & ]( const QString &sz ) { return pScene->m_Map.Store( sz.toStdString() ); };
	const int nEntity = nObject == vt::map::WORLD_OBJECT ? -1 : pScene->GetObjectEntity( nObject );
	const vt::map::Entity_t &owner = nEntity >= 0 ? pScene->m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ] : pScene->m_Map.m_World;
	const char chSeparator = owner.m_Connections.empty() ? '\x1b' : owner.m_Connections.front().m_chSeparator;
	// In the map's order, however the list is sorted.
	for ( std::size_t nRow = 0; nRow < m_Sheet.m_Outputs.size(); nRow++ )
	{
		const QTreeWidgetItem *pItem = OutputItem( nRow );
		if ( !pItem || pItem->data( 0, ROLE_OBJECT ).toUInt() != nObject )
		{
			continue;
		}
		vt::map::Connection_t out;
		out.m_szOutput = store( pItem->text( 0 ) );
		out.m_szTarget = store( pItem->text( 1 ) );
		out.m_szInput = store( pItem->text( 2 ) );
		out.m_szParameter = store( pItem->text( 3 ) );
		out.m_flDelay = pItem->text( 4 ).toFloat();
		out.m_nTimes = TimesOf( pItem->data( 5, ROLE_VALUE ).toString().toInt() );
		out.m_chSeparator = chSeparator;
		outputs.push_back( std::move( out ) );
	}
	return outputs;
}

//-----------------------------------------------------------------------------
// Purpose: The outputs list's item for a row of the sheet, wherever sorting put it.
//-----------------------------------------------------------------------------
QTreeWidgetItem *CMapProperties::OutputItem( std::size_t nRow ) const
{
	for ( int i = 0; i < m_pOutputs->topLevelItemCount(); i++ )
		if ( m_pOutputs->topLevelItem( i )->data( 0, ROLE_ROW ).toULongLong() == nRow )
			return m_pOutputs->topLevelItem( i );
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: A cell of an output changed: that entity's outputs are written again as the list
//          then has them. The strings live in the items until the edit copies them into the
//          map's store.
//-----------------------------------------------------------------------------
void CMapProperties::CommitOutput( std::size_t nRow, int nColumn, const std::string &szValue )
{
	QTreeWidgetItem *pItem = nRow < m_Sheet.m_Outputs.size() ? OutputItem( nRow ) : nullptr;
	if ( !pItem )
	{
		return;
	}
	m_bFilling = true;
	if ( nColumn == 5 )
	{
		// Anything below -1 is every time too; what isn't a number leaves it as it was.
		const QString szRefires = QString::number( std::max( -1, FromStd( szValue ).trimmed().toInt( nullptr ) ) );
		bool bNumber = false;
		FromStd( szValue ).trimmed().toInt( &bNumber );
		if ( bNumber )
		{
			pItem->setData( 5, ROLE_VALUE, szRefires );
			pItem->setText( 5, szRefires );
		}
	}
	else
	{
		pItem->setText( nColumn, FromStd( szValue ) );
	}
	m_bFilling = false;
	const std::uint32_t nObject = m_Sheet.m_Outputs[ nRow ].m_nObject;
	Apply( tr( "Change Output" ), [ this, nObject, outputs = OutputsOf( nObject ) ]( const vt::map::CScene &scene ) {
		std::vector<vt::map::Connection_t> copy = outputs;
		return EditShown( scene, { nObject }, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetConnections( scene.m_Map, entity, copy ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: A new output on the first selected entity: its class's first output, aimed at
//          nothing yet.
//-----------------------------------------------------------------------------
void CMapProperties::AddOutput()
{
	const std::optional<std::uint32_t> owner = OutputOwner();
	if ( !owner )
	{
		return;
	}
	const std::uint32_t nObject = *owner;
	std::vector<vt::map::Connection_t> outputs = OutputsOf( nObject );
	vt::map::Connection_t out;
	out.m_szOutput = m_Sheet.m_OutputNames.empty() ? std::string_view{} : std::string_view{ m_Sheet.m_OutputNames.front() };
	out.m_nTimes = -1;
	out.m_chSeparator = outputs.empty() ? '\x1b' : outputs.front().m_chSeparator;
	outputs.push_back( out );
	Apply( tr( "Add Output" ), [ this, nObject, outputs ]( const vt::map::CScene &scene ) {
		std::vector<vt::map::Connection_t> copy = outputs;
		return EditShown( scene, { nObject }, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetConnections( scene.m_Map, entity, copy ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::RemoveOutput()
{
	DeleteOutputs();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::CommitComments()
{
	const std::string szComments = m_pComments->toPlainText().toStdString();
	if ( m_Sheet.m_nEntities != 1 || szComments == m_Sheet.m_szComments )
	{
		return;
	}
	Apply( tr( "Change Comments" ), [ this, szComments, selection = m_Document.GetSelection() ]( const vt::map::CScene &scene ) {
		return EditShown( scene, selection, [ & ]( vt::map::Entity_t &entity ) { vt::map::SetComments( scene.m_Map, entity, szComments ); } );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The comments go in when the keyboard leaves them.
//-----------------------------------------------------------------------------
bool CMapProperties::eventFilter( QObject *pWatched, QEvent *pEvent )
{
	if ( pWatched == m_pComments && pEvent->type() == QEvent::FocusOut )
	{
		CommitComments();
	}
	// The outputs' own keys while the list has the keyboard: the map's Copy, Paste and Delete
	// (for objects) wait outside it.
	if ( pWatched == m_pOutputs && ( pEvent->type() == QEvent::ShortcutOverride || pEvent->type() == QEvent::KeyPress ) )
	{
		auto *pKey = static_cast<QKeyEvent *>( pEvent );
		const QKeyCombination combination = pKey->keyCombination();
		const bool bDuplicate = combination == QKeyCombination( Qt::ControlModifier, Qt::Key_D );
		const bool bOurs = pKey->matches( QKeySequence::Copy ) || pKey->matches( QKeySequence::Cut ) || pKey->matches( QKeySequence::Paste ) || pKey->matches( QKeySequence::Delete ) || bDuplicate;
		if ( bOurs ) // a cell being edited has the keys itself, not the list
		{
			if ( pEvent->type() == QEvent::ShortcutOverride )
			{
				pEvent->accept();
				return true;
			}
			// Ctrl+D first: some desktops count it as Delete too.
			if ( bDuplicate )
				DuplicateOutputs();
			else if ( pKey->matches( QKeySequence::Copy ) )
				CopyOutputs();
			else if ( pKey->matches( QKeySequence::Cut ) )
				CutOutputs();
			else if ( pKey->matches( QKeySequence::Paste ) )
				PasteOutputs();
			else
				DeleteOutputs();
			return true;
		}
	}
	return QWidget::eventFilter( pWatched, pEvent );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<std::pair<std::string, std::string>> CMapProperties::GetKeyChoices( std::size_t nRow ) const
{
	if ( nRow >= m_Sheet.m_Rows.size() || !IsSmartEdit() )
	{
		return {};
	}
	const vt::map::PropertyRow_t &row = m_Sheet.m_Rows[ nRow ];
	// The game's skies to pick from or type, as any choice key has it.
	if ( row.m_Choices.empty() && m_pfnNames && AssetOf( row ) == MapAsset_t::MAP_ASSET_SKY )
	{
		std::vector<std::pair<std::string, std::string>> skies;
		for ( const QString &szSky : m_pfnNames( "sky" ) )
			skies.emplace_back( szSky.toStdString(), szSky.toStdString() );
		return skies;
	}
	return row.m_Choices;
}

//-----------------------------------------------------------------------------
// Purpose: The output names the class has, the map's names to target, the inputs the
//          target's class takes, every time or once for Refires; the rest is typed.
//-----------------------------------------------------------------------------
std::vector<std::pair<std::string, std::string>> CMapProperties::GetOutputChoices( std::size_t nRow, int nColumn ) const
{
	std::vector<std::pair<std::string, std::string>> choices;
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( nRow >= m_Sheet.m_Outputs.size() || !pScene )
	{
		return choices;
	}
	switch ( nColumn )
	{
		case 0:
			for ( const std::string &szName : m_Sheet.m_OutputNames )
			{
				choices.emplace_back( szName, szName );
			}
			break;
		case 2:
		{
			// The inputs of whatever the target names (the first entity that answers to it).
			const std::string &szTarget = m_Sheet.m_Outputs[ nRow ].m_szEntity;
			for ( const vt::map::Entity_t &entity : pScene->m_Map.m_Entities )
			{
				const std::string_view szName = entity.GetValue( "targetname" );
				const bool bNamed = !szName.empty() && vt::map::TargetMatches( szTarget, szName );
				if ( entity.m_bDeleted || !( bNamed || vt::kv1::EqualsIgnoreCase( entity.GetClassname(), szTarget ) ) )
				{
					continue;
				}
				if ( const vt::map::FgdClass_t *pClass = pScene->m_pFgd ? pScene->m_pFgd->Find( entity.GetClassname() ) : nullptr )
				{
					for ( const vt::map::FgdIo_t &input : pClass->m_Inputs )
					{
						choices.emplace_back( input.m_szName, input.m_szName );
					}
				}
				break;
			}
			// Nothing answers to the name (yet): every input the game data knows.
			if ( choices.empty() )
				for ( const QString &szInput : InputsFor( szTarget ) )
					choices.emplace_back( szInput.toStdString(), szInput.toStdString() );
			break;
		}
		case 1:
			for ( const QString &szName : GetTargetNames() )
				choices.emplace_back( szName.toStdString(), szName.toStdString() );
			break;
		case 5:
			choices.emplace_back( "-1", tr( "-1 (every time)" ).toStdString() );
			choices.emplace_back( "0", tr( "0 (only once)" ).toStdString() );
			break;
		default:
			break;
	}
	return choices;
}

//-----------------------------------------------------------------------------
// Purpose: The entity new outputs go on: the first selected (the world on Map Properties).
//-----------------------------------------------------------------------------
std::optional<std::uint32_t> CMapProperties::OutputOwner() const
{
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene || m_Sheet.m_nEntities == 0 )
		return std::nullopt;
	if ( m_bWorld )
		return vt::map::WORLD_OBJECT;
	for ( const std::uint32_t n : m_Document.GetSelection() )
	{
		if ( pScene->GetObjectEntity( n ) >= 0 )
			return pScene->EntityObject( static_cast<std::size_t>( pScene->GetObjectEntity( n ) ) );
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose: Every name the map's entities answer to, once each and sorted, then the special
//          targets.
//-----------------------------------------------------------------------------
QStringList CMapProperties::GetTargetNames() const
{
	QStringList names;
	if ( const vt::map::CScene *pScene = m_Document.GetScene() )
	{
		std::set<std::string, std::less<>> seen;
		for ( const vt::map::Entity_t &entity : pScene->m_Map.m_Entities )
		{
			const std::string_view szName = entity.GetValue( "targetname" );
			if ( !entity.m_bDeleted && !szName.empty() )
				seen.emplace( szName );
		}
		for ( const std::string &szName : seen )
			names << FromStd( szName );
	}
	for ( const char *pszSpecial : SPECIAL_TARGETS )
		names << QLatin1String( pszSpecial );
	return names;
}

//-----------------------------------------------------------------------------
// Purpose: The inputs the target's class takes, or every input the game data knows when
//          nothing answers to the name.
//-----------------------------------------------------------------------------
QStringList CMapProperties::InputsFor( const std::string &szTarget ) const
{
	QStringList inputs;
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene || !pScene->m_pFgd )
		return inputs;
	for ( const vt::map::Entity_t &entity : pScene->m_Map.m_Entities )
	{
		const std::string_view szName = entity.GetValue( "targetname" );
		if ( entity.m_bDeleted || szTarget.empty() || !( ( !szName.empty() && vt::map::TargetMatches( szTarget, szName ) ) || vt::kv1::EqualsIgnoreCase( entity.GetClassname(), szTarget ) ) )
			continue;
		if ( const vt::map::FgdClass_t *pClass = pScene->m_pFgd->Find( entity.GetClassname() ) )
			for ( const vt::map::FgdIo_t &input : pClass->m_Inputs )
				inputs << FromStd( input.m_szName );
		return inputs;
	}
	std::set<std::string, std::less<>> all;
	for ( const auto &[ szClass, fgdClass ] : pScene->m_pFgd->GetClasses() )
		for ( const vt::map::FgdIo_t &input : fgdClass.m_Inputs )
			all.emplace( input.m_szName );
	for ( const std::string &szInput : all )
		inputs << FromStd( szInput );
	return inputs;
}

//-----------------------------------------------------------------------------
// Purpose: The list or the text, as the preference has it; the list's own buttons go with it.
//-----------------------------------------------------------------------------
void CMapProperties::ApplyOutputView()
{
	const bool bText = m_pOutputsAsText->isChecked();
	m_pOutputPages->setCurrentIndex( bText ? 1 : 0 );
	for ( const char *pszButton : { "mapPropertiesAddOutput", "mapPropertiesRemoveOutput", "mapPropertiesMarkTarget" } )
		if ( auto *pButton = findChild<QPushButton *>( QLatin1String( pszButton ) ) )
			pButton->setVisible( !bText );
	m_pApplyText->setVisible( bText );
	m_pOutputsWrap->setVisible( bText );
	FillOutputText();
}

//-----------------------------------------------------------------------------
// Purpose: The outputs written out, one a line, as a JSON array.
//-----------------------------------------------------------------------------
QString CMapProperties::OutputText( const std::vector<vt::map::PropertyConnection_t> &outputs )
{
	QStringList lines{ QStringLiteral( "[" ) };
	for ( std::size_t i = 0; i < outputs.size(); i++ )
	{
		const vt::map::PropertyConnection_t &out = outputs[ i ];
		lines << QStringLiteral( "\t{ \"output\": %1, \"target\": %2, \"input\": %3, \"parameter\": %4, \"delay\": %5, \"refires\": %6 }%7" )
					 .arg( Quoted( FromStd( out.m_szOutput ) ), Quoted( FromStd( out.m_szEntity ) ), Quoted( FromStd( out.m_szInput ) ), Quoted( FromStd( out.m_szParameter ) ),
						 QString::number( out.m_flDelay, 'g', 6 ), QString::number( RefiresOf( out.m_nTimes ) ), i + 1 < outputs.size() ? QStringLiteral( "," ) : QString{} );
	}
	lines << QStringLiteral( "]" );
	return lines.join( u'\n' ) + u'\n';
}

//-----------------------------------------------------------------------------
// Purpose: Reads the text back. Commas before a closing bracket are let through, as people
//          leave them; anything else JSON doesn't take is a problem at its line. pLines gets
//          the line each output starts on.
//-----------------------------------------------------------------------------
std::optional<std::vector<vt::map::PropertyConnection_t>> CMapProperties::ParseOutputText( const QString &szText, std::vector<std::pair<int, QString>> *pProblems, std::vector<int> *pLines )
{
	const auto problem = [ pProblems ]( int nLine, const QString &szWhy ) {
		if ( pProblems )
			pProblems->emplace_back( nLine, szWhy );
	};
	static const QRegularExpression trailing( QStringLiteral( R"(,(\s*[\]}]))" ) );
	QString szClean = szText;
	szClean.replace( trailing, QStringLiteral( "\\1" ) ); // newlines stay, so lines stay
	// Where each output's brace is, outside strings.
	std::vector<int> lines;
	int nLine = 1, nDepth = 0;
	bool bString = false, bEscape = false;
	for ( const QChar ch : szClean )
	{
		if ( ch == u'\n' )
			nLine++;
		if ( bString )
		{
			bEscape = !bEscape && ch == u'\\';
			if ( ch == u'"' && !bEscape )
				bString = false;
			continue;
		}
		if ( ch == u'"' )
			bString = true;
		else if ( ch == u'[' || ch == u'{' )
		{
			if ( ch == u'{' && nDepth == 1 )
				lines.push_back( nLine );
			nDepth++;
		}
		else if ( ch == u']' || ch == u'}' )
			nDepth--;
	}
	QJsonParseError error;
	const QJsonDocument document = QJsonDocument::fromJson( szClean.toUtf8(), &error );
	if ( error.error != QJsonParseError::NoError )
	{
		const QByteArray bytes = szClean.toUtf8().left( error.offset );
		problem( static_cast<int>( bytes.count( '\n' ) ) + 1, error.errorString() );
		return std::nullopt;
	}
	if ( !document.isArray() )
	{
		problem( 1, QCoreApplication::translate( "CMapProperties", "The outputs go in [ ]" ) );
		return std::nullopt;
	}
	std::vector<vt::map::PropertyConnection_t> outputs;
	bool bGood = true;
	const QJsonArray array = document.array();
	for ( qsizetype i = 0; i < array.size(); i++ )
	{
		const int nAt = static_cast<std::size_t>( i ) < lines.size() ? lines[ static_cast<std::size_t>( i ) ] : 1;
		if ( !array[ i ].isObject() )
		{
			problem( nAt, QCoreApplication::translate( "CMapProperties", "An output is { \"output\": ..., \"target\": ... }" ) );
			bGood = false;
			continue;
		}
		const QJsonObject object = array[ i ].toObject();
		vt::map::PropertyConnection_t out;
		for ( auto it = object.begin(); it != object.end(); ++it )
		{
			const QString szKey = it.key();
			const QJsonValue value = it.value();
			if ( szKey == u"output" || szKey == u"target" || szKey == u"input" || szKey == u"parameter" )
			{
				const std::string szValue = value.isString() ? value.toString().toStdString() : value.isDouble() ? QString::number( value.toDouble(), 'g', 10 ).toStdString()
																												 : std::string{};
				( szKey == u"output" ? out.m_szOutput : szKey == u"target" ? out.m_szEntity
						: szKey == u"input"                                ? out.m_szInput
																		   : out.m_szParameter ) = szValue;
			}
			else if ( szKey == u"delay" )
				out.m_flDelay = static_cast<float>( value.isString() ? value.toString().toDouble() : value.toDouble() );
			else if ( szKey == u"refires" )
				out.m_nTimes = TimesOf( value.isString() ? value.toString().toInt() : value.toInt( -1 ) );
			else
			{
				problem( nAt, QCoreApplication::translate( "CMapProperties", "No such key: %1 (output, target, input, parameter, delay, refires)" ).arg( szKey ) );
				bGood = false;
			}
		}
		if ( out.m_szOutput.empty() )
		{
			problem( nAt, QCoreApplication::translate( "CMapProperties", "An output needs its \"output\"" ) );
			bGood = false;
		}
		outputs.push_back( std::move( out ) );
	}
	if ( pLines )
		*pLines = std::move( lines );
	if ( !bGood )
		return std::nullopt;
	return outputs;
}

//-----------------------------------------------------------------------------
// Purpose: The text from the outputs, unless it is being typed in. One entity's outputs can
//          be edited as text; several entities' are only shown.
//-----------------------------------------------------------------------------
void CMapProperties::FillOutputText()
{
	if ( !m_pOutputText || !m_pOutputsAsText->isChecked() )
		return;
	if ( m_pOutputText->hasFocus() && m_pOutputText->document()->isModified() )
		return;
	const bool bEditable = m_Sheet.m_nEntities == 1 && OutputOwner().has_value();
	{
		const QSignalBlocker block( m_pOutputText );
		m_pOutputText->setPlainText( m_Sheet.m_nEntities == 0 ? QString{} : OutputText( m_Sheet.m_Outputs ) );
		m_pOutputText->document()->setModified( false );
	}
	m_pOutputText->setReadOnly( !bEditable );
	CheckOutputText();
}

//-----------------------------------------------------------------------------
// Purpose: The text's problems as it is typed: what JSON doesn't take, then outputs the class
//          doesn't have and targets nothing answers to (red in the list), by line.
//-----------------------------------------------------------------------------
void CMapProperties::CheckOutputText()
{
	std::vector<std::pair<int, QString>> problems;
	std::vector<int> lines;
	const auto outputs = ParseOutputText( m_pOutputText->toPlainText(), &problems, &lines );
	if ( outputs )
	{
		for ( std::size_t i = 0; i < outputs->size(); i++ )
		{
			const vt::map::PropertyConnection_t &out = ( *outputs )[ i ];
			const int nLine = i < lines.size() ? lines[ i ] : 1;
			if ( !m_Sheet.m_OutputNames.empty() && std::ranges::none_of( m_Sheet.m_OutputNames, [ & ]( const std::string &szName ) { return vt::kv1::EqualsIgnoreCase( szName, out.m_szOutput ); } ) )
				problems.emplace_back( nLine, tr( "The class has no output %1" ).arg( FromStd( out.m_szOutput ) ) );
			if ( !TargetExists( out.m_szEntity ) && !FromStd( out.m_szEntity ).startsWith( u'!' ) )
				problems.emplace_back( nLine, tr( "No entity in the map has the name %1" ).arg( FromStd( out.m_szEntity ) ) );
		}
	}
	std::vector<CodeDiagnostic_t> diagnostics;
	for ( const auto &[ nLine, szWhy ] : problems )
		diagnostics.push_back( { nLine, szWhy } );
	m_pOutputText->SetDiagnostics( std::move( diagnostics ) );
	const bool bEditable = !m_pOutputText->isReadOnly();
	m_pApplyText->setEnabled( bEditable && outputs.has_value() && m_pOutputText->document()->isModified() );
	m_pTextNote->setText( !bEditable && m_Sheet.m_nEntities > 1 ? tr( "Select one entity to change its outputs as text." )
			: problems.empty()                                  ? QString{}
																: tr( "Line %1: %2" ).arg( problems.front().first ).arg( problems.front().second ) );
}

//-----------------------------------------------------------------------------
// Purpose: The text's outputs replace the entity's, one step to undo. False when the text
//          can't be read (its problems are marked) or there is no one entity to change.
//-----------------------------------------------------------------------------
bool CMapProperties::ApplyOutputText()
{
	const std::optional<std::uint32_t> owner = OutputOwner();
	const auto parsed = ParseOutputText( m_pOutputText->toPlainText(), nullptr, nullptr );
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !owner || !parsed || !pScene || m_Sheet.m_nEntities != 1 )
		return false;
	const std::uint32_t nObject = *owner;
	const int nEntity = nObject == vt::map::WORLD_OBJECT ? -1 : pScene->GetObjectEntity( nObject );
	const vt::map::Entity_t &entity = nEntity >= 0 ? pScene->m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ] : pScene->m_Map.m_World;
	const char chSeparator = entity.m_Connections.empty() ? '\x1b' : entity.m_Connections.front().m_chSeparator;
	auto store = [ & ]( const std::string &sz ) { return pScene->m_Map.Store( sz ); };
	std::vector<vt::map::Connection_t> outputs;
	for ( const vt::map::PropertyConnection_t &row : *parsed )
	{
		vt::map::Connection_t out;
		out.m_szOutput = store( row.m_szOutput );
		out.m_szTarget = store( row.m_szEntity );
		out.m_szInput = store( row.m_szInput );
		out.m_szParameter = store( row.m_szParameter );
		out.m_flDelay = row.m_flDelay;
		out.m_nTimes = row.m_nTimes;
		out.m_chSeparator = chSeparator;
		outputs.push_back( out );
	}
	m_pOutputText->document()->setModified( false );
	Apply( tr( "Change Outputs" ), [ this, nObject, outputs ]( const vt::map::CScene &scene ) {
		std::vector<vt::map::Connection_t> copy = outputs;
		return EditShown( scene, { nObject }, [ & ]( vt::map::Entity_t &target ) { vt::map::SetConnections( scene.m_Map, target, copy ); } );
	} );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The rows selected in the outputs' list, in the list's order.
//-----------------------------------------------------------------------------
std::vector<std::size_t> CMapProperties::SelectedOutputRows() const
{
	std::vector<std::size_t> rows;
	for ( const QTreeWidgetItem *pItem : m_pOutputs->selectedItems() )
	{
		const auto nRow = static_cast<std::size_t>( pItem->data( 0, ROLE_ROW ).toULongLong() );
		if ( nRow < m_Sheet.m_Outputs.size() )
			rows.push_back( nRow );
	}
	std::ranges::sort( rows );
	rows.erase( std::unique( rows.begin(), rows.end() ), rows.end() );
	return rows;
}

//-----------------------------------------------------------------------------
// Purpose: Every selected entity (the world on Map Properties), once each.
//-----------------------------------------------------------------------------
std::vector<std::uint32_t> CMapProperties::OutputOwners() const
{
	std::vector<std::uint32_t> owners;
	const vt::map::CScene *pScene = m_Document.GetScene();
	if ( !pScene || m_Sheet.m_nEntities == 0 )
		return owners;
	if ( m_bWorld )
		return { vt::map::WORLD_OBJECT };
	for ( const std::uint32_t n : m_Document.GetSelection() )
	{
		const int nEntity = pScene->GetObjectEntity( n );
		if ( nEntity < 0 )
			continue;
		const std::uint32_t nObject = pScene->EntityObject( static_cast<std::size_t>( nEntity ) );
		if ( std::ranges::find( owners, nObject ) == owners.end() )
			owners.push_back( nObject );
	}
	return owners;
}

//-----------------------------------------------------------------------------
// Purpose: Each entity's outputs replaced by its list, all in one step to undo.
//-----------------------------------------------------------------------------
void CMapProperties::SetOutputs( const QString &szUndo, const std::map<std::uint32_t, std::vector<vt::map::PropertyConnection_t>> &outputs )
{
	if ( outputs.empty() )
		return;
	Apply( szUndo, [ this, outputs ]( const vt::map::CScene &scene ) {
		vt::map::MapEdit_t merged;
		for ( const auto &[ nObject, rows ] : outputs )
		{
			const int nEntity = nObject == vt::map::WORLD_OBJECT ? -1 : scene.GetObjectEntity( nObject );
			const vt::map::Entity_t &entity = nEntity >= 0 ? scene.m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ] : scene.m_Map.m_World;
			const char chSeparator = entity.m_Connections.empty() ? '\x1b' : entity.m_Connections.front().m_chSeparator;
			std::vector<vt::map::Connection_t> connections;
			for ( const vt::map::PropertyConnection_t &row : rows )
			{
				vt::map::Connection_t out;
				out.m_szOutput = scene.m_Map.Store( row.m_szOutput );
				out.m_szTarget = scene.m_Map.Store( row.m_szEntity );
				out.m_szInput = scene.m_Map.Store( row.m_szInput );
				out.m_szParameter = scene.m_Map.Store( row.m_szParameter );
				out.m_flDelay = row.m_flDelay;
				out.m_nTimes = row.m_nTimes;
				out.m_chSeparator = chSeparator;
				connections.push_back( out );
			}
			vt::map::MapEdit_t edit = EditShown( scene, { nObject }, [ & ]( vt::map::Entity_t &target ) { vt::map::SetConnections( scene.m_Map, target, connections ); } );
			for ( auto &change : edit.m_Entities )
				merged.m_Entities.push_back( std::move( change ) );
			if ( edit.m_World )
				merged.m_World = std::move( edit.m_World );
		}
		return merged;
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapProperties::CopyOutputs()
{
	std::vector<vt::map::PropertyConnection_t> copied;
	for ( const std::size_t nRow : SelectedOutputRows() )
		copied.push_back( m_Sheet.m_Outputs[ nRow ] );
	if ( copied.empty() )
		return 0;
	QGuiApplication::clipboard()->setText( OutputText( copied ) );
	return static_cast<int>( copied.size() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapProperties::CutOutputs()
{
	if ( CopyOutputs() > 0 )
		DeleteOutputs();
}

//-----------------------------------------------------------------------------
// Purpose: Each entity keeps the outputs not selected.
//-----------------------------------------------------------------------------
void CMapProperties::DeleteOutputs()
{
	const std::vector<std::size_t> selected = SelectedOutputRows();
	if ( selected.empty() )
		return;
	std::map<std::uint32_t, std::vector<vt::map::PropertyConnection_t>> outputs;
	for ( const std::size_t nRow : selected )
		outputs[ m_Sheet.m_Outputs[ nRow ].m_nObject ]; // an entity left with none still changes
	for ( std::size_t i = 0; i < m_Sheet.m_Outputs.size(); i++ )
		if ( outputs.contains( m_Sheet.m_Outputs[ i ].m_nObject ) && !std::ranges::binary_search( selected, i ) )
			outputs[ m_Sheet.m_Outputs[ i ].m_nObject ].push_back( m_Sheet.m_Outputs[ i ] );
	SetOutputs( selected.size() == 1 ? tr( "Delete Output" ) : tr( "Delete Outputs" ), outputs );
}

//-----------------------------------------------------------------------------
// Purpose: Each selected output copied in right after itself, on its own entity.
//-----------------------------------------------------------------------------
void CMapProperties::DuplicateOutputs()
{
	const std::vector<std::size_t> selected = SelectedOutputRows();
	if ( selected.empty() )
		return;
	std::map<std::uint32_t, std::vector<vt::map::PropertyConnection_t>> outputs;
	for ( const std::size_t nRow : selected )
		outputs[ m_Sheet.m_Outputs[ nRow ].m_nObject ];
	for ( std::size_t i = 0; i < m_Sheet.m_Outputs.size(); i++ )
	{
		const vt::map::PropertyConnection_t &row = m_Sheet.m_Outputs[ i ];
		if ( !outputs.contains( row.m_nObject ) )
			continue;
		outputs[ row.m_nObject ].push_back( row );
		if ( std::ranges::binary_search( selected, i ) )
			outputs[ row.m_nObject ].push_back( row );
	}
	SetOutputs( selected.size() == 1 ? tr( "Duplicate Output" ) : tr( "Duplicate Outputs" ), outputs );
}

//-----------------------------------------------------------------------------
// Purpose: The clipboard's outputs (as the text view writes them: a [ ] of them, or one
//          { } alone) after each selected entity's own. False when it holds none.
//-----------------------------------------------------------------------------
bool CMapProperties::PasteOutputs()
{
	QString szText = QGuiApplication::clipboard()->text().trimmed();
	if ( szText.startsWith( u'{' ) )
		szText = u'[' + szText + u']';
	const auto pasted = ParseOutputText( szText, nullptr, nullptr );
	const std::vector<std::uint32_t> owners = OutputOwners();
	if ( !pasted || pasted->empty() || owners.empty() )
		return false;
	std::map<std::uint32_t, std::vector<vt::map::PropertyConnection_t>> outputs;
	for ( const std::uint32_t nObject : owners )
		outputs[ nObject ];
	for ( const vt::map::PropertyConnection_t &row : m_Sheet.m_Outputs )
		if ( outputs.contains( row.m_nObject ) )
			outputs[ row.m_nObject ].push_back( row );
	for ( auto &[ nObject, rows ] : outputs )
		rows.insert( rows.end(), pasted->begin(), pasted->end() );
	SetOutputs( pasted->size() == 1 ? tr( "Paste Output" ) : tr( "Paste Outputs" ), outputs );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The outputs' right-click: what the keys do, for the rows selected.
//-----------------------------------------------------------------------------
void CMapProperties::ShowOutputMenu( const QPoint &globalAt )
{
	const bool bSelected = !SelectedOutputRows().empty();
	QMenu menu( this );
	menu.addAction( tr( "Cut" ), QKeySequence::Cut, this, &CMapProperties::CutOutputs )->setEnabled( bSelected );
	menu.addAction( tr( "Copy" ), QKeySequence::Copy, this, [ this ] { CopyOutputs(); } )->setEnabled( bSelected );
	menu.addAction( tr( "Paste" ), QKeySequence::Paste, this, [ this ] { PasteOutputs(); } )->setEnabled( !OutputOwners().empty() && !QGuiApplication::clipboard()->text().trimmed().isEmpty() );
	menu.addAction( tr( "Duplicate" ), QKeySequence( Qt::ControlModifier | Qt::Key_D ), this, &CMapProperties::DuplicateOutputs )->setEnabled( bSelected );
	menu.addSeparator();
	menu.addAction( tr( "Delete" ), QKeySequence::Delete, this, &CMapProperties::DeleteOutputs )->setEnabled( bSelected );
	menu.exec( globalAt );
}
