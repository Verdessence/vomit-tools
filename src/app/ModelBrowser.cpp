//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See ModelBrowser.h.
//
//===========================================================================//
#include "ModelBrowser.h"
#include "AppFolders.h"

#include "LoadingView.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>

#include <QAbstractListModel>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMetaMethod>
#include <QPushButton>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QStyledItemDelegate>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QSplitter>
#include <QSettings>
#include <QTimer>
#include <QHash>
#include <QDataStream>
#include <QSaveFile>
#include <QVBoxLayout>

#include "ImageFiles.h"
#include "PictureCache.h"
#include "model/Edit.h"
#include "model/Mdl.h"
#include "model/Model.h"
#include "particles/Render.h"
#include "util/Parallel.h"
#include "vfs/Vfs.h"

namespace
{

// Pictures are drawn at the largest size the slider offers and shrunk to the size picked: icons
// are scaled down, never up.
constexpr int PICTURE_SIZE = 256;
// Bumped when pictures are drawn differently, so old ones are drawn again.
constexpr int PICTURE_VERSION = 2;
// Headers go to the window this many at a time.
constexpr std::size_t HEADER_BATCH = 64;
// Materials kept loaded while drawing; props of a folder share most of theirs.
constexpr std::size_t SPRITE_CACHE = 256;
// Threads drawing pictures at most (each mounts the game for itself).
constexpr std::size_t MAX_DRAWERS = 4;

//-----------------------------------------------------------------------------
// Purpose: Where a model's picture is kept: by its path and checksum, so a recompiled model is
//          drawn again. ".none" marks a model that has nothing to draw.
//-----------------------------------------------------------------------------
QString PicturePath( const QString &szModel, int nChecksum )
{
	const QByteArray hash = QCryptographicHash::hash( szModel.toLower().toUtf8(), QCryptographicHash::Md5 ).toHex();
	return QStringLiteral( "%1/%2_%3" ).arg( CModelBrowser::CacheFolder(), QString::fromLatin1( hash ) ).arg( static_cast<quint32>( nChecksum ), 8, 16, QChar( u'0' ) );
}

//-----------------------------------------------------------------------------
// Purpose: What a model's file is, without reading it: where it comes from (a VPK or a
//          folder), when that changed and the file's size. A header read before is used
//          again while this stays the same.
//-----------------------------------------------------------------------------
QString FileKey( const vt::vfs::CFileSystem &fileSystem, const std::string &szPath )
{
	const vt::vfs::CMount *pMount = fileSystem.Resolve( szPath );
	if ( !pMount )
		return {};
	std::error_code ec;
	const std::filesystem::path where = pMount->GetKind() == vt::vfs::CMount::Kind_t::KIND_VPK ? pMount->GetLocation() : pMount->GetLocation() / szPath;
	const auto when = std::filesystem::last_write_time( where, ec );
	const auto size = pMount->FileSize( szPath );
	return QStringLiteral( "%1|%2|%3" ).arg( QString::fromStdString( pMount->GetLocation().string() ) ).arg( ec ? 0 : static_cast<qint64>( when.time_since_epoch().count() ) ).arg( size ? static_cast<qint64>( *size ) : -1 );
}

// The headers kept between runs, by the model's path and its file's key.
constexpr quint32 HEADER_CACHE_MAGIC = 0x76744d48; // "vtMH"
constexpr quint32 HEADER_CACHE_VERSION = 1;

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString HeaderCachePath()
{
	return CModelBrowser::CacheFolder() + QStringLiteral( "/headers.dat" );
}

//-----------------------------------------------------------------------------
// Purpose: The headers kept before, by "path|key"; none when the file is missing or old.
//-----------------------------------------------------------------------------
QHash<QString, BrowsedModel_t> ReadHeaderCache()
{
	QHash<QString, BrowsedModel_t> headers;
	QFile file( HeaderCachePath() );
	if ( !file.open( QIODevice::ReadOnly ) )
		return headers;
	QDataStream in( &file );
	quint32 nMagic = 0, nVersion = 0;
	qint32 nCount = 0;
	in >> nMagic >> nVersion >> nCount;
	if ( nMagic != HEADER_CACHE_MAGIC || nVersion != HEADER_CACHE_VERSION || nCount < 0 )
		return headers;
	headers.reserve( nCount );
	for ( qint32 i = 0; i < nCount && in.status() == QDataStream::Ok; i++ )
	{
		QString szKey;
		BrowsedModel_t header;
		in >> szKey >> header.m_szSurface >> header.m_Textures >> header.m_Folders >> header.m_nChecksum >> header.m_nBones >> header.m_nSequences >> header.m_bHasMesh;
		header.m_bRead = true;
		headers.insert( szKey, std::move( header ) );
	}
	if ( in.status() != QDataStream::Ok )
		headers.clear();
	return headers;
}

//-----------------------------------------------------------------------------
// Purpose: Written whole, to a file next to it first, so a run cut short leaves the old one.
//-----------------------------------------------------------------------------
void WriteHeaderCache( const QHash<QString, BrowsedModel_t> &headers )
{
	QSaveFile file( HeaderCachePath() );
	if ( !file.open( QIODevice::WriteOnly ) )
		return;
	QDataStream out( &file );
	out << HEADER_CACHE_MAGIC << HEADER_CACHE_VERSION << static_cast<qint32>( headers.size() );
	for ( auto it = headers.begin(); it != headers.end(); ++it )
		out << it.key() << it->m_szSurface << it->m_Textures << it->m_Folders << it->m_nChecksum << it->m_nBones << it->m_nSequences << it->m_bHasMesh;
	(void)file.commit();
}

//-----------------------------------------------------------------------------
// Purpose: The count of the .mdl's own textures (header @204); 0 when it can't be read.
//-----------------------------------------------------------------------------
int TextureCount( const std::vector<std::byte> &mdl )
{
	std::int32_t nCount = 0;
	if ( mdl.size() >= 208 )
		std::memcpy( &nCount, mdl.data() + 204, 4 );
	return nCount > 0 && nCount < 4096 ? nCount : 0;
}

//-----------------------------------------------------------------------------
// Purpose: The materials a model draws with, loaded once and shared between models.
//-----------------------------------------------------------------------------
class CSpriteCache
{
public:
	const vt::particles::Sprite_t *Get( const std::string &szMaterial, const vt::particles::FileReader_t &pfnRead )
	{
		if ( const auto found = m_Sprites.find( szMaterial ); found != m_Sprites.end() )
			return found->second.get();
		auto pSprite = std::make_shared<vt::particles::Sprite_t>( vt::particles::LoadSprite( szMaterial, pfnRead ) );
		return m_Sprites.emplace( szMaterial, std::move( pSprite ) ).first->second.get();
	}

	// Between models only: a model being drawn holds pointers to its sprites.
	void Trim()
	{
		if ( m_Sprites.size() >= SPRITE_CACHE )
			m_Sprites.clear();
	}

private:
	std::map<std::string, std::shared_ptr<vt::particles::Sprite_t>> m_Sprites;
};

//-----------------------------------------------------------------------------
// Purpose: The model in its default body and skin, from the side the viewer starts at, filling
//          the picture. Null when it has no mesh to draw.
//-----------------------------------------------------------------------------
QImage DrawModel( const std::string &szPath, const vt::model::Reader_t &pfnRead, CSpriteCache &sprites, int &nTriangles, std::string &szProblem, int nSkin = 0 )
{
	vt::model::Selection_t selection;
	selection.m_nSkin = nSkin;
	auto model = vt::model::LoadModel( szPath, pfnRead, &szProblem, selection );
	if ( !model || model->m_Vertices.empty() )
	{
		if ( szProblem.empty() )
			szProblem = "no mesh";
		return {};
	}
	nTriangles = model->GetTriangleCount();
	sprites.Trim();
	std::vector<const vt::particles::Sprite_t *> materials;
	for ( const std::string &szMaterial : model->m_Materials )
		materials.push_back( sprites.Get( szMaterial, pfnRead ) );

	vt::particles::CCamera camera;
	camera.m_nWidth = camera.m_nHeight = PICTURE_SIZE;
	camera.m_vecTarget = ( model->m_vecMin + model->m_vecMax ) * 0.5f;
	camera.m_flYaw = 135;
	camera.m_flPitch = 15;
	// A sphere around the bounds just fits the 60 degree view at twice its radius.
	camera.m_flDistance = std::max( 10.0f, Length( model->m_vecMax - model->m_vecMin ) );
	const auto meshes = vt::particles::LayoutMesh( *model, {}, camera, [ &materials ]( std::size_t i ) { return i < materials.size() ? materials[ i ] : nullptr; } );
	vt::texture::CImage image;
	vt::particles::RenderScene( camera, meshes, {}, image, { .m_bGrid = false, .m_pfnModelSprites = {} } );
	return ToQImage( image );
}

//-----------------------------------------------------------------------------
// Purpose: The words of a search, lower case.
//-----------------------------------------------------------------------------
QStringList Words( const QString &szText )
{
	return szText.toLower().split( u' ', Qt::SkipEmptyParts );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Share the model browser picture cache, with one image for each skin.
//-----------------------------------------------------------------------------
QImage CModelBrowser::SkinPicture( const QString &szModel, int nChecksum, int nSkin, const vt::model::Reader_t &pfnRead )
{
	const bool bDefaultSkin = nSkin == 0;
	const QString szStem = PicturePath( szModel, nChecksum ) + ( bDefaultSkin ? QString{} : QStringLiteral( "_skin_%1" ).arg( nSkin ) );
	QImage picture = ReadCachedPicture( szStem );
	if ( picture.isNull() )
	{
		QDir().mkpath( CacheFolder() );
		int nTriangles = 0;
		std::string szProblem;
		CSpriteCache sprites;
		picture = DrawModel( szModel.toStdString(), pfnRead, sprites, nTriangles, szProblem, nSkin );
		if ( !picture.isNull() )
			(void)WriteCachedPicture( szStem, picture );
	}
	return picture;
}

//-----------------------------------------------------------------------------
// Purpose: The models, with a picture each once it is drawn.
//-----------------------------------------------------------------------------
class CModelList : public QAbstractListModel
{
public:
	using QAbstractListModel::QAbstractListModel;

	enum Role_t
	{
		ROLE_PATH = Qt::UserRole + 1
	};

	[[nodiscard]] int rowCount( const QModelIndex &parent = {} ) const override { return parent.isValid() ? 0 : static_cast<int>( m_Models.size() ); }

	[[nodiscard]] QVariant data( const QModelIndex &index, int nRole ) const override
	{
		if ( !index.isValid() || index.row() >= rowCount() )
			return {};
		const BrowsedModel_t &model = m_Models[ static_cast<std::size_t>( index.row() ) ];
		switch ( nRole )
		{
			case Qt::DisplayRole:
				return QFileInfo( model.m_szPath ).completeBaseName();
			case Qt::DecorationRole:
				// An icon, not a pixmap: the view scales icons to its icon size, pixmaps it only crops.
				if ( !model.m_bPictured )
					return LoadingThumbnail();
				return m_Icons[ static_cast<std::size_t>( index.row() ) ].isNull() ? Placeholder() : m_Icons[ static_cast<std::size_t>( index.row() ) ];
			case Qt::ToolTipRole:
				return ToolTip( model );
			case ROLE_PATH:
				return model.m_szPath;
			default:
				return {};
		}
	}

	void SetPaths( const QStringList &paths )
	{
		beginResetModel();
		m_Models.assign( static_cast<std::size_t>( paths.size() ), {} );
		m_Icons.assign( m_Models.size(), {} );
		for ( qsizetype i = 0; i < paths.size(); i++ )
			m_Models[ static_cast<std::size_t>( i ) ].m_szPath = paths[ i ];
		endResetModel();
	}

	void SetHeaders( int nFirst, std::vector<BrowsedModel_t> headers )
	{
		for ( std::size_t i = 0; i < headers.size(); i++ )
		{
			const std::size_t nRow = static_cast<std::size_t>( nFirst ) + i;
			if ( nRow >= m_Models.size() )
				break;
			headers[ i ].m_szPath = m_Models[ nRow ].m_szPath;
			m_Models[ nRow ] = std::move( headers[ i ] );
		}
		emit dataChanged( index( nFirst ), index( std::min( rowCount(), nFirst + static_cast<int>( headers.size() ) ) - 1 ) );
	}

	void SetPicture( int nRow, const QImage &picture, int nTriangles, const QString &szProblem )
	{
		if ( nRow < 0 || nRow >= rowCount() )
			return;
		BrowsedModel_t &model = m_Models[ static_cast<std::size_t>( nRow ) ];
		model.m_bPictured = true;
		model.m_Picture = picture;
		model.m_nTriangles = nTriangles;
		model.m_szProblem = szProblem;
		m_Icons[ static_cast<std::size_t>( nRow ) ] = picture.isNull() ? QIcon{} : QIcon( QPixmap::fromImage( picture ) );
		emit dataChanged( index( nRow ), index( nRow ) );
	}

	[[nodiscard]] const std::vector<BrowsedModel_t> &GetModels() const { return m_Models; }

private:
	// A plain square while the picture isn't drawn, or when there is nothing to draw.
	static QIcon Placeholder()
	{
		static const QIcon placeholder = [] {
			QPixmap pixmap( PICTURE_SIZE, PICTURE_SIZE );
			pixmap.fill( QColor( 33, 36, 38 ) );
			return QIcon( pixmap );
		}();
		return placeholder;
	}

	static QString ToolTip( const BrowsedModel_t &model )
	{
		QStringList lines{ model.m_szPath };
		if ( model.m_bRead )
		{
			if ( !model.m_szSurface.isEmpty() )
				lines << CModelBrowser::tr( "Surface property: %1" ).arg( model.m_szSurface );
			if ( !model.m_Textures.isEmpty() )
				lines << CModelBrowser::tr( "Materials: %1" ).arg( model.m_Textures.join( QStringLiteral( ", " ) ) );
			if ( !model.m_Folders.isEmpty() )
				lines << CModelBrowser::tr( "Material folders: %1" ).arg( model.m_Folders.join( QStringLiteral( ", " ) ) );
			lines << CModelBrowser::tr( "%n bone(s)", nullptr, model.m_nBones ) + QStringLiteral( " · " ) + CModelBrowser::tr( "%n sequence(s)", nullptr, model.m_nSequences );
		}
		if ( model.m_nTriangles >= 0 )
			lines << CModelBrowser::tr( "%n triangle(s)", nullptr, model.m_nTriangles );
		if ( !model.m_szProblem.isEmpty() )
			lines << CModelBrowser::tr( "Not drawn: %1" ).arg( model.m_szProblem );
		return lines.join( u'\n' );
	}

	std::vector<BrowsedModel_t> m_Models;
	std::vector<QIcon> m_Icons;
};

//-----------------------------------------------------------------------------
// Purpose: The models that match the search: every word somewhere in the fields looked in.
//-----------------------------------------------------------------------------
// Every cell as big as the picture and two lines of its name under it. The view measures one
// item for all (uniform sizes), and the first is measured while it still holds the loading
// square: left to that, the cells came out smaller than the pictures and the names were cut off.
class CModelCellDelegate final : public QStyledItemDelegate
{
public:
	explicit CModelCellDelegate( QListView *pView )
		: QStyledItemDelegate( pView ),
		  m_pView( pView )
	{
	}

	[[nodiscard]] QSize sizeHint( const QStyleOptionViewItem &option, const QModelIndex & ) const override
	{
		const QSize icon = m_pView->iconSize();
		return { icon.width() + 16, icon.height() + 2 * option.fontMetrics.height() + 8 };
	}

private:
	QListView *m_pView;
};

class CModelFilter : public QSortFilterProxyModel
{
public:
	using QSortFilterProxyModel::QSortFilterProxyModel;

	void SetSearch( const QString &szText, CModelBrowser::Search_t nWhere, bool bWithoutMesh )
	{
		m_Words = Words( szText );
		m_nWhere = nWhere;
		m_bWithoutMesh = bWithoutMesh;
		Refilter();
	}

	// Rows are looked at again: their headers or pictures came in.
	void Refilter()
	{
#if QT_VERSION >= QT_VERSION_CHECK( 6, 10, 0 )
		beginFilterChange();
		endFilterChange( QSortFilterProxyModel::Direction::Rows );
#else
		invalidateRowsFilter(); // CI builds on Qt 6.8, before begin/endFilterChange
#endif
	}

protected:
	[[nodiscard]] bool filterAcceptsRow( int nRow, const QModelIndex & ) const override
	{
		const auto &models = static_cast<const CModelList *>( sourceModel() )->GetModels();
		if ( nRow < 0 || nRow >= static_cast<int>( models.size() ) )
			return false;
		const BrowsedModel_t &model = models[ static_cast<std::size_t>( nRow ) ];
		// Until its header is read, a model counts as having a mesh.
		if ( !m_bWithoutMesh && model.m_bRead && ( !model.m_bHasMesh || ( model.m_bPictured && model.m_Picture.isNull() ) ) )
			return false;
		using Search_t = CModelBrowser::Search_t;
		const bool bName = m_nWhere == Search_t::SEARCH_ANYTHING || m_nWhere == Search_t::SEARCH_NAME;
		const bool bMaterial = m_nWhere == Search_t::SEARCH_ANYTHING || m_nWhere == Search_t::SEARCH_MATERIAL;
		const bool bSurface = m_nWhere == Search_t::SEARCH_ANYTHING || m_nWhere == Search_t::SEARCH_SURFACE;
		for ( const QString &szWord : m_Words )
		{
			bool bFound = bName && model.m_szPath.contains( szWord, Qt::CaseInsensitive );
			bFound = bFound || ( bSurface && model.m_szSurface.contains( szWord, Qt::CaseInsensitive ) );
			if ( !bFound && bMaterial )
			{
				for ( const QString &szTexture : model.m_Textures )
				{
					bFound = szTexture.contains( szWord, Qt::CaseInsensitive );
					// "props_c17/oildrum001" names a material with its folder.
					for ( qsizetype i = 0; !bFound && i < model.m_Folders.size(); i++ )
						bFound = ( model.m_Folders[ i ] + szTexture ).contains( szWord, Qt::CaseInsensitive );
					if ( bFound )
						break;
				}
			}
			if ( !bFound )
				return false;
		}
		return true;
	}

private:
	QStringList m_Words;
	CModelBrowser::Search_t m_nWhere = CModelBrowser::Search_t::SEARCH_ANYTHING;
	bool m_bWithoutMesh = false;
};

//-----------------------------------------------------------------------------
// Purpose: The search line, the grid, and the reading started.
//-----------------------------------------------------------------------------
CModelBrowser::CModelBrowser( const vt::vfs::CGameInfo &game, QWidget *pParent )
	: QWidget( pParent ),
	  m_pList( new CModelList( this ) ),
	  m_pFilter( new CModelFilter( this ) )
{
	m_pFilter->setSourceModel( m_pList );

	m_pSearch = new QLineEdit;
	m_pSearch->setObjectName( QStringLiteral( "modelBrowserSearch" ) );
	m_pSearch->setPlaceholderText( tr( "Search models" ) );
	m_pSearch->setClearButtonEnabled( true );
	m_pWhere = new QComboBox;
	m_pWhere->addItem( tr( "Anything" ), static_cast<int>( Search_t::SEARCH_ANYTHING ) );
	m_pWhere->addItem( tr( "Name" ), static_cast<int>( Search_t::SEARCH_NAME ) );
	m_pWhere->addItem( tr( "Material" ), static_cast<int>( Search_t::SEARCH_MATERIAL ) );
	m_pWhere->addItem( tr( "Surface property" ), static_cast<int>( Search_t::SEARCH_SURFACE ) );
	m_pWithoutMesh = new QCheckBox( tr( "Models without a mesh" ) );
	m_pWithoutMesh->setToolTip( tr( "Also shows animation-only models and ones that couldn't be drawn" ) );
	m_pSize = new QSlider( Qt::Horizontal );
	m_pSize->setRange( 64, PICTURE_SIZE );
	m_pSize->setValue( 128 );
	m_pSize->setMaximumWidth( 140 );
	m_pSize->setToolTip( tr( "Picture size" ) );
	m_pCount = new QLabel;
	m_pCount->setObjectName( QStringLiteral( "modelBrowserCount" ) );

	m_pView = new QListView;
	m_pView->setObjectName( QStringLiteral( "modelBrowserView" ) );
	m_pLoading = new CLoadingView( m_pView->viewport(), LoadingLayout_t::LOADING_LAYOUT_GRID );
	m_pView->setModel( m_pFilter );
	m_pView->setViewMode( QListView::IconMode );
	m_pView->setResizeMode( QListView::Adjust );
	m_pView->setMovement( QListView::Static );
	m_pView->setUniformItemSizes( true );
	m_pView->setSpacing( 4 );
	m_pView->setWordWrap( true );
	m_pView->setTextElideMode( Qt::ElideMiddle );
	m_pView->setSelectionMode( QAbstractItemView::SingleSelection );
	m_pView->setContextMenuPolicy( Qt::CustomContextMenu );
	m_pView->setItemDelegate( new CModelCellDelegate( m_pView ) );
	const auto resize = [ this ] {
		const int nSize = m_pSize->value();
		m_pView->setIconSize( QSize( nSize, nSize ) );
		m_pView->setGridSize( QSize( nSize + 24, nSize + 3 * fontMetrics().height() + 12 ) );
		// The cells measured again for the new size.
		m_pView->doItemsLayout();
	};
	resize();

	auto *pBar = new QHBoxLayout;
	pBar->addWidget( m_pSearch, 1 );
	pBar->addWidget( new QLabel( tr( "in" ) ) );
	pBar->addWidget( m_pWhere );
	pBar->addWidget( m_pWithoutMesh );
	pBar->addWidget( m_pSize );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->addLayout( pBar );
	m_Game = game;
	m_pDetails = new CModelDetails;
	m_pDetails->SetGame( game );
	m_pSplitter = new QSplitter;
	m_pSplitter->setObjectName( QStringLiteral( "modelBrowserSplitter" ) );
	m_pSplitter->addWidget( m_pView );
	m_pSplitter->addWidget( m_pDetails );
	m_pSplitter->setStretchFactor( 0, 1 );
	m_pSplitter->setStretchFactor( 1, 0 );
	m_pSplitter->setSizes( { 800, 340 } );
	const auto state = QSettings{}.value( QStringLiteral( "modelBrowser/detailsSplitter" ) ).toByteArray();
	if ( !state.isEmpty() )
		m_pSplitter->restoreState( state );
	pLayout->addWidget( m_pSplitter, 1 );
	connect( m_pView->selectionModel(), &QItemSelectionModel::currentChanged, this, [ this ]( const QModelIndex &index ) { m_pDetails->SelectModel( index.data( CModelList::ROLE_PATH ).toString() ); } );
	connect( m_pDetails, &CModelDetails::OpenModelRequested, this, &CModelBrowser::OpenModelRequested );
	connect( m_pDetails, &CModelDetails::OpenMaterialRequested, this, &CModelBrowser::OpenMaterialRequested );
	connect( m_pDetails, &CModelDetails::ShowInGameBrowser, this, &CModelBrowser::ShowInGameBrowser );
	pLayout->addWidget( m_pCount );

	// What's on screen is drawn first; asked for a moment after scrolling stops.
	auto *pVisible = new QTimer( this );
	pVisible->setSingleShot( true );
	pVisible->setInterval( 60 );
	connect( pVisible, &QTimer::timeout, this, &CModelBrowser::AskForVisible );
	const auto askSoon = [ pVisible ] { pVisible->start(); };
	connect( m_pView->verticalScrollBar(), &QScrollBar::valueChanged, this, askSoon );
	connect( m_pFilter, &QAbstractItemModel::layoutChanged, this, askSoon );
	connect( m_pFilter, &QAbstractItemModel::modelReset, this, askSoon );
	connect( m_pFilter, &QAbstractItemModel::rowsInserted, this, askSoon );
	connect( m_pFilter, &QAbstractItemModel::rowsRemoved, this, askSoon );

	const auto search = [ this ] { SetSearch( m_pSearch->text(), static_cast<Search_t>( m_pWhere->currentData().toInt() ) ); };
	connect( m_pSearch, &QLineEdit::textChanged, this, search );
	connect( m_pWhere, &QComboBox::currentIndexChanged, this, search );
	connect( m_pWithoutMesh, &QCheckBox::toggled, this, search );
	connect( m_pSize, &QSlider::valueChanged, this, [ resize, askSoon ] {
		resize();
		askSoon();
	} );
	connect( m_pView, &QListView::activated, this, [ this ]( const QModelIndex &index ) {
		const QString szPath = index.data( CModelList::ROLE_PATH ).toString();
		if ( m_bPicking )
			emit ModelPicked( szPath );
		else
			emit OpenModelRequested( szPath );
	} );
	connect( m_pView, &QListView::customContextMenuRequested, this, [ this ]( const QPoint &point ) {
		const QModelIndex index = m_pView->indexAt( point );
		if ( !index.isValid() )
			return;
		const QString szPath = index.data( CModelList::ROLE_PATH ).toString();
		QMenu menu;
		if ( m_bPicking )
			menu.addAction( tr( "Use" ), this, [ this, szPath ] { emit ModelPicked( szPath ); } );
		// A picker opens models only when whoever runs it takes them.
		if ( !m_bPicking || isSignalConnected( QMetaMethod::fromSignal( &CModelBrowser::OpenModelRequested ) ) )
			menu.addAction( tr( "Open in Model Viewer" ), this, [ this, szPath ] { emit OpenModelRequested( szPath ); } );
		menu.addAction( tr( "Copy Path" ), this, [ szPath ] { QApplication::clipboard()->setText( szPath ); } );
		menu.exec( m_pView->viewport()->mapToGlobal( point ) );
	} );
	connect( this, &CModelBrowser::Progress, this, &CModelBrowser::UpdateCount );

	Start( game );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CModelBrowser::~CModelBrowser()
{
	QSettings{}.setValue( QStringLiteral( "modelBrowser/detailsSplitter" ), m_pSplitter->saveState() );
	Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CModelBrowser::SetGame( const vt::vfs::CGameInfo &game )
{
	m_Game = game;
	m_pDetails->SetGame( game, m_pfnDetailsRead, m_pfnWhere );
	Stop();
	Start( game );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CModelBrowser::SetPicking( const QString &szCurrent )
{
	m_bPicking = true;
	m_szStart = szCurrent;
	m_pDetails->SetPicking( true );
	if ( !szCurrent.isEmpty() )
		SelectPath( szCurrent );
}

//-----------------------------------------------------------------------------
// Purpose: The model selected in the grid, if it is shown.
//-----------------------------------------------------------------------------
QString CModelBrowser::GetCurrent() const
{
	const QModelIndex index = m_pView->currentIndex();
	return index.isValid() ? index.data( CModelList::ROLE_PATH ).toString() : QString{};
}

//-----------------------------------------------------------------------------
// Purpose: A model selected and scrolled to, its case as the game lists it or not.
//-----------------------------------------------------------------------------
void CModelBrowser::SelectPath( const QString &szPath )
{
	QString szWanted = szPath;
	szWanted.replace( u'\\', u'/' );
	for ( int i = 0; i < m_pFilter->rowCount(); i++ )
	{
		const QModelIndex index = m_pFilter->index( i, 0 );
		if ( index.data( CModelList::ROLE_PATH ).toString().compare( szWanted, Qt::CaseInsensitive ) == 0 )
		{
			m_pView->setCurrentIndex( index );
			m_pView->scrollTo( index, QAbstractItemView::PositionAtCenter );
			return;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: The browser in a window of its own, with OK and Cancel; its details panel is kept
//          as the browser tab leaves it.
//-----------------------------------------------------------------------------
std::optional<QString> CModelBrowser::Pick( QWidget *pParent, const vt::vfs::CGameInfo &game, const QString &szCurrent, const std::function<void( const QString & )> &pfnOpen )
{
	QDialog dialog( pParent );
	dialog.setObjectName( QStringLiteral( "modelPicker" ) );
	dialog.setWindowTitle( tr( "Models" ) );
	dialog.resize( 1100, 680 );
	auto *pLayout = new QVBoxLayout( &dialog );
	auto *pBrowser = new CModelBrowser( game );
	pBrowser->SetPicking( szCurrent );
	pLayout->addWidget( pBrowser, 1 );
	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel );
	pLayout->addWidget( pButtons );
	QString szPicked;
	connect( pBrowser, &CModelBrowser::ModelPicked, &dialog, [ & ]( const QString &szPath ) {
		szPicked = szPath;
		dialog.accept();
	} );
	connect( pButtons, &QDialogButtonBox::accepted, &dialog, [ & ] {
		szPicked = pBrowser->GetCurrent();
		dialog.accept();
	} );
	connect( pButtons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject );
	// Opening a model leaves the key as it was: the picker closes and the model's tab shows.
	QString szOpen;
	if ( pfnOpen )
	{
		QPushButton *pOpen = pButtons->addButton( tr( "Open in Model Viewer" ), QDialogButtonBox::ActionRole );
		pOpen->setObjectName( QStringLiteral( "modelPickerOpen" ) );
		connect( pOpen, &QPushButton::clicked, &dialog, [ & ] {
			szOpen = pBrowser->GetCurrent();
			if ( !szOpen.isEmpty() )
				dialog.reject();
		} );
		connect( pBrowser, &CModelBrowser::OpenModelRequested, &dialog, [ & ]( const QString &szPath ) {
			szOpen = szPath;
			dialog.reject();
		} );
	}
	const int nResult = dialog.exec();
	if ( !szOpen.isEmpty() )
	{
		pfnOpen( szOpen );
		return std::nullopt;
	}
	if ( nResult != QDialog::Accepted || szPicked.isEmpty() )
		return std::nullopt;
	return szPicked;
}

//-----------------------------------------------------------------------------
// Purpose: Applied straight away; the boxes show what was asked for.
//-----------------------------------------------------------------------------
void CModelBrowser::SetSearch( const QString &szText, Search_t nWhere )
{
	if ( m_pSearch->text() != szText )
	{
		const QSignalBlocker blocker( m_pSearch );
		m_pSearch->setText( szText );
	}
	if ( const int nIndex = m_pWhere->findData( static_cast<int>( nWhere ) ); nIndex != m_pWhere->currentIndex() )
	{
		const QSignalBlocker blocker( m_pWhere );
		m_pWhere->setCurrentIndex( nIndex );
	}
	m_pFilter->SetSearch( szText, nWhere, m_pWithoutMesh->isChecked() );
	UpdateCount();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const std::vector<BrowsedModel_t> &CModelBrowser::GetModels() const
{
	return m_pList->GetModels();
}

QStringList CModelBrowser::GetShown() const
{
	QStringList shown;
	for ( int i = 0; i < m_pFilter->rowCount(); i++ )
		shown << m_pFilter->index( i, 0 ).data( CModelList::ROLE_PATH ).toString();
	return shown;
}

bool CModelBrowser::IsFinished() const
{
	return m_bFinished;
}

QString CModelBrowser::CacheFolder()
{
	return AppCacheFolder() + QStringLiteral( "/model-pictures/v%1" ).arg( PICTURE_VERSION );
}

//-----------------------------------------------------------------------------
// Purpose: Each start gets a number; anything an earlier thread still had on its way is dropped.
//-----------------------------------------------------------------------------
void CModelBrowser::Start( const vt::vfs::CGameInfo &game )
{
	m_nGeneration++;
	m_pList->SetPaths( {} );
	m_bStop = false;
	m_bFinished = false;
	m_pLoading->Begin( tr( "Listing models…" ) );
	{
		const std::lock_guard lock( m_Mutex );
		m_Wanted.clear();
		m_Drawn.clear();
		m_nNext = 0;
		m_nBusy = 0;
	}
	UpdateCount();
	m_Worker = std::thread( [ this, game ] { Run( game ); } );
}

//-----------------------------------------------------------------------------
// Purpose: The threads told to stop, woken if they wait, and joined.
//-----------------------------------------------------------------------------
void CModelBrowser::Stop()
{
	{
		const std::lock_guard lock( m_Mutex );
		m_bStop = true;
	}
	m_Wake.notify_all();
	if ( m_Worker.joinable() )
		m_Worker.join();
	for ( std::thread &drawer : m_Drawers )
		if ( drawer.joinable() )
			drawer.join();
	m_Drawers.clear();
}

//-----------------------------------------------------------------------------
// Purpose: The thread: mounts the game, lists its models, reads every header, then draws.
//          Everything for the window goes to it as a queued call tagged with this start's number.
//-----------------------------------------------------------------------------
void CModelBrowser::Run( vt::vfs::CGameInfo game )
{
	const int nGeneration = m_nGeneration;
	const auto post = [ this, nGeneration ]( auto pfnCall ) {
		QMetaObject::invokeMethod( this, [ this, nGeneration, pfnCall = std::move( pfnCall ) ]() mutable {
			if ( nGeneration == m_nGeneration )
				pfnCall(); }, Qt::QueuedConnection );
	};

	vt::vfs::CFileSystem fileSystem;
	fileSystem.Mount( game );
	const vt::model::Reader_t read = [ &fileSystem ]( std::string_view szPath ) { return fileSystem.Read( szPath ); };
	const std::vector<std::string> paths = fileSystem.Find( "models", ".mdl", true );
	QStringList names;
	for ( const std::string &szPath : paths )
		names << QString::fromStdString( szPath );
	post( [ this, names ] {
		m_pList->SetPaths( names );
		m_pLoading->End();
		if ( !m_szStart.isEmpty() )
			SelectPath( m_szStart );
		emit Progress();
	} );

	// Headers first: searching needs them. Those read on an earlier run are taken from the
	// cache while their file is unchanged; the rest are read.
	QHash<QString, BrowsedModel_t> cache = ReadHeaderCache();
	bool bCacheChanged = false;
	std::vector<int> checksums( paths.size(), 0 );
	std::vector<BrowsedModel_t> batch;
	std::size_t nFirst = 0;
	for ( std::size_t i = 0; i < paths.size() && !m_bStop; i++ )
	{
		const QString szCacheKey = names[ static_cast<qsizetype>( i ) ] + u'|' + FileKey( fileSystem, paths[ i ] );
		BrowsedModel_t header;
		if ( const auto found = cache.constFind( szCacheKey ); found != cache.constEnd() )
		{
			header = *found;
		}
		else
		{
			header.m_bRead = true;
			if ( const auto studio = vt::model::ReadStudio( paths[ i ], read ) )
			{
				header.m_szSurface = QString::fromStdString( studio->m_szSurface );
				for ( const std::string &szFolder : studio->m_Folders )
					header.m_Folders << QString::fromStdString( szFolder ).replace( u'\\', u'/' );
				if ( studio->m_pBytes )
					for ( int t = 0, nCount = TextureCount( *studio->m_pBytes ); t < nCount; t++ )
						header.m_Textures << QString::fromStdString( vt::model::GetName( *studio->m_pBytes, vt::model::Name_t::NAME_TEXTURE, t ) ).replace( u'\\', u'/' );
				header.m_nChecksum = studio->m_nChecksum;
				header.m_nBones = static_cast<int>( studio->m_Bones.size() );
				header.m_nSequences = static_cast<int>( studio->m_Sequences.size() );
				header.m_bHasMesh = !studio->m_Bodygroups.empty();
			}
			cache.insert( szCacheKey, header );
			bCacheChanged = true;
		}
		checksums[ i ] = header.m_nChecksum;
		batch.push_back( std::move( header ) );
		if ( batch.size() == HEADER_BATCH || i + 1 == paths.size() )
		{
			post( [ this, nFirst, headers = std::move( batch ) ]() mutable {
				m_pList->SetHeaders( static_cast<int>( nFirst ), std::move( headers ) );
				m_pFilter->Refilter();
				emit Progress();
			} );
			batch.clear();
			nFirst = i + 1;
		}
	}
	if ( m_bStop )
		return;
	if ( bCacheChanged )
		WriteHeaderCache( cache );

	// Then pictures, by several threads: the rows asked for first (those on screen), then
	// every model with no picture kept yet. A kept picture is read only when its row is asked
	// for: opening the browser again doesn't read thousands of them.
	QDir().mkpath( CacheFolder() );
	// Pictures from earlier versions are never read again.
	for ( int nOld = 1; nOld < PICTURE_VERSION; nOld++ )
		QDir( AppCacheFolder() + QStringLiteral( "/model-pictures/v%1" ).arg( nOld ) ).removeRecursively();
	{
		const std::lock_guard lock( m_Mutex );
		m_Drawn.assign( paths.size(), false );
		m_nNext = 0;
	}
	const int nDrawers = static_cast<int>( std::clamp<std::size_t>( vt::ThreadCount() / 2, 1, MAX_DRAWERS ) );
	for ( int n = 0; n < nDrawers; n++ )
		m_Drawers.emplace_back( [ this, game, nGeneration, names, checksums ] { Draw( game, nGeneration, names, checksums ); } );
}

//-----------------------------------------------------------------------------
// Purpose: A drawing thread: the next row asked for, else the next with no picture kept, else
//          it waits to be asked. The browser is finished when every drawer waits with nothing
//          left to draw.
//-----------------------------------------------------------------------------
void CModelBrowser::Draw( vt::vfs::CGameInfo game, int nGeneration, const QStringList &names, const std::vector<int> &checksums )
{
	const auto post = [ this, nGeneration ]( auto pfnCall ) {
		QMetaObject::invokeMethod( this, [ this, nGeneration, pfnCall = std::move( pfnCall ) ]() mutable {
			if ( nGeneration == m_nGeneration )
				pfnCall(); }, Qt::QueuedConnection );
	};
	// Mounted the first time a model is drawn: a browser whose pictures are all kept draws none.
	std::optional<vt::vfs::CFileSystem> fileSystem;
	const vt::model::Reader_t read = [ &fileSystem, &game ]( std::string_view szPath ) {
		if ( !fileSystem )
		{
			fileSystem.emplace();
			fileSystem->Mount( game );
		}
		return fileSystem->Read( szPath );
	};
	CSpriteCache sprites;
	const auto pictureOf = [ & ]( std::size_t nRow ) { return PicturePath( names[ static_cast<qsizetype>( nRow ) ], checksums[ nRow ] ); };
	const auto isKept = [ & ]( std::size_t nRow ) {
		const QString szStem = pictureOf( nRow );
		return QFile::exists( szStem + QStringLiteral( ".jxl" ) ) || QFile::exists( szStem + QStringLiteral( ".png" ) );
	};
	std::unique_lock lock( m_Mutex );
	m_nBusy++;
	while ( !m_bStop )
	{
		int nRow = -1;
		bool bAsked = false;
		while ( !m_Wanted.empty() && nRow < 0 )
		{
			const int nWanted = m_Wanted.front();
			m_Wanted.pop_front();
			if ( nWanted >= 0 && static_cast<std::size_t>( nWanted ) < m_Drawn.size() && !m_Drawn[ static_cast<std::size_t>( nWanted ) ] )
			{
				nRow = nWanted;
				bAsked = true;
			}
		}
		// Not asked for: one with nothing kept (drawing it is what the background is for).
		while ( nRow < 0 && m_nNext < m_Drawn.size() )
		{
			const std::size_t nCandidate = m_nNext++;
			if ( m_Drawn[ nCandidate ] )
				continue;
			lock.unlock();
			const bool bKept = isKept( nCandidate );
			lock.lock();
			if ( !bKept && !m_Drawn[ nCandidate ] )
				nRow = static_cast<int>( nCandidate );
		}
		if ( nRow < 0 )
		{
			// Nothing to draw: finished once no other drawer is at work either.
			m_nBusy--;
			if ( m_nBusy == 0 && m_nNext >= m_Drawn.size() )
				post( [ this ] {
					m_bFinished = true;
					emit Progress();
				} );
			m_Wake.wait( lock, [ this ] { return m_bStop || !m_Wanted.empty(); } );
			m_nBusy++;
			continue;
		}
		m_Drawn[ static_cast<std::size_t>( nRow ) ] = true;
		lock.unlock();

		const QString szPicture = pictureOf( static_cast<std::size_t>( nRow ) );
		const QString szNone = szPicture + QStringLiteral( ".none" );
		QImage picture;
		int nTriangles = -1;
		std::string szProblem;
		if ( QFile::exists( szNone ) )
			szProblem = "no mesh";
		else if ( ( picture = ReadCachedPicture( szPicture ) ).isNull() )
		{
			picture = DrawModel( names[ nRow ].toStdString(), read, sprites, nTriangles, szProblem );
			if ( !picture.isNull() )
				(void)WriteCachedPicture( szPicture, picture );
			else if ( QFile none( szNone ); none.open( QIODevice::WriteOnly ) )
				none.write( szProblem.c_str() );
		}
		// A picture drawn in the background for a row not on screen is kept on disk only:
		// it is read again when the row is asked for.
		if ( bAsked || picture.isNull() )
			post( [ this, nRow, picture, nTriangles, szProblem = QString::fromStdString( szProblem ) ] {
				m_pList->SetPicture( nRow, picture, nTriangles, szProblem );
				if ( picture.isNull() && !m_pWithoutMesh->isChecked() )
					m_pFilter->Refilter();
				emit Progress();
			} );
		else
			post( [ this ] { emit Progress(); } );
		lock.lock();
		if ( !bAsked && !picture.isNull() )
			m_Drawn[ static_cast<std::size_t>( nRow ) ] = false; // read when asked for
	}
	m_nBusy--;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CModelBrowser::AskForAll()
{
	std::deque<int> wanted;
	for ( int i = 0; i < static_cast<int>( m_pList->GetModels().size() ); i++ )
		if ( !m_pList->GetModels()[ static_cast<std::size_t>( i ) ].m_bPictured )
			wanted.push_back( i );
	{
		const std::lock_guard lock( m_Mutex );
		m_Wanted = std::move( wanted );
	}
	m_bFinished = false;
	m_Wake.notify_all();
}

//-----------------------------------------------------------------------------
// Purpose: The rows on screen that have no picture yet go to the front of the thread's queue.
//-----------------------------------------------------------------------------
void CModelBrowser::AskForVisible()
{
	const QRect viewport = m_pView->viewport()->rect();
	std::deque<int> wanted;
	for ( int i = 0; i < m_pFilter->rowCount(); i++ )
	{
		const QModelIndex index = m_pFilter->index( i, 0 );
		if ( !m_pView->visualRect( index ).intersects( viewport ) )
			continue;
		const int nRow = m_pFilter->mapToSource( index ).row();
		if ( !m_pList->GetModels()[ static_cast<std::size_t>( nRow ) ].m_bPictured )
			wanted.push_back( nRow );
	}
	{
		const std::lock_guard lock( m_Mutex );
		m_Wanted = std::move( wanted );
	}
	m_Wake.notify_all();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CModelBrowser::UpdateCount()
{
	const auto &models = m_pList->GetModels();
	const auto nRead = std::ranges::count_if( models, []( const BrowsedModel_t &model ) { return model.m_bRead; } );
	const auto nPictured = std::ranges::count_if( models, []( const BrowsedModel_t &model ) { return model.m_bPictured; } );
	QString szText = tr( "%1 of %2 models shown" ).arg( m_pFilter->rowCount() ).arg( models.size() );
	if ( models.empty() && !m_bFinished )
		szText = tr( "Listing models…" );
	else if ( nRead < static_cast<qsizetype>( models.size() ) )
		szText += QStringLiteral( " · " ) + tr( "reading %1 of %2" ).arg( nRead ).arg( models.size() );
	else if ( nPictured < static_cast<qsizetype>( models.size() ) )
		szText += QStringLiteral( " · " ) + tr( "drawing pictures, %1 of %2" ).arg( nPictured ).arg( models.size() );
	m_pCount->setText( szText );
}

//-----------------------------------------------------------------------------
// Purpose: Supplies current game reads and winning mount provenance to the details panel.
//-----------------------------------------------------------------------------
void CModelBrowser::SetDetailsReader( vt::model::Reader_t pfnRead, CModelDetails::Location_t pfnWhere )
{
	m_pfnDetailsRead = std::move( pfnRead );
	m_pfnWhere = std::move( pfnWhere );
	m_pDetails->SetGame( m_Game, m_pfnDetailsRead, m_pfnWhere );
}
