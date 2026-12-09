//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: One open map: read and built in the background, then edited through an undo stack
//          (each edit makes a new snapshot of the scene, map/Edit.h), saved by patching the text
//          it was read from, and what is shown, hidden and selected (the views' own state).
//
//===========================================================================//
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <optional>
#include <thread>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

#include "map/Compile.h"
#include "map/Edit.h"
#include "map/GameConfig.h"
#include "map/Helpers.h"
#include "map/Scene.h"
#include "vfs/Vfs.h"

class QUndoStack;

// gameinfo.txt's InstancePath, under the game's folder, when it has one: where func_instances'
// files are looked for after the map's own folder.
[[nodiscard]] std::optional<std::filesystem::path> GameInstancePath( const vt::vfs::CGameInfo &game );

// Selection picks whole groups, whole entities with their solids, or single solids (Hammer's
// selection modes).
enum class MapSelectMode_t
{
	MAP_SELECT_MODE_GROUPS,
	MAP_SELECT_MODE_OBJECTS,
	MAP_SELECT_MODE_SOLIDS,
};

class CMapDocument : public QObject
{
	Q_OBJECT

public:
	struct Source_t
	{
		QString m_szName;                         // the file's name, for messages
		std::vector<char> m_Text;                 // the VMF
		std::filesystem::path m_DiskPath;         // empty for a game file
		std::optional<vt::vfs::CGameInfo> m_Game; // what materials, models and FGDs come from
		std::vector<std::filesystem::path> m_Fgds; // empty: the ones the game's Hammer config names
		bool m_bRecovered = false;                // the text is an autosave: modified until saved
	};

	explicit CMapDocument( QObject *pParent = nullptr );
	~CMapDocument() override;

	// Reads and builds the map on a thread of its own; Loaded or LoadFailed follows.
	void Load( Source_t source );
	void Stop();

	[[nodiscard]] bool IsLoaded() const { return m_pScene != nullptr; }
	// A map shown as compiled (a .bsp): edits, and their previews, aren't taken.
	void SetReadOnly( bool bReadOnly ) { m_bReadOnly = bReadOnly; }
	[[nodiscard]] bool IsReadOnly() const { return m_bReadOnly; }
	[[nodiscard]] const vt::map::CScene *GetScene() const { return m_pScene.get(); }
	[[nodiscard]] std::shared_ptr<const vt::map::CScene> GetSharedScene() const { return m_pScene; }
	// Every path_track's and path_corner's link to its next corner in the scene shown, worked
	// out once per scene for the views that draw them all.
	[[nodiscard]] const std::vector<vt::map::PathLink_t> &GetPathLinks() const;
	// An entity's FGD helpers (by its index), kept until the scene changes: the views draw the
	// selection's on every frame, and finding what they point at searches the whole map.
	[[nodiscard]] const vt::map::EntityHelpers_t &GetHelpers( std::uint32_t nEntity ) const;
	[[nodiscard]] const std::optional<vt::vfs::CGameInfo> &GetGame() const { return m_Game; }
	// How many maps have finished loading: an edit makes a new scene, but the same map.
	[[nodiscard]] int GetLoadCount() const { return m_nLoads; }
	[[nodiscard]] QString GetFgdSource() const { return m_szFgdSource; }
	// What new objects get, from the game's Hammer configuration.
	[[nodiscard]] const vt::map::HammerDefaults_t &GetDefaults() const { return m_Defaults; }
	// Another game, or the same one mounted again (for the next load; resources follow it).
	void SetGame( std::optional<vt::vfs::CGameInfo> game ) { m_Game = std::move( game ); }

	// Edits go through the undo stack: szName names them in Edit > Undo. The selection becomes
	// selectAfter (or stays, when it is null), and goes back with an undo.
	void Edit( vt::map::MapEdit_t edit, const QString &szName, std::optional<std::vector<std::uint32_t>> selectAfter = std::nullopt );
	// Rebuild the last modeling command against its original snapshot, retaining one undo step.
	bool ReplaceLastEdit( vt::map::MapEdit_t edit, const QString &szName, std::shared_ptr<const vt::map::CScene> pBase, const std::vector<std::uint32_t> &selectionBefore );
	void SetLastEditSelection( std::vector<std::uint32_t> objects );
	[[nodiscard]] QUndoStack *GetUndoStack() const { return m_pUndo; }
	[[nodiscard]] bool IsModified() const;
	// Read from an autosave (Source_t::m_bRecovered) and not saved since.
	[[nodiscard]] bool IsRecovered() const { return m_bRecovered; }
	// Writes the map (the text read, patched with every edit) to path, keeping what was there as
	// Hammer does, in a .vmx beside it. The undo stack is clean afterwards.
	// view, when given, is the 3D view's camera: saved as the active camera, as Hammer does.
	bool Save( const std::filesystem::path &path, QString *pError, const std::optional<vt::map::Camera_t> &view = {} );
	void RefreshInstancesUsing( const std::filesystem::path &path );
	// An edit's scene, now (the undo stack's commands call it).
	void ApplyEditNow( const vt::map::MapEdit_t &edit, bool bDisplacements = false, std::shared_ptr<const vt::map::CScene> pPrepared = {} );
	void BeginDisplacementPreview( std::vector<std::uint32_t> objects );
	void CommitCameraPreview( vt::map::MapEdit_t edit, const QString &szName );
	void CommitDisplacementPreview( vt::map::MapEdit_t edit, const QString &szName );
	[[nodiscard]] const std::vector<std::uint32_t> &GetPreviewObjects() const { return m_PreviewObjects; }
	[[nodiscard]] std::uint64_t GetPreviewState() const { return m_nPreviewState; }
	// While a drag goes on: edit shown on the scene as it was when the drag began, outside the undo
	// stack. EndPreview puts that scene back (before the drag's edit goes through Edit, or when
	// it is cancelled).
	void Preview( const vt::map::MapEdit_t &edit, bool bDisplacements = false );
	[[nodiscard]] const vt::map::CScene *GetEntityPreviewBase() const { return m_bEntityPreview ? m_pPreviewBase.get() : nullptr; }
	[[nodiscard]] const vt::map::CScene *GetGeometryPreviewBase() const { return m_bEntityPreview || m_pDisplacementBase ? m_pPreviewBase.get() : nullptr; }
	[[nodiscard]] const vt::map::CScene *GetDisplacementPreviewBase() const { return m_pDisplacementBase ? m_pPreviewBase.get() : nullptr; }
	[[nodiscard]] double GetPreviewTime() const { return m_flPreviewMs; }
	[[nodiscard]] double GetPreviewNotifyTime() const { return m_flPreviewNotifyMs; }
	void MeasureEditListener( const QString &szName, const std::function<void()> &pfnListen );
	[[nodiscard]] const QStringList &GetEditListenerCosts() const { return m_EditListenerCosts; }
	void EndPreview();
	[[nodiscard]] bool IsPreviewing() const { return m_pPreviewBase != nullptr; }

	// A leak's line (the .lin a compile left), drawn in every view until unloaded.
	[[nodiscard]] const std::optional<std::vector<vt::map::Point_t>> &GetPointfile() const { return m_Pointfile; }
	void SetPointfile( std::optional<std::vector<vt::map::Point_t>> points );
	[[nodiscard]] const std::vector<vt::map::Portal_t> &GetPortals() const { return m_Portals; }
	[[nodiscard]] std::optional<std::size_t> GetSelectedPortal() const { return m_SelectedPortal; }
	void SetPortals( std::vector<vt::map::Portal_t> portals );
	void SelectPortal( std::size_t nPortal );

	// Visibility, per object: hidden by its visgroups (or Hammer's own flags in the file), by
	// an automatic group, or quick-hidden.
	[[nodiscard]] bool IsShown( std::uint32_t nObject ) const;
	// Whether a visgroup's members are all shown (Qt::Checked), none (Qt::Unchecked) or some.
	[[nodiscard]] int GetVisgroupState( int nVisgroupId ) const;
	void SetVisgroupShown( int nVisgroupId, bool bShown );
	// The same for objects of an automatic visgroup.
	[[nodiscard]] int GetAutoState( const std::vector<std::uint32_t> &objects ) const;
	void SetAutoShown( const std::vector<std::uint32_t> &objects, bool bShown );
	void QuickHide( const std::vector<std::uint32_t> &objects );
	void QuickHideAllBut( const std::vector<std::uint32_t> &objects );
	void QuickUnhideAll();
	void ShowAll();
	// The members of a visgroup and of the ones inside it.
	[[nodiscard]] std::vector<std::uint32_t> GetVisgroupMembers( int nVisgroupId ) const;
	// Bumped on every change to what is shown or selected, for views that cache.
	[[nodiscard]] std::uint64_t GetStateGeneration() const { return m_nStateGeneration; }

	// Selection: sorted object numbers.
	[[nodiscard]] const std::vector<std::uint32_t> &GetSelection() const { return m_Selection; }
	[[nodiscard]] bool IsSelected( std::uint32_t nObject ) const;
	void SetSelection( std::vector<std::uint32_t> objects );
	void AddToSelection( const std::vector<std::uint32_t> &objects );
	void ToggleSelection( const std::vector<std::uint32_t> &objects );
	void ClearSelection();
	[[nodiscard]] MapSelectMode_t GetSelectMode() const { return m_nSelectMode; }
	void SetSelectMode( MapSelectMode_t nMode );
	// What clicking nObject selects in the current mode: itself, its entity with its solids, or
	// its whole group.
	[[nodiscard]] std::vector<std::uint32_t> Expand( std::uint32_t nObject ) const;
	[[nodiscard]] vt::map::Box_t GetSelectionBounds() const;
	[[nodiscard]] vt::map::Box_t GetObjectBounds( std::uint32_t nObject ) const;

signals:
	void Saved( const QString &szPath );
	void CamerasChanged();
	void LoadProgress( int nPercent, const QString &szStage );
	void Loaded();
	void LoadFailed( const QString &szError );
	void SelectionChanged();
	void VisibilityChanged();
	void SelectModeChanged();
	// An edit changed these objects (and the scene is a new snapshot).
	void SceneEdited( const std::vector<std::uint32_t> &changed );
	void ScenePreviewed( const std::vector<std::uint32_t> &changed );
	// An edit, an undo or a redo is about to change the scene: a preview that stands while
	// something else runs (the walk's game) ends here, so the edit isn't made on top of it.
	void AboutToEdit();
	void ModifiedChanged( bool bModified );
	void PointfileChanged();
	void PortalsChanged();

private:
	void Run( Source_t source, int nGeneration );
	void Finish( std::shared_ptr<vt::map::CScene> pScene, QString szFgdSource, vt::map::HammerDefaults_t defaults );
	void Changed( bool bVisibility );
	// m_CordonHidden from the scene's cordons, after every scene change.
	void UpdateCordonHidden();

	std::shared_ptr<const vt::map::CScene> m_pScene;
	// GetPathLinks' answer and the scene it is for (weak, so a new scene at the old one's
	// address isn't taken for it).
	mutable std::weak_ptr<const vt::map::CScene> m_pPathLinkScene;
	mutable std::vector<vt::map::PathLink_t> m_PathLinks;
	mutable std::weak_ptr<const vt::map::CScene> m_pHelperScene; // GetHelpers' scene, as above
	mutable std::unordered_map<std::uint32_t, vt::map::EntityHelpers_t> m_Helpers;
	QUndoStack *m_pUndo = nullptr;
	QStringList m_EditListenerCosts;
	double m_flPreviewMs = 0.0;
	double m_flPreviewNotifyMs = 0.0;
	std::vector<std::uint32_t> m_PreviewObjects;
	bool m_bEntityPreview = false;
	bool m_bEntityPreviewDisabled = false;
	std::uint64_t m_nPreviewState = 0;
	std::shared_ptr<const vt::map::CScene> m_pDisplacementBase;
	bool m_bCamerasPreview = false;
	std::shared_ptr<const vt::map::CScene> m_pPreviewBase; // the scene before the drag
	std::optional<vt::vfs::CGameInfo> m_Game;
	bool m_bRecovered = false;
	bool m_bReadOnly = false;
	bool m_bLoadingRecovered = false; // the load under way is of an autosave
	QString m_szFgdSource;
	vt::map::HammerDefaults_t m_Defaults;

	std::thread m_Worker;
	std::atomic<bool> m_bStop{ false };
	int m_nGeneration = 0;
	int m_nLoads = 0;

	std::vector<std::uint8_t> m_UserShown; // per object: its visgroups shown it
	std::vector<std::uint8_t> m_AutoShown;
	std::vector<std::uint8_t> m_QuickHidden;
	std::vector<std::uint8_t> m_CordonHidden; // outside the active cordon
	std::vector<std::uint32_t> m_Selection;
	std::optional<std::vector<vt::map::Point_t>> m_Pointfile;
	std::vector<vt::map::Portal_t> m_Portals;
	std::optional<std::size_t> m_SelectedPortal;
	MapSelectMode_t m_nSelectMode = MapSelectMode_t::MAP_SELECT_MODE_GROUPS;
	std::uint64_t m_nStateGeneration = 0;
};
