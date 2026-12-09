//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The terrain generator: a box filled with displacements in the shape of a landform
//          (mountainous, plains, fluvial, glacial, coastal, volcanic, aeolian; caves among the
//          fluvial) so neighbouring tiles meet edge to edge, ready for AddObjects. The
//          ground can meet the floors around the box, and a box can be looked at for the
//          kind of ground that suits it.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "map/Geometry.h"
#include "map/Edit.h"
#include "map/Map.h"
#include "map/Primitives.h"

namespace vt::map
{

class CWalkWorld;

// The landforms the generator makes, grouped as Wikipedia's "Earth's landforms" template groups
// them (TerrainCategory_t); TerrainKinds() lists them in that order with their names.
enum class TerrainKind_t
{
	TERRAIN_KIND_HILLS,       // rolling noise
	TERRAIN_KIND_MOUNTAINS,   // ridged noise: sharp crests, wide valleys
	TERRAIN_KIND_RAVINE,      // gentle ground cut by a winding gorge along the box's longer side
	TERRAIN_KIND_MESAS,       // noise in flat terraces with steep steps between
	TERRAIN_KIND_CAVE,        // a tunnel winding through rock, up and down, wider in places
	TERRAIN_KIND_CAVE_SYSTEM, // tunnels branching through rock between chambers, some looping
	TERRAIN_KIND_CANYONS,     // high ground cut by branching gorges that open into basins
	TERRAIN_KIND_DUNES,       // sand ridges across the wind: long gentle slopes, steep lee faces
	TERRAIN_KIND_CRATER,      // a bowl ringed by a raised rim in the box's middle
	// Mountainous
	TERRAIN_KIND_MOUNTAIN_RANGE, // a chain of ridged peaks along the box's longer side
	TERRAIN_KIND_RIDGE,          // one long crest along the box, falling away both sides
	TERRAIN_KIND_SADDLE,         // two peaks with a pass between them
	TERRAIN_KIND_VALLEY,         // a flat-floored valley along the box between mountainsides
	TERRAIN_KIND_PLATEAU,        // high flat ground filling most of the box, an escarpment round it
	TERRAIN_KIND_BUTTE,          // one steep flat-topped hill on a talus apron
	// Continental plain
	TERRAIN_KIND_PLAIN,     // nearly flat, long gentle swells
	TERRAIN_KIND_STEPPE,    // flat grassland, hummocky, a few low rises
	TERRAIN_KIND_TUNDRA,    // low ground in frost polygons with raised rims, and thaw ponds
	TERRAIN_KIND_ICE_SHEET, // a broad smooth dome of ice
	// Fluvial
	TERRAIN_KIND_RIVER,        // a winding channel with low banks along the box
	TERRAIN_KIND_MEANDER,      // a looping river on a flat floodplain, a cut-off oxbow, bluffs
	TERRAIN_KIND_ALLUVIAL_FAN, // a fan of gravel spreading from a gorge at one end
	TERRAIN_KIND_WATERFALL,    // a river dropping over a cliff into a plunge pool
	TERRAIN_KIND_LAKE,         // a basin with shelving shores
	// Glacial
	TERRAIN_KIND_CIRQUE,    // an armchair hollow under a steep headwall, open down-valley
	TERRAIN_KIND_ARETE,     // a knife-edged ridge between two carved hollows
	TERRAIN_KIND_ESKER,     // a long winding gravel ridge across flat ground
	TERRAIN_KIND_FJORD,     // a deep sheer-walled trough between high ground
	TERRAIN_KIND_GLACIER,   // a smooth tongue of ice filling a valley, falling along it
	TERRAIN_KIND_ICE_FIELD, // a smooth sheet of ice with peaks breaking through
	// Oceanic and coastal
	TERRAIN_KIND_COAST,     // land rising from the sea along one side, a beach between
	TERRAIN_KIND_BAY,       // a cove cut into the coast between two headlands
	TERRAIN_KIND_PENINSULA, // a tongue of land reaching out into the sea
	TERRAIN_KIND_ISLAND,    // land rising out of the sea in the box's middle
	TERRAIN_KIND_ISTHMUS,   // two lands joined by a narrow neck
	TERRAIN_KIND_ATOLL,     // a ring of reef round a lagoon
	// Volcanic
	TERRAIN_KIND_VOLCANO,        // a cone with a crater at its top
	TERRAIN_KIND_CALDERA,        // a wide sunken floor inside a steep rim
	TERRAIN_KIND_LAVA_DOME,      // a steep rounded mound of blocky lava
	TERRAIN_KIND_LAVA_FIELD,     // flat ground covered in lobes of flows with steep fronts
	TERRAIN_KIND_VOLCANIC_PLUG,  // a steep tower of hard rock left standing
	// Aeolian
	TERRAIN_KIND_SANDHILL, // smooth rounded hills of sand
	TERRAIN_KIND_DRY_LAKE, // a dead-flat lake bed with gentle shores
	TERRAIN_KIND_DESERT,   // stony flats with steep rock outcrops
};

enum class TerrainCategory_t
{
	TERRAIN_CATEGORY_MOUNTAINOUS,
	TERRAIN_CATEGORY_CONTINENTAL_PLAIN,
	TERRAIN_CATEGORY_FLUVIAL,
	TERRAIN_CATEGORY_GLACIAL,
	TERRAIN_CATEGORY_COASTAL,
	TERRAIN_CATEGORY_VOLCANIC,
	TERRAIN_CATEGORY_AEOLIAN,
};

// How a landform's option is shown and what it holds.
enum class TerrainOptionKind_t
{
	TERRAIN_OPTION_SHARE,  // a share (of the box's height or width, as the option says), 0 to 1, shown as a percentage
	TERRAIN_OPTION_UNITS,  // a length in units
	TERRAIN_OPTION_NUMBER, // a plain number: a multiple, a sharpness
	TERRAIN_OPTION_COUNT,  // a whole number
	TERRAIN_OPTION_CHECK,  // on (1) or off (0)
};

// One of a landform's own options. Two keys are TerrainParams_t's own fields: "width"
// (m_flWidth) and "levels" (m_nTerraces), their defaults where the panel and SuggestTerrain
// start them; the rest are kept in m_Options. Kinds may share a
// key (and the arithmetic behind it) under names of their own.
struct TerrainOption_t
{
	const char *m_pszKey;
	const char *m_pszName;
	const char *m_pszDescription;
	TerrainOptionKind_t m_nKind;
	double m_flMin;
	double m_flMax;
	double m_flDefault;
};

// A landform: its group, its name and a line about it (English, for the panel), its options,
// and whether it reads m_bOpenEnds and holds water (TerrainWaterLevel, from its "water" option).
struct TerrainKindInfo_t
{
	TerrainKind_t m_nKind;
	TerrainCategory_t m_nCategory;
	const char *m_pszName;
	const char *m_pszDescription;
	std::vector<TerrainOption_t> m_Options;
	bool m_bOpenEnds = false;
	bool m_bWater = false;
	[[nodiscard]] const TerrainOption_t *FindOption( std::string_view szKey ) const;
};
[[nodiscard]] const std::vector<TerrainKindInfo_t> &TerrainKinds();
[[nodiscard]] const TerrainKindInfo_t &TerrainKindInfo( TerrainKind_t nKind );
[[nodiscard]] const char *TerrainCategoryName( TerrainCategory_t nCategory );
// The names a "vomit_terrain" block (and the panel's saved state) knows kinds and sides by:
// the enums', which stay when the panel's names change.
[[nodiscard]] const char *TerrainKindKey( TerrainKind_t nKind );
[[nodiscard]] std::optional<TerrainKind_t> TerrainKindFromKey( std::string_view szKey );

// What a landform's control points lay out (TerrainParams_t::m_ControlPoints).
enum class TerrainControl_t
{
	TERRAIN_CONTROL_NONE,
	TERRAIN_CONTROL_NETWORK, // chambers or basins and the tunnels or gorges between them (caves, canyon system)
	TERRAIN_CONTROL_COURSE,  // the course a path landform follows along the box (a river, a ridge...)
};
[[nodiscard]] TerrainControl_t TerrainControlFor( TerrainKind_t nKind );

// What a control point makes where it stands, beyond carrying the course or the tunnels
// through it (Verd 2026-12-09: "select each node and modify what it does").
enum class TerrainRole_t
{
	TERRAIN_ROLE_NONE,
	TERRAIN_ROLE_DROP,    // a course falls from this point's height to the next's at once: a waterfall, a pool at its foot
	TERRAIN_ROLE_POOL,    // a course widens and deepens round the point
	TERRAIN_ROLE_RAPID,   // a course narrows round the point, its bed strewn with rocks
	TERRAIN_ROLE_PEAK,    // a crest rises round the point
	TERRAIN_ROLE_PASS,    // a crest dips and narrows round the point
	TERRAIN_ROLE_CHAMBER, // a cave's chamber, the landform's chamber size where the point has none of its own
	TERRAIN_ROLE_SHAFT,   // a cave's chimney from the point's floor up to the rock over it
	TERRAIN_ROLE_SQUEEZE, // a cave's tunnels narrow and lower toward the point
	TERRAIN_ROLE_BASIN,   // a canyon system's basin, the landform's basin size where the point has none of its own
	TERRAIN_ROLE_ENTRANCE, // a cave's (or the canyon system's) way in: a tunnel from the point out through the box's nearest side
	TERRAIN_ROLE_SOURCE,   // a course begins at this end, narrowing (a spring, a valley's head), never running out of the box
	TERRAIN_ROLE_MOUTH,    // a course runs on out of the box from this end, widening
	TERRAIN_ROLE_SPUR,     // a crest ends at this end, falling away, never running out of the box
};
struct TerrainRoleInfo_t
{
	TerrainRole_t m_nRole;
	const char *m_pszKey; // as a "vomit_terrain" block writes it
	const char *m_pszName;
	const char *m_pszDescription;
};
// The roles a landform's points may take, none first; none alone for kinds without points.
[[nodiscard]] std::vector<TerrainRoleInfo_t> TerrainRolesFor( TerrainKind_t nKind );
[[nodiscard]] const TerrainRoleInfo_t &TerrainRoleInfo( TerrainRole_t nRole );

// The landform's settings a control point may have its own of: the kind's options read where
// the ground is (not those that size the whole, as the water's level, nor those that only lay
// out the seed's own network), then "roughness" (TerrainParams_t::m_flRoughness). Between two
// joined points each runs from the one's value to the other's; a point without its own has
// the landform's. A cave's headroom sets the tunnels' height at the point.
[[nodiscard]] const std::vector<TerrainOption_t> &TerrainNodeOptions( TerrainKind_t nKind );
constexpr std::size_t MAX_NODE_OPTIONS = 4;

// A cave's kinds: a floor and a ceiling, and walls round the box.
[[nodiscard]] constexpr bool IsCaveKind( TerrainKind_t nKind )
{
	return nKind == TerrainKind_t::TERRAIN_KIND_CAVE || nKind == TerrainKind_t::TERRAIN_KIND_CAVE_SYSTEM;
}

// What the box's sides do to the ground.
enum class TerrainEdge_t
{
	TERRAIN_EDGE_NONE,
	TERRAIN_EDGE_RISE, // up to the top at the sides: a bowl, mountains around a play area
	TERRAIN_EDGE_FALL, // down to the bottom at the sides: an island
	TERRAIN_EDGE_MEET, // to the ground found just outside the box (TerrainSite_t)
};
[[nodiscard]] const char *TerrainEdgeKey( TerrainEdge_t nEdge );
[[nodiscard]] std::optional<TerrainEdge_t> TerrainEdgeFromKey( std::string_view szKey );

struct Heightmap_t; // map/TerrainImage.h

// The map around a box, as ProbeTerrainSite finds it.
struct TerrainSite_t
{
	// The ground's height just outside each side, evenly along it from its low end: the side
	// at the least y, the greatest y, the least x and the greatest x. NaN where there is none
	// within the box's heights, or a wall stands there.
	std::array<std::vector<double>, 4> m_Edges;
	bool m_bRoofed = false; // something overhead covers most of the box
	[[nodiscard]] bool HasGround() const;
};

// A point a landform is laid through, as a particle system's control points steer it: where
// it is, how wide (and, in a cave, how high) it is there, and the point it joins, its
// parent. A point with no parent starts a branch of its own. In a network (caves, the canyon
// system) z is the floor or the gorge's bed there, and a point joined to no other is a
// chamber standing alone; on a course (rivers, ridges...) z is the course's own height there
// (a river's bed, a ridge's crest), the ground round it lifted or lowered to it.
struct TerrainControlPoint_t
{
	Point_t m_Position{};
	double m_flWidth = 0.0;  // 0: the landform's own width (a cave's bend); more: this wide (a cave's chamber)
	double m_flHeight = 0.0; // a cave's: 0 the tunnels' height, from the box
	int m_nParent = -1;      // the point it joins (its index), -1 for none
	// How the course leaves the point, as a spline point's handle (across the ground); none:
	// the curve's own.
	std::optional<Point_t> m_Handle;
	// Other points it joins as well (Verd 2026-12-09: more than one connection), each join
	// listed at one end only; these may close loops.
	std::vector<int> m_Links;
	TerrainRole_t m_nRole = TerrainRole_t::TERRAIN_ROLE_NONE;
	// Its own landform settings by key (TerrainNodeOptions); one missing is the landform's.
	std::map<std::string, double, std::less<>> m_Options;
	friend bool operator==( const TerrainControlPoint_t &, const TerrainControlPoint_t & ) = default;
};

// The points as paths the spline tool draws and edits: each runs from a point joined to none
// (or, for a branch, from the point it leaves, a point of an earlier path) on through each
// point's first child; a point's other children start branches. Every point is in one path
// but for a branch's first, which is the other path's. In order: a branch after the path it
// leaves.
struct TerrainChain_t
{
	std::vector<std::size_t> m_Points;
	bool m_bBranch = false; // m_Points[ 0 ] belongs to an earlier path
	bool m_bJoin = false;   // two points joined through m_Links: m_Points.back() belongs to an earlier path too
};
// The tree's paths, then one two-point path per link between points not already joined.
[[nodiscard]] std::vector<TerrainChain_t> TerrainControlChains( std::span<const TerrainControlPoint_t> points );
// Whether two points are joined: one the other's parent, or a link at either end.
[[nodiscard]] bool TerrainPointsJoined( std::span<const TerrainControlPoint_t> points, std::size_t a, std::size_t b );
// Two points joined when apart, parted when joined (the parent's join, or the links at both
// ends), as Ctrl+click in the spline tool does. A point joined to none yet takes the other as
// its parent, so a path can carry on from it; otherwise the join is a link.
void ToggleTerrainJoin( std::vector<TerrainControlPoint_t> &points, std::size_t a, std::size_t b );
// The points taken out, the rest numbered on; a point that joined one taken out joins that
// one's parent (the first still there), and links to them go.
void RemoveTerrainControlPoints( std::vector<TerrainControlPoint_t> &points, std::vector<std::size_t> removed );
// A path as a spline (map/Spline.h's curve): the points' places, widths and handles (a
// branch's first point without its handle: that is how its own path leaves it), the
// landform's width for points of none.
[[nodiscard]] Spline_t TerrainChainSpline( std::span<const TerrainControlPoint_t> points, const TerrainChain_t &chain, double flWidth );

struct TerrainParams_t
{
	TerrainKind_t m_nKind = TerrainKind_t::TERRAIN_KIND_HILLS;
	TerrainEdge_t m_nEdge = TerrainEdge_t::TERRAIN_EDGE_NONE;
	std::uint32_t m_nSeed = 1;
	double m_flTileSize = 512.0;     // each displacement's side, about (the box is split evenly)
	int m_nPower = 3;                // 2-4: 5, 9 or 17 points a side
	double m_flThickness = 16.0;     // the brushes under the displacements
	double m_flFeatureSize = 1024.0; // the noise's widest bumps
	int m_nOctaves = 5;              // finer noise layered over them
	double m_flRoughness = 0.5;      // how strong each finer layer is next to the one before
	double m_flWidth = 384.0;        // the ravine's, the tunnels' or the gorges' width
	int m_nTerraces = 4;             // mesas' levels
	bool m_bSlopeAlpha = true;       // steep ground painted with the second texture (alpha 255)
	bool m_bOpenEnds = true;         // a tunnel (or a gorge) runs out of the box at both ends
	bool m_bCaveWalls = true;        // a cave closed round its sides but for the tunnel's openings
	// Points drawn onto steep ground from flat, so cliffs and gorge walls aren't one stretched
	// band of texture (a cave lays its points out evenly round its tunnel regardless).
	bool m_bEvenTexture = true;
	TerrainSite_t m_Site;            // what TERRAIN_EDGE_MEET meets
	// The kind's own options by key (TerrainKindInfo_t::m_Options); one missing is its default.
	std::map<std::string, double, std::less<>> m_Options;
	// The landform's own layout (TerrainControlFor): given, a cave's tunnels, the canyon
	// system's gorges or a path landform's course run through these in place of the ones the
	// seed lays out; TerrainControlPointsFor gives the seed's, to start from.
	std::vector<TerrainControlPoint_t> m_ControlPoints;
	// How far tunnels between control points wander off the straight line, as a share of
	// the seed's own winding: 0 runs them straight from point to point.
	double m_flControlWinding = 0.5;
	// The ground from a picture in place of the landform's own shape (not a cave's: a picture
	// is one surface), stretched over the box, black at the brushes' top and white at the
	// box's. The kind still gives the sides and a course's points still lift and lower it;
	// its water is left out (what is low in a picture could be anything).
	std::shared_ptr<const Heightmap_t> m_pHeightmap;
	std::string m_szHeightmap; // the picture's file, which the map keeps (not the picture)
};

// The layout a landform's seed gives, as control points: a network's chambers or basins,
// each joined to the one its tunnel comes from (loops and the open ends left out: the ends
// come back from m_bOpenEnds), or points along a cave's one tunnel or a path landform's
// course, each at the course's height there. Empty for kinds that take none.
[[nodiscard]] std::vector<TerrainControlPoint_t> TerrainControlPointsFor( const TerrainParams_t &params, const Box_t &box );
// A control point's parent when it is real: another point, and no circle back to itself.
[[nodiscard]] int TerrainControlParent( std::span<const TerrainControlPoint_t> points, std::size_t nPoint );

// A kind's option: m_Options' value, else the kind's default, else flFallback (a key the kind
// doesn't have).
[[nodiscard]] double TerrainOption( const TerrainParams_t &params, std::string_view szKey, double flFallback = 0.0 );

// The ground at (x, y) (z only), or for a cave the point a flat displacement's point at (x, y)
// ends up at on the tunnel's floor or ceiling, which may lie to one side: the tunnel's walls
// are shared out among the points across it. Floor and ceiling are the same point where the
// rock is closed. Displacements' points are also drawn onto steep ground (m_bEvenTexture),
// which GenerateTerrain and TerrainWireframe do over their whole grid.
[[nodiscard]] Point_t TerrainPoint( const TerrainParams_t &params, const Box_t &box, double x, double y, bool bCeiling = false );
// Where water would stand for the kind (a lake, a river, the sea), for a water brush; none for
// kinds without any, or for a cave.
[[nodiscard]] std::optional<double> TerrainWaterLevel( const TerrainParams_t &params, const Box_t &box );
// The ground's height at (x, y), between the top of the brushes under it and the box's top;
// for a cave, the floor's point's height.
[[nodiscard]] double TerrainHeight( const TerrainParams_t &params, const Box_t &box, double x, double y );
// A cave's tunnel's height from floor to ceiling, at its middle, before the noise.
[[nodiscard]] double TunnelHeight( const TerrainParams_t &params, const Box_t &box );

// Why a box and numbers make no terrain (empty when they do), and how many displacements
// they make.
[[nodiscard]] std::string TerrainProblem( const Box_t &box, const TerrainParams_t &params, std::size_t *pDisplacements = nullptr );

// The terrain's brushes, each with a displacement on its top face (and for a cave, a second
// row over them with one on its bottom face, then its walls: slabs just inside the box's
// sides, two to a tile, below the middle and above it, displaced on the face out of the box),
// materials from faces. Empty with pError when the
// box is too thin for the brushes, or would need too many tiles.
[[nodiscard]] std::vector<Solid_t> GenerateTerrain( const CMap &map, const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces, std::string *pError = nullptr );

// The ground as a grid of lines, at most nCells a side (a cave's ceiling too where it is apart
// from the floor), to draw in the views while the box is being drawn.
[[nodiscard]] std::vector<std::pair<Point_t, Point_t>> TerrainWireframe( const TerrainParams_t &params, const Box_t &box, int nCells = 48 );
// How much of the ground (a cave's floor) is too steep to stand on, 0 to 1: steeper than the
// games' sv_standable_normal (0.7, 45.57 degrees).
[[nodiscard]] double SteepShare( const TerrainParams_t &params, const Box_t &box );

// The ground just outside the box and whether it is under a roof, by tracing the map as its
// players would meet it.
[[nodiscard]] TerrainSite_t ProbeTerrainSite( const CWalkWorld &world, const Box_t &box );

// Numbers that suit a box: its kind from its shape and the site (under a roof, a cave; long and
// narrow, a ravine; tall, mountains...), tiles a point every 64 units or so, features as close
// as keeps the kind's share of ground walkable. The seed and painting are kept from current.
struct TerrainSuggestion_t
{
	TerrainParams_t m_Params;
	std::string m_szWhy; // in a few sentences, for the panel
};
[[nodiscard]] TerrainSuggestion_t SuggestTerrain( const Box_t &box, const TerrainSite_t &site, const TerrainParams_t &current );

// A terrain kept in the map (Verd 2026-12-09: the path saved with the terrain it made): its box,
// numbers, points and faces as a "vomit_terrain" block's keys and back. The site round the box
// is not kept: it is the map's, looked at again. Keys not known are left at their defaults.
struct TerrainMade_t
{
	Box_t m_Box;
	TerrainParams_t m_Params;
	std::string m_szMaterial = "DEV/DEV_MEASUREGENERIC01";
	double m_flTextureScale = 0.25;
	int m_nLightmapScale = 16;
};
[[nodiscard]] std::vector<std::pair<std::string, std::string>> TerrainKeys( const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces );
[[nodiscard]] std::optional<TerrainMade_t> TerrainFromKeys( std::span<const std::pair<std::string, std::string>> keys );
[[nodiscard]] const TerrainRecord_t *FindTerrain( const CMap &map, int nId );
// The terrain whose pieces hold a solid (by its id).
[[nodiscard]] const TerrainRecord_t *TerrainOfSolid( const CMap &map, int nSolidId );
// One edit: the displacements added in a group of their own and the terrain kept with them
// (pId gets its number). With nReplace, that terrain's pieces go, the new ones take its group
// and number, and the record is replaced: the ground made again in place, one undo step.
[[nodiscard]] std::optional<MapEdit_t> AddTerrain( const CScene &scene, const Box_t &box, const TerrainParams_t &params, const FaceDefaults_t &faces, std::vector<std::uint32_t> *pAdded, std::string *pError = nullptr, int nReplace = 0, int *pId = nullptr );

// The most tiles one terrain may have.
constexpr std::size_t MAX_TERRAIN_TILES = 1024;

} // namespace vt::map
