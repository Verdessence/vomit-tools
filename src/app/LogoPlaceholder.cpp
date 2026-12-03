//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See LogoPlaceholder.h.
//
//===========================================================================//
#include "LogoPlaceholder.h"

#include <algorithm>
#include <cmath>

#include <QPainter>
#include <QPaintEvent>
#include <QScreen>

#include "PictureCache.h"

namespace
{

// The logo's share of the screen's shorter side. It is the screen's and not the page's,
// so the logo stays one size in every panel and while they are resized, as if burnt into
// the screen: a smaller panel shows less of it.
constexpr double LOGO_SHARE = 0.35;

//-----------------------------------------------------------------------------
// Purpose: What multiplying by a layer does to each pixel: one where it is
//          clear, its colour where it is solid. A premultiplied pixel already
//          holds a * c, so the factor is 1 - a + a * c.
//-----------------------------------------------------------------------------
QImage MultiplyFactor( const QImage &layer )
{
	QImage factor = layer.convertToFormat( QImage::Format_ARGB32_Premultiplied );
	for ( int y = 0; y < factor.height(); ++y )
	{
		auto *pRow = reinterpret_cast<QRgb *>( factor.scanLine( y ) );
		for ( int x = 0; x < factor.width(); ++x )
		{
			const QRgb rgb = pRow[ x ];
			const int nClear = 255 - qAlpha( rgb );
			pRow[ x ] = qRgb( nClear + qRed( rgb ), nClear + qGreen( rgb ), nClear + qBlue( rgb ) );
		}
	}
	return factor;
}

//-----------------------------------------------------------------------------
// Purpose: The layer mask the mark is cut by: the sunken bricks' grey counts
//          as white, and the clear mortar and outside of the disc hide it.
//-----------------------------------------------------------------------------
QImage LayerMask( const QImage &sink )
{
	// Grey at or above this counts as fully white; the bricks sit above it.
	constexpr int MASK_WHITE = 160;

	const QImage source = sink.convertToFormat( QImage::Format_ARGB32 );
	QImage mask( source.size(), QImage::Format_Alpha8 );
	for ( int y = 0; y < source.height(); ++y )
	{
		const auto *pIn = reinterpret_cast<const QRgb *>( source.constScanLine( y ) );
		uchar *pOut = mask.scanLine( y );
		for ( int x = 0; x < source.width(); ++x )
			pOut[ x ] = static_cast<uchar>( std::min( 255, qGray( pIn[ x ] ) * 255 / MASK_WHITE ) * qAlpha( pIn[ x ] ) / 255 );
	}
	return mask;
}

//-----------------------------------------------------------------------------
// Purpose: The mark's shape in one colour on the mask's canvas, centred at its
//          own size, kept only where the layer mask is.
//-----------------------------------------------------------------------------
QImage MaskedSilhouette( const QImage &mark, const QImage &mask, QRgb colour )
{
	QImage shape( mask.size(), QImage::Format_ARGB32 );
	shape.fill( Qt::transparent );
	{
		QPainter painter( &shape );
		painter.drawImage( ( shape.width() - mark.width() ) / 2, ( shape.height() - mark.height() ) / 2, mark );
	}
	for ( int y = 0; y < shape.height(); ++y )
	{
		const uchar *pMask = mask.constScanLine( y );
		auto *pRow = reinterpret_cast<QRgb *>( shape.scanLine( y ) );
		for ( int x = 0; x < shape.width(); ++x )
			pRow[ x ] = qRgba( qRed( colour ), qGreen( colour ), qBlue( colour ), qAlpha( pRow[ x ] ) * pMask[ x ] / 255 );
	}
	return shape;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The sunken picture, as a multiply layer for light themes and a
//          screen layer for dark ones, and the layer mask the mark is cut by.
//-----------------------------------------------------------------------------
void CLogoPlaceholder::LoadSink()
{
	m_Factor = {};
	m_Lift = {};
	m_Mask = {};
	m_nScaledSide = 0;
	const QImage sink = ReadPicture( m_szSink );
	if ( sink.isNull() )
		return;
	m_Factor = MultiplyFactor( sink );
	// Screening with 1 - factor brightens exactly where multiplying darkens.
	m_Lift = m_Factor;
	m_Lift.invertPixels();
	m_Mask = LayerMask( sink );
}

//-----------------------------------------------------------------------------
// Purpose: Stamp another picture's shape into a sunken picture.
//-----------------------------------------------------------------------------
void CLogoPlaceholder::SetMark( const QString &szPath, const QString &szSink )
{
	if ( szPath == m_szMark && szSink == m_szSink && !m_Factor.isNull() )
		return;
	m_szMark = szPath;
	if ( szSink != m_szSink || m_Factor.isNull() )
	{
		m_szSink = szSink;
		LoadSink();
	}
	m_DarkMark = {};
	m_LightMark = {};
	m_nScaledSide = 0;
	QImage mark = ReadPicture( szPath );
	// A drawing has no size of its own worth keeping: it fills the bricks' canvas, as the
	// soundscape's (drawn at 1080, the canvas's size) always did.
	if ( !mark.isNull() && !m_Mask.isNull() && szPath.endsWith( QLatin1String( ".svg" ), Qt::CaseInsensitive ) )
		mark = ReadPicture( szPath, mark.size().scaled( m_Mask.size(), Qt::KeepAspectRatio ) );
	if ( !mark.isNull() && !m_Mask.isNull() )
	{
		m_DarkMark = MaskedSilhouette( mark, m_Mask, qRgb( 0, 0, 0 ) );
		m_LightMark = MaskedSilhouette( mark, m_Mask, qRgb( 255, 255, 255 ) );
	}
	update();
	if ( m_pPaintedBy )
		m_pPaintedBy->update();
}

//-----------------------------------------------------------------------------
// Purpose: The logo's side in device pixels: a share of the screen the page is
//          on, whatever the page's own size.
//-----------------------------------------------------------------------------
int CLogoPlaceholder::GetLogoSide() const
{
	const QScreen *pScreen = screen();
	const QSize screenSize = pScreen ? pScreen->size() : QSize( 1920, 1080 );
	return qRound( std::min( screenSize.width(), screenSize.height() ) * LOGO_SHARE * devicePixelRatioF() );
}

//-----------------------------------------------------------------------------
// Purpose: The layers scaled to the logo's side once, so painting while a
//          panel is resized only copies them.
//-----------------------------------------------------------------------------
void CLogoPlaceholder::ScaleLayers( int nSide )
{
	const auto Scale = [ nSide, this ]( const QImage &image ) {
		if ( image.isNull() )
			return QImage();
		QImage scaled = image.scaled( nSide, nSide, Qt::KeepAspectRatio, Qt::SmoothTransformation );
		scaled.setDevicePixelRatio( devicePixelRatioF() );
		return scaled;
	};
	m_ScaledFactor = Scale( m_Factor );
	m_ScaledLift = Scale( m_Lift );
	m_ScaledDarkMark = Scale( m_DarkMark );
	m_ScaledLightMark = Scale( m_LightMark );
	m_nScaledSide = nSide;
}

//-----------------------------------------------------------------------------
// Purpose: The bricks multiplied into what is under them (screened on dark themes) and the
//          mark overlaid on the bricks, centred on a point, at the logo's size on screen.
//-----------------------------------------------------------------------------
void CLogoPlaceholder::PaintLogo( QPainter &painter, QPointF centre )
{
	if ( m_Factor.isNull() )
		LoadSink();
	if ( m_Factor.isNull() )
		return;
	const int nSide = GetLogoSide();
	if ( nSide != m_nScaledSide )
		ScaleLayers( nSide );
	const bool bDark = palette().color( QPalette::Window ).lightnessF() < 0.5;
	const QImage &layer = bDark ? m_ScaledLift : m_ScaledFactor;
	const QSizeF size = layer.deviceIndependentSize();
	const QPointF topLeft( std::round( centre.x() - size.width() / 2 ), std::round( centre.y() - size.height() / 2 ) );
	painter.save();
	painter.setCompositionMode( bDark ? QPainter::CompositionMode_Screen : QPainter::CompositionMode_Multiply );
	painter.drawImage( topLeft, layer );
	const QImage &mark = bDark ? m_ScaledLightMark : m_ScaledDarkMark;
	if ( !mark.isNull() )
	{
		painter.setCompositionMode( QPainter::CompositionMode_Overlay );
		painter.drawImage( topLeft, mark );
	}
	painter.restore();
}

//-----------------------------------------------------------------------------
// Purpose: The logo centred on the page (unless another widget paints it), then the text.
//          The logo keeps its size: a page smaller than it cuts it off.
//-----------------------------------------------------------------------------
void CLogoPlaceholder::paintEvent( QPaintEvent *pEvent )
{
	// Not filled first: what is behind shows, a see-through window's too, and the bricks
	// darken or lighten it.
	if ( !m_pPaintedBy )
	{
		QPainter painter( this );
		PaintLogo( painter, QRectF( rect() ).center() );
	}
	QLabel::paintEvent( pEvent );
}
