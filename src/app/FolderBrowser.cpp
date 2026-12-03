//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See FolderBrowser.h.
//
//===========================================================================//
#include "FolderBrowser.h"

#include "LoadingView.h"
#include "StickyTreeParents.h"

#include <algorithm>
#include <functional>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QStyle>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "FileActions.h"
#include "FileIcons.h"

namespace
{

constexpr auto HEADER_KEY = "folderBrowserColumns";
// The path's share of the field; the filter has the rest.
constexpr double CRUMBS_SHARE = 0.5;
// Thin spaces either side: the path gets more of its share.
constexpr auto SEPARATOR = u"\u2009\u203a\u2009";
constexpr auto ELLIPSIS = u"…";

// The open folder's path as segments to click, drawn at the left of the filter field. A path
// too long for it loses segments from the middle, the first and the last kept.
class CPathCrumbs final : public QWidget
{
public:
	explicit CPathCrumbs( QWidget *pParent, std::function<void( const QString & )> pfnOpen )
		: QWidget( pParent ),
		  m_pfnOpen( std::move( pfnOpen ) )
	{
		setMouseTracking( true );
		setCursor( Qt::PointingHandCursor );
	}

	void SetPath( const QString &szPath );

protected:
	void paintEvent( QPaintEvent *pEvent ) override;
	void resizeEvent( QResizeEvent *pEvent ) override;
	void mouseMoveEvent( QMouseEvent *pEvent ) override;
	void mousePressEvent( QMouseEvent *pEvent ) override;
	void leaveEvent( QEvent *pEvent ) override;

private:
	// What one piece on screen is: a segment (its index), or the ellipsis standing for some.
	struct Piece_t
	{
		QString m_szText;
		QRect m_Rect;
		int m_nSegment = -1;         // -1: the ellipsis
	};

	void Layout();
	[[nodiscard]] QFont BoldFont() const
	{
		QFont bold = font();
		bold.setBold( true );
		return bold;
	}
	[[nodiscard]] QString PathUpTo( int nSegment ) const;
	[[nodiscard]] int PieceAt( const QPoint &at ) const;

	std::function<void( const QString & )> m_pfnOpen;
	QStringList m_Segments;
	QString m_szRoot;                // "/" on Unix, empty where the first segment is a drive
	std::vector<Piece_t> m_Pieces;
	std::vector<int> m_Hidden;       // the segments the ellipsis stands for
	int m_nHover = -1;
};

//-----------------------------------------------------------------------------
// Purpose: Split the path into the folders it goes through.
//-----------------------------------------------------------------------------
void CPathCrumbs::SetPath( const QString &szPath )
{
	const QString szClean = QDir::fromNativeSeparators( szPath );
	m_szRoot = szClean.startsWith( u'/' ) ? QStringLiteral( "/" ) : QString{};
	m_Segments = szClean.split( u'/', Qt::SkipEmptyParts );
	setToolTip( QDir::toNativeSeparators( szClean ) );
	Layout();
	update();
}

//-----------------------------------------------------------------------------
// Purpose: The folder a segment stands for.
//-----------------------------------------------------------------------------
QString CPathCrumbs::PathUpTo( int nSegment ) const
{
	return m_szRoot + m_Segments.mid( 0, nSegment + 1 ).join( u'/' ) + ( m_szRoot.isEmpty() && nSegment == 0 ? QStringLiteral( "/" ) : QString{} );
}

//-----------------------------------------------------------------------------
// Purpose: Fit the segments to the width: the first and last always, then as many from
//          the end as there is room for, an ellipsis for those left out.
//-----------------------------------------------------------------------------
void CPathCrumbs::Layout()
{
	m_Pieces.clear();
	m_Hidden.clear();
	const int nCount = static_cast<int>( m_Segments.size() );
	if ( nCount == 0 )
		return;
	const QFontMetrics metrics = fontMetrics();
	const QFontMetrics boldMetrics( BoldFont() );
	const int nSeparator = metrics.horizontalAdvance( QString( SEPARATOR ) );
	// The open folder is bold, so it is measured so.
	const auto widthOf = [ & ]( const QString &sz, bool bLast ) { return nSeparator + ( bLast ? boldMetrics : metrics ).horizontalAdvance( sz ); };

	std::vector<bool> shown( nCount, true );
	int nTotal = 0;
	for ( int i = 0; i < nCount; ++i )
		nTotal += widthOf( m_Segments[ i ], i == nCount - 1 );
	// Room for the separator after the open folder too.
	const int nAvailable = width() - 4 - nSeparator;
	if ( nTotal > nAvailable && nCount > 2 )
	{
		// Leave out from the middle outwards, nearer the start first.
		nTotal += widthOf( QString( ELLIPSIS ), false );
		for ( int i = 1; i < nCount - 1 && nTotal > nAvailable; ++i )
		{
			shown[ i ] = false;
			nTotal -= widthOf( m_Segments[ i ], false );
			m_Hidden.push_back( i );
		}
	}
	if ( nTotal > nAvailable && nCount > 1 && shown[ 0 ] )
	{
		// Still too long: the first goes too before the open folder's name is shortened.
		if ( std::ranges::all_of( shown, []( bool b ) { return b; } ) )
			nTotal += widthOf( QString( ELLIPSIS ), false );
		shown[ 0 ] = false;
		nTotal -= widthOf( m_Segments[ 0 ], false );
		m_Hidden.insert( m_Hidden.begin(), 0 );
	}
	int x = 2;
	bool bEllipsis = false;
	for ( int i = 0; i < nCount; ++i )
	{
		if ( !shown[ i ] )
		{
			if ( !bEllipsis )
			{
				const int nWidth = widthOf( QString( ELLIPSIS ), false );
				m_Pieces.push_back( { QString( ELLIPSIS ), QRect( x, 0, nWidth, height() ), -1 } );
				x += nWidth;
				bEllipsis = true;
			}
			continue;
		}
		const bool bLast = i == nCount - 1;
		QString szText = m_Segments[ i ];
		int nWidth = widthOf( szText, bLast );
		const int nRight = width() - 2 - ( bLast ? nSeparator : 0 );
		if ( x + nWidth > nRight )
		{
			// Still too long: shorten this name in the middle.
			szText = ( bLast ? boldMetrics : metrics ).elidedText( szText, Qt::ElideMiddle, std::max( 0, nRight - x - nSeparator ) );
			nWidth = widthOf( szText, bLast );
		}
		m_Pieces.push_back( { szText, QRect( x, 0, nWidth, height() ), i } );
		x += nWidth;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CPathCrumbs::PieceAt( const QPoint &at ) const
{
	for ( std::size_t i = 0; i < m_Pieces.size(); ++i )
		if ( m_Pieces[ i ].m_Rect.contains( at ) )
			return static_cast<int>( i );
	return -1;
}

//-----------------------------------------------------------------------------
// Purpose: Each piece after its separator; the one under the pointer underlined.
//-----------------------------------------------------------------------------
void CPathCrumbs::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	const QFontMetrics metrics = fontMetrics();
	const int nSeparator = metrics.horizontalAdvance( QString( SEPARATOR ) );
	for ( std::size_t i = 0; i < m_Pieces.size(); ++i )
	{
		const Piece_t &piece = m_Pieces[ i ];
		const QRect separator( piece.m_Rect.left(), 0, nSeparator, height() );
		const QRect text = piece.m_Rect.adjusted( nSeparator, 0, 0, 0 );
		painter.setPen( palette().color( QPalette::PlaceholderText ) );
		painter.drawText( separator, Qt::AlignCenter, QString( SEPARATOR ).trimmed() );
		const bool bLast = i + 1 == m_Pieces.size();
		painter.setPen( palette().color( bLast ? QPalette::Text : QPalette::PlaceholderText ) );
		QFont font = bLast ? BoldFont() : this->font();
		font.setUnderline( static_cast<int>( i ) == m_nHover );
		painter.setFont( font );
		painter.drawText( text, Qt::AlignVCenter | Qt::AlignLeft, piece.m_szText );
		painter.setFont( this->font() );
		if ( bLast )
		{
			// A separator after the open folder: what is typed next is inside it.
			painter.setPen( palette().color( QPalette::PlaceholderText ) );
			painter.drawText( QRect( piece.m_Rect.right() + 1, 0, nSeparator, height() ), Qt::AlignCenter, QString( SEPARATOR ).trimmed() );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CPathCrumbs::resizeEvent( QResizeEvent *pEvent )
{
	QWidget::resizeEvent( pEvent );
	Layout();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CPathCrumbs::mouseMoveEvent( QMouseEvent *pEvent )
{
	const int nHover = PieceAt( pEvent->position().toPoint() );
	if ( nHover != m_nHover )
	{
		m_nHover = nHover;
		update();
	}
}

//-----------------------------------------------------------------------------
// Purpose: A segment opens its folder; the ellipsis lists the folders it stands for.
//-----------------------------------------------------------------------------
void CPathCrumbs::mousePressEvent( QMouseEvent *pEvent )
{
	const int nPiece = PieceAt( pEvent->position().toPoint() );
	if ( pEvent->button() != Qt::LeftButton || nPiece < 0 )
		return;
	const Piece_t &piece = m_Pieces[ static_cast<std::size_t>( nPiece ) ];
	if ( piece.m_nSegment >= 0 )
	{
		m_pfnOpen( PathUpTo( piece.m_nSegment ) );
		return;
	}
	QMenu menu( this );
	for ( const int nSegment : m_Hidden )
	{
		const QString szPath = PathUpTo( nSegment );
		menu.addAction( m_Segments[ nSegment ], this, [ this, szPath ] { m_pfnOpen( szPath ); } );
	}
	menu.exec( mapToGlobal( piece.m_Rect.bottomLeft() ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CPathCrumbs::leaveEvent( QEvent *pEvent )
{
	QWidget::leaveEvent( pEvent );
	m_nHover = -1;
	update();
}

// The filter field with the path at its left: one field, as the game tab's filter is.
class CPathField final : public QLineEdit
{
public:
	explicit CPathField( std::function<void( const QString & )> pfnOpen )
		: m_pCrumbs( new CPathCrumbs( this, std::move( pfnOpen ) ) )
	{
	}

	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	void SetPath( const QString &szPath )
	{
		m_pCrumbs->SetPath( szPath );
		Place();
	}

protected:
	//-----------------------------------------------------------------------------
	// Purpose:
	//-----------------------------------------------------------------------------
	void resizeEvent( QResizeEvent *pEvent ) override
	{
		QLineEdit::resizeEvent( pEvent );
		Place();
	}

private:
	//-----------------------------------------------------------------------------
	// Purpose: The path has its share whatever its length; the typing starts after it.
	//-----------------------------------------------------------------------------
	void Place()
	{
		const int nWidth = static_cast<int>( width() * CRUMBS_SHARE );
		m_pCrumbs->setGeometry( 2, 1, nWidth, height() - 2 );
		setTextMargins( nWidth, 0, 0, 0 );
	}

	CPathCrumbs *m_pCrumbs;
};

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CFolderBrowser::CFolderBrowser( QWidget *pParent )
	: QWidget( pParent ),
	  m_pModel( new QFileSystemModel( this ) )
{
	m_pModel->setReadOnly( true );
	// Lives as long as the program: the model's own thread may still ask it while the model goes.
	static CFileIconProvider s_IconProvider;
	m_pModel->setIconProvider( &s_IconProvider );
	m_pModel->setFilter( QDir::AllEntries | QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Hidden );

	auto *pUp = new QToolButton;
	pUp->setObjectName( QStringLiteral( "folderUp" ) );
	pUp->setIcon( QIcon::fromTheme( QStringLiteral( "go-up" ), style()->standardIcon( QStyle::SP_FileDialogToParent ) ) );
	pUp->setToolTip( tr( "Parent folder" ) );
	pUp->setAutoRaise( true );
	connect( pUp, &QToolButton::clicked, this, [ this ] {
		if ( !m_szFolder.isEmpty() )
		{
			const QString szParent = QFileInfo{ m_szFolder }.dir().absolutePath();
			if ( szParent != m_szFolder )
			{
				SetFolder( szParent );
			}
		}
	} );
	auto *pReveal = new QToolButton;
	pReveal->setObjectName( QStringLiteral( "folderReveal" ) );
	pReveal->setIcon( QIcon::fromTheme( QStringLiteral( "document-open-folder" ), style()->standardIcon( QStyle::SP_DirOpenIcon ) ) );
	pReveal->setToolTip( tr( "Show in the system's file manager, the picked file selected" ) );
	pReveal->setAutoRaise( true );
	connect( pReveal, &QToolButton::clicked, this, [ this ] {
		const QModelIndex current = m_pView->currentIndex();
		const QString szPath = current.isValid() ? m_pModel->filePath( current ) : m_szFolder;
		if ( !szPath.isEmpty() )
		{
			RevealInFileManager( szPath );
		}
	} );
	auto *pField = new CPathField( [ this ]( const QString &szFolder ) { SetFolder( szFolder ); } );
	pField->setObjectName( QStringLiteral( "folderSearch" ) );
	pField->setPlaceholderText( tr( "Filter files…" ) );
	pField->setClearButtonEnabled( true );
	m_pPath = pField;
	// Files in the folders read so far, by name; folders stay so their files can be found.
	m_pModel->setNameFilterDisables( false );
	connect( pField, &QLineEdit::textChanged, this, [ this ]( const QString &szText ) {
		const QString szTrimmed = szText.trimmed();
		m_pModel->setNameFilters( szTrimmed.isEmpty() ? QStringList{} : QStringList{ u'*' + szTrimmed + u'*' } );
	} );

	auto *pBar = new QHBoxLayout;
	pBar->setContentsMargins( 0, 0, 0, 0 );
	pBar->setSpacing( 0 );
	pBar->addWidget( pField, 1 );
	pBar->addWidget( pUp );
	pBar->addWidget( pReveal );

	m_pView = new QTreeView;
	m_pView->setModel( m_pModel );
	m_pLoading = new CLoadingView( m_pView->viewport(), LoadingLayout_t::LOADING_LAYOUT_ROWS );
	connect( m_pModel, &QFileSystemModel::directoryLoaded, this, [ this ]( const QString &szPath ) {
		const QString szLoaded = QDir::cleanPath( szPath );
		m_LoadedFolders.insert( szLoaded );
		if ( szLoaded == m_szFolder )
			m_pLoading->End();
	} );
	m_pView->setUniformRowHeights( true );
	m_pView->setTextElideMode( Qt::ElideMiddle ); // a long name keeps its end, often its kind
	new CStickyTreeParents( m_pView ); // the open folders over the rows they hold
	m_pView->setSortingEnabled( true );
	m_pView->sortByColumn( 0, Qt::AscendingOrder );
	// Every column can be sized; the widths are kept between runs.
	m_pView->header()->setSectionResizeMode( QHeaderView::Interactive );
	m_pView->header()->setStretchLastSection( false );
	m_pView->setColumnWidth( 0, 220 );
	m_pView->setColumnWidth( 1, 76 );
	m_pView->setColumnWidth( 2, 110 );
	if ( const QByteArray state = QSettings{}.value( HEADER_KEY ).toByteArray(); !state.isEmpty() )
		m_pView->header()->restoreState( state );
	else
		m_pView->header()->moveSection( 2, 1 ); // Name, Type, Size, as the game tab has them
	// A saved layout carries whether the headers can be clicked: they sort, so they can.
	m_pView->header()->setSectionsClickable( true );
	// Shown, as in the other trees (layouts saved before hid it).
	m_pView->setColumnHidden( 2, false );
	connect( m_pView->header(), &QHeaderView::sectionResized, this, [ this ] { QSettings{}.setValue( HEADER_KEY, m_pView->header()->saveState() ); } );
	m_pView->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( m_pView, &QTreeView::customContextMenuRequested, this, [ this ]( const QPoint &at ) {
		const QModelIndex index = m_pView->indexAt( at );
		const QString szPath = index.isValid() ? m_pModel->filePath( index ) : m_szFolder;
		if ( szPath.isEmpty() )
		{
			return;
		}
		const bool bFolder = !index.isValid() || m_pModel->isDir( index );
		ShowFileMenu( m_pView, m_pView->viewport()->mapToGlobal( at ), szPath, [ this, szPath, bFolder ] {
			if ( bFolder )
			{
				SetFolder( szPath );
			}
			else
			{
				emit FileActivated( szPath );
			}
		} );
	} );
	connect( m_pView->selectionModel(), &QItemSelectionModel::currentChanged, this, [ this ]( const QModelIndex &index ) {
		if ( index.isValid() && !m_pModel->isDir( index ) )
		{
			emit FileSelected( m_pModel->filePath( index ) );
		}
	} );
	connect( m_pView, &QTreeView::activated, this, [ this ]( const QModelIndex &index ) {
		if ( index.isValid() && !m_pModel->isDir( index ) )
		{
			emit FileActivated( m_pModel->filePath( index ) );
		}
	} );

	auto *pEmpty = new QLabel( tr( "Open a folder (a mod, a custom/ folder...) to browse its files, or drop files and folders onto the window." ) );
	pEmpty->setWordWrap( true );
	pEmpty->setAlignment( Qt::AlignCenter );
	pEmpty->setEnabled( false );
	m_pEmpty = pEmpty;

	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->addLayout( pBar );
	pLayout->addWidget( m_pView, 1 );
	pLayout->addWidget( m_pEmpty, 1 );
	m_pView->hide();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CFolderBrowser::SetFolder( const QString &szFolder )
{
	m_szFolder = QDir::cleanPath( QFileInfo{ szFolder }.absoluteFilePath() );
	m_pModel->setRootPath( m_szFolder );
	m_pView->setRootIndex( m_pModel->index( m_szFolder ) );
	static_cast<CPathField *>( m_pPath )->SetPath( m_szFolder );
	m_pView->show();
	m_pEmpty->hide();
	if ( m_pView->rootIndex().isValid() && !m_LoadedFolders.contains( m_szFolder ) )
		m_pLoading->Begin( tr( "Reading the folder…" ) );
	else
		m_pLoading->End();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CFolderBrowser::GetSelectedPath() const
{
	const QModelIndex current = m_pView->currentIndex();
	return !m_szFolder.isEmpty() && current.isValid() && m_pView->selectionModel()->isSelected( current ) ? m_pModel->filePath( current ) : QString{};
}
