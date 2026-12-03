//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See TickingText.h.
//
//===========================================================================//
#include "TickingText.h"

#include <QFontDatabase>
#include <QPainter>

//-----------------------------------------------------------------------------
// Purpose: Its size set once, from the longest text it will show.
//-----------------------------------------------------------------------------
CTickingText::CTickingText( const QString &szWidest, bool bFixedFont, QWidget *pParent )
	: QWidget( pParent )
{
	if ( bFixedFont )
		setFont( QFontDatabase::systemFont( QFontDatabase::FixedFont ) );
	const QFontMetrics metrics = fontMetrics();
	setFixedSize( metrics.horizontalAdvance( szWidest ) + 4, metrics.height() + 2 );
}

//-----------------------------------------------------------------------------
// Purpose: Painted again only when it reads differently; nothing is laid out.
//-----------------------------------------------------------------------------
void CTickingText::SetText( const QString &szText )
{
	if ( szText == m_szText )
		return;
	m_szText = szText;
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CTickingText::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	painter.setPen( palette().color( QPalette::WindowText ) );
	painter.drawText( rect().adjusted( 2, 0, 0, 0 ), Qt::AlignVCenter | Qt::AlignLeft, m_szText );
}
