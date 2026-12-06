//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See FoldHeader.h.
//
//===========================================================================//
#include "FoldHeader.h"

#include <QStyleOptionToolButton>
#include <QStylePainter>

namespace
{
constexpr int FOLD_MARGIN = 6;  // from the left edge to the arrow
constexpr int FOLD_ARROW = 10;  // the arrow's size
constexpr int FOLD_GAP = 6;     // between the arrow and the title
} // namespace

//-----------------------------------------------------------------------------
// Purpose: A checkable, flat bar as wide as its column, its arrow following its state.
//-----------------------------------------------------------------------------
CFoldHeader::CFoldHeader( const QString &szText, QWidget *pParent )
	: QToolButton( pParent )
{
	setText( szText );
	setCheckable( true );
	setAutoRaise( true );
	setToolButtonStyle( Qt::ToolButtonTextBesideIcon );
	setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
	setArrowType( Qt::RightArrow );
	connect( this, &QToolButton::toggled, this, [ this ]( bool bOpen ) { setArrowType( bOpen ? Qt::DownArrow : Qt::RightArrow ); } );
}

//-----------------------------------------------------------------------------
// Purpose: As tall as a tool button with text, as wide as the arrow and title need.
//-----------------------------------------------------------------------------
QSize CFoldHeader::sizeHint() const
{
	const QSize base = QToolButton::sizeHint();
	return { FOLD_MARGIN + FOLD_ARROW + FOLD_GAP + fontMetrics().horizontalAdvance( text() ) + FOLD_MARGIN, base.height() };
}

//-----------------------------------------------------------------------------
// Purpose: The style's bar (raised when hovered, sunk while open), then the arrow and the title
//          from the left rather than centred as a tool button lays them out.
//-----------------------------------------------------------------------------
void CFoldHeader::paintEvent( QPaintEvent * )
{
	QStylePainter painter( this );
	QStyleOptionToolButton option;
	initStyleOption( &option );
	// The bar alone, drawn by the style as for any tool button with text (some styles leave
	// the panel out of one with nothing in it): a blank title, no arrow.
	option.text = QStringLiteral( " " );
	option.features &= ~QStyleOptionToolButton::Arrow;
	option.arrowType = Qt::NoArrow;
	option.icon = QIcon{};
	option.toolButtonStyle = Qt::ToolButtonTextOnly;
	painter.drawComplexControl( QStyle::CC_ToolButton, option );

	QStyleOption arrow;
	arrow.initFrom( this );
	arrow.rect = QRect( FOLD_MARGIN, ( height() - FOLD_ARROW ) / 2, FOLD_ARROW, FOLD_ARROW );
	painter.drawPrimitive( arrowType() == Qt::DownArrow ? QStyle::PE_IndicatorArrowDown : QStyle::PE_IndicatorArrowRight, arrow );

	const QRect textRect = rect().adjusted( FOLD_MARGIN + FOLD_ARROW + FOLD_GAP, 0, -FOLD_MARGIN, 0 );
	painter.setPen( palette().color( isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText ) );
	painter.drawText( textRect, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText( text(), Qt::ElideRight, textRect.width() ) );
}
