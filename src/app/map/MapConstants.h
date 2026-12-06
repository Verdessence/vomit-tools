//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map views' look and feel, matched to Hammer++. Values marked "Hammer++ settings"
//          are its own defaults, from hammerplusplus_settings.ini; the rest were checked against
//          it by eye (docs/plan/hammer-check.md). Most are only defaults: Preferences > Maps
//          (MapPreferences_t) changes them.
//
//===========================================================================//
#pragma once

#include <array>
#include <string_view>

#include <cstdint>

#include <QColor>

namespace mapstyle
{

// Colours (Hammer++ settings, [Color]).
inline const QColor AXIS{ 0, 100, 100 };
inline const QColor GRID{ 60, 60, 60 };
inline const QColor GRID_10{ 115, 115, 115 };    // every GRID_HIGHLIGHT_EVERY lines, and every 64 units
inline const QColor GRID_1024{ 100, 50, 5 };
// The 3D grid over faces (P) and the world grid's plane (Shift+P): light, so it shows on dark and
// mid textures; the grid's lines, those every 64 units and those every 1024, with how far toward
// their colour each takes a face (or what is behind the plane).
inline constexpr float GRID_3D[ 3 ][ 4 ] = { { 1.0f, 1.0f, 1.0f, 0.22f }, { 1.0f, 1.0f, 1.0f, 0.45f }, { 1.0f, 0.6f, 0.15f, 0.6f } };
inline const QColor GRID_BEYOND{ 35, 35, 75 }; // past the FGD's @mapsize, when shown (not Hammer++'s)
inline const QColor BACKGROUND{ 0, 0, 0 };
inline const QColor BRUSH{ 255, 255, 255 };
inline const QColor ENTITY{ 220, 30, 220 };
inline const QColor SELECTION{ 255, 0, 0 };
inline const QColor VERTEX{ 255, 255, 255 };
inline const QColor CENTER_HANDLE{ 255, 255, 0 }; // the × on every object, when not in the object's own colour
inline const QColor TOOL_HANDLE{ 255, 255, 255 };
inline const QColor TOOL_SELECTION{ 255, 255, 0 };
inline const QColor TOOL_BLOCK{ 255, 255, 255 };  // the block tool's box
inline const QColor ENTITY_MARKER{ 0, 255, 0 };   // the entity tool's marker (Verd: green in Hammer++)
inline const QColor PIVOT{ 255, 255, 255 };       // RotationPivot: the point turns are about
inline const QColor POINTFILE{ 255, 0, 0 };       // a leak's line, as Hammer draws it
inline const QColor CORDON{ 255, 0, 0 };          // the cordon's box, Hammer's thick red line
inline constexpr std::string_view CORDON_MATERIAL = "TOOLS/TOOLSSKYBOX"; // the walls that seal a cordoned compile
inline constexpr double ROTATION_SNAP = 15.0;      // Hammer++'s RotationDegreeSnap
inline const QColor BACKGROUND_3D{ 30, 30, 30 };
inline const QColor SELECTION_3D{ 220, 0, 0 };
inline const QColor SELECTION_EDGE_3D{ 255, 255, 0 };
inline const QColor FILL_SELECTION{ 255, 255, 255, 54 }; // Hammer++'s: about a fifth of white over selected brushes
// Broken solids: red edges over everything (2D and 3D), and red-tinted faces.
inline const QColor INVALID{ 255, 0, 0 };
inline constexpr float INVALID_TINT = 0.5f;
// Func_instance's VDC article: instances are drawn with an orange tint by default.
inline const QColor INSTANCE_TINT{ 255, 140, 0 };
inline constexpr float INSTANCE_TINT_AMOUNT = 0.0f; // how much of it the contents take (Hammer++ tints none)
inline constexpr float SELECTION_TINT = 0.1f;        // how far selected faces go toward SELECTION_3D (Hammer++ barely tints them)

// 2D views (Hammer++ settings, [View2D]).
inline constexpr int GRID_DEFAULT_SIZE = 64;
inline constexpr int GRID_HIGHLIGHT_EVERY = 8; // GridHighSpec
inline constexpr int HANDLE_SIZE = 8;          // [General] HandleSize is 5 in Hammer++; too small to hit on today's screens (Verd)
inline constexpr int HANDLE_REACH = 4;         // pixels round a handle that still take the mouse
inline constexpr double HIDE_GRID_BELOW_PIXELS = 4.0; // HideSmallGrid
inline constexpr int GRID_SMALLEST = 1;
inline constexpr int GRID_LARGEST = 512;
inline constexpr double WORLD_LIMIT = 16384.0;    // where the grid and scrolling stop without an FGD @mapsize (Source's own limit)
inline constexpr double ZOOM_SMALLEST = 0.004;    // pixels per unit: the whole +/-16384 in about 130 pixels
inline constexpr double ZOOM_LARGEST = 512.0;
inline constexpr double ZOOM_SMALLEST_HAMMER = 0.013; // Hammer++'s furthest
inline constexpr double WHEEL_ZOOM_STEP = 1.2;    // per wheel notch
inline constexpr double KEY_ZOOM_STEP = 1.2;      // numpad +/-, as a wheel notch in Hammer++
inline constexpr int SCROLL_STEP_PIXELS = 64;     // arrow keys
inline constexpr int VERTEX_SIZE = 2;             // DrawVertices dots, in pixels
inline constexpr int VERTICES_FROM_PIXELS = 8;    // on brushes at least this big
inline constexpr int CENTER_HANDLES_FROM_PIXELS = 15; // the × on objects at least this big
inline constexpr int MODELS_FROM_PIXELS = 24;     // models drawn in 2D when at least this big
inline constexpr int NAMES_FROM_PIXELS = 16;      // entity names shown once 16 units are this many pixels (zoom 1)
// The 3D view's camera, drawn in the 2D views as Blender draws one: a pyramid from the eye to a
// rectangle the shape of the 3D view, with a triangle on top for which way is up.
inline const QColor CAMERA{ 255, 0, 0 };
inline constexpr int CAMERA_PIXELS = 48;          // from the eye to the rectangle
// Hammer++'s instead, with the camera tool only: a circle at the eye and a dashed line ahead.
inline const QColor CAMERA_EYE{ 0, 255, 255 };
// Hammer++ draws models' edges in 2D in a colour of their own, and sphere() helpers yellow.
inline const QColor MODEL_2D{ 0, 200, 255 };
inline const QColor SPHERE_HELPER{ 255, 255, 0 };

// The 3D view's overlay: the axes gizmo in the corner (Hammer++ settings: GizmoCameraAxes=1) and
// the statistics' backing.
inline const QColor AXIS_X{ 255, 64, 64 };
inline const QColor AXIS_Y{ 64, 255, 64 };
inline const QColor AXIS_Z{ 64, 128, 255 };
// Check for Problems' errors and warnings, in the other editors' issue colours (KvCard's).
inline const QColor PROBLEM_ERROR{ 220, 50, 50 };
inline const QColor PROBLEM_WARNING{ 235, 160, 20 };
// The physics tool's collision models drawn as lines: what moves orange, what it hits blue.
inline const QColor PHYSICS_MOVING_EDGES{ 255, 150, 40 };
inline const QColor PHYSICS_STATIC_EDGES{ 80, 160, 255, 150 };
inline constexpr double ORIGIN_AXIS_LENGTH = 64.0; // the world axes at 0 0 0 in the 3D views, in units
inline constexpr double ORIGIN_AXIS_WIDTH = 2.0;   // and their lines' width in pixels
inline constexpr double ENTITY_AXIS_LENGTH = 24.0;  // a point entity's own axes in the 3D views (forward; the others half), in units
inline constexpr double ENTITY_AXIS_RANGE = 2048.0; // drawn for entities this near the camera
inline const QColor LIGHT_AIM{ 255, 220, 64 };      // where a light shines, as the compile reads its keys
inline constexpr std::uint8_t INVISIBLE_ENTITY_ALPHA = 72; // what the game doesn't draw, faintly in the editor
// A map's particle systems are simulated only where a 3D view looks: within its field of view
// widened by this (degrees, for a system's own size), or nearer than this (units).
inline constexpr double PARTICLE_SIGHT_MARGIN = 20.0;
inline constexpr double PARTICLE_SIGHT_NEAR = 512.0;
// The visibility preview's wireframe colours, after mat_wireframe's: world brushes, models,
// displacements, sprites, overlays and decals; hint and skip brushes and what only the editor
// shows have none in the game.
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_WORLD{ 255, 64, 255 };
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_MODEL{ 0, 255, 255 };
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_DISPLACEMENT{ 0, 255, 0 };
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_SPRITE{ 0, 255, 0 };
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_DECAL{ 255, 255, 0 };
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_HINT{ 255, 140, 0 };
inline constexpr std::array<std::uint8_t, 3> WIREFRAME_EDITOR_ONLY{ 110, 110, 110 };
inline constexpr double ENTITY_LABEL_RANGE = 1536.0; // entities' names shown this near the camera in the 3D views
inline constexpr int ENTITY_LABEL_MAX = 256;         // and at most this many, the nearest
inline constexpr int ENTITY_LABEL_SETTLE_MS = 150;   // the camera this still before they are traced again
inline const QColor ENTITY_LABEL_BACK{ 0, 0, 0, 150 };
inline const QColor ENTITY_LABEL_NAME{ 255, 220, 120 }; // the targetname, under the classname
inline constexpr int GIZMO_SIZE = 28;             // the axes' length in pixels
inline constexpr double GIZMO_PIXELS = 140.0;     // the selection gizmo's axes, on screen (Verd: bigger)
inline constexpr double GIZMO_THICKNESS = 1.0;    // [General] GizmoThiccness: times our lines' widths
inline constexpr int GIZMO_ALPHA = 255;           // [General] GizmoAlpha
inline constexpr double GIZMO_SLACK = 12.0;       // how near the mouse must be to an axis
inline constexpr int GIZMO_MARGIN = 14;           // from the bottom left corner
inline const QColor OVERLAY_BACKING{ 0, 0, 0, 150 };
// Brush Edit's parts, as Blender's edit mode shows a mesh: the parts of the kind picked in the
// part colour, the faces a faint tint under them, what is selected red.
inline const QColor BRUSH_EDIT_PART{ 255, 230, 100 };
inline const QColor BRUSH_EDIT_EDGE{ 255, 230, 100, 170 };
inline const QColor BRUSH_EDIT_FACE{ 255, 230, 100, 30 };
inline const QColor BRUSH_EDIT_SELECTED{ 255, 80, 70 };
inline const QColor BRUSH_EDIT_SELECTED_FILL{ 255, 80, 70, 60 };

// 3D view (Hammer++ settings, [View3D]).
inline constexpr float FOV = 90.0f;               // horizontal, in degrees (across a 4:3 frame when Hor+)
inline constexpr float NEAR_PLANE = 4.0f;
inline constexpr float FAR_PLANE = 32768.0f;      // ClippingPlane: the render distance
inline constexpr float FAR_PLANE_STEP = 1.25f;    // keys 1 and 2
inline constexpr float MODEL_DISTANCE = 32768.0f;
inline constexpr float DETAIL_DISTANCE = 2048.0f; // detail sprites (the game's cl_detaildist is 1200); each doubling costs about four times as much a frame
inline constexpr float MOUSE_SENSITIVITY = 0.4f;  // degrees per pixel
inline constexpr float MAX_FORWARD_SPEED = 1000.0f; // units a second
inline constexpr float MAX_SPEED_TIME = 0.5f;     // seconds to reach it
inline constexpr float WHEEL_STEP = 64.0f;        // units a wheel notch moves the camera
inline constexpr float PAN_SCALE = 1.0f;          // units a pixel of right-drag moves
inline constexpr float FACE_SHADE[ 3 ] = { 0.65f, 0.8f, 1.0f }; // textured shaded: by facing X, Y, Z
inline constexpr float FACE_SHADE_HAMMER[ 3 ] = { 0.945f, 0.89f, 1.0f }; // Hammer++'s, read off its pictures
// Hammer++'s faces turned toward -x and -y, about 0.8: its four readings fit 0.8 plus a light
// from (0.145, 0.09, 0.2), which leaves -z at 0.8 as well (that one unconfirmed).
inline constexpr float FACE_SHADE_HAMMER_BACK[ 3 ] = { 0.8f, 0.8f, 0.8f };
inline constexpr float LIGHTMAP_GRID_SHADE = 0.75f; // the lightmap grid's darker squares: how bright

} // namespace mapstyle
