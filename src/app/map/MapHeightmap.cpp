//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapHeightmap.h.
//
//===========================================================================//
#include "map/MapHeightmap.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include "FileDialogs.h"
#include "map/Scene.h"

namespace
{

// The preview's longer side, in pixels.
constexpr int PREVIEW_SIDE = 256;

//-----------------------------------------------------------------------------
// Purpose: A number as the map writes it: whole when it is, else to two places.
//-----------------------------------------------------------------------------
QString Units( double fl )
{
	return std::abs( fl - std::round( fl ) ) < 1e-6 ? QString::number( static_cast<long long>( std::llround( fl ) ) ) : QString::number( fl, 'f', 2 );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CHeightmapDialog::CHeightmapDialog( std::shared_ptr<const vt::map::CScene> pScene, std::vector<std::uint32_t> selection, QWidget *pParent )
	: QDialog( pParent ),
	  m_pScene( std::move( pScene ) ),
	  m_Selection( std::move( selection ) )
{
	setObjectName( QStringLiteral( "mapHeightmapDialog" ) );
	setWindowTitle( tr( "Height Map Converter" ) );
	auto *pLayout = new QVBoxLayout( this );
	auto *pForm = m_pForm = new QFormLayout;
	pLayout->addLayout( pForm );

	m_pSource = new QComboBox;
	m_pSource->setObjectName( QStringLiteral( "mapHeightmapSource" ) );
	m_pSource->addItem( tr( "A height map file" ), static_cast<int>( Source_t::SOURCE_FILE ) );
	if ( m_pScene )
	{
		const bool bAnySolid = std::ranges::any_of( m_Selection, [ this ]( std::uint32_t nObject ) { return m_pScene->IsSolidObject( nObject ); } );
		if ( bAnySolid )
			m_pSource->addItem( tr( "The selected displacements" ), static_cast<int>( Source_t::SOURCE_SELECTION ) );
		m_pSource->addItem( tr( "Every displacement in the map" ), static_cast<int>( Source_t::SOURCE_MAP ) );
		// From a map, its displacements are what is likeliest wanted.
		m_pSource->setCurrentIndex( 1 );
	}
	m_pSource->setToolTip( tr( "Displacements are seen from above: the lowest point black, the highest white, the top of the picture the map's north (the greatest y), as the Terrain Generator imports a picture." ) );
	pForm->addRow( tr( "Source" ), m_pSource );

	m_pInputRow = new QWidget;
	auto *pInputLayout = new QHBoxLayout( m_pInputRow );
	pInputLayout->setContentsMargins( 0, 0, 0, 0 );
	m_pInput = new QLineEdit;
	m_pInput->setObjectName( QStringLiteral( "mapHeightmapInput" ) );
	m_pInput->setPlaceholderText( tr( "PNG, TGA, BMP, PSD, JPEG, GIF, PGM, .r16 or .raw" ) );
	m_pBrowse = new QPushButton( tr( "Browse…" ) );
	pInputLayout->addWidget( m_pInput, 1 );
	pInputLayout->addWidget( m_pBrowse );
	pForm->addRow( tr( "File" ), m_pInputRow );

	m_pLongSide = new QSpinBox;
	m_pLongSide->setObjectName( QStringLiteral( "mapHeightmapLongSide" ) );
	m_pLongSide->setRange( 0, vt::map::MAX_HEIGHTMAP_SIDE );
	m_pLongSide->setSpecialValueText( tr( "A pixel a point" ) );
	m_pLongSide->setSuffix( tr( " px" ) );
	m_pLongSide->setToolTip( tr( "The picture's longer side as the displacements are read. At its least, one pixel for each point of the densest displacement: more pixels add nothing the points don't have." ) );
	m_pLongSideLabel = new QLabel( tr( "Read at" ) );
	pForm->addRow( m_pLongSideLabel, m_pLongSide );

	auto *pSize = new QHBoxLayout;
	m_pWidth = new QSpinBox;
	m_pWidth->setObjectName( QStringLiteral( "mapHeightmapWidth" ) );
	m_pHeight = new QSpinBox;
	m_pHeight->setObjectName( QStringLiteral( "mapHeightmapHeight" ) );
	for ( QSpinBox *pSpin : { m_pWidth, m_pHeight } )
	{
		pSpin->setRange( 0, vt::map::MAX_HEIGHTMAP_SIDE * 4 );
		pSpin->setSpecialValueText( tr( "Keep" ) );
		pSpin->setSuffix( tr( " px" ) );
		pSize->addWidget( pSpin );
	}
	pSize->insertWidget( 1, new QLabel( QStringLiteral( "×" ) ) );
	m_pWidth->setToolTip( tr( "The width written. Keep: as the source, or in step with a height given, so the shape stays." ) );
	m_pHeight->setToolTip( tr( "The height written. Keep: as the source, or in step with a width given, so the shape stays." ) );
	pForm->addRow( tr( "Size" ), pSize );

	m_pNormalise = new QCheckBox( tr( "Stretch to the whole range" ) );
	m_pNormalise->setObjectName( QStringLiteral( "mapHeightmapNormalise" ) );
	m_pNormalise->setToolTip( tr( "The lowest height black and the highest white, so the picture uses every level the format has." ) );
	m_pInvert = new QCheckBox( tr( "Invert" ) );
	m_pInvert->setObjectName( QStringLiteral( "mapHeightmapInvert" ) );
	m_pInvert->setToolTip( tr( "White low and black high, for tools that read depth." ) );
	m_pFlipX = new QCheckBox( tr( "Flip left to right" ) );
	m_pFlipX->setObjectName( QStringLiteral( "mapHeightmapFlipX" ) );
	m_pFlipY = new QCheckBox( tr( "Flip top to bottom" ) );
	m_pFlipY->setObjectName( QStringLiteral( "mapHeightmapFlipY" ) );
	m_pFlipY->setToolTip( tr( "For tools whose first row is the south (the least y)." ) );
	auto *pChecks = new QVBoxLayout;
	for ( QCheckBox *pCheck : { m_pNormalise, m_pInvert, m_pFlipX, m_pFlipY } )
		pChecks->addWidget( pCheck );
	pForm->addRow( tr( "Change" ), pChecks );

	m_pBits = new QComboBox;
	m_pBits->setObjectName( QStringLiteral( "mapHeightmapBits" ) );
	m_pBits->addItem( tr( "16 bits a sample" ), 16 );
	m_pBits->addItem( tr( "8 bits a sample" ), 8 );
	m_pBits->setToolTip( tr( "PNG, PGM, .r16 and .raw keep 16 bits (65,536 levels); TGA, BMP and JPEG are always 8 (256 levels, steps on gentle slopes)." ) );
	pForm->addRow( tr( "Samples" ), m_pBits );

	m_pPreview = new QLabel;
	m_pPreview->setObjectName( QStringLiteral( "mapHeightmapPreview" ) );
	m_pPreview->setAlignment( Qt::AlignCenter );
	m_pPreview->setMinimumSize( PREVIEW_SIDE, PREVIEW_SIDE );
	m_pPreview->setFrameShape( QFrame::StyledPanel );
	pLayout->addWidget( m_pPreview, 1 );
	m_pInfo = new QLabel;
	m_pInfo->setObjectName( QStringLiteral( "mapHeightmapInfo" ) );
	m_pInfo->setWordWrap( true );
	m_pInfo->setTextInteractionFlags( Qt::TextSelectableByMouse );
	pLayout->addWidget( m_pInfo );
	m_pStatus = new QLabel;
	m_pStatus->setObjectName( QStringLiteral( "mapHeightmapStatus" ) );
	m_pStatus->setWordWrap( true );
	pLayout->addWidget( m_pStatus );

	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Close );
	m_pSave = pButtons->addButton( tr( "Save As…" ), QDialogButtonBox::AcceptRole );
	m_pSave->setObjectName( QStringLiteral( "mapHeightmapSave" ) );
	connect( pButtons, &QDialogButtonBox::rejected, this, &QDialog::reject );
	connect( m_pSave, &QPushButton::clicked, this, &CHeightmapDialog::AskSave );
	pLayout->addWidget( pButtons );

	connect( m_pSource, &QComboBox::currentIndexChanged, this, [ this ] { ReadSource(); } );
	connect( m_pInput, &QLineEdit::editingFinished, this, [ this ] { ReadSource(); } );
	connect( m_pBrowse, &QPushButton::clicked, this, &CHeightmapDialog::BrowseInput );
	connect( m_pLongSide, &QSpinBox::valueChanged, this, [ this ] { ReadSource(); } );
	for ( QSpinBox *pSpin : { m_pWidth, m_pHeight } )
		connect( pSpin, &QSpinBox::valueChanged, this, &CHeightmapDialog::Convert );
	for ( QCheckBox *pCheck : { m_pNormalise, m_pInvert, m_pFlipX, m_pFlipY } )
		connect( pCheck, &QCheckBox::toggled, this, &CHeightmapDialog::Convert );
	ReadSource();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CHeightmapDialog::SetSource( Source_t nSource )
{
	const int nIndex = m_pSource->findData( static_cast<int>( nSource ) );
	if ( nIndex >= 0 )
		m_pSource->setCurrentIndex( nIndex );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CHeightmapDialog::SetInputFile( const QString &szPath )
{
	m_pInput->setText( szPath );
	SetSource( Source_t::SOURCE_FILE );
	ReadSource();
}

//-----------------------------------------------------------------------------
// Purpose: A file's row only for a file; the displacements' reading size only for them.
//-----------------------------------------------------------------------------
void CHeightmapDialog::UpdateSourceRows()
{
	const bool bFile = m_pSource->currentData().toInt() == static_cast<int>( Source_t::SOURCE_FILE );
	m_pForm->setRowVisible( m_pInputRow, bFile );
	m_pForm->setRowVisible( m_pLongSide, !bFile );
}

//-----------------------------------------------------------------------------
// Purpose: The source's heights, read again when the source, file or reading size changes.
//-----------------------------------------------------------------------------
void CHeightmapDialog::ReadSource()
{
	UpdateSourceRows();
	m_Source.reset();
	m_szSourceInfo.clear();
	const auto nSource = static_cast<Source_t>( m_pSource->currentData().toInt() );
	std::string szError;
	if ( nSource == Source_t::SOURCE_FILE )
	{
		const QString szPath = m_pInput->text().trimmed();
		m_szSourceName = QFileInfo( szPath ).completeBaseName();
		if ( szPath.isEmpty() )
		{
			m_szSourceInfo = tr( "Choose a height map to convert." );
		}
		else if ( ( m_Source = vt::map::ReadHeightmapFile( szPath.toStdString(), &szError ) ) )
		{
			m_szSourceInfo = tr( "%1: %2 × %3, %4 bits a sample." ).arg( QFileInfo( szPath ).fileName() ).arg( m_Source->m_nSourceWidth ).arg( m_Source->m_nSourceHeight ).arg( m_Source->m_nBits );
			if ( m_Source->m_nWidth != m_Source->m_nSourceWidth )
				m_szSourceInfo += QLatin1Char( ' ' ) + tr( "Read at %1 × %2 (a side over %3 is averaged down)." ).arg( m_Source->m_nWidth ).arg( m_Source->m_nHeight ).arg( vt::map::MAX_HEIGHTMAP_SIDE );
		}
		else
		{
			m_szSourceInfo = tr( "That couldn't be read as a height map: %1." ).arg( QString::fromStdString( szError ) );
		}
	}
	else if ( m_pScene )
	{
		m_szSourceName = QStringLiteral( "displacements" );
		std::vector<std::uint32_t> objects;
		if ( nSource == Source_t::SOURCE_SELECTION )
			objects = m_Selection;
		if ( const auto heights = vt::map::HeightmapFromDisplacements( *m_pScene, objects, m_pLongSide->value(), &szError ) )
		{
			const vt::map::Box_t &box = heights->m_Bounds;
			m_Source = heights->m_Map;
			const QString szCount = heights->m_nDisplacements == 1 ? tr( "1 displacement" ) : tr( "%1 displacements" ).arg( heights->m_nDisplacements );
			m_szSourceInfo = tr( "%1, read at %2 × %3. Black is z %4 and white z %5; x runs %6 to %7 and y %8 to %9." )
								 .arg( szCount )
								 .arg( heights->m_Map.m_nWidth )
								 .arg( heights->m_Map.m_nHeight )
								 .arg( Units( box.m_Mins[ 2 ] ), Units( box.m_Maxs[ 2 ] ), Units( box.m_Mins[ 0 ] ), Units( box.m_Maxs[ 0 ] ), Units( box.m_Mins[ 1 ] ), Units( box.m_Maxs[ 1 ] ) );
			// Gaps between displacements, or the ragged edge of tiles whose points were spread
			// onto slopes, which the picture's rectangle runs past.
			if ( heights->m_nHoles == 1 )
				m_szSourceInfo += QLatin1Char( ' ' ) + tr( "1 pixel no displacement covers took its neighbours' height." );
			else if ( heights->m_nHoles > 1 )
				m_szSourceInfo += QLatin1Char( ' ' ) + tr( "%1 pixels no displacement covers took their neighbours' heights." ).arg( heights->m_nHoles );
		}
		else
		{
			m_szSourceInfo = QString::fromStdString( szError ) + QLatin1Char( '.' );
			m_szSourceInfo[ 0 ] = m_szSourceInfo[ 0 ].toUpper();
		}
	}
	Convert();
}

//-----------------------------------------------------------------------------
// Purpose: The result and its preview, at every change of the conversion.
//-----------------------------------------------------------------------------
void CHeightmapDialog::Convert()
{
	m_pStatus->clear();
	if ( !m_Source )
	{
		m_Result.reset();
		m_pPreview->setPixmap( {} );
		m_pPreview->setText( tr( "Nothing to show" ) );
		m_pInfo->setText( m_szSourceInfo );
		m_pSave->setEnabled( false );
		return;
	}
	vt::map::HeightmapConvert_t convert;
	convert.m_nWidth = m_pWidth->value();
	convert.m_nHeight = m_pHeight->value();
	convert.m_bNormalise = m_pNormalise->isChecked();
	convert.m_bInvert = m_pInvert->isChecked();
	convert.m_bFlipHorizontal = m_pFlipX->isChecked();
	convert.m_bFlipVertical = m_pFlipY->isChecked();
	m_Result = vt::map::ConvertHeightmap( *m_Source, convert );
	QImage image( m_Result->m_nWidth, m_Result->m_nHeight, QImage::Format_Grayscale16 );
	for ( int j = 0; j < m_Result->m_nHeight; j++ )
	{
		auto *pRow = reinterpret_cast<quint16 *>( image.scanLine( j ) );
		for ( int i = 0; i < m_Result->m_nWidth; i++ )
		{
			const float flHeight = m_Result->m_Heights[ static_cast<std::size_t>( j ) * static_cast<std::size_t>( m_Result->m_nWidth ) + static_cast<std::size_t>( i ) ];
			pRow[ i ] = static_cast<quint16>( std::lround( std::clamp( flHeight, 0.0f, 1.0f ) * 65535.0f ) );
		}
	}
	m_pPreview->setPixmap( QPixmap::fromImage( image.scaled( PREVIEW_SIDE, PREVIEW_SIDE, Qt::KeepAspectRatio, image.width() < PREVIEW_SIDE ? Qt::FastTransformation : Qt::SmoothTransformation ) ) );
	QString szInfo = m_szSourceInfo;
	if ( m_Result->m_nWidth != m_Source->m_nWidth || m_Result->m_nHeight != m_Source->m_nHeight )
		szInfo += QLatin1Char( ' ' ) + tr( "Written at %1 × %2." ).arg( m_Result->m_nWidth ).arg( m_Result->m_nHeight );
	m_pInfo->setText( szInfo );
	m_pSave->setEnabled( true );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CHeightmapDialog::BrowseInput()
{
	const QString szPath = AskOpenFile( this, tr( "Height Map to Convert" ), m_pInput->text(), tr( "Height maps (*.png *.tga *.bmp *.psd *.jpg *.jpeg *.gif *.pgm *.r16 *.raw);;All files (*)" ) );
	if ( !szPath.isEmpty() )
		SetInputFile( szPath );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CHeightmapDialog::AskSave()
{
	if ( !m_Result )
		return;
	const QString szPath = AskSaveFile( this, tr( "Save Height Map" ), m_szSourceName + QStringLiteral( ".png" ),
		tr( "PNG (*.png);;PGM (*.pgm);;Raw 16-bit (*.r16);;Raw (*.raw);;TGA (*.tga);;BMP (*.bmp);;JPEG (*.jpg)" ) );
	if ( !szPath.isEmpty() )
		SaveTo( szPath );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CHeightmapDialog::SaveTo( const QString &szPath )
{
	if ( !m_Result )
		return false;
	const int nBits = m_pBits->currentData().toInt();
	std::string szError;
	if ( !vt::map::WriteHeightmapFile( szPath.toStdString(), *m_Result, nBits, &szError ) )
	{
		m_pStatus->setText( tr( "Not saved: %1." ).arg( QString::fromStdString( szError ) ) );
		return false;
	}
	const auto format = vt::map::HeightmapFormatFor( szPath.toStdString() );
	const int nWritten = format && vt::map::HeightmapFormatHasSixteenBits( *format ) ? nBits : 8;
	m_pStatus->setText( tr( "Saved %1 (%2 × %3, %4 bits a sample)." ).arg( QFileInfo( szPath ).fileName() ).arg( m_Result->m_nWidth ).arg( m_Result->m_nHeight ).arg( format == vt::map::HeightmapFormat_t::HEIGHTMAP_FORMAT_R16 ? 16 : nWritten ) );
	return true;
}
