//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: A line of text that changes many times a second (a playback clock, a frame count).
//          A QLabel asks for its window to be laid out again at every change, which with some
//          styles costs a third of a core at thirty changes a second; this is as wide as its
//          longest text and only paints itself again.
//
//===========================================================================//
#pragma once

#include <QString>
#include <QWidget>

class CTickingText : public QWidget
{
public:
	// szWidest: the longest text it will show, for its width (fixed-width digits by default).
	explicit CTickingText( const QString &szWidest, bool bFixedFont = true, QWidget *pParent = nullptr );

	void SetText( const QString &szText );
	[[nodiscard]] const QString &GetText() const { return m_szText; }

protected:
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	QString m_szText;
};
