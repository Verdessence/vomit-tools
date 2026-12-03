//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See FileViews.h.
//
//===========================================================================//
#include "FileViews.h"

#include "TickingText.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <QCollator>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QFontDatabase>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QListWidget>
#include <QLocale>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QStringDecoder>
#include <QStyle>
#include <QTabWidget>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "ImageFiles.h"
#include "MaterialView.h"
#include "ScriptEditor.h"
#include "CodeEdit.h"
#include "SoundPlayer.h"
#include "audio/Audio.h"
#include "dmx/Dmx.h"
#include "kv1/Kv1.h"
#include "sound/Wav.h"
#include "vfs/Package.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString Qs( std::string_view szText )
{
	return QString::fromUtf8( szText.data(), static_cast<qsizetype>( szText.size() ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QPlainTextEdit *MakeTextView( const QString &szText )
{
	auto *pView = new QPlainTextEdit;
	pView->setReadOnly( true );
	pView->setLineWrapMode( QPlainTextEdit::NoWrap );
	pView->setFont( QFontDatabase::systemFont( QFontDatabase::FixedFont ) );
	pView->setTabStopDistance( QFontMetricsF{ pView->font() }.horizontalAdvance( u' ' ) * 4 );
	pView->setPlainText( szText );
	pView->setAcceptDrops( false ); // dropped files go to the main window, which opens them
	return pView;
}

// The decoded sound's envelope, with the loop point marked: the peaks faint and the RMS (how
// loud it sounds) strong over them, as audio editors draw it, so a busy sound doesn't read as a
// solid block at full scale.
class CWaveformView : public QWidget
{
public:
	CWaveformView( std::shared_ptr<const vt::audio::CClip> pClip, QWidget *pParent = nullptr )
		: QWidget( pParent )
	{
		setMinimumHeight( 120 );
		setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Expanding );
		setObjectName( QStringLiteral( "waveform" ) );
		// It covers itself whole: what is behind it (a frame a style may draw from pictures,
		// slowly) needn't be painted again each time the playhead moves.
		setAttribute( Qt::WA_OpaquePaintEvent );
		if ( !pClip )
		{
			return;
		}
		// Peaks and squares per bucket; painting joins buckets per pixel column.
		constexpr std::size_t nBUCKETS = 4000;
		const std::uint64_t nFrames = pClip->GetFrames();
		m_Peaks.assign( std::min<std::uint64_t>( nBUCKETS, nFrames ), { 0.0f, 0.0f } );
		m_Squares.assign( m_Peaks.size(), { 0.0, 0 } );
		for ( std::uint64_t nFrame = 0; nFrame < nFrames; nFrame++ )
		{
			const std::size_t nBucket = static_cast<std::size_t>( nFrame * m_Peaks.size() / nFrames );
			auto &[ low, high ] = m_Peaks[ nBucket ];
			auto &[ flSum, nCount ] = m_Squares[ nBucket ];
			for ( std::uint32_t c = 0; c < pClip->m_nChannels; c++ )
			{
				const float flSample = pClip->m_Samples[ nFrame * pClip->m_nChannels + c ];
				low = std::min( low, flSample );
				high = std::max( high, flSample );
				flSum += static_cast<double>( flSample ) * flSample;
				nCount++;
			}
		}
		if ( pClip->m_LoopStart )
		{
			m_Loop = static_cast<double>( *pClip->m_LoopStart ) / static_cast<double>( nFrames );
		}
	}

	// Where playback is, 0-1 across the sound; nullopt hides the playhead. Only the strip the
	// playhead crossed is painted again.
	void SetPlayhead( std::optional<double> fraction )
	{
		if ( fraction == m_Playhead )
		{
			return;
		}
		const int nOld = PlayedWidth();
		m_Playhead = fraction;
		const int nNew = PlayedWidth();
		if ( nOld == nNew )
		{
			return;
		}
		// -1 (no playhead) is a line at 0 to take away or draw.
		const int nLeft = std::max( 0, std::min( nOld, nNew ) );
		const int nRight = std::max( nOld, nNew );
		update( QRect{ nLeft - 2, 0, nRight - nLeft + 5, height() } );
	}
	// Called with the 0-1 position clicked.
	std::function<void( double )> m_pfnOnSeek;

protected:
	void paintEvent( QPaintEvent *pEvent ) override
	{
		// Drawing the waveform is thousands of lines: it is drawn once per size and palette, with
		// and without the played part's shading, and copied from there.
		const qreal flRatio = devicePixelRatioF();
		if ( m_Plain.size() != size() * flRatio || m_nPaletteKey != palette().cacheKey() )
		{
			m_Plain = Render( false );
			m_Shaded = Render( true );
			m_nPaletteKey = palette().cacheKey();
		}
		QPainter painter{ this };
		const QRect area = pEvent->rect();
		const int nPlayed = PlayedWidth();
		const QRect played = area.intersected( QRect{ 0, 0, std::max( 0, nPlayed ), height() } );
		const QRect rest = area.intersected( QRect{ std::max( 0, nPlayed ), 0, width(), height() } );
		const auto copy = [ & ]( const QRect &part, const QPixmap &from ) {
			if ( !part.isEmpty() )
				painter.drawPixmap( part, from, QRectF{ part.topLeft() * flRatio, part.size() * flRatio } );
		};
		copy( played, m_Shaded );
		copy( rest, m_Plain );
		if ( nPlayed >= 0 )
		{
			painter.setPen( QPen{ palette().color( QPalette::Text ), 2 } );
			painter.drawLine( nPlayed, 0, nPlayed, height() );
		}
	}

	void mousePressEvent( QMouseEvent *pEvent ) override
	{
		if ( pEvent->button() == Qt::LeftButton && m_pfnOnSeek && !m_Peaks.empty() && width() > 0 )
		{
			m_pfnOnSeek( std::clamp( pEvent->position().x() / width(), 0.0, 1.0 ) );
		}
	}

private:
	[[nodiscard]] int PlayedWidth() const { return m_Playhead ? static_cast<int>( *m_Playhead * width() ) : -1; }

	// The waveform at the widget's size, the whole width shaded as played when bShaded.
	[[nodiscard]] QPixmap Render( bool bShaded ) const
	{
		QPixmap pixmap{ size() * devicePixelRatioF() };
		pixmap.setDevicePixelRatio( devicePixelRatioF() );
		QPainter painter{ &pixmap };
		painter.fillRect( rect(), palette().base() );
		const int nMiddle = height() / 2;
		painter.setPen( palette().color( QPalette::Mid ) );
		painter.drawLine( 0, nMiddle, width(), nMiddle );
		if ( m_Peaks.empty() )
		{
			return pixmap;
		}
		// The part already played is shaded, as in Audacity.
		if ( bShaded )
		{
			QColor shade = palette().color( QPalette::Highlight );
			shade.setAlpha( 40 );
			painter.fillRect( rect(), shade );
		}
		// Full scale stops short of the edges, so a sound that peaks at it still has room.
		const double flScale = nMiddle * 0.9;
		const QColor strong = palette().color( QPalette::Highlight );
		QColor faint = strong;
		faint.setAlphaF( 0.45f );
		for ( int x = 0; x < width(); x++ )
		{
			const std::size_t nFirst = static_cast<std::size_t>( x ) * m_Peaks.size() / static_cast<std::size_t>( width() );
			const std::size_t nLast = std::max( nFirst + 1, static_cast<std::size_t>( x + 1 ) * m_Peaks.size() / static_cast<std::size_t>( width() ) );
			float flLow = 0;
			float flHigh = 0;
			double flSum = 0.0;
			std::uint64_t nCount = 0;
			for ( std::size_t i = nFirst; i < nLast && i < m_Peaks.size(); i++ )
			{
				flLow = std::min( flLow, m_Peaks[ i ].first );
				flHigh = std::max( flHigh, m_Peaks[ i ].second );
				flSum += m_Squares[ i ].first;
				nCount += m_Squares[ i ].second;
			}
			painter.setPen( faint );
			painter.drawLine( x, nMiddle - static_cast<int>( std::lround( flHigh * flScale ) ), x, nMiddle - static_cast<int>( std::lround( flLow * flScale ) ) );
			// The RMS within the peaks either side.
			const double flRms = nCount ? std::sqrt( flSum / static_cast<double>( nCount ) ) : 0.0;
			const int nUp = static_cast<int>( std::lround( std::min<double>( flRms, flHigh ) * flScale ) );
			const int nDown = static_cast<int>( std::lround( std::min<double>( flRms, -flLow ) * flScale ) );
			painter.setPen( strong );
			painter.drawLine( x, nMiddle - nUp, x, nMiddle + nDown );
		}
		if ( m_Loop )
		{
			const int x = static_cast<int>( *m_Loop * width() );
			painter.setPen( QPen{ QColor{ 230, 140, 20 }, 2 } );
			painter.drawLine( x, 0, x, height() );
			painter.drawText( x + 4, 14, QObject::tr( "loop" ) );
		}
		return pixmap;
	}

	std::vector<std::pair<float, float>> m_Peaks;
	std::vector<std::pair<double, std::uint64_t>> m_Squares; // each bucket's sum of squares, and how many
	std::optional<double> m_Loop;
	std::optional<double> m_Playhead;
	QPixmap m_Plain;
	QPixmap m_Shaded;
	qint64 m_nPaletteKey = 0;
};

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString FormatName( std::uint16_t nFormat )
{
	switch ( nFormat )
	{
		case 1: return QObject::tr( "PCM" );
		case 2: return QObject::tr( "Microsoft ADPCM" );
		case 3: return QObject::tr( "IEEE float" );
		case 0x11: return QObject::tr( "IMA ADPCM" );
		case 0x55: return QObject::tr( "MP3 in WAV" );
		default: return QObject::tr( "format %1" ).arg( nFormat );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A length of sound as people read it: seconds under a minute, then m:ss.ss, then
//          h:mm:ss once it runs past an hour.
//-----------------------------------------------------------------------------
QString FormatSoundTime( double flSeconds )
{
	flSeconds = std::max( 0.0, flSeconds );
	if ( flSeconds < 60.0 )
		return QCoreApplication::translate( "FileViews", "%1 s" ).arg( flSeconds, 0, 'f', 2 );
	if ( flSeconds < 3600.0 )
	{
		// Rounded first, so 59.999 shows as 1:00.00 rather than 0:60.00.
		const long long nCentis = std::llround( flSeconds * 100.0 );
		return QStringLiteral( "%1:%2.%3" ).arg( nCentis / 6000 ).arg( nCentis / 100 % 60, 2, 10, QLatin1Char( '0' ) ).arg( nCentis % 100, 2, 10, QLatin1Char( '0' ) );
	}
	const long long nWhole = std::llround( flSeconds );
	return QStringLiteral( "%1:%2:%3" ).arg( nWhole / 3600 ).arg( nWhole / 60 % 60, 2, 10, QLatin1Char( '0' ) ).arg( nWhole % 60, 2, 10, QLatin1Char( '0' ) );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CKeyValuesView::CKeyValuesView( const QString &szPath, std::span<const std::byte> bytes, QWidget *pParent )
	: QWidget( pParent )
{
	const std::string szText{ reinterpret_cast<const char *>( bytes.data() ), bytes.size() };
	const auto result = vt::kv1::Parse( szText );
	const auto nErrors = std::ranges::count_if( result.m_Diagnostics, []( const auto &d ) {
		return d.m_nSeverity == vt::kv1::Diagnostic_t::Severity_t::SEVERITY_ERROR;
	} );
	const auto nWarnings = static_cast<qsizetype>( result.m_Diagnostics.size() ) - nErrors;

	auto *pSummary = new QLabel( tr( "<b>%1</b> · %2 top-level entries · %3 errors, %4 warnings" )
			.arg( szPath.toHtmlEscaped() )
			.arg( result.m_Document.m_Roots.size() )
			.arg( nErrors )
			.arg( nWarnings ) );

	auto *pEditor = MakeTextView( Qs( szText ) );
	auto *pDiagnostics = new QListWidget;
	for ( const auto &d : result.m_Diagnostics )
	{
		const QString szSeverity = d.m_nSeverity == vt::kv1::Diagnostic_t::Severity_t::SEVERITY_ERROR ? tr( "error" ) : tr( "warning" );
		auto *pItem = new QListWidgetItem( QStringLiteral( "%1:%2  %3: %4" ).arg( d.m_nLine ).arg( d.m_nColumn ).arg( szSeverity, Qs( d.m_szMessage ) ), pDiagnostics );
		pItem->setData( Qt::UserRole, static_cast<int>( d.m_nLine ) );
	}
	connect( pDiagnostics, &QListWidget::itemActivated, pEditor, [ pEditor ]( QListWidgetItem *pItem ) {
		const QTextBlock block = pEditor->document()->findBlockByLineNumber( pItem->data( Qt::UserRole ).toInt() - 1 );
		pEditor->setTextCursor( QTextCursor{ block } );
		pEditor->centerCursor();
		pEditor->setFocus();
	} );
	pDiagnostics->setVisible( !result.m_Diagnostics.empty() );

	auto *pSplitter = new QSplitter( Qt::Vertical );
	pSplitter->addWidget( pEditor );
	pSplitter->addWidget( pDiagnostics );
	pSplitter->setStretchFactor( 0, 4 );
	pSplitter->setStretchFactor( 1, 1 );

	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->addWidget( pSummary );
	pLayout->addWidget( pSplitter );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CDmxView::CDmxView( const QString &szPath, std::span<const std::byte> bytes, QWidget *pParent )
	: QWidget( pParent )
{
	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );

	const auto result = vt::dmx::Read( bytes );
	if ( !result.m_Document )
	{
		pLayout->addWidget( new QLabel( tr( "<b>%1</b> · could not read: %2" ).arg( szPath.toHtmlEscaped(), Qs( result.m_szError ).toHtmlEscaped() ) ) );
		pLayout->addStretch();
		return;
	}
	const vt::dmx::Document_t &doc = *result.m_Document;

	pLayout->addWidget( new QLabel( tr( "<b>%1</b> · binary %2, format %3 %4 · %5 elements" )
			.arg( szPath.toHtmlEscaped() )
			.arg( doc.m_nEncodingVersion )
			.arg( Qs( doc.m_szFormat ) )
			.arg( doc.m_nFormatVersion )
			.arg( doc.m_Elements.size() ) ) );

	auto *pTree = new QTreeWidget;
	pTree->setHeaderLabels( { tr( "Name" ), tr( "Type" ), tr( "Value" ) } );
	pTree->setUniformRowHeights( true );

	// Each element is expanded once, at its shallowest reference (found breadth-first), so particle
	// systems sit in the root's list rather than under whichever system uses them as a child.
	// Every other reference just points at it.
	struct Home_t
	{
		std::int32_t m_nElement = -1;
		const vt::dmx::Attribute_t *m_pAttribute = nullptr;
		std::size_t m_nPosition = 0;
	};
	std::vector<std::optional<Home_t>> homes( doc.m_Elements.size() );
	std::deque<std::int32_t> queue;
	if ( !doc.m_Elements.empty() )
	{
		homes[ 0 ] = Home_t{};
		queue.push_back( 0 );
	}
	while ( !queue.empty() )
	{
		const std::int32_t nIndex = queue.front();
		queue.pop_front();
		for ( const vt::dmx::Attribute_t &attribute : doc.m_Elements[ static_cast<std::size_t>( nIndex ) ].m_Attributes )
		{
			const auto claim = [ & ]( const vt::dmx::CElementRef &ref, std::size_t nPosition ) {
				if ( ref.m_nIndex >= 0 && !homes[ static_cast<std::size_t>( ref.m_nIndex ) ] )
				{
					homes[ static_cast<std::size_t>( ref.m_nIndex ) ] = Home_t{ nIndex, &attribute, nPosition };
					queue.push_back( ref.m_nIndex );
				}
			};
			if ( const auto *pRef = std::get_if<vt::dmx::CElementRef>( &attribute.m_Value ) )
			{
				claim( *pRef, 0 );
			}
			else if ( const auto *pRefs = std::get_if<std::vector<vt::dmx::CElementRef>>( &attribute.m_Value ) )
			{
				for ( std::size_t i = 0; i < pRefs->size(); i++ )
				{
					claim( ( *pRefs )[ i ], i );
				}
			}
		}
	}
	const auto isHome = [ &homes ]( std::int32_t nIndex, std::int32_t nOwner, const vt::dmx::Attribute_t &attribute, std::size_t nPosition ) {
		const auto &home = homes[ static_cast<std::size_t>( nIndex ) ];
		return home && home->m_nElement == nOwner && home->m_pAttribute == &attribute && home->m_nPosition == nPosition;
	};

	std::function<void( QTreeWidgetItem *, std::int32_t, const QString &, bool )> pfnAddElement;
	pfnAddElement = [ & ]( QTreeWidgetItem *pItem, std::int32_t nIndex, const QString &szLabel, bool bExpand ) {
		const vt::dmx::CElement &element = doc.m_Elements[ static_cast<std::size_t>( nIndex ) ];
		pItem->setText( 0, szLabel.isEmpty() ? Qs( element.m_szName ) : QStringLiteral( "%1: %2" ).arg( szLabel, Qs( element.m_szName ) ) );
		pItem->setText( 1, Qs( element.m_szType ) );
		if ( !bExpand )
		{
			pItem->setText( 2, tr( "→ element #%1" ).arg( nIndex ) );
			return;
		}
		for ( const vt::dmx::Attribute_t &attribute : element.m_Attributes )
		{
			const auto *pRef = std::get_if<vt::dmx::CElementRef>( &attribute.m_Value );
			if ( pRef && pRef->m_nIndex >= 0 )
			{
				pfnAddElement( new QTreeWidgetItem( pItem ), pRef->m_nIndex, Qs( attribute.m_szName ), isHome( pRef->m_nIndex, nIndex, attribute, 0 ) );
				continue;
			}
			auto *pRow = new QTreeWidgetItem( pItem, { Qs( attribute.m_szName ), Qs( vt::dmx::TypeName( attribute.m_nType ) ) } );
			const auto *pRefs = std::get_if<std::vector<vt::dmx::CElementRef>>( &attribute.m_Value );
			if ( !pRefs )
			{
				pRow->setText( 2, Qs( vt::dmx::ValueText( attribute.m_Value ) ) );
				continue;
			}
			pRow->setText( 2, tr( "%n element(s)", nullptr, static_cast<int>( pRefs->size() ) ) );
			for ( std::size_t i = 0; i < pRefs->size(); i++ )
			{
				const QString szPosition = QStringLiteral( "[%1]" ).arg( i );
				const vt::dmx::CElementRef &child = ( *pRefs )[ i ];
				if ( child.m_nIndex >= 0 )
				{
					pfnAddElement( new QTreeWidgetItem( pRow ), child.m_nIndex, szPosition, isHome( child.m_nIndex, nIndex, attribute, i ) );
				}
				else
				{
					new QTreeWidgetItem( pRow, { szPosition, QStringLiteral( "element" ), Qs( vt::dmx::ValueText( vt::dmx::Value_t{ child } ) ) } );
				}
			}
		}
	};
	if ( !doc.m_Elements.empty() )
	{
		pfnAddElement( new QTreeWidgetItem( pTree ), 0, {}, true );
	}
	for ( std::size_t i = 0; i < doc.m_Elements.size(); i++ )
	{
		if ( !homes[ i ] )
		{
			pfnAddElement( new QTreeWidgetItem( pTree ), static_cast<std::int32_t>( i ), tr( "unreferenced" ), true );
		}
	}
	pTree->expandToDepth( 1 );
	pTree->resizeColumnToContents( 0 );
	pTree->resizeColumnToContents( 1 );

	auto *pTabs = new QTabWidget;
	pTabs->addTab( pTree, tr( "Elements" ) );
	pTabs->addTab( MakeTextView( Qs( vt::dmx::WriteKeyValues2( doc ) ) ), tr( "keyvalues2" ) );
	pLayout->addWidget( pTabs );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CAudioView::CAudioView( const QString &szPath, const QString &szSource, std::span<const std::byte> bytes, CSoundPlayer *pPlayer, QWidget *pParent )
	: QWidget( pParent )
{
	std::string szError;
	// Huge files (music) are decoded only when played, not just for the picture.
	const auto pClip = bytes.size() <= 64u * 1024 * 1024 ? vt::audio::Decode( bytes, &szError ) : nullptr;
	const auto info = vt::sound::ReadWavInfo( bytes );

	QStringList details;
	if ( info )
	{
		details << QStringLiteral( "%1, %2-bit, %3 Hz, %4" ).arg( FormatName( info->m_nFormat ) ).arg( info->m_nBitsPerSample ).arg( info->m_nSampleRate ).arg( info->m_nChannels == 1 ? tr( "mono" ) : tr( "%n channel(s)", nullptr, info->m_nChannels ) );
	}
	else if ( pClip )
	{
		details << QStringLiteral( "MP3, %1 Hz, %2" ).arg( pClip->m_nSampleRate ).arg( pClip->m_nChannels == 1 ? tr( "mono" ) : tr( "stereo" ) );
	}
	if ( pClip )
	{
		details << FormatSoundTime( pClip->GetSeconds() );
		if ( pClip->m_LoopStart )
		{
			details << tr( "loops from %1" ).arg( FormatSoundTime( static_cast<double>( *pClip->m_LoopStart ) / pClip->m_nSampleRate ) );
		}
	}
	else if ( !szError.empty() )
	{
		details << tr( "can't decode: %1" ).arg( QString::fromStdString( szError ) );
	}

	auto *pLayout = new QVBoxLayout( this );
	auto *pTitle = new QLabel( tr( "<b>%1</b>%2" ).arg( szPath.toHtmlEscaped(), szSource.isEmpty() ? QString{} : tr( " · read from %1" ).arg( szSource.toHtmlEscaped() ) ) );
	pTitle->setWordWrap( true );
	pLayout->addWidget( pTitle );
	pLayout->addWidget( new QLabel( details.join( QStringLiteral( " · " ) ) ) );

	auto *pWaveform = new CWaveformView( pClip );
	if ( pPlayer )
	{
		const auto pData = std::make_shared<std::vector<std::byte>>( bytes.begin(), bytes.end() );
		const double flDuration = pClip ? pClip->GetSeconds() : 0.0; // 0 for files too big to decode up front
		auto *pButtons = new QHBoxLayout;
		pButtons->setSpacing( 2 );
		const auto button = [ pButtons ]( const QString &szSymbol, const QString &szName, const char *pszObject ) {
			auto *pButton = new QToolButton;
			pButton->setText( szSymbol );
			pButton->setToolTip( szName );
			pButton->setAccessibleName( szName );
			pButton->setObjectName( QString::fromLatin1( pszObject ) );
			pButton->setAutoRaise( true );
			pButtons->addWidget( pButton );
			return pButton;
		};
		QToolButton *pPlay = button( QStringLiteral( "▶" ), tr( "Play" ), "audioPlay" );
		QToolButton *pPause = button( QStringLiteral( "❚❚" ), tr( "Pause" ), "audioPause" );
		QToolButton *pStop = button( QStringLiteral( "■" ), tr( "Stop" ), "audioStop" );
		QToolButton *pLoop = button( QStringLiteral( "⟳" ), tr( "Loop the way playlooping does: from the loop point (or the start) to the end" ), "audioLoop" );
		pLoop->setCheckable( true );
		pPause->setEnabled( false );
		auto *pTime = new CTickingText( QStringLiteral( "000:00.00 / 000:00.00" ) );
		pTime->setObjectName( QStringLiteral( "audioTime" ) );
		pWaveform->setToolTip( tr( "Click to play from that point" ) );
		pWaveform->setCursor( Qt::PointingHandCursor );

		// The playhead follows the voice this view started, until it ends or another sound replaces it.
		struct Playback_t
		{
			vt::audio::CEngine::Voice_t m_nVoice = 0;
		};
		const auto pState = std::make_shared<Playback_t>();
		const auto isOurs = [ pPlayer, pState ] { return pState->m_nVoice != 0 && pPlayer->GetLastVoice() == pState->m_nVoice; };
		auto *pTimer = new QTimer( this );
		pTimer->setInterval( 30 );
		const auto clock = []( double flSeconds ) {
			return QStringLiteral( "%1:%2" ).arg( static_cast<int>( flSeconds ) / 60 ).arg( std::fmod( flSeconds, 60.0 ), 5, 'f', 2, u'0' );
		};
		const auto showTime = [ pTime, clock, flDuration ]( std::optional<double> at ) {
			const QString szNow = at ? clock( *at ) : QStringLiteral( "–:––.––" );
			pTime->SetText( flDuration > 0 ? QStringLiteral( "%1 / %2" ).arg( szNow, clock( flDuration ) ) : szNow );
		};
		showTime( std::nullopt );
		// The clip the waveform was drawn from plays: Play doesn't decode the file again.
		const auto begin = [ pPlayer, szPath, pData, pClip, pState, pTimer, pLoop, pPause ]( double flFrom ) {
			if ( pClip ? pPlayer->PlayClip( szPath, pClip, pLoop->isChecked(), flFrom ) : pPlayer->PlayData( szPath, *pData, pLoop->isChecked(), flFrom ) )
			{
				pState->m_nVoice = pPlayer->GetLastVoice();
				pPause->setEnabled( true );
				pTimer->start();
			}
		};
		connect( pTimer, &QTimer::timeout, this, [ pPlayer, pState, pTimer, pWaveform, pPause, showTime, flDuration ] {
			const auto at = pPlayer->Position( pState->m_nVoice );
			if ( !at )
			{
				pState->m_nVoice = 0;
				pTimer->stop();
				pPause->setEnabled( false );
				pWaveform->SetPlayhead( std::nullopt );
				showTime( std::nullopt );
				return;
			}
			pWaveform->SetPlayhead( flDuration > 0 ? std::optional{ std::min( *at / flDuration, 1.0 ) } : std::nullopt );
			showTime( *at );
		} );
		// Play goes on from a pause; otherwise it starts from the top.
		connect( pPlay, &QToolButton::clicked, this, [ pPlayer, isOurs, begin ] {
			if ( isOurs() && pPlayer->IsPaused() )
				pPlayer->SetPaused( false );
			else
				begin( 0.0 );
		} );
		connect( pPause, &QToolButton::clicked, this, [ pPlayer, isOurs ] {
			if ( isOurs() )
				pPlayer->SetPaused( !pPlayer->IsPaused() );
		} );
		connect( pStop, &QToolButton::clicked, pPlayer, &CSoundPlayer::Stop );
		connect( pLoop, &QToolButton::toggled, this, [ pPlayer, isOurs ]( bool bLoop ) {
			if ( isOurs() )
				pPlayer->SetLooping( bLoop );
		} );
		pWaveform->m_pfnOnSeek = [ begin, flDuration ]( double flFraction ) { begin( flFraction * flDuration ); };
		pButtons->addSpacing( 12 );
		pButtons->addWidget( pTime );
		pButtons->addStretch();
		pLayout->addLayout( pButtons );
	}
	pLayout->addWidget( pWaveform, 1 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CFileInfoView::CFileInfoView( const QString &szPath, const QString &szSource, std::size_t nSize, QWidget *pParent )
	: QWidget( pParent )
{
	auto *pLayout = new QVBoxLayout( this );
	pLayout->addWidget( new QLabel( tr( "<b>%1</b><br>Read from %2<br>%3" )
			.arg( szPath.toHtmlEscaped(), szSource.toHtmlEscaped(), QLocale{}.formattedDataSize( static_cast<qint64>( nSize ) ) ) ) );
	pLayout->addWidget( new QLabel( tr( "No viewer for this file type yet." ) ) );
	pLayout->addStretch();
}

//-----------------------------------------------------------------------------
// Purpose: Builds the folders from the entries' paths, each folder's size the sum of what is in
//          it, folders before files.
//-----------------------------------------------------------------------------
CPackageTreeView::CPackageTreeView( const QString &szName, const vt::vfs::CPackage &package, QWidget *pParent )
	: QWidget( pParent )
{
	enum
	{
		ROLE_PATH = Qt::UserRole,
		ROLE_SIZE,
		ROLE_COUNT,
	};
	const QLocale locale;
	const auto &entries = package.GetEntries();
	auto *pLayout = new QVBoxLayout( this );
	auto *pSummary = new QLabel( entries.empty() ? tr( "<b>%1</b> · %2 · nothing packed in it" ).arg( szName.toHtmlEscaped(), QString::fromStdString( package.GetFormat() ) )
												 : tr( "<b>%1</b> · %2 · %n packed file(s), %3", nullptr, static_cast<int>( entries.size() ) )
													   .arg( szName.toHtmlEscaped(), QString::fromStdString( package.GetFormat() ), locale.formattedDataSize( static_cast<qint64>( package.GetTotalSize() ) ) ) );
	pSummary->setObjectName( QStringLiteral( "packageSummary" ) );
	pSummary->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	pLayout->addWidget( pSummary );
	if ( entries.empty() )
	{
		pLayout->addStretch();
		return;
	}

	auto *pTree = new QTreeWidget;
	pTree->setObjectName( QStringLiteral( "packageTree" ) );
	pTree->setColumnCount( 2 );
	pTree->setHeaderLabels( { tr( "Name" ), tr( "Size" ) } );
	pTree->setUniformRowHeights( true );
	pTree->setTextElideMode( Qt::ElideMiddle );
	pTree->setToolTip( tr( "Double-click a file to open the archive on it" ) );
	const QIcon folderIcon = style()->standardIcon( QStyle::SP_DirIcon );
	const QIcon fileIcon = style()->standardIcon( QStyle::SP_FileIcon );
	QHash<QString, QTreeWidgetItem *> folders;
	const std::function<QTreeWidgetItem *( const QString & )> folderFor = [ & ]( const QString &szFolder ) -> QTreeWidgetItem * {
		if ( szFolder.isEmpty() )
			return pTree->invisibleRootItem();
		if ( QTreeWidgetItem *pFound = folders.value( szFolder.toLower() ) )
			return pFound;
		const qsizetype nSlash = szFolder.lastIndexOf( u'/' );
		QTreeWidgetItem *pParentItem = folderFor( nSlash < 0 ? QString{} : szFolder.left( nSlash ) );
		auto *pItem = new QTreeWidgetItem( pParentItem, { szFolder.mid( nSlash + 1 ) } );
		pItem->setIcon( 0, folderIcon );
		pItem->setData( 1, ROLE_SIZE, 0.0 );
		pItem->setData( 1, ROLE_COUNT, 0 );
		folders.insert( szFolder.toLower(), pItem );
		return pItem;
	};
	for ( const vt::vfs::PackageEntry_t &entry : entries )
	{
		const QString szPath = QString::fromStdString( entry.m_szPath );
		const qsizetype nSlash = szPath.lastIndexOf( u'/' );
		QTreeWidgetItem *pFolder = folderFor( nSlash < 0 ? QString{} : szPath.left( nSlash ) );
		auto *pItem = new QTreeWidgetItem( pFolder, { szPath.mid( nSlash + 1 ), locale.formattedDataSize( static_cast<qint64>( entry.m_nSize ) ) } );
		pItem->setIcon( 0, fileIcon );
		pItem->setData( 0, ROLE_PATH, szPath );
		pItem->setTextAlignment( 1, Qt::AlignRight | Qt::AlignVCenter );
		for ( QTreeWidgetItem *pUp = pFolder; pUp && pUp != pTree->invisibleRootItem(); pUp = pUp->parent() )
		{
			pUp->setData( 1, ROLE_SIZE, pUp->data( 1, ROLE_SIZE ).toDouble() + static_cast<double>( entry.m_nSize ) );
			pUp->setData( 1, ROLE_COUNT, pUp->data( 1, ROLE_COUNT ).toInt() + 1 );
		}
	}
	// Folders first, each level by name with numbers in order (sp_2 before sp_10); a folder's size
	// is what it holds.
	QCollator collator;
	collator.setNumericMode( true );
	collator.setCaseSensitivity( Qt::CaseInsensitive );
	const std::function<void( QTreeWidgetItem * )> tidy = [ & ]( QTreeWidgetItem *pItem ) {
		QList<QTreeWidgetItem *> children = pItem->takeChildren();
		std::ranges::stable_sort( children, [ &collator ]( const QTreeWidgetItem *a, const QTreeWidgetItem *b ) {
			const bool bFolderA = a->childCount() > 0, bFolderB = b->childCount() > 0;
			if ( bFolderA != bFolderB )
				return bFolderA;
			return collator.compare( a->text( 0 ), b->text( 0 ) ) < 0;
		} );
		pItem->addChildren( children );
		for ( QTreeWidgetItem *pChild : children )
		{
			if ( pChild->childCount() == 0 )
				continue;
			pChild->setText( 1, locale.formattedDataSize( static_cast<qint64>( pChild->data( 1, ROLE_SIZE ).toDouble() ) ) );
			pChild->setTextAlignment( 1, Qt::AlignRight | Qt::AlignVCenter );
			pChild->setToolTip( 0, tr( "%n file(s)", nullptr, pChild->data( 1, ROLE_COUNT ).toInt() ) );
			tidy( pChild );
		}
	};
	tidy( pTree->invisibleRootItem() );
	// A map packs a handful of folders: open them, unless there are hundreds of files.
	if ( entries.size() <= 200 )
		pTree->expandAll();
	else
		pTree->expandToDepth( 0 );
	pTree->header()->setStretchLastSection( false );
	pTree->header()->setSectionResizeMode( 0, QHeaderView::Stretch );
	pTree->header()->setSectionResizeMode( 1, QHeaderView::ResizeToContents );
	connect( pTree, &QTreeWidget::itemActivated, this, [ this ]( QTreeWidgetItem *pItem ) {
		const QString szPath = pItem->data( 0, ROLE_PATH ).toString();
		if ( !szPath.isEmpty() )
			emit FileActivated( szPath );
	} );
	pLayout->addWidget( pTree, 1 );
}

namespace
{

// An image scaled to fit (never enlarged past twice its size), centred, over a checkerboard.
class CFittedImage : public QWidget
{
public:
	explicit CFittedImage( QImage image )
		: m_Image( std::move( image ) )
	{
		setMinimumSize( 64, 64 );
	}

protected:
	void paintEvent( QPaintEvent * ) override
	{
		QPainter painter( this );
		const QSize fitted = m_Image.size().scaled( size().boundedTo( m_Image.size() * 2 ), Qt::KeepAspectRatio );
		const QRect target{ QPoint{ ( width() - fitted.width() ) / 2, ( height() - fitted.height() ) / 2 }, fitted };
		for ( int y = target.top(); y < target.bottom(); y += 8 )
		{
			for ( int x = target.left(); x < target.right(); x += 8 )
			{
				const QRect cell = QRect( x, y, 8, 8 ).intersected( target );
				painter.fillRect( cell, ( ( x - target.left() ) / 8 + ( y - target.top() ) / 8 ) % 2 ? QColor( 200, 200, 200 ) : QColor( 240, 240, 240 ) );
			}
		}
		painter.setRenderHint( QPainter::SmoothPixmapTransform, fitted.width() < m_Image.width() );
		painter.drawImage( target, m_Image );
	}

private:
	QImage m_Image;
};

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CImageView::CImageView( const QString &szPath, const QString &szSource, std::span<const std::byte> bytes, QWidget *pParent )
	: QWidget( pParent )
{
	QString szError;
	const auto image = DecodeImageFile( szPath, bytes, &szError );
	auto *pLayout = new QVBoxLayout( this );
	auto *pTitle = new QLabel( tr( "<b>%1</b>%2" ).arg( szPath.toHtmlEscaped(), szSource.isEmpty() ? QString{} : tr( " · read from %1" ).arg( szSource.toHtmlEscaped() ) ) );
	pTitle->setWordWrap( true );
	pLayout->addWidget( pTitle );
	auto *pDetails = new QLabel( image ? DescribeImageFile( szPath, bytes ) : tr( "can't decode: %1" ).arg( szError ) );
	pDetails->setWordWrap( true );
	pDetails->setTextInteractionFlags( Qt::TextSelectableByMouse );
	pLayout->addWidget( pDetails );
	if ( image )
	{
		pLayout->addWidget( new CFittedImage( ToQImage( *image ) ), 1 );
	}
	else
	{
		pLayout->addStretch();
	}
}

namespace
{

// What a text preview shows at most; a longer file shows its start.
constexpr std::size_t TEXT_PREVIEW_BYTES = std::size_t{ 2 } << 20;
// How much of a file is looked at to tell whether it is text.
constexpr std::size_t TEXT_SNIFF_BYTES = 8192;

// Text files by extension, shown as text without looking: scripts and configs, the
// compilers' inputs, logs and notes.
constexpr std::string_view TEXT_EXTENSIONS[] = { "cfg", "nut", "lua", "sp", "inc", "md", "log", "json", "ini", "xml", "fgd", "qc", "qci", "smd", "vmf", "vmx", "vmm",
	"lst", "rad", "bat", "sh", "csv", "yml", "yaml", "toml", "vcd", "manifest", "gam", "rc", "nfo", "html", "htm", "css", "js", "py" };

//-----------------------------------------------------------------------------
// Purpose: A .txt (or .res...) holding KeyValues: a block somewhere in it. A readme has none.
//-----------------------------------------------------------------------------
bool LooksLikeKeyValues( std::span<const std::byte> bytes )
{
	const std::string_view szText{ reinterpret_cast<const char *>( bytes.data() ), std::min( bytes.size(), TEXT_PREVIEW_BYTES ) };
	return szText.find( '{' ) != std::string_view::npos && szText.find( '}' ) != std::string_view::npos;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Text has no NULs (but UTF-16's, after its byte order mark) and few control
//          characters other than tabs and line ends.
//-----------------------------------------------------------------------------
bool LooksLikeText( std::span<const std::byte> bytes )
{
	if ( bytes.empty() )
	{
		return false;
	}
	const QByteArray head( reinterpret_cast<const char *>( bytes.data() ), static_cast<qsizetype>( std::min( bytes.size(), TEXT_SNIFF_BYTES ) ) );
	if ( head.startsWith( "\xFF\xFE" ) || head.startsWith( "\xFE\xFF" ) )
	{
		return true;
	}
	int nOdd = 0;
	for ( const char ch : head )
	{
		const auto c = static_cast<unsigned char>( ch );
		if ( c == 0 )
		{
			return false;
		}
		if ( c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f' )
		{
			nOdd++;
		}
	}
	return nOdd * 100 <= head.size(); // a stray escape or two, as logs have
}

//-----------------------------------------------------------------------------
// Purpose: The text decoded by its byte order mark, else as UTF-8, else in the system's
//          8-bit code page; a script coloured as the script editor colours it.
//-----------------------------------------------------------------------------
CTextFileView::CTextFileView( const QString &szPath, std::span<const std::byte> bytes, QWidget *pParent )
	: QWidget( pParent )
{
	setObjectName( QStringLiteral( "textFileView" ) );
	const bool bCut = bytes.size() > TEXT_PREVIEW_BYTES;
	const QByteArray data( reinterpret_cast<const char *>( bytes.data() ), static_cast<qsizetype>( std::min( bytes.size(), TEXT_PREVIEW_BYTES ) ) );
	QString szEncoding = QStringLiteral( "UTF-8" );
	QString szText;
	if ( const auto bom = QStringConverter::encodingForData( data ) )
	{
		QStringDecoder decoder( *bom );
		szText = decoder.decode( data );
		szEncoding = QString::fromLatin1( QStringConverter::nameForEncoding( *bom ) );
	}
	else
	{
		QStringDecoder decoder( QStringConverter::Utf8 );
		szText = decoder.decode( data );
		if ( decoder.hasError() && !bCut )
		{
			szText = QString::fromLocal8Bit( data );
			szEncoding = tr( "8-bit" );
		}
	}
	szText.replace( QStringLiteral( "\r\n" ), QStringLiteral( "\n" ) );
	const qsizetype nLines = szText.isEmpty() ? 0 : szText.count( u'\n' ) + ( szText.endsWith( u'\n' ) ? 0 : 1 );
	QString szSummary = tr( "<b>%1</b> · %n line(s) · %2 · %3", nullptr, static_cast<int>( nLines ) )
							.arg( szPath.toHtmlEscaped(), QLocale{}.formattedDataSize( static_cast<qint64>( bytes.size() ) ), szEncoding );
	if ( bCut )
	{
		szSummary += u' ' + tr( "· the first %1 shown" ).arg( QLocale{}.formattedDataSize( static_cast<qint64>( TEXT_PREVIEW_BYTES ) ) );
	}
	auto *pSummary = new QLabel( szSummary );
	pSummary->setObjectName( QStringLiteral( "textFileSummary" ) );
	pSummary->setTextInteractionFlags( Qt::TextSelectableByMouse );
	QPlainTextEdit *pText = CScriptEditor::IsScriptFile( szPath ) ? static_cast<QPlainTextEdit *>( CScriptEditor::MakeView( szPath, szText ) ) : MakeTextView( szText );
	pText->setObjectName( QStringLiteral( "textFileText" ) );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->addWidget( pSummary );
	pLayout->addWidget( pText, 1 );
}

//-----------------------------------------------------------------------------
// Purpose: Picks the view for a path, by extension. player may be null.
//-----------------------------------------------------------------------------
QWidget *CreateFileView( const QString &szPath, const QString &szSource, std::span<const std::byte> bytes, CSoundPlayer *pPlayer, QWidget *pParent, const vt::material::Reader_t &pfnRead )
{
	const QString szSuffix = QFileInfo{ szPath }.suffix().toLower();
	if ( szSuffix == u"vmt" )
	{
		return new CMaterialView( szPath, szSource, bytes, pfnRead, pParent );
	}
	if ( IsImageFile( szPath ) )
	{
		return new CImageView( szPath, szSource, bytes, pParent );
	}
	if ( szSuffix == u"wav" || szSuffix == u"mp3" )
	{
		return new CAudioView( szPath, szSource, bytes, pPlayer, pParent );
	}
	if ( szSuffix == u"pcf" || szSuffix == u"dmx" )
	{
		return new CDmxView( szPath, bytes, pParent );
	}
	if ( szSuffix == u"txt" || szSuffix == u"vbsp" || szSuffix == u"vdf" || szSuffix == u"res" )
	{
		// KeyValues, checked as such; a readme or a list as it is.
		if ( szSuffix != u"txt" || LooksLikeKeyValues( bytes ) )
		{
			return new CKeyValuesView( szPath, bytes, pParent );
		}
		return new CTextFileView( szPath, bytes, pParent );
	}
	const std::string szExtension = szSuffix.toStdString();
	if ( std::ranges::find( TEXT_EXTENSIONS, std::string_view{ szExtension } ) != std::end( TEXT_EXTENSIONS ) || LooksLikeText( bytes ) )
	{
		return new CTextFileView( szPath, bytes, pParent );
	}
	return new CFileInfoView( szPath, szSource, bytes.size(), pParent );
}
