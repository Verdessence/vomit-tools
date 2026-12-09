//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapTerrain.h.
//
//===========================================================================//
#include "map/MapTerrain.h"
#include "map/Spline.h"
#include "map/TerrainImage.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QThreadPool>
#include <QTimer>
#include <QVBoxLayout>

#include "FileDialogs.h"
#include "map/MapFieldGrid.h"
#include "util/Parallel.h"

namespace
{

constexpr int PREVIEW_SIZE = 160; // the picture's longer side, in samples

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTerrainJobs::CTerrainJobs( QObject *pParent )
	: QObject( pParent ),
	  m_Thread( [ this ] { Run(); } )
{
}

//-----------------------------------------------------------------------------
// Purpose: A job under way is let finish (its result goes nowhere).
//-----------------------------------------------------------------------------
CTerrainJobs::~CTerrainJobs()
{
	{
		const std::scoped_lock lock( m_Mutex );
		m_bStop = true;
	}
	m_Wake.notify_all();
	m_Thread.join();
}

//-----------------------------------------------------------------------------
// Purpose: Replaces any job the thread hasn't taken up yet.
//-----------------------------------------------------------------------------
void CTerrainJobs::Ask( Job_t pfnJob )
{
	{
		const std::scoped_lock lock( m_Mutex );
		m_pfnNewest = std::move( pfnJob );
		m_bWaiting = true;
		m_nAsked++;
	}
	m_Wake.notify_all();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CTerrainJobs::Finish()
{
	Job_t pfnJob;
	std::uint64_t nJob = 0;
	{
		const std::scoped_lock lock( m_Mutex );
		if ( m_nShown >= m_nAsked )
			return;
		pfnJob = m_pfnNewest;
		nJob = m_nAsked;
		m_bWaiting = false;
	}
	HandBack( nJob, pfnJob() );
}

//-----------------------------------------------------------------------------
// Purpose: The thread: the newest job, each in turn, its result posted to the window's thread.
//          A result posted to this object as it is destroyed is dropped with it.
//-----------------------------------------------------------------------------
void CTerrainJobs::Run()
{
	for ( ;; )
	{
		Job_t pfnJob;
		std::uint64_t nJob = 0;
		{
			std::unique_lock lock( m_Mutex );
			m_Wake.wait( lock, [ this ] { return m_bStop || m_bWaiting; } );
			if ( m_bStop )
				return;
			pfnJob = m_pfnNewest;
			nJob = m_nAsked;
			m_bWaiting = false;
		}
		std::function<void()> pfnResult = pfnJob();
		QMetaObject::invokeMethod( this, [ this, nJob, pfnResult = std::move( pfnResult ) ] { HandBack( nJob, pfnResult ); }, Qt::QueuedConnection );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An older result than the one shown (Finish ran ahead of the thread) is dropped.
//-----------------------------------------------------------------------------
void CTerrainJobs::HandBack( std::uint64_t nJob, const std::function<void()> &pfnResult )
{
	if ( nJob <= m_nShown )
		return;
	m_nShown = nJob;
	if ( pfnResult )
		pfnResult();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTerrainPreview::CTerrainPreview( QWidget *pParent )
	: QWidget( pParent ),
	  m_pJobs( new CTerrainJobs( this ) )
{
	setObjectName( QStringLiteral( "mapTerrainPreview" ) );
	setMinimumSize( 160, 120 );
}

//-----------------------------------------------------------------------------
// Purpose: The picture drawn on the thread; until it comes the last one stays.
//-----------------------------------------------------------------------------
void CTerrainPreview::SetTerrain( const vt::map::TerrainParams_t &params, const vt::map::Box_t &box )
{
	m_pJobs->Ask( [ this, params, box ]() -> std::function<void()> {
		QImage image = MakeImage( params, box );
		return [ this, image = std::move( image ) ] {
			m_Image = image;
			update();
		};
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const QImage &CTerrainPreview::GetImage()
{
	m_pJobs->Finish();
	return m_Image;
}

//-----------------------------------------------------------------------------
// Purpose: Each sample's height as its grey, shaded by its slope toward the top left. A
//          cave shows its floor: the tunnel is the dark path through it.
//-----------------------------------------------------------------------------
QImage CTerrainPreview::MakeImage( const vt::map::TerrainParams_t &params, const vt::map::Box_t &box )
{
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	if ( flWidth < 1.0 || flDepth < 1.0 )
		return {};
	const double flScale = std::max( flWidth, flDepth ) / PREVIEW_SIZE;
	const int nWidth = std::max( 1, static_cast<int>( std::round( flWidth / flScale ) ) );
	const int nHeight = std::max( 1, static_cast<int>( std::round( flDepth / flScale ) ) );
	std::vector<double> heights( static_cast<std::size_t>( nWidth ) * static_cast<std::size_t>( nHeight ) );
	double flLow = 1e30;
	double flHigh = -1e30;
	vt::ParallelFor( static_cast<std::size_t>( nHeight ), 4, [ & ]( std::size_t nFirst, std::size_t nEnd ) {
		for ( std::size_t j = nFirst; j < nEnd; j++ )
		{
			for ( int i = 0; i < nWidth; i++ )
			{
				// The picture's top is the map's +y, as the top view has it.
				const double x = box.m_Mins[ 0 ] + ( i + 0.5 ) * flScale;
				const double y = box.m_Maxs[ 1 ] - ( static_cast<double>( j ) + 0.5 ) * flScale;
				heights[ j * nWidth + i ] = vt::map::TerrainHeight( params, box, x, y );
			}
		}
	} );
	for ( const double fl : heights )
	{
		flLow = std::min( flLow, fl );
		flHigh = std::max( flHigh, fl );
	}
	// A cave's floor rises to where it meets the ceiling: its highest is the top here.
	const double flFloor = vt::map::IsCaveKind( params.m_nKind ) ? flLow : box.m_Mins[ 2 ] + params.m_flThickness;
	const double flTop = vt::map::IsCaveKind( params.m_nKind ) ? flHigh : box.m_Maxs[ 2 ];
	const double flRange = std::max( flTop - flFloor, 1.0 );
	QImage image( nWidth, nHeight, QImage::Format_RGB32 );
	const auto at = [ & ]( int i, int j ) { return heights[ static_cast<std::size_t>( std::clamp( j, 0, nHeight - 1 ) ) * nWidth + std::clamp( i, 0, nWidth - 1 ) ]; };
	for ( int j = 0; j < nHeight; j++ )
	{
		auto *pLine = reinterpret_cast<QRgb *>( image.scanLine( j ) );
		for ( int i = 0; i < nWidth; i++ )
		{
			const double flUp = ( at( i, j ) - flFloor ) / flRange;
			// Lit from the top left: a slope facing it brighter, one facing away darker.
			const double flSlope = ( at( i - 1, j - 1 ) - at( i + 1, j + 1 ) ) / ( 2.0 * flScale );
			const double flShade = std::clamp( 0.25 + 0.65 * flUp + 0.35 * flSlope, 0.0, 1.0 );
			const int n = static_cast<int>( flShade * 255.0 );
			pLine[ i ] = qRgb( n, std::min( 255, n + 8 ), std::max( 0, n - 10 ) );
		}
	}
	return image;
}

//-----------------------------------------------------------------------------
// Purpose: The picture fitted to the widget, its shape kept.
//-----------------------------------------------------------------------------
void CTerrainPreview::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	painter.fillRect( rect(), palette().base() );
	if ( m_Image.isNull() )
		return;
	const QSize size = m_Image.size().scaled( width() - 4, height() - 4, Qt::KeepAspectRatio );
	const QRect target( ( width() - size.width() ) / 2, ( height() - size.height() ) / 2, size.width(), size.height() );
	painter.setRenderHint( QPainter::SmoothPixmapTransform );
	painter.drawImage( target, m_Image );
	painter.setPen( palette().color( QPalette::Mid ) );
	painter.drawRect( target.adjusted( 0, 0, -1, -1 ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapTerrainPanel::CMapTerrainPanel( QWidget *pParent )
	: QWidget( pParent )
{
	setObjectName( QStringLiteral( "mapTerrain" ) );
	const vt::map::TerrainParams_t defaults;
	const vt::map::Box_t box{ { 0, 0, 0 }, { 2048, 2048, 512 } };
	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	auto *pTop = new QFormLayout;
	pLayout->addLayout( pTop );
	// Landforms in the groups of Wikipedia's "Earth's landforms" template, then the one made.
	m_pCategory = new QComboBox;
	m_pCategory->setObjectName( QStringLiteral( "mapTerrainCategory" ) );
	for ( int n = 0; n <= static_cast<int>( vt::map::TerrainCategory_t::TERRAIN_CATEGORY_AEOLIAN ); n++ )
		m_pCategory->addItem( QCoreApplication::translate( "vt::map::Terrain", vt::map::TerrainCategoryName( static_cast<vt::map::TerrainCategory_t>( n ) ) ), n );
	m_pCategory->setToolTip( tr( "The kind of landform: what shaped it" ) );
	pTop->addRow( tr( "Landform" ), m_pCategory );
	m_pKind = new QComboBox;
	m_pKind->setObjectName( QStringLiteral( "mapTerrainKind" ) );
	FillKinds( vt::map::TerrainKindInfo( defaults.m_nKind ).m_nCategory, defaults.m_nKind );
	pTop->addRow( tr( "Type" ), m_pKind );
	connect( m_pCategory, &QComboBox::currentIndexChanged, this, [ this ] {
		FillKinds( static_cast<vt::map::TerrainCategory_t>( m_pCategory->currentData().toInt() ), vt::map::TerrainKind_t{} );
		Update();
	} );

	// The ground shown over the block tool's box in the views, and numbers that suit the box.
	auto *pButtons = new QHBoxLayout;
	m_pShowInViews = new QCheckBox( tr( "Preview" ) );
	m_pShowInViews->setObjectName( QStringLiteral( "mapTerrainPreviewInViews" ) );
	m_pShowInViews->setToolTip( tr( "The ground drawn as lines over the block tool's box in the views, while this panel shows" ) );
	m_pShowInViews->setChecked( QSettings().value( QStringLiteral( "map/terrainPreview" ), false ).toBool() );
	connect( m_pShowInViews, &QCheckBox::toggled, this, [ this ]( bool bOn ) {
		QSettings().setValue( QStringLiteral( "map/terrainPreview" ), bOn );
		emit Changed();
	} );
	auto *pSuggest = new QPushButton( tr( "Suggest" ) );
	pSuggest->setObjectName( QStringLiteral( "mapTerrainSuggest" ) );
	pSuggest->setToolTip( tr( "Numbers that suit the box: its kind from its shape and what is around and over it, tiles and features for walkable ground" ) );
	connect( pSuggest, &QPushButton::clicked, this, &CMapTerrainPanel::SuggestRequested );
	auto *pImport = new QPushButton( tr( "Import…" ) );
	pImport->setObjectName( QStringLiteral( "mapTerrainImportHeightmap" ) );
	pImport->setToolTip( tr( "A height map as the ground: a greyscale picture (PNG, TGA, BMP, JPEG, PGM, or raw .r16) stretched over the box, black at its bottom and white at its top. The landform and type are guessed from it, with a feature size and roughness that make ground like it from the seed when the picture is turned off" ) );
	connect( pImport, &QPushButton::clicked, this, &CMapTerrainPanel::ImportHeightmap );
	pButtons->addWidget( m_pShowInViews, 1 );
	pButtons->addWidget( pImport );
	pButtons->addWidget( pSuggest );
	pTop->addRow( pButtons );
	m_pUseHeightmap = new QCheckBox;
	m_pUseHeightmap->setObjectName( QStringLiteral( "mapTerrainUseHeightmap" ) );
	m_pUseHeightmap->setToolTip( tr( "The picture as the ground, stretched over the box (the sides still apply); unchecked, the landform makes it from the seed" ) );
	m_pUseHeightmap->hide();
	connect( m_pUseHeightmap, &QCheckBox::toggled, this, &CMapTerrainPanel::Update );
	pTop->addRow( m_pUseHeightmap );
	m_pAdvice = new QLabel;
	m_pAdvice->setObjectName( QStringLiteral( "mapTerrainAdvice" ) );
	m_pAdvice->setWordWrap( true );
	m_pAdvice->setForegroundRole( QPalette::PlaceholderText );
	m_pAdvice->hide();
	pTop->addRow( m_pAdvice );

	// The box, as the block tool left it (or the selection's), editable.
	auto *pBoxHost = new QWidget;
	auto *pBox = new QGridLayout( pBoxHost );
	pBox->setContentsMargins( 0, 0, 0, 0 );
	pBox->addWidget( new QLabel( tr( "From" ) ), 0, 0 );
	pBox->addWidget( new QLabel( tr( "To" ) ), 1, 0 );
	const char *pszAxes[] = { "x", "y", "z" };
	for ( int a = 0; a < 3; a++ )
	{
		for ( int nRow = 0; nRow < 2; nRow++ )
		{
			auto *pSpin = new QDoubleSpinBox;
			pSpin->setObjectName( QStringLiteral( "mapTerrain%1%2" ).arg( nRow ? QStringLiteral( "Max" ) : QStringLiteral( "Min" ) ).arg( QLatin1String( pszAxes[ a ] ) ) );
			pSpin->setRange( -65536, 65536 );
			pSpin->setDecimals( 0 );
			pSpin->setValue( nRow ? box.m_Maxs[ a ] : box.m_Mins[ a ] );
			pSpin->setPrefix( QString::fromLatin1( pszAxes[ a ] ) + u' ' );
			pBox->addWidget( pSpin, nRow, a + 1 );
			( nRow ? m_Maxs : m_Mins )[ a ] = pSpin;
			connect( pSpin, &QDoubleSpinBox::valueChanged, this, &CMapTerrainPanel::Update );
			connect( pSpin, &QDoubleSpinBox::valueChanged, this, &CMapTerrainPanel::BoxEdited );
		}
	}
	pTop->addRow( pBoxHost );

	auto spin = [ this ]( const char *pszName, int nMin, int nMax, int nValue ) {
		auto *pSpin = new QSpinBox;
		pSpin->setObjectName( QString::fromLatin1( pszName ) );
		pSpin->setRange( nMin, nMax );
		pSpin->setValue( nValue );
		connect( pSpin, &QSpinBox::valueChanged, this, &CMapTerrainPanel::Update );
		return pSpin;
	};
	auto number = [ this ]( const char *pszName, double flMin, double flMax, double flValue, int nDecimals ) {
		auto *pSpin = new QDoubleSpinBox;
		pSpin->setObjectName( QString::fromLatin1( pszName ) );
		pSpin->setRange( flMin, flMax );
		pSpin->setDecimals( nDecimals );
		pSpin->setValue( flValue );
		connect( pSpin, &QDoubleSpinBox::valueChanged, this, &CMapTerrainPanel::Update );
		return pSpin;
	};
	auto *pForm = new CFieldGrid;
	pForm->setContentsMargins( 0, 0, 0, 0 );
	pLayout->addLayout( pForm );
	m_pEdge = new QComboBox;
	m_pEdge->setObjectName( QStringLiteral( "mapTerrainEdge" ) );
	m_pEdge->addItem( tr( "As they come" ), static_cast<int>( vt::map::TerrainEdge_t::TERRAIN_EDGE_NONE ) );
	m_pEdge->addItem( tr( "Rise (a bowl)" ), static_cast<int>( vt::map::TerrainEdge_t::TERRAIN_EDGE_RISE ) );
	m_pEdge->addItem( tr( "Fall (an island)" ), static_cast<int>( vt::map::TerrainEdge_t::TERRAIN_EDGE_FALL ) );
	m_pEdge->addItem( tr( "Meet the map around" ), static_cast<int>( vt::map::TerrainEdge_t::TERRAIN_EDGE_MEET ) );
	m_pEdge->setToolTip( tr( "Meet the map around: the ground at each side as high as the floor just outside it" ) );
	connect( m_pEdge, &QComboBox::currentIndexChanged, this, &CMapTerrainPanel::Update );
	pForm->addRow( tr( "Sides" ), m_pEdge );
	m_pSeed = spin( "mapTerrainSeed", 0, 999999, static_cast<int>( defaults.m_nSeed ) );
	auto *pShuffle = new QPushButton( tr( "New" ) );
	pShuffle->setObjectName( QStringLiteral( "mapTerrainNewSeed" ) );
	pShuffle->setToolTip( tr( "Another seed: the same kind of ground, shaped anew" ) );
	connect( pShuffle, &QPushButton::clicked, this, [ this ] { m_pSeed->setValue( static_cast<int>( QRandomGenerator::global()->bounded( 1000000u ) ) ); } );
	auto *pSeedRow = new QHBoxLayout;
	pSeedRow->addWidget( m_pSeed, 1 );
	pSeedRow->addWidget( pShuffle );
	pForm->addRow( tr( "Seed" ), pSeedRow );
	m_pTileSize = number( "mapTerrainTileSize", 64, 4096, defaults.m_flTileSize, 0 );
	m_pTileSize->setToolTip( tr( "Each displacement's side, about: the box is split evenly" ) );
	pForm->addRow( tr( "Tile size" ), m_pTileSize );
	m_pPower = new QComboBox;
	m_pPower->setObjectName( QStringLiteral( "mapTerrainPower" ) );
	for ( int nPower = 2; nPower <= 4; nPower++ )
		m_pPower->addItem( tr( "%1 (%2 x %2 points)" ).arg( nPower ).arg( ( 1 << nPower ) + 1 ), nPower );
	m_pPower->setCurrentIndex( defaults.m_nPower - 2 );
	m_pPower->setItemData( 2, tr( "A physics object rolling onto a power 4 displacement can crash the game" ), Qt::ToolTipRole );
	m_pPower->setToolTip( tr( "Each displacement's points along a side. Power 4 is finest, but a physics object rolling onto it can crash the game; Suggest never picks it" ) );
	connect( m_pPower, &QComboBox::currentIndexChanged, this, &CMapTerrainPanel::Update );
	pForm->addRow( tr( "Power" ), m_pPower );
	m_pFeatureSize = number( "mapTerrainFeatureSize", 64, 65536, defaults.m_flFeatureSize, 0 );
	m_pFeatureSize->setToolTip( tr( "How far apart the biggest hills or crests are" ) );
	pForm->addRow( tr( "Feature size" ), m_pFeatureSize );
	m_pOctaves = spin( "mapTerrainOctaves", 1, 8, defaults.m_nOctaves );
	m_pOctaves->setToolTip( tr( "Layers of finer detail over the biggest shapes" ) );
	pForm->addRow( tr( "Detail layers" ), m_pOctaves );
	m_pRoughness = number( "mapTerrainRoughness", 0.05, 0.95, defaults.m_flRoughness, 2 );
	m_pRoughness->setSingleStep( 0.05 );
	m_pRoughness->setToolTip( tr( "How strong each finer layer is: low is smooth, high is craggy" ) );
	pForm->addRow( tr( "Roughness" ), m_pRoughness );
	// The landform's own numbers, under its name.
	m_pOptionsHost = new QWidget;
	m_pOptionsHost->setObjectName( QStringLiteral( "mapTerrainOptions" ) );
	auto *pOptionsLayout = new QVBoxLayout( m_pOptionsHost );
	pOptionsLayout->setContentsMargins( 0, 4, 0, 4 );
	pForm->addRow( m_pOptionsHost );
	// A cave's own layout, as a particle system's control points: where the tunnels go, how
	// wide and high they are there, and which point each joins.
	m_pPointsHost = new QWidget;
	m_pPointsHost->setObjectName( QStringLiteral( "mapTerrainControlPointsHost" ) );
	auto *pPointsLayout = new QVBoxLayout( m_pPointsHost );
	pPointsLayout->setContentsMargins( 0, 0, 0, 4 );
	auto *pPointsTitle = new QLabel( tr( "Control points" ) );
	pPointsTitle->setToolTip( tr( "The landform laid through points of your own instead of the seed's (a cave's tunnels, the gorges, a river's or a ridge's course), each path of them a curve as the spline tool draws one. Lay them out with the spline tool; with none, the seed lays the landform out" ) );
	auto *pPointsTitleRow = new QHBoxLayout;
	pPointsTitleRow->addWidget( pPointsTitle, 1 );
	m_pSplineButton = new QPushButton( tr( "Lay Out with the Spline Tool" ) );
	m_pSplineButton->setObjectName( QStringLiteral( "mapTerrainSplineTool" ) );
	m_pSplineButton->setToolTip( tr( "The spline tool on these points: click to place a point joined to the picked one (pick a point partway along a path to branch off it), drag points and their handles, insert on a curve, Shift to pick several, G/R/E to move, turn or scale them, a picked point's diamonds for its width (and a cave's height), Ctrl+click to join the picked point to another (loops too), the Node fields for a point's role and its own settings. Enter makes the terrain; Escape comes back to the block tool" ) );
	connect( m_pSplineButton, &QPushButton::clicked, this, &CMapTerrainPanel::SplineToolRequested );
	pPointsTitleRow->addWidget( m_pSplineButton );
	pPointsLayout->addLayout( pPointsTitleRow );
	m_pPoints = new QTableWidget( 0, 7 );
	m_pPoints->setObjectName( QStringLiteral( "mapTerrainControlPoints" ) );
	m_pPoints->setHorizontalHeaderLabels( { tr( "X" ), tr( "Y" ), tr( "Floor" ), tr( "Width" ), tr( "Height" ), tr( "Joins" ), tr( "Role" ) } );
	const QStringList headerTips{ tr( "Across the map" ), tr( "Along the map" ), tr( "The floor's height there" ), tr( "A chamber this wide; 0 for a bend in the tunnels through it" ),
		tr( "The hollow's height there; 0 for the tunnels' own" ),
		tr( "The points it joins, by number (\"2, 5\"): the first as a control point's parent, the rest as joins of their own, which may close loops; empty for none (a path of its own). Ctrl+click in the spline tool joins and parts them" ),
		tr( "What the point makes where it stands (a drop, a pool, a chamber...): set in the spline tool's Node fields" ) };
	for ( int nColumn = 0; nColumn < headerTips.size(); nColumn++ )
		m_pPoints->horizontalHeaderItem( nColumn )->setToolTip( headerTips[ nColumn ] );
	m_pPoints->horizontalHeader()->setSectionResizeMode( QHeaderView::Stretch );
	m_pPoints->verticalHeader()->setSectionResizeMode( QHeaderView::ResizeToContents );
	m_pPoints->setSelectionBehavior( QAbstractItemView::SelectRows );
	m_pPoints->setSelectionMode( QAbstractItemView::ExtendedSelection );
	m_pPoints->setMinimumHeight( 120 );
	m_pPoints->setMaximumHeight( 180 );
	connect( m_pPoints, &QTableWidget::cellChanged, this, &CMapTerrainPanel::ReadControlPoint );
	connect( m_pPoints, &QTableWidget::itemSelectionChanged, this, &CMapTerrainPanel::Changed );
	pPointsLayout->addWidget( m_pPoints );
	auto *pPointButtons = new QHBoxLayout;
	const auto pointButton = [ & ]( const QString &szText, const char *pszName, const QString &szTip ) {
		auto *pButton = new QPushButton( szText );
		pButton->setObjectName( QString::fromLatin1( pszName ) );
		pButton->setToolTip( szTip );
		pPointButtons->addWidget( pButton );
		return pButton;
	};
	connect( pointButton( tr( "Add" ), "mapTerrainAddPoint", tr( "A point after the chosen one, joined to it; with none chosen, in the box's middle" ) ), &QPushButton::clicked, this, &CMapTerrainPanel::AddControlPoint );
	connect( pointButton( tr( "Remove" ), "mapTerrainRemovePoint", tr( "The chosen points taken out; the points joined to one join the one it joined" ) ), &QPushButton::clicked, this, [ this ] { RemoveControlPoints( GetChosenControlPoints() ); } );
	connect( pointButton( tr( "From seed" ), "mapTerrainPointsFromSeed", tr( "The seed's own layout as points, to move from there" ) ), &QPushButton::clicked, this, [ this ] {
		vt::map::TerrainParams_t params = GetParams();
		params.m_ControlPoints.clear();
		SetControlPoints( vt::map::TerrainControlPointsFor( params, GetBox() ) );
	} );
	connect( pointButton( tr( "Clear" ), "mapTerrainClearPoints", tr( "No points: the seed lays the landform out again" ) ), &QPushButton::clicked, this, [ this ] { SetControlPoints( {} ); } );
	pPointsLayout->addLayout( pPointButtons );
	auto *pWindingRow = new QHBoxLayout;
	pWindingRow->addWidget( new QLabel( tr( "Winding" ) ) );
	m_pWinding = number( "mapTerrainWinding", 0.0, 2.0, defaults.m_flControlWinding, 2 );
	m_pWinding->setSingleStep( 0.1 );
	m_pWinding->setToolTip( tr( "How far the tunnels between points wander off the straight, next to the seed's: 0 runs them straight" ) );
	pWindingRow->addWidget( m_pWinding, 1 );
	pPointsLayout->addLayout( pWindingRow );
	pForm->addRow( m_pPointsHost );
	m_pOpenEnds = new QCheckBox( tr( "Open at both ends" ) );
	m_pOpenEnds->setObjectName( QStringLiteral( "mapTerrainOpenEnds" ) );
	m_pOpenEnds->setToolTip( tr( "A tunnel (or a gorge) runs out of the box at the ends of its longer side, to meet the rest of the map; unchecked, it closes before them" ) );
	m_pOpenEnds->setChecked( defaults.m_bOpenEnds );
	connect( m_pOpenEnds, &QCheckBox::toggled, this, &CMapTerrainPanel::Update );
	pForm->addRow( m_pOpenEnds );
	m_pCaveWalls = new QCheckBox( tr( "Walls round it" ) );
	m_pCaveWalls->setObjectName( QStringLiteral( "mapTerrainCaveWalls" ) );
	m_pCaveWalls->setToolTip( tr( "The box closed on all four sides but for the tunnel's openings, the walls meeting the floor's and ceiling's edges" ) );
	m_pCaveWalls->setChecked( defaults.m_bCaveWalls );
	connect( m_pCaveWalls, &QCheckBox::toggled, this, &CMapTerrainPanel::Update );
	pForm->addRow( m_pCaveWalls );
	m_pSlopeAlpha = new QCheckBox( tr( "Paint steep ground with the second texture" ) );
	m_pSlopeAlpha->setObjectName( QStringLiteral( "mapTerrainSlopeAlpha" ) );
	m_pSlopeAlpha->setToolTip( tr( "Alpha 255 on slopes past about 35 degrees, for blend materials (WorldVertexTransition)" ) );
	m_pSlopeAlpha->setChecked( defaults.m_bSlopeAlpha );
	connect( m_pSlopeAlpha, &QCheckBox::toggled, this, &CMapTerrainPanel::Update );
	pForm->addRow( m_pSlopeAlpha );
	m_pEvenTexture = new QCheckBox( tr( "Even out textures on steep ground" ) );
	m_pEvenTexture->setObjectName( QStringLiteral( "mapTerrainEvenTexture" ) );
	m_pEvenTexture->setToolTip( tr( "Points drawn from flat ground onto slopes, so cliffs and gorge walls get texture of their own rather than one stretched band" ) );
	m_pEvenTexture->setChecked( defaults.m_bEvenTexture );
	connect( m_pEvenTexture, &QCheckBox::toggled, this, &CMapTerrainPanel::Update );
	pForm->addRow( m_pEvenTexture );

	// A terrain kept in the map, taken up to be made again in place.
	m_pEditingHost = new QWidget;
	m_pEditingHost->setObjectName( QStringLiteral( "mapTerrainEditing" ) );
	auto *pEditingRow = new QHBoxLayout( m_pEditingHost );
	pEditingRow->setContentsMargins( 0, 0, 0, 0 );
	m_pEditingLabel = new QLabel;
	m_pEditingLabel->setWordWrap( true );
	pEditingRow->addWidget( m_pEditingLabel, 1 );
	auto *pStopEditing = new QPushButton( tr( "New Terrain" ) );
	pStopEditing->setObjectName( QStringLiteral( "mapTerrainStopEditing" ) );
	pStopEditing->setToolTip( tr( "Leave the terrain made as it is: Create makes a new one from these numbers" ) );
	connect( pStopEditing, &QPushButton::clicked, this, &CMapTerrainPanel::StopEditing );
	pEditingRow->addWidget( pStopEditing );
	m_pEditingHost->hide();
	pLayout->addWidget( m_pEditingHost );
	m_pPreview = new CTerrainPreview;
	pLayout->addWidget( m_pPreview, 1 );
	m_pSummary = new QLabel;
	m_pSummary->setObjectName( QStringLiteral( "mapTerrainSummary" ) );
	m_pSummary->setWordWrap( true );
	pLayout->addWidget( m_pSummary );
	m_pOk = new QPushButton( tr( "Create" ) );
	m_pOk->setObjectName( QStringLiteral( "mapTerrainCreate" ) );
	m_pOk->setToolTip( tr( "Add the displacements with the current texture, as one group" ) );
	pLayout->addWidget( m_pOk, 0, Qt::AlignHCenter );
	connect( m_pOk, &QPushButton::clicked, this, &CMapTerrainPanel::CreateRequested );
	connect( m_pKind, &QComboBox::currentIndexChanged, this, &CMapTerrainPanel::Update );
	for ( QAbstractSpinBox *pSpinBox : findChildren<QAbstractSpinBox *>() )
	{
		pSpinBox->setMinimumWidth( NUMBER_WIDTH );
		pSpinBox->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
	}
	// Verd (2026-12-09) kept having to choose the landform and type again in each new tab.
	RestoreSettings();
	Update();
}

namespace
{

constexpr QLatin1StringView TERRAIN_SETTINGS{ "map/terrain" };

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The fields as QSettings keeps them, by key under map/terrain: kinds and sides by
//          their names in a "vomit_terrain" block, which stay when the panel's names change.
//-----------------------------------------------------------------------------
QVariantMap CMapTerrainPanel::GetSettings() const
{
	// From the fields themselves: GetParams would look at the map around the box for its sides.
	QVariantMap settings;
	settings.insert( QStringLiteral( "kind" ), QString::fromLatin1( vt::map::TerrainKindKey( GetKind() ) ) );
	settings.insert( QStringLiteral( "edge" ), QString::fromLatin1( vt::map::TerrainEdgeKey( static_cast<vt::map::TerrainEdge_t>( m_pEdge->currentData().toInt() ) ) ) );
	settings.insert( QStringLiteral( "seed" ), m_pSeed->value() );
	settings.insert( QStringLiteral( "tileSize" ), m_pTileSize->value() );
	settings.insert( QStringLiteral( "power" ), m_pPower->currentData().toInt() );
	settings.insert( QStringLiteral( "featureSize" ), m_pFeatureSize->value() );
	settings.insert( QStringLiteral( "octaves" ), m_pOctaves->value() );
	settings.insert( QStringLiteral( "roughness" ), m_pRoughness->value() );
	settings.insert( QStringLiteral( "winding" ), m_pWinding->value() );
	settings.insert( QStringLiteral( "openEnds" ), m_pOpenEnds->isChecked() );
	settings.insert( QStringLiteral( "caveWalls" ), m_pCaveWalls->isChecked() );
	settings.insert( QStringLiteral( "slopeAlpha" ), m_pSlopeAlpha->isChecked() );
	settings.insert( QStringLiteral( "evenTexture" ), m_pEvenTexture->isChecked() );
	for ( const auto &[ nKind, values ] : m_OptionValues )
	{
		const QString szKind = QString::fromLatin1( vt::map::TerrainKindKey( nKind ) );
		for ( const auto &[ szKey, flValue ] : values )
			settings.insert( QStringLiteral( "options/%1/%2" ).arg( szKind, QString::fromStdString( szKey ) ), flValue );
	}
	return settings;
}

//-----------------------------------------------------------------------------
// Purpose: The fields as last left, without an update for each; what isn't kept, or names
//          nothing this version knows, keeps its default.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::RestoreSettings()
{
	QSettings settings;
	settings.beginGroup( TERRAIN_SETTINGS );
	{
		std::vector<std::unique_ptr<QSignalBlocker>> blockers;
		for ( QWidget *pField : std::initializer_list<QWidget *>{ m_pCategory, m_pKind, m_pEdge, m_pSeed, m_pTileSize, m_pPower, m_pFeatureSize, m_pOctaves, m_pRoughness, m_pWinding, m_pOpenEnds, m_pCaveWalls, m_pSlopeAlpha, m_pEvenTexture } )
			blockers.push_back( std::make_unique<QSignalBlocker>( pField ) );
		if ( const std::optional<vt::map::TerrainKind_t> nKind = vt::map::TerrainKindFromKey( settings.value( QStringLiteral( "kind" ) ).toString().toStdString() ) )
		{
			const vt::map::TerrainCategory_t nCategory = vt::map::TerrainKindInfo( *nKind ).m_nCategory;
			m_pCategory->setCurrentIndex( std::max( 0, m_pCategory->findData( static_cast<int>( nCategory ) ) ) );
			FillKinds( nCategory, *nKind );
		}
		if ( const std::optional<vt::map::TerrainEdge_t> nEdge = vt::map::TerrainEdgeFromKey( settings.value( QStringLiteral( "edge" ) ).toString().toStdString() ) )
			m_pEdge->setCurrentIndex( std::max( 0, m_pEdge->findData( static_cast<int>( *nEdge ) ) ) );
		const auto number = [ &settings ]( const char *pszKey ) -> std::optional<double> {
			bool bOk = false;
			const double fl = settings.value( QLatin1StringView( pszKey ) ).toDouble( &bOk );
			return bOk && std::isfinite( fl ) ? std::optional<double>( fl ) : std::nullopt;
		};
		const auto check = [ &settings ]( const char *pszKey, QCheckBox *pCheck ) {
			if ( settings.contains( QLatin1StringView( pszKey ) ) )
				pCheck->setChecked( settings.value( QLatin1StringView( pszKey ) ).toBool() );
		};
		if ( const auto fl = number( "seed" ) )
			m_pSeed->setValue( static_cast<int>( *fl ) );
		if ( const auto fl = number( "tileSize" ) )
			m_pTileSize->setValue( *fl );
		if ( const auto fl = number( "power" ) )
			m_pPower->setCurrentIndex( std::max( 0, m_pPower->findData( static_cast<int>( *fl ) ) ) );
		if ( const auto fl = number( "featureSize" ) )
			m_pFeatureSize->setValue( *fl );
		if ( const auto fl = number( "octaves" ) )
			m_pOctaves->setValue( static_cast<int>( *fl ) );
		if ( const auto fl = number( "roughness" ) )
			m_pRoughness->setValue( *fl );
		if ( const auto fl = number( "winding" ) )
			m_pWinding->setValue( *fl );
		check( "openEnds", m_pOpenEnds );
		check( "caveWalls", m_pCaveWalls );
		check( "slopeAlpha", m_pSlopeAlpha );
		check( "evenTexture", m_pEvenTexture );
	}
	settings.beginGroup( QStringLiteral( "options" ) );
	for ( const QString &szKind : settings.childGroups() )
	{
		const std::optional<vt::map::TerrainKind_t> nKind = vt::map::TerrainKindFromKey( szKind.toStdString() );
		if ( !nKind )
			continue;
		settings.beginGroup( szKind );
		for ( const QString &szKey : settings.childKeys() )
		{
			const vt::map::TerrainOption_t *pOption = vt::map::TerrainKindInfo( *nKind ).FindOption( szKey.toStdString() );
			bool bOk = false;
			const double flValue = settings.value( szKey ).toDouble( &bOk );
			if ( pOption && bOk && std::isfinite( flValue ) )
				m_OptionValues[ *nKind ][ szKey.toStdString() ] = std::clamp( flValue, pOption->m_flMin, pOption->m_flMax );
		}
		settings.endGroup();
	}
	settings.endGroup();
	settings.endGroup();
	m_nOptionsKind.reset();
	m_SavedSettings = GetSettings();
}

//-----------------------------------------------------------------------------
// Purpose: All of it written when anything changed, so the panel changed last is what a new
//          one starts from (not a mix of two tabs').
//-----------------------------------------------------------------------------
void CMapTerrainPanel::SaveSettings()
{
	QVariantMap current = GetSettings();
	if ( current == m_SavedSettings )
		return;
	QSettings settings;
	settings.beginGroup( TERRAIN_SETTINGS );
	for ( auto it = current.cbegin(); it != current.cend(); ++it )
		settings.setValue( it.key(), it.value() );
	settings.endGroup();
	m_SavedSettings = std::move( current );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ImportHeightmap()
{
	const QString szPath = AskOpenFile( this, tr( "Import Height Map" ), m_szHeightmap, tr( "Height maps (*.png *.tga *.bmp *.psd *.jpg *.jpeg *.gif *.pgm *.r16 *.raw);;All files (*)" ) );
	if ( !szPath.isEmpty() )
		LoadHeightmap( szPath, true );
}

//-----------------------------------------------------------------------------
// Purpose: The guess takes a second or two (the references for a box's size, a canyon
//          system's networks most of it), so it runs on a thread and the picture shows as the
//          ground meanwhile.
//-----------------------------------------------------------------------------
bool CMapTerrainPanel::LoadHeightmap( const QString &szPath, bool bGuess )
{
	std::string szError;
	std::optional<vt::map::Heightmap_t> map = vt::map::ReadHeightmapFile( szPath.toStdString(), &szError );
	if ( !map )
	{
		m_pAdvice->setText( tr( "%1 couldn't be read as a height map: %2." ).arg( QFileInfo( szPath ).fileName(), QString::fromStdString( szError ) ) );
		m_pAdvice->show();
		return false;
	}
	m_pHeightmap = std::make_shared<const vt::map::Heightmap_t>( std::move( *map ) );
	m_szHeightmap = szPath;
	{
		const QSignalBlocker blocker( m_pUseHeightmap );
		m_pUseHeightmap->setText( tr( "Ground from %1 (%2 × %3, %4-bit)" ).arg( QFileInfo( szPath ).fileName() ).arg( m_pHeightmap->m_nSourceWidth ).arg( m_pHeightmap->m_nSourceHeight ).arg( m_pHeightmap->m_nBits ) );
		m_pUseHeightmap->setChecked( true );
		m_pUseHeightmap->show();
	}
	if ( bGuess )
	{
		const int nGuess = ++m_nGuess;
		m_bGuessing = true;
		m_pAdvice->setText( tr( "Reading the landform from the picture…" ) );
		m_pAdvice->show();
		QThreadPool::globalInstance()->start( [ pMap = m_pHeightmap, box = GetBox(), params = GetParams(), pPanel = QPointer<CMapTerrainPanel>( this ), nGuess ] {
			vt::map::TerrainGuess_t guess = vt::map::GuessTerrain( *pMap, box, params );
			QMetaObject::invokeMethod( qApp, [ pPanel, nGuess, guess = std::move( guess ) ] {
				if ( !pPanel || pPanel->m_nGuess != nGuess )
					return;
				pPanel->m_bGuessing = false;
				pPanel->ApplyGuess( guess );
			} );
		} );
	}
	Update();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The landform, feature size and roughness the guess gave, and why, under the
//          buttons; the picture stays the ground until unchecked.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ApplyGuess( const vt::map::TerrainGuess_t &guess )
{
	{
		std::vector<std::unique_ptr<QSignalBlocker>> blockers;
		for ( QWidget *pField : std::initializer_list<QWidget *>{ m_pCategory, m_pKind, m_pFeatureSize, m_pRoughness } )
			blockers.push_back( std::make_unique<QSignalBlocker>( pField ) );
		const vt::map::TerrainCategory_t nCategory = vt::map::TerrainKindInfo( guess.m_nKind ).m_nCategory;
		m_pCategory->setCurrentIndex( std::max( 0, m_pCategory->findData( static_cast<int>( nCategory ) ) ) );
		FillKinds( nCategory, guess.m_nKind );
		m_pFeatureSize->setValue( guess.m_flFeatureSize );
		m_pRoughness->setValue( guess.m_flRoughness );
	}
	m_nOptionsKind.reset();
	Update();
	m_pAdvice->setText( QString::fromStdString( guess.m_szWhy ) );
	m_pAdvice->show();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::Box_t CMapTerrainPanel::GetBox() const
{
	vt::map::Box_t box;
	for ( std::size_t a = 0; a < 3; a++ )
	{
		box.m_Mins[ a ] = std::min( m_Mins[ a ]->value(), m_Maxs[ a ]->value() );
		box.m_Maxs[ a ] = std::max( m_Mins[ a ]->value(), m_Maxs[ a ]->value() );
	}
	return box;
}

//-----------------------------------------------------------------------------
// Purpose: The block tool's box (or the selection's), when the panel is called up.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::SetBox( const vt::map::Box_t &box )
{
	const vt::map::Box_t old = GetBox();
	if ( box == old )
		return;
	// The box moved whole: its control points go with it.
	if ( !m_ControlPoints.empty() && vt::map::Length( vt::map::Subtract( box.GetSize(), old.GetSize() ) ) < 0.5 )
	{
		const vt::map::Point_t delta = vt::map::Subtract( box.m_Mins, old.m_Mins );
		for ( vt::map::TerrainControlPoint_t &point : m_ControlPoints )
			point.m_Position = vt::map::Add( point.m_Position, delta );
		FillControlPoints();
	}
	// Advice was for the box it was given for.
	m_pAdvice->hide();
	for ( std::size_t a = 0; a < 3; a++ )
	{
		const QSignalBlocker blockMin( m_Mins[ a ] );
		const QSignalBlocker blockMax( m_Maxs[ a ] );
		m_Mins[ a ]->setValue( box.m_Mins[ a ] );
		m_Maxs[ a ]->setValue( box.m_Maxs[ a ] );
	}
	Update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::TerrainParams_t CMapTerrainPanel::GetParams() const
{
	vt::map::TerrainParams_t params;
	params.m_nKind = static_cast<vt::map::TerrainKind_t>( m_pKind->currentData().toInt() );
	params.m_nEdge = static_cast<vt::map::TerrainEdge_t>( m_pEdge->currentData().toInt() );
	params.m_nSeed = static_cast<std::uint32_t>( m_pSeed->value() );
	params.m_flTileSize = m_pTileSize->value();
	params.m_nPower = m_pPower->currentData().toInt();
	params.m_flFeatureSize = m_pFeatureSize->value();
	params.m_nOctaves = m_pOctaves->value();
	params.m_flRoughness = m_pRoughness->value();
	for ( const vt::map::TerrainOption_t &option : vt::map::TerrainKindInfo( params.m_nKind ).m_Options )
	{
		const double flValue = OptionValue( params.m_nKind, option );
		const std::string_view szKey = option.m_pszKey;
		if ( szKey == "width" )
			params.m_flWidth = flValue;
		else if ( szKey == "levels" )
			params.m_nTerraces = static_cast<int>( std::lround( flValue ) );
		else
			params.m_Options.emplace( szKey, flValue );
	}
	params.m_bSlopeAlpha = m_pSlopeAlpha->isChecked();
	params.m_bOpenEnds = m_pOpenEnds->isChecked();
	params.m_bCaveWalls = m_pCaveWalls->isChecked();
	params.m_bEvenTexture = m_pEvenTexture->isChecked();
	if ( vt::map::TerrainControlFor( params.m_nKind ) != vt::map::TerrainControl_t::TERRAIN_CONTROL_NONE )
		params.m_ControlPoints = m_ControlPoints;
	params.m_flControlWinding = m_pWinding->value();
	if ( params.m_nEdge == vt::map::TerrainEdge_t::TERRAIN_EDGE_MEET )
		params.m_Site = SiteFor( GetBox() );
	if ( m_pHeightmap && m_pUseHeightmap->isChecked() )
	{
		params.m_pHeightmap = m_pHeightmap;
		params.m_szHeightmap = m_szHeightmap.toStdString();
	}
	return params;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::TerrainKind_t CMapTerrainPanel::GetKind() const
{
	return static_cast<vt::map::TerrainKind_t>( m_pKind->currentData().toInt() );
}

//-----------------------------------------------------------------------------
// Purpose: Looked at once per box, until the map changes.
//-----------------------------------------------------------------------------
const vt::map::TerrainSite_t &CMapTerrainPanel::SiteFor( const vt::map::Box_t &box ) const
{
	if ( m_SiteBox != box )
	{
		m_SiteBox = box;
		std::optional<vt::map::TerrainSite_t> site = m_pfnSite ? m_pfnSite( box ) : std::nullopt;
		m_Site = site ? std::move( *site ) : vt::map::TerrainSite_t{};
	}
	return m_Site;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ForgetSite()
{
	m_SiteBox.reset();
	if ( m_pEdge->currentData().toInt() == static_cast<int>( vt::map::TerrainEdge_t::TERRAIN_EDGE_MEET ) )
		Update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::FillKinds( vt::map::TerrainCategory_t nCategory, vt::map::TerrainKind_t nKind )
{
	const QSignalBlocker blocker( m_pKind );
	m_pKind->clear();
	for ( const vt::map::TerrainKindInfo_t &info : vt::map::TerrainKinds() )
	{
		if ( info.m_nCategory != nCategory )
			continue;
		m_pKind->addItem( QCoreApplication::translate( "vt::map::Terrain", info.m_pszName ), static_cast<int>( info.m_nKind ) );
		m_pKind->setItemData( m_pKind->count() - 1, QCoreApplication::translate( "vt::map::Terrain", info.m_pszDescription ), Qt::ToolTipRole );
	}
	m_pKind->setCurrentIndex( std::max( 0, m_pKind->findData( static_cast<int>( nKind ) ) ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double CMapTerrainPanel::OptionValue( vt::map::TerrainKind_t nKind, const vt::map::TerrainOption_t &option ) const
{
	if ( const auto kind = m_OptionValues.find( nKind ); kind != m_OptionValues.end() )
	{
		if ( const auto found = kind->second.find( std::string_view( option.m_pszKey ) ); found != kind->second.end() )
			return std::clamp( found->second, option.m_flMin, option.m_flMax );
	}
	return option.m_flDefault;
}

//-----------------------------------------------------------------------------
// Purpose: A field for each of the landform's options: shares as percentages, lengths in
//          units, switches as check boxes. Each landform keeps its own values, so going back
//          to one finds what was typed for it.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::BuildOptions()
{
	const auto nKind = static_cast<vt::map::TerrainKind_t>( m_pKind->currentData().toInt() );
	if ( m_nOptionsKind == nKind )
		return;
	m_nOptionsKind = nKind;
	delete m_pOptions;
	m_pOptions = new QWidget;
	auto *pLayout = new QVBoxLayout( m_pOptions );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->setSpacing( 4 );
	const vt::map::TerrainKindInfo_t &info = vt::map::TerrainKindInfo( nKind );
	auto *pTitle = new QLabel( tr( "%1's shape" ).arg( QCoreApplication::translate( "vt::map::Terrain", info.m_pszName ) ) );
	pTitle->setObjectName( QStringLiteral( "mapTerrainOptionsTitle" ) );
	QFont font = pTitle->font();
	font.setBold( true );
	pTitle->setFont( font );
	pLayout->addWidget( pTitle );
	auto *pGrid = new CFieldGrid;
	pLayout->addLayout( pGrid );
	for ( const vt::map::TerrainOption_t &option : info.m_Options )
	{
		const std::string szKey = option.m_pszKey;
		const QString szName = QCoreApplication::translate( "vt::map::Terrain", option.m_pszName );
		const QString szTip = QCoreApplication::translate( "vt::map::Terrain", option.m_pszDescription );
		const QString szObject = szKey == "width" ? QStringLiteral( "mapTerrainWidth" )
			: szKey == "levels"                   ? QStringLiteral( "mapTerrainTerraces" )
												  : QStringLiteral( "mapTerrainOption_%1" ).arg( QString::fromStdString( szKey ) );
		const double flValue = OptionValue( nKind, option );
		const auto store = [ this, nKind, szKey ]( double fl ) {
			m_OptionValues[ nKind ][ szKey ] = fl;
			Update();
		};
		QWidget *pField = nullptr;
		switch ( option.m_nKind )
		{
			case vt::map::TerrainOptionKind_t::TERRAIN_OPTION_CHECK:
			{
				auto *pCheck = new QCheckBox( szName );
				pCheck->setChecked( flValue > 0.5 );
				connect( pCheck, &QCheckBox::toggled, this, [ store ]( bool bOn ) { store( bOn ? 1.0 : 0.0 ); } );
				pGrid->AddWide( pCheck );
				pField = pCheck;
				break;
			}
			case vt::map::TerrainOptionKind_t::TERRAIN_OPTION_COUNT:
			{
				auto *pSpin = new QSpinBox;
				pSpin->setRange( static_cast<int>( option.m_flMin ), static_cast<int>( option.m_flMax ) );
				pSpin->setValue( static_cast<int>( std::lround( flValue ) ) );
				connect( pSpin, &QSpinBox::valueChanged, this, [ store ]( int n ) { store( n ); } );
				pGrid->AddField( szName, pSpin );
				pField = pSpin;
				break;
			}
			default:
			{
				auto *pSpin = new QDoubleSpinBox;
				double flScale = 1.0;
				if ( option.m_nKind == vt::map::TerrainOptionKind_t::TERRAIN_OPTION_SHARE )
				{
					// Small shares (a crevasse's depth) want a tenth of a percent.
					flScale = 100.0;
					pSpin->setDecimals( option.m_flMax <= 0.2 ? 1 : 0 );
					pSpin->setSingleStep( option.m_flMax <= 0.2 ? 0.5 : 1.0 );
					pSpin->setSuffix( QStringLiteral( " %" ) );
				}
				else if ( option.m_nKind == vt::map::TerrainOptionKind_t::TERRAIN_OPTION_UNITS )
				{
					pSpin->setDecimals( 0 );
					pSpin->setSingleStep( 16.0 );
				}
				else
				{
					pSpin->setDecimals( 2 );
					pSpin->setSingleStep( 0.1 );
				}
				pSpin->setRange( option.m_flMin * flScale, option.m_flMax * flScale );
				pSpin->setValue( flValue * flScale );
				connect( pSpin, &QDoubleSpinBox::valueChanged, this, [ store, flScale ]( double fl ) { store( fl / flScale ); } );
				pGrid->AddField( szName, pSpin );
				pField = pSpin;
				break;
			}
		}
		pField->setObjectName( szObject );
		pField->setToolTip( szTip );
		if ( auto *pSpin = qobject_cast<QAbstractSpinBox *>( pField ) )
		{
			pSpin->setMinimumWidth( NUMBER_WIDTH );
			pSpin->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
		}
	}
	m_pOptionsHost->layout()->addWidget( m_pOptions );
	// A layout shows what it is given only at the next turn of the event loop.
	m_pOptions->show();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::SelectKind( vt::map::TerrainKind_t nKind )
{
	const vt::map::TerrainCategory_t nCategory = vt::map::TerrainKindInfo( nKind ).m_nCategory;
	{
		const QSignalBlocker blocker( m_pCategory );
		m_pCategory->setCurrentIndex( std::max( 0, m_pCategory->findData( static_cast<int>( nCategory ) ) ) );
	}
	FillKinds( nCategory, nKind );
	Update();
}

//-----------------------------------------------------------------------------
// Purpose: Every field set at once, then one update; the box is kept.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ApplySuggestion( const vt::map::TerrainSuggestion_t &suggestion )
{
	const vt::map::TerrainParams_t &params = suggestion.m_Params;
	{
		std::vector<std::unique_ptr<QSignalBlocker>> blockers;
		for ( QWidget *pField : std::initializer_list<QWidget *>{ m_pCategory, m_pKind, m_pEdge, m_pTileSize, m_pPower, m_pFeatureSize, m_pOctaves, m_pRoughness } )
			blockers.push_back( std::make_unique<QSignalBlocker>( pField ) );
		const vt::map::TerrainCategory_t nCategory = vt::map::TerrainKindInfo( params.m_nKind ).m_nCategory;
		m_pCategory->setCurrentIndex( std::max( 0, m_pCategory->findData( static_cast<int>( nCategory ) ) ) );
		FillKinds( nCategory, params.m_nKind );
		m_pEdge->setCurrentIndex( std::max( 0, m_pEdge->findData( static_cast<int>( params.m_nEdge ) ) ) );
		m_pTileSize->setValue( params.m_flTileSize );
		m_pPower->setCurrentIndex( std::max( 0, m_pPower->findData( params.m_nPower ) ) );
		m_pFeatureSize->setValue( params.m_flFeatureSize );
		m_pOctaves->setValue( params.m_nOctaves );
		m_pRoughness->setValue( params.m_flRoughness );
	}
	auto &values = m_OptionValues[ params.m_nKind ];
	for ( const vt::map::TerrainOption_t &option : vt::map::TerrainKindInfo( params.m_nKind ).m_Options )
	{
		const std::string_view szKey = option.m_pszKey;
		if ( szKey == "width" )
			values[ option.m_pszKey ] = params.m_flWidth;
		else if ( szKey == "levels" )
			values[ option.m_pszKey ] = params.m_nTerraces;
		else if ( const auto found = params.m_Options.find( szKey ); found != params.m_Options.end() )
			values[ option.m_pszKey ] = found->second;
	}
	m_nOptionsKind.reset();
	m_SiteBox = GetBox();
	m_Site = params.m_Site;
	Update();
	m_pAdvice->setText( QString::fromStdString( suggestion.m_szWhy ) );
	m_pAdvice->show();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapTerrainPanel::IsPreviewing() const
{
	return m_pShowInViews->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::SetControlPoints( std::vector<vt::map::TerrainControlPoint_t> points )
{
	m_ControlPoints = std::move( points );
	FillControlPoints();
	Update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapTerrainPanel::GetCurrentControlPoint() const
{
	const int nRow = m_pPoints->currentRow();
	if ( nRow >= 0 && IsControlPointChosen( nRow ) )
		return nRow;
	const std::vector<int> chosen = GetChosenControlPoints();
	return chosen.empty() ? -1 : chosen.front();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::SetCurrentControlPoint( int nPoint )
{
	ChooseControlPoint( nPoint, false );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<int> CMapTerrainPanel::GetChosenControlPoints() const
{
	std::vector<int> chosen;
	for ( const QModelIndex &index : m_pPoints->selectionModel()->selectedRows() )
		chosen.push_back( index.row() );
	std::ranges::sort( chosen );
	return chosen;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapTerrainPanel::IsControlPointChosen( int nPoint ) const
{
	return nPoint >= 0 && nPoint < m_pPoints->rowCount() && m_pPoints->selectionModel()->isRowSelected( nPoint, {} );
}

//-----------------------------------------------------------------------------
// Purpose: The list's selection is the choice, so the views and the list agree.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ChooseControlPoint( int nPoint, bool bToggle )
{
	QItemSelectionModel *pSelection = m_pPoints->selectionModel();
	if ( nPoint < 0 || nPoint >= m_pPoints->rowCount() )
	{
		if ( !bToggle )
			m_pPoints->clearSelection();
		return;
	}
	const QModelIndex index = m_pPoints->model()->index( nPoint, 0 );
	if ( !bToggle )
		pSelection->setCurrentIndex( index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows );
	else if ( IsControlPointChosen( nPoint ) )
		pSelection->select( index, QItemSelectionModel::Deselect | QItemSelectionModel::Rows );
	else
		pSelection->setCurrentIndex( index, QItemSelectionModel::Select | QItemSelectionModel::Rows );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ChooseControlPoints( const std::vector<int> &points )
{
	QItemSelection selection;
	for ( const int nPoint : points )
		if ( nPoint >= 0 && nPoint < m_pPoints->rowCount() )
			selection.select( m_pPoints->model()->index( nPoint, 0 ), m_pPoints->model()->index( nPoint, m_pPoints->columnCount() - 1 ) );
	m_pPoints->selectionModel()->select( selection, QItemSelectionModel::ClearAndSelect );
}

//-----------------------------------------------------------------------------
// Purpose: A step on is the landform's width and a half along the box's longer side, turned
//          back at its end; the new point takes the current one's height.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::AddControlPoint()
{
	const vt::map::Box_t box = GetBox();
	const vt::map::TerrainParams_t params = GetParams();
	const int nFrom = GetCurrentControlPoint() >= 0 ? GetCurrentControlPoint() : static_cast<int>( m_ControlPoints.size() ) - 1;
	if ( nFrom < 0 )
	{
		AddControlPointAt( ( box.m_Mins[ 0 ] + box.m_Maxs[ 0 ] ) * 0.5, ( box.m_Mins[ 1 ] + box.m_Maxs[ 1 ] ) * 0.5 );
		return;
	}
	const vt::map::TerrainControlPoint_t &from = m_ControlPoints[ static_cast<std::size_t>( nFrom ) ];
	const std::size_t nAlong = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ] >= box.m_Maxs[ 1 ] - box.m_Mins[ 1 ] ? 0 : 1;
	const double flStep = std::max( params.m_flWidth * 1.5, 64.0 );
	vt::map::Point_t at = from.m_Position;
	at[ nAlong ] += at[ nAlong ] + flStep <= box.m_Maxs[ nAlong ] ? flStep : -flStep;
	AddControlPointAt( at[ 0 ], at[ 1 ], at[ 2 ] );
}

//-----------------------------------------------------------------------------
// Purpose: Joined to the current point, if any; at the height given, else the current
//          point's in a network (a cave's floor, a gorge's bed), else the ground's there.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::AddControlPointAt( double x, double y, std::optional<double> z )
{
	const int nFrom = GetCurrentControlPoint();
	vt::map::TerrainControlPoint_t point;
	point.m_nParent = nFrom;
	if ( !z && nFrom >= 0 && vt::map::TerrainControlFor( GetKind() ) == vt::map::TerrainControl_t::TERRAIN_CONTROL_NETWORK )
		z = m_ControlPoints[ static_cast<std::size_t>( nFrom ) ].m_Position[ 2 ];
	point.m_Position = { x, y, z ? *z : DefaultControlHeight( x, y ) };
	m_ControlPoints.push_back( point );
	FillControlPoints();
	ChooseControlPoint( static_cast<int>( m_ControlPoints.size() ) - 1, false );
	Update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const std::vector<std::vector<vt::map::Point_t>> &CMapTerrainPanel::GetControlCurves() const
{
	const double flWidth = GetParams().m_flWidth;
	if ( m_ControlCurvesFor && m_ControlCurvesFor->first == m_ControlPoints && m_ControlCurvesFor->second == flWidth )
		return m_ControlCurves;
	m_ControlCurvesFor.emplace( m_ControlPoints, flWidth );
	m_ControlCurves.clear();
	for ( const vt::map::TerrainChain_t &chain : vt::map::TerrainControlChains( m_ControlPoints ) )
	{
		const vt::map::CSplineCurve curve( vt::map::TerrainChainSpline( m_ControlPoints, chain, flWidth ) );
		std::vector<vt::map::Point_t> &line = m_ControlCurves.emplace_back();
		for ( const vt::map::SplineFrame_t &frame : curve.Samples() )
			line.push_back( frame.m_Position );
	}
	return m_ControlCurves;
}

//-----------------------------------------------------------------------------
// Purpose: A cave's floor, a gorge's bed at the seed's, or the ground's height.
//-----------------------------------------------------------------------------
double CMapTerrainPanel::DefaultControlHeight( double x, double y ) const
{
	const vt::map::Box_t box = GetBox();
	vt::map::TerrainParams_t params = GetParams();
	if ( vt::map::IsCaveKind( params.m_nKind ) )
		return box.m_Mins[ 2 ] + params.m_flThickness;
	if ( params.m_nKind == vt::map::TerrainKind_t::TERRAIN_KIND_CANYONS )
		return box.m_Mins[ 2 ] + params.m_flThickness + 0.06 * ( box.m_Maxs[ 2 ] - box.m_Mins[ 2 ] - params.m_flThickness );
	return vt::map::TerrainHeight( params, box, x, y );
}

//-----------------------------------------------------------------------------
// Purpose: The numbers after each move down, and the joins with them; a point joined to one
//          taken out joins that one's parent (or the first of its line not taken out), and
//          its other joins to them go.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::RemoveControlPoints( std::vector<int> points )
{
	std::erase_if( points, [ this ]( int n ) { return n < 0 || n >= static_cast<int>( m_ControlPoints.size() ); } );
	if ( points.empty() )
		return;
	std::vector<std::size_t> removed;
	for ( const int n : points )
		removed.push_back( static_cast<std::size_t>( n ) );
	std::vector<vt::map::TerrainControlPoint_t> kept = m_ControlPoints;
	vt::map::RemoveTerrainControlPoints( kept, removed );
	const int nFirst = points.front();
	m_ControlPoints = std::move( kept );
	FillControlPoints();
	ChooseControlPoint( std::min( nFirst, static_cast<int>( m_ControlPoints.size() ) - 1 ), false );
	Update();
}

//-----------------------------------------------------------------------------
// Purpose: Numbered from 1, as the Joins column reads them; the choice kept.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::FillControlPoints()
{
	const std::vector<int> chosen = GetChosenControlPoints();
	const int nCurrent = m_pPoints->currentRow();
	const QSignalBlocker block( m_pPoints );
	const QSignalBlocker blockSelection( m_pPoints->selectionModel() );
	m_pPoints->setRowCount( static_cast<int>( m_ControlPoints.size() ) );
	for ( std::size_t n = 0; n < m_ControlPoints.size(); n++ )
	{
		const vt::map::TerrainControlPoint_t &point = m_ControlPoints[ n ];
		QStringList joins;
		if ( point.m_nParent >= 0 )
			joins << QString::number( point.m_nParent + 1 );
		for ( const int nLink : point.m_Links )
			joins << QString::number( nLink + 1 );
		const QStringList cells{ QString::number( std::lround( point.m_Position[ 0 ] ) ), QString::number( std::lround( point.m_Position[ 1 ] ) ), QString::number( std::lround( point.m_Position[ 2 ] ) ),
			QString::number( std::lround( point.m_flWidth ) ), QString::number( std::lround( point.m_flHeight ) ), joins.join( QStringLiteral( ", " ) ),
			point.m_nRole == vt::map::TerrainRole_t::TERRAIN_ROLE_NONE ? QString() : QCoreApplication::translate( "vt::map::Terrain", vt::map::TerrainRoleInfo( point.m_nRole ).m_pszName ) };
		for ( int nColumn = 0; nColumn < cells.size(); nColumn++ )
		{
			QTableWidgetItem *pItem = m_pPoints->item( static_cast<int>( n ), nColumn );
			if ( !pItem )
			{
				pItem = new QTableWidgetItem;
				m_pPoints->setItem( static_cast<int>( n ), nColumn, pItem );
			}
			if ( pItem->text() != cells[ nColumn ] )
				pItem->setText( cells[ nColumn ] );
			if ( nColumn == 6 )
				pItem->setFlags( pItem->flags() & ~Qt::ItemIsEditable );
		}
	}
	if ( nCurrent >= 0 && nCurrent < m_pPoints->rowCount() )
		m_pPoints->selectionModel()->setCurrentIndex( m_pPoints->model()->index( nCurrent, 0 ), QItemSelectionModel::NoUpdate );
	ChooseControlPoints( chosen );
}

//-----------------------------------------------------------------------------
// Purpose: Widths and heights can't go below nothing; a join must name another point.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::ReadControlPoint( int nRow, int nColumn )
{
	if ( nRow < 0 || nRow >= static_cast<int>( m_ControlPoints.size() ) )
		return;
	vt::map::TerrainControlPoint_t &point = m_ControlPoints[ static_cast<std::size_t>( nRow ) ];
	const QString szText = m_pPoints->item( nRow, nColumn ) ? m_pPoints->item( nRow, nColumn )->text().trimmed() : QString();
	bool bOk = false;
	const double flValue = szText.toDouble( &bOk );
	if ( nColumn < 3 && bOk )
		point.m_Position[ static_cast<std::size_t>( nColumn ) ] = flValue;
	else if ( nColumn == 3 && bOk )
		point.m_flWidth = std::max( flValue, 0.0 );
	else if ( nColumn == 4 && bOk )
		point.m_flHeight = std::max( flValue, 0.0 );
	else if ( nColumn == 5 )
	{
		// "2, 5": the first the parent, the others joins of their own; numbers that name no
		// other point are left out.
		std::vector<int> joins;
		for ( const QString &szNumber : szText.split( QRegularExpression( QStringLiteral( "[,;\\s]+" ) ), Qt::SkipEmptyParts ) )
		{
			const int nJoin = szNumber.toInt( &bOk ) - 1;
			if ( bOk && nJoin >= 0 && nJoin < static_cast<int>( m_ControlPoints.size() ) && nJoin != nRow && std::ranges::find( joins, nJoin ) == joins.end() )
				joins.push_back( nJoin );
		}
		point.m_nParent = joins.empty() ? -1 : joins.front();
		point.m_Links.assign( joins.begin() + ( joins.empty() ? 0 : 1 ), joins.end() );
	}
	FillControlPoints();
	Update();
}

//-----------------------------------------------------------------------------
// Purpose: Every field as the terrain was made; its points after its box, so they aren't
//          moved with it.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::EditTerrain( int nId, const vt::map::TerrainMade_t &made )
{
	const vt::map::TerrainParams_t &params = made.m_Params;
	{
		std::vector<std::unique_ptr<QSignalBlocker>> blockers;
		for ( QWidget *pField : std::initializer_list<QWidget *>{ m_pCategory, m_pKind, m_pEdge, m_pSeed, m_pTileSize, m_pPower, m_pFeatureSize, m_pOctaves, m_pRoughness, m_pWinding, m_pOpenEnds, m_pCaveWalls, m_pSlopeAlpha, m_pEvenTexture, m_pUseHeightmap } )
			blockers.push_back( std::make_unique<QSignalBlocker>( pField ) );
		const vt::map::TerrainCategory_t nCategory = vt::map::TerrainKindInfo( params.m_nKind ).m_nCategory;
		m_pCategory->setCurrentIndex( std::max( 0, m_pCategory->findData( static_cast<int>( nCategory ) ) ) );
		FillKinds( nCategory, params.m_nKind );
		m_pEdge->setCurrentIndex( std::max( 0, m_pEdge->findData( static_cast<int>( params.m_nEdge ) ) ) );
		m_pSeed->setValue( static_cast<int>( params.m_nSeed ) );
		m_pTileSize->setValue( params.m_flTileSize );
		m_pPower->setCurrentIndex( std::max( 0, m_pPower->findData( params.m_nPower ) ) );
		m_pFeatureSize->setValue( params.m_flFeatureSize );
		m_pOctaves->setValue( params.m_nOctaves );
		m_pRoughness->setValue( params.m_flRoughness );
		m_pWinding->setValue( params.m_flControlWinding );
		m_pOpenEnds->setChecked( params.m_bOpenEnds );
		m_pCaveWalls->setChecked( params.m_bCaveWalls );
		m_pSlopeAlpha->setChecked( params.m_bSlopeAlpha );
		m_pEvenTexture->setChecked( params.m_bEvenTexture );
	}
	auto &values = m_OptionValues[ params.m_nKind ];
	for ( const vt::map::TerrainOption_t &option : vt::map::TerrainKindInfo( params.m_nKind ).m_Options )
	{
		const std::string_view szKey = option.m_pszKey;
		if ( szKey == "width" )
			values[ option.m_pszKey ] = params.m_flWidth;
		else if ( szKey == "levels" )
			values[ option.m_pszKey ] = params.m_nTerraces;
		else if ( const auto found = params.m_Options.find( szKey ); found != params.m_Options.end() )
			values[ option.m_pszKey ] = found->second;
	}
	m_nOptionsKind.reset();
	m_ControlPoints.clear();
	SetBox( made.m_Box );
	m_ControlPoints = params.m_ControlPoints;
	FillControlPoints();
	// Its picture read again from where it was (the map keeps only the path), after the box,
	// whose change puts the advice away; without one, a picture loaded for another terrain is
	// left off.
	if ( params.m_szHeightmap.empty() || !LoadHeightmap( QString::fromStdString( params.m_szHeightmap ), false ) )
	{
		const QSignalBlocker blocker( m_pUseHeightmap );
		m_pUseHeightmap->setChecked( false );
	}
	MarkEditing( nId, made );
	Update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::MarkEditing( int nId, const vt::map::TerrainMade_t &made )
{
	m_nEditing = nId;
	m_Editing = made;
	m_pEditingLabel->setText( tr( "Editing terrain %1: Create (or Enter in the spline tool) makes it again in place." ).arg( nId ) );
	m_pEditingHost->show();
	m_pOk->setText( tr( "Make Again" ) );
	m_pOk->setToolTip( tr( "Make the terrain again in place: its old displacements replaced, one undo step" ) );
	emit Changed();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::StopEditing()
{
	if ( m_nEditing == 0 )
		return;
	m_nEditing = 0;
	m_Editing = {};
	m_pEditingHost->hide();
	m_pOk->setText( tr( "Create" ) );
	m_pOk->setToolTip( tr( "Add the displacements with the current texture, as one group" ) );
	emit Changed();
}

//-----------------------------------------------------------------------------
// Purpose: Folded away, the views stop drawing its ground.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::hideEvent( QHideEvent *pEvent )
{
	QWidget::hideEvent( pEvent );
	emit Changed();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::showEvent( QShowEvent *pEvent )
{
	QWidget::showEvent( pEvent );
	emit Changed();
	QTimer::singleShot( 0, this, [ this ] {
		for ( QAbstractSpinBox *pSpin : findChildren<QAbstractSpinBox *>() )
			pSpin->setMinimumWidth( NUMBER_WIDTH );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: Enter presses Create, once the box has taken its number.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::keyPressEvent( QKeyEvent *pEvent )
{
	const bool bEnter = ( pEvent->key() == Qt::Key_Return || pEvent->key() == Qt::Key_Enter ) && ( pEvent->modifiers() & ~Qt::KeypadModifier ) == Qt::NoModifier;
	if ( !bEnter )
	{
		QWidget::keyPressEvent( pEvent );
		return;
	}
	Update();
	if ( m_pOk->isEnabled() )
		m_pOk->click();
	pEvent->accept();
}

//-----------------------------------------------------------------------------
// Purpose: The fields the kind reads, the picture, and what Create would make or why not.
//-----------------------------------------------------------------------------
void CMapTerrainPanel::Update()
{
	if ( !m_pOk )
		return;
	BuildOptions();
	const vt::map::TerrainParams_t params = GetParams();
	const vt::map::Box_t box = GetBox();
	const bool bCave = vt::map::IsCaveKind( params.m_nKind );
	const vt::map::TerrainKindInfo_t &info = vt::map::TerrainKindInfo( params.m_nKind );
	m_pKind->setToolTip( QCoreApplication::translate( "vt::map::Terrain", info.m_pszDescription ) );
	CFieldGrid::SetFieldVisible( m_pEdge, !bCave );
	CFieldGrid::SetFieldVisible( m_pOpenEnds, info.m_bOpenEnds );
	CFieldGrid::SetFieldVisible( m_pCaveWalls, bCave );
	// Control points where the landform takes them; their columns as it reads them.
	const vt::map::TerrainControl_t nControl = vt::map::TerrainControlFor( params.m_nKind );
	CFieldGrid::SetFieldVisible( m_pPointsHost, nControl != vt::map::TerrainControl_t::TERRAIN_CONTROL_NONE );
	m_pPoints->horizontalHeaderItem( 2 )->setText( bCave ? tr( "Floor" ) : nControl == vt::map::TerrainControl_t::TERRAIN_CONTROL_NETWORK ? tr( "Bed" )
																																		  : tr( "Level" ) );
	m_pPoints->horizontalHeaderItem( 2 )->setToolTip( bCave ? tr( "The floor's height there" ) : nControl == vt::map::TerrainControl_t::TERRAIN_CONTROL_NETWORK ? tr( "The gorge's bed there" )
																																								: tr( "The course's height there (a river's bed, a ridge's crest): the ground round it is lifted or lowered to it" ) );
	m_pPoints->horizontalHeaderItem( 3 )->setToolTip( bCave ? tr( "A chamber this wide; 0 for a bend in the tunnels through it" ) : tr( "The landform this wide there; 0 for its own width" ) );
	m_pPoints->setColumnHidden( 4, !bCave );
	m_pWinding->setEnabled( nControl == vt::map::TerrainControl_t::TERRAIN_CONTROL_NETWORK );
	CFieldGrid::SetFieldVisible( m_pEvenTexture, !bCave );
	std::size_t nCount = 0;
	const std::string szProblem = vt::map::TerrainProblem( box, params, &nCount );
	m_pPreview->SetTerrain( params, box );
	QString szSummary = szProblem.empty() ? ( nCount == 1 ? tr( "1 displacement" ) : tr( "%1 displacements" ).arg( nCount ) ) : QString::fromStdString( szProblem );
	if ( szProblem.empty() && bCave )
	{
		// A player is 72 units tall standing, 54 crouched (the mappers' references).
		const double flTunnel = vt::map::TunnelHeight( params, box );
		szSummary += flTunnel < 55.0 ? tr( "; the tunnel (%1 high) is too low even to crouch in" ).arg( std::lround( flTunnel ) )
			: flTunnel < 73.0        ? tr( "; the tunnel (%1 high) is crouched through" ).arg( std::lround( flTunnel ) )
									 : tr( "; the tunnel is about %1 high" ).arg( std::lround( flTunnel ) );
	}
	if ( const std::optional<double> water = vt::map::TerrainWaterLevel( params, box ); water && szProblem.empty() )
		szSummary += tr( "; water up to z %1 (a water brush's top)" ).arg( std::lround( *water ) );
	if ( params.m_nEdge == vt::map::TerrainEdge_t::TERRAIN_EDGE_MEET && !bCave && !params.m_Site.HasGround() )
		szSummary += tr( "; no ground found around the box to meet" );
	if ( params.m_pHeightmap && bCave && szProblem.empty() )
		szSummary += tr( "; a cave has a floor and a ceiling of its own, so it leaves the picture out" );
	m_pSummary->setText( szSummary );
	m_pOk->setEnabled( szProblem.empty() );
	SaveSettings();
	emit Changed();
}
