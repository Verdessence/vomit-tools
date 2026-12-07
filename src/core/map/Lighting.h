//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The lighting preview: the map's light entities read as vrad reads them, and their
//          light worked out on every luxel of the faces (shadows traced through the solids,
//          the sky's sun and ambient through its sky faces, then light bounced between faces).
//          The result is a lightmap atlas both renderers sample, so the graphics card and the
//          software views show the same light.
//
//===========================================================================//
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <span>
#include <string_view>
#include <vector>

#include "map/Geometry.h"
#include "map/Map.h"
#include "map/Materials.h"
#include "map/Mesh.h"
#include "map/Scene.h"
#include "util/Vec3.h"

namespace vt::map
{

enum class LightType_t
{
	LIGHT_TYPE_POINT,       // light
	LIGHT_TYPE_SPOT,        // light_spot
	LIGHT_TYPE_SUN,         // light_environment's direct light, through the sky faces
	LIGHT_TYPE_SKY_AMBIENT, // light_environment's ambient, from every sky face in view
	LIGHT_TYPE_SURFACE,     // a texture light's piece of a face (lights.rad): out of the face only
};

// A light as vrad works with it. Intensities are linear, in vrad's units (255 lights a face
// facing the light fully).
struct Light_t
{
	LightType_t m_nType = LightType_t::LIGHT_TYPE_POINT;
	Point_t m_Origin{};
	Point_t m_Direction{ 0, 0, -1 }; // the way the light travels (spots and the sun)
	CVec3 m_vecIntensity;
	// Falloff: the light is divided by constant + linear d + quadratic d².
	double m_flConstant = 0.0;
	double m_flLinear = 0.0;
	double m_flQuadratic = 1.0;
	double m_flCapDistance = 1.0e22; // the falloff stops changing past here
	double m_flFadeStart = 0.0;      // faded to nothing between these (when end > start)
	double m_flFadeEnd = -1.0;
	// Spots: cosines of the inner and outer cones, and the focus between them.
	double m_flInnerCos = 1.0;
	double m_flOuterCos = 1.0;
	double m_flExponent = 0.0;
	double m_flSunSpread = 0.0;      // the sun's size: the sine of SunSpreadAngle
	double m_flReach = 1.0e22;       // past here it adds nothing worth drawing
	std::uint32_t m_nEntity = 0;
	// Named or styled (vrad puts its light on a page of its own): it doesn't bounce, and props'
	// light is baked with it off.
	bool m_bNamed = false;
	std::uint32_t m_nFace = ~0u;     // a surface light's face in the bake, which it doesn't light
};

// The lights of the map's entities that vrad bakes: light, light_spot (and light_glspot) and the
// first light_environment (its sun and its ambient). Named lights that start dark give none.
// bHdr reads the _lightHDR values where they are set, as an HDR compile does.
[[nodiscard]] std::vector<Light_t> ReadLights( const CMap &map, bool bHdr = false );
// The way a light points, from its keys as vrad reads them: "angle" (-1 up, -2 down) or the yaw
// of "angles", and "pitch" unless it is 0, else the pitch of "angles" (positive points up).
[[nodiscard]] Point_t LightDirection( const Entity_t &entity );
// A light's "_light"-style value: "r g b brightness" (or "r g b", or one value), gamma 2.2 made
// linear and scaled by the brightness, as vrad reads it; nullopt when it isn't one.
[[nodiscard]] std::optional<CVec3> ParseLightValue( std::string_view szValue );
// The falloff that makes a light half as bright at d50 and 1/256 as bright at d0, vrad's
// _fifty_percent_distance and _zero_percent_distance: constant, linear and quadratic.
[[nodiscard]] std::array<double, 3> FalloffForDistances( double d50, double d0 );
// How much of a light reaches flDistance (1 at the light for 50%/0% lights), fade included.
[[nodiscard]] double LightFalloff( const Light_t &light, double flDistance );
// A point and spot light's share for a point facing normal, before shadows: intensity, falloff,
// the spot's cone and the angle it lands at.
[[nodiscard]] CVec3 PointLightAt( const Light_t &light, Point_t point, Point_t normal );

// A texture light, from a RAD file (lights.rad, <map>.rad): what a face with this material gives
// off, as a "_light" value (LDR and, when given, HDR).
struct TexLight_t
{
	CVec3 m_vecLdr;
	std::optional<CVec3> m_Hdr;
};

// The RAD file rules the bake uses: texture lights and the materials that cast no shadow
// ("noshadow"), by material name in lower case. Later files' rules replace earlier ones.
struct RadRules_t
{
	std::map<std::string, TexLight_t, std::less<>> m_TexLights;
	std::set<std::string, std::less<>> m_NoShadow;
};

// Reads a RAD file's rules into rules: "material r g b brightness [hdr r g b brightness]",
// "noshadow material", "ldr:" and "hdr:" prefixes (a line with both is ignored), and VRAD++'s
// "//" comments.
void ParseRadFile( std::string_view szText, RadRules_t &rules );

// env_fog_controller's fog as the game draws it.
struct Fog_t
{
	CVec3 m_vecColor{ 1, 1, 1 };   // 0-1, as written (gamma)
	CVec3 m_vecColor2{ 1, 1, 1 };  // blended to by the view's direction (fogblend)
	Point_t m_Direction{ 1, 0, 0 };
	bool m_bBlend = false;
	double m_flStart = 0.0;
	double m_flEnd = 1.0;
	double m_flMaxDensity = 1.0;
	bool m_bRadial = false;        // by the distance from the eye, else along the view
};

// An env_fog_controller: its fog, whether it starts on (fogenable), and what names it.
struct FogController_t
{
	std::size_t m_nEntity = 0; // in map.m_Entities
	int m_nId = 0;             // the entity's id
	std::string m_szName;      // its targetname; empty when it has none
	bool m_bEnabled = false;
	Fog_t m_Fog;
};
// Every env_fog_controller, on at the start or not, in the map's order.
[[nodiscard]] std::vector<FogController_t> ReadFogControllers( const CMap &map );
// The fog of the controller with that entity id; with nId 0 (or none such), the first that
// starts with fog on.
[[nodiscard]] std::optional<Fog_t> ReadFog( const CMap &map, int nId = 0 );

// What the map's env_tonemap_controller starts with: the inputs a logic_auto's OnMapSpawn sends
// it (SetAutoExposureMin/Max, SetBloomScale), else the game's own values (mat_autoexposure_min
// and _max: 0.5 and 2; bloom 1).
struct Tonemap_t
{
	float m_flExposureMin = 0.5f;
	float m_flExposureMax = 2.0f;
	float m_flBloomScale = 1.0f;
	bool m_bController = false; // the map has an env_tonemap_controller
};
[[nodiscard]] Tonemap_t ReadTonemap( const CMap &map );

// What lighting needs of a material.
struct LightMaterial_t
{
	bool m_bLit = true;     // gets a lightmap (not a tool texture, the sky, or unlit)
	bool m_bBlocks = true;  // stops light (opaque and solid, as vrad's MASK_OPAQUE)
	bool m_bSky = false;    // the sun and the sky's ambient come through it
	CVec3 m_vecReflectivity{ 0.5f, 0.5f, 0.5f }; // how much light it bounces (the VTF's)
	bool m_bKnown = false;  // from the material's VMT, not guessed from its name
	std::array<int, 2> m_TextureSize{ 0, 0 }; // the base texture's, for texture lights' brightness
};

[[nodiscard]] LightMaterial_t DescribeLightMaterial( const MaterialInfo_t &info, std::array<float, 3> reflectivity, std::array<int, 2> textureSize = {} );
// For a material not read (yet, or without a game): from its name, Valve's tool textures known.
[[nodiscard]] LightMaterial_t GuessLightMaterial( std::string_view szName );

class CLighting;
struct BakeTracers_t;

struct LightingOptions_t
{
	bool m_bHdr = false;
	int m_nBounces = 3;           // at most this many passes when converging, else exactly this many
	bool m_bConverge = true;      // the passes not made estimated from the last two (as vrad bounces until it settles)
	bool m_bSmoothShadows = true; // luxels on a shadow's edge lit as the mean across them (as vrad's -final), not at their middle alone
	int m_nSkySamples = 48;       // rays toward the sky per sample, for its ambient
	int m_nSkySpacing = 2;        // the sky's ambient is gathered every this many atlas texels, then smoothed
	int m_nBounceSamples = 32;    // rays gathering bounced light per sample
	int m_nBounceSpacing = 4;     // and bounced light every this many
	std::size_t m_nMaxLuxels = std::size_t{ 4 } << 20; // more than this: every other luxel, and so on
	int m_nMinLuxelStep = 1;      // a power of two: every this many luxels at the finest (the draft's)
	// Only what lies within m_flRadius of m_Centre is lit (Hammer++'s Bake in Radius); the rest
	// still casts shadows and is left unlit. 0: everything.
	Point_t m_Centre{};
	double m_flRadius = 0.0;
	// Called now and then from the baking thread: how far along (0-100) and at what.
	std::function<void( int nPercent, std::string_view szStage )> m_pfnProgress;
	const std::atomic<bool> *m_pCancel = nullptr; // set from another thread to stop early
	RadRules_t m_Rad;             // texture lights and noshadow materials
	// Called from the baking thread with the direct light alone, before the bounces, to show
	// something sooner.
	std::function<void( std::shared_ptr<const CLighting> )> m_pfnPartial;
	// A bake of the same map with the same settings, from before an edit: only what the edit
	// can have changed is lit again, and the rest keeps that bake's light. What changed is found
	// from what the bake recorded of its faces (CLighting::m_Baked): the boxes of the faces that
	// moved, came or went. A face is lit again when it is near one of those boxes (the sky's
	// ambient and bounced light change there), or when one lies between it and a light or the
	// sun (a shadow may have moved across it). Bounced light onto those faces is gathered from
	// what all the faces hold, the kept ones' as they were. A light that moved, came, went or
	// changed lights again what it reaches (where it was and where it is). Another sun or sky,
	// other instances or another luxel step than that bake's: everything is baked, as without
	// one.
	// Such a bake goes chunk by chunk, each lit through (direct, sky, a bounce) before the
	// next, nearest m_ViewPoint first, and hands m_pfnPartial what it has so far now and then
	// (CLighting::m_bUnfinished): the next bake can start from that as well, and lights only
	// what this one hadn't reached yet beside what its own edit changed.
	std::shared_ptr<const CLighting> m_pPrevious;
	// Earlier bakes of this map, whatever it looked like then (kept by whoever asks, or read
	// from a file: ReadLighting). One that read just what this bake reads (the same faces,
	// lights, options and props' shadows) is handed back as it is, nothing baked: an undo, a
	// setting put back. Else, when one made with the same options differs from this map by
	// less than m_pPrevious does (or there is none, and it differs in under a tenth of the
	// faces), the bake starts from that one instead.
	std::vector<std::shared_ptr<const CLighting>> m_Cache;
	std::optional<Point_t> m_ViewPoint; // where the map is looked at from; none: in the faces' order
	// A whole bake of a big map (m_nDraftMinLuxels or more) bakes a coarse draft first (the
	// luxel step doubled twice or more, two bounces, few rays) and hands it to m_pfnPartial,
	// so the map shows its light, bounces and all, in a fraction of the time; the whole bake
	// then takes its place (without its direct light alone, which would look worse than the
	// draft). Nothing changes for a bake after an edit, or one found among m_Cache.
	bool m_bDraftFirst = false;
	std::size_t m_nDraftMinLuxels = std::size_t{ 256 } << 10;
	std::size_t m_nChunkLuxels = std::size_t{ 1 } << 15; // faces go into a chunk until they have this many luxels
	int m_nPartialMs = 750;             // what is done so far is handed over no more often than this
};

// Where a face's luxels are in the atlas. Luxel (u, v) of the face is atlas texel
// (m_nX + (u - m_flMinU) / step, m_nY + (v - m_flMinV) / step).
struct LightmapRect_t
{
	int m_nX = 0;
	int m_nY = 0;
	int m_nWidth = 0;
	int m_nHeight = 0;
	float m_flMinU = 0.0f;
	float m_flMinV = 0.0f;
	float m_flMaxU = 0.0f; // the face's luxel extent as it was baked
	float m_flMaxV = 0.0f;
	CVec3 m_vecFirst;      // its first corner as it was baked, to tell a face that moved
};

// Per vertex, how the renderers light it: [3] says how, and the rest what with.
inline constexpr float LIGHT_KIND_NONE = 0.0f;       // not lit yet: the shaded look
inline constexpr float LIGHT_KIND_LIGHTMAP = 1.0f;   // [0], [1]: where its light is in the atlas, in texels
inline constexpr float LIGHT_KIND_VERTEX = 2.0f;     // [0]-[2]: the light itself (linear, 1 fully lit)
inline constexpr float LIGHT_KIND_FULLBRIGHT = 3.0f; // drawn as it is: tool textures, as in Hammer++
using LightVertex_t = std::array<float, 4>;
inline constexpr LightVertex_t LIGHT_VERTEX_NONE{ 0.0f, 0.0f, 0.0f, LIGHT_KIND_NONE };

// What else a bake lights beside the faces.
struct LightingExtras_t
{
	std::vector<std::shared_ptr<const CMapMesh>> m_Props;    // models placed in the world (map/Props.h); prop_static's cast shadows
	std::vector<std::shared_ptr<const CMapMesh>> m_Overlays; // overlays and decals on the faces (map/Overlay.h)
	std::vector<std::pair<std::uint32_t, Point_t>> m_Points; // objects lit as a whole, at a point (sprites)
	bool m_bPropShadows = true;
};

// How long one stage of a bake took, for the Lighting panel and the debug log.
struct BakeStage_t
{
	std::string m_szName;
	double m_flMs = 0.0;
};

// A finished bake. Texels are linear light over 255 (1: a fully lit face), as half floats in RGBA
// order, so the graphics card takes them as they are.
class CLighting
{
public:
	int m_nWidth = 0;
	int m_nHeight = 0;
	int m_nStep = 1;                         // luxels per atlas texel, each way
	std::vector<std::uint16_t> m_Texels;     // RGBA half floats, row by row
	std::map<FaceRef_t, LightmapRect_t> m_Faces; // the map's solids' sides
	std::vector<LightmapRect_t> m_InstanceFaces; // the instance mesh's faces, by index
	std::shared_ptr<const CMapMesh> m_pInstanceMesh;
	std::vector<bool> m_Unlit;               // by the scene's materials: no lightmap by design (drawn as they are)
	// The extras' vertices (props, overlays), by mesh; the meshes are held so their addresses stay theirs.
	std::map<const CMapMesh *, std::shared_ptr<const std::vector<LightVertex_t>>> m_Extras;
	std::vector<std::shared_ptr<const CMapMesh>> m_ExtraMeshes;
	std::map<std::uint32_t, std::array<float, 3>> m_Points; // the extras' points, by object
	std::size_t m_nLights = 0;
	std::uint64_t m_nRevision = 0;           // the scene's, when it was baked
	std::vector<BakeStage_t> m_Stages;       // in the order they ran
	std::size_t m_nLuxels = 0;               // samples lit
	// What the bake read of each of the map's faces that is lit or in the way of light, and of
	// each prop that casts a shadow (as FaceRef_t{ PROP_SOLID, its object }), sorted by face:
	// its box and a hash of its shape and of what lighting needs of it. A later bake starting
	// from this one (LightingOptions_t::m_pPrevious) tells from them what changed.
	static constexpr std::uint32_t PROP_SOLID = 0xffffffffu;
	struct BakedFace_t
	{
		FaceRef_t m_Face;
		Box_t m_Bounds;
		std::uint64_t m_nHash = 0;
		std::uint32_t m_nFirstTriangle = 0; // in m_pBakedTriangles, when it is in the way of light
		std::uint32_t m_nTriangles = 0;
		bool m_bStale = false;              // an unfinished bake hadn't lit it yet: its light is older than the map it was read from
	};
	std::vector<BakedFace_t> m_Baked;
	// The triangles of the faces in the way of light, three corners each: a later bake tells a
	// shadow that moved by the faces that changed themselves, as they were and as they are.
	std::shared_ptr<const std::vector<std::array<float, 9>>> m_pBakedTriangles;
	// What the bake traced its rays against: a later bake whose faces are in the way of light
	// just as these were (an edit of lights alone) takes it as it is. Not kept in a file.
	std::shared_ptr<const BakeTracers_t> m_pTracers;
	// A bake after an edit, handed over before its last chunk: a later one may start from it.
	// Its props, overlays and points are the bake before's; those the edit can have changed
	// are listed, to be lit again.
	bool m_bUnfinished = false;
	std::set<const CMapMesh *> m_StaleExtras;
	std::set<std::uint32_t> m_StalePoints;
	std::uint64_t m_nLightsHash = 0;         // of the lights it read
	std::vector<Light_t> m_BakedLights;      // and the lights themselves: a later bake lights again what those that changed reach
	std::uint64_t m_nSettingsHash = 0;       // of the options its light depends on
	std::uint64_t m_nInstanceHash = 0;       // of the instances' faces
	bool m_bFromEarlier = false;             // nothing was baked: an earlier bake had read just the same
	bool m_bBakedInRust = false;             // a whole bake made by src/rust/vt_lighting
	bool m_bLoaded = false;                  // read from a file (ReadLighting): its faces are named as that session named them
	std::size_t m_nKeptFaces = 0;            // faces whose light is the bake's before
	std::size_t m_nRelitFaces = 0;           // and those lit in this one
	std::size_t m_nTriangles = 0;            // in the way of light (props' included)

	// The light a texel holds, linear (1: fully lit), RGB.
	[[nodiscard]] std::array<float, 3> GetTexel( int x, int y ) const;
	// Bilinear between texels at a position in texels (centres at .5), clamped at the edges.
	[[nodiscard]] std::array<float, 3> Sample( float x, float y ) const;
	// What each vertex of a mesh of the scene (or one of the extras) is lit with. Faces that
	// changed since the bake (moved, or their luxels reach past what was baked) get none.
	[[nodiscard]] std::vector<LightVertex_t> MeshVertices( const CScene &scene, const CMapMesh &mesh ) const;
};

[[nodiscard]] std::shared_ptr<const CLighting> BakeLighting( const CScene &scene, std::span<const LightMaterial_t> materials, const LightingOptions_t &options = {}, const LightingExtras_t &extras = {} );

// A finished bake as bytes, for keeping between sessions, and back. What is kept: the atlas,
// where each face is in it, and what the bake read (faces, lights, options), so a bake of the
// map opened again can start from it (LightingOptions_t::m_Cache). Not the props', overlays'
// and sprites' light, which goes by meshes that are made anew: those are lit again.
// ReadLighting gives nullptr for anything else than what this version wrote.
[[nodiscard]] std::vector<std::uint8_t> WriteLighting( const CLighting &lighting );
[[nodiscard]] std::shared_ptr<const CLighting> ReadLighting( std::span<const std::uint8_t> bytes );

// Half floats, as the atlas stores them.
[[nodiscard]] std::uint16_t FloatToHalf( float fl );
[[nodiscard]] float HalfToFloat( std::uint16_t nHalf );

} // namespace vt::map
