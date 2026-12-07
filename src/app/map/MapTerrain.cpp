//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapTerrain.h.
//
//===========================================================================//
#include "map/MapTerrain.h"

#include <algorithm>
#include <cmath>

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include "map/MapFieldGrid.h"

namespace
{

constexpr int PREVIEW_SIZE = 160; // the picture's longer side, in samples

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTerrainPreview::CTerrainPreview( QWidget *pParent )
	: QWidget( pParent )
{
	setObjectName( QStringLiteral( "mapTerrainPreview" ) );
	setMinimumSize( 160, 120 );
}

//-----------------------------------------------------------------------------
// Purpose: Each sample's height as its grey, shaded by its slope toward the top left. A
//          cave shows its floor: the tunnel is the dark path through it.
//-----------------------------------------------------------------------------
void CTerrainPreview::SetTerrain( const vt::map::TerrainParams_t &params, const vt::map::Box_t &box )
{
	const double flWidth = box.m_Maxs[ 0 ] - box.m_Mins[ 0 ];
	const double flDepth = box.m_Maxs[ 1 ] - box.m_Mins[ 1 ];
	if ( flWidth < 1.0 || flDepth < 1.0 )
	{
		m_Image = {};
		update();
		return;
	}
	const double flScale = std::max( flWidth, flDepth ) / PREVIEW_SIZE;
	const int nWidth = std::max( 1, static_cast<int>( std::round( flWidth / flScale ) ) );
	const int nHeight = std::max( 1, static_cast<int>( std::round( flDepth / flScale ) ) );
	std::vector<double> heights( static_cast<std::size_t>( nWidth ) * static_cast<std::size_t>( nHeight ) );
	double flLow = 1e30;
	double flHigh = -1e30;
	for ( int j = 0; j < nHeight; j++ )
	{
		for ( int i = 0; i < nWidth; i++ )
		{
			// The picture's top is the map's +y, as the top view has it.
			const double x = box.m_Mins[ 0 ] + ( i + 0.5 ) * flScale;
			const double y = box.m_Maxs[ 1 ] - ( j + 0.5 ) * flScale;
			const double fl = vt::map::TerrainHeight( params, box, x, y );
			heights[ static_cast<std::size_t>( j ) * nWidth + i ] = fl;
			flLow = std::min( flLow, fl );
			flHigh = std::max( flHigh, fl );
		}
	}
	const double flFloor = box.m_Mins[ 2 ] + params.m_flThickness;
	const double flTop = params.m_nKind == vt::map::TerrainKind_t::TERRAIN_KIND_CAVE ? ( box.m_Mins[ 2 ] + box.m_Maxs[ 2 ] ) * 0.5 : box.m_Maxs[ 2 ];
	const double flRange = std::max( flTop - flFloor, 1.0 );
	m_Image = QImage( nWidth, nHeight, QImage::Format_RGB32 );
	const auto at = [ & ]( int i, int j ) { return heights[ static_cast<std::size_t>( std::clamp( j, 0, nHeight - 1 ) ) * nWidth + std::clamp( i, 0, nWidth - 1 ) ]; };
	for ( int j = 0; j < nHeight; j++ )
	{
		auto *pLine = reinterpret_cast<QRgb *>( m_Image.scanLine( j ) );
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
	update();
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
	m_pKind = new QComboBox;
	m_pKind->setObjectName( QStringLiteral( "mapTerrainKind" ) );
	m_pKind->addItem( tr( "Hills" ), static_cast<int>( vt::map::TerrainKind_t::TERRAIN_KIND_HILLS ) );
	m_pKind->addItem( tr( "Mountains" ), static_cast<int>( vt::map::TerrainKind_t::TERRAIN_KIND_MOUNTAINS ) );
	m_pKind->addItem( tr( "Ravine" ), static_cast<int>( vt::map::TerrainKind_t::TERRAIN_KIND_RAVINE ) );
	m_pKind->addItem( tr( "Mesas" ), static_cast<int>( vt::map::TerrainKind_t::TERRAIN_KIND_MESAS ) );
	m_pKind->addItem( tr( "Cave" ), static_cast<int>( vt::map::TerrainKind_t::TERRAIN_KIND_CAVE ) );
	m_pKind->setToolTip( tr( "A ravine and a cave wind along the box's longer side" ) );
	pTop->addRow( tr( "Ground" ), m_pKind );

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
	m_pWidth = number( "mapTerrainWidth", 64, 65536, defaults.m_flWidth, 0 );
	m_pWidth->setToolTip( tr( "The ravine's or the tunnel's width" ) );
	pForm->addRow( tr( "Width" ), m_pWidth );
	m_pTerraces = spin( "mapTerrainTerraces", 1, 16, defaults.m_nTerraces );
	pForm->addRow( tr( "Levels" ), m_pTerraces );
	m_pSlopeAlpha = new QCheckBox( tr( "Paint steep ground with the second texture" ) );
	m_pSlopeAlpha->setObjectName( QStringLiteral( "mapTerrainSlopeAlpha" ) );
	m_pSlopeAlpha->setToolTip( tr( "Alpha 255 on slopes past about 35 degrees, for blend materials (WorldVertexTransition)" ) );
	m_pSlopeAlpha->setChecked( defaults.m_bSlopeAlpha );
	connect( m_pSlopeAlpha, &QCheckBox::toggled, this, &CMapTerrainPanel::Update );
	pForm->addRow( m_pSlopeAlpha );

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
	Update();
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
	params.m_flWidth = m_pWidth->value();
	params.m_nTerraces = m_pTerraces->value();
	params.m_bSlopeAlpha = m_pSlopeAlpha->isChecked();
	return params;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapTerrainPanel::showEvent( QShowEvent *pEvent )
{
	QWidget::showEvent( pEvent );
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
	const vt::map::TerrainParams_t params = GetParams();
	const vt::map::Box_t box = GetBox();
	const bool bPath = params.m_nKind == vt::map::TerrainKind_t::TERRAIN_KIND_RAVINE || params.m_nKind == vt::map::TerrainKind_t::TERRAIN_KIND_CAVE;
	CFieldGrid::SetFieldVisible( m_pWidth, bPath );
	CFieldGrid::SetFieldVisible( m_pTerraces, params.m_nKind == vt::map::TerrainKind_t::TERRAIN_KIND_MESAS );
	CFieldGrid::SetFieldVisible( m_pEdge, params.m_nKind != vt::map::TerrainKind_t::TERRAIN_KIND_CAVE );
	std::size_t nCount = 0;
	const std::string szProblem = vt::map::TerrainProblem( box, params, &nCount );
	m_pPreview->SetTerrain( params, box );
	m_pSummary->setText( szProblem.empty() ? ( nCount == 1 ? tr( "1 displacement" ) : tr( "%1 displacements" ).arg( nCount ) ) : QString::fromStdString( szProblem ) );
	m_pOk->setEnabled( szProblem.empty() );
}
