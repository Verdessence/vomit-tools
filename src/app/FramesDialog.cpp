//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See FramesDialog.h.
//
//===========================================================================//
#include "FramesDialog.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include "TextureOptionsDialog.h"

using namespace vt::texture;

namespace
{

constexpr int PREVIEW_WIDTH = 640;
constexpr int PREVIEW_HEIGHT = 300;
// A video's frames kept for the timeline; the rest are fetched again.
constexpr std::size_t VIDEO_CACHE = 96;
// A video starts as its first this many seconds.
constexpr double VIDEO_START_SECONDS = 10.0;
// A video's frames start no bigger than this on their longer side, a power of two.
constexpr int VIDEO_START_SIDE = 512;
// Past this the details warn that the texture is big for the game.
constexpr double BIG_MEGABYTES = 64.0;

// The timeline's parts, in pixels.
constexpr int TIMELINE_HEIGHT = 34;
constexpr int TIMELINE_MARGIN = 10; // room at the ends for the handles
constexpr int TRACK_TOP = 12;
constexpr int TRACK_HEIGHT = 8;
constexpr int HANDLE_WIDTH = 9;
constexpr int HANDLE_GRAB = 7; // how near a press must be to take a handle

//-----------------------------------------------------------------------------
// Purpose: Milliseconds as seconds for a person ("1.25 s").
//-----------------------------------------------------------------------------
QString Seconds( double flMs )
{
	return QObject::tr( "%1 s" ).arg( QLocale{}.toString( flMs / 1000.0, 'f', 2 ) );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: A timeline over nCount frames, all of them kept.
//-----------------------------------------------------------------------------
CFrameTimeline::CFrameTimeline( int nCount, QWidget *pParent )
	: QWidget( pParent ),
	  m_nCount( std::max( 1, nCount ) ),
	  m_nLast( std::max( 1, nCount ) - 1 )
{
	setObjectName( QStringLiteral( "framesTimeline" ) );
	setMouseTracking( true );
	setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
	setToolTip( tr( "Drag the two handles to where the frames kept start and end; click or drag anywhere else to look at a frame" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QSize CFrameTimeline::sizeHint() const
{
	return { PREVIEW_WIDTH, TIMELINE_HEIGHT };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QSize CFrameTimeline::minimumSizeHint() const
{
	return { 4 * TIMELINE_MARGIN, TIMELINE_HEIGHT };
}

//-----------------------------------------------------------------------------
// Purpose: The kept stretch, in order and within the frames.
//-----------------------------------------------------------------------------
void CFrameTimeline::SetRange( int nFirst, int nLast )
{
	m_nFirst = std::clamp( nFirst, 0, m_nCount - 1 );
	m_nLast = std::clamp( nLast, m_nFirst, m_nCount - 1 );
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CFrameTimeline::SetAt( int nFrame )
{
	m_nAt = std::clamp( nFrame, 0, m_nCount - 1 );
	update();
}

//-----------------------------------------------------------------------------
// Purpose: A frame's middle across the track.
//-----------------------------------------------------------------------------
int CFrameTimeline::XOf( int nFrame ) const
{
	const int nWidth = width() - 2 * TIMELINE_MARGIN;
	if ( m_nCount <= 1 )
		return TIMELINE_MARGIN + nWidth / 2;
	return TIMELINE_MARGIN + static_cast<int>( std::lround( static_cast<double>( nFrame ) * nWidth / ( m_nCount - 1 ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The frame nearest a point across the track.
//-----------------------------------------------------------------------------
int CFrameTimeline::FrameAt( int x ) const
{
	const int nWidth = std::max( 1, width() - 2 * TIMELINE_MARGIN );
	return std::clamp( static_cast<int>( std::lround( static_cast<double>( x - TIMELINE_MARGIN ) * ( m_nCount - 1 ) / nWidth ) ), 0, m_nCount - 1 );
}

//-----------------------------------------------------------------------------
// Purpose: The track, the kept stretch lit between its handles (brackets with a grip), and
//          the frame looked at as a line with a knob above.
//-----------------------------------------------------------------------------
void CFrameTimeline::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	painter.setRenderHint( QPainter::Antialiasing );
	const QPalette &colours = palette();
	const QRectF track( TIMELINE_MARGIN, TRACK_TOP, width() - 2 * TIMELINE_MARGIN, TRACK_HEIGHT );
	painter.setPen( Qt::NoPen );
	painter.setBrush( colours.color( QPalette::Mid ) );
	painter.drawRoundedRect( track, TRACK_HEIGHT / 2.0, TRACK_HEIGHT / 2.0 );
	const int xFirst = XOf( m_nFirst );
	const int xLast = XOf( m_nLast );
	const QColor kept = colours.color( QPalette::Highlight );
	painter.setBrush( kept );
	painter.drawRect( QRectF( xFirst, TRACK_TOP, std::max( 1, xLast - xFirst ), TRACK_HEIGHT ) );

	// Each handle: a bracket outside the stretch, taller than the track, with a grip.
	const auto drawHandle = [ & ]( int x, bool bStart ) {
		const double flOuter = bStart ? x - HANDLE_WIDTH : x + HANDLE_WIDTH;
		QPainterPath bracket;
		bracket.moveTo( x, TRACK_TOP - 6 );
		bracket.lineTo( flOuter, TRACK_TOP - 6 );
		bracket.lineTo( flOuter, TRACK_TOP + TRACK_HEIGHT + 10 );
		bracket.lineTo( x, TRACK_TOP + TRACK_HEIGHT + 10 );
		bracket.closeSubpath();
		painter.setPen( QPen( colours.color( QPalette::Shadow ), 1.0 ) );
		painter.setBrush( kept.lighter( 115 ) );
		painter.drawPath( bracket );
		painter.setPen( QPen( colours.color( QPalette::HighlightedText ), 1.0 ) );
		const double xMid = ( x + flOuter ) / 2.0;
		for ( const double dx : { -1.5, 1.5 } )
			painter.drawLine( QPointF( xMid + dx, TRACK_TOP ), QPointF( xMid + dx, TRACK_TOP + TRACK_HEIGHT + 4 ) );
	};
	drawHandle( xFirst, true );
	drawHandle( xLast, false );

	const int xAt = XOf( m_nAt );
	painter.setPen( QPen( colours.color( QPalette::WindowText ), 2.0 ) );
	painter.drawLine( QPointF( xAt, 3 ), QPointF( xAt, TIMELINE_HEIGHT - 2 ) );
	painter.setPen( Qt::NoPen );
	painter.setBrush( colours.color( QPalette::WindowText ) );
	painter.drawEllipse( QPointF( xAt, 4 ), 4.0, 4.0 );
}

//-----------------------------------------------------------------------------
// Purpose: A press near a handle takes it (the nearer one); anywhere else looks at that frame.
//-----------------------------------------------------------------------------
void CFrameTimeline::mousePressEvent( QMouseEvent *pEvent )
{
	if ( pEvent->button() != Qt::LeftButton )
		return;
	const int x = pEvent->position().toPoint().x();
	const int nToFirst = std::abs( x - ( XOf( m_nFirst ) - HANDLE_WIDTH / 2 ) );
	const int nToLast = std::abs( x - ( XOf( m_nLast ) + HANDLE_WIDTH / 2 ) );
	if ( std::min( nToFirst, nToLast ) <= HANDLE_GRAB )
		m_nDrag = nToFirst <= nToLast ? DRAG_FIRST : DRAG_LAST;
	else
		m_nDrag = DRAG_AT;
	DragTo( x );
}

//-----------------------------------------------------------------------------
// Purpose: Dragging moves what was taken; hovering over a handle shows it can be moved.
//-----------------------------------------------------------------------------
void CFrameTimeline::mouseMoveEvent( QMouseEvent *pEvent )
{
	const int x = pEvent->position().toPoint().x();
	if ( m_nDrag != DRAG_NONE )
	{
		DragTo( x );
		return;
	}
	const bool bNear = std::abs( x - ( XOf( m_nFirst ) - HANDLE_WIDTH / 2 ) ) <= HANDLE_GRAB || std::abs( x - ( XOf( m_nLast ) + HANDLE_WIDTH / 2 ) ) <= HANDLE_GRAB;
	setCursor( bNear ? Qt::SizeHorCursor : Qt::ArrowCursor );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CFrameTimeline::mouseReleaseEvent( QMouseEvent * )
{
	m_nDrag = DRAG_NONE;
}

//-----------------------------------------------------------------------------
// Purpose: The handle or line taken follows the pointer. A handle shows its frame too, so
//          where the stretch starts or ends is seen as it is set.
//-----------------------------------------------------------------------------
void CFrameTimeline::DragTo( int x )
{
	const int nFrame = FrameAt( x );
	switch ( m_nDrag )
	{
		case DRAG_FIRST:
			if ( std::min( nFrame, m_nLast ) != m_nFirst )
			{
				m_nFirst = std::min( nFrame, m_nLast );
				emit RangeChanged( m_nFirst, m_nLast );
			}
			m_nAt = m_nFirst;
			break;
		case DRAG_LAST:
			if ( std::max( nFrame, m_nFirst ) != m_nLast )
			{
				m_nLast = std::max( nFrame, m_nFirst );
				emit RangeChanged( m_nFirst, m_nLast );
			}
			m_nAt = m_nLast;
			break;
		case DRAG_AT: m_nAt = nFrame; break;
		case DRAG_NONE: return;
	}
	update();
	emit Seeked( m_nAt );
}

//-----------------------------------------------------------------------------
// Purpose: The picture, the timeline under it, then the choices and a panel of what they come
//          to. A video starts as its first 10 seconds; the rate starts as the animation's own.
//-----------------------------------------------------------------------------
CFramesDialog::CFramesDialog( const QString &szName, std::vector<int> delays, std::function<QImage( int )> frameAt, QSize size, bool bVideo, QWidget *pParent )
	: QDialog( pParent ),
	  m_Delays( std::move( delays ) ),
	  m_pfnFrameAt( std::move( frameAt ) ),
	  m_Size( size ),
	  m_bVideo( bVideo )
{
	setObjectName( QStringLiteral( "framesDialog" ) );
	setWindowTitle( bVideo ? tr( "Frames from a Video" ) : tr( "Frames from an Animation" ) );
	if ( m_Delays.empty() )
	{
		m_Delays.push_back( 100 );
	}
	const int nCount = static_cast<int>( m_Delays.size() );

	auto *pLayout = new QVBoxLayout( this );
	auto *pIntro = new QLabel( tr( "<b>%1</b>: %n frame(s), %2.", nullptr, nCount ).arg( szName.toHtmlEscaped(), Seconds( AnimationLength( m_Delays ) ) ) );
	pLayout->addWidget( pIntro );

	m_pPreview = new QLabel;
	m_pPreview->setObjectName( QStringLiteral( "framesPreview" ) );
	m_pPreview->setAlignment( Qt::AlignCenter );
	// A fixed height: a frame's picture never grows the label, which would push the rows down.
	m_pPreview->setMinimumWidth( PREVIEW_WIDTH );
	m_pPreview->setFixedHeight( PREVIEW_HEIGHT );
	m_pPreview->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
	m_pPreview->setFrameShape( QFrame::StyledPanel );
	pLayout->addWidget( m_pPreview );

	m_pTimeline = new CFrameTimeline( nCount );
	pLayout->addWidget( m_pTimeline );

	// Under the timeline: the frame looked at on the left, the stretch kept, typed, on the right.
	auto *pUnder = new QHBoxLayout;
	m_pAt = new QLabel;
	m_pAt->setObjectName( QStringLiteral( "framesAt" ) );
	m_pFirst = new QSpinBox;
	m_pFirst->setObjectName( QStringLiteral( "framesFirst" ) );
	m_pFirst->setRange( 1, nCount );
	m_pFirst->setToolTip( tr( "The first frame kept" ) );
	m_pLast = new QSpinBox;
	m_pLast->setObjectName( QStringLiteral( "framesLast" ) );
	m_pLast->setRange( 1, nCount );
	m_pLast->setValue( nCount );
	m_pLast->setToolTip( tr( "The last frame kept" ) );
	pUnder->addWidget( m_pAt, 1 );
	pUnder->addWidget( new QLabel( tr( "Frames" ) ) );
	pUnder->addWidget( m_pFirst );
	pUnder->addWidget( new QLabel( QStringLiteral( "–" ) ) );
	pUnder->addWidget( m_pLast );
	pLayout->addLayout( pUnder );

	auto *pChoices = new QGridLayout;
	pChoices->setColumnStretch( 3, 1 );
	m_pStep = new QSpinBox;
	m_pStep->setObjectName( QStringLiteral( "framesStep" ) );
	m_pStep->setRange( 1, std::max( 1, nCount ) );
	m_pStep->setPrefix( tr( "one in every " ) );
	m_pStep->setToolTip( tr( "Skip frames: 2 keeps every other one, at half the rate, so it runs as long" ) );
	m_pSteady = new QCheckBox( tr( "Per frame @" ) );
	m_pSteady->setObjectName( QStringLiteral( "framesSteady" ) );
	m_pSteady->setToolTip( tr( "The game shows every frame for the same time: this picks the frame showing at each tick of this rate, so frames that showed longer are kept more than once" ) );
	m_pRate = new QDoubleSpinBox;
	m_pRate->setObjectName( QStringLiteral( "framesRate" ) );
	m_pRate->setRange( 0.5, 120.0 );
	m_pRate->setDecimals( 1 );
	m_pRate->setSuffix( tr( " fps" ) );
	pChoices->addWidget( new QLabel( tr( "Keep" ) ), 0, 0 );
	pChoices->addWidget( m_pStep, 0, 1 );
	auto *pSteady = new QHBoxLayout;
	pSteady->addWidget( m_pSteady );
	pSteady->addWidget( m_pRate );
	pSteady->addStretch();
	pChoices->addLayout( pSteady, 0, 2 );

	m_pReverse = new QCheckBox( tr( "Reverse" ) );
	m_pReverse->setObjectName( QStringLiteral( "framesReverse" ) );
	m_pReverse->setToolTip( tr( "Play the frames backwards" ) );
	m_pBounce = new QCheckBox( tr( "Bounce" ) );
	m_pBounce->setObjectName( QStringLiteral( "framesBounce" ) );
	m_pBounce->setToolTip( tr( "Play to the end, then backwards to the start: a loop with no jump" ) );
	auto *pOrder = new QHBoxLayout;
	pOrder->addWidget( m_pReverse );
	pOrder->addWidget( m_pBounce );
	pOrder->addStretch();
	pChoices->addLayout( pOrder, 1, 1, 1, 2 );

	if ( bVideo )
	{
		// The texture options' own Size row: a video's frames are made that size as it is
		// read, which keeps a long one from filling the memory.
		m_pSizeChoice = new CTextureSizeChoice;
		m_pSizeChoice->SetExactSize( size.width(), size.height() );
		BuildOptions_t start;
		start.m_nResize = ResizeMode_t::RESIZE_NEAREST;
		start.m_nMaxSize = VIDEO_START_SIDE;
		start.m_bKeepAspect = true;
		m_pSizeChoice->SetOptions( start );
		pChoices->addWidget( new QLabel( tr( "Size" ) ), 2, 0 );
		pChoices->addWidget( m_pSizeChoice, 2, 1, 1, 3, Qt::AlignLeft );
	}
	pLayout->addLayout( pChoices );

	// The details, in a panel of their own.
	auto *pDetails = new QFrame;
	pDetails->setObjectName( QStringLiteral( "framesDetails" ) );
	pDetails->setFrameShape( QFrame::StyledPanel );
	auto *pDetailRows = new QGridLayout( pDetails );
	m_pCount = new QLabel;
	m_pCount->setObjectName( QStringLiteral( "framesCount" ) );
	m_pBytes = new QLabel;
	m_pBytes->setObjectName( QStringLiteral( "framesBytes" ) );
	m_pWarning = new QLabel;
	m_pWarning->setObjectName( QStringLiteral( "framesWarning" ) );
	const int nIcon = style()->pixelMetric( QStyle::PM_SmallIconSize );
	m_pWarning->setPixmap( style()->standardIcon( QStyle::SP_MessageBoxWarning ).pixmap( nIcon, nIcon ) );
	m_pWarning->setToolTip( tr( "That's big for the game: fewer frames, a lower rate or a smaller size would help" ) );
	pDetailRows->addWidget( m_pCount, 0, 0, 1, 2 );
	pDetailRows->addWidget( m_pBytes, 1, 0 );
	pDetailRows->addWidget( m_pWarning, 1, 1, Qt::AlignLeft );
	pDetailRows->setColumnStretch( 1, 1 );
	pLayout->addWidget( pDetails );

	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel );
	pButtons->button( QDialogButtonBox::Ok )->setText( tr( "Next" ) );
	m_pPlay = pButtons->addButton( tr( "Play" ), QDialogButtonBox::ActionRole );
	m_pPlay->setObjectName( QStringLiteral( "framesPlay" ) );
	m_pPlay->setCheckable( true );
	m_pPlay->setToolTip( tr( "Play the frames kept, at the rate the game should play them" ) );
	if ( bVideo )
	{
		// Each of a video's frames is a run of ffmpeg: too slow to play through.
		m_pPlay->setEnabled( false );
		m_pPlay->setToolTip( tr( "A video's frames are read one at a time here, too slowly to play; they play in the texture once made" ) );
	}
	pLayout->addWidget( pButtons );
	connect( pButtons, &QDialogButtonBox::accepted, this, &QDialog::accept );
	connect( pButtons, &QDialogButtonBox::rejected, this, &QDialog::reject );

	// The rate starts as the animation's own; frames shown for different times, and videos
	// (whose stretch is evened out by ffmpeg anyway), are picked by time at it.
	m_pRate->setValue( std::clamp( std::round( static_cast<double>( AnimationRate( m_Delays ) ) * 10.0 ) / 10.0, 0.5, 120.0 ) );
	m_pSteady->setChecked( bVideo || DelaysVary( m_Delays ) );
	if ( bVideo )
	{
		const int nStartFrames = static_cast<int>( VIDEO_START_SECONDS * AnimationRate( m_Delays ) );
		SetRange( 0, std::min( nCount, std::max( 1, nStartFrames ) ) - 1 );
	}

	m_pPlayTimer = new QTimer( this );
	connect( m_pPlayTimer, &QTimer::timeout, this, &CFramesDialog::Step );
	m_pSeekTimer = new QTimer( this );
	m_pSeekTimer->setSingleShot( true );
	m_pSeekTimer->setInterval( bVideo ? 120 : 0 );
	connect( m_pSeekTimer, &QTimer::timeout, this, [ this ] { ShowFrame( m_pTimeline->GetAt() ); } );
	connect( m_pTimeline, &CFrameTimeline::Seeked, this, [ this ]( int nFrame ) {
		m_pPlay->setChecked( false );
		m_pAt->setText( tr( "Frame %1 · %2" ).arg( nFrame + 1 ).arg( Seconds( AnimationLength( std::span{ m_Delays }.first( static_cast<std::size_t>( nFrame ) ) ) ) ) );
		m_pSeekTimer->start();
	} );
	connect( m_pTimeline, &CFrameTimeline::RangeChanged, this, &CFramesDialog::SetRange );
	connect( m_pFirst, &QSpinBox::valueChanged, this, [ this ]( int nFirst ) { SetRange( nFirst - 1, std::max( nFirst, m_pLast->value() ) - 1 ); } );
	connect( m_pLast, &QSpinBox::valueChanged, this, [ this ]( int nLast ) { SetRange( std::min( nLast, m_pFirst->value() ) - 1, nLast - 1 ); } );
	connect( m_pStep, &QSpinBox::valueChanged, this, &CFramesDialog::Update );
	connect( m_pRate, &QDoubleSpinBox::valueChanged, this, &CFramesDialog::Update );
	for ( QCheckBox *pBox : { m_pSteady, m_pReverse, m_pBounce } )
	{
		connect( pBox, &QCheckBox::toggled, this, &CFramesDialog::Update );
	}
	if ( m_pSizeChoice )
	{
		connect( m_pSizeChoice, &CTextureSizeChoice::Changed, this, &CFramesDialog::Update );
	}
	connect( m_pPlay, &QPushButton::toggled, this, [ this ]( bool bPlay ) {
		// The button says what a click does: Play while stopped, Pause while playing.
		m_pPlay->setText( bPlay ? tr( "Pause" ) : tr( "Play" ) );
		m_nPlaying = 0;
		if ( bPlay )
		{
			Step();
		}
		else
		{
			m_pPlayTimer->stop();
		}
	} );

	Update();
	m_pAt->setText( tr( "Frame %1 · %2" ).arg( 1 ).arg( Seconds( 0 ) ) );
	ShowFrame( 0 );
}

//-----------------------------------------------------------------------------
// Purpose: The kept stretch, the same in the timeline and the boxes.
//-----------------------------------------------------------------------------
void CFramesDialog::SetRange( int nFirst, int nLast )
{
	m_pTimeline->SetRange( nFirst, nLast );
	{
		const QSignalBlocker firstBlocker( m_pFirst );
		const QSignalBlocker lastBlocker( m_pLast );
		m_pFirst->setValue( m_pTimeline->GetFirst() + 1 );
		m_pLast->setValue( m_pTimeline->GetLast() + 1 );
	}
	Update();
}

//-----------------------------------------------------------------------------
// Purpose: The choices as a pick of frames (counted from 0).
//-----------------------------------------------------------------------------
FramePick_t CFramesDialog::GetPick() const
{
	FramePick_t pick;
	pick.m_nFirst = m_pTimeline->GetFirst();
	pick.m_nLast = m_pTimeline->GetLast();
	pick.m_nStep = m_pStep->value();
	pick.m_flRate = m_pSteady->isChecked() ? static_cast<float>( m_pRate->value() ) : 0.0f;
	pick.m_bReverse = m_pReverse->isChecked();
	pick.m_bPingPong = m_pBounce->isChecked();
	return pick;
}

//-----------------------------------------------------------------------------
// Purpose: The frames the choices keep, in the texture's order, and their rate.
//-----------------------------------------------------------------------------
PickedFrames_t CFramesDialog::GetPicked() const
{
	return PickFrames( m_Delays, GetPick() );
}

//-----------------------------------------------------------------------------
// Purpose: The Size row's choices (the defaults for anything but a video).
//-----------------------------------------------------------------------------
BuildOptions_t CFramesDialog::GetSizeOptions() const
{
	BuildOptions_t options;
	if ( m_pSizeChoice )
	{
		m_pSizeChoice->ApplyTo( options );
	}
	return options;
}

//-----------------------------------------------------------------------------
// Purpose: The size the frames come out at: a video's sized by the choices, others as they are.
//-----------------------------------------------------------------------------
QSize CFramesDialog::GetFrameSize() const
{
	if ( !m_pSizeChoice )
	{
		return m_Size;
	}
	const auto [ nWidth, nHeight ] = TargetSizes( m_Size.width(), m_Size.height(), GetSizeOptions() );
	return { nWidth, nHeight };
}

//-----------------------------------------------------------------------------
// Purpose: Frame i, from the cache when it has been seen; a video's cache stays small.
//-----------------------------------------------------------------------------
QImage CFramesDialog::FrameAt( int nFrame )
{
	if ( const auto it = m_Cache.find( nFrame ); it != m_Cache.end() )
	{
		return it->second;
	}
	QImage image = m_pfnFrameAt ? m_pfnFrameAt( nFrame ) : QImage{};
	if ( m_bVideo )
	{
		if ( m_Cache.size() >= VIDEO_CACHE )
		{
			m_Cache.erase( m_Cache.begin() );
		}
		m_Cache[ nFrame ] = image;
	}
	return image;
}

//-----------------------------------------------------------------------------
// Purpose: One frame in the preview, scaled to fit.
//-----------------------------------------------------------------------------
void CFramesDialog::ShowFrame( int nFrame )
{
	const QImage image = FrameAt( nFrame );
	if ( image.isNull() )
	{
		m_pPreview->setText( tr( "(no picture)" ) );
		return;
	}
	m_pPreview->setPixmap( QPixmap::fromImage( image.scaled( QSize{ std::max( PREVIEW_WIDTH, m_pPreview->width() ), PREVIEW_HEIGHT } - QSize{ 8, 8 }, Qt::KeepAspectRatio, Qt::SmoothTransformation ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The next kept frame of a play-through, at the kept rate.
//-----------------------------------------------------------------------------
void CFramesDialog::Step()
{
	const PickedFrames_t picked = GetPicked();
	if ( picked.m_Frames.empty() )
	{
		return;
	}
	m_nPlaying %= static_cast<int>( picked.m_Frames.size() );
	const int nFrame = picked.m_Frames[ static_cast<std::size_t>( m_nPlaying ) ];
	ShowFrame( nFrame );
	m_pTimeline->SetAt( nFrame );
	m_pAt->setText( tr( "Frame %1" ).arg( nFrame + 1 ) );
	m_nPlaying++;
	m_pPlayTimer->start( static_cast<int>( 1000.0f / std::max( 0.5f, picked.m_flRate ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The controls that apply, and the details: how many frames at what rate and for how
//          long, then their size and about how big the texture gets.
//-----------------------------------------------------------------------------
void CFramesDialog::Update()
{
	m_pStep->setEnabled( !m_pSteady->isChecked() );
	m_pRate->setEnabled( m_pSteady->isChecked() );
	const PickedFrames_t picked = GetPicked();
	const int nKept = static_cast<int>( picked.m_Frames.size() );
	const QSize size = GetFrameSize();
	// DXT5 is a byte a pixel; mipmaps add a third.
	const double flMegabytes = static_cast<double>( size.width() ) * size.height() * nKept * 4.0 / 3.0 / ( 1024.0 * 1024.0 );
	const double flMs = picked.m_flRate > 0.0f ? nKept * 1000.0 / picked.m_flRate : 0.0;
	m_pCount->setText( tr( "%n frame(s) @ %1 fps, %2", nullptr, nKept ).arg( QLocale{}.toString( picked.m_flRate, 'f', 1 ), Seconds( flMs ) ) );
	m_pBytes->setText( tr( "%1×%2, about %3 MB as DXT5" ).arg( size.width() ).arg( size.height() ).arg( QLocale{}.toString( flMegabytes, 'f', 1 ) ) );
	m_pWarning->setVisible( flMegabytes > BIG_MEGABYTES );
	m_pCount->parentWidget()->setToolTip( tr( "In a material, the AnimatedTexture proxy plays it: animatedtextureframerate %1" ).arg( std::lround( picked.m_flRate ) ) );
}
