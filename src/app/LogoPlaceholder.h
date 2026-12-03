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
#include <QString>

// A page's text over a logo burnt into the background: the sunken picture, and a mark
// stamped into it.
class CLogoPlaceholder : public QLabel
{
public:
	using QLabel::QLabel;

	// The sunken picture (the bricks, or a workspace's own) and the picture whose shape is
	// stamped into it (its alpha only).
	void SetMark( const QString &szPath, const QString &szSink );

protected:
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	void LoadSink();
	int GetLogoSide() const;
	void ScaleLayers( int nSide );

	QString m_szSink = QStringLiteral( ":/assets/logo-bg-sink-mask.jxl" );
	QString m_szMark;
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
