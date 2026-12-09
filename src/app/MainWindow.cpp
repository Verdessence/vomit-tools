//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MainWindow.h.
//
//===========================================================================//
#include "MainWindow.h"
#include "PictureCache.h"
#include "StickyTreeParents.h"
#include "StripperEditor.h"
#include "CodeEdit.h"
#include "ScriptEditor.h"
#include "DemoViewer.h"
#include "DemoWorld.h"
#include "demo/Demo.h"
#include "demo/Players.h"
#include "bsp/Decompile.h"
#include "HudEditor.h"
#include "SchemeEditor.h"
#include "hud/Hud.h"
#include "CrashHandler.h"
#include "bsp/Stripper.h"
#include "map/Manifest.h"

#include <set>

#include <QApplication>
#include <QDateTime>
#include <QScopeGuard>
#include <QTimer>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QPainter>
#include <QLineEdit>
#include <QMenuBar>
#include <QCheckBox>
#include <QMessageBox>
#include <QMenu>
#include <QGuiApplication>
#include <QClipboard>
#include <QMimeData>
#include <QProgressDialog>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStyle>
#include <QPalette>
#include <QPointer>
#include <QSysInfo>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeView>
#include <QUndoGroup>
#include <QUndoStack>
#include <QUrl>
#include <QVBoxLayout>

#include "DebugLog.h"
#include "EditorTab.h"
#include "AboutDialog.h"
#include "BuildInfo.h"
#include "FileActions.h"
#include "FileDialogs.h"
#include "FileIcons.h"
#include "map/MapHeightmap.h"
#include "map/MapToolBars.h"
#include "FileViews.h"
#include "FolderBrowser.h"
#include "LoadingView.h"
#include "ImageFiles.h"
#include "InterfaceMode.h"
#include "KvCard.h"
#include "MaterialView.h"
#include "MenuPicker.h"
#include "ParticleDocument.h"
#include "ParticleSearch.h"
#include "Preferences.h"
#include "TabGroups.h"
#include "DiscordPresence.h"
#include "map/MapAutosave.h"
#include "map/MapEditor.h"
#include "map/MapProperties.h"
#include "map/MapBrushEdit.h"
#include "map/Write.h"
#include "PreferencesDialog.h"
#include "PremiumDialog.h"
#include "WelcomeDialog.h"
#include "QtPaths.h"
#include "LogoPlaceholder.h"
#include "SkyDocument.h"
#include "SkyEditor.h"
#include "SoundDocument.h"
#include "SoundEditor.h"
#include "DetailEditor.h"
#include "DetailPreview.h"
#include "ModelBrowser.h"
#include "ModelDocument.h"
#include "ModelEditor.h"
#include "ModelWorkflow.h"
#include "MaterialForm.h"
#include "SoundPlayer.h"
#include "BatchConvertDialog.h"
#include "MakeMaterialDialog.h"
#include "MaterialEditor.h"
#include "TextureDocument.h"
#include "TextureEditor.h"
#include "VfsModel.h"
#include "VpkEditor.h"
#include "bsp/Bsp.h"
#include "dmx/Dmx.h"
#include "material/Parameters.h"
#include "particles/Particles.h"
#include "sky/Sky.h"
#include "sound/SoundLint.h"
#include "model/Model.h"
#include "vfs/Package.h"
#include "util/Memory.h"

namespace fs = std::filesystem;
using vt::sound::FileKind_t;

namespace
{

// Whether the file tree was open (QSettings), and its width when first shown.
constexpr char FILE_TREE_SHOWN_KEY[] = "layout/fileTreeShown";
constexpr int FILE_TREE_WIDTH = 420;

//-----------------------------------------------------------------------------
// Purpose: A file in a folder by its path from it, whatever the case of each part on disk (a
//          HUD's folders are named as its author liked: Resource/UI, resource/ui); empty
//          when there is none.
//-----------------------------------------------------------------------------
QString FindInFolder( const QString &szFolder, const QString &szRelative )
{
	QString szAt = szFolder;
	const QStringList parts = QString( szRelative ).replace( u'\\', u'/' ).split( u'/', Qt::SkipEmptyParts );
	for ( qsizetype n = 0; n < parts.size(); n++ )
	{
		if ( parts[ n ] == u".." || parts[ n ] == u"." )
			return {};
		QString szFound;
		for ( const QString &szEntry : QDir( szAt ).entryList( n + 1 < parts.size() ? QDir::Dirs | QDir::NoDotAndDotDot : QDir::Files ) )
		{
			if ( szEntry.compare( parts[ n ], Qt::CaseInsensitive ) == 0 )
				szFound = szEntry;
		}
		if ( szFound.isEmpty() )
			return {};
		szAt += u'/' + szFound;
	}
	return parts.isEmpty() ? QString{} : szAt;
}

//-----------------------------------------------------------------------------
// Purpose: Whether a folder is a HUD's: it has a layout, a scheme, or panels of its own.
//-----------------------------------------------------------------------------
bool IsHudFolder( const QString &szFolder )
{
	if ( !FindInFolder( szFolder, QStringLiteral( "scripts/hudlayout.res" ) ).isEmpty() || !FindInFolder( szFolder, QStringLiteral( "resource/clientscheme.res" ) ).isEmpty() )
		return true;
	for ( const QString &szEntry : QDir( szFolder ).entryList( QDir::Dirs | QDir::NoDotAndDotDot ) )
	{
		if ( szEntry.compare( u"resource", Qt::CaseInsensitive ) != 0 )
			continue;
		for ( const QString &szInside : QDir( szFolder + u'/' + szEntry ).entryList( QDir::Dirs | QDir::NoDotAndDotDot ) )
		{
			if ( szInside.compare( u"ui", Qt::CaseInsensitive ) == 0 )
				return true;
		}
	}
	return false;
}

constexpr auto LAST_GAME_KEY = "lastGameInfo";
constexpr auto LAST_FOLDER_KEY = "lastFolder";
constexpr auto SESSION_KEY = "lastSession";
constexpr auto SESSION_CURRENT_KEY = "lastSessionTab";
constexpr auto SESSION_WORKSPACE_KEY = "lastSessionWorkspace"; // the tab group showing
constexpr auto SESSION_SIDE_KEY = "lastSessionSide";
constexpr auto RECENT_KEY = "recentPaths";
constexpr auto OPEN_FILTER_KEY = "openFileFilter";
constexpr auto SKY_EXPORT_KEY = "skyExportFolder";
constexpr auto RECENT_EDITED_KEY = "recentEdited"; // path: when it was last saved here
constexpr auto RECENT_OPENED_KEY = "recentOpened"; // path: when it was last opened here
constexpr int RECENT_LIMIT = 100;

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString WriteFolderKey( const fs::path &gameInfo )
{
	const QByteArray hash = QCryptographicHash::hash( ToQString( gameInfo ).toUtf8(), QCryptographicHash::Md5 ).toHex();
	return QStringLiteral( "writeFolders/" ) + QString::fromLatin1( hash );
}

//-----------------------------------------------------------------------------
// Purpose: The mark stamped into the empty Preview tab for a workspace: the
//          editor's own where it has one, none where the sink stands alone,
//          else the app's.
//-----------------------------------------------------------------------------
QString WorkspaceMark( const QString &szGroup )
{
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Sounds" ) )
		return QStringLiteral( ":/assets/soundscape-icon.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Skies" ) )
		return QStringLiteral( ":/assets/skybox-icon.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Details" ) )
		return QStringLiteral( ":/assets/detail-icon.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Models" ) )
		return QStringLiteral( ":/assets/model-icon.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Demos" ) )
		return QStringLiteral( ":/assets/demo-icon.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "HUD" ) )
		return QStringLiteral( ":/assets/hud-icon.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Scripts" ) )
		return QStringLiteral( ":/assets/script-icon.svg" );
	// Their sinks are the picture on its own: nothing is stamped into them.
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Textures" ) ||
		szGroup == QCoreApplication::translate( "CTabGroups", "Particles" ) ||
		szGroup == QCoreApplication::translate( "CTabGroups", "Archives" ) ||
		szGroup == QCoreApplication::translate( "CTabGroups", "Maps" ) )
		return {};
	return QStringLiteral( ":/assets/logo_text_condensed.png" );
}

//-----------------------------------------------------------------------------
// Purpose: The picture sunk into the empty Preview tab for a workspace: the
//          editor's own where it has one, else the bricks.
//-----------------------------------------------------------------------------
QString WorkspaceSink( const QString &szGroup )
{
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Textures" ) )
		return QStringLiteral( ":/assets/texture-bg-sink-mask.jxl" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Particles" ) )
		return QStringLiteral( ":/assets/particle-sink-mask.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Archives" ) )
		return QStringLiteral( ":/assets/archive-sink-mask.svg" );
	if ( szGroup == QCoreApplication::translate( "CTabGroups", "Maps" ) )
		return QStringLiteral( ":/assets/map-bg-sink-mask.jxl" );
	return QStringLiteral( ":/assets/logo-bg-sink-mask.jxl" );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QWidget *Placeholder( const QString &szText )
{
	auto *pLabel = new QLabel( szText );
	pLabel->setAlignment( Qt::AlignCenter );
	pLabel->setWordWrap( true );
	return pLabel;
}

//-----------------------------------------------------------------------------
// Purpose: Where Steam may be installed on this platform.
//-----------------------------------------------------------------------------
std::vector<fs::path> SteamRoots()
{
	std::vector<fs::path> roots;
#if defined( Q_OS_WIN )
	const QSettings registry( QStringLiteral( "HKEY_CURRENT_USER\\Software\\Valve\\Steam" ), QSettings::NativeFormat );
	if ( const QString szPath = registry.value( QStringLiteral( "SteamPath" ) ).toString(); !szPath.isEmpty() )
	{
		roots.push_back( ToPath( szPath ) );
	}
	roots.push_back( ToPath( QStringLiteral( "C:/Program Files (x86)/Steam" ) ) );
#elif defined( Q_OS_MACOS )
	roots.push_back( ToPath( QDir::homePath() + QStringLiteral( "/Library/Application Support/Steam" ) ) );
#else
	roots.push_back( ToPath( QDir::homePath() + QStringLiteral( "/.local/share/Steam" ) ) );
	roots.push_back( ToPath( QDir::homePath() + QStringLiteral( "/.steam/steam" ) ) );
	roots.push_back( ToPath( QDir::homePath() + QStringLiteral( "/.var/app/com.valvesoftware.Steam/.local/share/Steam" ) ) );
#endif
	std::vector<fs::path> existing;
	for ( const fs::path &root : roots )
	{
		std::error_code ec;
		if ( fs::is_directory( root / "steamapps", ec ) )
		{
			existing.push_back( root );
		}
	}
	return existing;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString KindName( FileKind_t nKind )
{
	return nKind == FileKind_t::FILE_KIND_SOUNDSCAPE ? QObject::tr( "soundscape" ) : QObject::tr( "soundscript" );
}

//-----------------------------------------------------------------------------
// Purpose: The gameinfo.txt of the game a file or folder belongs to: in it, above it, or (for a
//          game's
//          install folder) one level below it.
//-----------------------------------------------------------------------------
QString FindGameInfo( const QString &szPath )
{
	const QFileInfo info{ szPath };
	QDir dir = info.isDir() ? QDir{ info.absoluteFilePath() } : info.absoluteDir();
	if ( info.isDir() )
	{
		QStringList found;
		for ( const QFileInfo &child : dir.entryInfoList( QDir::Dirs | QDir::NoDotAndDotDot ) )
		{
			if ( QFileInfo::exists( child.absoluteFilePath() + QStringLiteral( "/gameinfo.txt" ) ) )
			{
				found << child.absoluteFilePath() + QStringLiteral( "/gameinfo.txt" );
			}
		}
		if ( found.size() == 1 && !QFileInfo::exists( dir.filePath( QStringLiteral( "gameinfo.txt" ) ) ) )
		{
			return found.front();
		}
	}
	for ( int nDepth = 0; nDepth < 8; nDepth++ )
	{
		if ( QFileInfo::exists( dir.filePath( QStringLiteral( "gameinfo.txt" ) ) ) )
		{
			return dir.filePath( QStringLiteral( "gameinfo.txt" ) );
		}
		if ( !dir.cdUp() )
		{
			break;
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<QByteArray> ReadDiskFile( const QString &szPath )
{
	QFile file{ szPath };
	if ( !file.open( QIODevice::ReadOnly ) )
	{
		return std::nullopt;
	}
	return file.readAll();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::span<const std::byte> AsBytes( const QByteArray &data )
{
	return { reinterpret_cast<const std::byte *>( data.constData() ), static_cast<std::size_t>( data.size() ) };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool IsParticlePath( const QString &szPath )
{
	return szPath.endsWith( u".pcf", Qt::CaseInsensitive );
}

//-----------------------------------------------------------------------------
// Purpose: A particle file read from bytes; nullopt for other DMX files and unreadable data.
//-----------------------------------------------------------------------------
std::optional<vt::dmx::Document_t> ReadParticleFile( std::span<const std::byte> bytes )
{
	auto read = vt::dmx::Read( bytes );
	if ( !read.m_Document || !vt::particles::IsParticleFile( *read.m_Document ) )
	{
		return std::nullopt;
	}
	return std::move( read.m_Document );
}

//-----------------------------------------------------------------------------
// Purpose: The sky a face file on disk belongs to, when it clearly is one: it sits in a skybox
//          folder, or
//          at least half of its faces are beside it (a lone "brick_up.png" is just an image).
//-----------------------------------------------------------------------------
std::optional<vt::sky::CSkyFiles> SkyFilesFor( const QString &szPath )
{
	auto files = vt::sky::FindSkyFiles( ToPath( szPath ) );
	if ( files && ( files->m_bInSkyboxFolder || files->Count() >= 3 ) )
	{
		return files;
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString SkyOrigin( const vt::sky::CSkyFiles &files )
{
	for ( const auto &face : files.m_Faces )
	{
		if ( !face.empty() )
		{
			return QDir::cleanPath( ToQString( face.parent_path() ) ) + u'/' + QString::fromStdString( files.m_szName );
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: The sky a skybox material or texture belongs to: materials/skybox/sky_dustrt.vmt is
//          sky_dust.
//-----------------------------------------------------------------------------
QString SkyNameFor( const QString &szGamePath )
{
	const QString szPath = szGamePath.toLower();
	if ( !szPath.startsWith( u"materials/skybox/" ) || !( szPath.endsWith( u".vmt" ) || szPath.endsWith( u".vtf" ) ) )
	{
		return {};
	}
	const QString szBase = QFileInfo{ szPath }.completeBaseName();
	if ( szBase.size() <= 2 || !vt::sky::FaceFromFileName( szBase.toStdString() ) )
	{
		return {};
	}
	return szBase.left( szBase.size() - 2 );
}

//-----------------------------------------------------------------------------
// Purpose: The workspace a recent file opens in, by its name alone (Home lists many, and
//          reading each to tell a HUD layout from a script would be slow): empty when
//          only its contents could say.
//-----------------------------------------------------------------------------
QString WorkspaceOfFile( const QString &szPath )
{
	const auto group = []( const char *pszGroup ) { return QCoreApplication::translate( "CTabGroups", pszGroup ); };
	const QFileInfo info( szPath );
	const QString szSuffix = info.suffix().toLower();
	const QString szLower = QDir::fromNativeSeparators( szPath ).toLower();
	if ( szSuffix == u"vmf" || szSuffix == u"vmm" )
		return group( "Maps" );
	if ( szSuffix == u"dem" )
		return group( "Demos" );
	if ( szSuffix == u"mdl" || szSuffix == u"vvd" || szSuffix == u"vtx" || szSuffix == u"phy" || szSuffix == u"ani" )
		return group( "Models" );
	if ( szSuffix == u"pcf" )
		return group( "Particles" );
	if ( szSuffix == u"vbsp" )
		return group( "Details" );
	if ( szSuffix == u"res" )
		return group( "HUD" );
	if ( vt::vfs::CPackage::IsPackageFile( ToPath( szPath ) ) )
		return group( "Archives" );
	if ( szSuffix == u"vmt" || szSuffix == u"vtf" )
	{
		const int nSky = szLower.lastIndexOf( u"materials/skybox/" );
		return nSky >= 0 && !SkyNameFor( szLower.mid( nSky ) ).isEmpty() ? group( "Skies" ) : group( "Textures" );
	}
	if ( vt::sound::FileKindForPath( vt::vfs::NormalizePath( szLower.toStdString() ) ) != FileKind_t::FILE_KIND_UNKNOWN )
		return group( "Sounds" );
	if ( CScriptEditor::IsScriptFile( szPath ) )
		return group( "Scripts" );
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: The file window's filters for a workspace's Open: the kinds it opens and no
//          others (no "All files"). Empty for a group of the user's, which holds any kind.
//-----------------------------------------------------------------------------
QString WorkspaceOpenFilters( const QString &szGroup )
{
	const auto is = [ &szGroup ]( const char *pszGroup ) { return szGroup == QCoreApplication::translate( "CTabGroups", pszGroup ); };
	const auto tr = []( const char *pszText ) { return QCoreApplication::translate( "CMainWindow", pszText ); };
	if ( is( "Maps" ) )
		return tr( "Maps (*.vmf *.vmm *.bsp);;Hammer maps (*.vmf *.vmm);;Compiled maps (*.bsp)" );
	if ( is( "Demos" ) )
		return tr( "Source demos (*.dem)" );
	if ( is( "Models" ) )
		return tr( "Models (*.mdl *.vvd *.vtx *.phy *.ani)" );
	if ( is( "Textures" ) )
		return tr( "Textures and materials (*.vtf *.vmt);;Textures (*.vtf);;Materials (*.vmt)" );
	if ( is( "Particles" ) )
		return tr( "Particles (*.pcf *.dmx)" );
	if ( is( "Sounds" ) )
		return tr( "Sound files (*.txt *.wav *.mp3);;Soundscapes and soundscripts (*.txt);;Sounds (*.wav *.mp3)" );
	if ( is( "Skies" ) )
		return tr( "Sky faces and textures (*.vmt *.vtf *.png *.tga *.jpg *.jpeg *.bmp *.psd *.hdr)" );
	if ( is( "Details" ) )
		return tr( "Detail files (*.vbsp)" );
	if ( is( "Archives" ) )
		return tr( "Archives and maps (*.vpk *.bsp *.gcf *.gma *.pak *.wad *.xzp *.zip)" );
	if ( is( "HUD" ) )
		return tr( "HUD layouts and schemes (*.res)" );
	if ( is( "Scripts" ) )
		return tr( "Scripts and Stripper configs (*.nut *.lua *.sp *.inc *.cfg)" );
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: A setting of the map viewer's, as a workspace's Home offers it.
//-----------------------------------------------------------------------------
QuickSetting_t MapQuickSetting( const QString &szText, bool MapPreferences_t::*pMember )
{
	return { szText, {}, [ pMember ] { return CPreferences::Instance().GetMapPreferences().*pMember; },
		[ pMember ]( bool bOn ) {
			MapPreferences_t preferences = CPreferences::Instance().GetMapPreferences();
			preferences.*pMember = bOn;
			CPreferences::Instance().SetMapPreferences( preferences );
		} };
}

//-----------------------------------------------------------------------------
// Purpose: What a workspace's Home shows: its logo as its empty page had it, the recent
//          files it opens, and the settings its editors read. Empty: the app's Home.
//-----------------------------------------------------------------------------
HomeWorkspace_t WorkspaceHome( const QString &szGroup )
{
	HomeWorkspace_t home;
	if ( szGroup.isEmpty() || szGroup == QLatin1String( CTabGroups::ALL ) )
		return home;
	home.m_szGroup = szGroup;
	home.m_szMark = WorkspaceMark( szGroup );
	home.m_szSink = WorkspaceSink( szGroup );
	// A group of the user's holds any kind: all the recent files are its.
	static constexpr const char *KINDS[] = { "Maps", "Demos", "Models", "Textures", "Particles", "Sounds", "Skies", "Details", "Archives", "HUD", "Scripts" };
	if ( std::ranges::any_of( KINDS, [ &szGroup ]( const char *pszKind ) { return szGroup == QCoreApplication::translate( "CTabGroups", pszKind ); } ) )
		home.m_pfnTakes = [ szGroup ]( const QString &szPath ) { return WorkspaceOfFile( szPath ) == szGroup; };
	CPreferences &preferences = CPreferences::Instance();
	const auto is = [ &szGroup ]( const char *pszGroup ) { return szGroup == QCoreApplication::translate( "CTabGroups", pszGroup ); };
	std::vector<QuickSetting_t> &settings = home.m_Settings;
	if ( is( "Maps" ) )
	{
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Show Object Properties when an entity is selected" ), &MapPreferences_t::m_bPropertiesFollowSelection ) );
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Fit Object Properties' names and values to its width" ), &MapPreferences_t::m_bPropertiesFitColumns ) );
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Draw the 3D skybox" ), &MapPreferences_t::m_bSkybox3D ) );
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Draw the map's fog" ), &MapPreferences_t::m_bFog ) );
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Draw sprites" ), &MapPreferences_t::m_bSprites ) );
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Play models' animations" ), &MapPreferences_t::m_bAnimateModels ) );
		settings.push_back( MapQuickSetting( QCoreApplication::translate( "CMainWindow", "Lighting preview with HDR" ), &MapPreferences_t::m_bLightHdr ) );
	}
	else if ( is( "Textures" ) )
	{
		settings.push_back( { QCoreApplication::translate( "CMainWindow", "Edit materials as a list of parameters" ), {}, [ &preferences ] { return preferences.IsMaterialVisual(); }, [ &preferences ]( bool bOn ) { preferences.SetMaterialVisual( bOn ); } } );
		settings.push_back( { QCoreApplication::translate( "CMainWindow", "Redraw the preview at every edit" ), {}, [ &preferences ] { return preferences.IsMaterialLive(); }, [ &preferences ]( bool bOn ) { preferences.SetMaterialLive( bOn ); } } );
	}
	else if ( is( "Particles" ) )
	{
		settings.push_back( { QCoreApplication::translate( "CMainWindow", "Every system in the grid plays" ), {}, [ &preferences ] { return preferences.IsGridAnimatingAll(); }, [ &preferences ]( bool bOn ) { preferences.SetGridAnimatingAll( bOn ); } } );
	}
	else if ( is( "Scripts" ) || is( "HUD" ) )
	{
		settings.push_back( { QCoreApplication::translate( "CMainWindow", "Suggest words while typing" ), {}, [ &preferences ] { return preferences.IsCodeCompletion(); }, [ &preferences ]( bool bOn ) { preferences.SetCodeCompletion( bOn ); } } );
	}
	// Saving what the game loads through a manifest asks to add it there.
	if ( is( "Sounds" ) || is( "Particles" ) || is( "Details" ) )
		settings.push_back( { QCoreApplication::translate( "CMainWindow", "Offer to add saved files to the manifest" ), {}, [ &preferences ] { return preferences.IsManifestReminder(); }, [ &preferences ]( bool bOn ) { preferences.SetManifestReminder( bOn ); } } );
	settings.push_back( { QCoreApplication::translate( "CMainWindow", "Open the files open at closing again" ), {}, [ &preferences ] { return preferences.IsReopenSession(); }, [ &preferences ]( bool bOn ) { preferences.SetReopenSession( bOn ); } } );
	return home;
}

//-----------------------------------------------------------------------------
// Purpose: The .mdl a model's other file (.vvd, .vtx, .phy, .ani) belongs to: the first guess
//          pfnFind finds, as it gives it back. Empty for other files or when none is there.
//-----------------------------------------------------------------------------
QString ModelForCompanion( const QString &szPath, const std::function<QString( const QString & )> &pfnFind )
{
	for ( const std::string &szMdl : vt::model::ModelPathsFor( szPath.toStdString() ) )
	{
		if ( QString szFound = pfnFind( QString::fromStdString( szMdl ) ); !szFound.isEmpty() )
		{
			return szFound;
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: The same, beside a file on disk; the .mdl's case may differ from the file's.
//-----------------------------------------------------------------------------
QString DiskModelForCompanion( const QString &szPath )
{
	return ModelForCompanion( szPath, []( const QString &szMdl ) {
		const QString szFound = ToQString( vt::vfs::FindCaseInsensitive( ToPath( szMdl ) ) );
		return QFileInfo( szFound ).isFile() ? szFound : QString{};
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The system's logo. Distributions name it by os-release's LOGO, which icon themes
//          don't always carry (Arch's archlinux-logo lives only in /usr/share/pixmaps).
//-----------------------------------------------------------------------------
QIcon OsLogo( const QIcon &fallback )
{
#ifdef Q_OS_WIN
	return QIcon::fromTheme( QStringLiteral( "distributor-logo-windows" ), fallback );
#elif defined( Q_OS_MACOS )
	return QIcon::fromTheme( QStringLiteral( "distributor-logo-apple" ), fallback );
#else
	QString szLogo;
	for ( const QString &szFile : { QStringLiteral( "/etc/os-release" ), QStringLiteral( "/usr/lib/os-release" ) } )
	{
		QFile file( szFile );
		if ( !file.open( QIODevice::ReadOnly | QIODevice::Text ) )
			continue;
		while ( !file.atEnd() )
		{
			const QString szLine = QString::fromUtf8( file.readLine() ).trimmed();
			if ( szLine.startsWith( QLatin1String( "LOGO=" ) ) )
				szLogo = szLine.mid( 5 ).remove( QLatin1Char( '"' ) ).remove( QLatin1Char( '\'' ) );
		}
		break;
	}
	QStringList names;
	if ( !szLogo.isEmpty() )
		names << szLogo;
	names << QStringLiteral( "distributor-logo-%1" ).arg( QSysInfo::productType() );
	for ( const QString &szName : names )
	{
		if ( QIcon::hasThemeIcon( szName ) )
			return QIcon::fromTheme( szName );
	}
	if ( !szLogo.isEmpty() )
	{
		for ( const char *pszExtension : { ".svg", ".png" } )
		{
			const QString szPath = QStringLiteral( "/usr/share/pixmaps/" ) + szLogo + QLatin1String( pszExtension );
			if ( QFileInfo::exists( szPath ) )
				return QIcon( szPath );
		}
	}
	return QIcon::fromTheme( QStringLiteral( "distributor-logo" ), fallback );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: A label drawn in its parent's text colour, faded, and kept so when the theme changes.
//-----------------------------------------------------------------------------
class CQuietLabel : public QLabel
{
public:
	using QLabel::QLabel;

protected:
	void changeEvent( QEvent *pEvent ) override
	{
		QLabel::changeEvent( pEvent );
		if ( ( pEvent->type() == QEvent::PaletteChange || pEvent->type() == QEvent::ParentChange ) && !m_bTinting )
			Tint();
	}

private:
	void Tint()
	{
		const QWidget *pParent = parentWidget();
		QColor colour = ( pParent ? pParent->palette() : QApplication::palette() ).color( QPalette::WindowText );
		colour.setAlphaF( 0.55f );
		if ( palette().color( QPalette::WindowText ) == colour )
			return;
		m_bTinting = true;
		QPalette pal = palette();
		pal.setColor( QPalette::WindowText, colour );
		setPalette( pal );
		m_bTinting = false;
	}

	bool m_bTinting = false;
};

//-----------------------------------------------------------------------------
// Purpose: Where the .bsp picked for a demo's map is kept, by the map's name.
//-----------------------------------------------------------------------------
QString DemoMapKey( const QString &szMap )
{
	return QStringLiteral( "demoViewer/mapFiles/%1" ).arg( szMap.toLower() );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Tests pass Output::Offline so nothing is played aloud.
//-----------------------------------------------------------------------------
CMainWindow::CMainWindow( QWidget *pParent, vt::audio::CEngine::Output_t nAudio )
	: QMainWindow( pParent ),
	  m_pFileSystem( std::make_unique<vt::vfs::CFileSystem>() ),
	  m_pModel( new CVfsModel( this ) ),
	  m_pFilter( new CVfsSortFilter( this ) ),
	  m_pUndoGroup( new QUndoGroup( this ) )
{
	setWindowTitle( tr( "Vomit Tools" ) );
	resize( 1400, 900 );
	setAcceptDrops( true );
	m_pPlayer = new CSoundPlayer( *m_pFileSystem, this, nAudio );
	m_nAudio = nAudio;

	m_pFilter->setSourceModel( m_pModel );
	m_pFilter->setRecursiveFilteringEnabled( true );
	m_pFilter->setFilterCaseSensitivity( Qt::CaseInsensitive );
	m_pFilter->setFilterKeyColumn( CVfsModel::COLUMN_NAME_COLUMN );

	auto *pSearch = new QLineEdit;
	pSearch->setObjectName( QStringLiteral( "gameFileSearch" ) );
	pSearch->setPlaceholderText( tr( "Filter files…" ) );
	pSearch->setClearButtonEnabled( true );
	connect( pSearch, &QLineEdit::textChanged, m_pFilter, &QSortFilterProxyModel::setFilterFixedString );

	m_pTree = new QTreeView;
	m_pTree->setObjectName( QStringLiteral( "gameTree" ) );
	m_pTree->setModel( m_pFilter );
	m_pGameLoading = new CLoadingView( m_pTree->viewport(), LoadingLayout_t::LOADING_LAYOUT_ROWS );
	m_pTree->setUniformRowHeights( true );
	m_pTree->setTextElideMode( Qt::ElideMiddle ); // a long name keeps its end, often its kind
	new CStickyTreeParents( m_pTree ); // the open folders over the rows they hold
	// Every column can be sized; the widths are kept between runs.
	m_pTree->header()->setSectionResizeMode( QHeaderView::Interactive );
	m_pTree->header()->setStretchLastSection( false );
	m_pTree->setColumnWidth( CVfsModel::COLUMN_NAME_COLUMN, 168 );
	m_pTree->setColumnWidth( CVfsModel::COLUMN_TYPE_COLUMN, 88 );
	m_pTree->setColumnWidth( CVfsModel::COLUMN_SIZE_COLUMN, 68 );
	m_pTree->setColumnWidth( CVfsModel::COLUMN_SOURCE_COLUMN, 90 );
	// The extra column changes the order of the sections stored by older versions.
	// A header click sorts by that column (folders stay first); by name until one is clicked.
	m_pTree->setSortingEnabled( true );
	m_pTree->sortByColumn( CVfsModel::COLUMN_NAME_COLUMN, Qt::AscendingOrder );
	m_pTree->header()->restoreState( QSettings{}.value( QStringLiteral( "gameTreeColumnsWithSize" ) ).toByteArray() );
	// A header saved before the tree sorted brings back unclickable sections and a hidden
	// indicator on whichever column it last had: clickable again, and by name.
	if ( !m_pTree->header()->isSortIndicatorShown() )
		m_pTree->header()->setSortIndicator( CVfsModel::COLUMN_NAME_COLUMN, Qt::AscendingOrder );
	m_pTree->header()->setSectionsClickable( true );
	m_pTree->header()->setSortIndicatorShown( true );
	m_pTree->sortByColumn( m_pTree->header()->sortIndicatorSection(), m_pTree->header()->sortIndicatorOrder() );
	const auto storeColumns = [ this ] { QSettings{}.setValue( QStringLiteral( "gameTreeColumnsWithSize" ), m_pTree->header()->saveState() ); };
	connect( m_pTree->header(), &QHeaderView::sectionResized, this, storeColumns );
	connect( m_pTree->header(), &QHeaderView::sortIndicatorChanged, this, storeColumns );
	m_pTree->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( m_pTree, &QTreeView::customContextMenuRequested, this, [ this ]( const QPoint &at ) {
		const QModelIndex proxyIndex = m_pTree->indexAt( at );
		if ( !proxyIndex.isValid() )
		{
			return;
		}
		const QModelIndex index = m_pFilter->mapToSource( proxyIndex );
		const QString szPath = index.siblingAtColumn( 0 ).data( CVfsModel::ROLE_PATH_ROLE ).toString();
		const bool bFolder = index.siblingAtColumn( 0 ).data( CVfsModel::ROLE_IS_DIRECTORY_ROLE ).toBool();
		const std::string szGamePath = vt::vfs::NormalizePath( szPath.toStdString() );
		fs::path disk;
		if ( const vt::vfs::CMount *pMount = bFolder ? nullptr : m_pFileSystem->Resolve( szGamePath ) )
		{
			disk = pMount->DiskPath( szGamePath ).value_or( fs::path{} );
		}
		bool bStripper = false;
		if ( !bFolder && szPath.endsWith( u".cfg", Qt::CaseInsensitive ) )
			if ( const auto bytes = m_pFileSystem->Read( szGamePath ) )
				bStripper = CStripperEditor::IsStripperConfig( ToPath( szPath ), std::string_view{ reinterpret_cast<const char *>( bytes->data() ), bytes->size() } );
		// A loose file gets the file's own menu; one in a VPK, what can be done with it here.
		if ( !disk.empty() )
		{
			ShowFileMenu( m_pTree, m_pTree->viewport()->mapToGlobal( at ), ToQString( disk ), [ this, proxyIndex ] { emit m_pTree->activated( proxyIndex ); }, bStripper ? tr( "Open in Stripper Editor" ) : QString{} );
			return;
		}
		QMenu menu( this );
		if ( bStripper )
			menu.addAction( tr( "Open in Stripper Editor" ), this, [ this, szPath ] { OpenStripperFile( szPath ); } );
		if ( !bFolder )
		{
			menu.addAction( tr( "Open" ), this, [ this, proxyIndex ] { emit m_pTree->activated( proxyIndex ); } );
		}
		menu.addAction( tr( "Copy Game Path" ), this, [ szPath ] { QGuiApplication::clipboard()->setText( szPath ); } );
		if ( !bFolder )
		{
			menu.addAction( tr( "Save a Copy…" ), this, [ this, szPath, szGamePath ] {
				const QString szFile = AskSaveFile( this, tr( "Save a Copy" ), QFileInfo{ szPath }.fileName() );
				const auto bytes = szFile.isEmpty() ? std::nullopt : m_pFileSystem->Read( szGamePath );
				QSaveFile out( szFile );
				if ( bytes && ( !out.open( QIODevice::WriteOnly ) || out.write( reinterpret_cast<const char *>( bytes->data() ), static_cast<qint64>( bytes->size() ) ) != static_cast<qint64>( bytes->size() ) || !out.commit() ) )
				{
					QMessageBox::warning( this, tr( "Save a Copy" ), tr( "Couldn't write %1." ).arg( szFile ) );
				}
			} );
		}
		menu.exec( m_pTree->viewport()->mapToGlobal( at ) );
	} );
	connect( m_pTree->selectionModel(), &QItemSelectionModel::currentChanged, this, &CMainWindow::PreviewFile );
	connect( m_pTree, &QTreeView::activated, this, [ this ]( const QModelIndex &proxyIndex ) {
		const QString szPath = m_pFilter->mapToSource( proxyIndex ).data( CVfsModel::ROLE_PATH_ROLE ).toString();
		if ( szPath.endsWith( u".cfg", Qt::CaseInsensitive ) )
		{
			const auto bytes = m_pFileSystem->Read( szPath.toStdString() );
			if ( bytes && CStripperEditor::IsStripperConfig( ToPath( szPath ), std::string_view{ reinterpret_cast<const char *>( bytes->data() ), bytes->size() } ) )
				OpenStripperFile( szPath );
			else if ( bytes )
				OpenScriptFile( szPath );
		}
		else if ( const auto text = szPath.endsWith( u".res", Qt::CaseInsensitive ) ? m_pFileSystem->ReadText( szPath.toStdString() ) : std::nullopt; text && CSchemeEditor::IsSchemeFile( ToPath( szPath ), *text ) )
		{
			OpenSchemeFile( szPath );
		}
		else if ( text && CHudEditor::IsHudLayout( ToPath( szPath ), *text ) )
		{
			OpenHudFile( szPath );
		}
		else if ( vt::sound::FileKindForPath( szPath.toStdString() ) != FileKind_t::FILE_KIND_UNKNOWN )
		{
			OpenSoundFile( szPath );
		}
		else if ( const QString szSky = SkyNameFor( szPath ); !szSky.isEmpty() )
		{
			OpenSky( szSky );
		}
		else if ( szPath.endsWith( u".vbsp", Qt::CaseInsensitive ) )
		{
			OpenDetailFile( szPath );
		}
		else if ( szPath.endsWith( u".dem", Qt::CaseInsensitive ) )
		{
			OpenDemoFile( szPath );
		}
		else if ( szPath.endsWith( u".mdl", Qt::CaseInsensitive ) )
		{
			OpenModelFile( szPath );
		}
		else if ( szPath.endsWith( u".vmf", Qt::CaseInsensitive ) || szPath.endsWith( u".vmm", Qt::CaseInsensitive ) )
		{
			OpenMapFile( szPath );
		}
		else if ( const QString szMdl = GameModelForCompanion( szPath ); !szMdl.isEmpty() )
		{
			OpenModelFile( szMdl );
		}
		else if ( IsParticlePath( szPath ) )
		{
			OpenParticleFile( szPath );
		}
		else if ( CScriptEditor::IsScriptFile( szPath ) )
		{
			OpenScriptFile( szPath );
		}
		else if ( const QString szDisk = DiskPathForGame( szPath ); !szDisk.isEmpty() && vt::vfs::CPackage::IsPackageFile( ToPath( szDisk ) ) )
		{
			OpenPackage( szDisk );
		}
	} );

	m_pGameBrowser = new QWidget;
	auto *pBrowserLayout = new QVBoxLayout( m_pGameBrowser );
	pBrowserLayout->setContentsMargins( 0, 0, 0, 0 );
	pBrowserLayout->addWidget( pSearch );
	pBrowserLayout->addWidget( m_pTree );

	m_pFolders = new CFolderBrowser;
	connect( m_pFolders, &CFolderBrowser::FileSelected, this, &CMainWindow::PreviewDiskFile );
	connect( m_pFolders, &CFolderBrowser::FileActivated, this, &CMainWindow::OpenDiskFile );

	m_pSides = new QStackedWidget;
	m_pSides->setObjectName( QStringLiteral( "fileBrowserPages" ) );
	m_pSides->addWidget( m_pGameBrowser );
	m_pSides->addWidget( m_pFolders );

	auto *pBrowserTabs = new QTabBar;
	pBrowserTabs->setObjectName( QStringLiteral( "fileBrowserTabs" ) );
	pBrowserTabs->setDocumentMode( true );
	pBrowserTabs->setDrawBase( false );
	pBrowserTabs->setExpanding( false );
	pBrowserTabs->addTab( tr( "Game" ) );
	pBrowserTabs->addTab( tr( "Folder" ) );
	connect( pBrowserTabs, &QTabBar::currentChanged, m_pSides, &QStackedWidget::setCurrentIndex );
	connect( m_pSides, &QStackedWidget::currentChanged, pBrowserTabs, &QTabBar::setCurrentIndex );

	m_pPreviewHost = new QWidget;
	auto *pPreviewLayout = new QVBoxLayout( m_pPreviewHost );
	pPreviewLayout->setContentsMargins( 0, 0, 0, 0 );
	auto *pEmpty = new CLogoPlaceholder;
	pEmpty->setObjectName( QStringLiteral( "welcome" ) );
	pEmpty->SetMark( WorkspaceMark( QString::fromLatin1( CTabGroups::ALL ) ), WorkspaceSink( QString::fromLatin1( CTabGroups::ALL ) ) );
	m_pWelcome = pEmpty;
	pPreviewLayout->addWidget( pEmpty );

	// Home, a page of its own (the Home button's), and a workspace's Home, the first tab in
	// each workspace where All has the preview: the same page, kept to its own files and tabs.
	m_pHome = new CHomePage;
	m_pWorkspaceHome = new CHomePage;
	m_pWorkspaceHome->setObjectName( QStringLiteral( "workspaceHome" ) );
	for ( CHomePage *pHome : { m_pHome, m_pWorkspaceHome } )
	{
		connect( pHome, &CHomePage::OpenRequested, this, [ this ]( const QString &szPath ) {
			OpenPath( szPath );
			m_bHome = false;
			UpdatePage();
		} );
		connect( pHome, &CHomePage::RemoveRequested, this, [ this ]( const QString &szPath ) {
			RemoveRecent( szPath );
			SetHomeEntries( RecentEntries() );
		} );
		connect( pHome, &CHomePage::ContinueRequested, this, [ this ]( QWidget *pTab ) {
			if ( m_pTabs->indexOf( pTab ) <= 0 )
				return;
			if ( m_pTabGroups->IsEnabled() && m_pTabGroups->GetCurrentGroup() != QLatin1String( CTabGroups::ALL ) )
				m_pTabGroups->ShowGroup( m_pTabGroups->GroupOf( pTab ) );
			m_pTabs->setCurrentWidget( pTab );
			m_bHome = false;
			UpdatePage();
		} );
		connect( pHome->GetNewPanel(), &CNewPanel::CreateRequested, this, &CMainWindow::CreateNew );
		connect( pHome->GetWorkspaceNewPanel(), &CNewPanel::CreateRequested, this, &CMainWindow::CreateNew );
		connect( pHome, &CHomePage::PreferencesRequested, this, &CMainWindow::ShowPreferences );
		connect( pHome, &CHomePage::BrowseRequested, this, [ this, pHome ] { ChooseFilesOf( pHome->GetWorkspace() ); } );
	}
	m_pFirstTab = new QStackedWidget;
	m_pFirstTab->setObjectName( QStringLiteral( "firstTab" ) );
	m_pFirstTab->addWidget( m_pPreviewHost );
	m_pFirstTab->addWidget( m_pWorkspaceHome );

	m_pTabs = new CEditorTabWidget;
	m_pTabs->setObjectName( QStringLiteral( "editorTabs" ) );
	m_pEditorLoading = new CLoadingView( m_pTabs, LoadingLayout_t::LOADING_LAYOUT_PREVIEW );
	m_pTabs->setDocumentMode( true );
	m_pTabs->setTabsClosable( true );
	m_pTabs->addTab( m_pFirstTab, tr( "Preview" ) );
	m_pTabs->tabBar()->setTabButton( 0, QTabBar::RightSide, nullptr );
	m_pTabs->tabBar()->setTabButton( 0, QTabBar::LeftSide, nullptr );
	connect( m_pTabs, &QTabWidget::tabCloseRequested, this, &CMainWindow::CloseTab );
	connect( m_pTabs, &QTabWidget::currentChanged, this, [ this ] {
		CDetailEditor *pDetails = GetCurrentDetails();
		CSoundEditor *pEditor = GetCurrentEditor();
		CSkyEditor *pSky = GetCurrentSky();
		CParticleEditor *pParticles = GetCurrentParticles();
		CTextureEditor *pTexture = GetCurrentTexture();
		m_pUndoGroup->setActiveStack( pDetails ? pDetails->GetDocument()->GetUndoStack() : pEditor ? pEditor->GetDocument()->GetUndoStack()
				: pSky                                                                             ? pSky->GetDocument()->GetUndoStack()
				: pParticles                                                                       ? pParticles->GetDocument()->GetUndoStack()
				: pTexture                                                                         ? pTexture->GetDocument()->GetUndoStack()
				: qobject_cast<CModelEditor *>( m_pTabs->currentWidget() )                         ? qobject_cast<CModelEditor *>( m_pTabs->currentWidget() )->GetDocument()->GetUndoStack()
				: AsEditorTab( m_pTabs->currentWidget() )                                          ? AsEditorTab( m_pTabs->currentWidget() )->GetUndoStack()
																								   : nullptr );
		UpdateTitle();
		UpdateMapMenu();
	} );

	// The header switches between groups; the preview is All's.
	m_pTabGroups = new CTabGroups( m_pTabs );
	// A workspace picked leaves Home, even the one already picked.
	connect( m_pTabGroups->GetBar(), &QTabBar::tabBarClicked, this, [ this ] {
		m_bHome = false;
		UpdatePage();
	} );
	connect( m_pTabGroups, &CTabGroups::Refreshed, this, &CMainWindow::UpdatePage );
	// A tab made current (opened, restored, picked from a menu) leaves Home.
	connect( m_pTabs, &QTabWidget::currentChanged, this, [ this ]( int nIndex ) {
		if ( nIndex > 0 )
			m_bHome = false;
		UpdatePage();
	} );
	m_pTabGroups->SetKeyFunction( [ this ]( QWidget *pTab ) { return SessionEntryFor( m_pTabs->indexOf( pTab ) ); } );
	// With each kind of editor in a window of its own, the windows are the groups.
	const auto groupTabs = [ this ] { m_pTabGroups->SetEnabled( CPreferences::Instance().IsTabGroups() && !CPreferences::Instance().IsEditorWindows() ); };
	connect( &CPreferences::Instance(), &CPreferences::TabGroupsChanged, m_pTabGroups, groupTabs );
	connect( &CPreferences::Instance(), &CPreferences::EditorWindowsChanged, this, [ this, groupTabs ]( bool bWindows ) {
		groupTabs();
		m_pTabs->SetWindowed( bWindows );
	} );

	// Discord's Rich Presence: the current tab's kind and file, the time since the start. Tabs
	// are renamed as files are saved, so it is looked at again now and then too.
	m_pDiscord = new CDiscordPresence( this );
	m_nStartedAt = QDateTime::currentSecsSinceEpoch();
	connect( &CPreferences::Instance(), &CPreferences::DiscordChanged, m_pDiscord, &CDiscordPresence::Reload );
	connect( &CPreferences::Instance(), &CPreferences::DiscordChanged, this, &CMainWindow::UpdateDiscord );
	connect( m_pTabs, &QTabWidget::currentChanged, this, &CMainWindow::UpdateDiscord );
	auto *pDiscordTimer = new QTimer( this );
	connect( pDiscordTimer, &QTimer::timeout, this, &CMainWindow::UpdateDiscord );
	pDiscordTimer->start( 5000 );
	// Each pane has its own header, so the Game and Folder tabs centre over the file tree and the
	// workspace pad over the editor tabs, both following the splitter between them.
	auto *pSideHeader = new QWidget;
	pSideHeader->setObjectName( QStringLiteral( "fileBrowserHeader" ) );
	auto *pSideHeaderLayout = new QHBoxLayout( pSideHeader );
	pSideHeaderLayout->setContentsMargins( 0, 0, 0, 0 );
	pSideHeaderLayout->setSpacing( 0 );
	pSideHeaderLayout->addStretch( 1 );
	pSideHeaderLayout->addWidget( pBrowserTabs, 0, Qt::AlignBottom );
	pSideHeaderLayout->addStretch( 1 );
	auto *pHeader = new QWidget;
	pHeader->setObjectName( QStringLiteral( "workspaceHeader" ) );
	auto *pHeaderLayout = new QHBoxLayout( pHeader );
	pHeaderLayout->setContentsMargins( 6, 0, 6, 0 );
	pHeaderLayout->setSpacing( 0 );
	auto *pPad = new QFrame;
	pPad->setObjectName( QStringLiteral( "workspacePad" ) );
	pPad->setStyleSheet( QStringLiteral( "QFrame#workspacePad { background: palette(base); border: 1px solid palette(mid); border-radius: 6px; }" ) );
	auto *pPadLayout = new QHBoxLayout( pPad );
	pPadLayout->setContentsMargins( 4, 1, 4, 1 );
	pPadLayout->setSpacing( 1 );
	auto *pHome = new QToolButton;
	m_pHomeButton = pHome;
	pHome->setIcon( ForegroundIcon( MakeMapIcon( MapIcon_t::MAP_ICON_HOME, Qt::white ) ) );
	pHome->setIconSize( QSize( 17, 17 ) );
	pHome->setObjectName( QStringLiteral( "homeButton" ) );
	pHome->setCheckable( true );
	pHome->setToolTip( tr( "Home: the files opened lately" ) );
	pHome->setAccessibleName( tr( "Home" ) );
	connect( pHome, &QToolButton::clicked, this, &CMainWindow::ShowHome );
	pPadLayout->addWidget( pHome );
	pPadLayout->addWidget( m_pTabGroups->GetBar() );
	pHeaderLayout->addStretch( 1 );
	pHeaderLayout->addWidget( pPad, 0 );
	pHeaderLayout->addStretch( 1 );
	groupTabs();
	// One height for both, so they read as one row.
	const int nHeaderHeight = std::max( pPad->sizeHint().height(), pBrowserTabs->sizeHint().height() );
	pHeader->setFixedHeight( nHeaderHeight );
	pSideHeader->setFixedHeight( nHeaderHeight );
	// Home is a circle the workspace buttons' height: the pad's, inside its margins.
	const int nHome = nHeaderHeight - pPadLayout->contentsMargins().top() - pPadLayout->contentsMargins().bottom();
	pHome->setFixedSize( nHome, nHome );
	pHome->setStyleSheet( QStringLiteral( "QToolButton { background: palette(button); border: 1px solid palette(mid); border-radius: %1px; }"
										  "QToolButton:hover { background: palette(alternate-base); }"
										  "QToolButton:focus, QToolButton:pressed, QToolButton:checked { border-color: palette(highlight); }" )
			.arg( nHome / 2 ) );
	auto *pSideColumn = new QWidget;
	pSideColumn->setObjectName( QStringLiteral( "fileBrowserColumn" ) );
	auto *pSideLayout = new QVBoxLayout( pSideColumn );
	pSideLayout->setContentsMargins( 0, 0, 0, 0 );
	pSideLayout->setSpacing( 0 );
	pSideLayout->addWidget( pSideHeader );
	pSideLayout->addWidget( m_pSides, 1 );

	auto *pEditorColumn = new QWidget;
	auto *pEditorLayout = new QVBoxLayout( pEditorColumn );
	pEditorLayout->setContentsMargins( 0, 0, 0, 0 );
	pEditorLayout->setSpacing( 0 );
	pEditorLayout->addWidget( pHeader );
	pEditorLayout->addWidget( BuildConfigBar() );
	m_pPages = new QStackedWidget;
	m_pPages->setObjectName( QStringLiteral( "mainPages" ) );
	m_pPages->addWidget( m_pHome );
	m_pPages->addWidget( m_pTabs );
	pEditorLayout->addWidget( m_pPages, 1 );
	SetHomeEntries( RecentEntries() );
	UpdatePage();

	m_pSplitter = new QSplitter;
	m_pSplitter->setObjectName( QStringLiteral( "fileTreeSplitter" ) );
	m_pSplitter->addWidget( pSideColumn );
	m_pSplitter->addWidget( pEditorColumn );
	m_pSplitter->setStretchFactor( 1, 3 );
	m_pSplitter->setSizes( { QSettings{}.value( QLatin1String( FILE_TREE_SHOWN_KEY ), true ).toBool() ? FILE_TREE_WIDTH : 0, 980 } );
	auto *pCentral = new QWidget;
	auto *pCentralLayout = new QVBoxLayout( pCentral );
	pCentralLayout->setContentsMargins( 0, 0, 0, 0 );
	pCentralLayout->setSpacing( 0 );
	pCentralLayout->addWidget( m_pSplitter, 1 );
	setCentralWidget( pCentral );

	m_pMounts = new QTableWidget( 0, 4 );
	m_pMounts->setHorizontalHeaderLabels( { tr( "Status" ), tr( "Search path" ), tr( "Path IDs" ), tr( "Mounted from" ) } );
	m_pMounts->horizontalHeader()->setStretchLastSection( true );
	m_pMounts->verticalHeader()->setVisible( false );
	m_pMounts->setEditTriggers( QAbstractItemView::NoEditTriggers );
	m_pMounts->setToolTip( tr( "Double-click a VPK to open it in its own tab" ) );
	connect( m_pMounts, &QTableWidget::cellDoubleClicked, this, [ this ]( int nRow ) {
		const auto &records = m_pFileSystem->GetRecords();
		if ( nRow >= 0 && nRow < static_cast<int>( records.size() ) && vt::vfs::CPackage::IsPackageFile( records[ static_cast<std::size_t>( nRow ) ].m_Location ) )
		{
			OpenPackage( ToQString( records[ static_cast<std::size_t>( nRow ) ].m_Location ) );
		}
	} );
	auto *pMountsDock = new QDockWidget( tr( "Search Paths" ), this );
	pMountsDock->setObjectName( QStringLiteral( "searchPathsDock" ) );
	pMountsDock->setWidget( m_pMounts );
	addDockWidget( Qt::BottomDockWidgetArea, pMountsDock );
	pMountsDock->hide();

	ConnectPlaybackStatus();
	UpdateGameLabel();
	statusBar()->addPermanentWidget( BuildFooter() );

	BuildMenus( pMountsDock->toggleViewAction() );
	m_pTabs->SetMenuSource( menuBar() );
	m_pTabs->SetWindowed( CPreferences::Instance().IsEditorWindows() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMainWindow::~CMainWindow()
{
	// The Game tree's rows point into the file system, which as a member goes before Qt
	// deletes the tree; a tree still on screen lays itself out once more on the way.
	if ( m_pModel )
		m_pModel->Clear();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::BuildMenus( QAction *pSearchPathsToggle )
{
	// Breeze can draw menu titles with KDE's text colour over a different qt6ct palette.
	menuBar()->setStyleSheet( QStringLiteral(
		"QMenuBar::item { color: palette(window-text); background: transparent; }"
		"QMenuBar::item:selected, QMenuBar::item:pressed { color: palette(highlighted-text); background: palette(highlight); }" ) );
	auto *pFile = menuBar()->addMenu( tr( "&File" ) );
	pFile->addAction( tr( "&New…" ), QKeySequence::New, this, &CMainWindow::ChooseNewFile )->setObjectName( QStringLiteral( "fileNewAction" ) );
	// Archives and compiled maps open through File… too: its chooser lists them.
	auto *pOpen = pFile->addMenu( tr( "&Open" ) );
	pOpen->setObjectName( QStringLiteral( "fileOpenMenu" ) );
	pOpen->addAction( tr( "&File…" ), QKeySequence::Open, this, &CMainWindow::ChooseFiles );
	pOpen->addAction( tr( "F&older…" ), QKeySequence{ Qt::CTRL | Qt::SHIFT | Qt::Key_O }, this, &CMainWindow::ChooseFolder );
	pOpen->addAction( tr( "Compiled Map &Without Recovery…" ), this, [ this ] {
			 const QString szFile = AskOpenFile( this, tr( "Open Compiled Map Without Recovery" ), LastFolderOr( m_Game ? ToQString( m_Game->m_GameDir / "maps" ) : QString{} ), tr( "Compiled maps (*.bsp);;All files (*)" ) );
			 if ( !szFile.isEmpty() )
				 OpenMapFile( szFile, false );
		 } )
		->setObjectName( QStringLiteral( "fileOpenRawMapAction" ) );
	auto *pGames = pOpen->addMenu( tr( "&Game" ) );
	connect( pGames, &QMenu::aboutToShow, this, [ this, pGames ] { FillGameMenu( pGames ); } );
	auto *pRecent = pOpen->addMenu( tr( "&Recent" ) );
	connect( pRecent, &QMenu::aboutToShow, this, [ this, pRecent ] { FillRecentMenu( pRecent ); } );
	pFile->addSeparator();
	// For a sky, saving is exporting its VTFs and VMTs.
	pFile->addAction( tr( "&Save" ), QKeySequence::Save, this, [ this ] {
		if ( CDetailEditor *pDetails = GetCurrentDetails() )
		{
			Save( pDetails );
		}
		else if ( CSoundEditor *pEditor = GetCurrentEditor() )
		{
			Save( pEditor );
		}
		else if ( CSkyEditor *pSky = GetCurrentSky() )
		{
			ExportSky( pSky, false );
		}
		else if ( CParticleEditor *pParticles = GetCurrentParticles() )
		{
			Save( pParticles );
		}
		else if ( CTextureEditor *pTexture = GetCurrentTexture() )
		{
			Save( pTexture );
		}
		else if ( CMaterialEditor *pMaterial = GetCurrentMaterial() )
		{
			Save( pMaterial );
		}
		else if ( auto *pPackage = qobject_cast<CVpkEditor *>( m_pTabs->currentWidget() ) )
		{
			pPackage->Save(); // a map's Stripper config
		}
		else if ( auto *pModel = qobject_cast<CModelEditor *>( m_pTabs->currentWidget() ) )
		{
			Save( pModel );
		}
		else if ( IEditorTab *pTab = AsEditorTab( m_pTabs->currentWidget() ) )
		{
			pTab->Save();
		}
	} );
	pFile->addAction( tr( "Save &As…" ), QKeySequence::SaveAs, this, [ this ] {
		if ( CDetailEditor *pDetails = GetCurrentDetails() )
		{
			SaveAs( pDetails );
		}
		else if ( CSoundEditor *pEditor = GetCurrentEditor() )
		{
			SaveAs( pEditor );
		}
		else if ( CSkyEditor *pSky = GetCurrentSky() )
		{
			ExportSky( pSky, true );
		}
		else if ( CParticleEditor *pParticles = GetCurrentParticles() )
		{
			SaveAs( pParticles );
		}
		else if ( CTextureEditor *pTexture = GetCurrentTexture() )
		{
			SaveAs( pTexture );
		}
		else if ( CMaterialEditor *pMaterial = GetCurrentMaterial() )
		{
			SaveAs( pMaterial );
		}
		else if ( auto *pModel = qobject_cast<CModelEditor *>( m_pTabs->currentWidget() ) )
		{
			SaveAs( pModel );
		}
		else if ( IEditorTab *pTab = AsEditorTab( m_pTabs->currentWidget() ) )
		{
			pTab->SaveAs();
		}
	} );
	pFile->addAction( tr( "&Close Tab" ), QKeySequence::Close, this, [ this ] {
		if ( GetCurrentDetails() || GetCurrentEditor() || GetCurrentSky() || GetCurrentParticles() || GetCurrentTexture() || GetCurrentMaterial() || qobject_cast<CModelEditor *>( m_pTabs->currentWidget() ) || qobject_cast<CVpkEditor *>( m_pTabs->currentWidget() ) || AsEditorTab( m_pTabs->currentWidget() ) )
		{
			CloseTab( m_pTabs->currentIndex() );
		}
	} );
	pFile->addSeparator();
	pFile->addAction( tr( "&Quit" ), QKeySequence::Quit, this, &QWidget::close );

	auto *pEdit = menuBar()->addMenu( tr( "&Edit" ) );
	QAction *pUndo = m_pUndoGroup->createUndoAction( this, tr( "&Undo" ) );
	pUndo->setShortcut( QKeySequence::Undo );
	QAction *pRedo = m_pUndoGroup->createRedoAction( this, tr( "&Redo" ) );
	pRedo->setShortcut( QKeySequence::Redo );
	pEdit->addAction( pUndo );
	pEdit->addAction( pRedo );
	pEdit->addSeparator();
	// The platform's shortcut where it has one (macOS), Ctrl+, elsewhere.
	const QKeySequence preferencesKey = QKeySequence::keyBindings( QKeySequence::Preferences ).isEmpty() ? QKeySequence{ Qt::CTRL | Qt::Key_Comma } : QKeySequence{ QKeySequence::Preferences };
	QAction *pPreferences = pEdit->addAction( tr( "&Preferences…" ), preferencesKey, this, &CMainWindow::ShowPreferences );
	pPreferences->setObjectName( QStringLiteral( "preferencesAction" ) );
	pPreferences->setMenuRole( QAction::PreferencesRole );

	auto *pGame = menuBar()->addMenu( tr( "&Game" ) );
	pGame->addAction( tr( "&Reload Files" ), QKeySequence::Refresh, this, &CMainWindow::Remount );
	pGame->addAction( tr( "Set &Write Folder…" ), this, &CMainWindow::ChooseWriteFolder );
	pGame->addAction( tr( "&Open Write Folder" ), this, [ this ] {
		if ( m_Game )
		{
			std::error_code ec;
			fs::create_directories( GetWriteFolder(), ec );
			QDesktopServices::openUrl( QUrl::fromLocalFile( ToQString( GetWriteFolder() ) ) );
		}
	} );
	pGame->addSeparator();
	pGame->addAction( pSearchPathsToggle );

	// Hammer's Map menu, for the map tabs only.
	m_pMapMenu = menuBar()->addMenu( tr( "&Map" ) );
	m_pMapMenu->setObjectName( QStringLiteral( "mapMenu" ) );
	m_pMapMenu->addAction( tr( "Map &Properties…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->ShowMapProperties();
		}
	} );
	m_pMapMenu->addAction( tr( "&Lighting…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->ShowLighting();
		}
	} );
	m_pMapMenu->addAction( tr( "&Go to Brush…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_GO_TO_BRUSH, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "&Transform…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_TRANSFORM, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Flip Hori&zontal" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_FLIP_HORIZONTAL, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Flip &Vertical" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_FLIP_VERTICAL, pMap->GetActiveView() );
		}
	} );
	QMenu *pAlign = m_pMapMenu->addMenu( tr( "&Align" ) );
	pAlign->setObjectName( QStringLiteral( "mapAlignMenu" ) );
	for ( const auto &[ szText, nAction ] : MapAlignActions() )
	{
		if ( szText.isEmpty() )
		{
			pAlign->addSeparator();
			continue;
		}
		pAlign->addAction( szText, this, [ this, nAction ] {
			if ( CMapEditor *pMap = GetCurrentMap() )
			{
				pMap->RunAction( nAction, pMap->GetActiveView() );
			}
		} );
	}
	m_pMapMenu->addAction( tr( "Replace &Textures…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_REPLACE_TEXTURES, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "&Find Entities…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_FIND_ENTITIES, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "&Entity Report…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_ENTITY_REPORT, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Check for &Problems…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_CHECK_PROBLEMS, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "&Radar Generator…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
			pMap->ShowRadarGenerator();
	} );
	m_pMapMenu->addAction( tr( "&Nodraw Faces Facing the Void" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_NODRAW_VOID_FACES, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Edit Cordon &Bounds" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_TOOL_CORDON, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Toggle Cordon &State" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_TOGGLE_CORDON, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Paste &Special…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_PASTE_SPECIAL, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Import &Stripper Config…" ), this, [ this ] {
				  if ( CMapEditor *pMap = GetCurrentMap() )
				  {
					  pMap->ImportStripperConfig();
				  }
			  } )
		->setObjectName( QStringLiteral( "mapImportStripper" ) );
	m_pMapMenu->addSeparator();
	m_pMapMenu->addAction( tr( "Make &Hollow…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_HOLLOW, pMap->GetActiveView() );
		}
	} );
	m_pMapMenu->addAction( tr( "Merge Brushes" ), this, [ this ] {
				  if ( auto *pMap = GetCurrentMap() )
					  pMap->MergeBrushes();
			  } )
		->setObjectName( QStringLiteral( "mapMergeBrushesAction" ) );
	m_pMapMenu->addAction( tr( "&Carve" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunAction( MapAction_t::MAP_ACTION_CARVE, pMap->GetActiveView() );
		}
	} );
	auto *pVertices = m_pMapMenu->addMenu( tr( "Merge Vertices" ) );
	pVertices->addAction( tr( "At Centre" ), this, [ this ] {if(auto *pMap=GetCurrentMap())pMap->GetBrushEdit().MergeVertices(true); } );
	pVertices->addAction( tr( "By Distance…" ), this, [ this ] {
		if ( auto *pMap = GetCurrentMap() )
		{
			bool bOk = false;
			const double flDistance = QInputDialog::getDouble( this, tr( "Merge Vertices" ), tr( "Maximum distance:" ), 1, 0.001, 16384, 3, &bOk );
			if ( bOk )
				pMap->GetBrushEdit().MergeVertices( false, flDistance );
		}
	} );
	auto *pInstancing = m_pMapMenu->addMenu( tr( "Instancing" ) );
	pInstancing->addAction( tr( "Edit Instance" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->EditInstance(); } )->setObjectName( QStringLiteral( "mapEditInstance" ) );
	pInstancing->addAction( tr( "Collapse Selection" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->CollapseInstances( false ); } )->setObjectName( QStringLiteral( "mapCollapseInstances" ) );
	pInstancing->addAction( tr( "Collapse All" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->CollapseInstances( true ); } )->setObjectName( QStringLiteral( "mapCollapseAllInstances" ) );
	m_pMapMenu->addSeparator();
	QAction *pRunMap = m_pMapMenu->addAction( tr( "&Run Map…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->RunMap();
		}
	} );
	pRunMap->setObjectName( QStringLiteral( "mapRunMapAction" ) );
	pRunMap->setToolTip( tr( "Compile the map with vbsp, vvis and vrad and run the game on it (F9 in a view)" ) );
	m_pMapMenu->addAction( tr( "&Load Pointfile…" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->LoadPointfile();
		}
	} );
	m_pMapMenu->addAction( tr( "&Unload Pointfile" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->UnloadPointfile();
		}
	} );
	m_pMapMenu->addAction( tr( "Go to Lea&k" ), this, [ this ] {
		if ( CMapEditor *pMap = GetCurrentMap() )
		{
			pMap->GoToLeak();
		}
	} );
	m_pMapMenu->addAction( tr( "Load Portal File…" ), this, [ this ] {
				  if ( auto *pMap = GetCurrentMap() )
					  pMap->LoadPortalFile();
			  } )
		->setObjectName( QStringLiteral( "mapLoadPortalFile" ) );
	m_pMapMenu->addAction( tr( "Unload Portal File" ), this, [ this ] {
				  if ( auto *pMap = GetCurrentMap() )
					  pMap->UnloadPortalFile();
			  } )
		->setObjectName( QStringLiteral( "mapUnloadPortalFile" ) );
	m_pMapMenu->menuAction()->setVisible( false );

	// Simple or regular names, everywhere and remembered.
	auto *pTools = menuBar()->addMenu( tr( "&Tools" ) );
	QAction *pModelBrowser = pTools->addAction( tr( "Browse M&odels" ), QKeySequence( Qt::CTRL | Qt::SHIFT | Qt::Key_M ), this, &CMainWindow::OpenModelBrowser );
	pModelBrowser->setObjectName( QStringLiteral( "modelBrowserAction" ) );
	auto *pSkies = pTools->addMenu( tr( "Open &Sky" ) );
	pSkies->setObjectName( QStringLiteral( "gameSkyMenu" ) );
	connect( pSkies, &QMenu::aboutToShow, this, [ this, pSkies ] { FillSkyMenu( pSkies ); } );
	auto *pManifests = pTools->addMenu( tr( "Generate &Manifest" ) );
	pManifests->addAction( tr( "&Soundscapes…" ), this, [ this ] { GenerateManifest( CManifestDialog::Format_t::FORMAT_SOUNDSCAPES ); } );
	pManifests->addAction( tr( "Sound&scripts…" ), this, [ this ] { GenerateManifest( CManifestDialog::Format_t::FORMAT_SOUNDSCRIPTS ); } );
	pManifests->addAction( tr( "&Particles…" ), this, [ this ] { GenerateManifest( CManifestDialog::Format_t::FORMAT_PARTICLES ); } );
	pManifests->addAction( tr( "A &Map's Particles…" ), this, &CMainWindow::ChooseMapParticles );
	pTools->addSeparator();
	auto *pCreatePrefab = pTools->addAction( tr( "Create Prefab..." ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->CreatePrefab(); } );
	pCreatePrefab->setObjectName( QStringLiteral( "mapCreatePrefabAction" ) );
	auto *pBuilding = pTools->addAction( tr( "&Building Generator…" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->ShowBuildingGenerator(); } );
	pBuilding->setObjectName( QStringLiteral( "mapBuildingAction" ) );
	auto *pTerrain = pTools->addAction( tr( "&Terrain Generator…" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->ShowTerrainGenerator(); } );
	pTerrain->setObjectName( QStringLiteral( "mapTerrainAction" ) );
	// Without a map the converter takes files only.
	auto *pHeightmap = pTools->addAction( tr( "&Height Map Converter…" ), this, [ this ] {
		if ( auto *pMap = GetCurrentMap() )
		{
			pMap->ShowHeightmapConverter();
			return;
		}
		auto *pDialog = new CHeightmapDialog( nullptr, {}, this );
		pDialog->setAttribute( Qt::WA_DeleteOnClose );
		pDialog->show();
	} );
	pHeightmap->setObjectName( QStringLiteral( "heightmapConverterAction" ) );
	auto *pWalk = pTools->addAction( tr( "&Walk as the Player" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->Walk(); } );
	pWalk->setObjectName( QStringLiteral( "mapWalkAction" ) );
	auto *pWalkLogic = pTools->addAction( tr( "Run the Map's &Logic While Walking" ) );
	pWalkLogic->setObjectName( QStringLiteral( "mapWalkLogicAction" ) );
	pWalkLogic->setCheckable( true );
	pWalkLogic->setToolTip( tr( "Walking runs the map's outputs and inputs as the game would: triggers, buttons (E), doors, trains, timers, messages and sounds. Off, walking only moves." ) );
	connect( pTools, &QMenu::aboutToShow, pWalkLogic, [ pWalkLogic ] { pWalkLogic->setChecked( CMapEditor::IsWalkLogicOn() ); } );
	connect( pWalkLogic, &QAction::toggled, this, []( bool bOn ) { CMapEditor::SetWalkLogicOn( bOn ); } );
	auto *pSprinkle = pTools->addAction( tr( "Sprinkle" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->RunAction( MapAction_t::MAP_ACTION_TOOL_SPRINKLE, pMap->GetActiveView() ); } );
	pSprinkle->setObjectName( QStringLiteral( "mapSprinkleAction" ) );
	auto *pPropper = pTools->addAction( tr( "Propper…" ), this, [ this ] { if ( auto *pMap = GetCurrentMap() ) pMap->ShowPropper(); } );
	pPropper->setObjectName( QStringLiteral( "mapPropperAction" ) );
	pTools->addSeparator();
	// The HUD: the game's own (whichever HUD its custom/ folders put first), each HUD found
	// in the game's custom/ by itself, and any HUD folder kept elsewhere.
	auto *pHud = pTools->addMenu( tr( "H&UD Editor" ) );
	pHud->setObjectName( QStringLiteral( "hudEditorMenu" ) );
	pHud->setToolTipsVisible( true );
	connect( pHud, &QMenu::aboutToShow, this, [ this, pHud ] {
		pHud->clear();
		QAction *pGame = pHud->addAction( tr( "The Game's HUD" ), this, [ this ] { OpenHudFile( QStringLiteral( "scripts/HudLayout.res" ) ); } );
		pGame->setObjectName( QStringLiteral( "hudEditorAction" ) );
		pGame->setToolTip( tr( "scripts/HudLayout.res as the game finds it, a custom HUD's when one is installed" ) );
		pGame->setEnabled( m_Game.has_value() );
		if ( m_Game )
		{
			const QDir custom( QFileInfo( ToQString( m_Game->m_File ) ).absolutePath() + QStringLiteral( "/custom" ) );
			for ( const QFileInfo &folder : custom.entryInfoList( QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name ) )
			{
				if ( IsHudFolder( folder.absoluteFilePath() ) )
					pHud->addAction( tr( "custom/%1" ).arg( folder.fileName() ), this, [ this, szFolder = folder.absoluteFilePath() ] { OpenHudFolder( szFolder ); } )->setToolTip( QDir::fromNativeSeparators( folder.absoluteFilePath() ) );
			}
		}
		pHud->addSeparator();
		QAction *pFolder = pHud->addAction( tr( "Open HUD Folder…" ), this, [ this ] {
			const QString szFolder = AskFolder( this, tr( "HUD Folder (the one holding its resource and scripts folders)" ), LastFolderOr( m_Game ? QFileInfo( ToQString( m_Game->m_File ) ).absolutePath() + QStringLiteral( "/custom" ) : QString{} ) );
			if ( !szFolder.isEmpty() )
				OpenHudFolder( szFolder );
		} );
		pFolder->setObjectName( QStringLiteral( "hudFolderAction" ) );
		pFolder->setToolTip( tr( "A custom HUD kept anywhere: its layout opens with its own scheme, fonts, icons and images, the game's for what it hasn't" ) );
		QAction *pMenu = pHud->addAction( tr( "The Game's Main Menu" ), this, [ this ] { OpenHudFile( QStringLiteral( "resource/GameMenu.res" ) ); } );
		pMenu->setToolTip( tr( "resource/GameMenu.res: the main menu's items, over the menu's background" ) );
		pMenu->setEnabled( m_Game.has_value() );
		pHud->addSeparator();
		for ( const char *pszScheme : { "resource/ClientScheme.res", "resource/SourceScheme.res" } )
		{
			QAction *pScheme = pHud->addAction( tr( "Edit %1" ).arg( QString::fromLatin1( pszScheme ).section( u'/', -1 ) ), this, [ this, szScheme = QString::fromLatin1( pszScheme ) ] { OpenSchemeFile( szScheme ); } );
			pScheme->setToolTip( tr( "The game's %1 in the scheme editor" ).arg( QString::fromLatin1( pszScheme ) ) );
			pScheme->setEnabled( m_Game.has_value() );
		}
	} );
	QAction *pDemo = pTools->addAction( tr( "&Demo Viewer…" ), this, [ this ] {
		const QString szFile = AskOpenFile( this, tr( "Open Demo" ), LastFolderOr( m_Game ? ToQString( m_Game->m_GameDir ) : QString{} ), tr( "Source demos (*.dem);;All files (*)" ) );
		if ( !szFile.isEmpty() )
			OpenDemoFile( szFile );
	} );
	pDemo->setObjectName( QStringLiteral( "demoViewerAction" ) );
	pDemo->setToolTip( tr( "A recorded demo (.dem): what it says about itself, its timeline, camera path and console commands" ) );
	connect( pTools, &QMenu::aboutToShow, this, [ this, pCreatePrefab, pBuilding, pSprinkle, pPropper ] {
		pCreatePrefab->setEnabled( GetCurrentMap() && !GetCurrentMap()->GetDocument().GetSelection().empty() );
		pSprinkle->setEnabled( GetCurrentMap() != nullptr );
		pPropper->setEnabled( GetCurrentMap() != nullptr );
		pBuilding->setEnabled( GetCurrentMap() != nullptr );
	} );

	auto *pView = menuBar()->addMenu( tr( "&View" ) );
	QAction *pSimple = pView->addAction( tr( "&Simple Interface" ) );
	pSimple->setObjectName( QStringLiteral( "simpleInterface" ) );
	pSimple->setCheckable( true );
	pSimple->setChecked( CInterfaceMode::Instance().IsSimple() );
	pSimple->setToolTip( tr( "Plain names with what each setting does, and advanced settings tucked away. "
							 "Off: the files' own names and every setting. Either way the files are edited the same" ) );
	connect( pSimple, &QAction::toggled, this, []( bool bOn ) { CInterfaceMode::Instance().SetSimple( bOn ); } );
	connect( &CInterfaceMode::Instance(), &CInterfaceMode::Changed, pSimple, &QAction::setChecked );
	pView->addSeparator();
	QAction *pHomeAction = pView->addAction( tr( "&Home" ), this, &CMainWindow::ShowHome );
	pHomeAction->setObjectName( QStringLiteral( "showHome" ) );
	pHomeAction->setShortcut( QKeySequence( Qt::ALT | Qt::Key_Home ) );
	pHomeAction->setToolTip( tr( "The Home page: the files opened lately" ) );
	pView->addSeparator();
	// Checked while the file tree has any width: dragging the splitter shut unchecks it.
	QAction *pFileTree = pView->addAction( tr( "&File Tree" ) );
	pFileTree->setObjectName( QStringLiteral( "fileTreeToggle" ) );
	pFileTree->setCheckable( true );
	pFileTree->setChecked( m_pSplitter->sizes().value( 0 ) > 0 );
	pFileTree->setToolTip( tr( "The game's and folders' files beside the editors" ) );
	connect( pFileTree, &QAction::toggled, this, [ this ]( bool bShow ) {
		QSettings{}.setValue( QLatin1String( FILE_TREE_SHOWN_KEY ), bShow );
		const QList<int> sizes = m_pSplitter->sizes();
		const int nTotal = sizes.value( 0 ) + sizes.value( 1 );
		if ( bShow == ( sizes.value( 0 ) > 0 ) )
			return;
		if ( !bShow )
			m_nFileTreeWidth = sizes.value( 0 );
		const int nWidth = bShow ? std::min( m_nFileTreeWidth > 0 ? m_nFileTreeWidth : FILE_TREE_WIDTH, nTotal / 2 ) : 0;
		m_pSplitter->setSizes( { nWidth, nTotal - nWidth } );
	} );
	// The current tab's panes (the Stripper editor's: entities, keys and values, config, problems).
	QMenu *pPanes = pView->addMenu( tr( "&Panes" ) );
	pPanes->setObjectName( QStringLiteral( "panesMenu" ) );
	const auto fillPanes = [ this, pPanes ] {
		pPanes->clear();
		IEditorTab *pTab = AsEditorTab( m_pTabs->currentWidget() );
		const QList<QAction *> actions = pTab ? pTab->GetPaneActions() : QList<QAction *>{};
		pPanes->addActions( actions );
		pPanes->menuAction()->setEnabled( !actions.isEmpty() );
	};
	connect( pPanes, &QMenu::aboutToShow, this, fillPanes );
	connect( pView, &QMenu::aboutToShow, this, fillPanes );
	connect( m_pSplitter, &QSplitter::splitterMoved, pFileTree, [ this, pFileTree ] {
		const bool bShown = m_pSplitter->sizes().value( 0 ) > 0;
		if ( bShown != pFileTree->isChecked() )
		{
			if ( !bShown )
				m_nFileTreeWidth = 0;
			pFileTree->setChecked( bShown );
		}
	} );

	auto *pHelp = menuBar()->addMenu( tr( "&Help" ) );
	pHelp->addAction( tr( "&Welcome Setup…" ), this, &CMainWindow::ShowWelcomeSetup )->setObjectName( QStringLiteral( "actionWelcomeSetup" ) );
	pHelp->addSeparator();
	pHelp->addAction( tr( "&About Vomit Tools" ), this, [ this ] { CAboutDialog{ this }.exec(); } );
	pHelp->addAction( tr( "About &Premium…" ), this, [ this ] { CPremiumDialog{ this }.exec(); } );
	pHelp->addAction( tr( "About &Qt" ), qApp, &QApplication::aboutQt );
}

//-----------------------------------------------------------------------------
// Purpose: Edition and build information at the right of the status bar.
//-----------------------------------------------------------------------------
QWidget *CMainWindow::BuildFooter()
{
	auto *pFooter = new QWidget( statusBar() );
	pFooter->setObjectName( QStringLiteral( "footer" ) );
	auto *pLayout = new QHBoxLayout( pFooter );
	pLayout->setContentsMargins( 12, 0, 8, 0 );
	pLayout->setSpacing( 0 );
	auto *pText = new CQuietLabel;
	pText->setObjectName( QStringLiteral( "footerVersion" ) );
	pLayout->addWidget( pText );
	auto *pOsGap = new QWidget;
	pOsGap->setFixedWidth( 12 );
	pLayout->addWidget( pOsGap );
	auto *pOs = new QLabel;
	pOs->setPixmap( OsLogo( style()->standardIcon( QStyle::SP_ComputerIcon ) ).pixmap( QSize( 16, 16 ), devicePixelRatioF() ) );
	pOs->setToolTip( QSysInfo::prettyProductName() );
	pOs->setAccessibleName( pOs->toolTip() );
	pLayout->addWidget( pOs );
	auto *pGap = new QWidget;
	pGap->setFixedWidth( 12 );
	pLayout->addWidget( pGap );
	auto *pMadeIn = new CQuietLabel( tr( "made in" ) );
	pLayout->addWidget( pMadeIn );
	pLayout->addSpacing( 5 );
	auto *pFlag = new QLabel;
	{
		// Twemoji draws the flag across the middle of a square; only the flag is shown.
		const QRectF flag( 0, 5, 36, 26 );
		const qreal flRatio = devicePixelRatioF();
		QImage picture = ReadPicture( QStringLiteral( ":/assets/flag-ph.svg" ), QSize( qRound( 14 * flRatio ), qRound( 10 * flRatio ) ), flag );
		picture.setDevicePixelRatio( flRatio );
		pFlag->setPixmap( QPixmap::fromImage( picture ) );
	}
	pFlag->setToolTip( tr( "Made in the Philippines" ) );
	pFlag->setAccessibleName( tr( "Philippines" ) );
	pLayout->addWidget( pFlag );
	const auto updateInfo = [ pFooter, pText, pOsGap, pOs, pGap, pMadeIn, pFlag ]( FooterInfo_t nInfo ) {
		const bool bFull = nInfo == FooterInfo_t::FOOTER_INFO_FULL;
		const QString szVersion = QString::fromUtf8( buildinfo::version );
		pText->setText( bFull ? tr( "Free Edition · %1" ).arg( szVersion ) : szVersion );
		pOsGap->setVisible( bFull );
		pOs->setVisible( bFull );
		pGap->setVisible( bFull );
		pMadeIn->setVisible( bFull );
		pFlag->setVisible( bFull );
		pFooter->setToolTip( bFull ? CAboutDialog::BuildDetails() : QString{} );
		pFooter->setVisible( nInfo != FooterInfo_t::FOOTER_INFO_HIDDEN );
	};
	connect( &CPreferences::Instance(), &CPreferences::FooterInfoChanged, pFooter, updateInfo );
	updateInfo( CPreferences::Instance().GetFooterInfo() );
	return pFooter;
}

//-----------------------------------------------------------------------------
// Purpose: Show playback feedback while the editor handles its own controls.
//-----------------------------------------------------------------------------
void CMainWindow::ConnectPlaybackStatus()
{
	connect( m_pPlayer, &CSoundPlayer::Started, this, [ this ]( const QString &szDescription ) {
		statusBar()->showMessage( tr( "Playing %1" ).arg( szDescription ), 4000 );
	} );
	connect( m_pPlayer, &CSoundPlayer::Failed, this, [ this ]( const QString &szMessage ) {
		statusBar()->showMessage( szMessage, 6000 );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The Source games in every Steam library, looked for once.
//-----------------------------------------------------------------------------
const std::vector<vt::vfs::SteamGame_t> &CMainWindow::FindSteamGames()
{
	if ( !m_SteamGames )
	{
		std::vector<fs::path> libraries;
		for ( const fs::path &root : SteamRoots() )
		{
			for ( const fs::path &library : vt::vfs::SteamLibraries( root ) )
			{
				if ( std::ranges::find( libraries, library ) == libraries.end() )
				{
					libraries.push_back( library );
				}
			}
		}
		m_SteamGames = vt::vfs::FindSourceGames( libraries );
	}
	return *m_SteamGames;
}

//-----------------------------------------------------------------------------
// Purpose: The setup's pages, then the game picked opened (unless it is the one open).
//-----------------------------------------------------------------------------
void CMainWindow::ShowWelcomeSetup()
{
	const QString szCurrent = m_Game ? QSettings{}.value( LAST_GAME_KEY ).toString() : QString{};
	CWelcomeDialog dialog( FindSteamGames(), szCurrent, this );
	if ( dialog.exec() != QDialog::Accepted )
	{
		return;
	}
	const QString szGame = dialog.GetChosenGame();
	if ( !szGame.isEmpty() && !( m_Game && QFileInfo{ szGame } == QFileInfo{ szCurrent } ) )
	{
		OpenGame( szGame );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::FillGameMenu( QMenu *pMenu )
{
	ClearMenu( pMenu );
	FindSteamGames();
	if ( m_SteamGames->empty() )
	{
		pMenu->addAction( tr( "No Source games found in Steam libraries" ) )->setEnabled( false );
	}
	for ( const auto &found : *m_SteamGames )
	{
		const QString szPath = ToQString( found.m_GameInfo );
		QAction *pAction = pMenu->addAction( QStringLiteral( "%1  (%2)" ).arg( QString::fromStdString( found.m_szName ), ToQString( found.m_GameInfo.parent_path().filename() ) ),
			this, [ this, szPath ] { OpenGame( szPath ); } );
		pAction->setToolTip( szPath );
	}
	pMenu->setToolTipsVisible( true );
	pMenu->addSeparator();
	pMenu->addAction( tr( "&Browse for gameinfo.txt…" ), this, &CMainWindow::ChooseGameInfo );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::FillRecentMenu( QMenu *pMenu )
{
	ClearMenu( pMenu );
	QSettings settings;
	const QStringList recent = settings.value( RECENT_KEY ).toStringList();
	const QVariantMap edited = settings.value( RECENT_EDITED_KEY ).toMap();
	// A long list: searchable, each file with its kind's icon, its name first and its folder
	// after it; the ones saved here say when.
	std::vector<PickerItem_t> items;
	std::vector<QIcon> icons;
	for ( const QString &szPath : recent )
	{
		const QFileInfo info{ szPath };
		if ( !info.exists() )
			continue;
		const bool bGame = info.fileName().compare( u"gameinfo.txt", Qt::CaseInsensitive ) == 0;
		QString szLabel = bGame ? tr( "%1 (game)" ).arg( info.dir().dirName() ) : info.fileName();
		const QString szFolder = QDir::fromNativeSeparators( info.absolutePath() );
		szLabel += QStringLiteral( "  \u2014  " ) + szFolder;
		QString szTip = QDir::fromNativeSeparators( szPath );
		if ( const QDateTime saved = edited.value( szPath ).toDateTime(); saved.isValid() )
		{
			szLabel = QStringLiteral( "\u270E " ) + szLabel;
			szTip += u'\n' + tr( "Edited here, saved %1" ).arg( QLocale{}.toString( saved, QLocale::ShortFormat ) );
		}
		items.push_back( { szLabel, szTip, [ this, szPath ] { OpenPath( szPath ); } } );
		icons.push_back( info.isDir() ? FolderIcon() : FileIcon( info.fileName() ) );
	}
	FillPicker( pMenu, std::move( items ), tr( "Nothing yet" ), std::move( icons ) );
	pMenu->addSeparator();
	pMenu->addAction( tr( "Clear" ), this, [ this ] {
		QSettings cleared;
		cleared.remove( RECENT_KEY );
		cleared.remove( RECENT_EDITED_KEY );
		cleared.remove( RECENT_OPENED_KEY );
		SetHomeEntries( {} );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::FillSkyMenu( QMenu *pMenu )
{
	ClearMenu( pMenu );
	if ( !m_Game )
	{
		pMenu->addAction( tr( "Open a game first" ) )->setEnabled( false );
		return;
	}
	// A game can have hundreds of skies: a searchable list, not a menu that runs off the screen.
	std::vector<PickerItem_t> items;
	for ( const std::string &szName : vt::sky::SkyNames( *m_pFileSystem ) )
	{
		const QString szSky = QString::fromStdString( szName );
		items.push_back( { szSky, {}, [ this, szSky ] { OpenSky( szSky ); } } );
	}
	FillPicker( pMenu, std::move( items ), tr( "This game has no skies" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::AddRecent( const QString &szPath, bool bSaved )
{
	QSettings settings;
	QStringList recent = settings.value( RECENT_KEY ).toStringList();
	const QString szClean = QDir::cleanPath( QFileInfo{ szPath }.absoluteFilePath() );
	recent.removeAll( szClean );
	recent.prepend( szClean );
	while ( recent.size() > RECENT_LIMIT )
	{
		recent.removeLast();
	}
	settings.setValue( RECENT_KEY, recent );
	QVariantMap edited = settings.value( RECENT_EDITED_KEY ).toMap();
	QVariantMap opened = settings.value( RECENT_OPENED_KEY ).toMap();
	if ( bSaved )
		edited.insert( szClean, QDateTime::currentDateTime() );
	else
		opened.insert( szClean, QDateTime::currentDateTime() );
	// Only those still listed.
	for ( QVariantMap *pTimes : { &edited, &opened } )
	{
		for ( auto it = pTimes->begin(); it != pTimes->end(); )
			it = recent.contains( it.key() ) ? std::next( it ) : pTimes->erase( it );
	}
	settings.setValue( RECENT_EDITED_KEY, edited );
	settings.setValue( RECENT_OPENED_KEY, opened );
	if ( m_bHome )
		SetHomeEntries( RecentEntries() );
}

//-----------------------------------------------------------------------------
// Purpose: Takes a file off the recent list (Home's right-click).
//-----------------------------------------------------------------------------
void CMainWindow::RemoveRecent( const QString &szPath )
{
	QSettings settings;
	QStringList recent = settings.value( RECENT_KEY ).toStringList();
	recent.removeAll( szPath );
	settings.setValue( RECENT_KEY, recent );
	for ( const char *pszKey : { RECENT_EDITED_KEY, RECENT_OPENED_KEY } )
	{
		QVariantMap times = settings.value( pszKey ).toMap();
		times.remove( szPath );
		settings.setValue( pszKey, times );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The tabs open now for Home's Continue card: by workspace in the strip's order when
//          there are workspaces, else as the tabs are.
//-----------------------------------------------------------------------------
std::vector<OpenTab_t> CMainWindow::OpenTabs() const
{
	std::vector<OpenTab_t> tabs;
	const auto add = [ this, &tabs ]( int i, const QString &szGroup ) {
		QString szText = m_pTabs->tabText( i );
		szText.remove( u'&' );
		tabs.push_back( { szGroup, szGroup.isEmpty() ? QIcon{} : CTabGroups::IconOf( szGroup ), szText.trimmed(), m_pTabs->tabIcon( i ), m_pTabs->widget( i ) } );
	};
	if ( !m_pTabGroups->IsEnabled() )
	{
		for ( int i = 1; i < m_pTabs->count(); i++ )
			add( i, {} );
		return tabs;
	}
	for ( const QString &szGroup : m_pTabGroups->GetGroups() )
	{
		for ( int i = 1; i < m_pTabs->count(); i++ )
		{
			if ( m_pTabGroups->GroupOf( m_pTabs->widget( i ) ) == szGroup )
				add( i, szGroup );
		}
	}
	return tabs;
}

//-----------------------------------------------------------------------------
// Purpose: The recent list, newest first, with when each was opened and saved here.
//-----------------------------------------------------------------------------
std::vector<RecentEntry_t> CMainWindow::RecentEntries() const
{
	QSettings settings;
	const QVariantMap edited = settings.value( RECENT_EDITED_KEY ).toMap();
	const QVariantMap opened = settings.value( RECENT_OPENED_KEY ).toMap();
	std::vector<RecentEntry_t> entries;
	for ( const QString &szPath : settings.value( RECENT_KEY ).toStringList() )
		entries.push_back( { szPath, opened.value( szPath ).toDateTime(), edited.value( szPath ).toDateTime() } );
	return entries;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ChooseGameInfo()
{
	const QString szStart = QSettings{}.value( LAST_GAME_KEY ).toString();
	const QString szFile = AskOpenFile( this, tr( "Open gameinfo.txt" ), szStart, tr( "Game info (gameinfo.txt);;All files (*)" ) );
	if ( !szFile.isEmpty() )
	{
		OpenGame( szFile );
	}
}

//-----------------------------------------------------------------------------
// Purpose: File > New: Home's New card floating over the window, narrowed to the workspace
//          shown.
//-----------------------------------------------------------------------------
void CMainWindow::ChooseNewFile()
{
	if ( !m_pNewPopup )
	{
		m_pNewPopup = new CNewPopup( this );
		connect( m_pNewPopup->GetPanel(), &CNewPanel::CreateRequested, this, &CMainWindow::CreateNew );
	}
	const QString szGroup = m_pTabGroups->IsEnabled() ? m_pTabGroups->GetCurrentGroup() : QString{};
	m_pNewPopup->GetPanel()->SetWorkspace( m_bHome || szGroup == QLatin1String( CTabGroups::ALL ) ? QString{} : szGroup );
	m_pNewPopup->ShowOver( this );
}

//-----------------------------------------------------------------------------
// Purpose: A document made from nothing, or an import of pictures, in a tab of its own; a
//          tab opened leaves Home.
//-----------------------------------------------------------------------------
void CMainWindow::CreateNew( NewFile_t nKind, const QString &szName )
{
	const int nTabs = m_pTabs->count();
	switch ( nKind )
	{
		case NewFile_t::NEW_FILE_MAP: NewMap( szName ); break;
		case NewFile_t::NEW_FILE_PARTICLES: NewParticleFile( szName.toLower() ); break;
		case NewFile_t::NEW_FILE_SKY:
		{
			auto *pDocument = new CSkyDocument;
			pDocument->SetName( szName );
			NewSky( pDocument );
			break;
		}
		case NewFile_t::NEW_FILE_DETAILS: NewDetailFile( szName ); break;
		case NewFile_t::NEW_FILE_SOUNDSCAPE: NewSoundFile( FileKind_t::FILE_KIND_SOUNDSCAPE, szName.toLower() ); break;
		case NewFile_t::NEW_FILE_SOUNDSCRIPT: NewSoundFile( FileKind_t::FILE_KIND_SOUNDSCRIPT, szName.toLower() ); break;
		case NewFile_t::NEW_FILE_SCRIPT: NewScript( szName ); break;
		case NewFile_t::NEW_FILE_STRIPPER: NewStripper( szName ); break;
		case NewFile_t::NEW_FILE_TEXTURE: ChooseNewTexture( szName ); break;
		case NewFile_t::NEW_FILE_BATCH: ChooseBatchConvert(); break;
	}
	if ( m_bHome && m_pTabs->count() > nTabs )
	{
		m_bHome = false;
		UpdatePage();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ChooseFiles()
{
	ChooseFilesOf( {} );
}

//-----------------------------------------------------------------------------
// Purpose: Files to open, of a workspace's kinds only (its Home's Open), or of any kind
//          (szGroup empty, or a group of the user's). Compiled maps picked in Maps open in
//          the map viewer, not as archives.
//-----------------------------------------------------------------------------
void CMainWindow::ChooseFilesOf( const QString &szGroup )
{
	const QString szOnly = WorkspaceOpenFilters( szGroup );
	if ( !szOnly.isEmpty() )
	{
		FileDialog_t dialog;
		dialog.m_nMode = FILE_DIALOG_MODE_OPEN_MANY;
		dialog.m_szTitle = tr( "Open %1" ).arg( szGroup );
		dialog.m_szStart = LastFolderOr( m_pFolders->GetFolder().isEmpty() && m_Game ? ToQString( m_Game->m_GameDir ) : m_pFolders->GetFolder() );
		dialog.m_szFilters = szOnly;
		const QStringList files = AskForFiles( this, dialog );
		const bool bMaps = szGroup == QCoreApplication::translate( "CTabGroups", "Maps" );
		QStringList others;
		for ( const QString &szFile : files )
		{
			if ( bMaps && szFile.endsWith( u".bsp", Qt::CaseInsensitive ) )
				OpenMapFile( szFile );
			else
				others.push_back( szFile );
		}
		if ( !others.isEmpty() )
			OpenPaths( others );
		return;
	}
	QSettings settings;
	FileDialog_t dialog;
	dialog.m_nMode = FILE_DIALOG_MODE_OPEN_MANY;
	dialog.m_szTitle = tr( "Open File" );
	dialog.m_szStart = LastFolderOr( m_pFolders->GetFolder().isEmpty() && m_Game ? ToQString( m_Game->m_GameDir ) : m_pFolders->GetFolder() );
	dialog.m_szFilters = tr( "Soundscapes and soundscripts (*.txt);;Detail files (*.vbsp);;Sounds (*.wav *.mp3);;Textures (*.vtf);;Models (*.mdl *.vvd *.vtx *.phy *.ani);;Sky faces and textures (*.vmt *.vtf *.png *.tga *.jpg *.jpeg *.bmp *.psd *.hdr);;Particles (*.pcf *.dmx);;"
							 "KeyValues (*.txt *.vmt *.vdf *.res);;Hammer maps (*.vmf *.vmm);;Archives and maps (*.vpk *.bsp *.gcf *.gma *.pak *.wad *.xzp *.zip);;Stripper configs (*.cfg);;Source demos (*.dem);;Game info (gameinfo.txt);;All files (*)" );
	const QStringList filters = dialog.m_szFilters.split( QStringLiteral( ";;" ) );
	const QString szLastPattern = settings.value( OPEN_FILTER_KEY ).toString();
	for ( const QString &szFilter : filters )
	{
		if ( szFilter.section( u'(', -1 ) == szLastPattern )
		{
			dialog.m_szFilter = szFilter;
			break;
		}
	}
	const QStringList files = AskForFiles( this, dialog );
	if ( files.isEmpty() )
		return;
	if ( filters.contains( dialog.m_szFilter ) )
		settings.setValue( OPEN_FILTER_KEY, dialog.m_szFilter.section( u'(', -1 ) );
	OpenPaths( files );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ChooseFolder()
{
	const QString szStart = LastFolderOr( !m_pFolders->GetFolder().isEmpty() ? m_pFolders->GetFolder() : m_Game ? ToQString( m_Game->m_GameDir )
																												: QDir::homePath() );
	const QString szFolder = AskFolder( this, tr( "Open Folder" ), szStart );
	if ( !szFolder.isEmpty() )
	{
		OpenFolder( szFolder );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An archive in a tab of its own, or the tab it's already in. A numbered VPK part opens
//          its _dir file.
//-----------------------------------------------------------------------------
CVpkEditor *CMainWindow::OpenPackage( const QString &szPath )
{
	DebugLog() << "opening archive" << szPath;
	std::string szError;
	CWaitCursor wait( m_pEditorLoading, tr( "Opening the archive…" ) );
	auto pPackage = vt::vfs::CPackage::Open( ToPath( szPath ), &szError );
	wait.Finish();
	if ( !pPackage )
	{
		QMessageBox::warning( this, tr( "Cannot open" ), QString::fromStdString( szError ) );
		return nullptr;
	}
	std::error_code ec;
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		auto *pOpen = qobject_cast<CVpkEditor *>( m_pTabs->widget( i ) );
		if ( pOpen && fs::equivalent( pOpen->GetPackage().GetFile(), pPackage->GetFile(), ec ) )
		{
			m_pTabs->setCurrentWidget( pOpen );
			return pOpen;
		}
	}
	// The game the archive belongs to supplies what it lacks, like the textures its materials name.
	AutoMountFor( szPath );
	AddRecent( ToQString( pPackage->GetFile() ) );
	const vt::material::Reader_t pfnGame = [ this ]( std::string_view szGamePath ) { return m_Game ? m_pFileSystem->Read( szGamePath ) : std::nullopt; };
	auto *pEditor = new CVpkEditor( std::move( pPackage ), m_pPlayer, pfnGame );
	connect( pEditor, &CVpkEditor::StatusMessage, this, [ this ]( const QString &szText ) { statusBar()->showMessage( szText, 5000 ); } );
	pEditor->SetCanOpen( []( const QString &szFile ) {
		return szFile.endsWith( u".mdl", Qt::CaseInsensitive ) || !vt::model::ModelPathsFor( szFile.toStdString() ).empty() || szFile.endsWith( u".vbsp", Qt::CaseInsensitive ) || szFile.endsWith( u".vtf", Qt::CaseInsensitive ) || szFile.endsWith( u".vmt", Qt::CaseInsensitive ) || IsParticlePath( szFile ) ||
			vt::sound::FileKindForPath( vt::vfs::NormalizePath( szFile.toStdString() ) ) != FileKind_t::FILE_KIND_UNKNOWN;
	} );
	connect( pEditor, &CVpkEditor::OpenRequested, this, [ this, pEditor ]( const QString &szFile ) { OpenArchiveFile( pEditor, szFile ); } );
	connect( pEditor, &CVpkEditor::ModifiedChanged, this, [ this, pEditor ]( bool bModified ) {
		m_pTabs->setTabText( m_pTabs->indexOf( pEditor ), ( bModified ? QStringLiteral( "*" ) : QString{} ) + pEditor->GetFileName() );
		UpdateTitle();
	} );
	connect( pEditor, &CVpkEditor::MapViewRequested, this, [ this, pEditor ] { OpenMapFile( ToQString( pEditor->GetPackage().GetFile() ) ); } );
	connect( pEditor, &CVpkEditor::MapParticlesRequested, this, [ this, pEditor ] {
		GenerateManifest( CManifestDialog::Format_t::FORMAT_PARTICLES, ToQString( pEditor->GetPackage().GetFile().stem() ), pEditor->GetPackage().GetBsp(), &pEditor->GetPackage() );
	} );
	const int nIndex = m_pTabs->addTab( pEditor, pEditor->GetFileName() );
	m_pTabs->setTabToolTip( nIndex, ToQString( pEditor->GetPackage().GetFile() ) );
	m_pTabs->setCurrentIndex( nIndex );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: What Discord shows: when the file open is to be shown, the verb for the tab's kind
//          and its file (as the tab names it, without the unsaved mark) with the editor's logo,
//          or the file browser's; else only the time since the app started.
//-----------------------------------------------------------------------------
void CMainWindow::UpdateDiscord()
{
	const int nIndex = m_pTabs->currentIndex();
	DiscordActivity_t activity;
	activity.m_nStart = m_nStartedAt;
	activity.m_szImageText = QStringLiteral( "vomit-tools " ) + QCoreApplication::applicationVersion();
	if ( !CPreferences::Instance().IsDiscordShowFile() )
	{
		// Only that the app is open, and for how long.
	}
	else if ( nIndex <= 0 )
	{
		activity.m_szState = tr( "Viewing the game's files" );
	}
	else
	{
		QString szFile = m_pTabs->tabText( nIndex );
		szFile.remove( u'&' );
		szFile.remove( u'*' );
		szFile = szFile.trimmed();
		// Stripper configs share the Scripts workspace but keep their own verb and picture.
		const QString szKind = CTabGroups::EditorNameOf( m_pTabs->widget( nIndex ) ) == QLatin1String( "stripper" ) ? QStringLiteral( "Stripper" ) : CTabGroups::KindOf( m_pTabs->widget( nIndex ) );
		activity.m_szState = DiscordVerb( szKind ) + u' ' + szFile;
		activity.m_szSmallImage = DiscordKindImage( szKind );
		activity.m_szSmallText = szKind;
	}
	m_pDiscord->SetActivity( activity );
}

//-----------------------------------------------------------------------------
// Purpose: A map's Stripper config with unsaved changes: save it, drop them, or keep the tab.
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CVpkEditor *pEditor )
{
	if ( !pEditor->IsModified() )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved Stripper Config" ), tr( "Save the changes to %1's Stripper config?" ).arg( pEditor->GetFileName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	return nAnswer == QMessageBox::Discard || ( nAnswer == QMessageBox::Save && pEditor->Save() );
}

//-----------------------------------------------------------------------------
// Purpose: The files that could be listed: the game's soundscapes, soundscripts or particle files.
//          For a map's particles, the files defining the systems its info_particle_systems use
//          (and what those spawn) come ticked, unless particles_manifest.txt loads them already;
//          files packed in the map come ticked too, since only a manifest loads them.
//-----------------------------------------------------------------------------
CManifestDialog *CMainWindow::MakeManifestDialog( CManifestDialog::Format_t nFormat, const QString &szMap, const vt::bsp::CBsp *pMap, const vt::vfs::CPackage *pPacked )
{
	using Format_t = CManifestDialog::Format_t;
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "Manifests belong to a game; open the game first." ) );
		return nullptr;
	}
	std::string szManifest;
	std::vector<CManifestDialog::File_t> files;
	if ( nFormat == Format_t::FORMAT_PARTICLES )
	{
		szManifest = szMap.isEmpty() ? std::string( vt::particles::MANIFEST_PATH ) : vt::particles::MapManifestPath( szMap.toStdString() );
		for ( const std::string &szPath : m_pFileSystem->Find( "particles", ".pcf", true ) )
		{
			files.push_back( { QString::fromStdString( szPath ), true, false, {} } );
		}
	}
	else
	{
		const FileKind_t nKind = nFormat == Format_t::FORMAT_SOUNDSCAPES ? FileKind_t::FILE_KIND_SOUNDSCAPE : FileKind_t::FILE_KIND_SOUNDSCRIPT;
		szManifest = std::string( vt::sound::ManifestPathFor( nKind ) );
		for ( const std::string &szPath : m_pFileSystem->Find( "scripts", ".txt" ) )
		{
			if ( vt::sound::FileKindForPath( szPath ) == nKind )
			{
				files.push_back( { QString::fromStdString( szPath ), true, false, {} } );
			}
		}
	}

	QStringList notes;
	if ( !szMap.isEmpty() && ( pMap || pPacked ) )
	{
		std::vector<vt::particles::SystemSummary_t> summaries;
		// Packed files first: the map's own versions of a system win.
		for ( const auto &entry : pPacked ? pPacked->GetEntries() : std::vector<vt::vfs::PackageEntry_t>{} )
		{
			const std::string szPath = vt::vfs::NormalizePath( entry.m_szPath );
			if ( !szPath.starts_with( "particles/" ) || !szPath.ends_with( ".pcf" ) )
			{
				continue;
			}
			if ( const auto bytes = pPacked->Read( entry ); bytes )
			{
				if ( const auto document = ReadParticleFile( *bytes ) )
				{
					auto packed = vt::particles::Summarize( *document, szPath );
					summaries.insert( summaries.end(), packed.begin(), packed.end() );
				}
			}
			auto it = std::ranges::find_if( files, [ &szPath ]( const auto &file ) { return vt::vfs::NormalizePath( file.m_szPath.toStdString() ) == szPath; } );
			if ( it == files.end() )
			{
				it = files.insert( files.end(), { QString::fromStdString( szPath ), true, false, {} } );
			}
			it->m_bSuggested = true;
			it->m_szWhy = tr( "packed in the map" );
		}
		const auto &game = ParticleGame();
		summaries.insert( summaries.end(), game.m_Systems.begin(), game.m_Systems.end() );
		std::vector<std::string> used;
		for ( const auto &entity : pMap ? pMap->GetEntities() : std::vector<vt::bsp::Entity_t>{} )
		{
			if ( vt::kv1::EqualsIgnoreCase( entity.Get( "classname" ), "info_particle_system" ) && !entity.Get( "effect_name" ).empty() )
			{
				used.emplace_back( entity.Get( "effect_name" ) );
			}
		}
		const auto needed = vt::particles::NeededFiles( summaries, used );
		const std::vector<std::string> global = game.m_Manifest.value_or( std::vector<std::string>{} );
		for ( const auto &[ file, systems ] : needed.m_Files )
		{
			auto it = std::ranges::find_if( files, [ &file ]( const auto &candidate ) { return vt::vfs::NormalizePath( candidate.m_szPath.toStdString() ) == vt::vfs::NormalizePath( file ); } );
			if ( it == files.end() )
			{
				it = files.insert( files.end(), { QString::fromStdString( file ), true, false, {} } );
			}
			QStringList names;
			for ( const auto &szSystem : systems )
			{
				names << QString::fromStdString( szSystem );
			}
			const bool bGlobal = std::ranges::find( global, vt::vfs::NormalizePath( file ) ) != global.end();
			const QString szUses = tr( "the map uses %1" ).arg( names.join( QStringLiteral( ", " ) ) );
			it->m_szWhy = it->m_szWhy.isEmpty() ? szUses : it->m_szWhy + QStringLiteral( "; " ) + szUses;
			if ( bGlobal )
			{
				it->m_szWhy += tr( " (particles_manifest.txt loads it already)" );
			}
			it->m_bSuggested = it->m_bSuggested || !bGlobal;
		}
		if ( !needed.m_Missing.empty() )
		{
			QStringList missing;
			for ( const auto &szName : needed.m_Missing )
			{
				missing << QString::fromStdString( szName );
			}
			notes << tr( "No particle file defines: %1" ).arg( missing.join( QStringLiteral( ", " ) ) );
		}
		if ( used.empty() )
		{
			notes << tr( "The map has no info_particle_system with an effect_name." );
		}
	}
	auto *pDialog = new CManifestDialog( nFormat, QString::fromStdString( szManifest ), m_pFileSystem->ReadText( szManifest ).value_or( std::string{} ), std::move( files ), this );
	pDialog->setProperty( "manifestPath", QString::fromStdString( szManifest ) );
	pDialog->SetNotes( notes.join( u'\n' ) );
	return pDialog;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::GenerateManifest( CManifestDialog::Format_t nFormat, const QString &szMap, const vt::bsp::CBsp *pMap, const vt::vfs::CPackage *pPacked )
{
	std::unique_ptr<CManifestDialog> pDialog( MakeManifestDialog( nFormat, szMap, pMap, pPacked ) );
	if ( !pDialog || pDialog->exec() != QDialog::Accepted )
	{
		return;
	}
	const std::string szPath = pDialog->property( "manifestPath" ).toString().toStdString();
	if ( const auto target = WriteGameFile( szPath, pDialog->GetText(), tr( "Manifest" ) ) )
	{
		m_ParticleGame.reset(); // the manifest it lists is cached there
		FilesWritten( { *target } );
		statusBar()->showMessage( tr( "Wrote %1" ).arg( ToQString( *target ) ), 8000 );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The game's maps are offered; any name will do. A map the game has suggests what it needs.
//-----------------------------------------------------------------------------
void CMainWindow::ChooseMapParticles()
{
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "Manifests belong to a game; open the game first." ) );
		return;
	}
	QStringList maps;
	for ( const std::string &szPath : m_pFileSystem->Find( "maps", ".bsp" ) )
	{
		maps << QFileInfo{ QString::fromStdString( szPath ) }.completeBaseName();
	}
	maps.removeDuplicates();
	maps.sort( Qt::CaseInsensitive );
	bool bOk = false;
	const QString szMap = QInputDialog::getItem( this, tr( "A Map's Particles" ), tr( "Make maps/<map>_particles.txt for:" ), maps, 0, true, &bOk ).trimmed();
	if ( !bOk || szMap.isEmpty() )
	{
		return;
	}
	if ( !vt::sky::IsValidName( szMap.toStdString() ) )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "\"%1\" isn't a map name." ).arg( szMap ) );
		return;
	}
	const std::string szBsp = "maps/" + szMap.toStdString() + ".bsp";
	const QString szDisk = DiskPathForGame( QString::fromStdString( szBsp ) );
	std::unique_ptr<vt::vfs::CPackage> pPackage = szDisk.isEmpty() ? nullptr : vt::vfs::CPackage::Open( ToPath( szDisk ) );
	GenerateManifest( CManifestDialog::Format_t::FORMAT_PARTICLES, szMap, pPackage ? pPackage->GetBsp() : nullptr, pPackage.get() );
}

//-----------------------------------------------------------------------------
// Purpose: A file from an archive tab in its editor, as a copy that has never been saved: Save
//          asks where, and the archive is left alone. Each open makes a new copy, since the
//          game's own file of the same path may be open too.
//-----------------------------------------------------------------------------
QWidget *CMainWindow::OpenArchiveFile( CVpkEditor *pArchive, const QString &szPath )
{
	// A model's other file opens the model it belongs to, from the archive or else the game.
	if ( const QString szMdl = ModelForCompanion( szPath, [ this, pArchive ]( const QString &szCandidate ) {
			 const std::string szGamePath = vt::vfs::NormalizePath( szCandidate.toStdString() );
			 return pArchive->GetPackage().Find( szGamePath ) || ( m_Game && m_pFileSystem->Resolve( szGamePath ) ) ? QString::fromStdString( szGamePath ) : QString{};
		 } );
		!szMdl.isEmpty() )
	{
		return OpenArchiveFile( pArchive, szMdl );
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the packed file…" ) );
	const auto bytes = pArchive->GetPackage().Read( szPath.toStdString() );
	if ( !bytes )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1 from %2." ).arg( szPath, pArchive->GetFileName() ) );
		return nullptr;
	}
	if ( szPath.endsWith( u".mdl", Qt::CaseInsensitive ) )
	{
		const QPointer<CVpkEditor> pSource = pArchive;
		wait.Finish();
		return AddModelEditor( szPath, [ this, pSource ]( std::string_view szFile ) -> std::optional<std::vector<std::byte>> {if(pSource)return pSource->GetReader()(szFile);return m_Game?m_pFileSystem->Read(szFile):std::nullopt; } );
	}
	const std::string szGamePath = vt::vfs::NormalizePath( szPath.toStdString() );
	const QString szName = QString::fromStdString( szGamePath );
	const std::string szText( reinterpret_cast<const char *>( bytes->data() ), bytes->size() );
	if ( szName.endsWith( u".vbsp" ) )
	{
		auto *pDocument = new CDetailDocument( szName, vt::kv1::Parse( szText ) );
		pDocument->MarkUnsaved();
		return AddDetailEditor( pDocument );
	}
	if ( const FileKind_t nKind = vt::sound::FileKindForPath( szGamePath ); nKind != FileKind_t::FILE_KIND_UNKNOWN )
	{
		auto *pDocument = new CSoundDocument( szName, nKind, vt::kv1::Parse( szText ) );
		pDocument->MarkUnsaved();
		return AddEditor( pDocument );
	}
	if ( auto particles = IsParticlePath( szName ) ? ReadParticleFile( *bytes ) : std::nullopt )
	{
		auto *pDocument = new CParticleDocument( szName, std::move( *particles ) );
		pDocument->MarkUnsaved();
		return AddParticleEditor( pDocument, pArchive->GetSharedPackage() );
	}
	if ( szName.endsWith( u".vtf" ) )
	{
		auto *pDocument = new CTextureDocument( szName, std::vector<std::byte>( *bytes ) );
		if ( pDocument->IsValid() )
		{
			pDocument->MarkUnsaved();
			return AddTextureEditor( pDocument, false );
		}
		delete pDocument;
	}
	if ( szName.endsWith( u".vmt" ) )
	{
		// Its textures come from the archive while that's open, then from the game.
		const QPointer<CVpkEditor> pSource = pArchive;
		const vt::material::Reader_t pfnRead = [ this, pSource ]( std::string_view szFile ) -> std::optional<std::vector<std::byte>> {
			if ( pSource )
			{
				return pSource->GetReader()( szFile );
			}
			return m_Game ? m_pFileSystem->Read( szFile ) : std::nullopt;
		};
		auto *pEditor = new CMaterialEditor( szName, QString::fromStdString( szText ), pfnRead );
		pEditor->MarkUnsaved();
		SetUpMaterial( pEditor );
		return AddMaterialEditor( pEditor );
	}
	wait.Finish();
	QMessageBox::warning( this, tr( "Cannot open" ), tr( "%1 has no editor in this version." ).arg( szPath ) );
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: Opens whatever is at path: a gameinfo.txt mounts its game, a folder opens in the folder
//          browser, a soundscape or soundscript opens in an editor, anything else in the preview.
//-----------------------------------------------------------------------------
void CMainWindow::OpenPath( const QString &szPath )
{
	const QFileInfo info{ szPath };
	if ( !info.exists() )
	{
		QMessageBox::warning( this, tr( "Not found" ), tr( "%1 does not exist." ).arg( QDir::fromNativeSeparators( szPath ) ) );
		return;
	}
	if ( info.isDir() )
	{
		OpenFolder( szPath );
	}
	else if ( info.fileName().compare( u"gameinfo.txt", Qt::CaseInsensitive ) == 0 )
	{
		OpenGame( szPath );
	}
	else
	{
		OpenDiskFile( szPath );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Opens several paths; the faces of one sky among them open that sky once.
//-----------------------------------------------------------------------------
void CMainWindow::OpenPaths( const QStringList &paths )
{
	QSet<QString> skies;
	for ( const QString &szPath : paths )
	{
		if ( const auto files = QFileInfo{ szPath }.isFile() ? SkyFilesFor( szPath ) : std::nullopt )
		{
			if ( !skies.contains( SkyOrigin( *files ) ) )
			{
				skies.insert( SkyOrigin( *files ) );
				AddRecent( szPath );
				OpenSkyFiles( *files );
			}
			continue;
		}
		OpenPath( szPath );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Files opened from disk still get the game's context (sound lookups, lint, manifests)
//          when they
//          belong to a game and none is mounted yet.
//-----------------------------------------------------------------------------
void CMainWindow::AutoMountFor( const QString &szPath )
{
	if ( m_Game )
	{
		return;
	}
	const QString szGameInfo = FindGameInfo( szPath );
	if ( !szGameInfo.isEmpty() && OpenGame( szGameInfo ) )
	{
		statusBar()->showMessage( tr( "Mounted %1 from %2" ).arg( QString::fromStdString( m_Game->m_szGame ), QDir::fromNativeSeparators( szGameInfo ) ), 8000 );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::OpenFolder( const QString &szFolder )
{
	m_pFolders->SetFolder( szFolder );
	m_pSides->setCurrentWidget( m_pFolders );
	QSettings{}.setValue( LAST_FOLDER_KEY, m_pFolders->GetFolder() );
	AddRecent( szFolder );
	AutoMountFor( szFolder );
}

//-----------------------------------------------------------------------------
// Purpose: Mounts the game whose gameinfo.txt is given. Returns false (and says why) on failure.
//-----------------------------------------------------------------------------
bool CMainWindow::OpenGame( const QString &szGameInfoPath )
{
	std::string szError;
	auto info = vt::vfs::CGameInfo::Load( ToPath( szGameInfoPath ), &szError );
	if ( !info )
	{
		QMessageBox::warning( this, tr( "Cannot open game" ), tr( "%1\n\n%2" ).arg( szGameInfoPath, QString::fromStdString( szError ) ) );
		return false;
	}
	// Files opened from a VPK belong to the game they came from; files on disk stay open.
	if ( m_Game && m_Game->m_File != info->m_File )
	{
		for ( int i = m_pTabs->count() - 1; i >= 0; i-- )
		{
			auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) );
			if ( pDetails && pDetails->GetDocument()->GetDiskPath().empty() && !pDetails->GetDocument()->IsNew() && !CloseTab( i ) )
			{
				return false;
			}
			auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( i ) );
			if ( pEditor && pEditor->GetDocument()->GetDiskPath().empty() && !pEditor->GetDocument()->IsNew() && !CloseTab( i ) )
			{
				return false;
			}
			auto *pParticles = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) );
			if ( pParticles && pParticles->GetDocument()->GetDiskPath().empty() && !pParticles->GetDocument()->IsNew() && !CloseTab( i ) )
			{
				return false;
			}
			IEditorTab *pTab = AsEditorTab( m_pTabs->widget( i ) );
			if ( pTab && pTab->IsFromGame() && !CloseTab( i ) )
			{
				return false;
			}
		}
	}
	DebugLog() << "opening the game" << szGameInfoPath;
	m_Game = std::move( info );
	// The Models home's browser read the game before: another is made for this one.
	if ( m_pWorkspaceHome && m_pHomeModels && m_pWorkspaceHome->GetSideWidget() == m_pHomeModels )
		m_pWorkspaceHome->SetSideWidget( {}, nullptr );
	delete m_pHomeModels.data();
	UpdatePage();
	QSettings{}.setValue( LAST_GAME_KEY, szGameInfoPath );
	AddRecent( szGameInfoPath );
	m_pSides->setCurrentWidget( m_pGameBrowser );
	Remount();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::Remount()
{
	if ( !m_Game )
	{
		return;
	}
	const QString szSelected = m_pFilter->mapToSource( m_pTree->currentIndex() ).data( CVfsModel::ROLE_PATH_ROLE ).toString();

	CWaitCursor wait( m_pGameLoading, tr( "Mounting the game…" ) );
	DebugLog() << "mounting" << ToQString( m_Game->m_File ) << "again, all of it";
	{
		CDebugTimer timer( QStringLiteral( "mounting the search paths" ) );
		// The tree's rows point at the mounts Mount is about to replace: emptied first, so a
		// repaint while the game loads doesn't read them.
		m_pModel->Clear();
		m_pFileSystem->Mount( *m_Game );
	}
	{
		m_pGameLoading->SetProgress( tr( "Listing game files…" ) );
		m_pGameLoading->repaint();
		CDebugTimer timer( QStringLiteral( "building the Game tree" ) );
		m_pModel->Rebuild( *m_pFileSystem );
	}
	DebugLog() << m_pModel->GetFileCount() << "files in the game," << m_pFileSystem->GetRecords().size() << "search paths";
	{
		m_pGameLoading->SetProgress( tr( "Indexing sounds…" ) );
		m_pGameLoading->repaint();
		CDebugTimer timer( QStringLiteral( "indexing the sounds" ) );
		m_SoundIndex.Rebuild( *m_pFileSystem );
	}
	wait.Finish();
	CDebugTimer timer( QStringLiteral( "updating the open tabs for the game" ) );

	m_ParticleGame.reset();
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) ) )
		{
			SetUpDetails( pDetails );
		}
		else if ( auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( i ) ) )
		{
			pEditor->Relint();
		}
		else if ( auto *pParticles = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) ) )
		{
			pParticles->SetGame( ParticleGame() );
		}
		else if ( auto *pBrowser = qobject_cast<CModelBrowser *>( m_pTabs->widget( i ) ) )
		{
			pBrowser->SetGame( *m_Game );
		}
		else if ( IEditorTab *pTab = AsEditorTab( m_pTabs->widget( i ) ) )
		{
			pTab->GameChanged( &*m_Game );
		}
	}
	SetPreferencesGame();
	if ( !szSelected.isEmpty() )
	{
		const QModelIndex index = m_pFilter->mapFromSource( m_pModel->IndexForPath( szSelected.toStdString() ) );
		const QSignalBlocker blocker{ m_pTree->selectionModel() };
		m_pTree->setCurrentIndex( index );
		m_pTree->scrollTo( index );
	}
	ShowMounts();
	UpdateGameLabel();
	UpdateTitle();
}

//-----------------------------------------------------------------------------
// Purpose: Adding a saved file to its folder mount and the tree takes a moment; a full Remount
//          reads every VPK and folder again. Only what the file can change is looked at again.
//-----------------------------------------------------------------------------
void CMainWindow::FilesWritten( const std::vector<fs::path> &files )
{
	if ( !m_Game )
	{
		return;
	}
	CDebugTimer timer( QStringLiteral( "taking in the saved files" ) );
	bool bSounds = false, bScripts = false, bArt = false, bParticles = false;
	for ( const fs::path &file : files )
	{
		const auto szPath = m_pFileSystem->AddLooseFile( file );
		DebugLog() << "saved" << ToQString( file ) << ( szPath ? QStringLiteral( "as the game's %1" ).arg( QString::fromStdString( *szPath ) ) : QStringLiteral( "outside the mounted folders" ) );
		if ( !szPath )
		{
			// Outside every mounted folder: a folder the game hasn't mounted yet (a new write folder
			// in custom/) is only found by mounting again; a file elsewhere isn't the game's.
			const fs::path inGame = file.lexically_normal().lexically_relative( m_Game->m_GameDir.parent_path().lexically_normal() );
			if ( !inGame.empty() && *inGame.begin() != ".." )
			{
				Remount();
				return;
			}
			continue;
		}
		if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( *szPath ) )
		{
			m_pModel->AddFile( *szPath, pMount );
		}
		const QString szGamePath = QString::fromStdString( *szPath );
		bSounds |= szGamePath.startsWith( u"sound/" );
		bScripts |= szGamePath.startsWith( u"scripts/" );
		bArt |= szGamePath.startsWith( u"materials/" ) || szGamePath.startsWith( u"models/" );
		bParticles |= IsParticlePath( szGamePath ) || szGamePath.startsWith( u"particles/" );
	}
	if ( bSounds )
	{
		m_SoundIndex.Rebuild( *m_pFileSystem );
	}
	if ( bParticles )
	{
		m_ParticleGame.reset();
	}
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) ); pDetails && bArt )
		{
			SetUpDetails( pDetails );
		}
		else if ( auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( i ) ); pEditor && ( bSounds || bScripts ) )
		{
			pEditor->Relint();
		}
		else if ( auto *pParticles = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) ); pParticles && bParticles )
		{
			pParticles->SetGame( ParticleGame() );
		}
	}
	UpdateGameLabel();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::UpdateGameLabel()
{
	if ( !m_Game )
	{
		for ( CHomePage *pHome : { m_pHome, m_pWorkspaceHome } )
			pHome->SetGame( {}, tr( "No game mounted" ), {} );
		return;
	}
	QIcon icon;
	for ( const fs::path &file : { m_Game->m_GameDir / "resource/game.ico", m_Game->m_GameDir / "game.ico" } )
	{
		if ( QFileInfo::exists( ToQString( file ) ) )
		{
			icon = QIcon( ToQString( file ) );
			break;
		}
	}
	if ( icon.isNull() )
		icon = QIcon::fromTheme( QStringLiteral( "applications-games" ), style()->standardIcon( QStyle::SP_DriveHDIcon ) );
	const QString szGame = QString::fromStdString( m_Game->m_szGame );
	for ( CHomePage *pHome : { m_pHome, m_pWorkspaceHome } )
		pHome->SetGame( icon, tr( "%L1 files" ).arg( m_pModel->GetFileCount() ), szGame + u'\n' + ToQString( m_Game->m_File ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ShowMounts()
{
	const auto &records = m_pFileSystem->GetRecords();
	m_pMounts->setRowCount( static_cast<int>( records.size() ) );
	for ( int nRow = 0; nRow < static_cast<int>( records.size() ); nRow++ )
	{
		const auto &record = records[ static_cast<std::size_t>( nRow ) ];
		QString szStatus;
		switch ( record.m_nStatus )
		{
			case vt::vfs::MountRecord_t::Status_t::STATUS_MOUNTED:
				szStatus = tr( "%n file(s)", nullptr, record.m_pMount ? static_cast<int>( record.m_pMount->GetFileCount() ) : 0 );
				break;
			case vt::vfs::MountRecord_t::Status_t::STATUS_MISSING:
				szStatus = tr( "missing" );
				break;
			case vt::vfs::MountRecord_t::Status_t::STATUS_FAILED:
				szStatus = tr( "failed: %1" ).arg( QString::fromStdString( record.m_szMessage ) );
				break;
		}
		QStringList ids;
		for ( const auto &szId : record.m_Ids )
		{
			ids << QString::fromStdString( szId );
		}
		m_pMounts->setItem( nRow, 0, new QTableWidgetItem( szStatus ) );
		m_pMounts->setItem( nRow, 1, new QTableWidgetItem( QString::fromStdString( record.m_szSearchPath ) ) );
		m_pMounts->setItem( nRow, 2, new QTableWidgetItem( ids.join( u'+' ) ) );
		m_pMounts->setItem( nRow, 3, new QTableWidgetItem( ToQString( record.m_Location ) ) );
	}
	m_pMounts->resizeColumnsToContents();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::SetPreview( QWidget *pView )
{
	if ( m_pTabGroups && m_pTabGroups->GetCurrentGroup() != QLatin1String( CTabGroups::ALL ) )
		m_pTabGroups->ShowGroup( QString::fromLatin1( CTabGroups::ALL ) );
	m_bHome = false;
	QLayout *pLayout = m_pPreviewHost->layout();
	while ( QLayoutItem *pItem = pLayout->takeAt( 0 ) )
	{
		// Deleted later, not now: the old view may be what asked for this one (a double-click on
		// a material's texture) and still be handling the mouse.
		if ( QWidget *pOld = pItem->widget() )
		{
			pOld->hide();
			// The welcome screen is kept for the next time nothing is previewed.
			if ( pOld != m_pWelcome )
				pOld->deleteLater();
		}
		delete pItem;
	}
	pLayout->addWidget( pView );
	pView->show();
	UpdatePage();
}

//-----------------------------------------------------------------------------
// Purpose: The Home page, its recent files read again.
//-----------------------------------------------------------------------------
void CMainWindow::ShowHome()
{
	m_bHome = true;
	SetHomeEntries( RecentEntries() );
	UpdatePage();
}

//-----------------------------------------------------------------------------
// Purpose: The recent files, for Home and the workspace's Home alike.
//-----------------------------------------------------------------------------
void CMainWindow::SetHomeEntries( const std::vector<RecentEntry_t> &entries )
{
	m_pHome->SetEntries( entries );
	m_pWorkspaceHome->SetEntries( entries );
}

//-----------------------------------------------------------------------------
// Purpose: Home, or the tabs: the first of them All's preview, or in a workspace its Home.
//-----------------------------------------------------------------------------
void CMainWindow::UpdatePage()
{
	if ( !m_pPages )
		return;
	m_pHomeButton->setChecked( m_bHome );
	// The first tab: All's preview, or the workspace's Home.
	const QString szGroup = m_pTabGroups->IsEnabled() ? m_pTabGroups->GetCurrentGroup() : QString{};
	const bool bWorkspace = !szGroup.isEmpty() && szGroup != QLatin1String( CTabGroups::ALL );
	m_pTabs->setTabText( 0, bWorkspace ? tr( "Home" ) : tr( "Preview" ) );
	static_cast<QTabWidget *>( m_pTabs )->setTabIcon( 0, bWorkspace ? CTabGroups::IconOf( szGroup ) : QIcon{} );
	if ( bWorkspace )
	{
		if ( m_pWorkspaceHome->GetWorkspace() != szGroup )
		{
			m_pWorkspaceHome->SetWorkspace( WorkspaceHome( szGroup ) );
			m_pWorkspaceHome->SetEntries( RecentEntries() );
		}
		m_pWorkspaceHome->SetOpenTabs( OpenTabs() );
		// The Models home browses the game's models in its right column.
		if ( szGroup == QCoreApplication::translate( "CTabGroups", "Models" ) )
		{
			if ( !m_pHomeModels && m_Game )
			{
				m_pHomeModels = new CModelBrowser( *m_Game );
				m_pHomeModels->setObjectName( QStringLiteral( "homeModelBrowser" ) );
				ConnectModelBrowser( m_pHomeModels );
			}
			if ( !m_pHomeModelsNoGame )
			{
				m_pHomeModelsNoGame = new QLabel( tr( "Open a game to browse its models." ) );
				m_pHomeModelsNoGame->setWordWrap( true );
			}
			m_pWorkspaceHome->SetSideWidget( tr( "Browse Models" ), m_pHomeModels ? static_cast<QWidget *>( m_pHomeModels ) : m_pHomeModelsNoGame );
		}
		else
		{
			m_pWorkspaceHome->SetSideWidget( {}, nullptr );
		}
		m_pFirstTab->setCurrentWidget( m_pWorkspaceHome );
	}
	else
	{
		m_pFirstTab->setCurrentWidget( m_pPreviewHost );
	}
	if ( m_bHome )
	{
		m_pHome->SetOpenTabs( OpenTabs() );
		m_pPages->setCurrentWidget( m_pHome );
		return;
	}
	m_pPages->setCurrentWidget( m_pTabs );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QWidget *CMainWindow::WithEditButton( QWidget *pView, const QString &szText, const QString &szButton, const std::function<void()> &pfnOpen, const QString &szSecond, const std::function<void()> &pfnSecond )
{
	auto *pWrapper = new QWidget;
	auto *pBar = new QHBoxLayout;
	pBar->setContentsMargins( 6, 6, 6, 0 );
	pBar->addWidget( new QLabel( szText ) );
	auto *pEdit = new QPushButton( szButton );
	connect( pEdit, &QPushButton::clicked, this, pfnOpen );
	pBar->addWidget( pEdit );
	if ( pfnSecond )
	{
		auto *pOther = new QPushButton( szSecond );
		connect( pOther, &QPushButton::clicked, this, pfnSecond );
		pBar->addWidget( pOther );
	}
	pBar->addStretch();
	auto *pLayout = new QVBoxLayout( pWrapper );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->addLayout( pBar );
	pLayout->addWidget( pView );
	return pWrapper;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::PreviewFile( const QModelIndex &proxyIndex )
{
	const QModelIndex index = m_pFilter->mapToSource( proxyIndex );
	if ( !index.isValid() || index.data( CVfsModel::ROLE_IS_DIRECTORY_ROLE ).toBool() )
	{
		return;
	}
	PreviewGameFile( index.data( CVfsModel::ROLE_PATH_ROLE ).toString(), index.siblingAtColumn( CVfsModel::COLUMN_SOURCE_COLUMN ).data( Qt::ToolTipRole ).toString() );
}

//-----------------------------------------------------------------------------
// Purpose: A file of the mounted game in the preview, with the button to edit it where it has an
//          editor.
//-----------------------------------------------------------------------------
void CMainWindow::PreviewGameFile( const QString &szPath, const QString &szSource )
{
	// The game folder's own VPKs are loose files in it too; they're shown, not read.
	if ( const QString szDisk = DiskPathForGame( szPath ); !szDisk.isEmpty() && vt::vfs::CPackage::IsPackageFile( ToPath( szDisk ) ) )
	{
		PreviewDiskFile( szDisk );
		return;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the preview…" ) );
	const auto bytes = m_pFileSystem->Read( szPath.toStdString() );
	if ( !bytes )
	{
		SetPreview( Placeholder( tr( "Could not read %1" ).arg( szPath ) ) );
		return;
	}
	const vt::material::Reader_t pfnRead = [ this ]( std::string_view szGamePath ) { return m_pFileSystem->Read( szGamePath ); };
	QWidget *pView = CreateFileView( szPath, szSource, *bytes, m_pPlayer, nullptr, pfnRead );
	LinkMaterial( pView, pfnRead, szPath, [ this, szPath, szSource ] { PreviewGameFile( szPath, szSource ); } );
	if ( CStripperEditor::IsStripperConfig( ToPath( szPath ), std::string_view{ reinterpret_cast<const char *>( bytes->data() ), bytes->size() } ) )
	{
		pView = WithEditButton( pView, tr( "This is a Stripper config." ), tr( "Open in Stripper Editor" ), [ this, szPath ] { OpenStripperFile( szPath ); } );
	}
	else if ( szPath.endsWith( u".mdl", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a model." ), tr( "Open Model Viewer" ), [ this, szPath ] { OpenModelFile( szPath ); } );
	}
	else if ( const QString szMdl = GameModelForCompanion( szPath ); !szMdl.isEmpty() )
	{
		pView = WithEditButton( pView, tr( "This is part of the model %1." ).arg( szMdl ), tr( "Open Model Viewer" ), [ this, szMdl ] { OpenModelFile( szMdl ); } );
	}
	else if ( szPath.endsWith( u".vbsp", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a detail file." ), tr( "Open in Details Editor" ), [ this, szPath ] { OpenDetailFile( szPath ); } );
	}
	else if ( szPath.endsWith( u".dem", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a demo." ), tr( "Open in Demo Viewer" ), [ this, szPath ] { OpenDemoFile( szPath ); } );
	}
	else if ( CSchemeEditor::IsSchemeFile( ToPath( szPath ), std::string_view{ reinterpret_cast<const char *>( bytes->data() ), bytes->size() } ) )
	{
		pView = WithEditButton( pView, tr( "This is a VGUI scheme." ), tr( "Open in Scheme Editor" ), [ this, szPath ] { OpenSchemeFile( szPath ); } );
	}
	else if ( CHudEditor::IsHudLayout( ToPath( szPath ), std::string_view{ reinterpret_cast<const char *>( bytes->data() ), bytes->size() } ) )
	{
		pView = WithEditButton( pView, tr( "This is a HUD layout." ), tr( "Open in HUD Editor" ), [ this, szPath ] { OpenHudFile( szPath ); } );
	}
	else if ( szPath.endsWith( u".vmf", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a Hammer map." ), tr( "Open Map Viewer" ), [ this, szPath ] { OpenMapFile( szPath ); } );
	}
	else if ( szPath.endsWith( u".bsp", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a compiled map." ), tr( "Open in Map Viewer" ), [ this, szPath ] { OpenMapFile( szPath ); }, tr( "Open Without Recovery" ), [ this, szPath ] { OpenMapFile( szPath, false ); } );
	}
	else if ( CScriptEditor::IsScriptFile( szPath ) )
	{
		pView = WithEditButton( pView, tr( "This is a %1 script." ).arg( CScriptEditor::LanguageName( CScriptEditor::LanguageFor( szPath ) ) ), tr( "Open in Script Editor" ), [ this, szPath ] { OpenScriptFile( szPath ); } );
	}
	else if ( const FileKind_t nKind = vt::sound::FileKindForPath( szPath.toStdString() ); nKind != FileKind_t::FILE_KIND_UNKNOWN )
	{
		pView = WithEditButton( pView, tr( "This is a %1 file." ).arg( KindName( nKind ) ), tr( "Open in Editor" ), [ this, szPath ] { OpenSoundFile( szPath ); } );
	}
	else if ( const QString szSky = SkyNameFor( szPath ); !szSky.isEmpty() )
	{
		const bool bMaterial = szPath.endsWith( u".vmt", Qt::CaseInsensitive );
		pView = WithEditButton( pView, tr( "This is part of the sky %1." ).arg( szSky ), tr( "Open Sky in Editor" ), [ this, szSky ] { OpenSky( szSky ); }, bMaterial ? tr( "Edit Material" ) : tr( "Open in Texture Editor" ), [ this, szPath ] { OpenSkyFaceFile( szPath ); } );
	}
	else if ( IsParticlePath( szPath ) && ReadParticleFile( *bytes ) )
	{
		pView = WithEditButton( pView, tr( "This is a particle file." ), tr( "Open in Particle Editor" ), [ this, szPath ] { OpenParticleFile( szPath ); } );
	}
	else if ( szPath.endsWith( u".vtf", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a texture." ), tr( "Open in Texture Editor" ), [ this, szPath ] { OpenTextureFile( szPath ); } );
	}
	else if ( szPath.endsWith( u".vmt", Qt::CaseInsensitive ) )
	{
		pView = WithEditButton( pView, tr( "This is a material." ), tr( "Edit Material" ), [ this, szPath ] { OpenMaterialFile( szPath ); } );
	}
	SetPreview( pView );
	m_pTabs->setCurrentWidget( m_pFirstTab );
}

//-----------------------------------------------------------------------------
// Purpose: The real file behind a game path, when it's a loose file; empty for files in VPKs.
//-----------------------------------------------------------------------------
QString CMainWindow::DiskPathForGame( const QString &szGamePath ) const
{
	const std::string szPath = vt::vfs::NormalizePath( szGamePath.toStdString() );
	const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( szPath );
	const auto disk = pMount ? pMount->DiskPath( szPath ) : std::nullopt;
	return disk ? ToQString( *disk ) : QString{};
}

//-----------------------------------------------------------------------------
// Purpose: A material's textures and included materials open in the preview when double-clicked,
//          with a button back to the material.
//-----------------------------------------------------------------------------
void CMainWindow::LinkMaterial( QWidget *pView, const vt::material::Reader_t &pfnRead, const QString &szMaterial, const std::function<void()> &pfnBack )
{
	auto *pMaterial = qobject_cast<CMaterialView *>( pView );
	if ( !pMaterial )
	{
		return;
	}
	connect( pMaterial, &CMaterialView::OpenRequested, this, [ this, pfnRead, szMaterial, pfnBack ]( const QString &szGamePath ) {
		const auto bytes = pfnRead ? pfnRead( szGamePath.toStdString() ) : std::nullopt;
		if ( !bytes )
		{
			statusBar()->showMessage( tr( "Could not read %1" ).arg( szGamePath ), 5000 );
			return;
		}
		QWidget *pLinked = CreateFileView( szGamePath, {}, *bytes, m_pPlayer, nullptr, pfnRead );
		LinkMaterial( pLinked, pfnRead, szGamePath, pfnBack );
		SetPreview( WithEditButton( pLinked, tr( "%1, named by %2." ).arg( szGamePath, szMaterial ), tr( "Back" ), pfnBack ) );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::PreviewDiskFile( const QString &szPath )
{
	// Archives run to gigabytes: they aren't read just to show what they are.
	if ( vt::vfs::CPackage::IsPackageFile( ToPath( szPath ) ) )
	{
		const QFileInfo info{ szPath };
		// A map is read for its packed files: the lumps sit in one file of tens of megabytes.
		if ( szPath.endsWith( u".bsp", Qt::CaseInsensitive ) )
		{
			CWaitCursor wait( m_pEditorLoading, tr( "Reading the map's packed files…" ) );
			std::string szError;
			if ( const auto pPackage = vt::vfs::CPackage::Open( ToPath( szPath ), &szError ) )
			{
				auto *pTree = new CPackageTreeView( info.fileName(), *pPackage );
				connect( pTree, &CPackageTreeView::FileActivated, this, [ this, szPath ]( const QString &szFile ) {
					if ( CVpkEditor *pEditor = OpenPackage( szPath ) )
						pEditor->Preview( szFile );
				} );
				SetPreview( WithEditButton( pTree, tr( "This is a compiled map." ), tr( "Open" ), [ this, szPath ] { OpenPackage( szPath ); }, tr( "Open in Map Viewer" ), [ this, szPath ] { OpenMapFile( QFileInfo( szPath ).absoluteFilePath() ); } ) );
				m_pTabs->setCurrentWidget( m_pFirstTab );
				return;
			}
			DebugLog() << "map preview:" << QString::fromStdString( szError );
		}
		SetPreview( WithEditButton( new CFileInfoView( info.fileName(), QDir::fromNativeSeparators( info.absolutePath() ), static_cast<std::size_t>( info.size() ) ),
			szPath.endsWith( u".bsp", Qt::CaseInsensitive ) ? tr( "This is a map." ) : tr( "This is an archive." ), tr( "Open" ), [ this, szPath ] { OpenPackage( szPath ); } ) );
		m_pTabs->setCurrentWidget( m_pFirstTab );
		return;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the preview…" ) );
	const auto data = ReadDiskFile( szPath );
	if ( !data )
	{
		SetPreview( Placeholder( tr( "Could not read %1" ).arg( QDir::fromNativeSeparators( szPath ) ) ) );
		return;
	}
	const QFileInfo info{ szPath };
	const vt::material::Reader_t pfnRead = vt::material::DiskReader( ToPath( szPath ), m_Game ? m_pFileSystem.get() : nullptr );
	QWidget *pView = CreateFileView( info.fileName(), QDir::fromNativeSeparators( info.absolutePath() ), AsBytes( *data ), m_pPlayer, nullptr, pfnRead );
	LinkMaterial( pView, pfnRead, info.fileName(), [ this, szPath ] { PreviewDiskFile( szPath ); } );
	if ( CStripperEditor::IsStripperConfig( ToPath( szPath ), std::string_view{ data->constData(), static_cast<std::size_t>( data->size() ) } ) )
	{
		pView = WithEditButton( pView, tr( "This is a Stripper config." ), tr( "Open in Stripper Editor" ), [ this, szPath ] { OpenStripperFile( szPath ); } );
	}
	else if ( const auto sky = SkyFilesFor( szPath ) )
	{
		const auto face = vt::sky::FaceFromFileName( info.fileName().toStdString() );
		pView = WithEditButton( pView, tr( "This is the %1 face of the sky %2 (%3 of its 6 faces are here)." ).arg( face ? QString::fromUtf8( vt::sky::Suffix( *face ) ) : QString{}, QString::fromStdString( sky->m_szName ) ).arg( sky->Count() ), tr( "Open Sky in Editor" ), [ this, szPath ] { OpenDiskFile( szPath ); }, info.suffix().compare( u"vmt", Qt::CaseInsensitive ) == 0 ? tr( "Edit Material" ) : tr( "Open in Texture Editor" ), [ this, szPath ] { OpenSkyFaceFile( szPath ); } );
	}
	else if ( info.suffix().compare( u"vbsp", Qt::CaseInsensitive ) == 0 )
	{
		pView = WithEditButton( pView, tr( "This is a detail file." ), tr( "Open in Details Editor" ), [ this, szPath ] { OpenDiskFile( szPath ); } );
	}
	else if ( CScriptEditor::IsScriptFile( szPath ) )
	{
		pView = WithEditButton( pView, tr( "This is a %1 script." ).arg( CScriptEditor::LanguageName( CScriptEditor::LanguageFor( szPath ) ) ), tr( "Open in Script Editor" ), [ this, szPath ] { OpenScriptFile( QFileInfo( szPath ).absoluteFilePath() ); } );
	}
	else if ( CSchemeEditor::IsSchemeFile( ToPath( szPath ), std::string_view{ data->constData(), static_cast<std::size_t>( data->size() ) } ) )
	{
		pView = WithEditButton( pView, tr( "This is a VGUI scheme." ), tr( "Open in Scheme Editor" ), [ this, szPath ] { OpenSchemeFile( szPath ); } );
	}
	else if ( CHudEditor::IsHudLayout( ToPath( szPath ), std::string_view{ data->constData(), static_cast<std::size_t>( data->size() ) } ) )
	{
		pView = WithEditButton( pView, tr( "This is a HUD layout." ), tr( "Open in HUD Editor" ), [ this, szPath ] { OpenHudFile( szPath ); } );
	}
	else if ( info.suffix().compare( u"bsp", Qt::CaseInsensitive ) == 0 )
	{
		pView = WithEditButton( pView, tr( "This is a compiled map." ), tr( "Open in Map Viewer" ), [ this, szPath ] { OpenMapFile( QFileInfo( szPath ).absoluteFilePath() ); }, tr( "Open Without Recovery" ), [ this, szPath ] { OpenMapFile( QFileInfo( szPath ).absoluteFilePath(), false ); } );
	}
	else if ( info.suffix().compare( u"vmf", Qt::CaseInsensitive ) == 0 || info.suffix().compare( u"vmm", Qt::CaseInsensitive ) == 0 )
	{
		pView = WithEditButton( pView, info.suffix().compare( u"vmm", Qt::CaseInsensitive ) == 0 ? tr( "This is a Hammer map manifest." ) : tr( "This is a Hammer map." ), tr( "Open Map Viewer" ), [ this, szPath ] { OpenDiskFile( szPath ); } );
	}
	else if ( info.suffix().compare( u"mdl", Qt::CaseInsensitive ) == 0 )
	{
		pView = WithEditButton( pView, tr( "This is a model." ), tr( "Open Model Viewer" ), [ this, szPath ] { OpenModelFile( szPath ); } );
	}
	else if ( const QString szMdl = DiskModelForCompanion( szPath ); !szMdl.isEmpty() )
	{
		pView = WithEditButton( pView, tr( "This is part of the model %1." ).arg( QFileInfo( szMdl ).fileName() ), tr( "Open Model Viewer" ), [ this, szMdl ] { OpenModelFile( szMdl ); } );
	}
	else if ( info.suffix().compare( u"txt", Qt::CaseInsensitive ) == 0 )
	{
		const FileKind_t nKind = vt::sound::GuessFileKind( info.fileName().toStdString(), vt::kv1::Parse( data->toStdString() ).m_Document );
		if ( nKind != FileKind_t::FILE_KIND_UNKNOWN )
		{
			pView = WithEditButton( pView, tr( "This is a %1 file." ).arg( KindName( nKind ) ), tr( "Open in Editor" ), [ this, szPath ] { OpenDiskFile( szPath ); } );
		}
	}
	else if ( ReadParticleFile( AsBytes( *data ) ) )
	{
		pView = WithEditButton( pView, tr( "This is a particle file." ), tr( "Open in Particle Editor" ), [ this, szPath ] { OpenDiskFile( szPath ); } );
	}
	else if ( info.suffix().compare( u"vtf", Qt::CaseInsensitive ) == 0 )
	{
		pView = WithEditButton( pView, tr( "This is a texture." ), tr( "Open in Texture Editor" ), [ this, szPath ] { OpenDiskFile( szPath ); } );
	}
	else if ( info.suffix().compare( u"vmt", Qt::CaseInsensitive ) == 0 )
	{
		pView = WithEditButton( pView, tr( "This is a material." ), tr( "Edit Material" ), [ this, szPath ] { OpenDiskFile( szPath ); } );
	}
	else if ( IsImageFile( szPath ) )
	{
		pView = WithEditButton( pView, tr( "This is a picture." ), tr( "Create VTF…" ), [ this, szPath ] { NewTextureFromFiles( { szPath } ); } );
	}
	SetPreview( pView );
	m_pTabs->setCurrentWidget( m_pFirstTab );
}

//-----------------------------------------------------------------------------
// Purpose: Opens a file from disk in the editor for its kind.
//-----------------------------------------------------------------------------
void CMainWindow::OpenDiskFile( const QString &szPath )
{
	OpenDiskFileAs( szPath, true );
}

//-----------------------------------------------------------------------------
// Purpose: A sky face's material or texture in the material or texture editor: the sky editor
//          shows the sky they make, these what each file says.
//-----------------------------------------------------------------------------
void CMainWindow::OpenSkyFaceFile( const QString &szPath )
{
	if ( QDir::isAbsolutePath( szPath ) )
	{
		OpenDiskFileAs( szPath, false );
	}
	else if ( szPath.endsWith( u".vmt", Qt::CaseInsensitive ) )
	{
		OpenMaterialFile( szPath );
	}
	else
	{
		OpenTextureFile( szPath );
	}
}

//-----------------------------------------------------------------------------
// Purpose: OpenDiskFile; bSkies false opens a sky's face files as what they are.
//-----------------------------------------------------------------------------
void CMainWindow::OpenDiskFileAs( const QString &szPath, bool bSkies )
{
	DebugLog() << "opening" << szPath;
	const QFileInfo info{ szPath };
	if ( info.fileName().compare( u"gameinfo.txt", Qt::CaseInsensitive ) == 0 )
	{
		OpenGame( szPath );
		return;
	}
	if ( vt::vfs::CPackage::IsPackageFile( ToPath( szPath ) ) )
	{
		OpenPackage( szPath );
		return;
	}
	AutoMountFor( szPath );
	AddRecent( szPath );
	// A rule [ "editor:<name>", pattern ] in vomit-tools.nut picks the editor before the file's
	// kind does.
	if ( const QString szEditor = CPreferences::Instance().RuleFor( QStringLiteral( "editor" ), info.absoluteFilePath() ); !szEditor.isEmpty() )
	{
		if ( szEditor == u"map" )
		{
			OpenMapFile( info.absoluteFilePath() );
			return;
		}
		if ( szEditor == u"model" )
		{
			OpenModelFile( info.absoluteFilePath() );
			return;
		}
		if ( szEditor == u"stripper" )
		{
			OpenStripperFile( info.absoluteFilePath() );
			return;
		}
		if ( szEditor == u"script" )
		{
			OpenScriptFile( info.absoluteFilePath() );
			return;
		}
		if ( szEditor == u"detail" )
		{
			if ( const auto data = ReadDiskFile( szPath ) )
			{
				const fs::path file = ToPath( info.absoluteFilePath() );
				auto *pDocument = new CDetailDocument( GamePathForDisk( file ), vt::kv1::Parse( data->toStdString() ) );
				pDocument->SetDiskPath( file );
				AddDetailEditor( pDocument );
				return;
			}
		}
	}
	if ( const auto sky = bSkies ? SkyFilesFor( szPath ) : std::nullopt )
	{
		OpenSkyFiles( *sky );
		return;
	}
	if ( info.suffix().compare( u"mdl", Qt::CaseInsensitive ) == 0 )
	{
		OpenModelFile( info.absoluteFilePath() );
		return;
	}
	if ( info.suffix().compare( u"dem", Qt::CaseInsensitive ) == 0 )
	{
		OpenDemoFile( info.absoluteFilePath() );
		return;
	}
	if ( info.suffix().compare( u"vmf", Qt::CaseInsensitive ) == 0 || info.suffix().compare( u"vmm", Qt::CaseInsensitive ) == 0 )
	{
		OpenMapFile( info.absoluteFilePath() );
		return;
	}
	if ( const QString szMdl = DiskModelForCompanion( info.absoluteFilePath() ); !szMdl.isEmpty() )
	{
		OpenModelFile( szMdl );
		return;
	}
	const fs::path file = ToPath( info.absoluteFilePath() );
	if ( auto *pDetails = DetailEditorFor( {}, file ) )
	{
		m_pTabs->setCurrentWidget( pDetails );
		return;
	}
	if ( CSoundEditor *pEditor = EditorForDisk( file ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return;
	}
	if ( CParticleEditor *pEditor = ParticleEditorForDisk( file ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return;
	}
	if ( CTextureEditor *pEditor = TextureEditorForDisk( file ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return;
	}
	if ( CMaterialEditor *pEditor = MaterialEditorFor( {}, file ) )
	{
		ShowMaterialEditor( pEditor );
		return;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the file…" ) );
	const auto data = ReadDiskFile( szPath );
	if ( !data )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( QDir::fromNativeSeparators( szPath ) ) );
		return;
	}
	if ( CStripperEditor::IsStripperConfig( file, std::string_view{ data->constData(), static_cast<std::size_t>( data->size() ) } ) )
	{
		wait.Finish();
		OpenStripperFile( info.absoluteFilePath() );
		return;
	}
	if ( CSchemeEditor::IsSchemeFile( file, std::string_view{ data->constData(), static_cast<std::size_t>( data->size() ) } ) )
	{
		wait.Finish();
		OpenSchemeFile( info.absoluteFilePath() );
		return;
	}
	if ( CHudEditor::IsHudLayout( file, std::string_view{ data->constData(), static_cast<std::size_t>( data->size() ) } ) )
	{
		wait.Finish();
		OpenHudFile( info.absoluteFilePath() );
		return;
	}
	if ( CScriptEditor::IsScriptFile( szPath ) )
	{
		wait.Finish();
		OpenScriptFile( info.absoluteFilePath() );
		return;
	}
	if ( info.suffix().compare( u"vbsp", Qt::CaseInsensitive ) == 0 )
	{
		auto *pDocument = new CDetailDocument( GamePathForDisk( file ), vt::kv1::Parse( data->toStdString() ) );
		pDocument->SetDiskPath( file );
		AddDetailEditor( pDocument );
		return;
	}
	if ( info.suffix().compare( u"txt", Qt::CaseInsensitive ) == 0 )
	{
		auto parsed = vt::kv1::Parse( data->toStdString() );
		const FileKind_t nKind = vt::sound::GuessFileKind( info.fileName().toStdString(), parsed.m_Document );
		if ( nKind != FileKind_t::FILE_KIND_UNKNOWN )
		{
			auto *pDocument = new CSoundDocument( GamePathForDisk( file ), nKind, std::move( parsed ) );
			pDocument->SetDiskPath( file );
			AddEditor( pDocument );
			return;
		}
	}
	if ( auto particles = ReadParticleFile( AsBytes( *data ) ) )
	{
		auto *pDocument = new CParticleDocument( GamePathForDisk( file ), std::move( *particles ) );
		pDocument->SetDiskPath( file );
		AddParticleEditor( pDocument );
		return;
	}
	if ( info.suffix().compare( u"vtf", Qt::CaseInsensitive ) == 0 )
	{
		auto *pDocument = new CTextureDocument( GamePathForDisk( file ), std::vector<std::byte>( AsBytes( *data ).begin(), AsBytes( *data ).end() ) );
		if ( pDocument->IsValid() )
		{
			pDocument->SetDiskPath( file );
			AddTextureEditor( pDocument );
			return;
		}
		delete pDocument;
	}
	if ( info.suffix().compare( u"vmt", Qt::CaseInsensitive ) == 0 )
	{
		// Textures are looked up beside it, and in the game when one is mounted then.
		const vt::material::Reader_t pfnRead = [ this, file ]( std::string_view szGamePath ) { return vt::material::DiskReader( file, m_Game ? m_pFileSystem.get() : nullptr )( szGamePath ); };
		auto *pEditor = new CMaterialEditor( GamePathForDisk( file ), QString::fromUtf8( *data ), pfnRead );
		pEditor->SetDiskPath( file );
		PlaceMaterial( pEditor );
		return;
	}
	wait.Finish();
	PreviewDiskFile( szPath );
}

//-----------------------------------------------------------------------------
// Purpose: Where a file on disk sits in the game ("scripts/soundscapes_x.txt"), as far as can be
//          told.
//-----------------------------------------------------------------------------
QString CMainWindow::GamePathForDisk( const fs::path &file ) const
{
	const fs::path normal = file.lexically_normal();
	for ( const auto &record : m_pFileSystem->GetRecords() )
	{
		if ( !record.m_pMount || record.m_pMount->GetKind() != vt::vfs::CMount::Kind_t::KIND_DIRECTORY )
		{
			continue;
		}
		const fs::path relative = normal.lexically_relative( record.m_Location.lexically_normal() );
		if ( !relative.empty() && *relative.begin() != ".." )
		{
			return QString::fromStdString( vt::vfs::NormalizePath( vt::vfs::ToUtf8( relative ) ) );
		}
	}
	const QString szFolder = QString::fromStdU16String( file.parent_path().filename().u16string() ).toLower();
	const QString szName = QString::fromStdU16String( file.filename().u16string() );
	return szFolder == u"scripts" || szFolder == u"maps" || szFolder == u"particles" ? szFolder + u'/' + szName : szName;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CSoundEditor *CMainWindow::EditorFor( const QString &szGamePath ) const
{
	const std::string szWanted = vt::vfs::NormalizePath( szGamePath.toStdString() );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( i ) ) )
		{
			if ( vt::vfs::NormalizePath( pEditor->GetDocument()->GetGamePath().toStdString() ) == szWanted )
			{
				return pEditor;
			}
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CSoundEditor *CMainWindow::EditorForDisk( const fs::path &file ) const
{
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( i ) ) )
		{
			std::error_code ec;
			const fs::path &open = pEditor->GetDocument()->GetDiskPath();
			if ( !open.empty() && fs::equivalent( open, file, ec ) )
			{
				return pEditor;
			}
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CSoundEditor *CMainWindow::GetCurrentEditor() const
{
	return qobject_cast<CSoundEditor *>( m_pTabs->currentWidget() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CSkyEditor *CMainWindow::GetCurrentSky() const
{
	return qobject_cast<CSkyEditor *>( m_pTabs->currentWidget() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CParticleEditor *CMainWindow::GetCurrentParticles() const
{
	return qobject_cast<CParticleEditor *>( m_pTabs->currentWidget() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CParticleEditor *CMainWindow::ParticleEditorFor( const QString &szGamePath ) const
{
	const std::string szWanted = vt::vfs::NormalizePath( szGamePath.toStdString() );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) ) )
		{
			if ( vt::vfs::NormalizePath( pEditor->GetDocument()->GetGamePath().toStdString() ) == szWanted )
			{
				return pEditor;
			}
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CParticleEditor *CMainWindow::ParticleEditorForDisk( const fs::path &file ) const
{
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) ) )
		{
			std::error_code ec;
			const fs::path &open = pEditor->GetDocument()->GetDiskPath();
			if ( !open.empty() && fs::equivalent( open, file, ec ) )
			{
				return pEditor;
			}
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: A new, empty skybox editor tab (or one for the given document).
//-----------------------------------------------------------------------------
CSkyEditor *CMainWindow::NewSky( CSkyDocument *pDocument )
{
	if ( !pDocument )
	{
		pDocument = new CSkyDocument;
	}
	auto *pEditor = new CSkyEditor( pDocument );
	m_pUndoGroup->addStack( pDocument->GetUndoStack() );
	const int nIndex = m_pTabs->addTab( pEditor, QString{} );
	const auto updateTab = [ this, pEditor ] {
		const CSkyDocument *pDoc = pEditor->GetDocument();
		const QString szName = pDoc->GetName().isEmpty() ? tr( "New Sky" ) : tr( "Sky: %1" ).arg( pDoc->GetName() );
		m_pTabs->setTabText( m_pTabs->indexOf( pEditor ), ( pDoc->IsModified() && pDoc->GetComplete() ? QStringLiteral( "*" ) : QString{} ) + szName );
		UpdateTitle();
	};
	connect( pDocument, &CSkyDocument::ModifiedChanged, this, updateTab );
	connect( pDocument, &CSkyDocument::NameChanged, this, updateTab );
	connect( pDocument, &CSkyDocument::FacesChanged, this, updateTab );
	connect( pEditor, &CSkyEditor::ExportRequested, this, [ this, pEditor ] { ExportSky( pEditor, false ); } );
	connect( pEditor, &CSkyEditor::ExportToRequested, this, [ this, pEditor ] { ExportSky( pEditor, true ); } );
	connect( pEditor, &CSkyEditor::EditMaterialRequested, this, &CMainWindow::OpenSkyFaceFile );
	connect( pEditor, &CSkyEditor::MaterialRequested, this, [ this ]( const QString &szMaterial ) {
		if ( QDir::isAbsolutePath( szMaterial ) )
		{
			PreviewDiskFile( szMaterial );
		}
		else
		{
			PreviewGameFile( szMaterial, {} );
		}
	} );
	updateTab();
	m_pTabs->setTabToolTip( nIndex, tr( "Skybox editor" ) );
	m_pTabs->setCurrentWidget( pEditor );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: Opens a sky the mounted game has (its materials/skybox/<name>rt.vmt and so on).
//-----------------------------------------------------------------------------
CSkyEditor *CMainWindow::OpenSky( const QString &szName )
{
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pSky = qobject_cast<CSkyEditor *>( m_pTabs->widget( i ) ); pSky && pSky->GetDocument()->GetName() == szName && !pSky->GetDocument()->IsModified() )
		{
			m_pTabs->setCurrentWidget( pSky );
			return pSky;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the skybox…" ) );
	const auto loaded = vt::sky::LoadSky( *m_pFileSystem, szName.toStdString() );
	wait.Finish();
	if ( std::ranges::all_of( loaded.m_Cube.m_Faces, &vt::texture::CImage::Empty ) )
	{
		QStringList problems;
		for ( const std::string &szProblem : loaded.m_Problems )
		{
			problems << QString::fromStdString( szProblem );
		}
		QMessageBox::warning( this, tr( "Open Sky" ), tr( "Could not open the sky %1:\n\n%2" ).arg( szName, problems.join( u'\n' ) ) );
		return nullptr;
	}
	auto *pDocument = new CSkyDocument;
	std::array<std::optional<CSkyDocument::Slot_t>, 6> faces;
	for ( vt::sky::Face_t nFace : vt::sky::FACES )
	{
		const std::size_t i = vt::sky::IndexOf( nFace );
		if ( !loaded.m_Cube.m_Faces[ i ].Empty() )
		{
			faces[ i ] = CSkyDocument::Slot_t{
				std::make_shared<const vt::texture::CImage>( loaded.m_Cube.m_Faces[ i ] ), QString::fromStdString( loaded.m_Textures[ i ] ), {}, loaded.m_Cube.m_Transforms[ i ], QString::fromStdString( loaded.m_Materials[ i ] ), {}, loaded.m_Cube.m_Proxies[ i ]
			};
		}
	}
	pDocument->SetName( szName );
	pDocument->SetSlots( faces, tr( "Open %1" ).arg( szName ) );
	pDocument->GetUndoStack()->clear();
	pDocument->MarkExported(); // it's what the game already has
	CSkyEditor *pEditor = NewSky( pDocument );
	if ( !loaded.m_Problems.empty() )
	{
		statusBar()->showMessage( QString::fromStdString( loaded.m_Problems.front() ), 10000 );
	}
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: Opens a sky saved as files on disk (found from one of its faces with
//          vt::sky::findSkyFiles).
//-----------------------------------------------------------------------------
CSkyEditor *CMainWindow::OpenSkyFiles( const vt::sky::CSkyFiles &files )
{
	const QString szOrigin = SkyOrigin( files );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pSky = qobject_cast<CSkyEditor *>( m_pTabs->widget( i ) ); pSky && pSky->GetDocument()->GetOrigin() == szOrigin )
		{
			m_pTabs->setCurrentWidget( pSky );
			return pSky;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the skybox…" ) );
	const auto loaded = vt::sky::LoadSkyFiles( files, m_Game ? m_pFileSystem.get() : nullptr );
	wait.Finish();
	if ( std::ranges::all_of( loaded.m_Cube.m_Faces, &vt::texture::CImage::Empty ) )
	{
		QMessageBox::warning( this, tr( "Open Sky" ), tr( "None of the faces of %1 could be read:\n\n%2" ).arg( QString::fromStdString( files.m_szName ), QString::fromStdString( loaded.m_Problems.empty() ? std::string{} : loaded.m_Problems.front() ) ) );
		return nullptr;
	}
	auto *pDocument = new CSkyDocument;
	std::array<std::optional<CSkyDocument::Slot_t>, 6> faces;
	for ( vt::sky::Face_t nFace : vt::sky::FACES )
	{
		const std::size_t i = vt::sky::IndexOf( nFace );
		if ( !loaded.m_Cube.m_Faces[ i ].Empty() )
		{
			faces[ i ] = CSkyDocument::Slot_t{
				std::make_shared<const vt::texture::CImage>( loaded.m_Cube.m_Faces[ i ] ), ToQString( files.m_Faces[ i ] ), {}, loaded.m_Cube.m_Transforms[ i ], QString::fromStdString( loaded.m_Materials[ i ] ), {}, loaded.m_Cube.m_Proxies[ i ]
			};
		}
	}
	pDocument->SetName( QString::fromStdString( files.m_szName ) );
	pDocument->SetSlots( faces, tr( "Open %1" ).arg( QString::fromStdString( files.m_szName ) ) );
	pDocument->GetUndoStack()->clear();
	pDocument->MarkExported(); // nothing changed yet
	pDocument->SetOrigin( szOrigin );
	// A sky from <folder>/materials/skybox is exported back into <folder>.
	for ( const auto &face : files.m_Faces )
	{
		const fs::path skybox = face.parent_path();
		if ( !face.empty() && files.m_bInSkyboxFolder && QString::fromStdU16String( skybox.parent_path().filename().u16string() ).compare( u"materials", Qt::CaseInsensitive ) == 0 )
		{
			pDocument->SetExportFolder( skybox.parent_path().parent_path() );
			break;
		}
	}
	CSkyEditor *pEditor = NewSky( pDocument );
	if ( !loaded.m_Problems.empty() )
	{
		statusBar()->showMessage( QString::fromStdString( loaded.m_Problems.front() ), 10000 );
	}
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: Writes the sky's VTFs and VMTs to the write folder, or to a folder the user picks.
//-----------------------------------------------------------------------------
bool CMainWindow::ExportSky( CSkyEditor *pEditor, bool bChooseFolder )
{
	CSkyDocument *pDocument = pEditor->GetDocument();
	if ( !pEditor->CanExport() )
	{
		QStringList errors;
		for ( const auto &issue : pEditor->GetIssues() )
		{
			if ( issue.m_nSeverity == CSkyEditor::Issue_t::Severity_t::SEVERITY_ERROR )
			{
				errors << QStringLiteral( "• " ) + issue.m_szMessage;
			}
		}
		m_pTabs->setCurrentWidget( pEditor );
		QMessageBox::warning( this, tr( "Export Sky" ), tr( "The sky can't be exported yet:\n\n%1" ).arg( errors.join( u'\n' ) ) );
		return false;
	}
	fs::path folder;
	if ( !bChooseFolder && !pDocument->GetExportFolder().empty() )
	{
		folder = pDocument->GetExportFolder();
	}
	else if ( bChooseFolder || !m_Game )
	{
		QSettings settings;
		const QString szStart = settings.value( SKY_EXPORT_KEY, m_Game ? ToQString( GetWriteFolder() ) : QDir::homePath() ).toString();
		const QString szPicked = AskFolder( this, tr( "Export Sky To (a game, mod or custom/ folder; files go under materials/skybox)" ), szStart );
		if ( szPicked.isEmpty() )
		{
			return false;
		}
		settings.setValue( SKY_EXPORT_KEY, szPicked );
		folder = ToPath( szPicked );
	}
	else
	{
		folder = GetWriteFolder();
	}

	// A sky of the same name elsewhere in the game gets replaced for every map that uses it.
	const std::string szMaterial = "materials/skybox/" + pDocument->GetName().toStdString() + "rt.vmt";
	if ( const vt::vfs::CMount *pMount = m_Game ? m_pFileSystem->Resolve( szMaterial ) : nullptr )
	{
		const auto disk = pMount->DiskPath( szMaterial );
		const fs::path relative = disk ? disk->lexically_normal().lexically_relative( folder.lexically_normal() ) : fs::path{};
		const bool bOurs = !relative.empty() && *relative.begin() != "..";
		if ( !bOurs && QMessageBox::question( this, tr( "Export Sky" ), tr( "The game already has a sky named %1 (in %2). Exporting under that name replaces it for every map that uses it, "
																			"as long as the export folder is one of the game's search paths.\n\nExport anyway?" )
																			.arg( pDocument->GetName(), ToQString( pMount->GetLocation() ) ) ) != QMessageBox::Yes )
		{
			return false;
		}
	}

	std::error_code ec;
	const bool bNewFolder = !fs::exists( folder, ec );
	QApplication::setOverrideCursor( Qt::WaitCursor );
	const auto files = vt::sky::ExportSky( pDocument->GetCube(), pDocument->GetExportOptions() );
	QApplication::restoreOverrideCursor();
	if ( files.empty() )
	{
		QMessageBox::critical( this, tr( "Export Sky" ), tr( "The sky could not be encoded." ) );
		return false;
	}
	// Replacing files this sky didn't just write (the ones it was opened from, say) is asked first.
	const auto nExisting = std::ranges::count_if( files, [ &folder, &ec ]( const auto &file ) { return fs::exists( folder / vt::vfs::FromUtf8( file.m_szPath ), ec ); } );
	if ( nExisting > 0 && pDocument->GetLastExportFolder() != folder && QMessageBox::question( this, tr( "Export Sky" ), tr( "%1 of the sky's files already exist in %2 and will be replaced.\n\nExport anyway?" ).arg( nExisting ).arg( ToQString( folder / "materials" / "skybox" ) ) ) != QMessageBox::Yes )
	{
		return false;
	}
	for ( const auto &file : files )
	{
		const fs::path target = folder / vt::vfs::FromUtf8( file.m_szPath );
		fs::create_directories( target.parent_path(), ec );
		QSaveFile out( ToQString( target ) );
		if ( !out.open( QIODevice::WriteOnly ) || out.write( reinterpret_cast<const char *>( file.m_Data.data() ), static_cast<qint64>( file.m_Data.size() ) ) != static_cast<qint64>( file.m_Data.size() ) || !out.commit() )
		{
			QMessageBox::critical( this, tr( "Export Sky" ), tr( "Could not write %1:\n%2" ).arg( ToQString( target ), out.errorString() ) );
			return false;
		}
	}
	pDocument->MarkExported();
	pDocument->SetLastExportFolder( folder );
	// The game only scans custom/ folders when it starts.
	pEditor->ShowExported( ToQString( folder / "materials" / "skybox" ) + ( bNewFolder && m_Game && !bChooseFolder ? tr( " (a new folder: restart the game once so it finds it)" ) : QString{} ) );
	statusBar()->showMessage( tr( "Exported %1 files for the sky %2" ).arg( files.size() ).arg( pDocument->GetName() ), 8000 );
	if ( m_Game )
	{
		Remount();
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The bar over the tabs that shows what vomit-tools.nut has wrong, until it's fixed.
//-----------------------------------------------------------------------------
QWidget *CMainWindow::BuildConfigBar()
{
	auto *pBar = new QFrame;
	pBar->setObjectName( QStringLiteral( "configProblems" ) );
	pBar->setFrameShape( QFrame::StyledPanel );
	auto *pLayout = new QHBoxLayout( pBar );
	pLayout->setContentsMargins( 8, 4, 8, 4 );
	auto *pIcon = new QLabel;
	pIcon->setPixmap( style()->standardIcon( QStyle::SP_MessageBoxWarning ).pixmap( 16, 16 ) );
	auto *pText = new QLabel;
	pText->setObjectName( QStringLiteral( "configProblemsText" ) );
	pText->setTextInteractionFlags( Qt::TextSelectableByMouse );
	auto *pOpen = new QPushButton( tr( "Open File" ) );
	connect( pOpen, &QPushButton::clicked, this, &CMainWindow::OpenConfigFile );
	auto *pReload = new QPushButton( tr( "Read Again" ) );
	connect( pReload, &QPushButton::clicked, this, [] { CPreferences::Instance().ReloadConfig(); } );
	pLayout->addWidget( pIcon );
	pLayout->addWidget( pText, 1 );
	pLayout->addWidget( pOpen );
	pLayout->addWidget( pReload );
	const auto update = [ pBar, pText ] {
		const QStringList &problems = CPreferences::Instance().GetConfigProblems();
		pBar->setVisible( !problems.isEmpty() );
		if ( problems.isEmpty() )
			return;
		pText->setText( problems.size() == 1 ? problems.front() : tr( "%1 (and %n more)", nullptr, static_cast<int>( problems.size() - 1 ) ).arg( problems.front() ) );
		pText->setToolTip( problems.join( u'\n' ) );
	};
	connect( &CPreferences::Instance(), &CPreferences::ConfigProblemsChanged, pBar, update );
	update();
	return pBar;
}

//-----------------------------------------------------------------------------
// Purpose: vomit-tools.nut in the desktop's editor for it.
//-----------------------------------------------------------------------------
void CMainWindow::OpenConfigFile()
{
	QDesktopServices::openUrl( QUrl::fromLocalFile( CPreferences::Instance().GetConfigPath() ) );
}

//-----------------------------------------------------------------------------
// Purpose: Opens a soundscape or soundscript from the mounted game in an editor tab.
//-----------------------------------------------------------------------------
CSoundEditor *CMainWindow::OpenSoundFile( const QString &szGamePath )
{
	if ( CSoundEditor *pEditor = EditorFor( szGamePath ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return pEditor;
	}
	const std::string szPath = vt::vfs::NormalizePath( szGamePath.toStdString() );
	const FileKind_t nKind = vt::sound::FileKindForPath( szPath );
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the sound script…" ) );
	const auto text = m_pFileSystem->ReadText( szPath );
	if ( nKind == FileKind_t::FILE_KIND_UNKNOWN || !text )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot edit" ), tr( "%1 is not a soundscape or soundscript file in the mounted game." ).arg( szGamePath ) );
		return nullptr;
	}
	auto *pDocument = new CSoundDocument( QString::fromStdString( szPath ), nKind, vt::kv1::Parse( *text ) );
	if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( szPath ) )
	{
		if ( auto disk = pMount->DiskPath( szPath ) )
		{
			pDocument->SetDiskPath( *disk );
		}
	}
	return AddEditor( pDocument );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CSoundEditor *CMainWindow::AddEditor( CSoundDocument *pDocument )
{
	auto *pEditor = new CSoundEditor( pDocument, m_SoundIndex, m_pPlayer );
	pDocument->setParent( pEditor );
	m_pUndoGroup->addStack( pDocument->GetUndoStack() );

	const int nIndex = m_pTabs->addTab( pEditor, pDocument->GetFileName() );
	m_pTabs->setTabToolTip( nIndex, pDocument->GetDiskPath().empty() ? pDocument->GetGamePath() : ToQString( pDocument->GetDiskPath() ) );
	const auto updateTab = [ this, pEditor ] {
		const int i = m_pTabs->indexOf( pEditor );
		const CSoundDocument *pDoc = pEditor->GetDocument();
		m_pTabs->setTabText( i, ( pDoc->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pDoc->GetFileName() );
		m_pTabs->setTabToolTip( i, pDoc->GetDiskPath().empty() ? pDoc->GetGamePath() : ToQString( pDoc->GetDiskPath() ) );
		UpdateTitle();
	};
	connect( pDocument, &CSoundDocument::ModifiedChanged, this, updateTab );
	connect( pEditor, &CSoundEditor::AddToManifestRequested, this, qOverload<CSoundDocument *>( &CMainWindow::AddToManifest ) );
	updateTab();
	m_pTabs->setCurrentWidget( pEditor );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::NewSoundFile( FileKind_t nKind, const QString &szName )
{
	const QString szPrefix = nKind == FileKind_t::FILE_KIND_SOUNDSCAPE ? QStringLiteral( "soundscapes_" ) : QStringLiteral( "game_sounds_" );
	// The prefix goes on by itself; typed anyway, it isn't doubled.
	QString szBare = szName;
	if ( szBare.startsWith( szPrefix ) )
	{
		szBare.remove( 0, szPrefix.size() );
	}
	if ( szBare.endsWith( QStringLiteral( ".txt" ) ) )
	{
		szBare.chop( 4 );
	}
	if ( szBare.isEmpty() )
	{
		QMessageBox::warning( this, tr( "No name" ), tr( "Give the file a name, such as your map's: it becomes scripts/%1<name>.txt." ).arg( szPrefix ) );
		return;
	}
	const QString &szFileName = szBare;
	if ( !QRegularExpression( QStringLiteral( "^[a-z0-9_.-]+$" ) ).match( szFileName ).hasMatch() )
	{
		QMessageBox::warning( this, tr( "Invalid name" ), tr( "Use letters, digits, '_', '-' and '.' only." ) );
		return;
	}
	const QString szGamePath = QStringLiteral( "scripts/%1%2.txt" ).arg( szPrefix, szFileName );
	if ( m_Game && m_pFileSystem->Resolve( szGamePath.toStdString() ) )
	{
		if ( QMessageBox::question( this, tr( "File exists" ), tr( "%1 already exists in the game. Open it instead?" ).arg( szGamePath ) ) == QMessageBox::Yes )
		{
			OpenSoundFile( szGamePath );
		}
		return;
	}
	auto *pDocument = new CSoundDocument( szGamePath, nKind, vt::kv1::Parse( "" ) );
	pDocument->MarkUnsaved();
	CSoundEditor *pEditor = AddEditor( pDocument );
	const QString szEntry = nKind == FileKind_t::FILE_KIND_SOUNDSCAPE ? szFileName + QStringLiteral( ".default" ) : szFileName + QStringLiteral( ".sound" );
	pDocument->InsertEntry( 0, EntryTemplate( *pDocument, szEntry.toStdString() ), tr( "New %1" ).arg( szEntry ) );
	pEditor->SelectEntry( 0 );
}

//-----------------------------------------------------------------------------
// Purpose: The mounted game's particle operators, materials and manifest, collected when first
//          needed.
//-----------------------------------------------------------------------------
const ParticleGame_t &CMainWindow::ParticleGame()
{
	if ( m_ParticleGame )
	{
		return *m_ParticleGame;
	}
	ParticleGame_t game;
	if ( m_Game )
	{
		CDebugTimer timer( QStringLiteral( "reading the game's particle files" ) );
		CWaitCursor wait;
		auto pSchema = std::make_shared<vt::particles::CSchema>();
		for ( const std::string &szPath : m_pFileSystem->Find( "particles", ".pcf", true ) )
		{
			const auto bytes = m_pFileSystem->Read( szPath );
			const auto document = bytes ? ReadParticleFile( *bytes ) : std::nullopt;
			if ( !document )
			{
				continue;
			}
			pSchema->Add( *document );
			auto summaries = vt::particles::Summarize( *document, szPath );
			game.m_Systems.insert( game.m_Systems.end(), std::make_move_iterator( summaries.begin() ), std::make_move_iterator( summaries.end() ) );
			for ( std::int32_t nSystem : vt::particles::Systems( *document ) )
			{
				pSchema->AddSystemFile( document->m_Elements[ static_cast<std::size_t>( nSystem ) ].m_szName, szPath );
			}
		}
		pSchema->Finish();
		game.m_pSchema = std::move( pSchema );
		game.m_pfnFileExists = [ pFileSystem = m_pFileSystem.get() ]( std::string_view szPath ) { return pFileSystem->Resolve( szPath ) != nullptr; };
		game.m_pfnReadFile = [ pFileSystem = m_pFileSystem.get() ]( std::string_view szPath ) { return pFileSystem->Read( szPath ); };
		game.m_Info = m_Game;
		game.m_Manifest = vt::particles::ManifestFiles( vt::kv1::Parse( m_pFileSystem->ReadText( vt::particles::MANIFEST_PATH ).value_or( std::string{} ) ).m_Document );
		for ( const auto &[ path, mount ] : m_pFileSystem->Files() )
		{
			if ( path.starts_with( "materials/" ) && path.ends_with( ".vmt" ) && !path.starts_with( "materials/skybox/" ) )
			{
				game.m_Materials << QString::fromStdString( path.substr( 10 ) );
			}
			else if ( path.starts_with( "models/" ) && path.ends_with( ".mdl" ) )
			{
				game.m_Models << QString::fromStdString( path );
			}
		}
	}
	m_ParticleGame = std::move( game );
	return *m_ParticleGame;
}

//-----------------------------------------------------------------------------
// Purpose: Edit > Preferences: one window, raised again when it is already open.
//-----------------------------------------------------------------------------
CPreferencesDialog *CMainWindow::ShowPreferences()
{
	if ( !m_pPreferences )
	{
		m_pPreferences = new CPreferencesDialog( this );
		// Cancelled, its controls show what was put back only once it is made again.
		connect( m_pPreferences, &QDialog::rejected, this, [ this ] {
			m_pPreferences->deleteLater();
			m_pPreferences = nullptr;
		} );
	}
	SetPreferencesGame();
	m_pPreferences->show();
	m_pPreferences->raise();
	m_pPreferences->activateWindow();
	return m_pPreferences;
}

//-----------------------------------------------------------------------------
// Purpose: Preferences > Maps > General edits the open game's Hammer entry.
//-----------------------------------------------------------------------------
void CMainWindow::SetPreferencesGame()
{
	if ( !m_pPreferences )
		return;
	if ( !m_Game )
	{
		m_pPreferences->SetGame( {}, {}, {} );
		return;
	}
	m_pPreferences->SetGame( m_Game->m_GameDir, QString::fromStdString( m_Game->m_szGame ), [ this ] { return m_pFileSystem->Find( "materials", ".vmt", true ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Shows the search over every particle system, with query typed in.
//-----------------------------------------------------------------------------
CParticleSearch *CMainWindow::FindParticleSystem( const QString &szQuery )
{
	if ( !m_pParticleSearch )
	{
		// The game's files as they are on disk, except the open ones, which may have unsaved changes.
		m_pParticleSearch = new CParticleSearch( [ this ] {
			std::vector<vt::particles::SystemSummary_t> systems;
			std::set<std::string> open;
			for ( int i = 0; i < m_pTabs->count(); i++ )
			{
				if ( auto *pEditor = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) ) )
				{
					const std::string szPath = vt::vfs::NormalizePath( pEditor->GetDocument()->GetGamePath().toStdString() );
					open.insert( szPath );
					auto summaries = vt::particles::Summarize( pEditor->GetDocument()->GetDocument(), szPath );
					systems.insert( systems.end(), summaries.begin(), summaries.end() );
				}
			}
			for ( const auto &system : ParticleGame().m_Systems )
			{
				if ( !open.contains( system.m_szFile ) )
				{
					systems.push_back( system );
				}
			}
			return systems;
		},
			this );
		connect( m_pParticleSearch, &CParticleSearch::OpenRequested, this, &CMainWindow::OpenParticleSystem );
	}
	m_pParticleSearch->show();
	m_pParticleSearch->raise();
	m_pParticleSearch->activateWindow();
	if ( !szQuery.isEmpty() )
	{
		m_pParticleSearch->SetQuery( szQuery );
	}
	return m_pParticleSearch;
}

//-----------------------------------------------------------------------------
// Purpose: The file's tab as it is, if open (it may hold unsaved systems), else opened.
//-----------------------------------------------------------------------------
CParticleEditor *CMainWindow::OpenParticleSystem( const QString &szFile, const QString &szSystem )
{
	CParticleEditor *pEditor = ParticleEditorFor( szFile );
	if ( !pEditor )
	{
		pEditor = OpenParticleFile( szFile );
	}
	if ( pEditor )
	{
		m_pTabs->setCurrentWidget( pEditor );
		if ( const auto found = vt::particles::FindSystem( pEditor->GetDocument()->GetDocument(), szSystem.toStdString() ) )
		{
			pEditor->SelectSystem( *found );
		}
	}
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: Each asset in the editor the game file browser would open it in; soundscapes and
//          soundscripts with their entry selected, found again by name in the tab, which
//          may have been edited since the file was read.
//-----------------------------------------------------------------------------
void CMainWindow::OpenMapAsset( MapAsset_t nAsset, const QString &szFile, const QString &szEntry )
{
	switch ( nAsset )
	{
		case MapAsset_t::MAP_ASSET_MODEL: OpenModelFile( szFile ); break;
		case MapAsset_t::MAP_ASSET_PARTICLE: OpenParticleSystem( szFile, szEntry ); break;
		case MapAsset_t::MAP_ASSET_SKY: OpenSky( szEntry ); break;
		case MapAsset_t::MAP_ASSET_DETAIL: OpenDetailFile( szFile ); break;
		case MapAsset_t::MAP_ASSET_MATERIAL: OpenMaterialFile( szFile ); break;
		case MapAsset_t::MAP_ASSET_SCRIPT: OpenScriptFile( szFile ); break;
		case MapAsset_t::MAP_ASSET_SOUND:
		case MapAsset_t::MAP_ASSET_SOUNDSCAPE:
			if ( CSoundEditor *pEditor = OpenSoundFile( szFile ) )
			{
				const auto &roots = pEditor->GetDocument()->GetDocument().m_Roots;
				for ( std::size_t i = 0; i < roots.size(); i++ )
				{
					if ( roots[ i ].IsBlock() && vt::kv1::EqualsIgnoreCase( roots[ i ].GetKey(), szEntry.toStdString() ) )
					{
						pEditor->SelectEntry( i );
						break;
					}
				}
			}
			break;
		case MapAsset_t::MAP_ASSET_NONE: break;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Opens a particle file from the mounted game ("particles/fire_01.pcf") in an editor tab.
//-----------------------------------------------------------------------------
CParticleEditor *CMainWindow::OpenParticleFile( const QString &szGamePath )
{
	if ( CParticleEditor *pEditor = ParticleEditorFor( szGamePath ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return pEditor;
	}
	const std::string szPath = vt::vfs::NormalizePath( szGamePath.toStdString() );
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the particle file…" ) );
	const auto bytes = m_pFileSystem->Read( szPath );
	auto document = bytes ? ReadParticleFile( *bytes ) : std::nullopt;
	if ( !document )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot edit" ), tr( "%1 is not a particle file this version can read." ).arg( szGamePath ) );
		return nullptr;
	}
	auto *pParticles = new CParticleDocument( QString::fromStdString( szPath ), std::move( *document ) );
	if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( szPath ) )
	{
		if ( auto disk = pMount->DiskPath( szPath ) )
		{
			pParticles->SetDiskPath( *disk );
		}
	}
	return AddParticleEditor( pParticles );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CParticleEditor *CMainWindow::AddParticleEditor( CParticleDocument *pDocument, std::shared_ptr<const vt::vfs::CPackage> pPackage )
{
	auto *pEditor = new CParticleEditor( pDocument, nullptr, std::move( pPackage ) );
	pEditor->SetGame( ParticleGame() );
	m_pUndoGroup->addStack( pDocument->GetUndoStack() );
	m_pTabs->addTab( pEditor, pDocument->GetFileName() );
	const auto updateTab = [ this, pEditor ] {
		const int i = m_pTabs->indexOf( pEditor );
		const CParticleDocument *pDoc = pEditor->GetDocument();
		m_pTabs->setTabText( i, ( pDoc->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pDoc->GetFileName() );
		m_pTabs->setTabToolTip( i, pDoc->GetDiskPath().empty() ? pDoc->GetGamePath() : ToQString( pDoc->GetDiskPath() ) );
		UpdateTitle();
	};
	connect( pDocument, &CParticleDocument::ModifiedChanged, this, updateTab );
	connect( pEditor, &CParticleEditor::AddToManifestRequested, this, qOverload<CParticleDocument *>( &CMainWindow::AddToManifest ) );
	connect( pEditor, &CParticleEditor::AddToMapManifestRequested, this, &CMainWindow::ChooseMapManifest );
	connect( pEditor, &CParticleEditor::SearchRequested, this, &CMainWindow::FindParticleSystem );
	updateTab();
	m_pTabs->setCurrentWidget( pEditor );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::NewParticleFile( QString szName )
{
	if ( szName.endsWith( QStringLiteral( ".pcf" ) ) )
		szName.chop( 4 );
	// No name is fine: a new file is saved through Save As, which asks where and as what.
	const bool bNamed = !szName.isEmpty();
	if ( !bNamed )
		szName = QStringLiteral( "untitled" );
	if ( !QRegularExpression( QStringLiteral( "^[a-z0-9_.-]+$" ) ).match( szName ).hasMatch() )
	{
		QMessageBox::warning( this, tr( "Invalid name" ), tr( "Use letters, digits, '_', '-' and '.' only." ) );
		return;
	}
	const QString szGamePath = QStringLiteral( "particles/%1.pcf" ).arg( szName );
	if ( bNamed && m_Game && m_pFileSystem->Resolve( szGamePath.toStdString() ) )
	{
		if ( QMessageBox::question( this, tr( "File exists" ), tr( "%1 already exists in the game. Open it instead?" ).arg( szGamePath ) ) == QMessageBox::Yes )
		{
			OpenParticleFile( szGamePath );
		}
		return;
	}
	auto *pDocument = new CParticleDocument( szGamePath, vt::particles::EmptyFile() );
	pDocument->MarkUnsaved();
	CParticleEditor *pEditor = AddParticleEditor( pDocument );
	pEditor->NewSystem( szName );
	pDocument->GetUndoStack()->clear();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::WriteParticles( CParticleEditor *pEditor, const fs::path &target )
{
	CParticleDocument *pDocument = pEditor->GetDocument();
	std::string szError;
	const auto bytes = pDocument->Serialize( &szError );
	if ( !bytes )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not encode %1:\n%2" ).arg( pDocument->GetFileName(), QString::fromStdString( szError ) ) );
		return false;
	}
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	QSaveFile file( ToQString( target ) );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( reinterpret_cast<const char *>( bytes->data() ), static_cast<qint64>( bytes->size() ) ) != static_cast<qint64>( bytes->size() ) || !file.commit() )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( ToQString( target ), file.errorString() ) );
		return false;
	}
	pDocument->SetDiskPath( target );
	pDocument->MarkSaved();
	statusBar()->showMessage( tr( "Saved %1" ).arg( ToQString( target ) ), 8000 );
	FilesWritten( { target } );
	AddRecent( ToQString( target ), true );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::Save( CParticleEditor *pEditor )
{
	CParticleDocument *pDocument = pEditor->GetDocument();
	if ( pDocument->IsNew() || ( pDocument->GetDiskPath().empty() && !m_Game ) )
	{
		return SaveAs( pEditor );
	}
	// A file from a VPK is saved as a copy in the write folder, which the game reads first.
	const fs::path target = pDocument->GetDiskPath().empty() ? WriteTarget( pDocument->GetGamePath() ) : pDocument->GetDiskPath();
	if ( !WriteParticles( pEditor, target ) )
	{
		return false;
	}
	if ( m_Game && !pEditor->GetListedInManifest() && !pEditor->property( "manifestOffered" ).toBool() && CPreferences::Instance().IsManifestReminder() )
	{
		pEditor->setProperty( "manifestOffered", true );
		if ( AskAddToManifest( tr( "%1 is not listed in %2, so the game only loads it for maps that ask for it.\n\nAdd it now?" )
					 .arg( pDocument->GetGamePath(), QString::fromUtf8( vt::particles::MANIFEST_PATH ) ) ) )
		{
			AddToManifest( pDocument ); // takes the manifest into the game too
			return true;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Save As also converts: binary 1 or 2, or keyvalues2 text for reading.
//-----------------------------------------------------------------------------
bool CMainWindow::SaveAs( CParticleEditor *pEditor )
{
	CParticleDocument *pDocument = pEditor->GetDocument();
	const fs::path current = !pDocument->GetDiskPath().empty() ? pDocument->GetDiskPath()
		: m_Game                                               ? WriteTarget( pDocument->GetGamePath() )
															   : ToPath( QDir::homePath() ) / vt::vfs::FromUtf8( pDocument->GetFileName().toStdString() );
	const QString szBinary2 = tr( "Particle file, binary encoding 2 (*.pcf)" );
	const QString szBinary1 = tr( "Particle file, binary encoding 1 (*.pcf)" );
	const QString szText = tr( "keyvalues2 text, for reading and comparing (*.txt)" );
	QString szFilter = pDocument->GetDocument().m_nEncodingVersion == 1 ? szBinary1 : szBinary2;
	const QString szFile = AskSavePath( current, QStringList{ szBinary2, szBinary1, szText }.join( QStringLiteral( ";;" ) ), &szFilter );
	if ( szFile.isEmpty() )
	{
		return false;
	}
	if ( szFilter == szText )
	{
		QSaveFile out( szFile );
		const QByteArray bytes = QByteArray::fromStdString( vt::dmx::WriteKeyValues2( vt::particles::Compact( pDocument->GetDocument() ) ) );
		if ( !out.open( QIODevice::WriteOnly ) || out.write( bytes ) != bytes.size() || !out.commit() )
		{
			QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( szFile, out.errorString() ) );
			return false;
		}
		statusBar()->showMessage( tr( "Wrote %1 as keyvalues2 text; the editor keeps the binary file" ).arg( QDir::fromNativeSeparators( szFile ) ), 8000 );
		return true;
	}
	const int nEncoding = szFilter == szBinary1 ? 1 : 2;
	if ( nEncoding != pDocument->GetDocument().m_nEncodingVersion )
	{
		pDocument->Edit( tr( "Convert to binary encoding %1" ).arg( nEncoding ), [ nEncoding ]( vt::dmx::Document_t &doc ) { doc.m_nEncodingVersion = nEncoding; } );
	}
	if ( !WriteParticles( pEditor, ToPath( szFile ) ) )
	{
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::AddToManifest( CParticleDocument *pDocument )
{
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "Manifests belong to a game; open the game first." ) );
		return;
	}
	const std::string szManifestPath{ vt::particles::MANIFEST_PATH };
	auto parsed = vt::kv1::Parse( m_pFileSystem->ReadText( szManifestPath ).value_or( std::string{} ) );
	if ( !vt::particles::AddToManifest( parsed.m_Document, pDocument->GetGamePath().toStdString() ) )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "%1 is already listed." ).arg( pDocument->GetGamePath() ) );
		return;
	}
	if ( const auto target = WriteGameFile( szManifestPath, vt::kv1::Write( parsed.m_Document ), tr( "Manifest" ) ) )
	{
		FilesWritten( { *target } );
		statusBar()->showMessage( tr( "Added %1 to %2" ).arg( pDocument->GetGamePath(), ToQString( *target ) ), 8000 );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Asks which map (the game's maps are offered; any name will do), then lists the file in
//          its manifest.
//-----------------------------------------------------------------------------
void CMainWindow::ChooseMapManifest( CParticleDocument *pDocument )
{
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "Manifests belong to a game; open the game first." ) );
		return;
	}
	QStringList maps;
	for ( const std::string &szPath : m_pFileSystem->Find( "maps", ".bsp" ) )
	{
		maps << QFileInfo{ QString::fromStdString( szPath ) }.completeBaseName();
	}
	maps.removeDuplicates();
	maps.sort( Qt::CaseInsensitive );
	bool bOk = false;
	const QString szMap = QInputDialog::getItem( this, tr( "Add to a Map's Manifest" ), tr( "The map that loads %1:" ).arg( pDocument->GetFileName() ), maps, 0, true, &bOk ).trimmed();
	if ( bOk && !szMap.isEmpty() )
	{
		AddToMapManifest( pDocument, szMap );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Lists a particle file in a map's manifest.
//-----------------------------------------------------------------------------
bool CMainWindow::AddToMapManifest( CParticleDocument *pDocument, const QString &szMap )
{
	if ( !m_Game || !vt::sky::IsValidName( szMap.toStdString() ) )
	{
		QMessageBox::information( this, tr( "Manifest" ), m_Game ? tr( "\"%1\" isn't a map name." ).arg( szMap ) : tr( "Manifests belong to a game; open the game first." ) );
		return false;
	}
	const std::string szManifestPath = vt::particles::MapManifestPath( szMap.toStdString() );
	auto parsed = vt::kv1::Parse( m_pFileSystem->ReadText( szManifestPath ).value_or( std::string{} ) );
	if ( !vt::particles::AddToManifest( parsed.m_Document, pDocument->GetGamePath().toStdString() ) )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "%1 is already listed for %2." ).arg( pDocument->GetGamePath(), szMap ) );
		return false;
	}
	if ( const auto target = WriteGameFile( szManifestPath, vt::kv1::Write( parsed.m_Document ), tr( "Manifest" ) ) )
	{
		FilesWritten( { *target } );
		statusBar()->showMessage( tr( "Added %1 to %2" ).arg( pDocument->GetGamePath(), ToQString( *target ) ), 8000 );
		return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: Writes a file the game reads (a manifest): in place when it's loose, else an overriding
//          copy in
//          the write folder. Returns where it went, or nothing (after saying why) on failure.
//-----------------------------------------------------------------------------
std::optional<fs::path> CMainWindow::WriteGameFile( const std::string &szGamePath, std::string_view szBytes, const QString &szTitle )
{
	fs::path target = WriteTarget( QString::fromStdString( szGamePath ) );
	if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( szGamePath ) )
	{
		if ( auto disk = pMount->DiskPath( szGamePath ) )
		{
			target = *disk;
		}
	}
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	QSaveFile file( ToQString( target ) );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( szBytes.data(), static_cast<qint64>( szBytes.size() ) ) != static_cast<qint64>( szBytes.size() ) || !file.commit() )
	{
		QMessageBox::critical( this, szTitle, tr( "Could not write %1:\n%2" ).arg( ToQString( target ), file.errorString() ) );
		return std::nullopt;
	}
	return target;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
fs::path CMainWindow::GetWriteFolder() const
{
	if ( !m_Game )
	{
		return {};
	}
	const QString szStored = QSettings{}.value( WriteFolderKey( m_Game->m_File ) ).toString();
	return szStored.isEmpty() ? m_Game->m_GameDir / "custom" / "vomit-tools" : ToPath( szStored );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
fs::path CMainWindow::WriteTarget( const QString &szGamePath ) const
{
	return GetWriteFolder() / vt::vfs::FromUtf8( szGamePath.toStdString() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ChooseWriteFolder()
{
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "No game open" ), tr( "The write folder belongs to a game; open one first." ) );
		return;
	}
	const QString szFolder = AskFolder( this, tr( "Write Folder" ), ToQString( GetWriteFolder() ) );
	if ( szFolder.isEmpty() )
	{
		return;
	}
	QSettings{}.setValue( WriteFolderKey( m_Game->m_File ), szFolder );
	QMessageBox::information( this, tr( "Write Folder" ),
		tr( "Files edited from VPKs and new files are now saved under\n%1\n\n"
			"The game only sees them if that folder is one of its search paths, "
			"such as a folder inside custom/. The game scans custom/ when it starts." )
			.arg( szFolder ) );
	Remount();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::WriteDocument( CSoundEditor *pEditor, const fs::path &target )
{
	CSoundDocument *pDocument = pEditor->GetDocument();
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	QSaveFile file( ToQString( target ) );
	const std::string szBytes = pDocument->GetSerialize();
	if ( !file.open( QIODevice::WriteOnly ) || file.write( szBytes.data(), static_cast<qint64>( szBytes.size() ) ) != static_cast<qint64>( szBytes.size() ) || !file.commit() )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( ToQString( target ), file.errorString() ) );
		return false;
	}
	pDocument->SetDiskPath( target );
	pDocument->MarkSaved();
	statusBar()->showMessage( tr( "Saved %1" ).arg( ToQString( target ) ), 8000 );
	FilesWritten( { target } );
	AddRecent( ToQString( target ), true );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::Save( CSoundEditor *pEditor )
{
	CSoundDocument *pDocument = pEditor->GetDocument();
	if ( pDocument->IsNew() || ( pDocument->GetDiskPath().empty() && !m_Game ) )
	{
		return SaveAs( pEditor );
	}
	const fs::path target = pDocument->GetDiskPath().empty() ? WriteTarget( pDocument->GetGamePath() ) : pDocument->GetDiskPath();
	if ( !WriteDocument( pEditor, target ) )
	{
		return false;
	}
	// A file with nothing in it yet isn't worth listing.
	const bool bHasEntries = std::ranges::any_of( pDocument->GetDocument().m_Roots, &vt::kv1::CNode::IsBlock );
	if ( m_Game && bHasEntries && !pEditor->GetListedInManifest() && !pEditor->property( "manifestOffered" ).toBool() && CPreferences::Instance().IsManifestReminder() )
	{
		pEditor->setProperty( "manifestOffered", true );
		if ( AskAddToManifest( tr( "%1 is not listed in %2, so the game won't load it.\n\nAdd it now?" )
					 .arg( pDocument->GetGamePath(), QString::fromUtf8( vt::sound::ManifestPathFor( pDocument->GetKind() ) ) ) ) )
		{
			AddToManifest( pDocument ); // takes the manifest into the game too
			return true;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::SaveAs( CSoundEditor *pEditor )
{
	CSoundDocument *pDocument = pEditor->GetDocument();
	const fs::path current = !pDocument->GetDiskPath().empty() ? pDocument->GetDiskPath()
		: m_Game                                               ? WriteTarget( pDocument->GetGamePath() )
															   : ToPath( QDir::homePath() ) / vt::vfs::FromUtf8( pDocument->GetFileName().toStdString() );
	const QString szFile = AskSavePath( current, tr( "Text files (*.txt);;All files (*)" ) );
	if ( szFile.isEmpty() || !WriteDocument( pEditor, ToPath( szFile ) ) )
	{
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Asks whether to list a saved file in its manifest, with "Don't remind me again"
//          (Preferences → Interface turns it back on).
//-----------------------------------------------------------------------------
bool CMainWindow::AskAddToManifest( const QString &szText )
{
	QMessageBox box( QMessageBox::Question, tr( "Add to manifest?" ), szText, QMessageBox::Yes | QMessageBox::No, this );
	box.setObjectName( QStringLiteral( "manifestQuestion" ) );
	auto *pStop = new QCheckBox( tr( "Don't remind me again" ) );
	pStop->setToolTip( tr( "Preferences → Interface brings it back" ) );
	box.setCheckBox( pStop );
	const bool bYes = box.exec() == QMessageBox::Yes;
	if ( pStop->isChecked() )
	{
		CPreferences::Instance().SetManifestReminder( false );
	}
	return bYes;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::AddToManifest( CSoundDocument *pDocument )
{
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "Manifests belong to a game; open the game first." ) );
		return;
	}
	if ( std::ranges::none_of( pDocument->GetDocument().m_Roots, &vt::kv1::CNode::IsBlock ) )
	{
		QMessageBox::warning( this, tr( "Manifest" ), tr( "%1 has nothing in it yet; add a %2 before listing it in the manifest." ).arg( pDocument->GetGamePath(), QString::fromUtf8( pDocument->GetSchema().m_szEntryNoun.data(), static_cast<qsizetype>( pDocument->GetSchema().m_szEntryNoun.size() ) ) ) );
		return;
	}
	const FileKind_t nKind = pDocument->GetKind();
	const std::string szManifestPath{ vt::sound::ManifestPathFor( nKind ) };
	auto parsed = vt::kv1::Parse( m_pFileSystem->ReadText( szManifestPath ).value_or( std::string{} ) );
	if ( std::ranges::none_of( parsed.m_Document.m_Roots, &vt::kv1::CNode::IsBlock ) )
	{
		parsed.m_Document.AppendRoot( vt::kv1::CNode::MakeBlock( nKind == FileKind_t::FILE_KIND_SOUNDSCAPE ? "soundscapes_manifest" : "game_sounds_manifest" ) );
	}
	if ( !vt::sound::AddToManifest( parsed.m_Document, nKind, pDocument->GetGamePath().toStdString() ) )
	{
		QMessageBox::information( this, tr( "Manifest" ), tr( "%1 is already listed." ).arg( pDocument->GetGamePath() ) );
		return;
	}

	// Edit the loose manifest in place; a manifest inside a VPK gets an overriding copy in the write folder.
	if ( const auto target = WriteGameFile( szManifestPath, vt::kv1::Write( parsed.m_Document ), tr( "Manifest" ) ) )
	{
		FilesWritten( { *target } );
		statusBar()->showMessage( tr( "Added %1 to %2" ).arg( pDocument->GetGamePath(), ToQString( *target ) ), 8000 );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CSoundEditor *pEditor )
{
	if ( !pEditor->GetDocument()->IsModified() )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved changes" ),
		tr( "Save changes to %1?" ).arg( pEditor->GetDocument()->GetFileName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	if ( nAnswer == QMessageBox::Save )
	{
		return Save( pEditor );
	}
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CSkyEditor *pEditor )
{
	const CSkyDocument *pDocument = pEditor->GetDocument();
	if ( !pDocument->IsModified() || std::ranges::none_of( vt::sky::FACES, [ pDocument ]( vt::sky::Face_t nFace ) { return pDocument->Slot( nFace ).m_pImage != nullptr; } ) )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unexported changes" ),
		tr( "The sky %1 has changes that haven't been exported. Export them now?" ).arg( pDocument->GetName().isEmpty() ? tr( "(unnamed)" ) : pDocument->GetName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	if ( nAnswer == QMessageBox::Save )
	{
		return ExportSky( pEditor, false );
	}
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CParticleEditor *pEditor )
{
	if ( !pEditor->GetDocument()->IsModified() )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved changes" ),
		tr( "Save changes to %1?" ).arg( pEditor->GetDocument()->GetFileName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	if ( nAnswer == QMessageBox::Save )
	{
		return Save( pEditor );
	}
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::CloseTab( int nIndex )
{
	// Once the tab is deleted (later, in the event loop), what it freed goes back to the
	// system; glibc would keep it for the program's next allocations.
	const auto release = qScopeGuard( [] { QTimer::singleShot( 250, QCoreApplication::instance(), [] { vt::ReleaseFreedMemory(); } ); } );
	if ( IEditorTab *pTab = AsEditorTab( m_pTabs->widget( nIndex ) ) )
	{
		if ( !pTab->ConfirmClose() )
		{
			return false;
		}
		pTab->StopWork();
		if ( QUndoStack *pStack = pTab->GetUndoStack() )
		{
			m_pUndoGroup->removeStack( pStack );
		}
		QWidget *pWidget = m_pTabs->widget( nIndex );
		m_pTabs->removeTab( nIndex );
		pWidget->deleteLater();
		return true;
	}
	if ( auto *pBrowser = qobject_cast<CModelBrowser *>( m_pTabs->widget( nIndex ) ) )
	{
		m_pTabs->removeTab( nIndex );
		pBrowser->deleteLater();
		return true;
	}
	if ( auto *pModel = qobject_cast<CModelEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pModel ) )
		{
			return false;
		}
		m_pUndoGroup->removeStack( pModel->GetDocument()->GetUndoStack() );
		m_pTabs->removeTab( nIndex );
		pModel->deleteLater();
		return true;
	}
	if ( auto *pPackage = qobject_cast<CVpkEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pPackage ) )
		{
			return false;
		}
		m_pTabs->removeTab( nIndex );
		pPackage->deleteLater();
		return true;
	}
	if ( auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pDetails ) )
		{
			return false;
		}
		m_pUndoGroup->removeStack( pDetails->GetDocument()->GetUndoStack() );
		m_pTabs->removeTab( nIndex );
		pDetails->deleteLater();
		return true;
	}
	if ( auto *pMaterial = qobject_cast<CMaterialEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pMaterial ) )
		{
			return false;
		}
		m_pTabs->removeTab( m_pTabs->indexOf( pMaterial ) );
		pMaterial->deleteLater();
		return true;
	}
	if ( auto *pTexture = qobject_cast<CTextureEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pTexture ) )
		{
			return false;
		}
		m_pUndoGroup->removeStack( pTexture->GetDocument()->GetUndoStack() );
		m_pTabs->removeTab( m_pTabs->indexOf( pTexture ) );
		pTexture->deleteLater();
		return true;
	}
	if ( auto *pSky = qobject_cast<CSkyEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pSky ) )
		{
			return false;
		}
		m_pUndoGroup->removeStack( pSky->GetDocument()->GetUndoStack() );
		m_pTabs->removeTab( m_pTabs->indexOf( pSky ) );
		pSky->deleteLater();
		return true;
	}
	if ( auto *pParticles = qobject_cast<CParticleEditor *>( m_pTabs->widget( nIndex ) ) )
	{
		if ( !ConfirmClose( pParticles ) )
		{
			return false;
		}
		m_pUndoGroup->removeStack( pParticles->GetDocument()->GetUndoStack() );
		m_pTabs->removeTab( m_pTabs->indexOf( pParticles ) );
		pParticles->deleteLater();
		return true;
	}
	auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( nIndex ) );
	if ( !pEditor )
	{
		return true;
	}
	if ( !ConfirmClose( pEditor ) )
	{
		return false;
	}
	m_pUndoGroup->removeStack( pEditor->GetDocument()->GetUndoStack() );
	m_pTabs->removeTab( m_pTabs->indexOf( pEditor ) );
	pEditor->deleteLater();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::closeEvent( QCloseEvent *pEvent )
{
	for ( int i = 0; i < m_pTabs->count(); ++i )
	{
		if ( IEditorTab *pTab = AsEditorTab( m_pTabs->widget( i ) ); pTab && !pTab->ConfirmClose() )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pPackage = qobject_cast<CVpkEditor *>( m_pTabs->widget( i ) ); pPackage && !ConfirmClose( pPackage ) )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) ); pDetails && !ConfirmClose( pDetails ) )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pModel = qobject_cast<CModelEditor *>( m_pTabs->widget( i ) ); pModel && !ConfirmClose( pModel ) )
		{
			pEvent->ignore();
			return;
		}
	}
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CSoundEditor *>( m_pTabs->widget( i ) ); pEditor && !ConfirmClose( pEditor ) )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pSky = qobject_cast<CSkyEditor *>( m_pTabs->widget( i ) ); pSky && !ConfirmClose( pSky ) )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pParticles = qobject_cast<CParticleEditor *>( m_pTabs->widget( i ) ); pParticles && !ConfirmClose( pParticles ) )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pTexture = qobject_cast<CTextureEditor *>( m_pTabs->widget( i ) ); pTexture && !ConfirmClose( pTexture ) )
		{
			pEvent->ignore();
			return;
		}
		if ( auto *pMaterial = qobject_cast<CMaterialEditor *>( m_pTabs->widget( i ) ); pMaterial && !ConfirmClose( pMaterial ) )
		{
			pEvent->ignore();
			return;
		}
	}
	SaveSession();
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( IEditorTab *pTab = AsEditorTab( m_pTabs->widget( i ) ) )
		{
			pTab->StopWork();
		}
	}
	m_pPlayer->Stop();
	m_pTabs->CloseWindows();
	pEvent->accept();
}

//-----------------------------------------------------------------------------
// Purpose: An entry is "<kind>\t<disk or game>\t<path>"; the folder's is "folder\tdisk\t<path>".
//-----------------------------------------------------------------------------
QString CMainWindow::SessionEntryFor( int nIndex ) const
{
	const auto entry = []( const char *pszKind, const fs::path &disk, const QString &szGamePath ) {
		return !disk.empty() ? QStringLiteral( "%1\tdisk\t%2" ).arg( QLatin1String( pszKind ), ToQString( disk ) ) : QStringLiteral( "%1\tgame\t%2" ).arg( QLatin1String( pszKind ), szGamePath );
	};
	QWidget *pTab = m_pTabs->widget( nIndex );
	if ( const IEditorTab *pEditorTab = AsEditorTab( pTab ) )
	{
		return pEditorTab->GetSessionEntry();
	}
	if ( auto *pModel = qobject_cast<CModelEditor *>( pTab ); pModel && !pModel->GetOrigin().isEmpty() )
	{
		return entry( "model", QFileInfo( pModel->GetOrigin() ).isAbsolute() ? ToPath( pModel->GetOrigin() ) : fs::path{}, pModel->GetPath() );
	}
	if ( auto *pEditor = qobject_cast<CSoundEditor *>( pTab ); pEditor && !pEditor->GetDocument()->IsNew() )
	{
		return entry( "sound", pEditor->GetDocument()->GetDiskPath(), pEditor->GetDocument()->GetGamePath() );
	}
	if ( auto *pEditor = qobject_cast<CParticleEditor *>( pTab ); pEditor && !pEditor->GetDocument()->IsNew() )
	{
		return entry( "particles", pEditor->GetDocument()->GetDiskPath(), pEditor->GetDocument()->GetGamePath() );
	}
	if ( auto *pEditor = qobject_cast<CTextureEditor *>( pTab ); pEditor && !pEditor->GetDocument()->IsNew() )
	{
		return entry( "texture", pEditor->GetDocument()->GetDiskPath(), pEditor->GetDocument()->GetGamePath() );
	}
	if ( auto *pEditor = qobject_cast<CMaterialEditor *>( pTab ); pEditor && !pEditor->IsNew() )
	{
		return entry( "material", pEditor->GetDiskPath(), pEditor->GetGamePath() );
	}
	if ( auto *pEditor = qobject_cast<CDetailEditor *>( pTab ); pEditor && !pEditor->GetDocument()->IsNew() )
	{
		return entry( "detail", pEditor->GetDocument()->GetDiskPath(), pEditor->GetDocument()->GetGamePath() );
	}
	if ( auto *pPackage = qobject_cast<CVpkEditor *>( pTab ) )
	{
		return entry( "vpk", pPackage->GetPackage().GetFile(), {} );
	}
	if ( auto *pSky = qobject_cast<CSkyEditor *>( pTab ) )
	{
		// A sky from files reopens from one of its faces; one from the game, by its name.
		for ( vt::sky::Face_t nFace : vt::sky::FACES )
		{
			const auto &slot = pSky->GetDocument()->Slot( nFace );
			if ( !slot.m_pImage )
			{
				continue;
			}
			if ( !pSky->GetDocument()->GetOrigin().isEmpty() && QFileInfo{ slot.m_szSource }.isAbsolute() )
			{
				return entry( "sky", ToPath( slot.m_szSource ), {} );
			}
			if ( pSky->GetDocument()->GetOrigin().isEmpty() && !slot.m_szMaterial.isEmpty() && !pSky->GetDocument()->GetName().isEmpty() )
			{
				return entry( "sky", {}, pSky->GetDocument()->GetName() );
			}
			break;
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: Keeps what is open for the next start.
//-----------------------------------------------------------------------------
void CMainWindow::SaveSession() const
{
	QStringList entries;
	QString szCurrent;
	for ( int i = 0; i < m_pTabs->count(); ++i )
	{
		const QString szEntry = SessionEntryFor( i );
		if ( !szEntry.isEmpty() && !entries.contains( szEntry ) )
		{
			entries << szEntry;
		}
		if ( i == m_pTabs->currentIndex() )
		{
			szCurrent = szEntry;
		}
	}
	DebugLog() << "keeping" << entries.size() << "tabs for the next start";
	QSettings settings;
	settings.setValue( SESSION_KEY, entries );
	settings.setValue( SESSION_CURRENT_KEY, szCurrent );
	settings.setValue( SESSION_WORKSPACE_KEY, m_pTabGroups && m_pTabGroups->IsEnabled() ? m_pTabGroups->GetCurrentGroup() : QString::fromLatin1( CTabGroups::ALL ) );
	settings.setValue( SESSION_SIDE_KEY, m_pSides->currentWidget() == m_pFolders ? QStringLiteral( "folder" ) : QStringLiteral( "game" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QStringList CMainWindow::GetLastSession()
{
	QStringList entries;
	const QString szFolder = QSettings{}.value( LAST_FOLDER_KEY ).toString();
	if ( !szFolder.isEmpty() && QFileInfo{ szFolder }.isDir() )
	{
		entries << QStringLiteral( "folder\tdisk\t" ) + szFolder;
	}
	if ( CPreferences::Instance().IsReopenSession() )
	{
		entries << QSettings{}.value( SESSION_KEY ).toStringList();
	}
	return entries;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMainWindow::SessionEntryName( const QString &szEntry )
{
	const QString szPath = szEntry.section( u'\t', 2 );
	return szEntry.startsWith( u"folder\t" ) ? QDir{ szPath }.dirName() : QFileInfo{ szPath }.fileName();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::RestoreSessionEntry( const QString &szEntry )
{
	DebugLog() << "reopening" << QString( szEntry ).replace( u'\t', u' ' );
	const QString szKind = szEntry.section( u'\t', 0, 0 );
	const bool bDisk = szEntry.section( u'\t', 1, 1 ) == u"disk";
	const QString szPath = szEntry.section( u'\t', 2 );
	if ( szPath.isEmpty() )
	{
		return;
	}
	if ( szKind == u"folder" )
	{
		// Shown without taking the side panel from the game; the side comes back at the end.
		if ( QFileInfo{ szPath }.isDir() )
		{
			m_pFolders->SetFolder( szPath );
			AutoMountFor( szPath );
		}
		return;
	}
	QWidget *pBefore = m_pTabs->currentWidget();
	if ( bDisk )
	{
		if ( !QFileInfo{ szPath }.isFile() )
		{
			return;
		}
		// A compiled map that was open in the map viewer goes back there, not to its files' tab.
		if ( szKind == u"map" && szPath.endsWith( u".bsp", Qt::CaseInsensitive ) )
			OpenMapFile( szPath );
		else
			OpenDiskFile( szPath );
	}
	else if ( !m_Game || ( szKind != u"sky" && !m_pFileSystem->Resolve( vt::vfs::NormalizePath( szPath.toStdString() ) ) ) )
	{
		return;
	}
	else if ( szKind == u"sound" )
	{
		OpenSoundFile( szPath );
	}
	else if ( szKind == u"stripper" )
	{
		OpenStripperFile( szPath );
	}
	else if ( szKind == u"script" )
	{
		OpenScriptFile( szPath );
	}
	else if ( szKind == u"particles" )
	{
		OpenParticleFile( szPath );
	}
	else if ( szKind == u"texture" )
	{
		OpenTextureFile( szPath );
	}
	else if ( szKind == u"material" )
	{
		OpenMaterialFile( szPath );
	}
	else if ( szKind == u"model" )
	{
		OpenModelFile( szPath );
	}
	else if ( szKind == u"map" )
	{
		OpenMapFile( szPath );
	}
	else if ( szKind == u"detail" )
	{
		OpenDetailFile( szPath );
	}
	else if ( szKind == u"hud" )
	{
		OpenHudFile( szPath );
	}
	else if ( szKind == u"scheme" )
	{
		OpenSchemeFile( szPath );
	}
	else if ( szKind == u"demo" )
	{
		OpenDemoFile( szPath );
	}
	else if ( szKind == u"sky" )
	{
		OpenSky( szPath );
	}
	if ( szEntry == QSettings{}.value( SESSION_CURRENT_KEY ).toString() && m_pTabs->currentWidget() != pBefore )
	{
		m_pRestoredCurrent = m_pTabs->currentWidget();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::FinishRestoringSession()
{
	if ( m_pRestoredCurrent )
	{
		m_pTabs->setCurrentWidget( m_pRestoredCurrent );
	}
	// The workspace that was showing, when it is still there; its tab last used is the one
	// just brought back when that is in it.
	const QString szWorkspace = QSettings{}.value( SESSION_WORKSPACE_KEY ).toString();
	if ( m_pTabGroups && m_pTabGroups->IsEnabled() && !szWorkspace.isEmpty() && szWorkspace != QLatin1String( CTabGroups::ALL ) && m_pTabGroups->GetGroups().contains( szWorkspace ) )
	{
		m_pTabGroups->ShowGroup( szWorkspace );
	}
	const QString szSide = QSettings{}.value( SESSION_SIDE_KEY ).toString();
	if ( szSide == u"folder" && !m_pFolders->GetFolder().isEmpty() )
	{
		m_pSides->setCurrentWidget( m_pFolders );
	}
	else if ( szSide == u"game" && m_Game )
	{
		m_pSides->setCurrentWidget( m_pGameBrowser );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::dragEnterEvent( QDragEnterEvent *pEvent )
{
	const auto urls = pEvent->mimeData()->urls();
	if ( !urls.isEmpty() && std::ranges::all_of( urls, &QUrl::isLocalFile ) )
	{
		pEvent->acceptProposedAction();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::dropEvent( QDropEvent *pEvent )
{
	QStringList paths;
	for ( const QUrl &url : pEvent->mimeData()->urls() )
	{
		paths << url.toLocalFile();
	}
	OpenPaths( paths );
	pEvent->acceptProposedAction();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::UpdateTitle()
{
	QString szTitle = tr( "Vomit Tools" );
	if ( m_Game )
	{
		szTitle.prepend( QString::fromStdString( m_Game->m_szGame ) + QStringLiteral( " — " ) );
	}
	if ( auto *pDetails = GetCurrentDetails() )
	{
		szTitle.prepend( m_pTabs->tabText( m_pTabs->indexOf( pDetails ) ) + QStringLiteral( " — " ) );
	}
	else if ( CSoundEditor *pEditor = GetCurrentEditor() )
	{
		const CSoundDocument *pDocument = pEditor->GetDocument();
		szTitle.prepend( ( pDocument->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pDocument->GetFileName() + QStringLiteral( " — " ) );
	}
	else if ( CSkyEditor *pSky = GetCurrentSky() )
	{
		szTitle.prepend( m_pTabs->tabText( m_pTabs->indexOf( pSky ) ) + QStringLiteral( " — " ) );
	}
	else if ( CParticleEditor *pParticles = GetCurrentParticles() )
	{
		const CParticleDocument *pDocument = pParticles->GetDocument();
		szTitle.prepend( ( pDocument->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pDocument->GetFileName() + QStringLiteral( " — " ) );
	}
	else if ( CTextureEditor *pTexture = GetCurrentTexture() )
	{
		szTitle.prepend( ( pTexture->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pTexture->GetDocument()->GetFileName() + QStringLiteral( " — " ) );
	}
	else if ( CMaterialEditor *pMaterial = GetCurrentMaterial() )
	{
		szTitle.prepend( ( pMaterial->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pMaterial->GetFileName() + QStringLiteral( " — " ) );
	}
	else if ( auto *pPackage = qobject_cast<CVpkEditor *>( m_pTabs->currentWidget() ) )
	{
		szTitle.prepend( pPackage->GetFileName() + QStringLiteral( " — " ) );
	}
	else if ( auto *pModel = qobject_cast<CModelEditor *>( m_pTabs->currentWidget() ) )
	{
		szTitle.prepend( m_pTabs->tabText( m_pTabs->indexOf( pModel ) ) + QStringLiteral( " — " ) );
	}
	else if ( const IEditorTab *pTab = AsEditorTab( m_pTabs->currentWidget() ) )
	{
		szTitle.prepend( pTab->GetTabTitle() + QStringLiteral( " — " ) );
	}
	setWindowTitle( szTitle );
	// What a crash log says was open: the game, then each tab, the current one marked.
	QString szContext = QStringLiteral( "game: %1\n" ).arg( m_Game ? ToQString( m_Game->m_GameDir ) : QStringLiteral( "none" ) );
	for ( int i = 1; i < m_pTabs->count(); i++ )
		szContext += QStringLiteral( "%1 %2 (%3)\n" ).arg( i == m_pTabs->currentIndex() ? QStringLiteral( ">" ) : QStringLiteral( " " ), m_pTabs->tabText( i ), m_pTabs->tabToolTip( i ) );
	SetCrashContext( szContext );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTextureEditor *CMainWindow::GetCurrentTexture() const
{
	return qobject_cast<CTextureEditor *>( m_pTabs->currentWidget() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTextureEditor *CMainWindow::TextureEditorFor( const QString &szGamePath ) const
{
	const std::string szWanted = vt::vfs::NormalizePath( szGamePath.toStdString() );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CTextureEditor *>( m_pTabs->widget( i ) ) )
		{
			if ( pEditor->GetDocument()->GetDiskPath().empty() && vt::vfs::NormalizePath( pEditor->GetDocument()->GetGamePath().toStdString() ) == szWanted )
			{
				return pEditor;
			}
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTextureEditor *CMainWindow::TextureEditorForDisk( const fs::path &file ) const
{
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pEditor = qobject_cast<CTextureEditor *>( m_pTabs->widget( i ) ) )
		{
			std::error_code ec;
			const fs::path &open = pEditor->GetDocument()->GetDiskPath();
			if ( !open.empty() && fs::equivalent( open, file, ec ) )
			{
				return pEditor;
			}
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: Opens a texture from the mounted game ("materials/x.vtf") in an editor tab.
//-----------------------------------------------------------------------------
CTextureEditor *CMainWindow::OpenTextureFile( const QString &szGamePath, bool bFindMaterial )
{
	const std::string szPath = vt::vfs::NormalizePath( szGamePath.toStdString() );
	fs::path disk;
	if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( szPath ) )
	{
		disk = pMount->DiskPath( szPath ).value_or( fs::path{} );
	}
	if ( CTextureEditor *pEditor = disk.empty() ? TextureEditorFor( szGamePath ) : TextureEditorForDisk( disk ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return pEditor;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the texture…" ) );
	const auto bytes = m_pFileSystem->Read( szPath );
	auto *pDocument = new CTextureDocument( QString::fromStdString( szPath ), bytes ? std::vector<std::byte>( bytes->begin(), bytes->end() ) : std::vector<std::byte>{} );
	if ( !pDocument->IsValid() )
	{
		delete pDocument;
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot edit" ), tr( "%1 is not a texture this version can read." ).arg( szGamePath ) );
		return nullptr;
	}
	pDocument->SetDiskPath( disk );
	return AddTextureEditor( pDocument, bFindMaterial );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CTextureEditor *CMainWindow::AddTextureEditor( CTextureDocument *pDocument, bool bFindMaterial )
{
	auto *pEditor = new CTextureEditor( pDocument );
	pDocument->setParent( pEditor );
	m_pUndoGroup->addStack( pDocument->GetUndoStack() );
	m_pTabs->addTab( pEditor, pDocument->GetFileName() );
	const auto updateTab = [ this, pEditor ] {
		const int i = m_pTabs->indexOf( pEditor );
		const CTextureDocument *pDoc = pEditor->GetDocument();
		m_pTabs->setTabText( i, ( pEditor->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pDoc->GetFileName() );
		QString szTip = pDoc->GetDiskPath().empty() ? pDoc->GetGamePath() : ToQString( pDoc->GetDiskPath() );
		if ( const CMaterialEditor *pMaterial = pEditor->GetMaterial() )
		{
			szTip += u'\n' + ( pMaterial->GetDiskPath().empty() ? pMaterial->GetGamePath() : ToQString( pMaterial->GetDiskPath() ) );
		}
		m_pTabs->setTabToolTip( i, szTip );
		UpdateTitle();
	};
	connect( pEditor, &CTextureEditor::ModifiedChanged, this, updateTab );
	connect( pEditor, &CTextureEditor::MakeMaterialRequested, this, [ this, pEditor ] { MakeMaterialFor( pEditor ); } );
	connect( pEditor, &CTextureEditor::SaveMaterialAsRequested, this, [ this, pEditor ] {
		if ( CMaterialEditor *pMaterial = pEditor->GetMaterial() )
		{
			SaveAs( pMaterial );
		}
	} );
	connect( pEditor, &CTextureEditor::CloseMaterialRequested, this, [ this, pEditor ] { CloseMaterial( pEditor ); } );
	// The material of the same name beside it goes with it.
	if ( bFindMaterial )
	{
		fs::path disk = pDocument->GetDiskPath();
		QString szGamePath = pDocument->GetGamePath();
		szGamePath.chop( QFileInfo{ szGamePath }.suffix().size() );
		szGamePath += QStringLiteral( "vmt" );
		std::optional<QString> text;
		if ( !disk.empty() )
		{
			disk.replace_extension( ".vmt" );
			disk = vt::vfs::FindCaseInsensitive( disk );
			std::error_code ec;
			if ( fs::is_regular_file( disk, ec ) )
			{
				if ( const auto data = ReadDiskFile( ToQString( disk ) ) )
				{
					text = QString::fromUtf8( *data );
					szGamePath = GamePathForDisk( disk );
				}
			}
		}
		else if ( const auto game = m_pFileSystem->ReadText( vt::vfs::NormalizePath( szGamePath.toStdString() ) ) )
		{
			text = QString::fromStdString( *game );
			if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( vt::vfs::NormalizePath( szGamePath.toStdString() ) ) )
			{
				disk = pMount->DiskPath( vt::vfs::NormalizePath( szGamePath.toStdString() ) ).value_or( fs::path{} );
			}
		}
		if ( text )
		{
			auto *pMaterial = new CMaterialEditor( szGamePath, *text, ReaderFor( pEditor, disk ) );
			pMaterial->SetDiskPath( disk );
			SetUpMaterial( pMaterial );
			pEditor->SetMaterial( pMaterial );
		}
	}
	updateTab();
	m_pTabs->setCurrentWidget( pEditor );
	return pEditor;
}

namespace
{

//-----------------------------------------------------------------------------
// Purpose: The game path a texture has under materials/ ("materials/brick/wall.vtf"): from where
//          it is on disk, else its game path; empty when it isn't under a materials folder.
//-----------------------------------------------------------------------------
std::string MaterialsPathOf( const CTextureDocument *pDocument )
{
	for ( const fs::path &file : { pDocument->GetDiskPath(), pDocument->GetSuggestedPath() } )
	{
		for ( fs::path dir = file.parent_path(); !file.empty() && !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path() )
		{
			if ( QString::fromStdU16String( dir.filename().u16string() ).compare( u"materials", Qt::CaseInsensitive ) == 0 )
			{
				return vt::vfs::NormalizePath( "materials/" + vt::vfs::ToUtf8( file.lexically_relative( dir ) ) );
			}
		}
	}
	const std::string szGame = vt::vfs::NormalizePath( pDocument->GetGamePath().toStdString() );
	return szGame.starts_with( "materials/" ) ? szGame : std::string{};
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The textures a material in a texture's tab reads: that texture as edited first.
//-----------------------------------------------------------------------------
vt::material::Reader_t CMainWindow::ReaderFor( CTextureEditor *pTexture, const fs::path &material )
{
	const QPointer<CTextureDocument> pDocument = pTexture ? pTexture->GetDocument() : nullptr;
	return [ this, pDocument, material ]( std::string_view szName ) -> std::optional<std::vector<std::byte>> {
		if ( pDocument )
		{
			const std::string szOwn = MaterialsPathOf( pDocument );
			if ( !szOwn.empty() && vt::vfs::NormalizePath( szName ) == szOwn )
			{
				return pDocument->GetBytes();
			}
		}
		return material.empty() ? m_pFileSystem->Read( szName ) : vt::material::DiskReader( material, m_Game ? m_pFileSystem.get() : nullptr )( szName );
	};
}

//-----------------------------------------------------------------------------
// Purpose: What a material editor offers: the game's surface properties and texture names.
//-----------------------------------------------------------------------------
void CMainWindow::SetUpMaterial( CMaterialEditor *pMaterial )
{
	pMaterial->GetForm()->SetDetailTypes( [ this ] {
		std::vector<Choice_t> choices;
		const auto add = [ & ]( const vt::kv1::CDocument &document ) {
			for ( const auto &type : vt::detail::Types( document ) )
			{
				const auto szName = QString::fromStdString( type.m_szName );
				if ( std::ranges::none_of( choices, [ & ]( const Choice_t &choice ) { return choice.m_szValue.compare( szName, Qt::CaseInsensitive ) == 0; } ) )
				{
					choices.push_back( { szName, szName } );
				}
			}
		};
		for ( int i = 0; i < m_pTabs->count(); ++i )
		{
			if ( auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) ) )
			{
				add( pDetails->GetDocument()->GetDocument() );
			}
		}
		if ( !DetailEditorFor( QStringLiteral( "detail.vbsp" ) ) )
		{
			if ( const auto text = m_pFileSystem->ReadText( "detail.vbsp" ) )
			{
				add( vt::kv1::Parse( *text ).m_Document );
			}
		}
		return choices;
	} );
	if ( !pMaterial->property( "detailLinkConnected" ).toBool() )
	{
		pMaterial->setProperty( "detailLinkConnected", true );
		connect( pMaterial, &CMaterialEditor::OpenDetailTypeRequested, this, [ this ]( const QString &szName ) {
			for ( int i = 0; i < m_pTabs->count(); ++i )
			{
				if ( auto *pDetails = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) ) )
				{
					for ( const auto &type : vt::detail::Types( pDetails->GetDocument()->GetDocument() ) )
					{
						if ( QString::fromStdString( type.m_szName ).compare( szName, Qt::CaseInsensitive ) == 0 )
						{
							m_pTabs->setCurrentWidget( pDetails );
							pDetails->SelectType( szName );
							return;
						}
					}
				}
			}
			if ( auto *pDetails = OpenDetailFile( QStringLiteral( "detail.vbsp" ) ) )
			{
				pDetails->SelectType( szName );
			}
		} );
	}
	pMaterial->SetSurfaceProps( SurfaceProps() );
	pMaterial->SetTextureNames( [ this ] { return TextureNames(); } );
}

//-----------------------------------------------------------------------------
// Purpose: Puts a material in the tab of the texture it uses (opening that), else in a tab of
//          its own.
//-----------------------------------------------------------------------------
CMaterialEditor *CMainWindow::PlaceMaterial( CMaterialEditor *pMaterial )
{
	SetUpMaterial( pMaterial );
	// The texture it is drawn with: its base texture, else its normal map.
	const auto parsed = vt::kv1::Parse( pMaterial->GetText().toStdString() );
	const auto root = std::ranges::find_if( parsed.m_Document.m_Roots, &vt::kv1::CNode::IsBlock );
	std::string szTexture;
	for ( const char *pszKey : { "$basetexture", "$bumpmap", "$normalmap" } )
	{
		const vt::kv1::CNode *pNode = root == parsed.m_Document.m_Roots.end() ? nullptr : root->Find( pszKey );
		if ( szTexture.empty() && pNode && pNode->IsPair() && vt::material::TextureKind( pNode->GetValue() ) == vt::material::TextureKind_t::TEXTURE_KIND_FILE )
		{
			szTexture = vt::material::TexturePath( pNode->GetValue() );
		}
	}
	CTextureEditor *pTexture = nullptr;
	if ( !szTexture.empty() )
	{
		// Beside the material's own materials folder first, then in the game.
		fs::path disk;
		for ( fs::path dir = pMaterial->GetDiskPath().parent_path(); !pMaterial->GetDiskPath().empty() && !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path() )
		{
			if ( QString::fromStdU16String( dir.filename().u16string() ).compare( u"materials", Qt::CaseInsensitive ) == 0 )
			{
				std::error_code ec;
				const fs::path candidate = vt::vfs::FindCaseInsensitive( dir.parent_path() / vt::vfs::FromUtf8( szTexture ) );
				if ( fs::is_regular_file( candidate, ec ) )
				{
					disk = candidate;
				}
				break;
			}
		}
		if ( !disk.empty() )
		{
			pTexture = TextureEditorForDisk( disk );
			if ( !pTexture )
			{
				if ( const auto data = ReadDiskFile( ToQString( disk ) ) )
				{
					auto *pDocument = new CTextureDocument( GamePathForDisk( disk ), std::vector<std::byte>( AsBytes( *data ).begin(), AsBytes( *data ).end() ) );
					if ( pDocument->IsValid() )
					{
						pDocument->SetDiskPath( disk );
						pTexture = AddTextureEditor( pDocument, false );
					}
					else
					{
						delete pDocument;
					}
				}
			}
		}
		else if ( m_pFileSystem->Resolve( szTexture ) )
		{
			pTexture = OpenTextureFile( QString::fromStdString( szTexture ), false );
		}
	}
	// With the texture, unless it already has another material with changes.
	if ( pTexture )
	{
		CMaterialEditor *pHad = pTexture->GetMaterial();
		std::error_code ec;
		const bool bSame = pHad && ( !pHad->GetDiskPath().empty() && !pMaterial->GetDiskPath().empty() ? fs::equivalent( pHad->GetDiskPath(), pMaterial->GetDiskPath(), ec ) : vt::vfs::NormalizePath( pHad->GetGamePath().toStdString() ) == vt::vfs::NormalizePath( pMaterial->GetGamePath().toStdString() ) );
		if ( bSame )
		{
			delete pMaterial;
			ShowMaterialEditor( pHad );
			return pHad;
		}
		if ( !pHad || !pHad->IsModified() )
		{
			pMaterial->SetReader( ReaderFor( pTexture, pMaterial->GetDiskPath() ) );
			pTexture->SetMaterial( pMaterial );
			ShowMaterialEditor( pMaterial );
			return pMaterial;
		}
	}
	return AddMaterialEditor( pMaterial );
}

//-----------------------------------------------------------------------------
// Purpose: Shows a material's editor, in its own tab or its texture's.
//-----------------------------------------------------------------------------
void CMainWindow::ShowMaterialEditor( CMaterialEditor *pEditor )
{
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( m_pTabs->widget( i ) == pEditor )
		{
			m_pTabs->setCurrentIndex( i );
			return;
		}
		if ( auto *pTexture = qobject_cast<CTextureEditor *>( m_pTabs->widget( i ) ); pTexture && pTexture->GetMaterial() == pEditor )
		{
			m_pTabs->setCurrentIndex( i );
			pTexture->ShowMaterial();
			return;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: Puts a texture's material away, asking first about unsaved changes.
//-----------------------------------------------------------------------------
bool CMainWindow::CloseMaterial( CTextureEditor *pEditor )
{
	CMaterialEditor *pMaterial = pEditor->GetMaterial();
	if ( !pMaterial || !ConfirmClose( pMaterial ) )
	{
		return false;
	}
	pEditor->SetMaterial( nullptr );
	pEditor->ShowTexture();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: The textures the game has, as materials name them.
//-----------------------------------------------------------------------------
QStringList CMainWindow::TextureNames() const
{
	QStringList names;
	for ( const auto &[ szPath, pMount ] : m_pFileSystem->Files() )
	{
		if ( szPath.starts_with( "materials/" ) && szPath.ends_with( ".vtf" ) )
		{
			names << QString::fromStdString( szPath.substr( 10, szPath.size() - 14 ) );
		}
	}
	return names;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ChooseNewTexture( const QString &szName )
{
	const QString szStart = LastFolderOr( m_pFolders->GetFolder().isEmpty() && m_Game ? ToQString( m_Game->m_GameDir ) : m_pFolders->GetFolder() );
	const QStringList files = AskOpenFiles( this, tr( "Import Images" ), szStart,
		PictureFilter( true, true ) );
	if ( !files.isEmpty() )
	{
		NewTextureFromFiles( files, szName );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Makes a new texture from pictures on disk, after asking how. It saves beside the
//          first picture by default, taking its name if none was given.
//-----------------------------------------------------------------------------
CTextureEditor *CMainWindow::NewTextureFromFiles( const QStringList &files, const QString &szName )
{
	if ( files.isEmpty() )
	{
		return nullptr;
	}
	const QFileInfo first{ files.front() };
	QString szFile = szName.isEmpty() ? first.completeBaseName() : szName;
	if ( !szFile.endsWith( u".vtf", Qt::CaseInsensitive ) )
		szFile += QStringLiteral( ".vtf" );
	const fs::path target = ToPath( first.absolutePath() ) / ToPath( szFile );
	QString szGamePath = GamePathForDisk( target );
	if ( szGamePath.isEmpty() || !szGamePath.contains( u'/' ) )
	{
		szGamePath = QStringLiteral( "materials/%1" ).arg( szFile.toLower() );
	}
	// An empty 1×1 texture to import into, so the editor's own import does the work.
	const vt::texture::CImage blank{ 1, 1 };
	auto *pDocument = new CTextureDocument( szGamePath, vt::texture::WriteVtf( blank, { .m_nFormat = vt::texture::VtfFormat_t::BGRA8888, .m_bMipmaps = false, .m_bLowRes = false } ) );
	CTextureEditor *pEditor = AddTextureEditor( pDocument );
	if ( !pEditor->ImportFiles( files ) )
	{
		m_pUndoGroup->removeStack( pDocument->GetUndoStack() );
		m_pTabs->removeTab( m_pTabs->indexOf( pEditor ) );
		pEditor->deleteLater();
		return nullptr;
	}
	pDocument->GetUndoStack()->clear();
	pDocument->SetSuggestedPath( target ); // Save asks where, starting beside the pictures
	pDocument->MarkUnsaved();
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::WriteTexture( CTextureEditor *pEditor, const fs::path &target )
{
	CTextureDocument *pDocument = pEditor->GetDocument();
	const std::vector<std::byte> &bytes = pDocument->GetBytes();
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	QSaveFile file( ToQString( target ) );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( reinterpret_cast<const char *>( bytes.data() ), static_cast<qint64>( bytes.size() ) ) != static_cast<qint64>( bytes.size() ) || !file.commit() )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( ToQString( target ), file.errorString() ) );
		return false;
	}
	pDocument->SetDiskPath( target );
	pDocument->MarkSaved();
	statusBar()->showMessage( tr( "Saved %1" ).arg( ToQString( target ) ), 8000 );
	FilesWritten( { target } );
	AddRecent( ToQString( target ), true );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: A texture from a VPK is saved as a copy in the write folder, which the game reads first.
//-----------------------------------------------------------------------------
bool CMainWindow::Save( CTextureEditor *pEditor )
{
	CTextureDocument *pDocument = pEditor->GetDocument();
	CMaterialEditor *pMaterial = pEditor->GetMaterial();
	const bool bMaterial = pMaterial && pMaterial->IsModified();
	// The texture, when it has changes or nothing else does; then its material.
	if ( pDocument->IsModified() || !bMaterial )
	{
		// A new texture always asks where it goes.
		if ( pDocument->IsNew() || ( pDocument->GetDiskPath().empty() && !m_Game ) )
		{
			if ( !SaveAs( pEditor ) )
			{
				return false;
			}
		}
		else
		{
			const fs::path target = pDocument->GetDiskPath().empty() ? WriteTarget( pDocument->GetGamePath() ) : pDocument->GetDiskPath();
			if ( !WriteTexture( pEditor, target ) )
			{
				return false;
			}
		}
	}
	if ( bMaterial )
	{
		// A new material starts beside where the texture went.
		if ( pMaterial->IsNew() && !pDocument->GetDiskPath().empty() )
		{
			fs::path beside = pDocument->GetDiskPath();
			beside.replace_extension( ".vmt" );
			pMaterial->SetSuggestedPath( beside );
		}
		return Save( pMaterial );
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::SaveAs( CTextureEditor *pEditor )
{
	CTextureDocument *pDocument = pEditor->GetDocument();
	const fs::path current = !pDocument->GetDiskPath().empty() ? pDocument->GetDiskPath()
		: !pDocument->GetSuggestedPath().empty()               ? pDocument->GetSuggestedPath()
		: m_Game                                               ? WriteTarget( pDocument->GetGamePath() )
															   : ToPath( QDir::homePath() ) / vt::vfs::FromUtf8( pDocument->GetFileName().toStdString() );
	const QString szFile = AskSavePath( current, tr( "Textures (*.vtf)" ), nullptr, pDocument->GetSuggestedPath().parent_path() );
	if ( szFile.isEmpty() || !WriteTexture( pEditor, ToPath( szFile ) ) )
	{
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CTextureEditor *pEditor )
{
	if ( !pEditor->IsModified() )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	QStringList names;
	if ( pEditor->GetDocument()->IsModified() )
	{
		names << pEditor->GetDocument()->GetFileName();
	}
	if ( pEditor->GetMaterial() && pEditor->GetMaterial()->IsModified() )
	{
		names << pEditor->GetMaterial()->GetFileName();
	}
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved changes" ),
		tr( "Save changes to %1?" ).arg( names.join( tr( " and " ) ) ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	if ( nAnswer == QMessageBox::Save )
	{
		return Save( pEditor );
	}
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose: The Save As window. Qt's has the places files usually go in its side list; the
//          desktop's chooser has the user's own places instead.
//-----------------------------------------------------------------------------
QString CMainWindow::AskSavePath( const fs::path &start, const QString &szFilters, QString *pFilter, const fs::path &extra )
{
	// Where the side panel's tree has a folder (or a file in one) picked, it starts there; where the
	// file would otherwise go stays in the side list.
	fs::path from = start;
	std::vector<fs::path> made;
	if ( fs::path picked = GetSelectedFolder(); !picked.empty() )
	{
		std::error_code ec;
		for ( fs::path dir = picked; !dir.empty() && !fs::exists( dir, ec ) && dir != dir.parent_path(); dir = dir.parent_path() )
		{
			made.push_back( dir );
		}
		fs::create_directories( picked, ec );
		if ( fs::is_directory( picked, ec ) )
		{
			const fs::path name = fs::is_directory( start, ec ) ? fs::path{} : start.filename();
			from = name.empty() ? picked : picked / name;
		}
	}
	FileDialog_t dialog;
	dialog.m_nMode = FILE_DIALOG_MODE_SAVE;
	dialog.m_szTitle = tr( "Save As" );
	dialog.m_szStart = ToQString( from );
	dialog.m_szFilters = szFilters;
	dialog.m_szFilter = pFilter ? *pFilter : QString{};
	dialog.m_szObjectName = QStringLiteral( "saveAsDialog" );
	QList<QUrl> &places = dialog.m_Places;
	const auto add = [ &places ]( const fs::path &folder ) {
		std::error_code ec;
		if ( !folder.empty() && fs::is_directory( folder, ec ) )
		{
			const QUrl url = QUrl::fromLocalFile( ToQString( folder ) );
			if ( !places.contains( url ) )
			{
				places << url;
			}
		}
	};
	add( extra );
	if ( from != start )
	{
		add( start.has_extension() ? start.parent_path() : start );
	}
	if ( m_Game )
	{
		std::error_code ec;
		fs::create_directories( GetWriteFolder(), ec );
		add( GetWriteFolder() );
		add( m_Game->m_GameDir / "materials" );
		add( m_Game->m_GameDir );
	}
	if ( !m_pFolders->GetFolder().isEmpty() )
	{
		add( ToPath( m_pFolders->GetFolder() ) );
	}
	add( ToPath( QDir::homePath() ) );
	add( ToPath( QStandardPaths::writableLocation( QStandardPaths::PicturesLocation ) ) );
	add( ToPath( QStandardPaths::writableLocation( QStandardPaths::DesktopLocation ) ) );
	const QStringList picked = AskForFiles( this, dialog );
	const bool bChosen = !picked.isEmpty();
	// Folders made only to start in go again unless the file goes in one of them.
	const fs::path chosen = bChosen ? ToPath( picked.front() ).lexically_normal() : fs::path{};
	for ( const fs::path &dir : made )
	{
		std::error_code ec;
		const fs::path inside = chosen.lexically_relative( dir.lexically_normal() );
		if ( chosen.empty() || inside.empty() || *inside.begin() == ".." )
		{
			fs::remove( dir, ec ); // only when still empty
		}
	}
	if ( !bChosen )
	{
		return {};
	}
	if ( pFilter )
	{
		*pFilter = dialog.m_szFilter;
	}
	// Names typed without an ending get the type's.
	QString szFile = picked.front();
	const QRegularExpressionMatch match = QRegularExpression( QStringLiteral( R"(\*\.(\w+))" ) ).match( dialog.m_szFilter );
	if ( QFileInfo{ szFile }.suffix().isEmpty() && match.hasMatch() )
	{
		szFile += u'.' + match.captured( 1 );
	}
	return szFile;
}

//-----------------------------------------------------------------------------
// Purpose: A folder picked in the Folder tree, or one in the Game tree as it sits in the write folder.
//-----------------------------------------------------------------------------
fs::path CMainWindow::GetSelectedFolder() const
{
	if ( m_pSides->currentWidget() == m_pFolders )
	{
		const QString szPicked = m_pFolders->GetSelectedPath();
		if ( szPicked.isEmpty() )
		{
			return {};
		}
		const QFileInfo info{ szPicked };
		return ToPath( info.isDir() ? info.absoluteFilePath() : info.absolutePath() );
	}
	if ( m_pSides->currentWidget() == m_pGameBrowser && m_Game && m_pTree->selectionModel() )
	{
		const QModelIndex proxyIndex = m_pTree->currentIndex();
		if ( !proxyIndex.isValid() || !m_pTree->selectionModel()->isSelected( proxyIndex ) )
		{
			return {};
		}
		const QModelIndex index = m_pFilter->mapToSource( proxyIndex ).siblingAtColumn( 0 );
		QString szPath = index.data( CVfsModel::ROLE_PATH_ROLE ).toString();
		if ( !index.data( CVfsModel::ROLE_IS_DIRECTORY_ROLE ).toBool() )
		{
			szPath = szPath.section( u'/', 0, -2 );
		}
		return szPath.isEmpty() ? GetWriteFolder() : WriteTarget( szPath );
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMaterialEditor *CMainWindow::GetCurrentMaterial() const
{
	return qobject_cast<CMaterialEditor *>( m_pTabs->currentWidget() );
}

//-----------------------------------------------------------------------------
// Purpose: The tab with this material: by its file on disk, else (from a VPK) by game path.
//-----------------------------------------------------------------------------
CMaterialEditor *CMainWindow::MaterialEditorFor( const QString &szGamePath, const fs::path &disk ) const
{
	const std::string szWanted = vt::vfs::NormalizePath( szGamePath.toStdString() );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		auto *pEditor = qobject_cast<CMaterialEditor *>( m_pTabs->widget( i ) );
		if ( auto *pTexture = qobject_cast<CTextureEditor *>( m_pTabs->widget( i ) ) )
		{
			pEditor = pTexture->GetMaterial();
		}
		if ( !pEditor )
		{
			continue;
		}
		std::error_code ec;
		if ( !disk.empty() ? !pEditor->GetDiskPath().empty() && fs::equivalent( pEditor->GetDiskPath(), disk, ec )
						   : pEditor->GetDiskPath().empty() && !szWanted.empty() && vt::vfs::NormalizePath( pEditor->GetGamePath().toStdString() ) == szWanted )
		{
			return pEditor;
		}
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: Opens a material from the mounted game in an editor tab.
//-----------------------------------------------------------------------------
CMaterialEditor *CMainWindow::OpenMaterialFile( const QString &szGamePath )
{
	const std::string szPath = vt::vfs::NormalizePath( szGamePath.toStdString() );
	fs::path disk;
	if ( const vt::vfs::CMount *pMount = m_pFileSystem->Resolve( szPath ) )
	{
		disk = pMount->DiskPath( szPath ).value_or( fs::path{} );
	}
	if ( CMaterialEditor *pEditor = MaterialEditorFor( szGamePath, disk ) )
	{
		ShowMaterialEditor( pEditor );
		return pEditor;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the material…" ) );
	const auto text = m_pFileSystem->ReadText( szPath );
	if ( !text )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot edit" ), tr( "Could not read %1." ).arg( szGamePath ) );
		return nullptr;
	}
	auto *pEditor = new CMaterialEditor( QString::fromStdString( szPath ), QString::fromStdString( *text ), [ this ]( std::string_view szName ) { return m_pFileSystem->Read( szName ); } );
	pEditor->SetDiskPath( disk );
	return PlaceMaterial( pEditor );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMaterialEditor *CMainWindow::AddMaterialEditor( CMaterialEditor *pEditor )
{
	m_pTabs->addTab( pEditor, pEditor->GetFileName() );
	const auto updateTab = [ this, pEditor ] {
		const int i = m_pTabs->indexOf( pEditor );
		m_pTabs->setTabText( i, ( pEditor->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pEditor->GetFileName() );
		m_pTabs->setTabToolTip( i, pEditor->GetDiskPath().empty() ? pEditor->GetGamePath() : ToQString( pEditor->GetDiskPath() ) );
		UpdateTitle();
	};
	connect( pEditor, &CMaterialEditor::ModifiedChanged, this, updateTab );
	updateTab();
	m_pTabs->setCurrentWidget( pEditor );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: The surface properties the mounted game knows ($surfaceprop values), from the files
//          its surface properties manifest lists.
//-----------------------------------------------------------------------------
std::vector<Choice_t> CMainWindow::SurfaceProps() const
{
	std::vector<Choice_t> surfaces;
	if ( !m_Game )
	{
		return surfaces;
	}
	const auto manifest = m_pFileSystem->ReadText( "scripts/surfaceproperties_manifest.txt" );
	if ( !manifest )
	{
		return surfaces;
	}
	for ( const vt::kv1::CNode &root : vt::kv1::Parse( *manifest ).m_Document.m_Roots )
	{
		for ( const vt::kv1::CNode &entry : root.GetChildren() )
		{
			if ( !entry.IsPair() || !vt::kv1::EqualsIgnoreCase( entry.GetKey(), "file" ) )
			{
				continue;
			}
			const auto file = m_pFileSystem->ReadText( vt::vfs::NormalizePath( entry.GetValue() ) );
			for ( const vt::kv1::CNode &surface : file ? vt::kv1::Parse( *file ).m_Document.m_Roots : std::vector<vt::kv1::CNode>{} )
			{
				if ( !surface.IsBlock() )
				{
					continue;
				}
				const QString szName = QString::fromStdString( surface.GetKey() );
				const vt::kv1::CNode *pBase = surface.Find( "base" );
				const QString szMeaning = pBase && pBase->IsPair() ? tr( "like %1" ).arg( QString::fromStdString( pBase->GetValue() ) ) : QString{};
				if ( std::ranges::none_of( surfaces, [ &szName ]( const Choice_t &choice ) { return choice.m_szValue.compare( szName, Qt::CaseInsensitive ) == 0; } ) )
				{
					surfaces.push_back( { szName, szMeaning } );
				}
			}
		}
	}
	std::ranges::sort( surfaces, []( const Choice_t &a, const Choice_t &b ) { return a.m_szValue.compare( b.m_szValue, Qt::CaseInsensitive ) < 0; } );
	return surfaces;
}

//-----------------------------------------------------------------------------
// Purpose: A new, unsaved material for a texture, beside it.
//-----------------------------------------------------------------------------
CMaterialEditor *CMainWindow::MakeMaterialFor( CTextureEditor *pTexture )
{
	// The one it has goes, after asking about its changes.
	if ( CMaterialEditor *pHad = pTexture->GetMaterial(); pHad && !ConfirmClose( pHad ) )
	{
		return nullptr;
	}
	const CTextureDocument *pDocument = pTexture->GetDocument();
	const auto &info = pDocument->GetVtf().m_Info;
	const bool bAlpha = ( info.m_nFlags & ( vt::texture::vtf_flag::ONEBITALPHA | vt::texture::vtf_flag::EIGHTBITALPHA ) ) != 0;
	const std::string szUnderMaterials = MaterialsPathOf( pDocument );
	CMakeMaterialDialog dialog( szUnderMaterials.empty() ? pDocument->GetGamePath() : QString::fromStdString( szUnderMaterials ), bAlpha, ( info.m_nFlags & vt::texture::vtf_flag::NORMAL ) != 0, SurfaceProps(), this );
	if ( dialog.exec() != QDialog::Accepted )
	{
		return nullptr;
	}
	QString szGamePath = pDocument->GetGamePath();
	szGamePath.chop( QFileInfo{ szGamePath }.suffix().size() );
	szGamePath += QStringLiteral( "vmt" );
	const fs::path texture = !pDocument->GetDiskPath().empty() ? pDocument->GetDiskPath() : pDocument->GetSuggestedPath();
	fs::path beside = texture;
	beside.replace_extension( ".vmt" );
	auto *pEditor = new CMaterialEditor( szGamePath, dialog.GetText(), ReaderFor( pTexture, texture.empty() ? fs::path{} : beside ) );
	pEditor->SetSuggestedPath( texture.empty() ? fs::path{} : beside );
	pEditor->MarkUnsaved();
	SetUpMaterial( pEditor );
	pTexture->SetMaterial( pEditor );
	pTexture->ShowMaterial();
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::WriteMaterial( CMaterialEditor *pEditor, const fs::path &target )
{
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	QSaveFile file( ToQString( target ) );
	const QByteArray bytes = pEditor->GetText().toUtf8();
	if ( !file.open( QIODevice::WriteOnly ) || file.write( bytes ) != bytes.size() || !file.commit() )
	{
		QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( ToQString( target ), file.errorString() ) );
		return false;
	}
	pEditor->SetDiskPath( target );
	pEditor->MarkSaved();
	statusBar()->showMessage( tr( "Saved %1" ).arg( ToQString( target ) ), 8000 );
	FilesWritten( { target } );
	AddRecent( ToQString( target ), true );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: A material from a VPK is saved as a copy in the write folder; a new one asks where.
//-----------------------------------------------------------------------------
bool CMainWindow::Save( CMaterialEditor *pEditor )
{
	if ( pEditor->IsNew() || ( pEditor->GetDiskPath().empty() && !m_Game ) )
	{
		return SaveAs( pEditor );
	}
	if ( !WriteMaterial( pEditor, pEditor->GetDiskPath().empty() ? WriteTarget( pEditor->GetGamePath() ) : pEditor->GetDiskPath() ) )
	{
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::SaveAs( CMaterialEditor *pEditor )
{
	const fs::path current = !pEditor->GetDiskPath().empty() ? pEditor->GetDiskPath()
		: !pEditor->GetSuggestedPath().empty()               ? pEditor->GetSuggestedPath()
		: m_Game                                             ? WriteTarget( pEditor->GetGamePath() )
															 : ToPath( QDir::homePath() ) / vt::vfs::FromUtf8( pEditor->GetFileName().toStdString() );
	const QString szFile = AskSavePath( current, tr( "Materials (*.vmt)" ), nullptr, pEditor->GetSuggestedPath().parent_path() );
	if ( szFile.isEmpty() || !WriteMaterial( pEditor, ToPath( szFile ) ) )
	{
		return false;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CMaterialEditor *pEditor )
{
	if ( !pEditor->IsModified() )
	{
		return true;
	}
	ShowMaterialEditor( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved changes" ), tr( "Save changes to %1?" ).arg( pEditor->GetFileName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	if ( nAnswer == QMessageBox::Save )
	{
		return Save( pEditor );
	}
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose: File > Convert a Folder of Textures: every picture into a VTF, or back.
//-----------------------------------------------------------------------------
void CMainWindow::ChooseBatchConvert()
{
	const QString szStart = !m_pFolders->GetFolder().isEmpty() ? m_pFolders->GetFolder() : m_Game ? ToQString( m_Game->m_GameDir / "materials" )
																								  : QDir::homePath();
	CBatchConvertDialog dialog( szStart, this );
	if ( dialog.exec() != QDialog::Accepted )
	{
		return;
	}
	const BatchJob_t job = dialog.GetJob();
	QProgressDialog progress( tr( "Converting…" ), tr( "Stop" ), 0, 0, this );
	progress.setWindowModality( Qt::WindowModal );
	progress.setMinimumDuration( 300 );
	const BatchResult_t result = RunBatch( job, [ &progress ]( int nDone, int nTotal ) {
		progress.setMaximum( nTotal );
		progress.setValue( nDone );
		QCoreApplication::processEvents();
		return !progress.wasCanceled();
	} );
	progress.close();
	QString szReport = tr( "Converted %n file(s) into %1.", nullptr, result.m_nDone ).arg( QDir::fromNativeSeparators( job.m_szOutput ) );
	if ( !result.m_Failures.isEmpty() )
	{
		szReport += u'\n' + tr( "%n couldn't be:", nullptr, static_cast<int>( result.m_Failures.size() ) ) + u'\n' + result.m_Failures.mid( 0, 15 ).join( u'\n' );
	}
	QMessageBox::information( this, tr( "Convert a Folder" ), szReport );
	if ( m_Game )
	{
		Remount();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Find an open detail file by its disk identity or mounted game path.
//-----------------------------------------------------------------------------
CDetailEditor *CMainWindow::DetailEditorFor( const QString &szGamePath, const fs::path &disk ) const
{
	for ( int i = 0; i < m_pTabs->count(); ++i )
	{
		auto *pEditor = qobject_cast<CDetailEditor *>( m_pTabs->widget( i ) );
		if ( !pEditor )
		{
			continue;
		}
		const auto *pDocument = pEditor->GetDocument();
		if ( !disk.empty() && pDocument->GetDiskPath().lexically_normal() == disk.lexically_normal() )
		{
			return pEditor;
		}
		if ( disk.empty() && !szGamePath.isEmpty() && pDocument->GetGamePath().compare( szGamePath, Qt::CaseInsensitive ) == 0 )
		{
			return pEditor;
		}
	}
	return nullptr;
}
//-----------------------------------------------------------------------------
// Purpose: Return the active details tab for global save and undo actions.
//-----------------------------------------------------------------------------
CDetailEditor *CMainWindow::GetCurrentDetails() const
{
	return qobject_cast<CDetailEditor *>( m_pTabs->currentWidget() );
}
//-----------------------------------------------------------------------------
// Purpose: Open a detail file through the game's mount precedence.
//-----------------------------------------------------------------------------
CDetailEditor *CMainWindow::OpenDetailFile( const QString &szGamePath )
{
	const auto szPath = vt::vfs::NormalizePath( szGamePath.toStdString() );
	fs::path disk;
	if ( const auto *pMount = m_pFileSystem->Resolve( szPath ) )
	{
		disk = pMount->DiskPath( szPath ).value_or( fs::path{} );
	}
	if ( auto *pEditor = DetailEditorFor( QString::fromStdString( szPath ), disk ) )
	{
		m_pTabs->setCurrentWidget( pEditor );
		return pEditor;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading detail props…" ) );
	const auto text = m_pFileSystem->ReadText( szPath );
	if ( !text )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( szGamePath ) );
		return nullptr;
	}
	auto *pDocument = new CDetailDocument( QString::fromStdString( szPath ), vt::kv1::Parse( *text ) );
	pDocument->SetDiskPath( disk );
	return AddDetailEditor( pDocument );
}
//-----------------------------------------------------------------------------
// Purpose: Start a new detail file without writing until the user saves it.
//-----------------------------------------------------------------------------
CDetailEditor *CMainWindow::NewDetailFile( QString szName )
{
	if ( szName.isEmpty() )
		szName = QStringLiteral( "detail" );
	if ( !szName.endsWith( u".vbsp", Qt::CaseInsensitive ) )
		szName += QStringLiteral( ".vbsp" );
	auto *pDocument = new CDetailDocument( szName, vt::kv1::Parse( "detail\n{\n}\n" ) );
	pDocument->MarkUnsaved();
	return AddDetailEditor( pDocument );
}
//-----------------------------------------------------------------------------
// Purpose: Resolve local assets beside a detail file before the mounted game's assets.
//-----------------------------------------------------------------------------
void CMainWindow::SetUpDetails( CDetailEditor *pEditor )
{
	const auto disk = pEditor->GetDocument()->GetDiskPath();
	const auto reader = [ this, disk ]( std::string_view szPath ) -> std::optional<std::vector<std::byte>> {
		const auto szGamePath = QString::fromUtf8( szPath.data(), static_cast<qsizetype>( szPath.size() ) );
		if ( auto *pTexture = TextureEditorFor( szGamePath ) )
		{
			return pTexture->GetDocument()->GetBytes();
		}
		if ( auto *pMaterial = MaterialEditorFor( szGamePath, {} ) )
		{
			const auto bytes = pMaterial->GetText().toUtf8();
			return std::vector<std::byte>( reinterpret_cast<const std::byte *>( bytes.constData() ), reinterpret_cast<const std::byte *>( bytes.constData() + bytes.size() ) );
		}
		return vt::material::DiskReader( disk.empty() ? fs::path{} : disk.parent_path() / "materials" / "detail.vmt", m_Game ? m_pFileSystem.get() : nullptr )( szPath );
	};
	if ( !m_Game && disk.empty() )
	{
		pEditor->SetContext( reader, {}, false );
		return;
	}
	std::vector<std::string> materials = m_Game ? m_pFileSystem->Find( "materials", ".vmt", true ) : std::vector<std::string>{};
	if ( !disk.empty() )
	{
		std::error_code ec;
		for ( fs::recursive_directory_iterator it( disk.parent_path() / "materials", fs::directory_options::skip_permission_denied, ec ), end; it != end && !ec; it.increment( ec ) )
		{
			if ( it->is_regular_file( ec ) && QString::fromStdString( vt::vfs::ToUtf8( it->path().extension() ) ).compare( u".vmt", Qt::CaseInsensitive ) == 0 )
			{
				materials.push_back( vt::vfs::NormalizePath( vt::vfs::ToUtf8( it->path().lexically_relative( disk.parent_path() ) ) ) );
			}
		}
	}
	std::ranges::sort( materials );
	materials.erase( std::unique( materials.begin(), materials.end() ), materials.end() );
	pEditor->SetContext( reader, std::move( materials ) );
}
//-----------------------------------------------------------------------------
// Purpose: Attach detail history, resource context and generated textures to the main window.
//-----------------------------------------------------------------------------
CDetailEditor *CMainWindow::AddDetailEditor( CDetailDocument *pDocument )
{
	auto *pEditor = new CDetailEditor( pDocument );
	connect( pEditor, &CDetailEditor::OpenModelRequested, this, &CMainWindow::OpenModelFile );
	connect( pEditor->GetPreview(), &CDetailPreview::OpenModelRequested, this, &CMainWindow::OpenModelFile );
	m_pUndoGroup->addStack( pDocument->GetUndoStack() );
	m_pTabs->addTab( pEditor, pDocument->GetFileName() );
	connect( pDocument, &CDetailDocument::ModifiedChanged, this, [ this, pEditor ] {
		const auto *pDoc = pEditor->GetDocument();
		const int i = m_pTabs->indexOf( pEditor );
		m_pTabs->setTabText( i, ( pDoc->IsModified() ? QStringLiteral( "*" ) : QString{} ) + pDoc->GetFileName() );
		m_pTabs->setTabToolTip( i, pDoc->GetDiskPath().empty() ? pDoc->GetGamePath() : ToQString( pDoc->GetDiskPath() ) );
		UpdateTitle();
	} );
	connect( pEditor, &CDetailEditor::OpenTextureRequested, this, [ this, pEditor ]( const QString &szPath ) {
		const auto disk = pEditor->GetDocument()->GetDiskPath();
		if ( !disk.empty() )
		{
			const auto local = vt::vfs::FindCaseInsensitive( disk.parent_path() / vt::vfs::FromUtf8( szPath.toStdString() ) );
			std::error_code ec;
			if ( fs::is_regular_file( local, ec ) )
			{
				OpenDiskFile( ToQString( local ) );
				return;
			}
		}
		OpenTextureFile( szPath );
	} );
	connect( pEditor, &CDetailEditor::PackedTexture, this, [ this ]( const QString &szMaterial, const std::vector<std::byte> &bytes ) {
		const QString szTexture = QStringLiteral( "materials/%1.vtf" ).arg( szMaterial );
		auto *pTextureDocument = new CTextureDocument( szTexture, bytes );
		pTextureDocument->MarkUnsaved();
		if ( m_Game )
		{
			pTextureDocument->SetSuggestedPath( WriteTarget( szTexture ) );
		}
		auto *pTexture = AddTextureEditor( pTextureDocument, false );
		vt::kv1::CDocument document;
		auto root = vt::kv1::CNode::MakeBlock( "UnlitGeneric" );
		root.AppendChild( vt::kv1::CNode::MakePair( "$basetexture", szMaterial.toStdString() ) );
		root.AppendChild( vt::kv1::CNode::MakePair( "$vertexcolor", "1" ) );
		root.AppendChild( vt::kv1::CNode::MakePair( "$nocull", "1" ) );
		root.AppendChild( vt::kv1::CNode::MakePair( "$translucent", "1" ) );
		document.AppendRoot( std::move( root ) );
		auto *pMaterial = new CMaterialEditor( QStringLiteral( "materials/%1.vmt" ).arg( szMaterial ), QString::fromStdString( vt::kv1::Write( document ) ), ReaderFor( pTexture, {} ) );
		pMaterial->MarkUnsaved();
		if ( m_Game )
		{
			pMaterial->SetSuggestedPath( WriteTarget( pMaterial->GetGamePath() ) );
		}
		SetUpMaterial( pMaterial );
		pTexture->SetMaterial( pMaterial );
		statusBar()->showMessage( tr( "Save the new texture and material, then set the map's detailmaterial to %1." ).arg( szMaterial ), 15000 );
	} );
	connect( pEditor, &CDetailEditor::RefreshRequested, this, [ this, pEditor ] { SetUpDetails( pEditor ); } );
	SetUpDetails( pEditor );
	if ( pDocument->IsNew() )
	{
		pDocument->MarkUnsaved();
	}
	m_pTabs->setCurrentWidget( pEditor );
	return pEditor;
}
//-----------------------------------------------------------------------------
// Purpose: Atomically save original detail tokens to the chosen loose file.
//-----------------------------------------------------------------------------
bool CMainWindow::WriteDetail( CDetailEditor *pEditor, const fs::path &target )
{
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	QSaveFile file( ToQString( target ) );
	const auto bytes = pEditor->GetDocument()->GetSerialize();
	if ( !file.open( QIODevice::WriteOnly ) || file.write( bytes.data(), static_cast<qint64>( bytes.size() ) ) != static_cast<qint64>( bytes.size() ) || !file.commit() )
	{
		QMessageBox::critical( this, tr( "Save failed" ), file.errorString() );
		return false;
	}
	pEditor->GetDocument()->SetDiskPath( target );
	pEditor->GetDocument()->SetGamePath( GamePathForDisk( target ) );
	pEditor->GetDocument()->MarkSaved();
	FilesWritten( { target } );
	AddRecent( ToQString( target ), true );
	SetUpDetails( pEditor );
	return true;
}
//-----------------------------------------------------------------------------
// Purpose: Save loose files in place and VPK files to the configured write folder.
//-----------------------------------------------------------------------------
bool CMainWindow::Save( CDetailEditor *pEditor )
{
	const auto *pDocument = pEditor->GetDocument();
	if ( pDocument->IsNew() || ( pDocument->GetDiskPath().empty() && !m_Game ) )
	{
		return SaveAs( pEditor );
	}
	return WriteDetail( pEditor, pDocument->GetDiskPath().empty() ? WriteTarget( pDocument->GetGamePath() ) : pDocument->GetDiskPath() );
}
//-----------------------------------------------------------------------------
// Purpose: Choose the destination for a new or copied detail file.
//-----------------------------------------------------------------------------
bool CMainWindow::SaveAs( CDetailEditor *pEditor )
{
	const auto *pDocument = pEditor->GetDocument();
	const fs::path start = !pDocument->GetDiskPath().empty() ? pDocument->GetDiskPath() : m_Game ? WriteTarget( pDocument->GetGamePath() )
																								 : ToPath( QDir::homePath() ) / "detail.vbsp";
	const QString szPath = AskSavePath( start, tr( "Detail files (*.vbsp);;All files (*)" ) );
	return !szPath.isEmpty() && WriteDetail( pEditor, ToPath( szPath ) );
}
//-----------------------------------------------------------------------------
// Purpose: Protect unsaved detail edits when closing a tab or the application.
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CDetailEditor *pEditor )
{
	if ( !pEditor->GetDocument()->IsModified() )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved changes" ), tr( "Save changes to %1?" ).arg( pEditor->GetDocument()->GetFileName() ), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	return nAnswer == QMessageBox::Save ? Save( pEditor ) : nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose: Adds a fully loaded read-only studio viewer tab.
//-----------------------------------------------------------------------------
CModelEditor *CMainWindow::AddModelEditor( const QString &szPath, vt::material::Reader_t pfnRead, const QString &szOrigin )
{
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the model…" ) );
	auto *pEditor = new CModelEditor( szPath, std::move( pfnRead ) );
	wait.Finish();
	if ( !pEditor->IsValid() )
	{
		QMessageBox::warning( this, tr( "Cannot open model" ), pEditor->GetError() );
		delete pEditor;
		return nullptr;
	}
	pEditor->SetOrigin( szOrigin );
	connect( pEditor, &CModelEditor::WorkflowRequested, this, [ this, pEditor ] {if(auto *p=pEditor->CreateWorkflow(m_Game)){p->setAttribute(Qt::WA_DeleteOnClose);p->setWindowModality(Qt::WindowModal);connect(p,&CModelWorkflow::OpenModelRequested,this,&CMainWindow::OpenModelFile);p->show();} } );
	connect( pEditor, &CModelEditor::OpenMaterialRequested, this, [ this, pEditor ]( const QString &szMaterial ) {
		if ( !pEditor->GetOrigin().isEmpty() && !QFileInfo( pEditor->GetOrigin() ).isAbsolute() )
		{
			OpenMaterialFile( szMaterial );
			return;
		}
		if ( QFileInfo( pEditor->GetOrigin() ).isAbsolute() )
			for ( fs::path dir = ToPath( pEditor->GetOrigin() ).parent_path(); !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path() )
				if ( ToQString( dir.filename() ).compare( u"models", Qt::CaseInsensitive ) == 0 )
				{
					const auto file = vt::vfs::FindCaseInsensitive( dir.parent_path() / ToPath( szMaterial ) );
					if ( fs::is_regular_file( file ) )
					{
						OpenDiskFile( ToQString( file ) );
						return;
					}
					break;
				}
		const auto bytes = pEditor->ReadFile( szMaterial.toStdString() );
		if ( !bytes )
			return;
		const QPointer<CModelEditor> pSource = pEditor;
		auto *pMaterial = new CMaterialEditor( szMaterial, QString::fromUtf8( reinterpret_cast<const char *>( bytes->data() ), bytes->size() ), [ this, pSource ]( std::string_view szFile ) -> std::optional<std::vector<std::byte>> { return pSource ? pSource->ReadFile( szFile ) : m_Game ? m_pFileSystem->Read( szFile )
																																																																							  : std::nullopt; } );
		pMaterial->MarkUnsaved();
		SetUpMaterial( pMaterial );
		AddMaterialEditor( pMaterial );
	} );
	const int nIndex = m_pTabs->addTab( pEditor, QFileInfo( szPath ).fileName() );
	m_pTabs->setTabToolTip( nIndex, szOrigin.isEmpty() ? szPath : szOrigin );
	m_pUndoGroup->addStack( pEditor->GetDocument()->GetUndoStack() );
	connect( pEditor, &CModelEditor::ModifiedChanged, this, [ this, pEditor ]( bool bModified ) {
		m_pTabs->setTabText( m_pTabs->indexOf( pEditor ), ( bModified ? QStringLiteral( "*" ) : QString{} ) + QFileInfo( pEditor->GetPath() ).fileName() );
		UpdateTitle();
	} );
	QStringList surfaces;
	for ( const Choice_t &choice : SurfaceProps() )
	{
		surfaces << choice.m_szValue;
	}
	pEditor->SetSurfaceProps( surfaces );
	m_pTabs->setCurrentIndex( nIndex );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::ConfirmClose( CModelEditor *pEditor )
{
	if ( !pEditor->IsModified() )
	{
		return true;
	}
	m_pTabs->setCurrentWidget( pEditor );
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved changes" ), tr( "Save changes to %1?" ).arg( QFileInfo( pEditor->GetPath() ).fileName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save );
	return nAnswer == QMessageBox::Save ? Save( pEditor ) : nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose: A model from disk is saved where it is; one from the game (a VPK) as copies in the
//          write folder, which the game reads first. Only the changed files are written; the
//          others still match them (the checksum doesn't change).
//-----------------------------------------------------------------------------
bool CMainWindow::Save( CModelEditor *pEditor )
{
	const QString &szOrigin = pEditor->GetOrigin();
	if ( szOrigin.isEmpty() || ( !QFileInfo( szOrigin ).isAbsolute() && !m_Game ) )
	{
		return SaveAs( pEditor );
	}
	const fs::path mdl = QFileInfo( szOrigin ).isAbsolute() ? ToPath( szOrigin ) : WriteTarget( szOrigin );
	return WriteModel( pEditor, mdl, false );
}

//-----------------------------------------------------------------------------
// Purpose: All the files go beside the new .mdl, named after it.
//-----------------------------------------------------------------------------
bool CMainWindow::SaveAs( CModelEditor *pEditor )
{
	const QString &szOrigin = pEditor->GetOrigin();
	const fs::path current = QFileInfo( szOrigin ).isAbsolute() ? ToPath( szOrigin )
		: m_Game                                                ? WriteTarget( pEditor->GetPath() )
																: ToPath( QDir::homePath() ) / vt::vfs::FromUtf8( QFileInfo( pEditor->GetPath() ).fileName().toStdString() );
	const QString szFile = AskSavePath( current, tr( "Models (*.mdl)" ) );
	if ( szFile.isEmpty() )
	{
		return false;
	}
	return WriteModel( pEditor, ToPath( szFile ), true );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMainWindow::WriteModel( CModelEditor *pEditor, const fs::path &mdl, bool bAll )
{
	CModelDocument *pDocument = pEditor->GetDocument();
	fs::path target = mdl;
	if ( target.extension() != ".mdl" )
	{
		target += ".mdl";
	}
	const fs::path stem = target.parent_path() / target.stem();
	// A model saved under a new name points its animation blocks at the new .ani.
	if ( bAll && pDocument->Has( ".ani" ) )
	{
		fs::path root;
		for ( fs::path dir = target.parent_path(); !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path() )
		{
			if ( ToQString( dir.filename() ).compare( u"models", Qt::CaseInsensitive ) == 0 )
			{
				root = dir.parent_path();
				break;
			}
		}
		const fs::path ani = stem.string() + ".ani";
		if ( !root.empty() )
		{
			const std::string szAni = vt::vfs::NormalizePath( vt::vfs::ToUtf8( ani.lexically_relative( root ) ) );
			const QString szError = pDocument->Edit( tr( "Rename Animation File" ), [ szAni ]( vt::model::Files_t &files ) { vt::model::SetAnimationFile( files.at( ".mdl" ), szAni ); } );
			if ( !szError.isEmpty() )
			{
				QMessageBox::critical( this, tr( "Save failed" ), szError );
				return false;
			}
		}
		else
		{
			QMessageBox::warning( this, tr( "Animation file" ), tr( "The model isn't being saved in a models folder, so its animation blocks still name %1." ).arg( QString::fromStdString( pDocument->PathOf( ".ani" ) ) ) );
		}
	}
	if ( const QString szProblem = pDocument->Check(); !szProblem.isEmpty() )
	{
		QMessageBox::critical( this, tr( "Save refused" ), szProblem );
		return false;
	}
	std::vector<std::string> kinds;
	if ( bAll )
	{
		for ( const auto &[ szKind, bytes ] : pDocument->GetFiles() )
		{
			kinds.push_back( szKind );
		}
	}
	else
	{
		kinds = pDocument->GetModifiedKinds();
	}
	std::vector<fs::path> written;
	std::error_code ec;
	fs::create_directories( target.parent_path(), ec );
	for ( const std::string &szKind : kinds )
	{
		// In place, the .ani keeps its own name; everything else is named after the .mdl.
		fs::path file = stem.string() + szKind;
		if ( szKind == ".ani" && !bAll )
		{
			file = target.parent_path() / vt::vfs::FromUtf8( fs::path( pDocument->PathOf( ".ani" ) ).filename().string() );
		}
		const auto &bytes = pDocument->GetFiles().at( szKind );
		QSaveFile out( ToQString( file ) );
		if ( !out.open( QIODevice::WriteOnly ) || out.write( reinterpret_cast<const char *>( bytes.data() ), static_cast<qint64>( bytes.size() ) ) != static_cast<qint64>( bytes.size() ) || !out.commit() )
		{
			QMessageBox::critical( this, tr( "Save failed" ), tr( "Could not write %1:\n%2" ).arg( ToQString( file ), out.errorString() ) );
			return false;
		}
		written.push_back( file );
	}
	pDocument->MarkSaved();
	if ( bAll )
	{
		pEditor->SetOrigin( ToQString( target ) );
		m_pTabs->setTabToolTip( m_pTabs->indexOf( pEditor ), ToQString( target ) );
	}
	statusBar()->showMessage( tr( "Saved %1 (%2 files)" ).arg( ToQString( target ) ).arg( written.size() ), 8000 );
	FilesWritten( written );
	return true;
}
//-----------------------------------------------------------------------------
// Purpose: One browser for the game; asking again goes back to it.
//-----------------------------------------------------------------------------
CModelBrowser *CMainWindow::OpenModelBrowser()
{
	if ( !m_Game )
	{
		QMessageBox::information( this, tr( "Models" ), tr( "The model browser shows a game's models; open the game first." ) );
		return nullptr;
	}
	for ( int i = 0; i < m_pTabs->count(); i++ )
		if ( auto *p = qobject_cast<CModelBrowser *>( m_pTabs->widget( i ) ) )
		{
			m_pTabs->setCurrentWidget( p );
			return p;
		}
	auto *pBrowser = new CModelBrowser( *m_Game );
	ConnectModelBrowser( pBrowser );
	m_pTabs->setCurrentIndex( m_pTabs->addTab( pBrowser, tr( "Models" ) ) );
	return pBrowser;
}

//-----------------------------------------------------------------------------
// Purpose: A model browser (a tab's, or the Models home's) reading the game, opening what is
//          picked here.
//-----------------------------------------------------------------------------
void CMainWindow::ConnectModelBrowser( CModelBrowser *pBrowser )
{
	pBrowser->SetDetailsReader( [ this ]( std::string_view szPath ) { return m_pFileSystem->Read( szPath ); }, [ this ]( std::string_view szPath ) {const auto *p=m_pFileSystem->Resolve(szPath);return p?ToQString(p->GetLocation()):QString{}; } );
	connect( pBrowser, &CModelBrowser::OpenMaterialRequested, this, &CMainWindow::OpenMaterialFile );
	connect( pBrowser, &CModelBrowser::ShowInGameBrowser, this, [ this ]( const QString &szPath ) {
		if ( auto *pSearch = findChild<QLineEdit *>( QStringLiteral( "gameFileSearch" ) ) )
			pSearch->clear();
		const auto index = m_pFilter->mapFromSource( m_pModel->IndexForPath( szPath.toStdString() ) );
		if ( index.isValid() )
		{
			m_pSides->setCurrentWidget( m_pGameBrowser );
			m_pTree->setCurrentIndex( index );
			m_pTree->scrollTo( index );
		}
	} );
	connect( pBrowser, &CModelBrowser::OpenModelRequested, this, &CMainWindow::OpenModelFile );
}

//-----------------------------------------------------------------------------
// Purpose: The mounted game's .mdl a model's other file belongs to; empty when it has none.
//-----------------------------------------------------------------------------
QString CMainWindow::GameModelForCompanion( const QString &szPath ) const
{
	return ModelForCompanion( szPath, [ this ]( const QString &szMdl ) {
		const std::string szGamePath = vt::vfs::NormalizePath( szMdl.toStdString() );
		return m_Game && m_pFileSystem->Resolve( szGamePath ) ? QString::fromStdString( szGamePath ) : QString{};
	} );
}

//-----------------------------------------------------------------------------
// Purpose: Resolves a studio model from the game or disk with its own companions taking priority.
//-----------------------------------------------------------------------------
CModelEditor *CMainWindow::OpenModelFile( const QString &szPath )
{
	const bool bDisk = QFileInfo( szPath ).isAbsolute();
	const QString szOrigin = bDisk ? QFileInfo( szPath ).absoluteFilePath() : QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) );
	for ( int i = 0; i < m_pTabs->count(); i++ )
		if ( auto *p = qobject_cast<CModelEditor *>( m_pTabs->widget( i ) ); p && p->GetOrigin() == szOrigin )
		{
			m_pTabs->setCurrentWidget( p );
			return p;
		}
	if ( !bDisk )
		return m_Game ? AddModelEditor( szOrigin, [ this ]( std::string_view szFile ) { return m_pFileSystem->Read( szFile ); }, szOrigin ) : nullptr;
	const fs::path file = ToPath( szOrigin );
	fs::path root;
	for ( fs::path dir = file.parent_path(); !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path() )
		if ( QString::fromStdString( vt::vfs::ToUtf8( dir.filename() ) ).compare( u"models", Qt::CaseInsensitive ) == 0 )
		{
			root = dir.parent_path();
			break;
		}
	const QString szGamePath = root.empty() ? QFileInfo( szOrigin ).fileName() : ToQString( file.lexically_relative( root ) );
	return AddModelEditor( szGamePath, [ this, file, root, szGamePath ]( std::string_view szFile ) -> std::optional<std::vector<std::byte>> {
		fs::path candidate;
		const std::string szNormalized=vt::vfs::NormalizePath(szFile);
		if(!root.empty())candidate=root/vt::vfs::FromUtf8(szNormalized);
		else if(szNormalized.find('/')==std::string::npos)candidate=file.parent_path()/vt::vfs::FromUtf8(szNormalized);
		if(!candidate.empty())if(auto bytes=ReadDiskFile(ToQString(vt::vfs::FindCaseInsensitive(candidate)))){const auto data=AsBytes(*bytes);return std::vector<std::byte>(data.begin(),data.end());}
		return m_Game?m_pFileSystem->Read(szFile):std::nullopt; }, szOrigin );
}

//-----------------------------------------------------------------------------
// Purpose: A map from disk (an absolute path) or from the game. Its materials, models and
//          game data come from the mounted game, if any.
//-----------------------------------------------------------------------------
CMapEditor *CMainWindow::OpenMapFile( const QString &szPath, bool bRecover )
{
	const bool bDisk = QFileInfo( szPath ).isAbsolute();
	const QString szOrigin = bDisk ? QFileInfo( szPath ).absoluteFilePath() : QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) );
	const bool bCompiled = szOrigin.endsWith( u".bsp", Qt::CaseInsensitive );
	// A compiled map read as stored is a tab of its own beside the recovered one, to compare.
	const bool bAsStored = bCompiled && !bRecover;
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pMap = qobject_cast<CMapEditor *>( m_pTabs->widget( i ) ); pMap && pMap->GetPath() == szOrigin && pMap->property( "vtAsStored" ).toBool() == bAsStored )
		{
			m_pTabs->setCurrentWidget( pMap );
			return pMap;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Opening the map…" ) );
	CMapDocument::Source_t source;
	source.m_szName = bAsStored ? tr( "%1 (as stored)" ).arg( QFileInfo( szOrigin ).fileName() ) : QFileInfo( szOrigin ).fileName();
	if ( bDisk )
	{
		const auto data = ReadDiskFile( szOrigin );
		if ( !data )
		{
			wait.Finish();
			QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( QDir::fromNativeSeparators( szOrigin ) ) );
			return nullptr;
		}
		source.m_Text.assign( data->begin(), data->end() );
		source.m_DiskPath = ToPath( szOrigin );
		// A manifest opens as a map of its submaps, each an instance (map/Manifest.h).
		if ( szOrigin.endsWith( u".vmm", Qt::CaseInsensitive ) )
		{
			std::vector<std::string> problems;
			const auto maps = vt::map::ReadManifest( std::string_view{ source.m_Text.data(), source.m_Text.size() }, source.m_DiskPath, &problems );
			if ( std::ranges::none_of( maps, []( const auto &map ) { return !map.m_Path.empty(); } ) )
			{
				wait.Finish();
				QMessageBox::warning( this, tr( "Cannot open" ), tr( "%1 names no submap that is there.\n%2" ).arg( QDir::fromNativeSeparators( szOrigin ), QString::fromStdString( problems.empty() ? std::string{} : problems.front() ) ) );
				return nullptr;
			}
			const std::string szComposed = vt::map::ManifestToVmf( maps, source.m_DiskPath );
			source.m_Text.assign( szComposed.begin(), szComposed.end() );
			for ( const std::string &szProblem : problems )
				statusBar()->showMessage( tr( "%1: %2" ).arg( QFileInfo( szOrigin ).fileName(), QString::fromStdString( szProblem ) ), 10000 );
		}
	}
	else
	{
		const auto bytes = m_Game ? m_pFileSystem->Read( szOrigin.toStdString() ) : std::nullopt;
		if ( !bytes )
		{
			wait.Finish();
			QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( szOrigin ) );
			return nullptr;
		}
		source.m_Text.assign( reinterpret_cast<const char *>( bytes->data() ), reinterpret_cast<const char *>( bytes->data() + bytes->size() ) );
	}
	source.m_Game = m_Game;
	// A compiled map is read back into a Hammer map's text (bsp/Decompile.h) and edited as one;
	// the files packed into it come before the game's, as they do when the game runs it.
	if ( bCompiled )
	{
		const QString szDisk = bDisk ? szOrigin : DiskPathForGame( szOrigin );
		vt::bsp::DecompileOptions_t options = szDisk.isEmpty() ? vt::bsp::DecompileOptions_t{} : vt::bsp::DecompileOptionsFor( ToPath( szDisk ) );
		options.m_szMapName = QFileInfo( szOrigin ).completeBaseName().toStdString();
		options.m_bUndoProtection = bRecover;
		options.m_bGuess = bRecover;
		vt::bsp::DecompileReport_t report;
		std::string szError;
		auto text = vt::bsp::DecompileToVmf( std::as_bytes( std::span( source.m_Text ) ), &report, &szError, options );
		if ( !text )
		{
			wait.Finish();
			QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1: %2." ).arg( QDir::fromNativeSeparators( szOrigin ), QString::fromStdString( szError ) ) );
			return nullptr;
		}
		source.m_Text.assign( text->begin(), text->end() );
		if ( source.m_Game && !szDisk.isEmpty() )
			source.m_Game->m_SearchPaths.insert( source.m_Game->m_SearchPaths.begin(), { { "game" }, ToPath( szDisk ).generic_string() } );
		QString szSummary = tr( "%1 read back: %L2 brushes, %L3 entities, %L4 displacements, %L5 static props, %L6 overlays" ).arg( source.m_szName ).arg( report.m_nSolids ).arg( report.m_nEntities ).arg( report.m_nDisplacements ).arg( report.m_nStaticProps ).arg( report.m_nOverlays );
		if ( !report.m_Recovered.empty() )
			szSummary += tr( "; %Ln things recovered (the \"Recovered by vomit-tools\" visgroup)", nullptr, static_cast<int>( report.m_Recovered.size() ) );
		for ( const std::string &szWarning : report.m_Warnings )
			szSummary += QStringLiteral( "; " ) + QString::fromStdString( szWarning );
		DebugLog() << szSummary;
		for ( const std::string &szRecovered : report.m_Recovered )
			DebugLog() << QStringLiteral( "%1: recovered: %2" ).arg( source.m_szName, QString::fromStdString( szRecovered ) );
		statusBar()->showMessage( szSummary, 15000 );
	}
	// Preferences > Maps can name the game data in place of the game's Hammer configuration.
	for ( const QString &szFgd : CPreferences::Instance().GetMapPreferences().m_Fgds )
	{
		source.m_Fgds.push_back( ToPath( szFgd ) );
	}
	auto *pEditor = new CMapEditor( szOrigin, !bDisk );
	pEditor->setProperty( "vtAsStored", bAsStored );
	AddMapTab( pEditor );
	wait.Finish();
	pEditor->Load( std::move( source ) );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: The map is the one Stripper would load the config for, beside it on disk, else the
//          mounted game's when it is a loose file.
//-----------------------------------------------------------------------------
CStripperEditor *CMainWindow::OpenStripperFile( const QString &szPath )
{
	const QString szDisk = QFileInfo( szPath ).isAbsolute() || QFileInfo( szPath ).isFile() ? szPath : DiskPathForGame( szPath );
	const bool bGame = szDisk.isEmpty();
	const fs::path config = bGame ? ToPath( szPath ) : ToPath( QFileInfo( szDisk ).absoluteFilePath() );
	const auto bytes = bGame ? m_pFileSystem->Read( szPath.toStdString() ) : std::nullopt;
	if ( bGame && !bytes )
		return nullptr;
	std::error_code ec;
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		if ( auto *pOpen = qobject_cast<CStripperEditor *>( m_pTabs->widget( i ) ); pOpen && pOpen->IsFromGame() == bGame && ( bGame ? pOpen->GetConfig() == config : fs::equivalent( pOpen->GetConfig(), config, ec ) ) )
		{
			m_pTabs->setCurrentWidget( pOpen );
			return pOpen;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the Stripper config…" ) );
	fs::path map;
	if ( const std::vector<fs::path> maps = vt::bsp::FindStripperMaps( config ); !maps.empty() )
		map = maps.front();
	else if ( m_Game )
		map = ToPath( DiskPathForGame( QStringLiteral( "maps/%1.bsp" ).arg( ToQString( config.stem() ) ) ) );
	auto *pEditor = new CStripperEditor( config, map );
	if ( bGame )
		pEditor->SetGameData( QString::fromUtf8( reinterpret_cast<const char *>( bytes->data() ), static_cast<qsizetype>( bytes->size() ) ) );
	connect( pEditor, &CStripperEditor::ModifiedChanged, this, [ this, pEditor ] {
		m_pTabs->setTabText( m_pTabs->indexOf( pEditor ), pEditor->GetTabTitle() );
		UpdateTitle();
	} );
	const int nIndex = m_pTabs->addTab( pEditor, pEditor->GetTabTitle() );
	m_pTabs->setTabToolTip( nIndex, ToQString( config ) );
	m_pTabs->setCurrentIndex( nIndex );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: A game file that is a loose file on disk is opened as that file, so it saves in
//          place; one in the game's archives is saved somewhere else the first time.
//-----------------------------------------------------------------------------
CScriptEditor *CMainWindow::OpenScriptFile( const QString &szPath )
{
	const QString szDisk = QFileInfo( szPath ).isAbsolute() ? QFileInfo( szPath ).absoluteFilePath() : DiskPathForGame( szPath );
	const bool bGame = szDisk.isEmpty();
	const QString szFile = bGame ? QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) ) : szDisk;
	std::error_code ec;
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		auto *pOpen = qobject_cast<CScriptEditor *>( m_pTabs->widget( i ) );
		if ( pOpen && !pOpen->IsUntitled() && pOpen->IsFromGame() == bGame && ( bGame ? pOpen->GetFile().compare( szFile, Qt::CaseInsensitive ) == 0 : fs::equivalent( ToPath( pOpen->GetFile() ), ToPath( szFile ), ec ) ) )
		{
			m_pTabs->setCurrentWidget( pOpen );
			return pOpen;
		}
	}
	QString szText;
	if ( bGame )
	{
		const auto bytes = m_pFileSystem->Read( szFile.toStdString() );
		if ( !bytes )
		{
			QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( szFile ) );
			return nullptr;
		}
		szText = QString::fromUtf8( reinterpret_cast<const char *>( bytes->data() ), static_cast<qsizetype>( bytes->size() ) );
	}
	else
	{
		const auto data = ReadDiskFile( szFile );
		if ( !data )
		{
			QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( QDir::toNativeSeparators( szFile ) ) );
			return nullptr;
		}
		szText = QString::fromUtf8( *data );
	}
	return AddScriptEditor( new CScriptEditor( szFile, bGame, szText ) );
}

//-----------------------------------------------------------------------------
// Purpose: VScript unless the name says otherwise.
//-----------------------------------------------------------------------------
CScriptEditor *CMainWindow::NewScript( const QString &szName )
{
	QString szFile = szName.isEmpty() ? QStringLiteral( "script.nut" ) : szName;
	if ( QFileInfo( szFile ).suffix().isEmpty() )
		szFile += QStringLiteral( ".nut" );
	return AddScriptEditor( new CScriptEditor( szFile, false, {} ) );
}

//-----------------------------------------------------------------------------
// Purpose: A Stripper config needs a file before its tab opens (the entity view edits one on
//          disk), so where to save it is asked first; it starts as comments showing each
//          section.
//-----------------------------------------------------------------------------
CStripperEditor *CMainWindow::NewStripper( const QString &szMap )
{
	QString szName = QFileInfo( szMap ).completeBaseName();
	if ( szName.isEmpty() )
		szName = QStringLiteral( "map" );
	const QString szFolder = m_Game ? QDir( ToQString( m_Game->m_GameDir ) ).filePath( QStringLiteral( "addons/stripper/maps" ) ) : QString{};
	const QString szStart = szFolder.isEmpty() ? LastFolderOr( szName + QStringLiteral( ".cfg" ) ) : QDir( szFolder ).filePath( szName + QStringLiteral( ".cfg" ) );
	const QString szFile = AskSaveFile( this, tr( "New Stripper Config" ), szStart, tr( "Stripper configs (*.cfg);;All files (*)" ) );
	if ( szFile.isEmpty() )
		return nullptr;
	const QString szText = QStringLiteral( "; Stripper:Source config for %1. Each section is a block of entities, as in the map's entity lump.\n"
										   ";\n"
										   "; filter: { \"classname\" \"weapon_awp\" }        removes every entity with these keys (/regex/ values match)\n"
										   "; add: { \"classname\" \"info_target\" \"targetname\" \"spot\" \"origin\" \"0 0 0\" }\n"
										   "; modify:\n"
										   "; {\n"
										   ";     match: { \"targetname\" \"door\" }\n"
										   ";     replace: { \"speed\" \"200\" }\n"
										   ";     delete: { \"OnOpen\" \"/.*/\" }\n"
										   ";     insert: { \"OnOpen\" \"relay,Trigger,,0,-1\" }\n"
										   "; }\n\n" )
							   .arg( szName );
	QDir().mkpath( QFileInfo( szFile ).absolutePath() );
	QSaveFile file( szFile );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( szText.toUtf8() ) < 0 || !file.commit() )
	{
		QMessageBox::critical( this, tr( "New Stripper Config" ), tr( "Could not write %1:\n%2" ).arg( QDir::toNativeSeparators( szFile ), file.errorString() ) );
		return nullptr;
	}
	return OpenStripperFile( szFile );
}

//-----------------------------------------------------------------------------
// Purpose: Its tab, whose title and tip follow the script's changes and name.
//-----------------------------------------------------------------------------
CScriptEditor *CMainWindow::AddScriptEditor( CScriptEditor *pEditor )
{
	connect( pEditor, &CScriptEditor::TitleChanged, this, [ this, pEditor ] {
		const int nIndex = m_pTabs->indexOf( pEditor );
		m_pTabs->setTabText( nIndex, pEditor->GetTabTitle() );
		m_pTabs->setTabToolTip( nIndex, QDir::toNativeSeparators( pEditor->GetFile() ) );
		UpdateTitle();
	} );
	const int nIndex = m_pTabs->addTab( pEditor, pEditor->GetTabTitle() );
	m_pTabs->setTabToolTip( nIndex, QDir::toNativeSeparators( pEditor->GetFile() ) );
	m_pTabs->setCurrentIndex( nIndex );
	pEditor->GetEdit()->setFocus();
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: A HUD layout in the HUD editor, the tab it already has if open. Its HUD's folder
//          (found above a layout on disk, or given) comes before the game for the scheme and
//          for everything the elements are drawn with.
//-----------------------------------------------------------------------------
CHudEditor *CMainWindow::OpenHudFile( const QString &szPath, const QString &szHudFolder )
{
	// A game file that is a loose file on disk (a HUD in custom/) is opened as that file: it
	// is saved in place, and its HUD's folder is found from where it is.
	if ( const QString szDisk = QFileInfo( szPath ).isAbsolute() ? QString{} : DiskPathForGame( szPath ); !szDisk.isEmpty() && QFileInfo( szDisk ).isFile() )
		return OpenHudFile( szDisk, szHudFolder );
	const QFileInfo info( szPath );
	const bool bDisk = info.isAbsolute();
	const QString szName = bDisk ? QDir::fromNativeSeparators( info.absoluteFilePath() ) : QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		auto *pOpen = qobject_cast<CHudEditor *>( m_pTabs->widget( i ) );
		if ( pOpen && pOpen->IsFromGame() != bDisk && pOpen->GetSessionEntry().section( u'\t', 2 ).compare( bDisk ? info.absoluteFilePath() : szName, Qt::CaseInsensitive ) == 0 )
		{
			m_pTabs->setCurrentWidget( pOpen );
			return pOpen;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the HUD layout…" ) );
	std::optional<std::string> text;
	if ( bDisk )
	{
		if ( const auto data = ReadDiskFile( info.absoluteFilePath() ) )
			text = data->toStdString();
	}
	else
	{
		text = m_pFileSystem->ReadText( szName.toStdString() );
	}
	if ( !text )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( szName ) );
		return nullptr;
	}
	auto *pEditor = new CHudEditor( szName, *text, bDisk ? ToPath( info.absoluteFilePath() ) : fs::path{}, !bDisk );
	// The HUD's folder: given, or the nearest one above the file that looks like a HUD's.
	QString szHud = szHudFolder;
	if ( szHud.isEmpty() && bDisk )
	{
		QDir above = info.absoluteDir();
		for ( int nUp = 0; nUp < 4 && szHud.isEmpty(); nUp++ )
		{
			if ( IsHudFolder( above.absolutePath() ) )
				szHud = above.absolutePath();
			else if ( !above.cdUp() )
				break;
		}
	}
	// The scheme: the HUD's own over the game's.
	std::optional<std::string> scheme;
	QString szSchemeSource;
	// The main menu is the game's own window, which reads SourceScheme.res; the HUD and the
	// panels over the game read ClientScheme.res.
	const QString szSchemeFile = pEditor->IsGameMenu() ? QStringLiteral( "resource/sourcescheme.res" ) : QStringLiteral( "resource/clientscheme.res" );
	if ( const QString szOwn = szHud.isEmpty() ? QString{} : FindInFolder( szHud, szSchemeFile ); !szOwn.isEmpty() )
	{
		if ( const auto data = ReadDiskFile( szOwn ) )
		{
			scheme = data->toStdString();
			szSchemeSource = QDir::fromNativeSeparators( szOwn );
		}
	}
	if ( !scheme && m_Game )
	{
		// The game's: the file it is on disk when it is one (another HUD in custom/), so Edit
		// Scheme opens that very file.
		scheme = m_pFileSystem->ReadText( szSchemeFile.toStdString() );
		const QString szDisk = DiskPathForGame( szSchemeFile );
		szSchemeSource = !szDisk.isEmpty() && QFileInfo( szDisk ).isFile() ? QDir::fromNativeSeparators( QFileInfo( szDisk ).absoluteFilePath() ) : szSchemeFile;
	}
	if ( scheme )
		pEditor->SetScheme( vt::hud::CScheme::FromDocument( vt::kv1::Parse( *scheme ).m_Document ), szSchemeSource );
	if ( m_Game || !szHud.isEmpty() )
	{
		pEditor->SetFiles( [ this, szHud ]( const std::string &szFile ) -> std::optional<std::vector<std::byte>> {
			if ( const QString szOwn = szHud.isEmpty() ? QString{} : FindInFolder( szHud, QString::fromStdString( szFile ) ); !szOwn.isEmpty() )
			{
				if ( const auto data = ReadDiskFile( szOwn ) )
				{
					const auto *pBytes = reinterpret_cast<const std::byte *>( data->constData() );
					return std::vector<std::byte>( pBytes, pBytes + data->size() );
				}
			}
			return m_Game ? m_pFileSystem->Read( szFile ) : std::nullopt;
		} );
	}
	connect( pEditor, &CHudEditor::EditSchemeRequested, this, [ this ]( const QString &szSource ) { OpenSchemeFile( szSource ); } );
	m_pUndoGroup->addStack( pEditor->GetUndoStack() );
	connect( pEditor, &CHudEditor::ModifiedChanged, this, [ this, pEditor ] {
		m_pTabs->setTabText( m_pTabs->indexOf( pEditor ), pEditor->GetTabTitle() );
		UpdateTitle();
	} );
	const int nIndex = m_pTabs->addTab( pEditor, pEditor->GetTabTitle() );
	m_pTabs->setTabToolTip( nIndex, szHud.isEmpty() || bDisk ? szName : tr( "%1, with the HUD in %2" ).arg( szName, QDir::fromNativeSeparators( szHud ) ) );
	m_pTabs->setCurrentIndex( nIndex );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: A HUD's folder, or a folder of them (custom/, or wherever a collection is kept):
//          with several inside, the one to open is asked for.
//-----------------------------------------------------------------------------
CHudEditor *CMainWindow::OpenHudFolder( const QString &szFolder )
{
	QString szHud = QDir( szFolder ).absolutePath();
	if ( !IsHudFolder( szHud ) )
	{
		// Picked a level off: the resource or scripts folder itself, or the folder above.
		QStringList inside;
		for ( const QFileInfo &folder : QDir( szHud ).entryInfoList( QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name ) )
		{
			if ( IsHudFolder( folder.absoluteFilePath() ) )
				inside.append( folder.fileName() );
		}
		if ( const QString szAbove = QFileInfo( szHud ).absolutePath(); inside.isEmpty() && IsHudFolder( szAbove ) )
		{
			szHud = szAbove;
		}
		else if ( inside.size() == 1 )
		{
			szHud += u'/' + inside.front();
		}
		else if ( inside.size() > 1 )
		{
			bool bOk = false;
			const QString szPicked = QInputDialog::getItem( this, tr( "Open HUD Folder" ), tr( "This folder holds several HUDs. Open:" ), inside, 0, false, &bOk );
			if ( !bOk )
				return nullptr;
			szHud += u'/' + szPicked;
		}
		else
		{
			QMessageBox::warning( this, tr( "Not a HUD folder" ), tr( "%1 has no scripts/HudLayout.res, resource/ClientScheme.res or resource/ui folder, and no folder in it has." ).arg( QDir::fromNativeSeparators( szHud ) ) );
			return nullptr;
		}
	}
	if ( const QString szLayout = FindInFolder( szHud, QStringLiteral( "scripts/hudlayout.res" ) ); !szLayout.isEmpty() )
		return OpenHudFile( szLayout );
	// A HUD that only restyles: the game's layout, drawn with the HUD's scheme and files.
	if ( !m_Game )
	{
		QMessageBox::warning( this, tr( "No layout" ), tr( "This HUD has no scripts/HudLayout.res of its own; open a game to see the game's with it." ) );
		return nullptr;
	}
	return OpenHudFile( QStringLiteral( "scripts/HudLayout.res" ), szHud );
}

//-----------------------------------------------------------------------------
// Purpose: A scheme in the scheme editor, the tab it already has if open. Each change goes to
//          the HUD editor tabs that draw with this file.
//-----------------------------------------------------------------------------
CSchemeEditor *CMainWindow::OpenSchemeFile( const QString &szPath )
{
	// The game's scheme is most often a custom HUD's own file: that file is what is edited.
	if ( const QString szDisk = QFileInfo( szPath ).isAbsolute() ? QString{} : DiskPathForGame( szPath ); !szDisk.isEmpty() && QFileInfo( szDisk ).isFile() )
		return OpenSchemeFile( szDisk );
	const QFileInfo info( szPath );
	const bool bDisk = info.isAbsolute();
	const QString szName = bDisk ? QDir::fromNativeSeparators( info.absoluteFilePath() ) : QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		auto *pOpen = qobject_cast<CSchemeEditor *>( m_pTabs->widget( i ) );
		if ( pOpen && pOpen->GetName().compare( szName, Qt::CaseInsensitive ) == 0 )
		{
			m_pTabs->setCurrentWidget( pOpen );
			return pOpen;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the scheme…" ) );
	std::optional<std::string> text;
	if ( bDisk )
	{
		if ( const auto data = ReadDiskFile( info.absoluteFilePath() ) )
			text = data->toStdString();
	}
	else if ( m_Game )
	{
		text = m_pFileSystem->ReadText( szName.toStdString() );
	}
	if ( !text )
	{
		wait.Finish();
		QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not read %1." ).arg( szName ) );
		return nullptr;
	}
	auto *pEditor = new CSchemeEditor( szName, *text, bDisk ? ToPath( info.absoluteFilePath() ) : fs::path{}, !bDisk );
	m_pUndoGroup->addStack( pEditor->GetUndoStack() );
	connect( pEditor, &CSchemeEditor::ModifiedChanged, this, [ this, pEditor ] {
		m_pTabs->setTabText( m_pTabs->indexOf( pEditor ), pEditor->GetTabTitle() );
		UpdateTitle();
	} );
	connect( pEditor, &CSchemeEditor::Changed, this, [ this, pEditor, szName ] {
		for ( int i = 0; i < m_pTabs->count(); i++ )
		{
			auto *pHud = qobject_cast<CHudEditor *>( m_pTabs->widget( i ) );
			if ( pHud && pHud->GetSchemeSource().compare( szName, Qt::CaseInsensitive ) == 0 )
				pHud->SetScheme( pEditor->GetScheme(), pHud->GetSchemeSource() );
		}
	} );
	const int nIndex = m_pTabs->addTab( pEditor, pEditor->GetTabTitle() );
	m_pTabs->setTabToolTip( nIndex, szName );
	m_pTabs->setCurrentIndex( nIndex );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: A demo in the demo viewer, the tab it already has if open. A game's demo is
//          nearly always a loose file in its folder: that file is mapped, not read whole (an
//          hour's demo is tens of megabytes, of which the viewer keeps little).
//-----------------------------------------------------------------------------
CDemoViewer *CMainWindow::OpenDemoFile( const QString &szPath )
{
	if ( const QString szDisk = QFileInfo( szPath ).isAbsolute() ? QString{} : DiskPathForGame( szPath ); !szDisk.isEmpty() && QFileInfo( szDisk ).isFile() )
		return OpenDemoFile( szDisk );
	const QFileInfo info( szPath );
	const bool bDisk = info.isAbsolute();
	const QString szName = bDisk ? QDir::fromNativeSeparators( info.absoluteFilePath() ) : QString::fromStdString( vt::vfs::NormalizePath( szPath.toStdString() ) );
	for ( int i = 0; i < m_pTabs->count(); i++ )
	{
		auto *pOpen = qobject_cast<CDemoViewer *>( m_pTabs->widget( i ) );
		if ( pOpen && pOpen->GetName().compare( szName, Qt::CaseInsensitive ) == 0 )
		{
			m_pTabs->setCurrentWidget( pOpen );
			return pOpen;
		}
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Reading the demo…" ) );
	std::optional<vt::demo::CDemo> demo;
	vt::demo::CPlayers players;
	std::shared_ptr<const vt::demo::CContents> pContents;
	std::string szError = "could not read the file";
	// The players and the rest are followed through the packets while the bytes are at hand
	// (about a second for an hour's demo).
	const auto read = [ & ]( std::span<const std::byte> bytes ) {
		vt::ProbeMemory( "demo: before" );
		demo = vt::demo::CDemo::Parse( bytes, &szError );
		vt::ProbeMemory( "demo: frames parsed" );
		if ( demo )
		{
			players = vt::demo::CPlayers::Read( *demo, bytes );
			vt::ProbeMemory( "demo: players read" );
			pContents = std::make_shared<const vt::demo::CContents>( vt::demo::CContents::Read( *demo, bytes ) );
			vt::ProbeMemory( "demo: contents read" );
		}
	};
	if ( bDisk )
	{
		QFile file( info.absoluteFilePath() );
		if ( file.open( QIODevice::ReadOnly ) )
		{
			if ( const uchar *pBytes = file.map( 0, file.size() ) )
				read( { reinterpret_cast<const std::byte *>( pBytes ), static_cast<std::size_t>( file.size() ) } );
			else if ( const QByteArray data = file.readAll(); !data.isEmpty() )
				read( AsBytes( data ) );
		}
	}
	else if ( m_Game )
	{
		if ( const auto bytes = m_pFileSystem->Read( szName.toStdString() ) )
			read( *bytes );
	}
	wait.Finish();
	if ( !demo )
	{
		QMessageBox::warning( this, tr( "Cannot open" ), tr( "Could not open %1: %2." ).arg( szName, QString::fromStdString( szError ) ) );
		return nullptr;
	}
	const QString szMap = QString::fromUtf8( demo->GetHeader().m_szMap );
	vt::ProbeMemory( "demo: file let go" );
	auto *pViewer = new CDemoViewer( szName, std::move( *demo ), bDisk ? ToPath( info.absoluteFilePath() ) : fs::path{}, !bDisk, std::move( players ), std::move( pContents ) );
	vt::ProbeMemory( "demo: viewer made" );
	const QString szDemoFolder = bDisk ? info.absolutePath() : QString{};
	LoadDemoMap( *pViewer, szMap, szDemoFolder );
	vt::ProbeMemory( "demo: map asked for" );
	connect( pViewer, &CDemoViewer::MapFileWanted, this, [ this, pViewer, szMap, szDemoFolder ] { ChooseDemoMap( *pViewer, szMap, szDemoFolder ); } );
	// The HUD and the language come from the mounted game.
	if ( m_Game )
		pViewer->SetGameFiles( [ this ]( const std::string &szFile ) { return m_pFileSystem->Read( szFile ); }, m_nAudio );
	vt::ProbeMemory( "demo: game files set" );
	const int nIndex = m_pTabs->addTab( pViewer, pViewer->GetTabTitle() );
	m_pTabs->setTabToolTip( nIndex, szName );
	m_pTabs->setCurrentIndex( nIndex );
	return pViewer;
}

//-----------------------------------------------------------------------------
// Purpose: The map a demo was recorded on, for its 3D view: the file the user picked for that
//          map (Map File…), then maps/<name>.bsp from each of the mounted game's search paths
//          (which have the maps a server sent, too), then beside the demo or in a maps folder
//          there. Of several, the one whose hash is the one the server sent (a map compiled
//          again is another map to the demo); else the first. A file just picked is shown
//          whatever the others are.
//-----------------------------------------------------------------------------
void CMainWindow::LoadDemoMap( CDemoViewer &viewer, const QString &szMap, const QString &szDemoFolder, const QString &szFile )
{
	if ( szMap.isEmpty() )
	{
		viewer.GetWorld().SetNoMap( tr( "The demo doesn't name its map." ) );
		return;
	}
	CWaitCursor wait( m_pEditorLoading, tr( "Finding the demo’s map…" ) );
	const QString szGamePath = QStringLiteral( "maps/%1.bsp" ).arg( szMap );
	struct Candidate_t
	{
		std::vector<std::byte> m_Bytes;
		QString m_szDisk; // empty for one inside an archive
		QString m_szWhere;
	};
	std::vector<Candidate_t> candidates;
	const auto addDisk = [ & ]( const QString &szPath ) {
		if ( szPath.isEmpty() || !QFileInfo( szPath ).isFile() )
			return;
		for ( const Candidate_t &candidate : candidates )
		{
			if ( !candidate.m_szDisk.isEmpty() && QFileInfo( candidate.m_szDisk ).canonicalFilePath() == QFileInfo( szPath ).canonicalFilePath() )
				return;
		}
		// Straight into the bytes kept: a big map is hundreds of megabytes.
		QFile file( szPath );
		if ( !file.open( QIODevice::ReadOnly ) )
			return;
		std::vector<std::byte> bytes( static_cast<std::size_t>( file.size() ) );
		if ( file.read( reinterpret_cast<char *>( bytes.data() ), file.size() ) == file.size() )
			candidates.push_back( { std::move( bytes ), szPath, QDir::fromNativeSeparators( szPath ) } );
	};
	if ( !szFile.isEmpty() )
	{
		addDisk( szFile );
		if ( candidates.empty() )
		{
			viewer.GetWorld().SetNoMap( tr( "%1 couldn't be read: the players are shown without their map." ).arg( QDir::fromNativeSeparators( szFile ) ) );
			return;
		}
	}
	else
	{
		addDisk( QSettings{}.value( DemoMapKey( szMap ) ).toString() );
	}
	if ( m_Game && szFile.isEmpty() )
	{
		const std::string szPath = szGamePath.toStdString();
		for ( const vt::vfs::MountRecord_t &record : m_pFileSystem->GetRecords() )
		{
			if ( !record.m_pMount || !record.m_pMount->Contains( szPath ) )
				continue;
			if ( const auto disk = record.m_pMount->DiskPath( szPath ) )
				addDisk( ToQString( *disk ) );
			else if ( auto bytes = record.m_pMount->Read( szPath ) )
				candidates.push_back( { std::move( *bytes ), {}, ToQString( record.m_pMount->GetLocation() ) } );
		}
	}
	if ( !szDemoFolder.isEmpty() && szFile.isEmpty() )
	{
		for ( const QString &szTry : { szDemoFolder + QStringLiteral( "/maps/%1.bsp" ).arg( szMap ), szDemoFolder + QStringLiteral( "/download/maps/%1.bsp" ).arg( szMap ), szDemoFolder + QStringLiteral( "/%1.bsp" ).arg( szMap ) } )
			addDisk( szTry );
	}
	if ( candidates.empty() )
	{
		viewer.GetWorld().SetNoMap( m_Game ? tr( "%1 isn't among the game's files: the players are shown without their map. Map File… shows them on a .bsp you choose." ).arg( szGamePath )
										   : tr( "No game is mounted to read %1 from: the players are shown without their map. Map File… shows them on a .bsp you choose." ).arg( szGamePath ) );
		return;
	}
	std::size_t nPick = 0;
	const vt::demo::CContents *pContents = viewer.GetContents();
	const auto &info = pContents ? pContents->GetServerInfo() : std::nullopt;
	if ( info && info->m_MapHash != std::array<std::uint8_t, 16>{} && szFile.isEmpty() )
	{
		std::optional<std::size_t> match;
		for ( std::size_t i = 0; i < candidates.size() && !match; i++ )
		{
			if ( vt::bsp::MapHash( candidates[ i ].m_Bytes ) == info->m_MapHash )
				match = i;
		}
		if ( match )
		{
			nPick = *match;
		}
		else
		{
			viewer.AddWarning( tr( "None of the copies of %1 found (%2) is the one the demo was recorded on: the first is shown, and may not match what the players stood on." ).arg( szGamePath, QStringList( [ & ] { QStringList where; for ( const Candidate_t &c : candidates ) where << c.m_szWhere; return where; }() ).join( QStringLiteral( "; " ) ) ) );
		}
		if ( candidates.size() > 1 && match )
			qDebug( "demo map: %s from %s (its hash is the demo's)", qPrintable( szGamePath ), qPrintable( candidates[ nPick ].m_szWhere ) );
	}
	Candidate_t &picked = candidates[ nPick ];
	viewer.GetWorld().LoadCompiledMap( std::move( picked.m_Bytes ), m_Game, szMap + QStringLiteral( ".bsp" ), picked.m_szDisk.isEmpty() ? fs::path{} : ToPath( picked.m_szDisk ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::ChooseDemoMap( CDemoViewer &viewer, const QString &szMap, const QString &szDemoFolder )
{
	const QString szKept = QSettings{}.value( DemoMapKey( szMap ) ).toString();
	const QString szFile = AskOpenFile( this, tr( "Map for %1" ).arg( viewer.GetTabTitle() ), szKept.isEmpty() ? LastFolderOr( szDemoFolder ) : szKept, tr( "Compiled maps (*.bsp);;All files (*)" ) );
	if ( szFile.isEmpty() )
		return;
	QSettings{}.setValue( DemoMapKey( szMap ), szFile );
	viewer.ClearWarnings();
	LoadDemoMap( viewer, szMap, szDemoFolder, szFile );
}

//-----------------------------------------------------------------------------
// Purpose: File > New > Map: a map with nothing in it yet, for the mounted game, in a tab of its
//          own; saving it asks where it goes.
//-----------------------------------------------------------------------------
CMapEditor *CMainWindow::NewMap( const QString &szName )
{
	CMapDocument::Source_t source;
	const std::string szText = vt::map::NewVmf();
	source.m_Text.assign( szText.begin(), szText.end() );
	source.m_Game = m_Game;
	for ( const QString &szFgd : CPreferences::Instance().GetMapPreferences().m_Fgds )
	{
		source.m_Fgds.push_back( ToPath( szFgd ) );
	}
	auto *pEditor = new CMapEditor( QString{}, false );
	if ( !szName.isEmpty() )
		pEditor->SetUnsavedName( szName.endsWith( u".vmf", Qt::CaseInsensitive ) ? szName : szName + QStringLiteral( ".vmf" ) );
	source.m_szName = pEditor->GetTabTitle();
	AddMapTab( pEditor );
	pEditor->Load( std::move( source ) );
	return pEditor;
}

//-----------------------------------------------------------------------------
// Purpose: Each opens as a new map, modified, that takes the autosave over (it is removed once
//          the map is saved or closed).
//-----------------------------------------------------------------------------
void CMainWindow::OfferNewMapAutosaves()
{
	const std::vector<OrphanAutosave_t> orphans = OrphanNewMapAutosaves();
	if ( orphans.empty() )
	{
		return;
	}
	QMessageBox box( QMessageBox::Question, tr( "Recover Maps" ), tr( "%n new map(s) weren't saved before vomit-tools last closed. Open their autosaves?", nullptr, static_cast<int>( orphans.size() ) ), QMessageBox::NoButton, this );
	QStringList details;
	for ( const OrphanAutosave_t &orphan : orphans )
	{
		details << QStringLiteral( "%1 (%2)" ).arg( QDir::fromNativeSeparators( orphan.m_szPath ), QLocale{}.toString( orphan.m_Modified, QLocale::ShortFormat ) );
	}
	box.setDetailedText( details.join( QLatin1Char( '\n' ) ) );
	QPushButton *pOpen = box.addButton( tr( "Open" ), QMessageBox::AcceptRole );
	QPushButton *pDelete = box.addButton( tr( "Delete" ), QMessageBox::DestructiveRole );
	box.addButton( tr( "Later" ), QMessageBox::RejectRole );
	box.setDefaultButton( pOpen );
	box.exec();
	for ( const OrphanAutosave_t &orphan : orphans )
	{
		if ( box.clickedButton() == pDelete )
		{
			QFile::remove( orphan.m_szPath );
			continue;
		}
		if ( box.clickedButton() != pOpen )
		{
			continue;
		}
		const auto data = ReadDiskFile( orphan.m_szPath );
		if ( !data )
		{
			continue;
		}
		CMapDocument::Source_t source;
		source.m_Text.assign( data->begin(), data->end() );
		source.m_bRecovered = true;
		source.m_Game = m_Game;
		for ( const QString &szFgd : CPreferences::Instance().GetMapPreferences().m_Fgds )
		{
			source.m_Fgds.push_back( ToPath( szFgd ) );
		}
		auto *pEditor = new CMapEditor( QString{}, false );
		pEditor->AdoptAutosave( orphan.m_szPath );
		source.m_szName = pEditor->GetTabTitle();
		AddMapTab( pEditor );
		pEditor->Load( std::move( source ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapEditor *CMainWindow::GetCurrentMap() const
{
	return qobject_cast<CMapEditor *>( m_pTabs->currentWidget() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMainWindow::UpdateMapMenu()
{
	const bool bMap = GetCurrentMap() != nullptr;
	if ( m_pMapMenu )
	{
		m_pMapMenu->menuAction()->setVisible( bMap );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A map tab added and shown, its messages, undo and title joined to the window's.
//-----------------------------------------------------------------------------
void CMainWindow::AddMapTab( CMapEditor *pEditor )
{
	pEditor->SetAudioOutput( m_nAudio );
	connect( pEditor, &CMapEditor::OpenModelMaterialRequested, this, &CMainWindow::OpenMaterialFile );
	if ( !m_MapSideState.isEmpty() )
		pEditor->SetSideState( m_MapSideState );
	connect( pEditor, &CMapEditor::SideStateChanged, this, [ this, pEditor ] {
		m_MapSideState = pEditor->GetSideState();
		for ( CMapEditor *pOther : findChildren<CMapEditor *>() )
			if ( pOther != pEditor )
				pOther->SetSideState( m_MapSideState );
	} );
	connect( pEditor, &CMapEditor::OpenInstanceRequested, this, [ this ]( const QString &szPath ) { OpenMapFile( szPath ); } );
	connect( pEditor, &CMapEditor::OpenAssetRequested, this, &CMainWindow::OpenMapAsset );
	connect( &pEditor->GetDocument(), &CMapDocument::Saved, this, [ this ]( const QString &szPath ) {
		AddRecent( szPath, true );
		for ( int n = 0; n < m_pTabs->count(); ++n )
			if ( auto *pMap = qobject_cast<CMapEditor *>( m_pTabs->widget( n ) ) )
				pMap->GetDocument().RefreshInstancesUsing( std::filesystem::path{ szPath.toStdString() } );
	} );
	connect( pEditor, &CMapEditor::StatusMessage, this, [ this ]( const QString &szText ) { statusBar()->showMessage( szText, 8000 ); } );
	m_pUndoGroup->addStack( pEditor->GetUndoStack() );
	connect( pEditor, &CMapEditor::TitleChanged, this, [ this, pEditor ] {
		const int nTab = m_pTabs->indexOf( pEditor );
		m_pTabs->setTabText( nTab, pEditor->GetTabTitle() );
		m_pTabs->setTabToolTip( nTab, pEditor->IsFromGame() ? pEditor->GetPath() : QDir::fromNativeSeparators( pEditor->GetPath() ) );
		UpdateTitle();
		SaveSession();
	} );
	const int nIndex = m_pTabs->addTab( pEditor, pEditor->GetTabTitle() );
	m_pTabs->setTabToolTip( nIndex, pEditor->IsFromGame() ? pEditor->GetPath() : QDir::fromNativeSeparators( pEditor->GetPath() ) );
	m_pTabs->setCurrentIndex( nIndex );
}
