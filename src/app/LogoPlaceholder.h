//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: A logo burnt into a page's background: a sunken picture (the bricks, or a
//          workspace's own) and a mark stamped into it, for the Home page, the empty Preview
//          tab and empty workspaces.
//
//===========================================================================//
#pragma once

#include <QImage>
#include <QLabel>
#include <QPointF>
#include <QPointer>
#include <QString>

// A page's text over a logo burnt into the background: the sunken picture, and a mark
// stamped into it.
class QPainter;

class CLogoPlaceholder : public QLabel
{
public:
	using QLabel::QLabel;

	// The sunken picture (the bricks, or a workspace's own) and the picture whose shape is
	// stamped into it (its alpha only).
	void SetMark( const QString &szPath, const QString &szSink );
	// Paints the logo centred on centre (in the painter's coordinates).
	void PaintLogo( QPainter &painter, QPointF centre );
	// Another widget paints the logo (Home, centred on itself and under its cards); this one
	// only holds its place and its text.
	void SetPaintedBy( QWidget *pWidget ) { m_pPaintedBy = pWidget; }

protected:
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	void LoadSink();
	int GetLogoSide() const;
	void ScaleLayers( int nSide );

	QString m_szSink = QStringLiteral( ":/assets/logo-bg-sink-mask.jxl" );
	QString m_szMark;
	QPointer<QWidget> m_pPaintedBy;
	QImage m_Factor;
	QImage m_Lift;
	QImage m_Mask;
	QImage m_DarkMark;
	QImage m_LightMark;

	// The layers above at the logo's size on screen, and that size in device pixels.
	QImage m_ScaledFactor;
	QImage m_ScaledLift;
	QImage m_ScaledDarkMark;
	QImage m_ScaledLightMark;
	int m_nScaledSide = 0;
};
