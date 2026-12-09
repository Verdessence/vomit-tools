//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapDocument.h.
//
//===========================================================================//
#include "MapDocument.h"
#include "Preferences.h"
#include "map/InstanceEdit.h"

#include "map/Cordon.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <utility>
#include <unordered_map>

#include <QFile>
#include <QTimer>
#include <QSaveFile>
#include <QUndoStack>
#include <QElapsedTimer>

#include "kv1/Kv1.h"
#include "map/GameConfig.h"
#include "map/Vmf.h"
#include "map/Write.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose: Whether sorted contains n.
//-----------------------------------------------------------------------------
bool Contains( const std::vector<std::uint32_t> &sorted, std::uint32_t n )
{
	return std::ranges::binary_search( sorted, n );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void SortUnique( std::vector<std::uint32_t> &objects )
{
	std::ranges::sort( objects );
	objects.erase( std::unique( objects.begin(), objects.end() ), objects.end() );
}

// One edit on the undo stack: the objects as the edit makes them, and as they were.
class CMapEditCommand : public QUndoCommand
{
public:
	CMapEditCommand( CMapDocument &document, vt::map::MapEdit_t forward, vt::map::MapEdit_t back, std::vector<std::uint32_t> selectionBefore, std::optional<std::vector<std::uint32_t>> selectionAfter, const QString &szName, bool bDisplacements = false, std::shared_ptr<const vt::map::CScene> pPrepared = {} )
		: QUndoCommand( szName ),
		  m_Document( document ),
		  m_Forward( std::move( forward ) ),
		  m_Back( std::move( back ) ),
		  m_SelectionBefore( std::move( selectionBefore ) ),
		  m_SelectionAfter( std::move( selectionAfter ) ),
		  m_bDisplacements( bDisplacements ),
		  m_pPrepared( std::move( pPrepared ) )
	{
	}

	void redo() override
	{
		emit m_Document.AboutToEdit();
		m_Document.ApplyEditNow( m_Forward, m_bDisplacements, std::move( m_pPrepared ) );
		if ( m_SelectionAfter )
		{
			m_Document.SetSelection( *m_SelectionAfter );
		}
	}

	void undo() override
	{
		emit m_Document.AboutToEdit();
		m_Document.ApplyEditNow( m_Back, m_bDisplacements );
		m_Document.SetSelection( m_SelectionBefore );
	}

	//-----------------------------------------------------------------------------
	// Purpose: Keep the largest generated slot set bounded while replacing a repeatable command.
	//-----------------------------------------------------------------------------
	void Replace( vt::map::MapEdit_t forward, const vt::map::CScene &base, const std::vector<std::uint32_t> &selectionBefore, const QString &szName )
	{
		std::map<std::uint32_t, vt::map::Solid_t> solids;
		for ( auto &[ n, solid ] : forward.m_Solids )
			solids[ n ] = std::move( solid );
		for ( const auto &[ n, solid ] : m_Forward.m_Solids )
			if ( n >= base.m_Map.m_Solids.size() && !solids.contains( n ) )
			{
				auto removed = solid;
				removed.m_bDeleted = true;
				removed.m_bChanged = true;
				solids[ n ] = std::move( removed );
			}
		forward.m_Solids.clear();
		for ( auto &[ n, solid ] : solids )
			forward.m_Solids.emplace_back( n, std::move( solid ) );
		std::map<std::uint32_t, vt::map::Entity_t> entities;
		for ( auto &[ n, entity ] : forward.m_Entities )
			entities[ n ] = std::move( entity );
		for ( const auto &[ n, entity ] : m_Forward.m_Entities )
			if ( n >= base.m_Map.m_Entities.size() && !entities.contains( n ) )
			{
				auto removed = entity;
				removed.m_bDeleted = true;
				entities[ n ] = std::move( removed );
			}
		forward.m_Entities.clear();
		for ( auto &[ n, entity ] : entities )
			forward.m_Entities.emplace_back( n, std::move( entity ) );
		m_Back = vt::map::InverseOf( base, forward );
		m_Forward = std::move( forward );
		m_SelectionBefore = selectionBefore;
		m_SelectionAfter.reset();
		m_bDisplacements = false;
		auto prepared = vt::map::ApplyEdit( base, m_Forward );
		prepared->m_nRevision = m_Document.GetScene()->m_nRevision + 1;
		m_pPrepared = std::move( prepared );
		setText( szName );
		redo();
	}
	//-----------------------------------------------------------------------------
	// Purpose: Record a selection discovered from generated side IDs after the scene is built.
	//-----------------------------------------------------------------------------
	void SetSelectionAfter( std::vector<std::uint32_t> objects ) { m_SelectionAfter = std::move( objects ); }

private:
	CMapDocument &m_Document;
	vt::map::MapEdit_t m_Forward;
	vt::map::MapEdit_t m_Back;
	std::vector<std::uint32_t> m_SelectionBefore;
	std::optional<std::vector<std::uint32_t>> m_SelectionAfter;
	bool m_bDisplacements = false;
	std::shared_ptr<const vt::map::CScene> m_pPrepared;
};

} // namespace

//-----------------------------------------------------------------------------
// Purpose: gameinfo.txt's InstancePath, under the game's folder, when it has one.
//-----------------------------------------------------------------------------
std::optional<std::filesystem::path> GameInstancePath( const vt::vfs::CGameInfo &game )
{
	std::ifstream file( game.m_File, std::ios::binary );
	const std::string szText( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
	const vt::kv1::CParseResult result = vt::kv1::Parse( szText );
	const vt::kv1::CNode *pGameInfo = result.m_Document.Find( "GameInfo" );
	const vt::kv1::CNode *pPath = pGameInfo ? pGameInfo->Find( "InstancePath" ) : nullptr;
	if ( !pPath || pPath->GetValue().empty() )
	{
		return std::nullopt;
	}
	return game.m_GameDir / std::filesystem::path{ pPath->GetValue() };
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapDocument::CMapDocument( QObject *pParent )
	: QObject( pParent ),
	  m_pUndo( new QUndoStack( this ) )
{
	connect( m_pUndo, &QUndoStack::cleanChanged, this, [ this ]( bool bClean ) { emit ModifiedChanged( !bClean ); } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapDocument::IsModified() const
{
	return m_bRecovered || !m_pUndo->isClean();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::Edit( vt::map::MapEdit_t edit, const QString &szName, std::optional<std::vector<std::uint32_t>> selectAfter )
{
	if ( !m_pScene || edit.IsEmpty() || m_bReadOnly )
	{
		return;
	}
	emit AboutToEdit();
	vt::map::MapEdit_t back = vt::map::InverseOf( *m_pScene, edit );
	m_pUndo->push( new CMapEditCommand( *this, std::move( edit ), std::move( back ), m_Selection, std::move( selectAfter ), szName ) );
}

//-----------------------------------------------------------------------------
// Purpose: Change the last operation's parameters without adding commands or cumulative copy slots.
//-----------------------------------------------------------------------------
bool CMapDocument::ReplaceLastEdit( vt::map::MapEdit_t edit, const QString &szName, std::shared_ptr<const vt::map::CScene> pBase, const std::vector<std::uint32_t> &selectionBefore )
{
	if ( !m_pScene || !pBase || edit.IsEmpty() || m_bReadOnly || m_pUndo->index() != m_pUndo->count() || m_pUndo->index() < 1 )
		return false;
	auto *pCommand = dynamic_cast<CMapEditCommand *>( const_cast<QUndoCommand *>( m_pUndo->command( m_pUndo->index() - 1 ) ) );
	if ( !pCommand )
		return false;
	if ( m_pUndo->isClean() )
		m_pUndo->resetClean();
	emit AboutToEdit();
	pCommand->Replace( std::move( edit ), *pBase, selectionBefore, szName );
	return true;
}
//-----------------------------------------------------------------------------
// Purpose: Keep generated selections identical when a modeling operation is redone.
//-----------------------------------------------------------------------------
void CMapDocument::SetLastEditSelection( std::vector<std::uint32_t> objects )
{
	if ( m_pUndo->index() > 0 )
		if ( auto *pCommand = dynamic_cast<CMapEditCommand *>( const_cast<QUndoCommand *>( m_pUndo->command( m_pUndo->index() - 1 ) ) ) )
			pCommand->SetSelectionAfter( objects );
	SetSelection( std::move( objects ) );
}

//-----------------------------------------------------------------------------
// Purpose: The new snapshot, and the views' state for the objects it adds (shown, as new
//          objects are) or deletes (no longer selected).
//-----------------------------------------------------------------------------
void CMapDocument::ApplyEditNow( const vt::map::MapEdit_t &edit, bool bDisplacements, std::shared_ptr<const vt::map::CScene> pPrepared )
{
	if ( m_pScene && edit.IsCameraEdit() )
	{
		m_pScene = pPrepared ? std::move( pPrepared ) : vt::map::ApplyEdit( *m_pScene, edit );
		emit CamerasChanged();
		return;
	}
	if ( !m_pScene )
	{
		return;
	}
	std::shared_ptr<const vt::map::CScene> pScene = pPrepared ? std::move( pPrepared ) : vt::map::ApplyEdit( *m_pScene, edit, bDisplacements );
	const std::uint32_t nObjects = pScene->GetObjectCount();
	for ( std::uint32_t n = static_cast<std::uint32_t>( m_UserShown.size() ); n < nObjects; n++ )
	{
		const vt::map::EditorInfo_t &editor = pScene->GetObjectEditor( n );
		m_UserShown.push_back( editor.m_bVisgroupShown ? 1 : 0 );
		m_AutoShown.push_back( editor.m_bAutoShown ? 1 : 0 );
		m_QuickHidden.push_back( 0 );
	}
	// An edit that hides or shows objects in their visgroups' notes (as saved: a Stripper
	// import's filtered entities, and its undo) is what the views show.
	for ( const std::uint32_t n : pScene->m_Changed )
	{
		if ( n < m_pScene->GetObjectCount() && n < m_UserShown.size() )
		{
			const bool bShown = pScene->GetObjectEditor( n ).m_bVisgroupShown;
			if ( bShown != m_pScene->GetObjectEditor( n ).m_bVisgroupShown )
				m_UserShown[ n ] = bShown ? 1 : 0;
		}
	}
	m_pScene = std::move( pScene );
	UpdateCordonHidden();
	std::erase_if( m_Selection, [ this ]( std::uint32_t n ) { return m_pScene->IsDeleted( n ); } );
	m_nStateGeneration++;
	m_EditListenerCosts.clear();
	emit SceneEdited( m_pScene->m_Changed );
	emit SelectionChanged();
}

//-----------------------------------------------------------------------------
// Purpose: Keep each committed edit listener's main-thread cost for the O overlay and log.
//-----------------------------------------------------------------------------
void CMapDocument::MeasureEditListener( const QString &szName, const std::function<void()> &pfnListen )
{
	QElapsedTimer timer;
	timer.start();
	pfnListen();
	m_EditListenerCosts << QStringLiteral( "%1: %2 ms" ).arg( szName ).arg( timer.nsecsElapsed() / 1e6, 0, 'f', 2 );
}

//-----------------------------------------------------------------------------
// Purpose: Fix the background's exclusions for the whole stroke, before any sample changes.
//-----------------------------------------------------------------------------
void CMapDocument::BeginDisplacementPreview( std::vector<std::uint32_t> objects )
{
	if ( !m_pScene || m_pPreviewBase || m_bReadOnly )
		return;
	m_pPreviewBase = m_pScene;
	m_pDisplacementBase = m_pScene;
	SortUnique( objects );
	m_PreviewObjects = std::move( objects );
	m_nPreviewState = ++m_nStateGeneration;
	emit ScenePreviewed( m_PreviewObjects );
}

//-----------------------------------------------------------------------------
// Purpose: Adopt camera metadata without briefly restoring the old active viewpoint on commit.
//-----------------------------------------------------------------------------
void CMapDocument::CommitCameraPreview( vt::map::MapEdit_t edit, const QString &szName )
{
	if ( !m_bCamerasPreview || !m_pPreviewBase || !edit.IsCameraEdit() || m_bReadOnly )
		return;
	auto back = vt::map::InverseOf( *m_pPreviewBase, edit );
	auto pPrepared = m_pScene;
	m_pScene = std::move( m_pPreviewBase );
	m_bCamerasPreview = false;
	m_pUndo->push( new CMapEditCommand( *this, std::move( edit ), std::move( back ), m_Selection, std::nullopt, szName, false, std::move( pPrepared ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: Put the last preview on the undo stack without rebuilding or briefly restoring the
//          base scene. Undo and redo replace only these solids' independent meshes.
//-----------------------------------------------------------------------------
void CMapDocument::CommitDisplacementPreview( vt::map::MapEdit_t edit, const QString &szName )
{
	if ( !m_pPreviewBase || edit.IsEmpty() || m_bReadOnly )
	{
		EndPreview();
		return;
	}
	auto back = vt::map::InverseOf( *m_pPreviewBase, edit );
	auto pPrepared = m_pScene;
	m_pScene = std::move( m_pPreviewBase );
	m_pDisplacementBase.reset();
	m_pUndo->push( new CMapEditCommand( *this, std::move( edit ), std::move( back ), m_Selection, std::nullopt, szName, true, std::move( pPrepared ) ) );
	m_PreviewObjects.clear();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::Preview( const vt::map::MapEdit_t &edit, bool bDisplacements )
{
	if ( !m_pScene || m_bReadOnly )
	{
		return;
	}
	if ( bDisplacements && !m_pPreviewBase )
	{
		std::vector<std::uint32_t> objects;
		for ( const auto &[ nSolid, solid ] : edit.m_Solids )
			objects.push_back( m_pScene->SolidObject( nSolid ) );
		BeginDisplacementPreview( std::move( objects ) );
	}
	else if ( !m_pPreviewBase )
		m_pPreviewBase = m_pScene;
	// Moving, turning or scaling what is already there (a drag, the gizmo, G/R/E) changes no
	// owners, materials or groups, so it previews like a stroke: each solid in a mesh of its own,
	// the rest of the map left as drawn. The commit after it is an ordinary edit.
	const auto &base = *m_pPreviewBase;
	const bool bExistingSolids = std::ranges::all_of( edit.m_Solids, [ & ]( const auto &entry ) {
		if ( entry.first >= base.m_Map.m_Solids.size() || base.m_Map.m_Solids[ entry.first ].m_bDeleted || entry.second.m_bDeleted || entry.second.m_nEntity != base.m_Map.m_Solids[ entry.first ].m_nEntity )
			return false;
		return std::ranges::none_of( entry.second.m_Sides, []( const vt::map::Side_t &side ) { return side.m_nMaterial == vt::map::NEW_MATERIAL; } );
	} );
	const bool bExistingObjects = !bDisplacements && ( !edit.m_Solids.empty() || !edit.m_Entities.empty() ) && bExistingSolids && !edit.m_World && edit.m_Groups.empty() && edit.m_RemovedGroups.empty() && !edit.m_Cordons && !edit.m_Splines && !edit.m_Terrains &&
		std::ranges::all_of( edit.m_Entities, [ & ]( const auto &entry ) { return entry.first < base.m_Entities.size() && !entry.second.m_bDeleted; } );
	// A copy preview introduces object IDs and placements. Keep the ordinary edit path for the
	// rest of that gesture so dropping Shift also removes its temporary resources.
	if ( !bDisplacements && !edit.IsCameraEdit() && !bExistingObjects )
		m_bEntityPreviewDisabled = true;
	const bool bEntityPreview = bExistingObjects && !m_bEntityPreviewDisabled;
	std::vector<std::uint32_t> objects;
	if ( bEntityPreview )
	{
		for ( const auto &[ nEntity, entity ] : edit.m_Entities )
			objects.push_back( base.EntityObject( nEntity ) );
		for ( const auto &[ nSolid, solid ] : edit.m_Solids )
			objects.push_back( base.SolidObject( nSolid ) );
		SortUnique( objects );
	}
	if ( bEntityPreview != m_bEntityPreview || ( bEntityPreview && objects != m_PreviewObjects ) )
	{
		m_bEntityPreview = bEntityPreview;
		m_PreviewObjects = std::move( objects );
		m_nPreviewState = ++m_nStateGeneration;
	}
	if ( edit.IsCameraEdit() )
	{
		m_bCamerasPreview = true;
		m_pScene = vt::map::ApplyEdit( *m_pPreviewBase, edit );
		emit CamerasChanged();
		return;
	}
	QElapsedTimer timer;
	timer.start();
	if ( m_bEntityPreview )
	{
		m_pScene = vt::map::ApplyEdit( *m_pPreviewBase, edit, !edit.m_Solids.empty(), true );
		m_flPreviewMs = timer.nsecsElapsed() / 1e6;
		timer.restart();
		emit ScenePreviewed( m_pScene->m_Changed );
		m_flPreviewNotifyMs = timer.nsecsElapsed() / 1e6;
	}
	else if ( bDisplacements )
	{
		const auto nOldMeshes = m_pScene->m_SolidMeshes.size();
		m_pScene = vt::map::ApplyEdit( *m_pDisplacementBase, edit, true );
		if ( m_pScene->m_SolidMeshes.size() != nOldMeshes )
			++m_nStateGeneration;
		m_flPreviewMs = timer.nsecsElapsed() / 1e6;
		timer.restart();
		emit ScenePreviewed( m_pScene->m_Changed );
		m_flPreviewNotifyMs = timer.nsecsElapsed() / 1e6;
	}
	else
	{
		const std::uint32_t nPreviousObjects = m_pScene->GetObjectCount();
		m_pScene = m_pPreviewBase;
		ApplyEditNow( edit );
		std::vector<std::uint32_t> removed;
		for ( std::uint32_t n = m_pScene->GetObjectCount(); n < nPreviousObjects; ++n )
			removed.push_back( n );
		if ( !removed.empty() )
			emit SceneEdited( removed );
		m_flPreviewMs = timer.nsecsElapsed() / 1e6;
	}
}

//-----------------------------------------------------------------------------
// Purpose: The objects the preview changed are drawn again as they were.
//-----------------------------------------------------------------------------
void CMapDocument::EndPreview()
{
	if ( !m_pPreviewBase )
	{
		return;
	}
	const std::vector<std::uint32_t> changed = ( m_pDisplacementBase || m_bEntityPreview ) ? m_PreviewObjects : m_pScene->m_Changed;
	const bool bDisplacements = m_pDisplacementBase != nullptr || m_bEntityPreview;
	m_bEntityPreview = false;
	m_bEntityPreviewDisabled = false;
	m_pDisplacementBase.reset();
	m_PreviewObjects.clear();
	m_pScene = std::move( m_pPreviewBase );
	if ( m_bCamerasPreview )
	{
		m_bCamerasPreview = false;
		emit CamerasChanged();
		return;
	}
	if ( bDisplacements )
	{
		m_nStateGeneration++;
		emit ScenePreviewed( changed );
		return;
	}
	UpdateCordonHidden();
	m_nStateGeneration++;
	emit SceneEdited( changed );
}

//-----------------------------------------------------------------------------
// Purpose: Through a temporary file, so a failed write leaves the map as it was. The 3D view's
//          camera takes the active camera's place (or becomes the first one), so the map opens
//          again looking where it was left, as Hammer's do.
//-----------------------------------------------------------------------------
bool CMapDocument::Save( const std::filesystem::path &path, QString *pError, const std::optional<vt::map::Camera_t> &view )
{
	if ( !m_pScene )
	{
		return false;
	}
	auto pScene = std::make_shared<vt::map::CScene>( *m_pScene );
	if ( view )
	{
		auto &map = pScene->m_Map;
		const int nActive = map.m_nActiveCamera;
		if ( nActive >= 0 && static_cast<std::size_t>( nActive ) < map.m_Cameras.size() )
		{
			if ( map.m_Cameras[ nActive ] != *view )
			{
				map.m_Cameras[ nActive ] = *view;
				map.m_bCamerasChanged = true;
			}
		}
		else
		{
			map.m_Cameras.push_back( *view );
			map.m_nActiveCamera = static_cast<int>( map.m_Cameras.size() ) - 1;
			map.m_bCamerasChanged = true;
		}
	}
	const std::string szText = vt::map::WriteVmf( pScene->m_Map );
	const QString szPath = QString::fromStdString( path.string() );
	if ( QFile::exists( szPath ) )
	{
		// Hammer's backup of the map as it was before this save.
		std::filesystem::path backup = path;
		backup.replace_extension( ".vmx" );
		const QString szBackup = QString::fromStdString( backup.string() );
		QFile::remove( szBackup );
		QFile::copy( szPath, szBackup );
	}
	QSaveFile file( szPath );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( szText.data(), static_cast<qint64>( szText.size() ) ) != static_cast<qint64>( szText.size() ) || !file.commit() )
	{
		if ( pError )
		{
			*pError = file.errorString();
		}
		return false;
	}
	pScene->m_InstanceOptions.m_MapFile = path;
	m_pScene = std::move( pScene );
	m_pUndo->setClean();
	if ( std::exchange( m_bRecovered, false ) )
	{
		emit ModifiedChanged( false );
	}
	emit Saved( szPath );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: A source tab's save refreshes every parent containing that file, including nesting,
//          without touching the parent's undo history or discarding an in-progress drag.
//-----------------------------------------------------------------------------
void CMapDocument::RefreshInstancesUsing( const std::filesystem::path &path )
{
	if ( !m_pScene )
		return;
	if ( IsPreviewing() )
	{
		QTimer::singleShot( 50, this, [ this, path ] { RefreshInstancesUsing( path ); } );
		return;
	}
	std::error_code error;
	const auto saved = std::filesystem::weakly_canonical( path, error );
	if ( error )
		return;
	bool bUses = false;
	vt::map::ForEachInstance( *m_pScene, [ & ]( const vt::map::CScene &inner, const vt::map::Transform_t &, std::optional<std::uint32_t> ) {
		for ( const auto &entity : inner.m_Map.m_Entities )
			if ( !entity.m_bDeleted && entity.GetClassname() == "func_instance" )
				if ( const auto found = vt::map::FindInstanceFile( entity.GetValue( "file" ), inner.m_InstanceOptions ); found && *found == saved )
					bUses = true;
	} );
	if ( !bUses )
		return;
	m_pScene = vt::map::RefreshInstances( *m_pScene );
	++m_nStateGeneration;
	UpdateCordonHidden();
	emit SceneEdited( m_pScene->m_Changed );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapDocument::~CMapDocument()
{
	Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::Stop()
{
	m_bStop = true;
	if ( m_Worker.joinable() )
	{
		m_Worker.join();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::Load( Source_t source )
{
	Stop();
	m_bStop = false;
	m_Game = source.m_Game;
	m_bLoadingRecovered = source.m_bRecovered;
	const int nGeneration = ++m_nGeneration;
	m_Worker = std::thread( [ this, source = std::move( source ), nGeneration ]() mutable { Run( std::move( source ), nGeneration ); } );
}

//-----------------------------------------------------------------------------
// Purpose: The thread: reads the FGDs and the map, then builds everything the views draw.
//          Results go back to the window as queued calls tagged with the load's number.
//-----------------------------------------------------------------------------
void CMapDocument::Run( Source_t source, int nGeneration )
{
	const auto post = [ this, nGeneration ]( auto pfnCall ) {
		QMetaObject::invokeMethod(
			this, [ this, nGeneration, pfnCall = std::move( pfnCall ) ]() mutable {
				if ( nGeneration == m_nGeneration )
				{
					pfnCall();
				}
			},
			Qt::QueuedConnection );
	};
	const auto progress = [ & ]( int nPercent, std::string_view szStage ) {
		post( [ this, nPercent, szStage = QString::fromUtf8( szStage.data(), static_cast<qsizetype>( szStage.size() ) ) ] { emit LoadProgress( nPercent, szStage ); } );
	};

	progress( 0, "reading" );
	std::string szError;
	std::optional<vt::map::CMap> map = vt::map::ReadVmf( std::move( source.m_Text ), {}, &szError );
	if ( !map )
	{
		post( [ this, szError = QString::fromStdString( szError ) ] { emit LoadFailed( szError ); } );
		return;
	}
	if ( m_bStop )
	{
		return;
	}

	progress( 10, "game data" );
	// FGDs named in Preferences that are gone (the game moved to another drive, say) are left
	// out; with none left the game's own are read, rather than none and every entity a box.
	std::vector<std::filesystem::path> fgds;
	QStringList missing;
	for ( const std::filesystem::path &fgd : source.m_Fgds )
	{
		std::error_code error;
		const std::filesystem::path found = vt::map::FindFileIgnoringCase( fgd );
		if ( std::filesystem::is_regular_file( found, error ) )
		{
			fgds.push_back( found );
		}
		else
		{
			missing << QString::fromStdU16String( fgd.generic_u16string() );
		}
	}
	QString szFgdSource = tr( "Preferences" );
	// The game's Hammer configuration also says what new objects get, whichever FGDs are read.
	vt::map::HammerDefaults_t defaults;
	if ( source.m_Game )
	{
		vt::map::GameFgds_t found = vt::map::FindGameFgds( source.m_Game->m_GameDir );
		defaults = std::move( found.m_Defaults );
		if ( fgds.empty() )
		{
			fgds = std::move( found.m_Files );
			szFgdSource = QString::fromStdString( found.m_szSource );
		}
	}
	if ( fgds.empty() )
	{
		szFgdSource.clear();
	}
	else if ( !missing.isEmpty() )
	{
		szFgdSource = tr( "%1 (not found, from Preferences: %2)" ).arg( szFgdSource, missing.join( QStringLiteral( ", " ) ) );
	}
	std::shared_ptr<const vt::map::CFgd> pFgd = vt::map::LoadFgds( fgds );

	vt::map::SceneOptions_t options;
	options.m_pCancel = &m_bStop;
	options.m_pfnProgress = progress;
	// func_instances' files are found from the map's own folder, then from the game's
	// InstancePath (a map read out of the game has no folder of its own).
	options.m_Instances.m_MapFile = source.m_DiskPath;
	if ( source.m_Game )
	{
		if ( const std::optional<std::filesystem::path> path = GameInstancePath( *source.m_Game ) )
		{
			options.m_Instances.m_SearchPaths.push_back( *path );
		}
	}
	std::shared_ptr<vt::map::CScene> pScene = vt::map::BuildScene( std::move( *map ), std::move( pFgd ), options );
	if ( !pScene )
	{
		return;
	}
	post( [ this, pScene = std::move( pScene ), szFgdSource, defaults = std::move( defaults ) ]() mutable { Finish( std::move( pScene ), szFgdSource, std::move( defaults ) ); } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::SetPointfile( std::optional<std::vector<vt::map::Point_t>> points )
{
	m_Pointfile = std::move( points );
	m_nStateGeneration++;
	emit PointfileChanged();
}

//-----------------------------------------------------------------------------
// Purpose: Replace the portal overlay and discard the previous file's selection.
//-----------------------------------------------------------------------------
void CMapDocument::SetPortals( std::vector<vt::map::Portal_t> portals )
{
	m_Portals = std::move( portals );
	m_SelectedPortal.reset();
	emit PortalsChanged();
}

//-----------------------------------------------------------------------------
// Purpose: Highlight a portal without changing the editable map selection.
//-----------------------------------------------------------------------------
void CMapDocument::SelectPortal( std::size_t nPortal )
{
	m_SelectedPortal = nPortal;
	emit PortalsChanged();
}

//-----------------------------------------------------------------------------
// Purpose: The map is built: what starts hidden follows the flags Hammer saved.
//-----------------------------------------------------------------------------
void CMapDocument::Finish( std::shared_ptr<vt::map::CScene> pScene, QString szFgdSource, vt::map::HammerDefaults_t defaults )
{
	m_szFgdSource = std::move( szFgdSource );
	const MapPreferences_t &preferences = CPreferences::Instance().GetMapPreferences();
	if ( const QString szPoint = preferences.m_szDefaultPointEntity.trimmed(); !szPoint.isEmpty() )
		defaults.m_szPointEntity = szPoint.toStdString();
	if ( const QString szBrush = preferences.m_szDefaultBrushEntity.trimmed(); !szBrush.isEmpty() )
		defaults.m_szSolidEntity = szBrush.toStdString();
	m_Defaults = std::move( defaults );
	m_nLoads++;
	const std::uint32_t nObjects = pScene->GetObjectCount();
	m_UserShown.assign( nObjects, 1 );
	m_AutoShown.assign( nObjects, 1 );
	m_QuickHidden.assign( nObjects, 0 );
	for ( std::uint32_t i = 0; i < nObjects; i++ )
	{
		const vt::map::EditorInfo_t &editor = pScene->GetObjectEditor( i );
		m_UserShown[ i ] = editor.m_bVisgroupShown ? 1 : 0;
		m_AutoShown[ i ] = editor.m_bAutoShown ? 1 : 0;
	}
	m_Selection.clear();
	m_pUndo->clear();
	const bool bWasModified = IsModified();
	m_bRecovered = m_bLoadingRecovered;
	m_pScene = std::move( pScene );
	UpdateCordonHidden();
	m_nStateGeneration++;
	emit Loaded();
	if ( bWasModified != IsModified() )
	{
		emit ModifiedChanged( IsModified() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Hammer hides what the cordon leaves out while it is on; a scene that doesn't need
//          it keeps no flags at all.
//-----------------------------------------------------------------------------
void CMapDocument::UpdateCordonHidden()
{
	m_CordonHidden.clear();
	if ( !m_pScene || !m_pScene->m_Map.m_bCordonsActive )
	{
		return;
	}
	const std::vector<std::uint32_t> outside = vt::map::ObjectsOutsideCordon( *m_pScene );
	if ( !outside.empty() )
	{
		m_CordonHidden.assign( m_pScene->GetObjectCount(), 0 );
		for ( const std::uint32_t n : outside )
		{
			m_CordonHidden[ n ] = 1;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::Changed( bool bVisibility )
{
	m_nStateGeneration++;
	if ( bVisibility )
	{
		emit VisibilityChanged();
	}
	else
	{
		emit SelectionChanged();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Each entity's worked out once per scene, when it is first asked for.
//-----------------------------------------------------------------------------
const vt::map::EntityHelpers_t &CMapDocument::GetHelpers( std::uint32_t nEntity ) const
{
	if ( m_pHelperScene.lock() != m_pScene )
	{
		m_Helpers.clear();
		m_pHelperScene = m_pScene;
	}
	if ( const auto found = m_Helpers.find( nEntity ); found != m_Helpers.end() )
		return found->second;
	return m_Helpers.emplace( nEntity, m_pScene ? vt::map::DescribeHelpers( *m_pScene, nEntity ) : vt::map::EntityHelpers_t{} ).first->second;
}

//-----------------------------------------------------------------------------
// Purpose: Worked out again only when the scene has changed since the last call.
//-----------------------------------------------------------------------------
const std::vector<vt::map::PathLink_t> &CMapDocument::GetPathLinks() const
{
	if ( m_pPathLinkScene.lock() != m_pScene )
	{
		m_PathLinks = m_pScene ? vt::map::DescribePathLinks( *m_pScene ) : std::vector<vt::map::PathLink_t>{};
		m_pPathLinkScene = m_pScene;
	}
	return m_PathLinks;
}

//-----------------------------------------------------------------------------
// Purpose: An entity's solids follow the entity as well as their own flags.
//-----------------------------------------------------------------------------
bool CMapDocument::IsShown( std::uint32_t nObject ) const
{
	if ( !m_pScene || nObject >= m_UserShown.size() || m_pScene->IsDeleted( nObject ) )
	{
		return false;
	}
	auto own = [ this ]( std::uint32_t n ) { return m_UserShown[ n ] && m_AutoShown[ n ] && !m_QuickHidden[ n ] && !( n < m_CordonHidden.size() && m_CordonHidden[ n ] ); };
	if ( !own( nObject ) )
	{
		return false;
	}
	if ( m_pScene->IsSolidObject( nObject ) )
	{
		const int nEntity = m_pScene->m_Map.m_Solids[ m_pScene->GetIndex( nObject ) ].m_nEntity;
		return nEntity < 0 || own( m_pScene->EntityObject( static_cast<std::size_t>( nEntity ) ) );
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<std::uint32_t> CMapDocument::GetVisgroupMembers( int nVisgroupId ) const
{
	std::vector<std::uint32_t> members;
	if ( !m_pScene )
	{
		return members;
	}
	// The visgroup and every visgroup nested in it.
	std::set<int> ids{ nVisgroupId };
	const auto &visgroups = m_pScene->m_Map.m_Visgroups;
	for ( bool bGrew = true; bGrew; )
	{
		bGrew = false;
		for ( const vt::map::Visgroup_t &visgroup : visgroups )
		{
			if ( visgroup.m_nParent >= 0 && ids.contains( visgroups[ static_cast<std::size_t>( visgroup.m_nParent ) ].m_nId ) && ids.insert( visgroup.m_nId ).second )
			{
				bGrew = true;
			}
		}
	}
	for ( std::uint32_t i = 0; i < m_pScene->GetObjectCount(); i++ )
	{
		const std::vector<int> &own = m_pScene->GetObjectEditor( i ).m_Visgroups;
		if ( std::ranges::any_of( own, [ & ]( int nId ) { return ids.contains( nId ); } ) )
		{
			members.push_back( i );
		}
	}
	return members;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapDocument::GetVisgroupState( int nVisgroupId ) const
{
	const std::vector<std::uint32_t> members = GetVisgroupMembers( nVisgroupId );
	const auto nShown = std::ranges::count_if( members, [ this ]( std::uint32_t n ) { return m_UserShown[ n ] != 0; } );
	if ( nShown == static_cast<std::ptrdiff_t>( members.size() ) )
	{
		return Qt::Checked;
	}
	return nShown == 0 ? Qt::Unchecked : Qt::PartiallyChecked;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::SetVisgroupShown( int nVisgroupId, bool bShown )
{
	for ( const std::uint32_t n : GetVisgroupMembers( nVisgroupId ) )
	{
		m_UserShown[ n ] = bShown ? 1 : 0;
	}
	Changed( true );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapDocument::GetAutoState( const std::vector<std::uint32_t> &objects ) const
{
	const auto nShown = std::ranges::count_if( objects, [ this ]( std::uint32_t n ) { return n < m_AutoShown.size() && m_AutoShown[ n ] != 0; } );
	if ( nShown == static_cast<std::ptrdiff_t>( objects.size() ) )
	{
		return Qt::Checked;
	}
	return nShown == 0 ? Qt::Unchecked : Qt::PartiallyChecked;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::SetAutoShown( const std::vector<std::uint32_t> &objects, bool bShown )
{
	for ( const std::uint32_t n : objects )
	{
		if ( n < m_AutoShown.size() )
		{
			m_AutoShown[ n ] = bShown ? 1 : 0;
		}
	}
	Changed( true );
}

//-----------------------------------------------------------------------------
// Purpose: Hides objects until unhidden; they also leave the selection, as in Hammer.
//-----------------------------------------------------------------------------
void CMapDocument::QuickHide( const std::vector<std::uint32_t> &objects )
{
	for ( const std::uint32_t n : objects )
	{
		if ( n < m_QuickHidden.size() )
		{
			m_QuickHidden[ n ] = 1;
		}
	}
	std::erase_if( m_Selection, [ this ]( std::uint32_t n ) { return m_QuickHidden[ n ] != 0; } );
	Changed( true );
	emit SelectionChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::QuickHideAllBut( const std::vector<std::uint32_t> &objects )
{
	std::vector<std::uint32_t> kept = objects;
	SortUnique( kept );
	// Keeping a solid of an entity keeps the entity too, or the solid would vanish with it.
	if ( m_pScene )
	{
		for ( const std::uint32_t n : objects )
		{
			if ( const int nEntity = m_pScene->GetObjectEntity( n ); nEntity >= 0 )
			{
				kept.push_back( m_pScene->EntityObject( static_cast<std::size_t>( nEntity ) ) );
			}
		}
		SortUnique( kept );
	}
	for ( std::uint32_t n = 0; n < m_QuickHidden.size(); n++ )
	{
		if ( !Contains( kept, n ) )
		{
			m_QuickHidden[ n ] = 1;
		}
	}
	Changed( true );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::QuickUnhideAll()
{
	std::ranges::fill( m_QuickHidden, 0 );
	Changed( true );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::ShowAll()
{
	std::ranges::fill( m_UserShown, 1 );
	std::ranges::fill( m_AutoShown, 1 );
	std::ranges::fill( m_QuickHidden, 0 );
	Changed( true );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapDocument::IsSelected( std::uint32_t nObject ) const
{
	return Contains( m_Selection, nObject );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::SetSelection( std::vector<std::uint32_t> objects )
{
	SortUnique( objects );
	if ( objects == m_Selection )
	{
		return;
	}
	m_Selection = std::move( objects );
	Changed( false );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::AddToSelection( const std::vector<std::uint32_t> &objects )
{
	std::vector<std::uint32_t> selection = m_Selection;
	selection.insert( selection.end(), objects.begin(), objects.end() );
	SetSelection( std::move( selection ) );
}

//-----------------------------------------------------------------------------
// Purpose: Ctrl+click: what is all selected already leaves the selection, otherwise it joins.
//-----------------------------------------------------------------------------
void CMapDocument::ToggleSelection( const std::vector<std::uint32_t> &objects )
{
	const bool bAllSelected = !objects.empty() && std::ranges::all_of( objects, [ this ]( std::uint32_t n ) { return IsSelected( n ); } );
	if ( bAllSelected )
	{
		std::vector<std::uint32_t> selection = m_Selection;
		std::erase_if( selection, [ & ]( std::uint32_t n ) { return std::ranges::find( objects, n ) != objects.end(); } );
		SetSelection( std::move( selection ) );
	}
	else
	{
		AddToSelection( objects );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::ClearSelection()
{
	SetSelection( {} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapDocument::SetSelectMode( MapSelectMode_t nMode )
{
	if ( nMode != m_nSelectMode )
	{
		m_nSelectMode = nMode;
		emit SelectModeChanged();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<std::uint32_t> CMapDocument::Expand( std::uint32_t nObject ) const
{
	std::vector<std::uint32_t> objects{ nObject };
	if ( !m_pScene || m_nSelectMode == MapSelectMode_t::MAP_SELECT_MODE_SOLIDS || nObject >= m_pScene->GetObjectCount() )
	{
		return objects;
	}
	// An entity comes with its solids, and a solid with its entity.
	auto withEntity = [ this ]( std::uint32_t n, std::vector<std::uint32_t> &into ) {
		const int nEntity = m_pScene->GetObjectEntity( n );
		if ( nEntity < 0 )
		{
			return;
		}
		into.push_back( m_pScene->EntityObject( static_cast<std::size_t>( nEntity ) ) );
		for ( const std::uint32_t nSolid : m_pScene->m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ].m_Solids )
		{
			into.push_back( m_pScene->SolidObject( nSolid ) );
		}
	};
	withEntity( nObject, objects );
	if ( m_nSelectMode == MapSelectMode_t::MAP_SELECT_MODE_GROUPS )
	{
		// The outermost group: groups nest through their own editor's group id.
		std::unordered_map<int, int> parents;
		for ( const vt::map::Group_t &group : m_pScene->m_Map.m_Groups )
		{
			parents[ group.m_nId ] = group.m_Editor.m_nGroup;
		}
		auto topGroup = [ &parents ]( int nGroup ) {
			for ( int nDepth = 0; nDepth < 64; nDepth++ )
			{
				const auto it = parents.find( nGroup );
				if ( it == parents.end() || it->second == 0 || it->second == nGroup )
				{
					break;
				}
				nGroup = it->second;
			}
			return nGroup;
		};
		std::set<int> groups;
		for ( const std::uint32_t n : objects )
		{
			if ( const int nGroup = m_pScene->GetObjectEditor( n ).m_nGroup; nGroup != 0 )
			{
				groups.insert( topGroup( nGroup ) );
			}
		}
		if ( !groups.empty() )
		{
			for ( std::uint32_t n = 0; n < m_pScene->GetObjectCount(); n++ )
			{
				const int nGroup = m_pScene->GetObjectEditor( n ).m_nGroup;
				if ( nGroup != 0 && !m_pScene->IsDeleted( n ) && groups.contains( topGroup( nGroup ) ) )
				{
					objects.push_back( n );
					withEntity( n, objects );
				}
			}
		}
	}
	SortUnique( objects );
	return objects;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::Box_t CMapDocument::GetObjectBounds( std::uint32_t nObject ) const
{
	if ( !m_pScene || nObject >= m_pScene->GetObjectCount() )
	{
		return {};
	}
	if ( m_pScene->IsSolidObject( nObject ) )
	{
		return m_pScene->m_Solids[ m_pScene->GetIndex( nObject ) ].m_Bounds;
	}
	const std::size_t nEntity = m_pScene->GetIndex( nObject );
	if ( m_pScene->m_Entities[ nEntity ].m_bPoint )
	{
		return m_pScene->GetEntityBox( nEntity );
	}
	vt::map::Box_t box;
	for ( const std::uint32_t nSolid : m_pScene->m_Map.m_Entities[ nEntity ].m_Solids )
	{
		box.Add( m_pScene->m_Solids[ nSolid ].m_Bounds );
	}
	return box;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::Box_t CMapDocument::GetSelectionBounds() const
{
	vt::map::Box_t box;
	for ( const std::uint32_t n : m_Selection )
	{
		box.Add( GetObjectBounds( n ) );
	}
	return box;
}
