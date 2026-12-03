//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Asked before an animation (an animated GIF, PNG or WebP, or a video) becomes a
//          texture's frames: which stretch of it (two handles on a timeline under the
//          picture), how many of its frames, in which order, and for a video how big. The
//          frames kept play in the dialog at the rate the game should play them at.
//
//===========================================================================//
#pragma once

#include <functional>
#include <map>
#include <vector>

#include <QDialog>
#include <QImage>

#include "texture/Build.h"
#include "texture/Frames.h"

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;
class CTextureSizeChoice;

// A strip under the picture: the frame looked at (a line, dragged or clicked to), and the
// stretch kept between two handles dragged to where it starts and ends.
class CFrameTimeline : public QWidget
{
	Q_OBJECT

public:
	explicit CFrameTimeline( int nCount, QWidget *pParent = nullptr );

	void SetRange( int nFirst, int nLast );
	void SetAt( int nFrame );
	[[nodiscard]] int GetFirst() const { return m_nFirst; }
	[[nodiscard]] int GetLast() const { return m_nLast; }
	[[nodiscard]] int GetAt() const { return m_nAt; }
	[[nodiscard]] QSize sizeHint() const override;
	[[nodiscard]] QSize minimumSizeHint() const override;
	// Where a frame's handle stands, for tests.
	[[nodiscard]] int XOf( int nFrame ) const;

signals:
	void Seeked( int nFrame );
	void RangeChanged( int nFirst, int nLast );

protected:
	void paintEvent( QPaintEvent *pEvent ) override;
	void mousePressEvent( QMouseEvent *pEvent ) override;
	void mouseMoveEvent( QMouseEvent *pEvent ) override;
	void mouseReleaseEvent( QMouseEvent *pEvent ) override;

private:
	enum Drag_t
	{
		DRAG_NONE,
		DRAG_AT,
		DRAG_FIRST,
		DRAG_LAST,
	};
	[[nodiscard]] int FrameAt( int x ) const;
	void DragTo( int x );

	int m_nCount;
	int m_nFirst = 0;
	int m_nLast = 0;
	int m_nAt = 0;
	Drag_t m_nDrag = DRAG_NONE;
};

class CFramesDialog : public QDialog
{
	Q_OBJECT

public:
	// delays: how long each frame shows (milliseconds); frameAt: frame i, as a picture (a
	// video's is fetched, so it is asked for only as needed). A video is decoded after the
	// dialog, at the size picked here.
	CFramesDialog( const QString &szName, std::vector<int> delays, std::function<QImage( int )> frameAt, QSize size, bool bVideo, QWidget *pParent = nullptr );

	[[nodiscard]] vt::texture::FramePick_t GetPick() const;
	[[nodiscard]] vt::texture::PickedFrames_t GetPicked() const;
	// A video's size choices (the Size row's fields of the texture options), and the size
	// its frames come out at.
	[[nodiscard]] vt::texture::BuildOptions_t GetSizeOptions() const;
	[[nodiscard]] QSize GetFrameSize() const;
	[[nodiscard]] CFrameTimeline *GetTimeline() const { return m_pTimeline; }

private:
	void ShowFrame( int nFrame );
	void Update();
	void Step();
	void SetRange( int nFirst, int nLast );
	[[nodiscard]] QImage FrameAt( int nFrame );

	std::vector<int> m_Delays;
	std::function<QImage( int )> m_pfnFrameAt;
	std::map<int, QImage> m_Cache; // a video's frames seen so far
	QSize m_Size;
	bool m_bVideo;
	int m_nPlaying = 0; // where the play-through is, in the frames kept
	QLabel *m_pPreview = nullptr;
	CFrameTimeline *m_pTimeline = nullptr;
	QLabel *m_pAt = nullptr;
	QSpinBox *m_pFirst = nullptr;
	QSpinBox *m_pLast = nullptr;
	QSpinBox *m_pStep = nullptr;
	QCheckBox *m_pSteady = nullptr;
	QDoubleSpinBox *m_pRate = nullptr;
	QCheckBox *m_pReverse = nullptr;
	QCheckBox *m_pBounce = nullptr;
	CTextureSizeChoice *m_pSizeChoice = nullptr;
	QPushButton *m_pPlay = nullptr;
	QLabel *m_pCount = nullptr;   // the details: frames, rate and length
	QLabel *m_pBytes = nullptr;   // size and memory
	QLabel *m_pWarning = nullptr; // shown when it is big for the game
	QTimer *m_pPlayTimer = nullptr;
	QTimer *m_pSeekTimer = nullptr; // a video's frame is fetched once the handle rests
};
