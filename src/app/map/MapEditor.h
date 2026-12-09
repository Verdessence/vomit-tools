//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map editor's tab, laid out as Hammer is: the tool bar down the left, the four
//          view panes, the object panels on the right and Hammer's status bar along the
//          bottom.
//
//===========================================================================//
#pragma once

class CLoadingView;

#include <QVariantMap>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QDialog>
#include <QElapsedTimer>
#include <QStringList>
#include <QPointer>
#include <QWidget>

#include "EditorTab.h"
#include "audio/Audio.h"
#include "kv1/Kv1.h"
#include "sound/SoundPlayback.h"
#include "map/Clip.h"
#include "map/DispEdit.h"
#include "map/Prefab.h"
#include "map/Primitives.h"
#include "map/Terrain.h"
#include "map/Faces.h"
#include "map/Vertex.h"
#include "map/BrushMesh.h"
#include "map/MapDocument.h"
#include "map/MapGizmo.h"
#include "map/MapRenderData.h"
#include "map/MapDialogs.h"
#include "map/MapToolBars.h"
#include "map/MapView.h"

enum class MapAsset_t : int;

// What Enter (and the box's menu) makes of the block tool's box: the toggle at the top of New
// Objects, which also shows only that kind's settings.
enum class NewObjectKind_t : int
{
	NEW_OBJECT_KIND_PRIMITIVE,
	NEW_OBJECT_KIND_BUILDING,
	NEW_OBJECT_KIND_TERRAIN,
};
class CMapBrushEdit;
class CMapCheckPanel;
class CMapVisibility;
class CMapRadarDialog;
class CMapEntityReport;
class CMapFaceEdit;
class CMapSprinklePanel;
class CMapSplineTool;
class CMapPhysicsTool;
class CMapRecentPanel;
class CMapBuildingPanel;
class CMapTerrainPanel;
class CTerrainJobs;
namespace vt::map
{
class CWalkWorld;
}
class CMapPropperPanel;
class CBuildingPreview;
class CMapFilterControl;
class CMapPane;
class CMapView3D;
class CMapProperties;
class CMapLighting;
class CMapParticles;
class CMapAnimations;
class CMapScreenEffect;
class CMapResources;
class CMapQuadSplitter;
class QTimer;
class QAction;
class QActionGroup;
class QButtonGroup;
class QComboBox;
class QToolButton;
class QSpinBox;
class QLabel;
class QLockFile;
class QStackedWidget;
class QLineEdit;
class QSplitter;
class CPanel;
class CPanelColumn;
class QToolBar;
class QVBoxLayout;

// Map > Align's commands in menu order, an empty name for a separator (the Map menu and the
// views' right-click menu list the same).
[[nodiscard]] std::vector<std::pair<QString, MapAction_t>> MapAlignActions();

class CMapEditor : public QWidget, public IEditorTab
{
	Q_OBJECT

public:
	// szPath is the file on disk, or its path in the game when bFromGame; empty for a new map.
	CMapEditor( const QString &szPath, bool bFromGame, QWidget *pParent = nullptr );
	~CMapEditor() override;
	void SetAudioOutput( vt::audio::CEngine::Output_t nOutput ) { m_nAudioOutput = nOutput; }

	void Load( CMapDocument::Source_t source );
	[[nodiscard]] CMapDocument &GetDocument() { return *m_pDocument; }
	[[nodiscard]] const CMapDocument &GetDocument() const { return *m_pDocument; }
	void SetUnsavedName( const QString &szName ) { m_szUnsavedName = szName; }
	[[nodiscard]] const QString &GetPath() const { return m_szPath; }
	[[nodiscard]] const MapViewSettings_t &GetSettings() const { return m_Settings; }
	// The env_fog_controller the views show (its entity id; 0: the first that starts on).
	void SetFogController( int nId );
	// The screen effect over the 3D views (M16): a screenspace_general material, read through the
	// game's files (empty: none), shown or not, its c0 to c3 held at other values or not.
	void SetScreenEffect( const QString &szMaterial );
	// One read already (or none), with why it couldn't be when it wasn't.
	void UseScreenEffect( std::shared_ptr<const CMapScreenEffect> pEffect, const QString &szProblem = {} );
	void ShowScreenEffect( bool bShown );
	void SetScreenEffectOverrides( std::array<std::optional<std::array<float, 4>>, 4> overrides );
	[[nodiscard]] const std::shared_ptr<const CMapScreenEffect> &GetScreenEffect() const { return m_pScreenEffect; }
	[[nodiscard]] std::shared_ptr<const CMapScreenEffect> GetShownScreenEffect() const { return m_bScreenEffectShown ? m_pScreenEffect : nullptr; }
	[[nodiscard]] bool IsScreenEffectShown() const { return m_bScreenEffectShown; }
	// Why the material picked couldn't be read; empty when it was (or none is picked).
	[[nodiscard]] const QString &GetScreenEffectProblem() const { return m_szScreenEffectProblem; }
	// Seconds for the effect's proxies (the materials' clock).
	[[nodiscard]] float GetScreenEffectTime() const;
	[[nodiscard]] CMapBrushEdit &GetBrushEdit() { return *m_pBrushEdit; }
	[[nodiscard]] CMapSplineTool &GetSplineTool() { return *m_pSplineTool; }
	[[nodiscard]] CMapPhysicsTool &GetPhysicsTool() { return *m_pPhysicsTool; }
	[[nodiscard]] MapTool_t GetTool() const { return m_nTool; }
	void SetTool( MapTool_t nTool );
	[[nodiscard]] MapEditMode_t GetEditMode() const { return m_nEditMode; }
	void SetEditMode( MapEditMode_t nMode );
	// Hammer++'s gizmo in the 3D views: shown (X), what it does (G, R, E) and whose axes (J).
	[[nodiscard]] bool IsGizmoShown() const { return m_bGizmo; }
	void SetGizmoShown( bool bShown );
	[[nodiscard]] MapGizmoMode_t GetGizmoMode() const { return m_nGizmoMode; }
	void SetGizmoMode( MapGizmoMode_t nMode );
	[[nodiscard]] bool IsGizmoLocal() const { return m_bGizmoLocal; }
	void SetGizmoLocal( bool bLocal );
	[[nodiscard]] CMapPane *GetPane( int nIndex ) const;
	[[nodiscard]] std::vector<CMapView *> GetViews() const;
	[[nodiscard]] CMapView *GetActiveView() const { return m_pActiveView; }
	[[nodiscard]] CMapRenderData &GetRenderData() { return *m_pRenderData; }
	[[nodiscard]] CMapResources &GetResources() { return *m_pResources; }
	[[nodiscard]] CMapLighting &GetLighting() { return *m_pLighting; }
	[[nodiscard]] CMapParticles &GetParticles() { return *m_pParticles; }
	[[nodiscard]] CMapVisibility &GetVisibility() { return *m_pVisibility; }
	// The Visibility panel's choices (the cull fields of choices), saved; the views follow.
	void SetCullChoices( const MapViewSettings_t &choices );
	// The 2D views' cut (MapViewCut_t); they draw again.
	void SetCut2D( const MapViewCut_t &cut );
	// The views drawn again and the toggles set after the settings changed.
	void SettingsChanged();
	// A view shows the lighting preview: the map is baked (again, if it changed since), soon.
	void WantLighting();
	// The world grid in the 3D views: shown or not, and its plane's height (its origin's z).
	void SetWorldGrid( bool bShown, double flHeight );
	// Its plane, anywhere and turned any way. Not kept for the next run while it is only being
	// tried (a drag still going).
	void SetWorldGridPlane( const MapGridPlane_t &plane, bool bKeep = true );
	// While it is edited, the 3D views' gizmo is the grid's: it moves and turns the plane.
	[[nodiscard]] bool IsWorldGridEdited() const { return m_bWorldGridEdit && m_Settings.m_bWorldGrid; }
	void SetWorldGridEdited( bool bEdited );
	// A block made from a box measured along a plane's axes (the world grid's, turned).
	// Bakes now, whatever changed (Hammer++'s Bake Lighting).
	void BakeLightingNow();
	[[nodiscard]] CMapFilterControl &GetFilterControl() { return *m_pFilter; }
	[[nodiscard]] CMapProperties &GetProperties() { return *m_pProperties; }
	void ApplyModelPreview( MapFrame_t &frame );
	[[nodiscard]] bool IsAnimatingModels();
	// Where the 3D camera is, for the 2D views to draw it (the first 3D pane's).
	[[nodiscard]] std::optional<vt::map::CViewCamera> GetCamera() const;
	// The 3D view walking as the game's player, if one is: the 2D views draw the player there.
	[[nodiscard]] const CMapView3D *GetWalkingView() const;
	// Where the camera was when this map was last closed, unless the file was saved since
	// (Hammer then wrote its own camera into it); the 3D views start there.
	[[nodiscard]] const std::optional<vt::map::CViewCamera> &GetRememberedCamera() const { return m_RememberedCamera; }

	// What the views report and ask for.
	bool RunAction( MapAction_t nAction, CMapView *pFrom );
	void SetActiveView( CMapView *pView );
	void ViewTypeChanged( CMapView *pView );
	void ShowCursor( const QString &szAt );
	void ShowZoom( double flZoom );
	void CameraMoved( CMapView *pView );
	// The selection moved by offset (units), or copied there (bClone); one step to undo.
	void MoveSelection( vt::map::Point_t offset, bool bClone );
	// The selection transformed (turned, stretched, sheared), with the locks; one step to undo,
	// named szName in Edit > Undo.
	void TransformSelection( const vt::map::Transform_t &transform, const QString &szName );
	// Hammer++'s pivot (Ctrl+P): the point the selection turns about, its centre until dragged
	// somewhere in a 2D view; it stays where it was put as the selection moves (Verd: Hammer++'s
	// is independent of the brushes), and goes back to the centre when something else is
	// selected. None while it is off or nothing is selected.
	[[nodiscard]] std::optional<vt::map::Point_t> GetPivot() const;
	void SetPivot( const vt::map::Point_t &at );

	// The block tool's box, dragged in a 2D view and shown in every view; Enter makes it a block.
	// The box being made, along the world's axes: what the 2D views show and size. None while
	// the box stands on a turned plane (GetBlockBox and GetNewBoxPlane have that one).
	[[nodiscard]] const std::optional<vt::map::Box_t> &GetNewBox() const { return m_NewBoxPlane ? m_NoBox : m_NewBox; }
	// The box whichever way it stands: in its plane's own measures when it has a plane.
	[[nodiscard]] const std::optional<vt::map::Box_t> &GetBlockBox() const { return m_NewBox; }
	[[nodiscard]] const std::optional<MapGridPlane_t> &GetNewBoxPlane() const { return m_NewBoxPlane; }
	void SetNewBox( std::optional<vt::map::Box_t> box, std::optional<MapGridPlane_t> plane = std::nullopt );
	// The view the new box was drawn in: the shapes made from it take its axes (Hammer++'s).
	void SetNewBoxView( vt::map::PrimitiveView_t view )
	{
		m_NewBoxView = view;
		AskPrimitivePreview();
	}
	[[nodiscard]] vt::map::PrimitiveView_t GetNewBoxView() const { return m_NewBoxView; }
	// The box sized or moved, on the plane it has.
	void SetBlockBox( std::optional<vt::map::Box_t> box ) { SetNewBox( std::move( box ), std::optional<MapGridPlane_t>{ m_NewBoxPlane } ); }
	// How far a new box reaches along an axis its 2D view doesn't show: as far as the box there
	// already, else the selection, else the last block made.
	[[nodiscard]] std::pair<double, double> GetNewBoxDepth( int nAxis ) const;
	// The box made a block with the current texture, and selected.
	void CreateBlock();
	// Why Carve cut nothing, for the status bar.
	[[nodiscard]] QString WhyNothingCarved( const vt::map::CScene &scene ) const;
	// The entity tool's marker, placed in a 2D view; Enter puts an entity there.
	[[nodiscard]] const std::optional<vt::map::Point_t> &GetEntityMarker() const { return m_EntityMarker; }
	void SetEntityMarker( std::optional<vt::map::Point_t> at );
	// A new entity of the entity tool's class at origin, selected.
	void SetCameras( std::vector<vt::map::Camera_t> cameras, int nActive, const QString &szName );
	void StepCamera( int nDirection );
	void DeleteCamera();
	void CreatePrefab();
	bool SavePrefab( const QString &szPath, QString *pError = nullptr ) const;
	void PlacePrefab( const vt::map::Point_t &at );
	void EditInstance();
	void CollapseInstances( bool bAll );
	void PlaceOverlay( const vt::map::Point_t &origin, const vt::map::Point_t &normal, vt::map::FaceRef_t face );
	void AssignOverlayFace( vt::map::FaceRef_t face, const QString &szKey, bool bToggle, bool bReplace );
	void SetFacePickKey( const QString &szKey );
	[[nodiscard]] const QString &GetFacePickKey() const { return m_szFacePickKey; }
	void PlaceDecal( const vt::map::Point_t &origin );
	void PlaceEntity( const vt::map::Point_t &origin );
	// The same, standing on a surface (a click in 3D): its box touches the surface at point, on
	// the side normal faces.
	void PlaceEntityOn( const vt::map::Point_t &point, const vt::map::Point_t &normal );
	// What new blocks' faces get, and the class the entity tool places.
	// Map > Map Properties: the world's keys (the sky) in their panel.
	void ShowMapProperties();
	// Map > Lighting: the lighting preview's window.
	void ShowLighting();
	// Map > Run Map (F9): Hammer's compile window, one per map.
	void RunMap();
	// Each pane's view kept for the next map (the panes call it when theirs changes).
	void SavePaneTypes() const;
	// Map > Load Pointfile / Unload / Go to Leak: a leak's line (the .lin beside the map).
	void LoadPointfile();
	void UnloadPointfile();
	void LoadPortalFile();
	bool LoadPortalFile( const QString &szFile );
	void UnloadPortalFile();
	[[nodiscard]] const QString &GetPortalPath() const { return m_szPortalPath; }
	void GoToLeak();
	// The clipping tool's line: two points in a 2D view's plane (the axis the view doesn't show
	// is nAxis); Hammer's three modes; Enter cuts the selection.
	struct ClipLine_t
	{
		vt::map::Point_t m_From;
		vt::map::Point_t m_To;
		int m_nAxis = 2;
		std::optional<vt::map::Point_t> m_Third;
		std::optional<vt::map::Point_t> m_NormalAxis;
		bool m_bThreePoints = false;
	};
	[[nodiscard]] const std::optional<ClipLine_t> &GetClipLine() const { return m_ClipLine; }
	void SetClipLine( std::optional<ClipLine_t> line );
	[[nodiscard]] vt::map::ClipKeep_t GetClipMode() const { return m_nClipMode; }
	void SetClipMode( vt::map::ClipKeep_t nMode );
	// The plane the line means, and the selection as the cut would leave it (for the views).
	[[nodiscard]] std::optional<vt::map::Plane_t> GetClipPlane() const;
	[[nodiscard]] std::shared_ptr<const vt::map::CScene> GetClipPreview() const { return m_pClipPreview; }
	void ApplyClip();
	// Carve (Ctrl+Shift+C) with the selection; Make Hollow (the Map menu) with a wall width.
	void MergeBrushes();
	bool CreatePolygon( const std::vector<vt::map::Point_t> &points, int nAxis, double flDepth );
	bool ConfirmVertexMerge( const std::vector<vt::map::BrushPart_t> &parts, const vt::map::Transform_t &transform );
	void Carve();
	void MakeHollow();
	void MakeHollow( double flWallWidth );
	// Hammer's Transform dialog (Ctrl+M) and what it applies: turns about the selection's centre,
	// scales about it, or moves. Flip mirrors across the centre along one axis (Ctrl+L: the active
	// 2D view's horizontal one, Ctrl+I its vertical one; x and z from the 3D view).
	void ShowTransformDialog();
	void ApplyTransformValues( const TransformValues_t &values );
	void FlipSelection( std::size_t nAxis );
	// Map > Align (map/MapArrange.cpp): the selection's objects lined up or spaced out on the
	// view's axes (a 3D view's are x and z), or each dropped onto what is under it (raised
	// against what is over it with bUp). A brush entity, and a group in Groups mode, moves as one.
	void AlignSelection( MapAction_t nHow, CMapView *pFrom );
	void DropSelection( bool bUp );
	// Paste Special (Ctrl+Shift+V) and what it applies; bStartAtView puts the first copy's centre
	// at the active 2D view's centre.
	void ShowPasteSpecialDialog();
	void PasteSpecial( vt::map::PasteSpecial_t how, bool bStartAtView );
	// Replace Textures (Ctrl+Shift+R) and what it does: the faces found replaced, or marked
	// (selected, with the texture tool) when bMarkOnly; among the selection or everything shown
	// (and hidden too). Returns how many faces.
	void ShowReplaceTextures( bool bCurrentAsNew = false );
	std::size_t ReplaceTextures( const vt::map::ReplaceTextures_t &how, bool bMarkOnly, bool bSelectedOnly, bool bHiddenToo );
	// The Entity Report and Check for Problems (Alt+P) windows, one of each, beside the views.
	CMapEntityReport *ShowEntityReport();
	// Map > Radar Generator…: its window, made the first time.
	CMapRadarDialog *ShowRadarGenerator();
	CMapCheckPanel *ShowCheckForProblems();
	// Gives the world's faces facing the void nodraw (one undo step), or says where the map leaks.
	// The number of faces changed; -1 when the map leaks or has no entity inside (pszLeak then says so).
	int NodrawVoidFaces( QString *pszLeak = nullptr );
	// Find Entities (Ctrl+Shift+F): the entities named exactly so selected and centred on.
	void ShowFindEntities();
	bool FindEntitiesByName( const QString &szName );
	// The vertex tool: which handles it shows, the handles picked (on the selected solids), and
	// a move of them as one undo step.
	[[nodiscard]] MapVertexMode_t GetVertexMode() const { return m_nVertexMode; }
	void SetVertexMode( MapVertexMode_t nMode );
	[[nodiscard]] const std::vector<vt::map::VertexRef_t> &GetVertexHandles() const { return m_VertexHandles; }
	void SetVertexHandles( std::vector<vt::map::VertexRef_t> handles );
	void ToggleVertexHandle( const vt::map::VertexRef_t &handle );
	void MoveVertexHandles( const vt::map::Point_t &offset );
	// The selected solids' corners and edges, by object.
	[[nodiscard]] std::vector<std::pair<std::uint32_t, vt::map::SolidVertices_t>> GetSelectedVertices() const;
	// Hammer++'s cordons: the box picked in the Filter Control's Cordons tab (the one Edit Cordon
	// Bounds drags), whether the cordon is on, the tool's box committed into the picked cordon (a
	// first cordon made when there is none), and Toggle Cordon State.
	[[nodiscard]] std::optional<vt::map::Box_t> GetCordonBox() const;
	[[nodiscard]] bool IsCordonActive() const;
	void CommitCordon();
	void ToggleCordon();
	// Edit > Tie to Entity (Ctrl+T), Move to World (Ctrl+Shift+W), Group (Ctrl+G), Ungroup (Ctrl+U).
	void TieToEntity();
	void TieToEntity( const QString &szClass );
	void MoveToWorld();
	void GroupSelection( bool bGroup );
	// Selects the object with Hammer's id and centres the views on it; centres them on a point.
	bool GoToObjectId( int nId );
	void CenterViewsOn( const vt::map::Point_t &point );
	[[nodiscard]] QString GetCurrentMaterial() const;
	void SetCurrentMaterial( const QString &szMaterial );
	// Picks the current texture from the game's materials (the texture browser).
	void BrowseMaterial();
	[[nodiscard]] QString GetEntityClass() const;

	[[nodiscard]] const std::vector<vt::map::FaceRef_t> &GetHighlightedSides() const { return m_HighlightedSides; }
	[[nodiscard]] bool IsSecondarySides() const { return m_bSecondarySides; }
	[[nodiscard]] bool IsFaceMaskHidden() const { return m_bHideFaceMask; }
	// The Texture Application tool's faces.
	[[nodiscard]] const std::vector<vt::map::FaceRef_t> &GetSelectedFaces() const { return m_SelectedFaces; }
	void SetSelectedFaces( std::vector<vt::map::FaceRef_t> faces, bool bLiftFirst = false );
	void ToggleFace( const vt::map::FaceRef_t &face );
	// One step to undo: pfnEdit gets each selected face's side, its plane's normal and its points.
	void EditSelectedFaces( const QString &szName, const std::function<void( vt::map::Side_t &, const vt::map::Point_t &, const std::vector<vt::map::Point_t> & )> &pfnEdit );
	// Shift+T: the current texture (and, bValues, the sheet's values) onto the selected faces, or
	// every face of the selected objects when no face is.
	void ApplyCurrentTexture( bool bValues );
	// A material (and, bValues, the sheet's values) onto the selected faces, or every face of the
	// selected objects when no face is.
	void ApplyMaterial( const QString &szMaterial, bool bValues );
	// Face Edit's Mark: every shown face wearing the current texture selected.
	void MarkCurrentTexture();
	// A click on a face with the texture tool, in the sheet's mode (Lift, Select, Apply...).
	void ClickFace( const vt::map::FaceRef_t &face, Qt::KeyboardModifiers modifiers );
	// bValues: the sheet's values too; bScale: its scale alone, when not all of them.
	void ApplyToFace( const vt::map::FaceRef_t &face, bool bValues, bool bScale = false );
	// The select tool's right-click menu in a view, at a screen point: the object under the
	// cursor (selected first when it isn't) or the selection, and in 3D the face hit.
	void ShowObjectMenu( CMapView *pView, QPoint globalAt, std::optional<std::uint32_t> nObject, std::optional<vt::map::FaceRef_t> face = std::nullopt );
	// The block tool's right-click menu on its box (Hammer's other way to make the box a block),
	// in either kind of view.
	void ShowBlockMenu( QWidget *pView, QPoint globalAt );
	// Every shown entity of a class, selected.
	void SelectClass( const QString &szClass );
	// The Recent panel's model onto the selected entities (copied, with none).
	void ApplyModel( const QString &szModel );
	[[nodiscard]] CMapRecentPanel *GetRecent() const { return m_pRecent; }
	// What Object Properties' Browse lists for a key type ("sound", "particlesystem"), and the
	// skies skyname's box offers ("sky"); materials, sprites and models have browsers of their own.
	[[nodiscard]] QStringList KeyNames( const std::string &szType );
	// A key's value made into the file (and entry) its editor opens: OpenAssetRequested, or a
	// message saying what wasn't found.
	void OpenKeyAsset( MapAsset_t nAsset, const QString &szValue );
	void LoadPropertySounds( std::shared_ptr<const vt::vfs::CFileSystem> pFiles );
	void PlayPropertySound( const QString &szSound, std::optional<double> pitch, std::optional<double> volume );
	// A wave or soundscript entry as the game would play it; nullopt (with why) when there is
	// no game or nothing to play.
	std::optional<vt::sound::PlayRequest_t> SoundRequest( const QString &szSound, QString *pszWhy = nullptr );
	// The mounted game's files for sounds (after SoundRequest), and where sounds are heard.
	[[nodiscard]] const std::shared_ptr<const vt::vfs::CFileSystem> &GetSoundFiles() const { return m_pSoundFiles; }
	[[nodiscard]] vt::audio::CEngine::Output_t GetAudioOutput() const { return m_nAudioOutput; }
	// Walking runs the map's logic (Tools > Run the Map's Logic While Walking; QSettings
	// map/walkLogic, on unless turned off). A view that starts or stops a game says so here,
	// for the Game Log panel.
	[[nodiscard]] static bool IsWalkLogicOn();
	static void SetWalkLogicOn( bool bOn );
	void WalkGameChanged( class CMapGame *pGame );
	[[nodiscard]] class CMapGameLogPanel *GetGameLog() const { return m_pGameLog; }
	void StopPropertySound();
	[[nodiscard]] CMapFaceEdit &GetFaceEdit() { return *m_pFaceEdit; }
	// Tools > Building Generator: its panel, with the block tool's box (else the selection's
	// bounds); Create adds the template's brushes as one group in one undo step.
	void ShowBuildingGenerator();
	void CreateBuilding();
	// New Objects' toggle (kept in QSettings map/newObjectsKind), and the chosen kind made in
	// the block tool's box, as Enter does.
	[[nodiscard]] NewObjectKind_t GetNewObjectKind() const { return m_nNewObjectKind; }
	void SetNewObjectKind( NewObjectKind_t nKind );
	void CreateNewObject();
	// Tools > Terrain Generator: its panel, chosen in New Objects' toggle, and the block tool taken up:
	// the panel takes the block tool's box whenever it changes, and the views draw the ground over
	// it while the panel shows (Preview). Create adds the displacements, with the current texture,
	// as one group in one undo step.
	void ShowTerrainGenerator();
	// Tools > Height Map Converter…: the map's displacements (the selected ones, or all) or a
	// file written as a height map.
	void ShowHeightmapConverter();
	[[nodiscard]] const std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>> &GetTerrainLines() const { return m_TerrainLines; }
	// The Terrain Generator's control points while the views show them (to look at; the
	// spline tool lays them out): the block tool up with a box, the panel showing a landform
	// that takes them. Null otherwise.
	[[nodiscard]] const std::vector<vt::map::TerrainControlPoint_t> *GetTerrainControlPoints() const;
	// The panel's numbers made to suit its box and what is around it.
	void SuggestTerrain();
	// Walking as the game's player in the active 3D view, or the first one; false when no pane
	// shows one or there is nowhere to stand.
	bool Walk();
	// Made from the panel, kept in the map with its points; while the panel edits a terrain
	// made before, made again in place. False with a status message when it can't be.
	bool CreateTerrain();
	// A selected piece's terrain (one the map keeps) taken up: the panel holds it and the spline
	// tool lays out its points.
	bool EditTerrainOf( std::uint32_t nObject );
	[[nodiscard]] CMapTerrainPanel &GetTerrain() { return *m_pTerrain; }
	// Tools > Propper (Ctrl+Shift+P): its panel shown.
	void ShowPropper();
	[[nodiscard]] CMapPropperPanel &GetPropper() { return *m_pPropper; }
	// Opened from a .vmm: its submaps are instances, and saving asks for a VMF.
	[[nodiscard]] bool IsManifest() const { return m_szPath.endsWith( u".vmm", Qt::CaseInsensitive ); }
	// Opened from a compiled map (.bsp): its text read back (bsp/Decompile.h), edited as any
	// map, and saved as a VMF of its own (Save asks for one).
	[[nodiscard]] bool IsCompiled() const { return m_szPath.endsWith( u".bsp", Qt::CaseInsensitive ); }
	[[nodiscard]] CMapSprinklePanel &GetSprinkle() { return *m_pSprinkle; }
	// The Displacement tab's edits, each one undo step, on the selected faces (else every face
	// of the selected objects): displacements made at a power on four-sided faces, taken off,
	// sewn to each other and to plain faces among them, subdivided together, given noise along
	// their faces' normals, their alpha inverted, their power and elevation set.
	void CreateDisplacements( int nPower );
	void DestroyDisplacements();
	void SewDisplacements();
	void SubdivideDisplacements();
	void NoiseDisplacements( double flMin, double flMax );
	void InvertDisplacementAlpha();
	void SetDisplacementAttributes( int nPower, double flElevation, double flScale = 1.0, std::optional<int> nFlags = std::nullopt );
	// Face Edit's window while it is in one of its own (its panel's Own Window), else nothing.
	[[nodiscard]] QWidget *GetFaceEditWindow() const;
	// The displacements a brush paints: the selected faces', else the one under the mouse.
	[[nodiscard]] std::vector<vt::map::FaceRef_t> GetPaintFaces( const std::optional<vt::map::FaceRef_t> &under ) const;
	// A stroke's result (the painted copies, from pScene) made one undo step.
	void CommitDisplacements( const vt::map::CScene &scene, const std::vector<std::pair<vt::map::FaceRef_t, vt::map::DispInfo_t>> &painted, const QString &szName );
	// A material's texture size in texels (128 by 128 until it is read, as for a missing one).
	[[nodiscard]] std::array<int, 2> GetMaterialSize( std::uint32_t nMaterial ) const;
	// A 3D view changed how it draws (the card's drawing failed): software needs the textures decoded.
	void RendererChanged();

	// Map > Import Stripper Config: configs picked (from the game's addons/stripper) brought into
	// the map as one edit: adds as entities, modifies applied, filtered entities kept but hidden,
	// each kind in a visgroup under "Stripper: <config>".
	void ImportStripperConfig();
	// The same for these files, in order (global_filters.cfg first, as Stripper reads them).
	// false (with why in pMessage) when one can't be read or they change nothing.
	bool ImportStripperFiles( QStringList files, QString *pMessage = nullptr );

	// Autosave: the map as it would be saved, written to GetAutosavePath() (the timer's work).
	// false when there was nothing to write (not modified, a drag under way, a newer autosave
	// still offered) or it couldn't be written.
	bool Autosave();
	[[nodiscard]] QString GetAutosavePath() const;
	// A new map's tab takes over an autosave a crash left (MainWindow's recovery).
	void AdoptAutosave( const QString &szAutosave );
	// The bar offering an autosave newer than the map back: shown, Recover and Delete.
	[[nodiscard]] bool IsOfferingRecovery() const;
	void RecoverAutosave();
	void DeleteOfferedAutosave();

	// IEditorTab
	[[nodiscard]] QString GetTabTitle() const override;
	[[nodiscard]] QString GetSessionEntry() const override;
	[[nodiscard]] bool IsFromGame() const override { return m_bFromGame; }
	void StopWork() override;
	void GameChanged( const vt::vfs::CGameInfo *pGame ) override;
	[[nodiscard]] QUndoStack *GetUndoStack() const override;
	bool ConfirmClose() override;
	bool Save() override;
	bool SaveAs() override;

public:
	[[nodiscard]] QVariantMap GetSideState() const;
	void SetSideState( const QVariantMap &state );

protected:
	// The Face Edit window goes with the tab: hidden while another tab shows.
	void showEvent( QShowEvent *pEvent ) override;
	void hideEvent( QHideEvent *pEvent ) override;
	// A new palette (light or dark) draws the icons again in its text colour.
	void changeEvent( QEvent *pEvent ) override;
	// Enter in one of the side's boxes, which the box passes on once it has taken its value.
	void keyPressEvent( QKeyEvent *pEvent ) override;

signals:
	void SideStateChanged();
	void OpenInstanceRequested( const QString &szPath );
	void FacePickChanged( const QString &szKey );
	void StatusMessage( const QString &szText );
	// A material ("materials/x.vmt") to open in its editor: a model's, or the current texture's.
	void OpenModelMaterialRequested( const QString &szPath );
	// A key's value to open in its editor (Object Properties, the model and particle browsers):
	// the game file it is in, and the entry there (a particle system, a soundscape or
	// soundscript entry, a sky's name; empty for files that are the asset).
	void OpenAssetRequested( MapAsset_t nAsset, const QString &szFile, const QString &szEntry );
	// The tab's title changed (saved under another name, or modified).
	void TitleChanged();
	void CurrentMaterialChanged( const QString &szMaterial );
	void TextureGameChanged();
	void FogControllerChanged();
	void ScreenEffectChanged();
	// The 2D views' cut changed (the 2D Cut panel, or a handle dragged in a view).
	void Cut2DChanged();

private:
	void BuildToolBars();
	// The editor's icons: drawn in the palette's text colour or, with coloured icons, their own.
	// Tagged ones (an action's or a button's) are drawn again by RefreshIcons when either changes.
	[[nodiscard]] QIcon EditorIcon( MapIcon_t nIcon ) const;
	QIcon TagIcon( QObject *pObject, MapIcon_t nIcon );
	void RefreshIcons();
	// The Check for Problems tab's icon, with the last check's count on it.
	void UpdateProblemsTab();
	int m_nProblemErrors = 0;
	int m_nProblemWarnings = 0;
	bool m_bApplyingSideState = false;
	QVariantMap m_SideState;
	[[nodiscard]] QWidget *BuildNewObjects();
	[[nodiscard]] QWidget *BuildTexturePanel();
	void HighlightSides( const QString &szKey, const QString &szValue );
	// The entity classes and materials to pick from, once the map's game data is read.
	void FillNewObjects();
	void SyncMapCameras();
	// The 3D view's camera to save as the active one; none when it is where that one is.
	[[nodiscard]] std::optional<vt::map::Camera_t> ViewCameraToSave() const;
	void NoteSavedCameras();
	void FillPrefabs();
	void LoadSprinkleTypes();
	void FillPrefabObjects();
	void RepaintViews();
	void RepaintTools();
	void Loaded();
	void UpdateStatus();
	void UpdateGameStatus();
	void ResourcesArrived();
	// The clock moved on: animated materials drawn as they are now and the particle systems a
	// step further, while a textured 3D view shows them.
	void AnimateMaterials();
	void StartLighting();
	void LightingBaked();
	// An edit made a new scene: the views follow, and materials it brought in are read.
	void SceneEdited( const std::vector<std::uint32_t> &changed );
	void GoToBrush();
	void Paste( CMapView *pFrom );
	void SnapSelection();
	// The selection as the objects Align moves as one: each brush or point entity (by its
	// entity's object), each outermost group in Groups mode, each world solid otherwise.
	[[nodiscard]] std::vector<std::vector<std::uint32_t>> SelectionUnits() const;
	// The box round a unit as drawn: a prop's model where it is loaded.
	[[nodiscard]] vt::map::Box_t UnitBounds( const std::vector<std::uint32_t> &unit ) const;
	// One undo step moving each unit by its own offset.
	void MoveUnits( const std::vector<std::vector<std::uint32_t>> &units, const std::vector<vt::map::Point_t> &offsets, const QString &szName );
	void ShowProperties();
	// Object Properties brought forward when the selection takes an entity it hadn't.
	void FollowSelectionWithProperties();
	void TakePreferences();
	// The faces the Displacement tab works on, and one of its edits applied under a name.
	[[nodiscard]] std::vector<vt::map::FaceRef_t> GetFaceTargets() const;
	void EditDisplacementFaces( const QString &szName, const std::function<bool( std::vector<vt::map::DispFace_t> & )> &pfnEdit, const QString &szNothing );
	[[nodiscard]] bool NeedsDecodedTextures() const;
	void StartResources();
	// The camera kept between runs, per map file.
	void RememberCamera() const;
	[[nodiscard]] std::optional<vt::map::CViewCamera> RecallCamera() const;
	[[nodiscard]] QString GetCameraKey() const;
	[[nodiscard]] QString GetFileName() const;
	void PreferencesChanged();
	void SetKeyTip( QObject *pObject, const QString &szName, MapAction_t nAction );
	void RefreshKeyTips();
	[[nodiscard]] CMapPane *PaneOf( const CMapView *pView ) const;
	// The timer as Preferences says (on or off, how often).
	void UpdateAutosaveTimer();
	// After a load: the bar, when there is an autosave newer than the file.
	void OfferRecovery();
	// The autosave this tab wrote or recovered from, taken away (saved, or closed without saving).
	void RemoveAutosave();

	CMapDocument *m_pDocument = nullptr;
	std::unique_ptr<CMapRenderData> m_pRenderData;
	CMapResources *m_pResources = nullptr;
	CMapLighting *m_pLighting = nullptr;
	CMapParticles *m_pParticles = nullptr;
	std::shared_ptr<const CMapScreenEffect> m_pScreenEffect;
	bool m_bScreenEffectShown = false;
	QString m_szScreenEffectProblem;
	QTimer *m_pLightingTimer = nullptr;
	// What the last bake asked for was made from: the scene, the materials read (once they all
	// are), and the preferences that change a bake.
	std::shared_ptr<const vt::map::CScene> m_pLightingScene;
	const void *m_pLightingMaterials = nullptr;
	std::array<int, 8> m_LightingPreferences{};
	bool m_bLightingWhole = true; // the next bake lights everything, not only what an edit changed
	bool m_bLightingFresh = false; // and whatever was baked before (Bake Lighting)
	std::array<const void *, 5> m_LightingExtras{}; // the props, overlays and sprites, whole and in parts
	QString m_szPortalPath;
	QString m_szPath;
	QString m_szUnsavedName;
	bool m_bFromGame = false;
	// What the map was last loaded from, but its text: a recovery loads the autosave with it.
	CMapDocument::Source_t m_LastSource;
	QTimer *m_pAutosaveTimer = nullptr;
	QTimer *m_pAnimationTimer = nullptr;
	std::unique_ptr<CMapAnimations> m_pAnimations; // the models playing their sequences in the 3D views
	QElapsedTimer m_AnimationClock;
	float m_flAnimatedAt = 0.0f; // the clock's seconds at the last step
	QString m_szNewAutosaveKey;               // a new map's autosave name, once it has one
	std::unique_ptr<QLockFile> m_pAutosaveLock; // held while a new map's autosave is this tab's
	bool m_bAutosaveOurs = false;             // written or recovered by this tab: removed with it
	QWidget *m_pRecoveryBar = nullptr;
	QLabel *m_pRecoveryText = nullptr;
	QString m_szOfferedAutosave;
	MapViewSettings_t m_Settings;
	MapTool_t m_nTool = MapTool_t::MAP_TOOL_SELECT;
	MapTool_t m_nToolBeforeTexture = MapTool_t::MAP_TOOL_SELECT; // where Shift+A again goes back to
	MapEditMode_t m_nEditMode = MapEditMode_t::MAP_EDIT_MODE_RESIZE;
	bool m_bGizmo = true;
	QActionGroup *m_pGizmoModes = nullptr;
	MapGizmoMode_t m_nGizmoChosen = MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE;
	MapGizmoMode_t m_nGizmoMode = MapGizmoMode_t::MAP_GIZMO_MODE_TRANSLATE;
	bool m_bGizmoLocal = false;
	bool m_bWorldGridEdit = false; // the 3D views' gizmo is on the world grid
	std::optional<vt::map::Point_t> m_Pivot;        // where it was dragged to
	std::vector<std::uint32_t> m_PivotSelection;  // for this selection
	std::optional<vt::map::CViewCamera> m_RememberedCamera;
	CMapView *m_pActiveView = nullptr;
	std::optional<vt::map::Box_t> m_NewBox;
	std::optional<vt::map::Box_t> m_ParkedBox; // the block tool's, while another tool is in use
	std::optional<MapGridPlane_t> m_NewBoxPlane;    // the turned plane the box stands on, if any
	vt::map::PrimitiveView_t m_NewBoxView;
	std::optional<MapGridPlane_t> m_ParkedBoxPlane; // and the parked box's
	std::optional<vt::map::Box_t> m_NoBox;          // what GetNewBox gives for a turned box
	vt::map::Box_t m_LastBox{ { 0, 0, 0 }, { 64, 64, 64 } };
	std::optional<vt::map::Point_t> m_EntityMarker;
	std::optional<ClipLine_t> m_ClipLine;
	vt::map::ClipKeep_t m_nClipMode = vt::map::ClipKeep_t::CLIP_KEEP_FRONT;
	std::shared_ptr<const vt::map::CScene> m_pClipPreview; // the selection cut, drawn in white
	QLineEdit *m_pMaterial = nullptr;
	QComboBox *m_pRecentMaterials = nullptr;
	bool m_bHideFaceMask = false;
	std::vector<vt::map::FaceRef_t> m_HighlightedSides;
	bool m_bSecondarySides = false;
	QString m_szFacePickKey;
	std::vector<vt::map::Camera_t> m_LastCameras;
	int m_nLastActiveCamera = -1;
	std::vector<vt::map::PrefabLibrary_t> m_PrefabLibraries;
	QComboBox *m_pObjectCategory = nullptr;
	QComboBox *m_pPrefabLibrary = nullptr;
	QComboBox *m_pPrefabObjects = nullptr;
	QStackedWidget *m_pObjectChoices = nullptr;
	QComboBox *m_pOverlayKind = nullptr;
	QComboBox *m_pEntityClass = nullptr;
	MapVertexMode_t m_nVertexMode = MapVertexMode_t::MAP_VERTEX_MODE_BOTH;
	std::vector<vt::map::VertexRef_t> m_VertexHandles;
	QPointer<CMapEntityReport> m_pEntityReport;
	QPointer<CMapRadarDialog> m_pRadar;
	CMapCheckPanel *m_pCheck = nullptr;
	class CMapGameLogPanel *m_pGameLog = nullptr;
	CMapVisibility *m_pVisibility = nullptr;
	QComboBox *m_pPrimitive = nullptr; // the block tool's shape (Hammer's Objects box)
	QSpinBox *m_pSides = nullptr;      // its Faces box
	QCheckBox *m_pRandomYaw = nullptr; // the entity tool turns what it places a random way (Hammer++'s Random Yaw)
	QPointer<QDialog> m_pCompileDialog;
	// Face Edit where Preferences wants it: its window, or the side panel under Object Properties.
	void PlaceFaceEdit();
	// The side brought out if it was dragged shut.
	void OpenSide();
	// The cordon and box the cordon tool's box belongs to (the Cordons tab's pick when the tool
	// took it up).
	std::size_t m_nCordonPick = 0;
	std::size_t m_nCordonBoxPick = 0;
	// The map's cordons with the picked box set to box.
	[[nodiscard]] std::vector<vt::map::Cordon_t> CordonsWithBox( const vt::map::Box_t &box ) const;

	std::array<CMapPane *, 4> m_Panes{};
	CMapQuadSplitter *m_pSplitter = nullptr;
	std::vector<std::pair<QAction *, const bool *>> m_SettingActions; // toggles and what they show
	int m_nTextureSize = 1024;
	std::uint32_t m_nMaterialsRead = 0; // the scene's materials the resources were given
	std::string m_szSkyRead;            // the skyname the resources were started with
	QSplitter *m_pSidePanel = nullptr;
	CMapFilterControl *m_pFilter = nullptr;
	CMapProperties *m_pProperties = nullptr;
	CMapFaceEdit *m_pFaceEdit = nullptr;
	CMapBrushEdit *m_pBrushEdit = nullptr;
	CMapSprinklePanel *m_pSprinkle = nullptr;
	CMapSplineTool *m_pSplineTool = nullptr;
	CMapPhysicsTool *m_pPhysicsTool = nullptr;
	std::vector<std::uint32_t> m_FollowedEntities; // the entities the selection held, for Object Properties to follow
	CMapRecentPanel *m_pRecent = nullptr;
	CMapBuildingPanel *m_pBuilding = nullptr;
	CMapTerrainPanel *m_pTerrain = nullptr;
	std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>> m_TerrainLines; // the ground over the box, for the views
	QTimer *m_pTerrainLinesTimer = nullptr; // a moment after the first change of a run, not at each
	CTerrainJobs *m_pTerrainLinesJobs = nullptr; // the lines worked out off the window's thread
	bool m_bTerrainLinesAsked = false; // lines last asked of the thread (not "none")
	void AskTerrainLines();
	void UpdateTerrainLines();
	// The map as its players meet it, for looking around the terrain's box; built again after
	// an edit, when next asked for.
	std::shared_ptr<const vt::map::CScene> m_pTerrainWorldScene;
	std::unique_ptr<vt::map::CWalkWorld> m_pTerrainWorld;
	[[nodiscard]] std::optional<vt::map::TerrainSite_t> ProbeTerrainSite( const vt::map::Box_t &box );
	CMapPropperPanel *m_pPropper = nullptr;
	// The block tool's shape in its box (or the last one), from above and from the front, under
	// the Primitive and Faces boxes; drawn again a moment after the last change, not on every
	// step of a drag.
	CBuildingPreview *m_pPrimitivePreview = nullptr;
	QTimer *m_pPrimitivePreviewTimer = nullptr;
	void AskPrimitivePreview();
	void UpdatePrimitivePreview();
	NewObjectKind_t m_nNewObjectKind = NewObjectKind_t::NEW_OBJECT_KIND_PRIMITIVE;
	QButtonGroup *m_pNewObjectKinds = nullptr; // the toggle's buttons, by kind
	CMapProperties *m_pWorldProperties = nullptr; // Map Properties: the world's keys
	QWidget *m_pFaceEditHolder = nullptr; // Face Edit, folded under the Texture panel with the texture tool
	QToolButton *m_pFaceEditFold = nullptr; // its fold there
	CPanelColumn *m_pPanels = nullptr;    // the side's panels below the Filter Control
	std::vector<vt::map::FaceRef_t> m_SelectedFaces;
	CLoadingView *m_pLoading = nullptr;
	QActionGroup *m_pTools = nullptr;
	CMapToolHost *m_pToolHost = nullptr;
	// The bars' commands and the bars as they first come, until the host takes them.
	QList<QAction *> m_ToolBarActions;
	std::vector<MapToolBarSpec_t> m_ToolBarSpecs;
	QActionGroup *m_pModes = nullptr;
	QLabel *m_pStatusSelection = nullptr;
	QLabel *m_pStatusSize = nullptr;
	QLabel *m_pStatusCursor = nullptr;
	QLabel *m_pStatusZoom = nullptr;
	QLabel *m_pStatusGrid = nullptr;
	QLabel *m_pStatusGame = nullptr;
	std::map<std::string, QStringList> m_KeyNames; // KeyNames' lists, for the mount they came from
	const void *m_pKeyNamesFor = nullptr;
	vt::audio::CEngine::Output_t m_nAudioOutput = vt::audio::CEngine::Output_t::OUTPUT_DEVICE;
	std::shared_ptr<const vt::vfs::CFileSystem> m_pSoundFiles;
	std::unique_ptr<class CSoundPlayer> m_pPropertySound;
	std::map<std::string, vt::kv1::CNode> m_SoundScripts;
};
