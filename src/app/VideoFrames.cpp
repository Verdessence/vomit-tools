//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See VideoFrames.h.
//
//===========================================================================//
#include "VideoFrames.h"

#include <cmath>
#include <cstring>

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

namespace
{

constexpr int PROBE_MS = 10000;
constexpr int DECODE_MS = 300000;
// What a decode may hold in memory; past it the frames are cut short.
constexpr qint64 DECODE_BYTES = qint64{ 2 } << 30;

//-----------------------------------------------------------------------------
// Purpose: Where one of FFmpeg's programs is: the folder VOMIT_TOOLS_FFMPEG names, else PATH.
//-----------------------------------------------------------------------------
QString FindProgram( const QString &szName )
{
	const QString szFolder = qEnvironmentVariable( "VOMIT_TOOLS_FFMPEG" );
	if ( !szFolder.isEmpty() )
	{
		return QStandardPaths::findExecutable( szName, { szFolder } );
	}
	return QStandardPaths::findExecutable( szName );
}

//-----------------------------------------------------------------------------
// Purpose: A rate as ffprobe writes it ("30000/1001", "25/1"); 0 when it says none.
//-----------------------------------------------------------------------------
double ParseRate( const QString &szRate )
{
	const QStringList parts = szRate.split( u'/' );
	const double flNumerator = parts.value( 0 ).toDouble();
	const double flDenominator = parts.size() > 1 ? parts[ 1 ].toDouble() : 1.0;
	return flDenominator > 0.0 ? flNumerator / flDenominator : 0.0;
}

//-----------------------------------------------------------------------------
// Purpose: The scale filter that brings the longer side down to nMaxSide (never up) and
//          keeps both sides even.
//-----------------------------------------------------------------------------
QString ScaleFilter( int nMaxSide )
{
	return QStringLiteral( "scale='if(gt(iw,ih),min(iw,%1),-2)':'if(gt(iw,ih),-2,min(ih,%1))'" ).arg( nMaxSide );
}

//-----------------------------------------------------------------------------
// Purpose: Runs a program to its end; its output, or nothing with the reason.
//-----------------------------------------------------------------------------
std::optional<QByteArray> Run( const QString &szProgram, const QStringList &args, int nTimeoutMs, QString *pError )
{
	if ( szProgram.isEmpty() )
	{
		*pError = QObject::tr( "FFmpeg isn't installed (ffmpeg and ffprobe are needed for videos)" );
		return std::nullopt;
	}
	QProcess process;
	process.start( szProgram, args );
	if ( !process.waitForStarted( 5000 ) )
	{
		*pError = process.errorString();
		return std::nullopt;
	}
	QByteArray output;
	// Read as it comes so a long decode never fills the pipe.
	QElapsedTimer timer;
	timer.start();
	while ( process.state() != QProcess::NotRunning )
	{
		process.waitForReadyRead( 200 );
		output += process.readAllStandardOutput();
		if ( timer.elapsed() > nTimeoutMs || output.size() > DECODE_BYTES )
		{
			process.kill();
			process.waitForFinished( 2000 );
			break;
		}
	}
	output += process.readAllStandardOutput();
	if ( process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 )
	{
		if ( output.size() > DECODE_BYTES )
		{
			return output; // cut short on purpose: what came is used
		}
		const QString szReason = QString::fromLocal8Bit( process.readAllStandardError() ).trimmed().split( u'\n' ).value( -1 );
		*pError = szReason.isEmpty() ? QObject::tr( "%1 failed" ).arg( QFileInfo{ szProgram }.fileName() ) : szReason;
		return std::nullopt;
	}
	return output;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Whether ffmpeg and ffprobe can be found.
//-----------------------------------------------------------------------------
bool HasVideoDecoder()
{
	return !FindProgram( QStringLiteral( "ffmpeg" ) ).isEmpty() && !FindProgram( QStringLiteral( "ffprobe" ) ).isEmpty();
}

//-----------------------------------------------------------------------------
// Purpose: The video file patterns offered; none when they can't be read.
//-----------------------------------------------------------------------------
QStringList VideoPatterns()
{
	if ( !HasVideoDecoder() )
	{
		return {};
	}
	return { QStringLiteral( "*.mp4" ), QStringLiteral( "*.webm" ), QStringLiteral( "*.mkv" ), QStringLiteral( "*.mov" ), QStringLiteral( "*.avi" ), QStringLiteral( "*.m4v" ), QStringLiteral( "*.ogv" ), QStringLiteral( "*.wmv" ), QStringLiteral( "*.flv" ) };
}

//-----------------------------------------------------------------------------
// Purpose: Whether a file is taken for a video, by its extension.
//-----------------------------------------------------------------------------
bool IsVideoFile( const QString &szPath )
{
	static const QStringList EXTENSIONS{ QStringLiteral( "mp4" ), QStringLiteral( "webm" ), QStringLiteral( "mkv" ), QStringLiteral( "mov" ), QStringLiteral( "avi" ), QStringLiteral( "m4v" ), QStringLiteral( "ogv" ), QStringLiteral( "wmv" ), QStringLiteral( "flv" ) };
	return EXTENSIONS.contains( QFileInfo{ szPath }.suffix().toLower() );
}

//-----------------------------------------------------------------------------
// Purpose: The first video stream's size, rate and length, from ffprobe.
//-----------------------------------------------------------------------------
std::optional<VideoInfo_t> ProbeVideo( const QString &szPath, QString *pError )
{
	const auto output = Run( FindProgram( QStringLiteral( "ffprobe" ) ),
		{ QStringLiteral( "-v" ), QStringLiteral( "error" ), QStringLiteral( "-select_streams" ), QStringLiteral( "v:0" ), QStringLiteral( "-show_entries" ),
			QStringLiteral( "stream=width,height,avg_frame_rate,r_frame_rate,nb_frames,duration:format=duration" ), QStringLiteral( "-of" ), QStringLiteral( "json" ), szPath },
		PROBE_MS, pError );
	if ( !output )
	{
		return std::nullopt;
	}
	const QJsonObject root = QJsonDocument::fromJson( *output ).object();
	const QJsonArray streams = root.value( u"streams" ).toArray();
	if ( streams.isEmpty() )
	{
		*pError = QObject::tr( "it has no pictures" );
		return std::nullopt;
	}
	const QJsonObject stream = streams.first().toObject();
	VideoInfo_t info;
	info.m_nWidth = stream.value( u"width" ).toInt();
	info.m_nHeight = stream.value( u"height" ).toInt();
	info.m_flRate = ParseRate( stream.value( u"avg_frame_rate" ).toString() );
	if ( info.m_flRate <= 0.0 || info.m_flRate > 240.0 )
	{
		info.m_flRate = ParseRate( stream.value( u"r_frame_rate" ).toString() );
	}
	if ( info.m_flRate <= 0.0 || info.m_flRate > 240.0 )
	{
		info.m_flRate = 30.0;
	}
	info.m_flSeconds = stream.value( u"duration" ).toString().toDouble();
	if ( info.m_flSeconds <= 0.0 )
	{
		info.m_flSeconds = root.value( u"format" ).toObject().value( u"duration" ).toString().toDouble();
	}
	info.m_nFrames = stream.value( u"nb_frames" ).toString().toInt();
	if ( info.m_nFrames <= 0 )
	{
		info.m_nFrames = static_cast<int>( info.m_flSeconds * info.m_flRate + 0.5 );
	}
	if ( info.m_nWidth <= 0 || info.m_nHeight <= 0 || info.m_nFrames <= 0 )
	{
		*pError = QObject::tr( "it has no pictures" );
		return std::nullopt;
	}
	if ( info.m_flSeconds <= 0.0 )
	{
		info.m_flSeconds = info.m_nFrames / info.m_flRate;
	}
	return info;
}

//-----------------------------------------------------------------------------
// Purpose: The frame showing at a time, for a look (a PNG through a pipe).
//-----------------------------------------------------------------------------
QImage VideoFrameAt( const QString &szPath, double flSeconds, int nMaxSide )
{
	QString szError;
	const auto output = Run( FindProgram( QStringLiteral( "ffmpeg" ) ),
		{ QStringLiteral( "-v" ), QStringLiteral( "error" ), QStringLiteral( "-ss" ), QString::number( flSeconds, 'f', 3 ), QStringLiteral( "-i" ), szPath, QStringLiteral( "-frames:v" ), QStringLiteral( "1" ),
			QStringLiteral( "-vf" ), ScaleFilter( nMaxSide ), QStringLiteral( "-f" ), QStringLiteral( "image2pipe" ), QStringLiteral( "-c:v" ), QStringLiteral( "png" ), QStringLiteral( "-" ) },
		PROBE_MS, &szError );
	return output ? QImage::fromData( *output, "PNG" ) : QImage{};
}

//-----------------------------------------------------------------------------
// Purpose: A stretch of the video as frames: ffmpeg evens out the rate, sizes them, and
//          writes raw RGBA, which is cut into frames here.
//-----------------------------------------------------------------------------
std::vector<vt::texture::CImage> DecodeVideo( const QString &szPath, double flStart, double flLength, double flRate, int nWidth, int nHeight, int nMaxFrames, QString *pError )
{
	if ( nWidth <= 0 || nHeight <= 0 )
	{
		*pError = QObject::tr( "no size to make the frames" );
		return {};
	}
	// The size is given to ffmpeg, so the raw frames can be cut apart.
	const QString szFilter = QStringLiteral( "fps=%1,scale=%2:%3" ).arg( QString::number( flRate, 'f', 4 ) ).arg( nWidth ).arg( nHeight );
	const auto output = Run( FindProgram( QStringLiteral( "ffmpeg" ) ),
		{ QStringLiteral( "-v" ), QStringLiteral( "error" ), QStringLiteral( "-ss" ), QString::number( flStart, 'f', 3 ), QStringLiteral( "-t" ), QString::number( flLength, 'f', 3 ), QStringLiteral( "-i" ), szPath,
			QStringLiteral( "-an" ), QStringLiteral( "-vf" ), szFilter, QStringLiteral( "-frames:v" ), QString::number( std::max( 1, nMaxFrames ) ), QStringLiteral( "-pix_fmt" ), QStringLiteral( "rgba" ),
			QStringLiteral( "-f" ), QStringLiteral( "rawvideo" ), QStringLiteral( "-" ) },
		DECODE_MS, pError );
	if ( !output )
	{
		return {};
	}
	const qsizetype nFrameBytes = static_cast<qsizetype>( nWidth ) * nHeight * 4;
	std::vector<vt::texture::CImage> frames;
	for ( qsizetype nAt = 0; nAt + nFrameBytes <= output->size(); nAt += nFrameBytes )
	{
		vt::texture::CImage frame{ nWidth, nHeight };
		std::memcpy( frame.m_Pixels.data(), output->constData() + nAt, static_cast<std::size_t>( nFrameBytes ) );
		frames.push_back( std::move( frame ) );
	}
	if ( frames.empty() )
	{
		*pError = QObject::tr( "no frames came out of it" );
	}
	return frames;
}
