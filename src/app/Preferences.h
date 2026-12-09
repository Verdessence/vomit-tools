//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The settings Edit > Preferences changes, kept in vomit-tools.nut (Squirrel tables read
//          as data, src/core/conf): written back as they change without touching the rest of
//          the file, and read again whenever the file (or one it includes) changes on disk. The
//          file also holds the map keys (binds / unbinds), file and tab rules (rules),
//          per-editor overrides (editor <- { sound = { ... } }) and the theme.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <QColor>
#include <QFont>
#include <QObject>
#include <QHash>
#include <QStringList>

class QFileSystemWatcher;
class QTimer;

#include "Graphics.h"
#include "SourceTools.h"
#include "conf/Conf.h"
#include "map/MapConstants.h"
#include "map/MapKeys.h"

// The text editors' colours (a config's or material's text): the desktop's, or a scheme of
// their own whatever the desktop's colours are.
enum class CodeScheme_t
{
	CODE_SCHEME_SYSTEM,
	CODE_SCHEME_GRUVBOX_DARK,
	CODE_SCHEME_GRUVBOX_DARK_HARD,
	CODE_SCHEME_GRUVBOX_LIGHT,
	CODE_SCHEME_COUNT
};

// The application's light or dark look: the desktop's, or one forced.
enum class ThemeScheme_t
{
	THEME_SCHEME_SYSTEM,
	THEME_SCHEME_LIGHT,
	THEME_SCHEME_DARK,
};

enum class FooterInfo_t
{
	FOOTER_INFO_FULL,
	FOOTER_INFO_VERSION,
	FOOTER_INFO_HIDDEN,
};

// Settings that aren't the map viewer's. The defaults are what a new install starts with.
struct GeneralPreferences_t
{
	GraphicsApi_t m_nGraphicsApi = GraphicsApi_t::GRAPHICS_API_AUTO;
	bool m_bSingleWindow = true;
	bool m_bReopenSession = true;
	bool m_bTabGroups = true;
	bool m_bAllTabGroups = true; // every kind's group in the strip, those without tabs too
	bool m_bEditorWindows = false; // each kind of editor in a window of its own
	bool m_bManifestReminder = true;
	bool m_bDiscordPresence = false; // what the app is doing shown on the user's Discord profile
	bool m_bDiscordShowFile = false; // and the tab open: its file and its editor's logo
	bool m_bDesktopFileChooser = true;
	bool m_bDebugLog = false;
	bool m_bSimpleInterface = false;
	FooterInfo_t m_nFooterInfo = FooterInfo_t::FOOTER_INFO_FULL;
	double m_flUiScale = 1.0; // the whole interface's size, from the next start
	ThemeScheme_t m_nThemeScheme = ThemeScheme_t::THEME_SCHEME_SYSTEM;
	QColor m_ThemeAccent;  // invalid: the desktop's
	QString m_szThemeStyle; // a Qt style ("Fusion"); empty: the desktop's
	// The app's own light or dark colours, not the desktop's palette (qt6ct, KDE): a platform
	// theme that hands Qt a palette of its own ignores the colour scheme otherwise.
	bool m_bThemeOwnPalette = false;
	CodeScheme_t m_nCodeScheme = CodeScheme_t::CODE_SCHEME_SYSTEM;
	QString m_szCodeFontFamily; // empty: the system's fixed font
	int m_nCodeFontSize = 0;    // points; 0: the system's
	bool m_bCodeCompletion = true;
	bool m_bMaterialVisual = true;
	bool m_bMaterialLive = true;
	bool m_bGridAnimatingAll = false;
	// Source tools (empty: found beside the game and in PATH) and Hammer's $bspdir.
	QString m_szStudiomdl;
	QString m_szBspzip;
	QString m_szVbsp;
	QString m_szVvis;
	QString m_szVrad;
	QString m_szGameExe;
	QString m_szBspDir;
	// Demo players muted for oneself, by Steam ID.
	QStringList m_MutedDemoPlayers;

	friend bool operator==( const GeneralPreferences_t &, const GeneralPreferences_t & ) = default;
};

// What an editor's own table can change (editor <- { sound = { code = { font_size = 12 } } }); unset parts
// follow the general setting.
struct CodeOverrides_t
{
	std::optional<CodeScheme_t> m_nScheme;
	std::optional<QString> m_szFontFamily;
	std::optional<int> m_nFontSize;
	std::optional<bool> m_bCompletion;

	friend bool operator==( const CodeOverrides_t &, const CodeOverrides_t & ) = default;
};

// A rule, [ "<effect>:<argument>", glob ]: a file whose path matches gets the effect. A glob with a '/' is
// matched against the whole path ('*' crossing folders), one without against the file name.
struct FileRule_t
{
	QString m_szEffect;   // "group", "editor"
	QString m_szArgument; // the group's or editor's name
	QString m_szGlob;

	friend bool operator==( const FileRule_t &, const FileRule_t & ) = default;
};

// How 2D views colour grouped objects (Hammer++ gives each group a colour of its own).
enum class MapGroupColors_t
{
	MAP_GROUP_COLORS_RANDOM, // a colour picked for each group, the same every time
	MAP_GROUP_COLORS_SAVED,  // the colour the map's file gives the group
	MAP_GROUP_COLORS_NONE,
};

// How textures are filtered in the 3D views (Hammer++'s Options: bilinear, trilinear, or
// anisotropic at 2 to 16 times).
enum class MapTextureFilter_t
{
	MAP_TEXTURE_FILTER_BILINEAR,
	MAP_TEXTURE_FILTER_TRILINEAR,
	MAP_TEXTURE_FILTER_ANISOTROPIC_2X,
	MAP_TEXTURE_FILTER_ANISOTROPIC_4X,
	MAP_TEXTURE_FILTER_ANISOTROPIC_8X,
	MAP_TEXTURE_FILTER_ANISOTROPIC_16X,
};

// What a selected model shows over everything in the 3D views, and in the 2D views instead of its
// picture: its edges, or its box. Hammer++ shows every model's edges.
enum class MapSelectedModels_t
{
	MAP_SELECTED_MODELS_PROPS, // the edges of props (prop_ entities), the box of other models
	MAP_SELECTED_MODELS_EDGES,
	MAP_SELECTED_MODELS_BOX,
};

// How the 3D view's camera shows in the 2D views.
enum class MapCamera2D_t
{
	MAP_CAMERA_2D_PYRAMID, // always, as a pyramid out to a rectangle the 3D view's shape
	MAP_CAMERA_2D_EYE,     // with the camera tool only, a circle at the eye and a dashed line ahead (Hammer++)
};

// The map settings' starting points (Preferences > Maps' buttons): vomit-tools' own, which are
// Hammer++'s but where the tool does more or Verd chose otherwise, and Hammer++'s as near as
// they go.
enum class MapPreset_t
{
	MAP_PRESET_VOMIT_TOOLS,
	MAP_PRESET_HAMMER_PLUS_PLUS,
};

// How Carve cuts the brushes it meets (map/Clip.h's CarveStyle_t, kept as a number).
enum class MapCarve_t
{
	MAP_CARVE_AUTO,      // slabs for a block or a wedge, a fan for anything else
	MAP_CARVE_HAMMER,    // by the carver's faces in turn, as Hammer does
	MAP_CARVE_BOX_FIRST, // by the carver's box first: no cut runs past it
	MAP_CARVE_FAN,       // one piece a face of the carver, fanning out round it (arch segments round a cylinder)
};

// How many samples an anisotropic filter takes at most; 1 for the others.
[[nodiscard]] int MapAnisotropy( MapTextureFilter_t nFilter );

// The colours the map views draw with (Preferences > Maps > Colours); Hammer++'s by default.
struct MapColors_t
{
	QColor m_Background = mapstyle::BACKGROUND;
	QColor m_Grid = mapstyle::GRID;
	QColor m_GridHighlight = mapstyle::GRID_10;
	QColor m_Grid1024 = mapstyle::GRID_1024;
	QColor m_GridBeyond = mapstyle::GRID_BEYOND;  // the grid past the map's size
	QColor m_Axis = mapstyle::AXIS;
	QColor m_Brush = mapstyle::BRUSH;
	QColor m_Entity = mapstyle::ENTITY;            // entities whose game data gives no colour
	QColor m_Invalid = mapstyle::INVALID;          // broken solids, in 2D and 3D
	QColor m_Vertex = mapstyle::VERTEX;
	QColor m_CenterHandle = mapstyle::CENTER_HANDLE;
	QColor m_Selection = mapstyle::SELECTION;      // 2D
	QColor m_SelectionFill = mapstyle::FILL_SELECTION;
	QColor m_ToolSelection = mapstyle::TOOL_SELECTION;
	QColor m_ToolHandle = mapstyle::TOOL_HANDLE;
	QColor m_ToolBlock = mapstyle::TOOL_BLOCK;
	QColor m_EntityMarker = mapstyle::ENTITY_MARKER;
	QColor m_Pivot = mapstyle::PIVOT;
	QColor m_Pointfile = mapstyle::POINTFILE;
	QColor m_Cordon = mapstyle::CORDON;
	QColor m_Camera = mapstyle::CAMERA;
	QColor m_Instance2D = mapstyle::INSTANCE_TINT; // instances' contents in 2D, when chosen
	QColor m_Background3D = mapstyle::BACKGROUND_3D;
	QColor m_Selection3D = mapstyle::SELECTION_3D;
	QColor m_SelectionEdge3D = mapstyle::SELECTION_EDGE_3D;
	QColor m_Instance = mapstyle::INSTANCE_TINT;   // the 3D views' tint of instances' contents
	QColor m_Model2D = mapstyle::MODEL_2D;         // models' edges in 2D, when in a colour of their own
	QColor m_Sphere = mapstyle::SPHERE_HELPER;     // sphere() helpers, when in a colour of their own
	QColor m_CameraEye = mapstyle::CAMERA_EYE;     // the camera tool's eye, when drawn as Hammer++'s

	friend bool operator==( const MapColors_t &, const MapColors_t & ) = default;
};

// The map viewer's settings (Preferences > Maps). The defaults are vomit-tools' preset;
// MapPresetPreferences gives Hammer++'s.
struct MapPreferences_t
{
	QString m_szDefaultPointEntity;
	QString m_szDefaultBrushEntity;
	QStringList m_Fgds; // game data, in order; empty: the game's Hammer configuration's
	int m_nTextureSize = 1024; // a texture's largest side, as read

	// The 3D views.
	double m_flFov = mapstyle::FOV; // horizontal, in degrees
	bool m_bFovHorPlus = true;      // the FOV is across a 4:3 frame of the view's height, wider views seeing more (Source's and Hammer++'s)
	// Textured Shaded's brightness of faces facing along x, y and z.
	double m_flFaceShadeX = mapstyle::FACE_SHADE[ 0 ];
	double m_flFaceShadeY = mapstyle::FACE_SHADE[ 1 ];
	double m_flFaceShadeZ = mapstyle::FACE_SHADE[ 2 ];
	// Faces turned the other way (toward -x, -y, -z): the same unless set apart (Hammer++'s are darker).
	double m_flFaceShadeBackX = mapstyle::FACE_SHADE[ 0 ];
	double m_flFaceShadeBackY = mapstyle::FACE_SHADE[ 1 ];
	double m_flFaceShadeBackZ = mapstyle::FACE_SHADE[ 2 ];
	double m_flSensitivity = mapstyle::MOUSE_SENSITIVITY; // mouse look
	double m_flForwardSpeed = mapstyle::MAX_FORWARD_SPEED;
	double m_flRenderDistance = mapstyle::FAR_PLANE;
	double m_flDetailDistance = mapstyle::DETAIL_DISTANCE; // detail.vbsp's sprites: how far they are drawn
	double m_flWheelStep = mapstyle::WHEEL_STEP; // units a wheel notch moves the camera
	double m_flPanScale = mapstyle::PAN_SCALE;   // units a pixel of right-drag moves it
	// Left and right held together move the camera in any tool: up and down the mouse goes
	// forward and back, across it goes sideways (level, never up or down). Off: Hammer's, only
	// with the camera tool or Space, and only forward and back.
	bool m_bBothButtonsStrafe = true;
	double m_flFarStep = mapstyle::FAR_PLANE_STEP; // keys 1 and 2
	MapTextureFilter_t m_nTextureFilter = MapTextureFilter_t::MAP_TEXTURE_FILTER_ANISOTROPIC_4X;
	double m_flSelectionTint = mapstyle::SELECTION_TINT; // how far selected faces go toward the selection colour
	double m_flInvalidTint = mapstyle::INVALID_TINT;     // and broken solids' toward the invalid one
	double m_flInstanceTint = mapstyle::INSTANCE_TINT_AMOUNT;
	double m_flLightmapGridShade = mapstyle::LIGHTMAP_GRID_SHADE; // 1: no checkerboard
	double m_flLightBrightness = 1.0;  // the lighting preview: light times this before it is shown
	int m_nLightBounces = 3;           // passes of light bounced between faces
	int m_nLightLuxels = 4;            // millions of luxels at most, else every other one (and so on)
	bool m_bLightHdr = true;           // as the game with HDR: the lights' HDR values, no overbright, auto exposure
	bool m_bFog = true;                // env_fog_controller's fog in the textured 3D views, as the game draws it (the Fog toggle's start)
	bool m_bLightOnly = false;         // the light alone, textures a plain grey (mat_fullbright 2)
	bool m_bLightPropShadows = true;   // prop_static's models cast shadows, as vrad's do
	bool m_bLightSmoothShadows = true; // shadow edges smoothed across their luxels, as vrad's -final
	bool m_bLightAutoBake = true;      // the preview bakes again by itself after edits (else on Bake Lighting, as Hammer++)
	bool m_bLightKeepBakes = true;     // earlier bakes are kept and found again: an undo, a setting put back, the map opened again (a file under the cache folder)
	bool m_bLightInRadius = false;     // bake only around the 3D camera (Hammer++'s Bake in Radius)
	double m_flLightRadius = 1024.0;   // and how far
	int m_nLightDelay = 250;           // milliseconds after an edit before baking (Hammer++'s update delay)
	int m_nLightSkySamples = 48;       // rays to the sky a sample, for its ambient (Hammer++'s visibility samples)
	double m_flLightMonitorGamma = 2.2; // the lighting preview's mat_monitorgamma (the game's brightness: 1.6 brightest, 2.6 darkest)
	bool m_bSkybox3D = true;
	bool m_bSkyFaces = true;         // sky faces show the map's sky; off, their tool texture
	bool m_bSky2D = true;            // the map's 2D sky behind everything in the textured 3D views
	bool m_bOriginAxes = true;       // the world's axes at 0 0 0 in the 3D views
	bool m_bPropertiesFollowSelection = true; // an entity newly selected brings Object Properties forward
	bool m_bPropertiesFitColumns = false;     // Object Properties' names and values share its width, cut short in the middle
	bool m_bPropertiesOutputsAsText = false;  // Object Properties' outputs as JSON text, not a list
	bool m_bPropertiesOutputsWrap = true;     // and that text wrapped at the box's width
	bool m_bAnimateModels = true;             // models play their looping sequences in the 3D views
	// The physics tool (Hammer++'s Physics Simulation box).
	double m_flPhysicsDrag = 5.0;      // how hard the left button pulls
	double m_flPhysicsBullet = 1000.0; // a right click's shot
	double m_flPhysicsExplode = 1000.0; // a middle click's explosion
	double m_flPhysicsGravityX = 0.0;  // units/s²
	double m_flPhysicsGravityY = 0.0;
	double m_flPhysicsGravityZ = -800.0;
	double m_flPhysicsAirDensity = 1.0;
	double m_flPhysicsTimeScale = 1.0;
	bool m_bPhysicsSleep = false;      // objects asleep until touched
	bool m_bPhysicsAutoMass = true;    // a prop's mass from its collision model
	bool m_bPhysicsPropsOnly = false;  // brushes stay
	bool m_bPhysicsNoSelfCollisions = true; // a ragdoll's parts pass through one another
	bool m_bPhysicsDrawMoving = false; // the collision models drawn
	bool m_bPhysicsDrawStatic = false;
	// Propper (Hammer++'s [DialogPropper], with its defaults; "$vmf" is the map's name).
	QString m_szPropperModelName = QStringLiteral( "propper/$vmf/mybrush" );
	bool m_bPropperSuffix = true;      // _0, _1… while the model's name is taken
	QString m_szPropperSourcePath = QStringLiteral( "modelsrc/propper/$vmf" );
	QString m_szPropperMaterialPath = QStringLiteral( "models/propper/$vmf" );
	QString m_szPropperPhysMesh = QStringLiteral( "$self" );
	QString m_szPropperClass = QStringLiteral( "prop_static" );
	QString m_szPropperSurfaceprop;
	double m_flPropperScaleX = 1.0;
	double m_flPropperScaleY = 1.0;
	double m_flPropperScaleZ = 1.0;
	QString m_szPropperMass;
	double m_flPropperSmoothAngle = 45.0;
	bool m_bPropperRelocate = true;
	bool m_bPropperRenameShaders = true;
	bool m_bPropperStripBumpmap = true;
	bool m_bPropperConcave = true;
	bool m_bPropperRemove2D = true;
	bool m_bPropperSkipNodraw = true;
	bool m_bPropperCreateEntity = true;
	bool m_bPropperMoveVisgroup = true;
	bool m_bPropperCastTextureShadows = true;
	bool m_bSprites = true;          // iconsprites and env_sprites drawn as such (else as boxes)
	bool m_bWireframeModels = true;  // props' edges in the wireframe view
	// Every entity drawn as a model outlines its model when selected, not only props.
	MapSelectedModels_t m_nSelectedModels = MapSelectedModels_t::MAP_SELECTED_MODELS_EDGES;
	double m_flGizmoPixels = mapstyle::GIZMO_PIXELS; // the gizmo's axes, on screen
	double m_flGizmoThickness = mapstyle::GIZMO_THICKNESS;
	int m_nGizmoAlpha = mapstyle::GIZMO_ALPHA;
	bool m_bGizmoFollowsHandles = true;
	bool m_bGizmoAll = false;

	// Editing.
	bool m_bArrowsNudge = true;      // arrow keys move the selection (Hammer++'s Nudge)
	bool m_bTextureLock = true;      // what a map opens with (Hammer++'s LockTextures)
	bool m_bScaleLock = false;       // and its ScaleLockTextures
	double m_flRotationSnap = mapstyle::ROTATION_SNAP; // degrees a handle's turn snaps to
	bool m_bPivot = true;            // what a map opens with (Hammer++'s Pivot): turns go about a point that can be moved
	MapCarve_t m_nCarve = MapCarve_t::MAP_CARVE_AUTO;
	bool m_bGroupCarve = true;       // a carved brush's pieces grouped (Hammer++'s GroupCarve)
	bool m_bShowDisplacementBrush = false; // show its ring in Select while the Displacement tab is open
	bool m_bOnePanel = false;        // the side shows the panel whose tab was picked alone, as Blender's tabs do
	bool m_bColoredIcons = false;    // the editor's icons each in a colour by what they are for, else in the text's
	bool m_bAutosave = true;         // a modified map is written to <map>.vmf.autosave now and then
	int m_nAutosaveMinutes = 5;      // how often
	// The keys (Preferences > Keys): a preset, or the user's own (map/MapKeys.h's settings list).
	MapKeyPreset_t m_nKeyPreset = MapKeyPreset_t::MAP_KEY_PRESET_HAMMER_PLUS_PLUS;
	QStringList m_CustomKeys;

	// The 2D views.
	bool m_bHideSmallGrid = true;
	bool m_bGridBeyond = false;      // the grid also past the map's size, in a colour of its own
	double m_flHideGridBelow = mapstyle::HIDE_GRID_BELOW_PIXELS;
	int m_nHighlightEvery = mapstyle::GRID_HIGHLIGHT_EVERY;
	bool m_bDrawVertices = true;
	bool m_bBrushKeepConcave = false;
	int m_nVertexSize = mapstyle::VERTEX_SIZE;
	int m_nVerticesFromPixels = mapstyle::VERTICES_FROM_PIXELS;
	bool m_bCenterHandles = true;
	bool m_bCenterHandlesOwnColor = true; // the × in the object's colour (Hammer++'s), else the centre handles' colour
	int m_nHandleSize = mapstyle::HANDLE_SIZE;
	int m_nHandleReach = mapstyle::HANDLE_REACH;
	int m_nCenterHandlesFromPixels = mapstyle::CENTER_HANDLES_FROM_PIXELS;
	int m_nNamesFromPixels = mapstyle::NAMES_FROM_PIXELS;
	bool m_bModels2D = true;
	bool m_bTexturedModels2D = true; // selected models as their textures, else as their edges (the rest always their edges)
	bool m_bModelColor2D = false;    // models' edges in the model colour (Hammer++'s cyan), else the entity's
	bool m_bSphereColor = false;     // sphere() helpers in their colour (Hammer++'s yellow, white handles), else the entity's
	MapCamera2D_t m_nCamera2D = MapCamera2D_t::MAP_CAMERA_2D_PYRAMID;
	int m_nModelsFromPixels = mapstyle::MODELS_FROM_PIXELS;
	bool m_bGroupColors = true;      // objects in their group's colour (and their visgroup's, when chosen)
	bool m_bVisgroupColors = false;  // objects in their first visgroup's colour (Hammer++ doesn't)
	bool m_bBrushColors = true;      // world brushes in their own editor colour (Hammer++'s), else the world brushes' colour
	MapGroupColors_t m_nGroupColors = MapGroupColors_t::MAP_GROUP_COLORS_SAVED;
	bool m_bInstanceColor2D = false; // instances' contents in a colour of their own, not the func_instance's
	int m_nCameraPixels = mapstyle::CAMERA_PIXELS;
	double m_flWheelZoom = mapstyle::WHEEL_ZOOM_STEP;
	double m_flKeyZoom = mapstyle::KEY_ZOOM_STEP;
	int m_nScrollStep = mapstyle::SCROLL_STEP_PIXELS;
	double m_flZoomSmallest = mapstyle::ZOOM_SMALLEST;
	double m_flZoomLargest = mapstyle::ZOOM_LARGEST;

	MapColors_t m_Colors;

	friend bool operator==( const MapPreferences_t &, const MapPreferences_t & ) = default;
};

// A preset's map settings: everything but the game data and default entities, which are the
// Hammer setup's and stay as they are.
[[nodiscard]] MapPreferences_t MapPresetPreferences( MapPreset_t nPreset );

class CPreferences : public QObject
{
	Q_OBJECT

public:
	[[nodiscard]] static CPreferences &Instance();
	// The interface's scale as the file has it, read before the application is made (Qt takes
	// its scale then, and only then). Needs the application's name set.
	[[nodiscard]] static double ReadStartupUiScale();

	// vomit-tools.nut: beside Qt's own settings file (VOMIT_TOOLS_CONFIG names another).
	[[nodiscard]] QString GetConfigPath() const;
	// Problems with the file as last read: "file:line: message".
	[[nodiscard]] const QStringList &GetConfigProblems() const { return m_ConfigProblems; }
	// Reads the file (and what it sources) again, as a change on disk does.
	void ReloadConfig();
	[[nodiscard]] const GeneralPreferences_t &GetGeneral() const { return m_General; }

	// The light or dark look, accent colour and Qt style, put onto the application.
	void ApplyTheme() const;

	// The rule for a file, if any: the group or editor a "rule" line gives its path.
	[[nodiscard]] QString RuleFor( const QString &szEffect, const QString &szPath ) const;
	// The editors "editor:<name>" blocks and editor rules can name.
	[[nodiscard]] static const QStringList &EditorNames();

	// The simple interface (CInterfaceMode shows it; it is kept here).
	[[nodiscard]] bool IsSimpleInterface() const { return m_General.m_bSimpleInterface; }
	void SetSimpleInterface( bool bSimple );

	// A Source tool's path as set (empty: found automatically), and Hammer's $bspdir.
	[[nodiscard]] QString GetSourceToolPath( SourceTool_t nTool ) const;
	void SetSourceToolPath( SourceTool_t nTool, const QString &szPath );
	[[nodiscard]] QString GetBspDir() const { return m_General.m_szBspDir; }
	void SetBspDir( const QString &szPath );

	[[nodiscard]] const QStringList &GetMutedDemoPlayers() const { return m_General.m_MutedDemoPlayers; }
	void SetDemoPlayerMuted( const QString &szSteamId, bool bMuted );

	// Whether every system in the particle editor's grid plays, rather than only the selected one.
	[[nodiscard]] bool IsGridAnimatingAll() const { return m_General.m_bGridAnimatingAll; }
	void SetGridAnimatingAll( bool bAll );

	// What the previews draw with. CGraphics reads it as the app starts, so a change takes effect
	// the next time.
	[[nodiscard]] GraphicsApi_t GetGraphicsApi() const { return m_General.m_nGraphicsApi; }
	void SetGraphicsApi( GraphicsApi_t nApi );

	// Whether files opened from outside (a file manager, the command line) join the window
	// already open rather than starting another.
	[[nodiscard]] bool IsSingleWindow() const { return m_General.m_bSingleWindow; }
	void SetSingleWindow( bool bSingle );

	// Whether saving a file the game's manifest doesn't list offers to add it.
	[[nodiscard]] bool IsManifestReminder() const { return m_General.m_bManifestReminder; }
	void SetManifestReminder( bool bRemind );
	[[nodiscard]] bool IsDiscordPresence() const { return m_General.m_bDiscordPresence; }
	void SetDiscordPresence( bool bOn );
	[[nodiscard]] bool IsDiscordShowFile() const { return m_General.m_bDiscordShowFile; }
	void SetDiscordShowFile( bool bOn );

	// Whether the files open at closing open again at the next start.
	[[nodiscard]] bool IsReopenSession() const { return m_General.m_bReopenSession; }
	void SetReopenSession( bool bReopen );

	// Whether the main window's tabs are grouped (by kind, or the user's groups) under a strip.
	[[nodiscard]] bool IsTabGroups() const { return m_General.m_bTabGroups; }
	[[nodiscard]] bool IsEditorWindows() const { return m_General.m_bEditorWindows; }
	void SetEditorWindows( bool bWindows );
	[[nodiscard]] double GetUiScale() const { return m_General.m_flUiScale; }
	void SetUiScale( double flScale );
	void SetTabGroups( bool bGroups );
	[[nodiscard]] bool IsAllTabGroups() const { return m_General.m_bAllTabGroups; }
	void SetAllTabGroups( bool bAll );

	[[nodiscard]] FooterInfo_t GetFooterInfo() const { return m_General.m_nFooterInfo; }
	void SetFooterInfo( FooterInfo_t nInfo );
	// The app's look: a Qt style by its name (empty: the desktop's), and light, dark or the
	// desktop's. Both take effect at once.
	void SetThemeStyle( const QString &szStyle );
	[[nodiscard]] const QString &GetThemeStyle() const { return m_General.m_szThemeStyle; }
	[[nodiscard]] ThemeScheme_t GetThemeScheme() const { return m_General.m_nThemeScheme; }
	[[nodiscard]] bool IsThemeOwnPalette() const { return m_General.m_bThemeOwnPalette; }
	void SetThemeOwnPalette( bool bOwn );
	// The style the desktop gave the app, before the settings' own.
	[[nodiscard]] static QString GetDesktopStyle();
	void SetThemeScheme( ThemeScheme_t nScheme );

	// Whether open and save windows are the desktop's own file chooser (the XDG portal's, on
	// Linux) rather than Qt's.
	[[nodiscard]] bool IsDesktopFileChooser() const { return m_General.m_bDesktopFileChooser; }
	void SetDesktopFileChooser( bool bDesktop );

	// Whether the debug log prints what goes on in the background (Advanced).
	[[nodiscard]] bool IsDebugLog() const { return m_General.m_bDebugLog; }
	void SetDebugLog( bool bOn );

	// The map viewer's: open maps take a change at once (their own toggles start over).
	[[nodiscard]] const MapPreferences_t &GetMapPreferences() const { return m_Map; }
	void SetMapPreferences( const MapPreferences_t &map );
	// Bumped at every change to the map preferences, for views that cache what they draw.
	[[nodiscard]] std::uint64_t GetMapRevision() const { return m_nMapRevision; }

	// Whether materials are edited as a list of parameters (else as their text).
	[[nodiscard]] bool IsMaterialVisual() const { return m_General.m_bMaterialVisual; }
	void SetMaterialVisual( bool bVisual );
	// Whether the material preview redraws at each edit made in the list (the text's always does).
	[[nodiscard]] bool IsMaterialLive() const { return m_General.m_bMaterialLive; }
	void SetMaterialLive( bool bLive );

	// The text editors': their colours, their font (the system's fixed one when its family is
	// empty) and whether they suggest words as they're typed. With an editor's name (as
	// EditorNames()), its own block's overrides come first.
	[[nodiscard]] CodeScheme_t GetCodeScheme( const QString &szEditor = {} ) const;
	void SetCodeScheme( CodeScheme_t nScheme );
	[[nodiscard]] QFont GetCodeFont( const QString &szEditor = {} ) const;
	[[nodiscard]] const QString &GetCodeFontFamily() const { return m_General.m_szCodeFontFamily; }
	[[nodiscard]] int GetCodeFontSize() const { return m_General.m_nCodeFontSize; } // points; 0: the system's
	void SetCodeFont( const QString &szFamily, int nSize );
	[[nodiscard]] bool IsCodeCompletion( const QString &szEditor = {} ) const;
	void SetCodeCompletion( bool bOn );

signals:
	void GridAnimationChanged( bool bAll );
	void MaterialEditingChanged();
	void MapPreferencesChanged();
	void TabGroupsChanged( bool bGroups );
	void EditorWindowsChanged( bool bWindows );
	// Discord's presence was turned on or off, or the file open shown or not.
	void DiscordChanged();
	void MutedDemoPlayersChanged();
	void CodeEditorChanged();
	void ThemeChanged();
	void SimpleInterfaceChanged( bool bSimple );
	void FooterInfoChanged( FooterInfo_t nInfo );
	void RulesChanged();
	void ConfigProblemsChanged();

private:
	CPreferences();

	// Reads the settings out of the config as it is, noting what can't be read.
	void ApplyConfig();
	// Writes one setting (by its key in the file) and saves.
	template <class Value_t>
	void Store( const char *pszKey, const Value_t &value );
	void StoreKeys();
	void SaveConfig();
	void WatchConfig();
	// The first run: the old settings (QSettings) written out as the file.
	void Migrate();

	vt::conf::CConfig m_Config;
	QString m_szConfigPath;
	QStringList m_ConfigProblems;
	QFileSystemWatcher *m_pWatcher = nullptr;
	QTimer *m_pReloadTimer = nullptr;
	GeneralPreferences_t m_General;
	QHash<QString, CodeOverrides_t> m_CodeOverrides; // by editor name
	std::vector<FileRule_t> m_Rules;
	MapPreferences_t m_Map;
	std::uint64_t m_nMapRevision = 0;
};
