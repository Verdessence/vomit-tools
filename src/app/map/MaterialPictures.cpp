//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MaterialPictures.h.
//
//===========================================================================//
#include "MaterialPictures.h"
#include "AppFolders.h"
#include <algorithm>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <QStandardPaths>
#include "ImageFiles.h"
#include "PictureCache.h"
#include "map/MapResources.h"
#include "map/Materials.h"
#include "texture/Vtf.h"

namespace
{
//-----------------------------------------------------------------------------
// Purpose: A see-through material over a grey checkerboard (eight squares across), its alpha
//          showing; any other without its alpha, which is something else there (a mask). A
//          texture smaller than the picture is blown up in whole pixels.
//-----------------------------------------------------------------------------
QImage Composed( QImage picture, bool bSeeThrough, int nPictureSize )
{
	if ( !bSeeThrough )
	{
		// The colour as it is, the alpha ignored: before scaling, which premultiplies (and so
		// blacks out what the alpha hides).
		picture = picture.convertToFormat( QImage::Format_RGBA8888 );
		picture.reinterpretAsFormat( QImage::Format_RGBX8888 );
	}
	const int nLargest = std::max( picture.width(), picture.height() );
	if ( nLargest > 0 && nLargest < nPictureSize )
	{
		const int nTimes = nPictureSize / nLargest;
		picture = picture.scaled( picture.width() * nTimes, picture.height() * nTimes, Qt::IgnoreAspectRatio, Qt::FastTransformation );
	}
	QImage composed( picture.size(), QImage::Format_RGB32 );
	composed.fill( Qt::black );
	if ( bSeeThrough )
	{
		const int nSquare = std::max( 1, std::max( picture.width(), picture.height() ) / 8 );
		QPainter checker( &composed );
		for ( int y = 0; y < composed.height(); y += nSquare )
		{
			for ( int x = 0; x < composed.width(); x += nSquare )
			{
				checker.fillRect( x, y, nSquare, nSquare, ( ( x / nSquare + y / nSquare ) % 2 ) ? QColor( 102, 102, 102 ) : QColor( 153, 153, 153 ) );
			}
		}
	}
	QPainter painter( &composed );
	painter.drawImage( 0, 0, picture );
	return composed;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Versioned composed pictures, independent for materials from different installs.
//-----------------------------------------------------------------------------
QString MaterialPictureCacheFolder()
{
	return AppCacheFolder() + QStringLiteral( "/material-pictures/v3" );
}

//-----------------------------------------------------------------------------
// Purpose: Read the shared cache, or decode a base texture off the GUI thread and atomically
//          cache its picture with its original dimensions for both consumers.
//-----------------------------------------------------------------------------
MaterialPicture_t LoadMaterialPicture( const vt::vfs::CFileSystem &fileSystem, const QString &szGame, const QString &szName, int nPictureSize )
{
	// Kept by the name in capitals whatever case it is asked in (pictures made when names were
	// listed that way stay found).
	const QByteArray hash = QCryptographicHash::hash( ( szGame + QLatin1Char( '\n' ) + szName.toUpper() ).toUtf8(), QCryptographicHash::Sha1 ).toHex();
	const QString szFolder = MaterialPictureCacheFolder() + QStringLiteral( "/%1" ).arg( nPictureSize );
	const QString szFile = szFolder + QLatin1Char( '/' ) + QString::fromLatin1( hash );
	MaterialPicture_t result;
	result.m_Image = ReadCachedPicture( szFile, &result.m_Size );
	if ( !result.m_Image.isNull() && !result.m_Size.isEmpty() )
		return result;
	const vt::material::Reader_t read = [ &fileSystem ]( std::string_view szPath ) { return fileSystem.Read( szPath ); };
	const auto info = vt::map::ReadMaterialInfo( szName.toStdString(), read );
	if ( const auto bytes = info.m_szTexture.empty() ? std::nullopt : fileSystem.Read( vt::material::TexturePath( info.m_szTexture ) ) )
	{
		if ( const auto vtf = vt::texture::ReadVtf( *bytes ) )
			result.m_Size = QSize( vtf->m_Info.m_nWidth, vtf->m_Info.m_nHeight );
		if ( !result.m_Image.isNull() )
		{
			if ( !result.m_Size.isEmpty() && WriteCachedPicture( szFile, result.m_Image, result.m_Size ) )
				QFile::remove( szFile + QStringLiteral( ".png" ) );
			return result;
		}
		if ( const auto pTexture = ReadMapTexture( *bytes, nPictureSize, true ); pTexture && !pTexture->m_Mips.empty() )
		{
			result.m_Image = Composed( ToQImage( pTexture->m_Mips.front() ).copy(), info.IsSeeThrough() || info.m_bAlphaTest, nPictureSize );
			if ( QDir().mkpath( szFolder ) )
				(void)WriteCachedPicture( szFile, result.m_Image, result.m_Size );
		}
	}
	if ( result.m_Image.isNull() )
	{
		result.m_Image = QImage( 16, 16, QImage::Format_RGB32 );
		result.m_Image.fill( QColor( 96, 96, 96 ) );
	}
	return result;
}

//-----------------------------------------------------------------------------
// Purpose: The sheet owns one loader, created without starting work until it has a game.
//-----------------------------------------------------------------------------
CMaterialPictureLoader::CMaterialPictureLoader( QObject *pParent )
	: QObject( pParent )
{
}

//-----------------------------------------------------------------------------
// Purpose: Finish the current decode before its request receiver is destroyed.
//-----------------------------------------------------------------------------
CMaterialPictureLoader::~CMaterialPictureLoader()
{
	{
		const std::lock_guard lock( m_Mutex );
		m_bStop = true;
	}
	m_Wake.notify_all();
	if ( m_Worker.joinable() )
		m_Worker.join();
}

//-----------------------------------------------------------------------------
// Purpose: Replace a pending request; only its generation may publish back to the sheet.
//-----------------------------------------------------------------------------
void CMaterialPictureLoader::Request( const vt::vfs::CGameInfo &game, const QString &szName )
{
	const std::uint64_t nGeneration = ++m_nGeneration;
	{
		const std::lock_guard lock( m_Mutex );
		m_Job = Job_t{ game, szName, nGeneration };
	}
	if ( !m_Worker.joinable() )
		m_Worker = std::thread( [ this ] { Run(); } );
	m_Wake.notify_one();
}

//-----------------------------------------------------------------------------
// Purpose: Blank or mixed selections discard both queued and already decoding pictures.
//-----------------------------------------------------------------------------
void CMaterialPictureLoader::Cancel()
{
	++m_nGeneration;
	const std::lock_guard lock( m_Mutex );
	m_Job.reset();
}

//-----------------------------------------------------------------------------
// Purpose: Mount once per game and deliver QImages through the receiver's GUI event queue.
//-----------------------------------------------------------------------------
void CMaterialPictureLoader::Run()
{
	std::unique_ptr<vt::vfs::CFileSystem> pFileSystem;
	std::filesystem::path mounted;
	while ( true )
	{
		std::optional<Job_t> job;
		{
			std::unique_lock lock( m_Mutex );
			m_Wake.wait( lock, [ this ] { return m_bStop || m_Job.has_value(); } );
			if ( m_bStop )
				return;
			job = std::move( m_Job );
			m_Job.reset();
		}
		if ( !pFileSystem || mounted != job->m_Game.m_GameDir )
		{
			pFileSystem = std::make_unique<vt::vfs::CFileSystem>();
			pFileSystem->Mount( job->m_Game );
			mounted = job->m_Game.m_GameDir;
		}
		const auto picture = LoadMaterialPicture( *pFileSystem, QString::fromStdString( mounted.string() ), job->m_szName, 128 );
		QMetaObject::invokeMethod( this, [ this, nGeneration = job->m_nGeneration, picture ] {
			if ( nGeneration == m_nGeneration ) emit Ready( picture.m_Image, picture.m_Size ); }, Qt::QueuedConnection );
	}
}
