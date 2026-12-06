//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Decompile.h.
//
//===========================================================================//
#include "Decompile.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <string_view>
#include <unordered_map>

#include "bsp/Bsp.h"
#include "bsp/Lumps.h"
#include "bsp/Missing.h"
#include "map/Geometry.h"

namespace vt::bsp
{

namespace
{

using map::Plane_t;
using map::Point_t;

constexpr int LUMP_PLANES = 1;
constexpr int LUMP_TEXDATA = 2;
constexpr int LUMP_VERTEXES = 3;
constexpr int LUMP_NODES = 5;
constexpr int LUMP_TEXINFO = 6;
constexpr int LUMP_FACES = 7;
constexpr int LUMP_OCCLUSION = 9;
constexpr int LUMP_LEAFS = 10;
constexpr int LUMP_EDGES = 12;
constexpr int LUMP_SURFEDGES = 13;
constexpr int LUMP_MODELS = 14;
constexpr int LUMP_LEAFBRUSHES = 17;
constexpr int LUMP_BRUSHES = 18;
constexpr int LUMP_BRUSHSIDES = 19;
constexpr int LUMP_AREAPORTALS = 21;
constexpr int LUMP_DISPINFO = 26;
constexpr int LUMP_DISP_VERTS = 33;
constexpr int LUMP_GAME = 35;
constexpr int LUMP_CUBEMAPS = 42;
constexpr int LUMP_TEXDATA_STRING_DATA = 43;
constexpr int LUMP_TEXDATA_STRING_TABLE = 44;
constexpr int LUMP_OVERLAYS = 45;
constexpr int LUMP_DISP_TRIS = 48;
constexpr int LUMP_CLIP_PORTAL_VERTS = 41;
constexpr int LUMP_FACES_HDR = 58;

// The faces an overlay lists at most.
constexpr int OVERLAY_FACES = 64;

// An occluder's polygon lies on its brush within this.
constexpr double OCCLUDER_ON_PLANE = 0.5;
// A face whose brush is gone (an occluder's or an areaportal's) comes back as a slab this thick.
constexpr double SLAB_THICKNESS = 2.0;
constexpr std::uint32_t CONTENTS_AREAPORTAL = 0x8000;
constexpr std::uint32_t CONTENTS_PLAYERCLIP = 0x10000;
constexpr std::uint32_t CONTENTS_MONSTERCLIP = 0x20000;
constexpr std::uint32_t CONTENTS_DETAIL = 0x8000000;
constexpr std::uint32_t CONTENTS_LADDER = 0x20000000;

// Brushes are cut out of a square this far across; Source's maps reach 16384 (some games' 32768).
constexpr double WINDING_EXTENT = 131072.0;
constexpr double CLIP_EPSILON = 0.01;
// A corner this near a whole unit is written as that unit: the compiler's planes are single
// floats, and cutting them back into corners leaves 127.9998 where the map had 128.
constexpr double SNAP_EPSILON = 0.01;
// How thick the brush made for a displacement whose own brush the compiler didn't keep is.
constexpr double DISPLACEMENT_THICKNESS = 8.0;
// How far a side's corner may be from its displacement face's: the grid is laid between the
// corners, so a side any bigger or smaller puts the whole surface somewhere else.
constexpr double DISPLACEMENT_CORNER = 0.5;
constexpr std::string_view NODRAW = "TOOLS/TOOLSNODRAW";
// A brush whose side count was hidden has the sides up to the next brush's; more than this
// many is taken for something else.
constexpr int MOST_HIDDEN_SIDES = 128;
// How far a plane moved off the map's corners can be from them, and a face's corners from
// the plane it was cut from, unless the faces say (MeasurePlaneMoves).
constexpr double MOVED_PLANE_REACH = 0.75;
// How far apart the faces on one plane may say it is and still be taken at their word.
constexpr double FACES_ON_A_PLANE_AGREE = 0.05;
// How near a refitted side's corners must lie to the plane through three of them.
constexpr double REFIT_FLATNESS = 0.05;
constexpr double REFIT_NORMAL_AGREEMENT = 0.99;
constexpr double FACE_NORMAL_AGREEMENT = 0.999;
constexpr double FACE_PLANE_WRONG_AGREEMENT = 0.9;
constexpr double FACE_PLANE_WRONG_APART = 2.0;
// Brush sides whose materials agree with the faces drawn on them this seldom were given
// others' (a compiled map's faces agree all but always: de_dust2's 99.5 %).
constexpr double SIDE_MATERIALS_SHUFFLED = 0.8;
// How near a face's own plane (through its corners) and a side's must be to be one plane,
// where faces are matched to sides by where they lie.
constexpr double SHAPE_PLANE_APART = 0.1;
constexpr double SHAPE_PLANE_AGREEMENT = 0.9999;
constexpr double FACE_SHAPE_AGREEMENT = 0.999;
// How the sides' planes are filed for finding: by normal in steps of 1/8, by distance from
// the world's middle in cells this wide (a face's own plane can be units off it, see
// ShapePlanesNear).
constexpr double SHAPE_NORMAL_STEPS = 8.0;
constexpr double SHAPE_DISTANCE_CELL = 32.0;

//-----------------------------------------------------------------------------
// Purpose: A cell of planes filed by normal and distance (ShapePlanesNear), as one number.
//-----------------------------------------------------------------------------
std::int64_t ShapeCell( std::int64_t x, std::int64_t y, std::int64_t z, std::int64_t d )
{
	return ( ( ( ( x + 16 ) * 33 + ( y + 16 ) ) * 33 + ( z + 16 ) ) << 32 ) + ( d + ( std::int64_t{ 1 } << 30 ) );
}

// What was recovered, as bits on a solid or entity: each is a visgroup under the root one.
constexpr std::uint32_t RECOVERED_SIDES = 1u << 0;
constexpr std::uint32_t RECOVERED_PLANES = 1u << 1;
constexpr std::uint32_t RECOVERED_DISPLACEMENT = 1u << 2;
constexpr std::uint32_t RECOVERED_MODEL = 1u << 3;
constexpr std::uint32_t RECOVERED_GUESSED = 1u << 4;
constexpr std::uint32_t RECOVERED_LUMP_FILE = 1u << 5;
constexpr std::uint32_t RECOVERED_MATERIALS = 1u << 6;
constexpr int RECOVERED_ROOT_ID = 1;
constexpr std::string_view RECOVERED_ROOT_NAME = "Recovered by vomit-tools";

struct RecoveredGroup_t
{
	std::uint32_t m_nBit;
	int m_nId;
	std::string_view m_szName; // the lump file's group is named after the file
	std::string_view m_szColor;
};

constexpr std::array RECOVERED_GROUPS = {
	RecoveredGroup_t{ RECOVERED_SIDES, 2, "Brushes whose sides were hidden", "255 128 0" },
	RecoveredGroup_t{ RECOVERED_PLANES, 3, "Brushes put back on the map's corners", "255 200 0" },
	RecoveredGroup_t{ RECOVERED_DISPLACEMENT, 4, "Brushes made under displacements", "120 200 255" },
	RecoveredGroup_t{ RECOVERED_MODEL, 5, "Brush models no entity named", "255 0 128" },
	RecoveredGroup_t{ RECOVERED_GUESSED, 6, "Entities guessed from what names them", "255 40 40" },
	RecoveredGroup_t{ RECOVERED_LUMP_FILE, 7, "Entities from the lump file", "0 200 255" },
	RecoveredGroup_t{ RECOVERED_MATERIALS, 8, "Brushes given their faces' materials", "160 255 120" },
};

//-----------------------------------------------------------------------------
// Purpose: A record's three floats as a point.
//-----------------------------------------------------------------------------
Point_t ToPoint( const float ( &v )[ 3 ] )
{
	return { v[ 0 ], v[ 1 ], v[ 2 ] };
}

//-----------------------------------------------------------------------------
// Purpose: A number as Hammer writes one: no exponent, no trailing zeros, "-0" as "0".
//-----------------------------------------------------------------------------
std::string Num( double flValue, int nDecimals = 4 )
{
	if ( !std::isfinite( flValue ) )
	{
		return "0";
	}
	char buffer[ 64 ];
	std::snprintf( buffer, sizeof( buffer ), "%.*f", nDecimals, flValue );
	std::string szText = buffer;
	if ( szText.find( '.' ) != std::string::npos )
	{
		while ( szText.back() == '0' )
		{
			szText.pop_back();
		}
		if ( szText.back() == '.' )
		{
			szText.pop_back();
		}
	}
	return szText == "-0" ? "0" : szText;
}

//-----------------------------------------------------------------------------
// Purpose: "x y z".
//-----------------------------------------------------------------------------
std::string Vec( Point_t p, int nDecimals = 4 )
{
	return Num( p[ 0 ], nDecimals ) + " " + Num( p[ 1 ], nDecimals ) + " " + Num( p[ 2 ], nDecimals );
}

//-----------------------------------------------------------------------------
// Purpose: "x y z" read as a point; zeros for what isn't there.
//-----------------------------------------------------------------------------
Point_t ParsePoint( std::string_view szText )
{
	Point_t p{};
	const char *pAt = szText.data();
	const char *pEnd = szText.data() + szText.size();
	for ( double &flValue : p )
	{
		while ( pAt < pEnd && ( *pAt == ' ' || *pAt == '\t' ) )
		{
			pAt++;
		}
		const auto result = std::from_chars( pAt, pEnd, flValue );
		if ( result.ec != std::errc{} )
		{
			break;
		}
		pAt = result.ptr;
	}
	return p;
}

//-----------------------------------------------------------------------------
// Purpose: Whether two names are the same but for their letters' case.
//-----------------------------------------------------------------------------
bool SameName( std::string_view a, std::string_view b )
{
	return a.size() == b.size() && std::equal( a.begin(), a.end(), b.begin(), []( char x, char y ) { return std::tolower( static_cast<unsigned char>( x ) ) == std::tolower( static_cast<unsigned char>( y ) ); } );
}

//-----------------------------------------------------------------------------
// Purpose: The tool material of a brush the game draws no face of, where its own was lost
//          (a map's brush materials shuffled): a clip, by what it blocks. Anything else stays
//          nodraw: a solid brush with no face was most often nodraw (the compiler draws no
//          nodraw face), and an invisible wall or a hint can't be told from one.
//-----------------------------------------------------------------------------
std::string_view FacelessMaterial( std::uint32_t nContents )
{
	const bool bPlayers = nContents & CONTENTS_PLAYERCLIP;
	const bool bNpcs = nContents & CONTENTS_MONSTERCLIP;
	if ( bPlayers && bNpcs )
	{
		return "TOOLS/TOOLSCLIP";
	}
	if ( bPlayers )
	{
		return "TOOLS/TOOLSPLAYERCLIP";
	}
	if ( bNpcs )
	{
		return "TOOLS/TOOLSNPCCLIP";
	}
	return NODRAW;
}

//-----------------------------------------------------------------------------
// Purpose: How far inside a convex polygon a point on its plane is (negative outside): the
//          least distance to its edges. Its corners go clockwise seen from in front, along
//          vecNormal.
//-----------------------------------------------------------------------------
double DepthInside( const std::vector<Point_t> &polygon, Point_t p, Point_t vecNormal )
{
	double flDepth = std::numeric_limits<double>::max();
	for ( std::size_t i = 0; i < polygon.size(); i++ )
	{
		const Point_t a = polygon[ i ];
		const Point_t vecEdge = map::Subtract( polygon[ ( i + 1 ) % polygon.size() ], a );
		const double flLength = map::Length( vecEdge );
		if ( flLength > 1e-9 )
		{
			flDepth = std::min( flDepth, -map::Dot( map::Cross( vecEdge, map::Subtract( p, a ) ), vecNormal ) / flLength );
		}
	}
	return flDepth;
}

//-----------------------------------------------------------------------------
// Purpose: Whether two convex polygons on one plane share some area, not just an edge: a
//          corner or the middle of either well inside the other, or their middles inside
//          each other's.
//-----------------------------------------------------------------------------
bool PolygonsOverlap( const std::vector<Point_t> &a, const std::vector<Point_t> &b, Point_t vecNormal )
{
	constexpr double MARGIN = 0.5;
	const auto middle = []( const std::vector<Point_t> &polygon ) {
		Point_t vecMiddle{};
		for ( const Point_t &p : polygon )
		{
			vecMiddle = map::Add( vecMiddle, map::Scale( p, 1.0 / static_cast<double>( polygon.size() ) ) );
		}
		return vecMiddle;
	};
	if ( a.size() < 3 || b.size() < 3 )
	{
		return false;
	}
	const auto anyInside = [ & ]( const std::vector<Point_t> &points, const std::vector<Point_t> &polygon ) {
		return DepthInside( polygon, middle( points ), vecNormal ) > MARGIN || std::any_of( points.begin(), points.end(), [ & ]( const Point_t &p ) { return DepthInside( polygon, p, vecNormal ) > MARGIN; } );
	};
	return anyInside( a, b ) || anyInside( b, a );
}

// A plane of a brush to be built, with what its face is textured with.
struct BrushPlane_t
{
	Plane_t m_Plane;
	int m_nTexInfo = -1;
	int m_nPlaneKey = -1; // the plane lump's pair it came from; -1 for a made one
};

struct Side_t
{
	int m_nId = 0;
	Plane_t m_Plane;
	std::vector<Point_t> m_Polygon;
	std::array<Point_t, 3> m_Points{}; // the three corners its plane is written as
	int m_nTexInfo = -1;
	int m_nPlaneKey = -1;
	int m_nDisp = -1; // its displacement in the lump
	std::string_view m_szMaterial; // in place of the texinfo's, when set
	int m_nShapeKey = -1;          // the plane it lies on, where sides are filed by shape
};

struct Solid_t
{
	int m_nId = 0;
	std::vector<Side_t> m_Sides;
	std::uint32_t m_nContents = 0;
	Point_t m_vecOrigin{}; // what its entity's origin moved it by
	int m_nOwner = -1;     // the entity (of m_Entities) it is written in; -1 for the world
	int m_nModel = -1;     // the brush model whose tree holds it
	std::uint32_t m_nRecovered = 0; // RECOVERED_ bits
};

// An entity to be written: one of the lump's, or one made for what the compiler stored
// elsewhere.
struct OutEntity_t
{
	int m_nId = 0;
	std::vector<std::pair<std::string, std::string>> m_Keys;
	std::vector<std::pair<std::string, std::string>> m_Outputs;
	bool m_bWorld = false;
	std::uint32_t m_nRecovered = 0; // RECOVERED_ bits
	std::string m_szComments;       // the editor's
};

// A face of the map, as far as matching it to a brush's side needs.
struct Face_t
{
	int m_nPlaneKey = 0;
	Point_t m_vecNormal{};
	std::vector<Point_t> m_Points;
	int m_nTexInfo = -1;
};

class CDecompiler
{
public:
	CDecompiler( std::span<const std::byte> file, const CBsp &bsp, const DecompileOptions_t &options, DecompileReport_t &report )
		: m_File( file ),
		  m_Bsp( bsp ),
		  m_Options( options ),
		  m_Report( report )
	{
	}

	[[nodiscard]] bool Run( std::string &szOut, std::string &szError );

private:
	[[nodiscard]] std::vector<std::byte> Lump( int nLump ) const;
	[[nodiscard]] Plane_t PlaneAt( std::size_t nPlane ) const;
	[[nodiscard]] std::string MaterialOf( int nTexInfo );
	[[nodiscard]] std::optional<Face_t> FaceAt( int nFace ) const;
	[[nodiscard]] int NextId();

	void ReadLumpFiles();
	[[nodiscard]] bool ArePlanesMoved() const;
	[[nodiscard]] bool AreFacePlanesWrong() const;
	void MeasurePlaneMoves();
	[[nodiscard]] Plane_t BrushPlaneAt( std::size_t nPlane ) const;
	[[nodiscard]] std::optional<Point_t> MapCornerNear( Point_t p ) const;
	[[nodiscard]] std::optional<Solid_t> RefitSolid( const Solid_t &solid );
	[[nodiscard]] int FindPlaneNear( Point_t vecNormal, double flDistance ) const;
	[[nodiscard]] std::vector<int> ShapePlanesNear( const Plane_t &plane, Point_t vecAt, double flAgreement ) const;
	[[nodiscard]] int AddShapePlane( const Plane_t &plane, Point_t vecAt );
	void AssignBrushesToModels();
	void ReadEntities();
	void AddUnnamedModels();
	[[nodiscard]] std::optional<Solid_t> BuildSolid( const std::vector<BrushPlane_t> &planes, Point_t vecOrigin );
	void BuildBrushes();
	void IndexSides();
	void MatchSideMaterials();
	[[nodiscard]] int MatchMergedSides( std::map<Side_t *, int> &faceTexInfo );
	// bWhole: only a side whose corners are the face's (a displacement's face is its whole side).
	[[nodiscard]] Side_t *FindSideForFace( int nFace, bool bWhole = false );
	void AttachDisplacements();
	void AttachAreaportals();
	void AttachOccluders();
	[[nodiscard]] std::optional<Solid_t> SlabSolid( const Plane_t &plane, const std::vector<Point_t> &outline );
	void AddDetailAndLadders();
	void AddStaticProps();
	void AddOverlays();
	void AddCubemaps();
	void AddGuessedEntities();

	[[nodiscard]] std::string EditorBlock( std::string_view szIndent, std::string_view szColor, std::uint32_t nRecovered, std::string_view szComments, bool bEntity ) const;
	void WriteVisgroups( std::string &szOut ) const;
	void WriteSide( std::string &szOut, const Solid_t &solid, const Side_t &side, std::string_view szIndent );
	void WriteDisplacement( std::string &szOut, const Side_t &side, std::string_view szIndent ) const;
	void WriteSolid( std::string &szOut, const Solid_t &solid, std::string_view szIndent );
	void WriteEntity( std::string &szOut, std::size_t nEntity );

	std::span<const std::byte> m_File;
	const CBsp &m_Bsp;
	const DecompileOptions_t &m_Options;
	DecompileReport_t &m_Report;

	// Lumps the game reads from lump files in place of the map's own.
	std::map<int, std::vector<std::byte>> m_LumpOverrides;
	std::vector<Entity_t> m_LumpEntities;
	const std::vector<Entity_t> *m_pEntities = nullptr; // the map's, or the lump file's
	std::string m_szEntitySource;                       // the lump file's path, when it is that
	// The planes were moved off the map's corners (ArePlanesMoved): brushes are put back on
	// the corners the map's faces have, which the game draws and so were left alone.
	bool m_bPlanesMoved = false;
	std::unordered_map<std::int64_t, std::vector<Point_t>> m_CornerCells;
	// Where the faces that name a moved plane say it is, by plane (MeasurePlaneMoves); NaN
	// where none does. The others are moved back by the middle of how far the faces' planes
	// were moved (m_flPlaneShift), and their corners looked for within half that range.
	std::vector<double> m_PlaneDistances;
	double m_flPlaneShift = 0.0;
	double m_flPlaneReach = MOVED_PLANE_REACH;
	// The plane lump by normal, for finding a face's plane by its corners.
	mutable std::unordered_map<int, std::vector<int>> m_PlanesByNormal;
	// Most faces don't lie on the planes they name (AreFacePlanesWrong).
	bool m_bFacePlanesWrong = false;
	// Faces are matched to sides by where they lie, not by the plane lump (whose planes were
	// moved or are named wrongly): the sides' planes as built, around their model's origin.
	bool m_bMatchByShape = false;
	// Most brushes say they are areaportals (a map made hard to read marks them all so):
	// only those that are nothing else are taken for one.
	bool m_bAreaportalsMarked = false;
	// The brush sides' materials were shuffled (MatchSideMaterials): sides take their faces'.
	bool m_bMaterialsShuffled = false;
	std::vector<Plane_t> m_ShapePlanes;
	std::unordered_map<std::int64_t, std::vector<int>> m_ShapeCells;

	std::vector<VtRsBspPlane_t> m_Planes;
	std::vector<VtRsBspTexData_t> m_TexData;
	std::vector<VtRsBspVertex_t> m_Vertexes;
	std::vector<VtRsBspNode_t> m_Nodes;
	std::vector<VtRsBspTexInfo_t> m_TexInfo;
	std::vector<VtRsBspFace_t> m_Faces;
	std::vector<VtRsBspLeaf_t> m_Leafs;
	std::vector<VtRsBspEdge_t> m_Edges;
	std::vector<std::int32_t> m_SurfEdges, m_StringTable;
	std::vector<VtRsBspModel_t> m_Models;
	std::vector<std::uint16_t> m_LeafBrushes, m_DispTris;
	std::vector<VtRsBspBrush_t> m_Brushes;
	std::vector<VtRsBspBrushSide_t> m_BrushSides;
	std::vector<VtRsBspDispInfo_t> m_DispInfo;
	std::vector<VtRsBspDispVert_t> m_DispVerts;
	std::vector<std::byte> m_StringData;

	std::vector<int> m_BrushModels;          // by brush: the model whose tree holds it; -1 for none
	std::vector<OutEntity_t> m_Entities;     // [ 0 ] is the world
	std::map<int, std::size_t> m_ModelOwner; // by model: the entity that names it
	std::map<int, Point_t> m_ModelOrigin;
	std::vector<Solid_t> m_Solids;
	std::set<int> m_UsedIds;
	int m_nNextId = 1;
	int m_nNextSideId = 1;
	// By plane pair: the sides lying on it, as (solid, side) indices.
	std::unordered_map<int, std::vector<std::pair<std::uint32_t, std::uint32_t>>> m_SidesByPlane;
	std::map<int, int> m_FaceSides; // by face: the id of the side it was found on (0: none)
	std::vector<int> m_FaceModels;  // by face: the brush model it is drawn with
	std::unordered_map<int, std::string> m_MaterialNames;
};

//-----------------------------------------------------------------------------
// Purpose: A lump's bytes; empty when it is missing or won't unpack.
//-----------------------------------------------------------------------------
std::vector<std::byte> CDecompiler::Lump( int nLump ) const
{
	if ( const auto found = m_LumpOverrides.find( nLump ); found != m_LumpOverrides.end() )
	{
		return found->second;
	}
	auto bytes = ReadLump( m_File, m_Bsp.GetLumps()[ static_cast<std::size_t>( nLump ) ] );
	return bytes ? std::move( *bytes ) : std::vector<std::byte>{};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
Plane_t CDecompiler::PlaneAt( std::size_t nPlane ) const
{
	const VtRsBspPlane_t plane = RecordAt( m_Planes, nPlane );
	return { ToPoint( plane.m_Normal ), plane.m_flDist };
}

//-----------------------------------------------------------------------------
// Purpose: An id no entity of the map has: solids and entities are numbered from one count,
//          and the entities keep the ids Hammer gave them.
//-----------------------------------------------------------------------------
int CDecompiler::NextId()
{
	while ( m_UsedIds.contains( m_nNextId ) )
	{
		m_nNextId++;
	}
	return m_nNextId++;
}

//-----------------------------------------------------------------------------
// Purpose: The material a texinfo names, as the map had it (MapMaterialName).
//-----------------------------------------------------------------------------
std::string CDecompiler::MaterialOf( int nTexInfo )
{
	if ( nTexInfo < 0 || static_cast<std::size_t>( nTexInfo ) >= m_TexInfo.size() )
	{
		return std::string( NODRAW );
	}
	const int nTexData = m_TexInfo[ static_cast<std::size_t>( nTexInfo ) ].m_nTexData;
	if ( const auto found = m_MaterialNames.find( nTexData ); found != m_MaterialNames.end() )
	{
		return found->second;
	}
	std::string szName( NODRAW );
	if ( nTexData >= 0 && static_cast<std::size_t>( nTexData ) < m_TexData.size() )
	{
		const int nString = m_TexData[ static_cast<std::size_t>( nTexData ) ].m_nNameString;
		if ( nString >= 0 && static_cast<std::size_t>( nString ) < m_StringTable.size() )
		{
			const int nAt = m_StringTable[ static_cast<std::size_t>( nString ) ];
			if ( nAt >= 0 && static_cast<std::size_t>( nAt ) < m_StringData.size() )
			{
				const char *pszName = reinterpret_cast<const char *>( m_StringData.data() ) + nAt;
				szName.assign( pszName, strnlen( pszName, m_StringData.size() - static_cast<std::size_t>( nAt ) ) );
			}
		}
	}
	szName = MapMaterialName( szName );
	m_MaterialNames.emplace( nTexData, szName );
	return szName;
}

//-----------------------------------------------------------------------------
// Purpose: The plane a face's corners lie on, facing the face's way: they go round against
//          the normal, so Newell's sum of them points backwards. nullopt for a face with no
//          area.
//-----------------------------------------------------------------------------
std::optional<Plane_t> PlaneOfCorners( const std::vector<Point_t> &points )
{
	Point_t vecNewell{};
	Point_t vecMiddle{};
	for ( std::size_t i = 0; i < points.size(); i++ )
	{
		const Point_t a = points[ i ];
		const Point_t b = points[ ( i + 1 ) % points.size() ];
		vecNewell = map::Add( vecNewell, { ( a[ 1 ] - b[ 1 ] ) * ( a[ 2 ] + b[ 2 ] ), ( a[ 2 ] - b[ 2 ] ) * ( a[ 0 ] + b[ 0 ] ), ( a[ 0 ] - b[ 0 ] ) * ( a[ 1 ] + b[ 1 ] ) } );
		vecMiddle = map::Add( vecMiddle, map::Scale( a, 1.0 / static_cast<double>( points.size() ) ) );
	}
	if ( map::Length( vecNewell ) < 1e-9 )
	{
		return std::nullopt;
	}
	const Point_t vecNormal = map::Scale( map::Normalized( vecNewell ), -1.0 );
	return Plane_t{ vecNormal, map::Dot( vecNormal, vecMiddle ) };
}

//-----------------------------------------------------------------------------
// Purpose: A face's corners, by way of its edges, and the way it faces.
//-----------------------------------------------------------------------------
std::optional<Face_t> CDecompiler::FaceAt( int nFace ) const
{
	if ( nFace < 0 || static_cast<std::size_t>( nFace ) >= m_Faces.size() )
	{
		return std::nullopt;
	}
	const VtRsBspFace_t &read = m_Faces[ static_cast<std::size_t>( nFace ) ];
	const std::size_t nPlane = read.m_nPlane;
	const int nFirstEdge = read.m_nFirstEdge;
	const int nEdges = read.m_nEdges;
	if ( nPlane >= m_Planes.size() || nFirstEdge < 0 || nEdges < 3 || static_cast<std::size_t>( nFirstEdge ) + static_cast<std::size_t>( nEdges ) > m_SurfEdges.size() )
	{
		return std::nullopt;
	}
	Face_t face;
	face.m_nPlaneKey = static_cast<int>( nPlane >> 1 );
	// The face's plane is the one facing its way already (planes come in opposite pairs, and
	// the face names the one of the pair it faces along).
	face.m_vecNormal = PlaneAt( nPlane ).m_Normal;
	face.m_nTexInfo = read.m_nTexInfo;
	for ( int i = 0; i < nEdges; i++ )
	{
		// A surface edge is an edge's number, negative when the face goes along it backwards.
		const int nSurfEdge = m_SurfEdges[ static_cast<std::size_t>( nFirstEdge ) + static_cast<std::size_t>( i ) ];
		const std::size_t nEdge = static_cast<std::size_t>( std::abs( static_cast<std::int64_t>( nSurfEdge ) ) );
		if ( nEdge >= m_Edges.size() )
		{
			return std::nullopt;
		}
		const std::size_t nVertex = m_Edges[ nEdge ].m_Vertices[ nSurfEdge < 0 ? 1 : 0 ];
		if ( nVertex >= m_Vertexes.size() )
		{
			return std::nullopt;
		}
		face.m_Points.push_back( ToPoint( m_Vertexes[ nVertex ].m_Point ) );
	}
	// A map whose faces name the wrong planes (one made hard to read can name plane 0 for
	// every face) has them found again by their corners, which are what the game draws.
	if ( m_bFacePlanesWrong || m_bPlanesMoved )
	{
		const auto own = PlaneOfCorners( face.m_Points );
		if ( own && m_bFacePlanesWrong )
		{
			const int nFound = FindPlaneNear( own->m_Normal, own->m_flDistance );
			face.m_nPlaneKey = nFound >= 0 ? nFound >> 1 : -1;
		}
		if ( own )
		{
			face.m_vecNormal = own->m_Normal;
		}
	}
	return face;
}

//-----------------------------------------------------------------------------
// Purpose: Lump files the game reads in place of the map's own lumps: those beside the map
//          first, then the pakfile's. One made for another revision of the map is left out,
//          as the game leaves it. An entity lump file means the map's own entity lump is
//          what a decompiler would see and the game wouldn't: often a decoy.
//-----------------------------------------------------------------------------
void CDecompiler::ReadLumpFiles()
{
	std::vector<LumpFile_t> lumps = m_Options.m_LumpFiles;
	for ( LumpFile_t &lump : PackedLumpFiles( m_Bsp.GetPakfile(), m_Options.m_szMapName ) )
	{
		lumps.push_back( std::move( lump ) );
	}
	for ( LumpFile_t &lump : lumps )
	{
		if ( m_LumpOverrides.contains( lump.m_nLump ) )
		{
			continue;
		}
		if ( lump.m_nRevision != m_Bsp.GetRevision() )
		{
			m_Report.m_Warnings.push_back( lump.m_szPath + " is for revision " + std::to_string( lump.m_nRevision ) + " of the map, not " + std::to_string( m_Bsp.GetRevision() ) + ": it was left out" );
			continue;
		}
		if ( lump.m_nLump == LUMP_ENTITIES )
		{
			m_LumpEntities = ParseEntities( std::string_view( reinterpret_cast<const char *>( lump.m_Data.data() ), lump.m_Data.size() ) );
			m_pEntities = &m_LumpEntities;
			m_szEntitySource = lump.m_szPath;
			m_Report.m_Recovered.push_back( "the entities came from " + lump.m_szPath + ", which the game reads in place of the map's own entity lump (its " + std::to_string( m_Bsp.GetEntities().size() ) + " entities were left out)" );
		}
		else
		{
			m_Report.m_Recovered.push_back( LumpName( lump.m_nLump ) + " came from " + lump.m_szPath );
		}
		m_LumpOverrides.emplace( lump.m_nLump, std::move( lump.m_Data ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The compiler writes every plane with its opposite after it. A map whose pairs
//          no longer agree has had its planes moved (a little noise added to each, which
//          collisions don't notice but every decompiled corner would).
//-----------------------------------------------------------------------------
bool CDecompiler::ArePlanesMoved() const
{
	const std::size_t nPairs = m_Planes.size() / 2;
	std::size_t nAgreeing = 0;
	for ( std::size_t i = 0; i < nPairs; i++ )
	{
		const Plane_t a = PlaneAt( i * 2 );
		const Plane_t b = PlaneAt( i * 2 + 1 );
		if ( map::Length( map::Add( a.m_Normal, b.m_Normal ) ) < 1e-4 && std::abs( a.m_flDistance + b.m_flDistance ) < 1e-3 )
		{
			nAgreeing++;
		}
	}
	return nPairs > 0 && nAgreeing * 2 < nPairs;
}

//-----------------------------------------------------------------------------
// Purpose: A compiled map has a few faces whose corners stray off their plane (welded or
//          added to mend cracks); one where most do names planes its faces aren't on.
//-----------------------------------------------------------------------------
bool CDecompiler::AreFacePlanesWrong() const
{
	std::size_t nFaces = 0;
	std::size_t nWrong = 0;
	for ( std::size_t nFace = 0; nFace < m_Faces.size(); nFace++ )
	{
		const auto face = FaceAt( static_cast<int>( nFace ) );
		const auto own = face ? PlaneOfCorners( face->m_Points ) : std::nullopt;
		if ( !own )
		{
			continue;
		}
		const Plane_t stored = PlaneAt( m_Faces[ nFace ].m_nPlane );
		nFaces++;
		nWrong += map::Dot( stored.m_Normal, own->m_Normal ) < FACE_PLANE_WRONG_AGREEMENT || std::abs( stored.m_flDistance - own->m_flDistance ) > FACE_PLANE_WRONG_APART ? 1 : 0;
	}
	return nFaces > 0 && nWrong * 2 > nFaces;
}

//-----------------------------------------------------------------------------
// Purpose: Where the planes were moved but the faces still name theirs, each plane a face
//          names is where that face's corners say (and its pair, facing the other way), and
//          how far the faces' planes were moved says how far the others can have been.
//-----------------------------------------------------------------------------
void CDecompiler::MeasurePlaneMoves()
{
	const std::size_t nPlanes = m_Planes.size();
	std::vector<double> lowest( nPlanes, std::numeric_limits<double>::infinity() );
	std::vector<double> highest( nPlanes, -std::numeric_limits<double>::infinity() );
	double flLeast = std::numeric_limits<double>::infinity();
	double flMost = -std::numeric_limits<double>::infinity();
	for ( std::size_t nFace = 0; nFace < m_Faces.size(); nFace++ )
	{
		// A displacement's face isn't on its plane.
		if ( m_Faces[ nFace ].m_nDisp >= 0 )
		{
			continue;
		}
		const std::size_t nPlane = m_Faces[ nFace ].m_nPlane;
		const auto face = FaceAt( static_cast<int>( nFace ) );
		if ( nPlane >= nPlanes || !face || face->m_Points.size() < 3 )
		{
			continue;
		}
		const Plane_t stored = PlaneAt( nPlane );
		if ( std::abs( map::Dot( stored.m_Normal, face->m_vecNormal ) ) < FACE_NORMAL_AGREEMENT )
		{
			continue;
		}
		Point_t vecMiddle{};
		for ( const Point_t &p : face->m_Points )
		{
			vecMiddle = map::Add( vecMiddle, map::Scale( p, 1.0 / static_cast<double>( face->m_Points.size() ) ) );
		}
		const double flDistance = map::Dot( stored.m_Normal, vecMiddle );
		lowest[ nPlane ] = std::min( lowest[ nPlane ], flDistance );
		highest[ nPlane ] = std::max( highest[ nPlane ], flDistance );
		flLeast = std::min( flLeast, flDistance - stored.m_flDistance );
		flMost = std::max( flMost, flDistance - stored.m_flDistance );
	}
	m_PlaneDistances.assign( nPlanes, std::numeric_limits<double>::quiet_NaN() );
	for ( std::size_t i = 0; i < nPlanes; i++ )
	{
		if ( highest[ i ] - lowest[ i ] > FACES_ON_A_PLANE_AGREE )
		{
			continue;
		}
		const double flDistance = ( lowest[ i ] + highest[ i ] ) / 2.0;
		m_PlaneDistances[ i ] = flDistance;
		// Its pair faces the other way; a face of its own says better.
		const std::size_t nPair = i ^ 1;
		if ( nPair < nPlanes && std::isinf( lowest[ nPair ] ) && map::Length( map::Add( PlaneAt( i ).m_Normal, PlaneAt( nPair ).m_Normal ) ) < 1e-4 )
		{
			m_PlaneDistances[ nPair ] = -flDistance;
		}
	}
	if ( flLeast <= flMost )
	{
		m_flPlaneShift = ( flLeast + flMost ) / 2.0;
		m_flPlaneReach = std::max( MOVED_PLANE_REACH, ( flMost - flLeast ) / 2.0 + 0.25 );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A plane of the lump as a brush was cut by: where its faces say, where the planes
//          were moved and they do; else moved back by the middle of how far the others were.
//-----------------------------------------------------------------------------
Plane_t CDecompiler::BrushPlaneAt( std::size_t nPlane ) const
{
	Plane_t plane = PlaneAt( nPlane );
	if ( !m_bPlanesMoved )
	{
		return plane;
	}
	if ( nPlane < m_PlaneDistances.size() && !std::isnan( m_PlaneDistances[ nPlane ] ) )
	{
		plane.m_flDistance = m_PlaneDistances[ nPlane ];
	}
	else
	{
		plane.m_flDistance += m_flPlaneShift;
	}
	return plane;
}

//-----------------------------------------------------------------------------
// Purpose: The cell of a whole-unit grid a point falls in, as one number.
//-----------------------------------------------------------------------------
std::int64_t CornerCell( std::int64_t x, std::int64_t y, std::int64_t z )
{
	constexpr std::int64_t OFFSET = 1 << 20;
	return ( ( x + OFFSET ) << 42 ) | ( ( y + OFFSET ) << 21 ) | ( z + OFFSET );
}

//-----------------------------------------------------------------------------
// Purpose: The map's own corner (a vertex its faces have) nearest a brush's corner, within
//          reach of how far the planes were moved; nullopt when there is none.
//-----------------------------------------------------------------------------
std::optional<Point_t> CDecompiler::MapCornerNear( Point_t p ) const
{
	const std::int64_t x = static_cast<std::int64_t>( std::floor( p[ 0 ] ) );
	const std::int64_t y = static_cast<std::int64_t>( std::floor( p[ 1 ] ) );
	const std::int64_t z = static_cast<std::int64_t>( std::floor( p[ 2 ] ) );
	double flBest = m_flPlaneReach;
	std::optional<Point_t> best;
	const std::int64_t nCells = static_cast<std::int64_t>( std::ceil( m_flPlaneReach ) );
	for ( std::int64_t dx = -nCells; dx <= nCells; dx++ )
		for ( std::int64_t dy = -nCells; dy <= nCells; dy++ )
			for ( std::int64_t dz = -nCells; dz <= nCells; dz++ )
			{
				const auto found = m_CornerCells.find( CornerCell( x + dx, y + dy, z + dz ) );
				if ( found == m_CornerCells.end() )
					continue;
				for ( const Point_t &corner : found->second )
				{
					if ( const double flDistance = map::Length( map::Subtract( corner, p ) ); flDistance < flBest )
					{
						flBest = flDistance;
						best = corner;
					}
				}
			}
	return best;
}

//-----------------------------------------------------------------------------
// Purpose: A solid built from moved planes, put back on the map's corners: each side goes to
//          the plane through its corners the map's faces have (facing nearly the way it did),
//          else on whole units. nullopt when nothing changed or the result isn't a solid.
//-----------------------------------------------------------------------------
std::optional<Solid_t> CDecompiler::RefitSolid( const Solid_t &solid )
{
	// The plane through the corners furthest apart, facing the way the side did, where all
	// of them lie on it.
	const auto fit = []( const std::vector<Point_t> &corners, const Plane_t &was ) -> std::optional<Plane_t> {
		std::optional<Plane_t> fitted;
		double flBest = 0.0;
		for ( std::size_t a = 1; a < corners.size(); a++ )
		{
			for ( std::size_t b = a + 1; b < corners.size(); b++ )
			{
				const double flArea = map::Length( map::Cross( map::Subtract( corners[ a ], corners[ 0 ] ), map::Subtract( corners[ b ], corners[ 0 ] ) ) );
				if ( flArea > flBest )
				{
					if ( auto through = map::PlaneFromPoints( { corners[ 0 ], corners[ a ], corners[ b ] } ) )
					{
						flBest = flArea;
						fitted = through;
					}
				}
			}
		}
		if ( fitted && map::Dot( fitted->m_Normal, was.m_Normal ) < 0.0 )
		{
			fitted = Plane_t{ map::Scale( fitted->m_Normal, -1.0 ), -fitted->m_flDistance };
		}
		const bool bFlat = fitted && std::all_of( corners.begin(), corners.end(), [ & ]( const Point_t &p ) { return std::abs( map::Dot( fitted->m_Normal, p ) - fitted->m_flDistance ) < REFIT_FLATNESS; } );
		return bFlat && map::Dot( fitted->m_Normal, was.m_Normal ) > REFIT_NORMAL_AGREEMENT ? fitted : std::nullopt;
	};
	std::vector<BrushPlane_t> planes;
	bool bChanged = false;
	for ( const Side_t &side : solid.m_Sides )
	{
		// The corners the map's faces have are exact; the others (where the side is hidden,
		// or meets a side whose corner isn't drawn) come from where the exact planes meet.
		std::vector<Point_t> exact;
		std::vector<Point_t> rounded;
		for ( const Point_t &p : side.m_Polygon )
		{
			// A brush entity's faces are stored around its origin; its sides were moved off it.
			if ( const auto corner = MapCornerNear( map::Subtract( p, solid.m_vecOrigin ) ) )
			{
				exact.push_back( map::Add( *corner, solid.m_vecOrigin ) );
			}
			rounded.push_back( { std::round( p[ 0 ] ), std::round( p[ 1 ] ), std::round( p[ 2 ] ) } );
		}
		Plane_t plane = side.m_Plane;
		const auto average = [ &plane ]( const std::vector<Point_t> &corners ) {
			double flSum = 0.0;
			for ( const Point_t &p : corners )
			{
				flSum += map::Dot( plane.m_Normal, p );
			}
			plane.m_flDistance = flSum / static_cast<double>( corners.size() );
		};
		if ( const auto fitted = exact.size() >= 3 ? fit( exact, plane ) : std::nullopt )
		{
			plane = *fitted;
		}
		else if ( !exact.empty() )
		{
			average( exact ); // too few to turn it: it keeps its way, through them
		}
		else if ( const auto onUnits = fit( rounded, plane ) )
		{
			plane = *onUnits;
		}
		else if ( !rounded.empty() )
		{
			average( rounded );
		}
		bChanged = bChanged || map::Length( map::Subtract( plane.m_Normal, side.m_Plane.m_Normal ) ) > 1e-9 || std::abs( plane.m_flDistance - side.m_Plane.m_flDistance ) > 1e-6;
		planes.push_back( { plane, side.m_nTexInfo, side.m_nPlaneKey } );
	}
	if ( !bChanged )
	{
		return std::nullopt;
	}
	// The sides are already where the entity's origin put them.
	auto refitted = BuildSolid( planes, {} );
	if ( !refitted )
	{
		return std::nullopt;
	}
	refitted->m_vecOrigin = solid.m_vecOrigin;
	refitted->m_nRecovered = solid.m_nRecovered;
	return refitted;
}

//-----------------------------------------------------------------------------
// Purpose: The plane of the lump nearest a face's own (facing its way, within reach of how
//          far a moved plane can be); -1 for none.
//-----------------------------------------------------------------------------
int CDecompiler::FindPlaneNear( Point_t vecNormal, double flDistance ) const
{
	constexpr double STEPS = 4.0;
	const auto bucket = []( int x, int y, int z ) { return ( x + 8 ) * 289 + ( y + 8 ) * 17 + ( z + 8 ); };
	if ( m_PlanesByNormal.empty() )
	{
		for ( std::size_t i = 0; i < m_Planes.size(); i++ )
		{
			const Point_t n = PlaneAt( i ).m_Normal;
			m_PlanesByNormal[ bucket( static_cast<int>( std::lround( n[ 0 ] * STEPS ) ), static_cast<int>( std::lround( n[ 1 ] * STEPS ) ), static_cast<int>( std::lround( n[ 2 ] * STEPS ) ) ) ].push_back( static_cast<int>( i ) );
		}
	}
	const int x = static_cast<int>( std::lround( vecNormal[ 0 ] * STEPS ) );
	const int y = static_cast<int>( std::lround( vecNormal[ 1 ] * STEPS ) );
	const int z = static_cast<int>( std::lround( vecNormal[ 2 ] * STEPS ) );
	int nBest = -1;
	double flBest = MOVED_PLANE_REACH;
	for ( int dx = -1; dx <= 1; dx++ )
		for ( int dy = -1; dy <= 1; dy++ )
			for ( int dz = -1; dz <= 1; dz++ )
			{
				const auto found = m_PlanesByNormal.find( bucket( x + dx, y + dy, z + dz ) );
				if ( found == m_PlanesByNormal.end() )
					continue;
				for ( const int nPlane : found->second )
				{
					const Plane_t plane = PlaneAt( static_cast<std::size_t>( nPlane ) );
					const double flApart = std::abs( plane.m_flDistance - flDistance );
					if ( map::Dot( plane.m_Normal, vecNormal ) > FACE_NORMAL_AGREEMENT && flApart < flBest )
					{
						flBest = flApart;
						nBest = nPlane;
					}
				}
			}
	return nBest;
}

//-----------------------------------------------------------------------------
// Purpose: The planes the sides lie on that a polygon whose middle is vecAt lies on too:
//          facing nearly its way, with vecAt within SHAPE_PLANE_APART of each. Judged at the
//          middle, not by distance from the world's: a plane worked out from corners the
//          compiler rounded to single floats leans a little, and far out in a big map that is
//          units off there.
//-----------------------------------------------------------------------------
std::vector<int> CDecompiler::ShapePlanesNear( const Plane_t &plane, Point_t vecAt, double flAgreement ) const
{
	std::vector<int> near;
	const std::int64_t x = std::llround( plane.m_Normal[ 0 ] * SHAPE_NORMAL_STEPS );
	const std::int64_t y = std::llround( plane.m_Normal[ 1 ] * SHAPE_NORMAL_STEPS );
	const std::int64_t z = std::llround( plane.m_Normal[ 2 ] * SHAPE_NORMAL_STEPS );
	const std::int64_t d = static_cast<std::int64_t>( std::floor( plane.m_flDistance / SHAPE_DISTANCE_CELL ) );
	for ( std::int64_t dx = -1; dx <= 1; dx++ )
		for ( std::int64_t dy = -1; dy <= 1; dy++ )
			for ( std::int64_t dz = -1; dz <= 1; dz++ )
				for ( std::int64_t dd = -1; dd <= 1; dd++ )
				{
					const auto found = m_ShapeCells.find( ShapeCell( x + dx, y + dy, z + dz, d + dd ) );
					if ( found == m_ShapeCells.end() )
						continue;
					for ( const int nPlane : found->second )
					{
						const Plane_t &other = m_ShapePlanes[ static_cast<std::size_t>( nPlane ) ];
						if ( map::Dot( other.m_Normal, plane.m_Normal ) > flAgreement && std::abs( map::Dot( other.m_Normal, vecAt ) - other.m_flDistance ) < SHAPE_PLANE_APART )
						{
							near.push_back( nPlane );
						}
					}
				}
	return near;
}

//-----------------------------------------------------------------------------
// Purpose: The number of the plane a side lies on (whose middle is vecAt): one a side
//          before it lies on, else a new one.
//-----------------------------------------------------------------------------
int CDecompiler::AddShapePlane( const Plane_t &plane, Point_t vecAt )
{
	if ( const auto near = ShapePlanesNear( plane, vecAt, SHAPE_PLANE_AGREEMENT ); !near.empty() )
	{
		return near.front();
	}
	m_ShapePlanes.push_back( plane );
	m_ShapeCells[ ShapeCell( std::llround( plane.m_Normal[ 0 ] * SHAPE_NORMAL_STEPS ), std::llround( plane.m_Normal[ 1 ] * SHAPE_NORMAL_STEPS ), std::llround( plane.m_Normal[ 2 ] * SHAPE_NORMAL_STEPS ), static_cast<std::int64_t>( std::floor( plane.m_flDistance / SHAPE_DISTANCE_CELL ) ) ) ].push_back( static_cast<int>( m_ShapePlanes.size() - 1 ) );
	return static_cast<int>( m_ShapePlanes.size() - 1 );
}

//-----------------------------------------------------------------------------
// Purpose: Each model (the world is the first, then one for each brush entity) has a tree of
//          its own, whose leaves list the brushes in them: that is the only record of which
//          brushes are a model's.
//-----------------------------------------------------------------------------
void CDecompiler::AssignBrushesToModels()
{
	const std::size_t nBrushes = m_Brushes.size();
	const std::size_t nNodes = m_Nodes.size();
	const std::size_t nLeafs = m_Leafs.size();
	m_BrushModels.assign( nBrushes, -1 );
	for ( std::size_t nModel = 0; nModel < m_Models.size(); nModel++ )
	{
		std::vector<int> stack{ m_Models[ nModel ].m_nHeadNode };
		std::size_t nVisited = 0;
		while ( !stack.empty() && nVisited++ <= nNodes + nLeafs )
		{
			const int nChild = stack.back();
			stack.pop_back();
			if ( nChild >= 0 )
			{
				if ( static_cast<std::size_t>( nChild ) < nNodes )
				{
					stack.push_back( m_Nodes[ static_cast<std::size_t>( nChild ) ].m_Children[ 0 ] );
					stack.push_back( m_Nodes[ static_cast<std::size_t>( nChild ) ].m_Children[ 1 ] );
				}
				continue;
			}
			// A negative child is a leaf: -1 is leaf 0.
			const std::size_t nLeaf = static_cast<std::size_t>( -1 - static_cast<std::int64_t>( nChild ) );
			if ( nLeaf >= nLeafs )
			{
				continue;
			}
			const std::size_t nFirst = m_Leafs[ nLeaf ].m_nFirstBrush;
			const std::size_t nCount = m_Leafs[ nLeaf ].m_nBrushes;
			for ( std::size_t i = nFirst; i < nFirst + nCount && i < m_LeafBrushes.size(); i++ )
			{
				const std::size_t nBrush = m_LeafBrushes[ i ];
				if ( nBrush < nBrushes && m_BrushModels[ nBrush ] < 0 )
				{
					m_BrushModels[ nBrush ] = static_cast<int>( nModel );
				}
			}
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: The entity lump's entities, as they are written: a brush entity's "model" "*3"
//          (its brushes are written inside it instead), the id Hammer gave it, and its
//          outputs told from its keys. The lump keeps outputs as keys like any other; what
//          gives one away is its value, "target,input,parameter,delay,times" (ESC between
//          them in newer games), ending in two numbers.
//-----------------------------------------------------------------------------
void CDecompiler::ReadEntities()
{
	m_Entities.emplace_back();
	m_Entities[ 0 ].m_bWorld = true;
	const auto isOutput = []( std::string_view szValue ) {
		const char chSeparator = szValue.find( '\x1b' ) != std::string_view::npos ? '\x1b' : ',';
		if ( std::count( szValue.begin(), szValue.end(), chSeparator ) != 4 )
		{
			return false;
		}
		const std::size_t nTimes = szValue.rfind( chSeparator );
		const std::size_t nDelay = szValue.rfind( chSeparator, nTimes - 1 );
		const auto isNumber = []( std::string_view szText ) {
			double flValue = 0.0;
			const auto result = std::from_chars( szText.data(), szText.data() + szText.size(), flValue );
			return result.ec == std::errc{} && result.ptr == szText.data() + szText.size();
		};
		return isNumber( szValue.substr( nTimes + 1 ) ) && isNumber( szValue.substr( nDelay + 1, nTimes - nDelay - 1 ) );
	};
	// The ids Hammer gave are kept where no two entities share one.
	std::map<int, int> idCounts;
	for ( const Entity_t &entity : *m_pEntities )
	{
		idCounts[ std::atoi( std::string( entity.Get( "hammerid" ) ).c_str() ) ]++;
	}
	for ( const auto &[ nId, nCount ] : idCounts )
	{
		if ( nId > 0 && nCount == 1 )
		{
			m_UsedIds.insert( nId );
		}
	}
	bool bWorldRead = false;
	for ( const Entity_t &entity : *m_pEntities )
	{
		const bool bWorld = !bWorldRead && SameName( entity.Get( "classname" ), "worldspawn" );
		if ( !bWorld )
		{
			m_Entities.emplace_back();
		}
		OutEntity_t &out = bWorld ? m_Entities[ 0 ] : m_Entities.back();
		bWorldRead = bWorldRead || bWorld;
		if ( !m_szEntitySource.empty() && !bWorld )
		{
			out.m_nRecovered |= RECOVERED_LUMP_FILE;
		}
		const int nHammerId = std::atoi( std::string( entity.Get( "hammerid" ) ).c_str() );
		out.m_nId = !bWorld && nHammerId > 0 && idCounts[ nHammerId ] == 1 ? nHammerId : 0;
		for ( const auto &[ szKey, szValue ] : entity.m_KeyValues )
		{
			if ( SameName( szKey, "hammerid" ) )
			{
				continue;
			}
			if ( SameName( szKey, "model" ) && szValue.starts_with( '*' ) )
			{
				const int nModel = std::atoi( szValue.c_str() + 1 );
				m_ModelOwner.emplace( nModel, m_Entities.size() - 1 );
				m_ModelOrigin[ nModel ] = ParsePoint( entity.Get( "origin" ) );
				continue;
			}
			if ( !bWorld && isOutput( szValue ) )
			{
				out.m_Outputs.emplace_back( szKey, szValue );
				continue;
			}
			out.m_Keys.emplace_back( szKey, szValue );
		}
	}
	if ( !bWorldRead )
	{
		m_Entities[ 0 ].m_Keys.emplace_back( "classname", "worldspawn" );
	}
	for ( OutEntity_t &entity : m_Entities )
	{
		if ( entity.m_nId == 0 )
		{
			entity.m_nId = NextId();
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: A brush model no entity names was an entity taken out of the map (its brushes
//          still in the model lump, which the map's hash covers): it is made a func_brush,
//          placed where the model's own origin says.
//-----------------------------------------------------------------------------
void CDecompiler::AddUnnamedModels()
{
	std::set<int> models;
	for ( const int nModel : m_BrushModels )
	{
		if ( nModel > 0 && !m_ModelOwner.contains( nModel ) )
		{
			models.insert( nModel );
		}
	}
	for ( const int nModel : models )
	{
		const Point_t vecOrigin = ToPoint( RecordAt( m_Models, static_cast<std::size_t>( nModel ) ).m_Origin );
		OutEntity_t &entity = m_Entities.emplace_back();
		entity.m_nId = NextId();
		entity.m_Keys.emplace_back( "classname", "func_brush" );
		if ( vecOrigin != Point_t{} )
		{
			entity.m_Keys.emplace_back( "origin", Vec( vecOrigin ) );
		}
		entity.m_nRecovered = RECOVERED_MODEL;
		entity.m_szComments = "Recovered: brush model *" + std::to_string( nModel ) + ", which no entity names; its class is lost.";
		m_ModelOwner[ nModel ] = m_Entities.size() - 1;
		m_ModelOrigin[ nModel ] = vecOrigin;
	}
	if ( !models.empty() )
	{
		m_Report.m_Recovered.push_back( std::to_string( models.size() ) + " brush models no entity names were made func_brush entities" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A convex solid from its planes: each side is a huge square on its plane cut down
//          by every other plane. Planes that leave no face (the compiler's bevels, a plane
//          given twice) give no side; nullopt when fewer than four are left.
//          vecOrigin moves it: a brush entity with an origin is stored around that origin.
//-----------------------------------------------------------------------------
std::optional<Solid_t> CDecompiler::BuildSolid( const std::vector<BrushPlane_t> &planes, Point_t vecOrigin )
{
	std::vector<BrushPlane_t> moved;
	for ( const BrushPlane_t &plane : planes )
	{
		BrushPlane_t next = plane;
		next.m_Plane.m_flDistance += map::Dot( plane.m_Plane.m_Normal, vecOrigin );
		const bool bRepeated = std::any_of( moved.begin(), moved.end(), [ & ]( const BrushPlane_t &other ) {
			return map::Dot( other.m_Plane.m_Normal, next.m_Plane.m_Normal ) > 1.0 - 1e-6 && std::abs( other.m_Plane.m_flDistance - next.m_Plane.m_flDistance ) < CLIP_EPSILON;
		} );
		if ( !bRepeated && map::Length( next.m_Plane.m_Normal ) > 0.5 )
		{
			moved.push_back( next );
		}
	}
	Solid_t solid;
	solid.m_vecOrigin = vecOrigin;
	std::vector<Point_t> winding;
	std::vector<Point_t> cut;
	for ( std::size_t i = 0; i < moved.size(); i++ )
	{
		map::BaseWinding( moved[ i ].m_Plane, WINDING_EXTENT, winding );
		for ( std::size_t j = 0; j < moved.size() && winding.size() >= 3; j++ )
		{
			if ( j != i )
			{
				map::ClipPolygon( winding, moved[ j ].m_Plane, CLIP_EPSILON, cut );
				winding.swap( cut );
			}
		}
		// Corners the cuts left on top of one another are one corner.
		std::vector<Point_t> polygon;
		for ( Point_t p : winding )
		{
			for ( double &flValue : p )
			{
				if ( std::abs( flValue - std::round( flValue ) ) < SNAP_EPSILON )
				{
					flValue = std::round( flValue );
				}
			}
			if ( polygon.empty() || map::Length( map::Subtract( polygon.back(), p ) ) > CLIP_EPSILON )
			{
				polygon.push_back( p );
			}
		}
		if ( polygon.size() > 1 && map::Length( map::Subtract( polygon.back(), polygon.front() ) ) <= CLIP_EPSILON )
		{
			polygon.pop_back();
		}
		if ( polygon.size() < 3 )
		{
			continue;
		}
		Side_t side;
		side.m_Plane = moved[ i ].m_Plane;
		side.m_Polygon = std::move( polygon );
		side.m_nTexInfo = moved[ i ].m_nTexInfo;
		side.m_nPlaneKey = moved[ i ].m_nPlaneKey;
		// The three corners furthest apart say the plane best, in the order that faces it
		// outwards.
		std::array<Point_t, 3> points{ side.m_Polygon[ 0 ], side.m_Polygon[ 1 ], side.m_Polygon[ 2 ] };
		double flBest = -1.0;
		for ( std::size_t a = 1; a < side.m_Polygon.size(); a++ )
		{
			for ( std::size_t b = a + 1; b < side.m_Polygon.size(); b++ )
			{
				const double flArea = map::Length( map::Cross( map::Subtract( side.m_Polygon[ a ], side.m_Polygon[ 0 ] ), map::Subtract( side.m_Polygon[ b ], side.m_Polygon[ 0 ] ) ) );
				if ( flArea > flBest )
				{
					flBest = flArea;
					points = { side.m_Polygon[ 0 ], side.m_Polygon[ a ], side.m_Polygon[ b ] };
				}
			}
		}
		auto written = map::PlaneFromPoints( points );
		if ( written && map::Dot( written->m_Normal, side.m_Plane.m_Normal ) < 0.0 )
		{
			std::swap( points[ 0 ], points[ 2 ] );
			written = map::PlaneFromPoints( points );
		}
		// A sliver of a side can come out, once its corners are rounded, on the very plane of
		// the side next to it: a map can't have two sides on one plane, and the sliver goes.
		const bool bRepeats = !written || std::any_of( solid.m_Sides.begin(), solid.m_Sides.end(), [ & ]( const Side_t &other ) {
			const auto plane = map::PlaneFromPoints( other.m_Points );
			return plane && map::Dot( plane->m_Normal, written->m_Normal ) > 1.0 - 1e-9 && std::abs( plane->m_flDistance - written->m_flDistance ) < CLIP_EPSILON;
		} );
		if ( bRepeats )
		{
			continue;
		}
		side.m_Points = points;
		solid.m_Sides.push_back( std::move( side ) );
	}
	if ( solid.m_Sides.size() < 4 )
	{
		return std::nullopt;
	}
	for ( Side_t &side : solid.m_Sides )
	{
		side.m_nId = m_nNextSideId++;
	}
	return solid;
}

//-----------------------------------------------------------------------------
// Purpose: Every brush of the lump as a solid, owned by the entity that names its model.
//          Brushes no model's tree holds go to the world.
//-----------------------------------------------------------------------------
void CDecompiler::BuildBrushes()
{
	const std::size_t nBrushes = m_Brushes.size();
	const std::size_t nSides = m_BrushSides.size();
	const std::size_t nPlanes = m_Planes.size();
	int nEmpty = 0;
	int nHidden = 0;
	int nRefitted = 0;
	// Each brush's sides follow the last one's: where a brush says it has none (a map made
	// hard to read hides them so), its sides are those up to the next brush's first.
	std::vector<int> firsts;
	for ( std::size_t nBrush = 0; nBrush < nBrushes; nBrush++ )
	{
		firsts.push_back( m_Brushes[ nBrush ].m_nFirstSide );
	}
	std::sort( firsts.begin(), firsts.end() );
	firsts.erase( std::unique( firsts.begin(), firsts.end() ), firsts.end() );
	for ( std::size_t nBrush = 0; nBrush < nBrushes; nBrush++ )
	{
		const int nFirst = m_Brushes[ nBrush ].m_nFirstSide;
		int nCount = m_Brushes[ nBrush ].m_nSides;
		std::uint32_t nContents = m_Brushes[ nBrush ].m_nContents;
		if ( m_bAreaportalsMarked && nContents != CONTENTS_AREAPORTAL )
		{
			nContents &= ~CONTENTS_AREAPORTAL;
		}
		bool bHidden = false;
		if ( m_Options.m_bUndoProtection && nFirst >= 0 && nCount < 4 )
		{
			const auto next = std::upper_bound( firsts.begin(), firsts.end(), nFirst );
			const int nGap = ( next != firsts.end() ? *next : static_cast<int>( nSides ) ) - nFirst;
			if ( nGap >= 4 && nGap <= MOST_HIDDEN_SIDES )
			{
				nCount = nGap;
				bHidden = true;
			}
		}
		if ( nFirst < 0 || nCount < 4 || static_cast<std::size_t>( nFirst ) + static_cast<std::size_t>( nCount ) > nSides )
		{
			nEmpty++;
			continue;
		}
		std::vector<BrushPlane_t> planes;
		for ( std::size_t i = static_cast<std::size_t>( nFirst ); i < static_cast<std::size_t>( nFirst + nCount ); i++ )
		{
			const std::size_t nPlane = m_BrushSides[ i ].m_nPlane;
			// Bevels are planes the compiler adds for collision; the map never had them.
			const bool bBevel = m_BrushSides[ i ].m_nBevel != 0;
			if ( !bBevel && nPlane < nPlanes )
			{
				planes.push_back( { BrushPlaneAt( nPlane ), m_BrushSides[ i ].m_nTexInfo, static_cast<int>( nPlane >> 1 ) } );
				// A plane along an axis moved off the grid goes back to the nearest unit first,
				// so a thin brush isn't turned inside out before its corners are found.
				Plane_t &plane = planes.back().m_Plane;
				const bool bAxial = std::count( plane.m_Normal.begin(), plane.m_Normal.end(), 0.0 ) == 2;
				const bool bFaced = nPlane < m_PlaneDistances.size() && !std::isnan( m_PlaneDistances[ nPlane ] );
				if ( m_bPlanesMoved && bAxial && !bFaced )
				{
					plane.m_flDistance = std::round( plane.m_flDistance );
				}
			}
		}
		const int nModel = m_BrushModels[ nBrush ];
		const auto owner = m_ModelOwner.find( nModel );
		const Point_t vecOrigin = owner != m_ModelOwner.end() ? m_ModelOrigin[ nModel ] : Point_t{};
		auto solid = BuildSolid( planes, vecOrigin );
		// A brush thinner than the noise on its planes can come out inside out: pushed out
		// by as far as the noise reaches it has room, and it is kept only once its corners
		// are the map's again.
		bool bPushedOut = false;
		if ( !solid && m_bPlanesMoved )
		{
			std::vector<BrushPlane_t> pushed = planes;
			for ( BrushPlane_t &plane : pushed )
			{
				plane.m_Plane.m_flDistance += m_flPlaneReach;
			}
			solid = BuildSolid( pushed, vecOrigin );
			bPushedOut = solid.has_value();
		}
		// Every brush of a map whose planes were moved is put back: those along the axes by
		// the rounding above, the rest by their corners.
		if ( solid && m_bPlanesMoved )
		{
			auto refitted = RefitSolid( *solid );
			if ( refitted )
			{
				solid = std::move( refitted );
			}
			else if ( bPushedOut )
			{
				solid.reset();
			}
		}
		if ( !solid )
		{
			nEmpty++;
			continue;
		}
		if ( m_bPlanesMoved )
		{
			solid->m_nRecovered |= RECOVERED_PLANES;
			nRefitted++;
		}
		solid->m_nContents = nContents;
		solid->m_nModel = nModel;
		solid->m_nOwner = owner != m_ModelOwner.end() ? static_cast<int>( owner->second ) : -1;
		if ( bHidden )
		{
			solid->m_nRecovered |= RECOVERED_SIDES;
			nHidden++;
		}
		m_Solids.push_back( std::move( *solid ) );
	}
	if ( nEmpty > 0 )
	{
		m_Report.m_Warnings.push_back( std::to_string( nEmpty ) + " brushes had no volume and were left out" );
	}
	if ( nHidden > 0 )
	{
		m_Report.m_Recovered.push_back( std::to_string( nHidden ) + " brushes said they had no sides; their sides were found after them" );
	}
	if ( m_bPlanesMoved )
	{
		m_Report.m_Recovered.push_back( "the planes had been moved off the map's corners: " + std::to_string( nRefitted ) + " brushes were put back on the corners the map's faces have" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The sides that weren't moved, by the plane they lie on, for finding the side a
//          face of the map was cut from.
//-----------------------------------------------------------------------------
void CDecompiler::IndexSides()
{
	m_SidesByPlane.clear();
	for ( std::uint32_t nSolid = 0; nSolid < m_Solids.size(); nSolid++ )
	{
		const Solid_t &solid = m_Solids[ nSolid ];
		// A face of a brush entity is stored around the model's origin; its sides were moved
		// off it. By plane number they can't be told apart from others there; by where they
		// lie they can, once moved back.
		if ( solid.m_vecOrigin != Point_t{} && !m_bMatchByShape )
		{
			continue;
		}
		for ( std::uint32_t nSide = 0; nSide < solid.m_Sides.size(); nSide++ )
		{
			const Side_t &side = solid.m_Sides[ nSide ];
			int nKey = side.m_nPlaneKey;
			if ( m_bMatchByShape )
			{
				Point_t vecMiddle{};
				for ( const Point_t &p : side.m_Polygon )
				{
					vecMiddle = map::Add( vecMiddle, map::Scale( p, 1.0 / static_cast<double>( side.m_Polygon.size() ) ) );
				}
				const Point_t vecLocal = map::Subtract( vecMiddle, solid.m_vecOrigin );
				nKey = AddShapePlane( { side.m_Plane.m_Normal, map::Dot( side.m_Plane.m_Normal, vecLocal ) }, vecLocal );
				m_Solids[ nSolid ].m_Sides[ nSide ].m_nShapeKey = nKey;
			}
			if ( nKey >= 0 )
			{
				m_SidesByPlane[ nKey ].emplace_back( nSolid, nSide );
			}
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: The game draws faces, not brush sides, so a face's material and texture axes are
//          what the map had; a brush side's are only used for what a trace hits, and a map
//          made hard to read can shuffle them. When too few sides agree with the faces on
//          them, every side a face was cut from takes that face's, and the sides no face
//          shows (their material is lost) are nodraw, or the tool a brush with no face at all
//          was (FacelessMaterial). Sides moved to an entity's origin are matched only where
//          faces are matched by where they lie (m_bMatchByShape); elsewhere they keep theirs.
//-----------------------------------------------------------------------------
void CDecompiler::MatchSideMaterials()
{
	std::map<Side_t *, int> faceTexInfo; // by side: the first face found on it
	std::size_t nAgreeing = 0;
	const auto match = [ & ] {
		faceTexInfo.clear();
		nAgreeing = 0;
		for ( std::size_t nFace = 0; nFace < m_Faces.size(); nFace++ )
		{
			const auto face = FaceAt( static_cast<int>( nFace ) );
			Side_t *pSide = face && face->m_nTexInfo >= 0 ? FindSideForFace( static_cast<int>( nFace ) ) : nullptr;
			if ( !pSide || faceTexInfo.contains( pSide ) )
			{
				continue;
			}
			faceTexInfo.emplace( pSide, face->m_nTexInfo );
			nAgreeing += SameName( MaterialOf( pSide->m_nTexInfo ), MaterialOf( face->m_nTexInfo ) ) ? 1 : 0;
		}
	};
	match();
	if ( !m_Options.m_bUndoProtection || faceTexInfo.empty() || static_cast<double>( nAgreeing ) >= SIDE_MATERIALS_SHUFFLED * static_cast<double>( faceTexInfo.size() ) )
	{
		return;
	}
	// Shuffled: the faces are matched again by where they lie, which finds brush entities'
	// sides too (a plane's number can't tell copies of one apart) and lets the sides whose
	// faces were merged into a neighbour's be found below.
	if ( !m_bMatchByShape )
	{
		m_bMatchByShape = true;
		IndexSides();
		match();
	}
	m_bMaterialsShuffled = true;
	const std::size_t nFound = faceTexInfo.size();
	const int nMerged = MatchMergedSides( faceTexInfo );
	int nTools = 0;
	for ( Solid_t &solid : m_Solids )
	{
		if ( solid.m_vecOrigin != Point_t{} && !m_bMatchByShape )
		{
			continue;
		}
		bool bDrawn = false;
		for ( Side_t &side : solid.m_Sides )
		{
			const auto found = faceTexInfo.find( &side );
			side.m_nTexInfo = found != faceTexInfo.end() ? found->second : -1;
			bDrawn = bDrawn || found != faceTexInfo.end();
		}
		// A brush the game draws no face of is a tool brush: what it blocks says which.
		if ( !bDrawn )
		{
			const std::string_view szTool = FacelessMaterial( solid.m_nContents );
			for ( Side_t &side : solid.m_Sides )
			{
				side.m_szMaterial = szTool;
			}
			nTools += szTool != NODRAW ? 1 : 0;
		}
		solid.m_nRecovered |= RECOVERED_MATERIALS;
	}
	m_Report.m_Recovered.push_back( "the brushes' materials had been shuffled (" + std::to_string( nFound - nAgreeing ) + " of " + std::to_string( nFound ) + " sides disagreed with the faces drawn on them): each side took its face's (" + std::to_string( nMerged ) + " that of a neighbour's face it was merged into), and the sides no face shows are nodraw; " + std::to_string( nTools ) + " brushes with no face drawn were given the clip their contents say" );
}

//-----------------------------------------------------------------------------
// Purpose: The compiler merges faces on one plane with one material across brushes, so a
//          side can be drawn by a face whose middle lies in a neighbouring brush's side: each
//          side no face was found on takes the material of a face of its model on its plane
//          (by shape) that overlaps it. How many did.
//-----------------------------------------------------------------------------
int CDecompiler::MatchMergedSides( std::map<Side_t *, int> &faceTexInfo )
{
	// The faces by the planes the sides are filed by; displacements' faces aren't on theirs.
	std::unordered_map<int, std::vector<int>> facesByPlane;
	for ( std::size_t nFace = 0; nFace < m_Faces.size(); nFace++ )
	{
		if ( m_Faces[ nFace ].m_nDisp >= 0 )
		{
			continue;
		}
		const auto face = FaceAt( static_cast<int>( nFace ) );
		const auto own = face && face->m_nTexInfo >= 0 ? PlaneOfCorners( face->m_Points ) : std::nullopt;
		if ( !own )
		{
			continue;
		}
		Point_t vecMiddle{};
		for ( const Point_t &p : face->m_Points )
		{
			vecMiddle = map::Add( vecMiddle, map::Scale( p, 1.0 / static_cast<double>( face->m_Points.size() ) ) );
		}
		for ( const int nPlane : ShapePlanesNear( *own, vecMiddle, FACE_SHAPE_AGREEMENT ) )
		{
			facesByPlane[ nPlane ].push_back( static_cast<int>( nFace ) );
		}
	}
	int nMerged = 0;
	for ( Solid_t &solid : m_Solids )
	{
		for ( Side_t &side : solid.m_Sides )
		{
			const auto faces = facesByPlane.find( side.m_nShapeKey );
			if ( side.m_Polygon.empty() || faceTexInfo.contains( &side ) || faces == facesByPlane.end() )
			{
				continue;
			}
			for ( const int nFace : faces->second )
			{
				if ( m_FaceModels[ static_cast<std::size_t>( nFace ) ] != solid.m_nModel )
				{
					continue;
				}
				const auto face = FaceAt( nFace );
				if ( !face || map::Dot( face->m_vecNormal, side.m_Plane.m_Normal ) < 0.9 )
				{
					continue;
				}
				// The side moved back by its entity's origin, as the face is stored.
				std::vector<Point_t> polygon;
				for ( const Point_t &p : side.m_Polygon )
				{
					polygon.push_back( map::Subtract( p, solid.m_vecOrigin ) );
				}
				const bool bInside = PolygonsOverlap( polygon, face->m_Points, side.m_Plane.m_Normal );
				if ( bInside )
				{
					faceTexInfo.emplace( &side, face->m_nTexInfo );
					nMerged++;
					break;
				}
			}
		}
	}
	return nMerged;
}

//-----------------------------------------------------------------------------
// Purpose: The brush side a face was cut from: one on the face's plane, facing its way, with
//          the face's middle inside it. Where several brushes' sides overlap there, the one
//          with the face's material is taken. Null when there is none.
//-----------------------------------------------------------------------------
Side_t *CDecompiler::FindSideForFace( int nFace, bool bWhole )
{
	const auto face = FaceAt( nFace );
	if ( !face )
	{
		return nullptr;
	}
	Point_t vecMiddle{};
	for ( const Point_t &p : face->m_Points )
	{
		vecMiddle = map::Add( vecMiddle, p );
	}
	vecMiddle = map::Scale( vecMiddle, 1.0 / static_cast<double>( face->m_Points.size() ) );
	std::vector<int> planes{ face->m_nPlaneKey };
	if ( m_bMatchByShape )
	{
		const auto own = PlaneOfCorners( face->m_Points );
		planes = own ? ShapePlanesNear( *own, vecMiddle, FACE_SHAPE_AGREEMENT ) : std::vector<int>{};
	}
	std::vector<std::pair<std::uint32_t, std::uint32_t>> candidates;
	for ( const int nPlane : planes )
	{
		if ( const auto sides = m_SidesByPlane.find( nPlane ); sides != m_SidesByPlane.end() )
		{
			candidates.insert( candidates.end(), sides->second.begin(), sides->second.end() );
		}
	}
	const std::string szMaterial = MaterialOf( face->m_nTexInfo );
	Side_t *pFound = nullptr;
	for ( const auto &[ nSolid, nSide ] : candidates )
	{
		// Copies of one brush entity (doors alike, each around its own origin) lie on the
		// same planes: a face is only its own model's.
		const int nFaceModel = static_cast<std::size_t>( nFace ) < m_FaceModels.size() ? m_FaceModels[ static_cast<std::size_t>( nFace ) ] : -1;
		if ( m_bMatchByShape && nFaceModel >= 0 && m_Solids[ nSolid ].m_nModel != nFaceModel )
		{
			continue;
		}
		Side_t &side = m_Solids[ nSolid ].m_Sides[ nSide ];
		if ( map::Dot( side.m_Plane.m_Normal, face->m_vecNormal ) < 0.9 )
		{
			continue;
		}
		// The side was moved to its entity's origin; the face wasn't.
		const Point_t vecAt = map::Add( vecMiddle, m_Solids[ nSolid ].m_vecOrigin );
		if ( bWhole )
		{
			bool bSame = side.m_Polygon.size() == face->m_Points.size();
			for ( std::size_t i = 0; i < face->m_Points.size() && bSame; i++ )
			{
				const Point_t p = map::Add( face->m_Points[ i ], m_Solids[ nSolid ].m_vecOrigin );
				bSame = std::ranges::any_of( side.m_Polygon, [ & ]( const Point_t &q ) { return map::Length( map::Subtract( p, q ) ) < DISPLACEMENT_CORNER; } );
			}
			if ( !bSame )
			{
				continue;
			}
		}
		bool bInside = true;
		for ( std::size_t i = 0; i < side.m_Polygon.size() && bInside; i++ )
		{
			const Point_t a = side.m_Polygon[ i ];
			const Point_t b = side.m_Polygon[ ( i + 1 ) % side.m_Polygon.size() ];
			// The polygon goes clockwise seen from in front: inside is to the right of each edge.
			bInside = map::Dot( map::Cross( map::Subtract( b, a ), map::Subtract( vecAt, a ) ), side.m_Plane.m_Normal ) <= 0.5 * map::Length( map::Subtract( b, a ) );
		}
		if ( !bInside )
		{
			continue;
		}
		if ( SameName( MaterialOf( side.m_nTexInfo ), szMaterial ) )
		{
			return &side;
		}
		pFound = pFound ? pFound : &side;
	}
	return pFound;
}

//-----------------------------------------------------------------------------
// Purpose: Each displacement goes back on the brush side its face came from. The compiler
//          doesn't always keep a displacement's brush; then one is made under the face, its
//          other sides nodraw.
//-----------------------------------------------------------------------------
void CDecompiler::AttachDisplacements()
{
	int nLost = 0;
	for ( std::size_t nDisp = 0; nDisp < m_DispInfo.size(); nDisp++ )
	{
		const int nPower = m_DispInfo[ nDisp ].m_nPower;
		const int nFirstVert = m_DispInfo[ nDisp ].m_nFirstVert;
		const int nFace = m_DispInfo[ nDisp ].m_nFace;
		const std::size_t nVerts = nPower >= 2 && nPower <= 4 ? static_cast<std::size_t>( ( ( 1 << nPower ) + 1 ) * ( ( 1 << nPower ) + 1 ) ) : 0;
		const auto face = FaceAt( nFace );
		if ( nVerts == 0 || nFirstVert < 0 || static_cast<std::size_t>( nFirstVert ) + nVerts > m_DispVerts.size() || !face || face->m_Points.size() != 4 )
		{
			nLost++;
			continue;
		}
		Side_t *pSide = FindSideForFace( nFace, true );
		if ( !pSide || pSide->m_nDisp >= 0 )
		{
			// A slab under the face: the face's plane, one through each edge, and the back.
			Point_t vecMiddle{};
			for ( const Point_t &p : face->m_Points )
			{
				vecMiddle = map::Add( vecMiddle, map::Scale( p, 0.25 ) );
			}
			const Point_t n = face->m_vecNormal;
			std::vector<BrushPlane_t> planes;
			planes.push_back( { { n, map::Dot( n, face->m_Points[ 0 ] ) }, face->m_nTexInfo, -1 } );
			planes.push_back( { { map::Scale( n, -1.0 ), -( map::Dot( n, face->m_Points[ 0 ] ) - DISPLACEMENT_THICKNESS ) }, -1, -1 } );
			for ( std::size_t i = 0; i < 4; i++ )
			{
				const Point_t a = face->m_Points[ i ];
				Point_t vecOut = map::Normalized( map::Cross( map::Subtract( face->m_Points[ ( i + 1 ) % 4 ], a ), n ) );
				if ( map::Dot( vecOut, map::Subtract( vecMiddle, a ) ) > 0.0 )
				{
					vecOut = map::Scale( vecOut, -1.0 );
				}
				planes.push_back( { { vecOut, map::Dot( vecOut, a ) }, -1, -1 } );
			}
			auto solid = BuildSolid( planes, {} );
			if ( !solid || solid->m_Sides[ 0 ].m_Polygon.size() != 4 || map::Dot( solid->m_Sides[ 0 ].m_Plane.m_Normal, n ) < 0.99 )
			{
				nLost++;
				continue;
			}
			solid->m_nRecovered |= RECOVERED_DISPLACEMENT;
			m_Solids.push_back( std::move( *solid ) );
			pSide = &m_Solids.back().m_Sides[ 0 ];
		}
		pSide->m_nDisp = static_cast<int>( nDisp );
		if ( m_bMaterialsShuffled )
		{
			pSide->m_nTexInfo = face->m_nTexInfo;
			pSide->m_szMaterial = {};
		}
		m_FaceSides[ nFace ] = pSide->m_nId;
		m_Report.m_nDisplacements++;
	}
	if ( nLost > 0 )
	{
		m_Report.m_Warnings.push_back( std::to_string( nLost ) + " displacements couldn't be put back on a brush" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An areaportal's brush is compiled into the world, and its entity keeps only a
//          number. The portal lump has that number with the portal's outline: the areaportal
//          brush around the outline is the entity's.
//-----------------------------------------------------------------------------
void CDecompiler::AttachAreaportals()
{
	const auto portals = ReadRecords<VtRsBspAreaPortal_t>( VT_RS_BSP_KIND_AREAPORTAL, Lump( LUMP_AREAPORTALS ) );
	const auto verts = ReadRecords<VtRsBspVertex_t>( VT_RS_BSP_KIND_VERTEX, Lump( LUMP_CLIP_PORTAL_VERTS ) );
	int nSlabs = 0;
	for ( std::size_t nEntity = 1; nEntity < m_Entities.size(); nEntity++ )
	{
		const OutEntity_t &entity = m_Entities[ nEntity ];
		const auto key = std::find_if( entity.m_Keys.begin(), entity.m_Keys.end(), []( const auto &pair ) { return SameName( pair.first, "portalnumber" ); } );
		if ( key == entity.m_Keys.end() )
		{
			continue;
		}
		const int nNumber = std::atoi( key->second.c_str() );
		std::vector<Point_t> outline;
		int nPlane = -1;
		for ( std::size_t i = 0; i < portals.size() && outline.empty(); i++ )
		{
			if ( portals[ i ].m_nKey != nNumber )
			{
				continue;
			}
			nPlane = portals[ i ].m_nPlane;
			const std::size_t nFirst = portals[ i ].m_nFirstVert;
			const std::size_t nCount = portals[ i ].m_nVerts;
			for ( std::size_t j = nFirst; j < nFirst + nCount && j < verts.size(); j++ )
			{
				outline.push_back( ToPoint( verts[ j ].m_Point ) );
			}
		}
		if ( outline.size() < 3 )
		{
			continue;
		}
		bool bFound = false;
		for ( Solid_t &solid : m_Solids )
		{
			if ( solid.m_nOwner >= 0 || !( solid.m_nContents & CONTENTS_AREAPORTAL ) )
			{
				continue;
			}
			const bool bAround = std::all_of( outline.begin(), outline.end(), [ & ]( const Point_t &p ) {
				return std::all_of( solid.m_Sides.begin(), solid.m_Sides.end(), [ & ]( const Side_t &side ) { return side.m_Plane.Distance( p ) < 1.0; } );
			} );
			if ( bAround )
			{
				solid.m_nOwner = static_cast<int>( nEntity );
				// An areaportal draws no face, so its sides keep whatever texinfo the compiler
				// gave them (older ones, any at all); the compiler makes a brush an areaportal
				// by its material, which has to be the areaportal's again.
				for ( Side_t &side : solid.m_Sides )
				{
					side.m_szMaterial = "TOOLS/TOOLSAREAPORTAL";
				}
				bFound = true;
				break;
			}
		}
		// Some compilers keep no brush for a portal: it comes back from its outline.
		if ( !bFound && nPlane >= 0 && static_cast<std::size_t>( nPlane ) < m_Planes.size() )
		{
			if ( std::optional<Solid_t> solid = SlabSolid( BrushPlaneAt( static_cast<std::size_t>( nPlane ) ), outline ) )
			{
				for ( Side_t &side : solid->m_Sides )
				{
					side.m_szMaterial = "TOOLS/TOOLSAREAPORTAL";
				}
				solid->m_nContents = CONTENTS_AREAPORTAL;
				solid->m_nOwner = static_cast<int>( nEntity );
				m_Solids.push_back( std::move( *solid ) );
				nSlabs++;
			}
		}
	}
	if ( nSlabs > 0 )
	{
		m_Report.m_Warnings.push_back( std::to_string( nSlabs ) + " areaportals came back as slabs from their outlines: the compiler kept no brush for them" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A thin brush for a face whose own brush is gone: the face, its back SLAB_THICKNESS
//          behind it, and a side along each edge.
//-----------------------------------------------------------------------------
std::optional<Solid_t> CDecompiler::SlabSolid( const Plane_t &plane, const std::vector<Point_t> &outline )
{
	std::vector<BrushPlane_t> slab{ { plane, -1, -1 }, { Plane_t{ map::Scale( plane.m_Normal, -1.0 ), -plane.m_flDistance + SLAB_THICKNESS }, -1, -1 } };
	Point_t vecMiddle{};
	for ( const Point_t &p : outline )
	{
		vecMiddle = map::Add( vecMiddle, map::Scale( p, 1.0 / static_cast<double>( outline.size() ) ) );
	}
	for ( std::size_t i = 0; i < outline.size(); i++ )
	{
		const Point_t vecEdge = map::Subtract( outline[ ( i + 1 ) % outline.size() ], outline[ i ] );
		Point_t vecOut = map::Cross( vecEdge, plane.m_Normal );
		if ( map::Length( vecOut ) < 1e-6 )
		{
			continue;
		}
		vecOut = map::Normalized( vecOut );
		if ( map::Dot( vecOut, map::Subtract( outline[ i ], vecMiddle ) ) < 0.0 )
		{
			vecOut = map::Scale( vecOut, -1.0 );
		}
		slab.push_back( { Plane_t{ vecOut, map::Dot( vecOut, outline[ i ] ) }, -1, -1 } );
	}
	std::optional<Solid_t> solid = BuildSolid( slab, {} );
	return BuildSolid( slab, {} );
}

//-----------------------------------------------------------------------------
// Purpose: The compiler turns an occluder's brushes into polygons, one per face that
//          occludes, with its plane, and drops the brushes; the entity keeps only a number.
//          The brush comes back from the polygons' planes where they close around it (a whole
//          occluder brush); where they don't, each polygon becomes a thin slab, occluding on
//          its face.
//-----------------------------------------------------------------------------
void CDecompiler::AttachOccluders()
{
	const std::vector<std::byte> lump = Lump( LUMP_OCCLUSION );
	std::size_t nAt = 0;
	const auto readInt = [ & ]( std::int32_t &n ) {
		if ( nAt + 4 > lump.size() )
		{
			return false;
		}
		std::memcpy( &n, lump.data() + nAt, 4 );
		nAt += 4;
		return true;
	};
	// Version 2 added each occluder's area.
	const std::size_t nOccluderSize = m_Bsp.GetLumps()[ LUMP_OCCLUSION ].m_nVersion >= 2 ? 40 : 36;
	struct Occluder_t
	{
		std::int32_t m_nFirstPoly = 0, m_nPolys = 0;
	};
	struct Poly_t
	{
		std::int32_t m_nFirstVertex = 0, m_nVertices = 0, m_nPlane = 0;
	};
	std::int32_t nOccluders = 0;
	if ( !readInt( nOccluders ) || nOccluders <= 0 || static_cast<std::size_t>( nOccluders ) > ( lump.size() - nAt ) / nOccluderSize )
	{
		return;
	}
	std::vector<Occluder_t> occluders( static_cast<std::size_t>( nOccluders ) );
	for ( Occluder_t &occluder : occluders )
	{
		std::int32_t nFlags = 0;
		readInt( nFlags );
		readInt( occluder.m_nFirstPoly );
		readInt( occluder.m_nPolys );
		nAt += nOccluderSize - 12;
	}
	std::int32_t nPolys = 0;
	if ( !readInt( nPolys ) || nPolys < 0 || static_cast<std::size_t>( nPolys ) > ( lump.size() - nAt ) / 12 )
	{
		return;
	}
	std::vector<Poly_t> polys( static_cast<std::size_t>( nPolys ) );
	for ( Poly_t &poly : polys )
	{
		readInt( poly.m_nFirstVertex );
		readInt( poly.m_nVertices );
		readInt( poly.m_nPlane );
	}
	std::int32_t nIndices = 0;
	if ( !readInt( nIndices ) || nIndices < 0 || static_cast<std::size_t>( nIndices ) > ( lump.size() - nAt ) / 4 )
	{
		return;
	}
	std::vector<std::int32_t> indices( static_cast<std::size_t>( nIndices ) );
	for ( std::int32_t &nIndex : indices )
	{
		readInt( nIndex );
	}

	int nSlabs = 0;
	for ( std::size_t nEntity = 1; nEntity < m_Entities.size(); nEntity++ )
	{
		OutEntity_t &entity = m_Entities[ nEntity ];
		const auto key = std::find_if( entity.m_Keys.begin(), entity.m_Keys.end(), []( const auto &pair ) { return SameName( pair.first, "occludernumber" ); } );
		if ( key == entity.m_Keys.end() )
		{
			continue;
		}
		const int nNumber = std::atoi( key->second.c_str() );
		// The compiler numbers occluders itself; Hammer neither needs nor keeps the number.
		entity.m_Keys.erase( key );
		std::erase_if( entity.m_Keys, []( const auto &pair ) { return SameName( pair.first, "model" ) && pair.second.empty(); } );
		if ( nNumber < 0 || static_cast<std::size_t>( nNumber ) >= occluders.size() )
		{
			continue;
		}
		const Occluder_t &occluder = occluders[ static_cast<std::size_t>( nNumber ) ];
		std::vector<std::pair<Plane_t, std::vector<Point_t>>> faces;
		for ( std::int32_t nPoly = occluder.m_nFirstPoly; nPoly >= 0 && nPoly < occluder.m_nFirstPoly + occluder.m_nPolys && static_cast<std::size_t>( nPoly ) < polys.size(); nPoly++ )
		{
			const Poly_t &poly = polys[ static_cast<std::size_t>( nPoly ) ];
			std::vector<Point_t> outline;
			for ( std::int32_t i = poly.m_nFirstVertex; i >= 0 && i < poly.m_nFirstVertex + poly.m_nVertices && static_cast<std::size_t>( i ) < indices.size(); i++ )
			{
				const std::int32_t nVertex = indices[ static_cast<std::size_t>( i ) ];
				if ( nVertex >= 0 && static_cast<std::size_t>( nVertex ) < m_Vertexes.size() )
				{
					outline.push_back( ToPoint( m_Vertexes[ static_cast<std::size_t>( nVertex ) ].m_Point ) );
				}
			}
			if ( outline.size() >= 3 && poly.m_nPlane >= 0 && static_cast<std::size_t>( poly.m_nPlane ) < m_Planes.size() )
			{
				faces.emplace_back( BrushPlaneAt( static_cast<std::size_t>( poly.m_nPlane ) ), std::move( outline ) );
			}
		}
		// Some compilers keep the brushes, with no model's tree holding them (so they would be
		// the world's) and their occluder material still on: those the polygons lie on are
		// the occluder's own.
		bool bKept = false;
		for ( Solid_t &solid : m_Solids )
		{
			if ( solid.m_nModel >= 0 || solid.m_nOwner >= 0 )
			{
				continue;
			}
			const bool bOccluder = std::ranges::any_of( solid.m_Sides, [ & ]( const Side_t &side ) { return side.m_szMaterial.empty() && SameName( MaterialOf( side.m_nTexInfo ), "TOOLS/TOOLSOCCLUDER" ); } );
			const bool bOnIt = bOccluder && std::ranges::any_of( faces, [ & ]( const auto &face ) {
				return std::ranges::all_of( face.second, [ & ]( const Point_t &p ) {
					return std::ranges::all_of( solid.m_Sides, [ & ]( const Side_t &side ) { return side.m_Plane.Distance( p ) < OCCLUDER_ON_PLANE; } );
				} );
			} );
			if ( bOnIt )
			{
				solid.m_nOwner = static_cast<int>( nEntity );
				bKept = true;
			}
		}
		if ( bKept )
		{
			continue;
		}
		const auto occluding = []( Solid_t &solid ) {
			for ( Side_t &side : solid.m_Sides )
			{
				side.m_szMaterial = "TOOLS/TOOLSOCCLUDER";
			}
		};
		// Whole: every polygon lies on the solid its planes make.
		std::vector<BrushPlane_t> planes;
		for ( const auto &[ plane, outline ] : faces )
		{
			planes.push_back( { plane, -1, -1 } );
		}
		std::optional<Solid_t> whole = faces.size() >= 4 ? BuildSolid( planes, {} ) : std::nullopt;
		if ( whole )
		{
			const bool bOnIt = std::ranges::all_of( faces, [ & ]( const auto &face ) {
				return std::ranges::all_of( face.second, [ & ]( const Point_t &p ) {
					return std::ranges::all_of( whole->m_Sides, [ & ]( const Side_t &side ) { return side.m_Plane.Distance( p ) < OCCLUDER_ON_PLANE; } );
				} );
			} );
			if ( !bOnIt )
			{
				whole.reset();
			}
		}
		if ( whole )
		{
			occluding( *whole );
			whole->m_nOwner = static_cast<int>( nEntity );
			m_Solids.push_back( std::move( *whole ) );
			continue;
		}
		for ( const auto &[ plane, outline ] : faces )
		{
			std::optional<Solid_t> solid = SlabSolid( plane, outline );
			if ( !solid )
			{
				continue;
			}
			// Only the face occludes; the rest of the slab draws nothing.
			for ( Side_t &side : solid->m_Sides )
			{
				const bool bFace = map::Dot( side.m_Plane.m_Normal, plane.m_Normal ) > 0.999 && std::abs( side.m_Plane.m_flDistance - plane.m_flDistance ) < OCCLUDER_ON_PLANE;
				side.m_szMaterial = bFace ? "TOOLS/TOOLSOCCLUDER" : "TOOLS/TOOLSNODRAW";
			}
			solid->m_nOwner = static_cast<int>( nEntity );
			m_Solids.push_back( std::move( *solid ) );
			nSlabs++;
		}
	}
	if ( nSlabs > 0 )
	{
		m_Report.m_Warnings.push_back( std::to_string( nSlabs ) + " occluder faces came back as slabs: their brushes' other sides didn't occlude" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: func_detail and (in Counter-Strike) func_ladder brushes are compiled into the
//          world and their entities dropped; the brushes' contents say what they were. Each
//          gets an entity of its own: which brushes shared one isn't recorded.
//-----------------------------------------------------------------------------
void CDecompiler::AddDetailAndLadders()
{
	for ( Solid_t &solid : m_Solids )
	{
		if ( solid.m_nOwner >= 0 || !( solid.m_nContents & ( CONTENTS_DETAIL | CONTENTS_LADDER ) ) )
		{
			continue;
		}
		OutEntity_t entity;
		entity.m_nId = NextId();
		entity.m_Keys.emplace_back( "classname", solid.m_nContents & CONTENTS_LADDER ? "func_ladder" : "func_detail" );
		solid.m_nOwner = static_cast<int>( m_Entities.size() );
		m_Entities.push_back( std::move( entity ) );
	}
}

//-----------------------------------------------------------------------------
// Purpose: prop_static entities from the game lump's static props: the model names, then
//          the leaves they are in, then the props. A prop's record grew with each version of
//          the lump, always at its end, so its size is found from the bytes left and only
//          the part every version has is read (with the flags where the size says they are).
//-----------------------------------------------------------------------------
void CDecompiler::AddStaticProps()
{
	const Lump_t &gameLump = m_Bsp.GetLumps()[ LUMP_GAME ];
	const std::vector<std::byte> directory = Lump( LUMP_GAME );
	if ( directory.size() < 4 )
	{
		return;
	}
	const VtRsBspLump_t place{ gameLump.m_nOffset, gameLump.m_nLength, gameLump.m_nVersion, gameLump.m_nUncompressed };
	const VtRsBspStaticProps_t *pRead = vt_rs_bsp_static_props( reinterpret_cast<const std::uint8_t *>( m_File.data() ), m_File.size(), place, reinterpret_cast<const std::uint8_t *>( directory.data() ), directory.size(), &UnpackLzmaForRust, nullptr );
	if ( pRead->m_nStatus == VT_RS_BSP_PROPS_NO_UNPACK )
	{
		m_Report.m_Warnings.emplace_back( "the static props wouldn't unpack" );
	}
	else if ( pRead->m_nStatus == VT_RS_BSP_PROPS_LAYOUT )
	{
		m_Report.m_Warnings.push_back( "the static props (version " + std::to_string( pRead->m_nVersion ) + ") aren't in a layout this reads" );
	}
	for ( std::size_t nProp = 0; nProp < pRead->m_nProps; nProp++ )
	{
		const VtRsBspStaticProp_t &prop = pRead->m_pProps[ nProp ];
		const VtRsBspName_t &name = pRead->m_pNames[ prop.m_nName ];
		OutEntity_t entity;
		entity.m_nId = NextId();
		entity.m_Keys.emplace_back( "classname", "prop_static" );
		entity.m_Keys.emplace_back( "angles", Vec( ToPoint( prop.m_Angles ) ) );
		entity.m_Keys.emplace_back( "model", std::string( name.m_pData, name.m_nSize ) );
		entity.m_Keys.emplace_back( "skin", std::to_string( prop.m_nSkin ) );
		entity.m_Keys.emplace_back( "solid", std::to_string( prop.m_nSolid ) );
		entity.m_Keys.emplace_back( "fademindist", Num( prop.m_flFadeMin ) );
		entity.m_Keys.emplace_back( "fademaxdist", Num( prop.m_flFadeMax ) );
		if ( prop.m_bHasFadeScale )
		{
			entity.m_Keys.emplace_back( "fadescale", Num( prop.m_flFadeScale ) );
		}
		entity.m_Keys.emplace_back( "ignorenormals", prop.m_nFlags & 0x8 ? "1" : "0" );
		entity.m_Keys.emplace_back( "disableshadows", prop.m_nFlags & 0x10 ? "1" : "0" );
		entity.m_Keys.emplace_back( "screenspacefade", prop.m_nFlags & 0x20 ? "1" : "0" );
		entity.m_Keys.emplace_back( "disablevertexlighting", prop.m_nFlags & 0x40 ? "1" : "0" );
		entity.m_Keys.emplace_back( "disableselfshadowing", prop.m_nFlags & 0x80 ? "1" : "0" );
		entity.m_Keys.emplace_back( "origin", Vec( ToPoint( prop.m_Origin ) ) );
		m_Entities.push_back( std::move( entity ) );
		m_Report.m_nStaticProps++;
	}
	vt_rs_bsp_static_props_free( pRead );
}

//-----------------------------------------------------------------------------
// Purpose: info_overlay entities from the overlay lump. The lump lists the faces an overlay
//          lies on, where the map listed brush sides: each face's side is found again. The
//          U axis is kept in the spare thirds of the first three corners, and whether V
//          runs the other way in the fourth's.
//-----------------------------------------------------------------------------
void CDecompiler::AddOverlays()
{
	const auto overlays = ReadRecords<VtRsBspOverlay_t>( VT_RS_BSP_KIND_OVERLAY, Lump( LUMP_OVERLAYS ) );
	int nLoose = 0;
	for ( const VtRsBspOverlay_t &overlay : overlays )
	{
		const std::uint16_t nCountAndOrder = overlay.m_nFacesAndOrder;
		const int nFaces = std::min<int>( nCountAndOrder & 0x3fff, OVERLAY_FACES );
		std::vector<int> sides;
		for ( int i = 0; i < nFaces; i++ )
		{
			const int nFace = overlay.m_Faces[ i ];
			auto found = m_FaceSides.find( nFace );
			if ( found == m_FaceSides.end() )
			{
				const Side_t *pSide = FindSideForFace( nFace );
				found = m_FaceSides.emplace( nFace, pSide ? pSide->m_nId : 0 ).first;
			}
			if ( found->second != 0 && std::find( sides.begin(), sides.end(), found->second ) == sides.end() )
			{
				sides.push_back( found->second );
			}
		}
		// An overlay the compiler found no face under has none listed, and nothing is lost.
		if ( sides.empty() && nFaces > 0 )
		{
			nLoose++;
		}
		std::array<Point_t, 4> corners;
		for ( std::size_t i = 0; i < 4; i++ )
		{
			corners[ i ] = ToPoint( overlay.m_Corners[ i ] );
		}
		const Point_t vecOrigin = ToPoint( overlay.m_Origin );
		const Point_t vecNormal = ToPoint( overlay.m_Normal );
		const Point_t vecU{ corners[ 0 ][ 2 ], corners[ 1 ][ 2 ], corners[ 2 ][ 2 ] };
		const Point_t vecV = map::Scale( map::Cross( vecNormal, vecU ), corners[ 3 ][ 2 ] == 1.0 ? -1.0 : 1.0 );
		std::string szSides;
		for ( const int nSide : sides )
		{
			szSides += ( szSides.empty() ? "" : " " ) + std::to_string( nSide );
		}
		OutEntity_t entity;
		entity.m_nId = NextId();
		entity.m_Keys.emplace_back( "classname", "info_overlay" );
		entity.m_Keys.emplace_back( "angles", "0 0 0" );
		entity.m_Keys.emplace_back( "BasisNormal", Vec( vecNormal, 6 ) );
		entity.m_Keys.emplace_back( "BasisOrigin", Vec( vecOrigin ) );
		entity.m_Keys.emplace_back( "BasisU", Vec( vecU, 6 ) );
		entity.m_Keys.emplace_back( "BasisV", Vec( vecV, 6 ) );
		entity.m_Keys.emplace_back( "EndU", Num( overlay.m_U[ 1 ], 6 ) );
		entity.m_Keys.emplace_back( "EndV", Num( overlay.m_V[ 1 ], 6 ) );
		entity.m_Keys.emplace_back( "fademindist", "-1" );
		entity.m_Keys.emplace_back( "material", MaterialOf( overlay.m_nTexInfo ) );
		entity.m_Keys.emplace_back( "RenderOrder", std::to_string( nCountAndOrder >> 14 ) );
		entity.m_Keys.emplace_back( "sides", szSides );
		entity.m_Keys.emplace_back( "StartU", Num( overlay.m_U[ 0 ], 6 ) );
		entity.m_Keys.emplace_back( "StartV", Num( overlay.m_V[ 0 ], 6 ) );
		for ( std::size_t i = 0; i < 4; i++ )
		{
			entity.m_Keys.emplace_back( "uv" + std::to_string( i ), Vec( { corners[ i ][ 0 ], corners[ i ][ 1 ], 0.0 } ) );
		}
		entity.m_Keys.emplace_back( "origin", Vec( vecOrigin ) );
		m_Entities.push_back( std::move( entity ) );
		m_Report.m_nOverlays++;
	}
	if ( nLoose > 0 )
	{
		m_Report.m_Warnings.push_back( std::to_string( nLoose ) + " overlays' faces weren't found on any brush" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: env_cubemap entities from the cubemap lump: a place and a size each.
//-----------------------------------------------------------------------------
void CDecompiler::AddCubemaps()
{
	for ( const VtRsBspCubemap_t &cubemap : ReadRecords<VtRsBspCubemap_t>( VT_RS_BSP_KIND_CUBEMAP, Lump( LUMP_CUBEMAPS ) ) )
	{
		OutEntity_t entity;
		entity.m_nId = NextId();
		entity.m_Keys.emplace_back( "classname", "env_cubemap" );
		entity.m_Keys.emplace_back( "cubemapsize", std::to_string( cubemap.m_nSize & 0xff ) );
		entity.m_Keys.emplace_back( "origin", std::to_string( cubemap.m_Origin[ 0 ] ) + " " + std::to_string( cubemap.m_Origin[ 1 ] ) + " " + std::to_string( cubemap.m_Origin[ 2 ] ) );
		m_Entities.push_back( std::move( entity ) );
		m_Report.m_nCubemaps++;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Entities the map names but doesn't have (bsp/Missing.h), placed by the entities
//          that name them: at their origins, or the middle of their brushes.
//-----------------------------------------------------------------------------
void CDecompiler::AddGuessedEntities()
{
	std::vector<std::pair<Point_t, Point_t>> bounds( m_Entities.size(), { Point_t{ 1e30, 1e30, 1e30 }, Point_t{ -1e30, -1e30, -1e30 } } );
	for ( const Solid_t &solid : m_Solids )
	{
		const std::size_t nOwner = solid.m_nOwner >= 0 ? static_cast<std::size_t>( solid.m_nOwner ) : 0;
		for ( const Side_t &side : solid.m_Sides )
		{
			for ( const Point_t &p : side.m_Polygon )
			{
				for ( std::size_t i = 0; i < 3; i++ )
				{
					bounds[ nOwner ].first[ i ] = std::min( bounds[ nOwner ].first[ i ], p[ i ] );
					bounds[ nOwner ].second[ i ] = std::max( bounds[ nOwner ].second[ i ], p[ i ] );
				}
			}
		}
	}
	std::vector<std::vector<std::pair<std::string, std::string>>> keys( m_Entities.size() );
	std::vector<KnownEntity_t> known( m_Entities.size() );
	for ( std::size_t i = 0; i < m_Entities.size(); i++ )
	{
		keys[ i ] = m_Entities[ i ].m_Keys;
		keys[ i ].insert( keys[ i ].end(), m_Entities[ i ].m_Outputs.begin(), m_Entities[ i ].m_Outputs.end() );
		known[ i ].m_Keys = keys[ i ];
		Point_t vecPlace{};
		for ( const auto &[ szKey, szValue ] : m_Entities[ i ].m_Keys )
		{
			if ( SameName( szKey, "origin" ) )
			{
				vecPlace = ParsePoint( szValue );
			}
		}
		if ( vecPlace == Point_t{} && i > 0 && bounds[ i ].first[ 0 ] <= bounds[ i ].second[ 0 ] )
		{
			vecPlace = map::Scale( map::Add( bounds[ i ].first, bounds[ i ].second ), 0.5 );
		}
		known[ i ].m_vecPlace = vecPlace;
	}
	int nClassed = 0;
	for ( GuessedEntity_t &guessed : GuessMissingEntities( known ) )
	{
		OutEntity_t &entity = m_Entities.emplace_back();
		entity.m_nId = NextId();
		entity.m_Keys = { { "classname", guessed.m_szClass }, { "targetname", guessed.m_szName }, { "origin", Vec( guessed.m_vecOrigin ) } };
		entity.m_nRecovered = RECOVERED_GUESSED;
		entity.m_szComments = std::move( guessed.m_szComments );
		m_Report.m_nGuessed++;
		nClassed += guessed.m_bClassGuessed ? 1 : 0;
	}
	if ( m_Report.m_nGuessed > 0 )
	{
		m_Report.m_Recovered.push_back( std::to_string( m_Report.m_nGuessed ) + " entities the map names but doesn't have were made from what names them (" + std::to_string( nClassed ) + " with a class guessed, the rest info_target)" );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An editor block: its color, the visgroups of what was recovered, and comments.
//-----------------------------------------------------------------------------
std::string CDecompiler::EditorBlock( std::string_view szIndent, std::string_view szColor, std::uint32_t nRecovered, std::string_view szComments, bool bEntity ) const
{
	const std::string szIn = std::string( szIndent ) + "\t";
	std::string szOut = std::string( szIndent ) + "editor\n" + std::string( szIndent ) + "{\n";
	szOut += szIn + "\"color\" \"" + std::string( szColor ) + "\"\n";
	for ( const RecoveredGroup_t &group : RECOVERED_GROUPS )
	{
		if ( nRecovered & group.m_nBit )
		{
			szOut += szIn + "\"visgroupid\" \"" + std::to_string( group.m_nId ) + "\"\n";
		}
	}
	szOut += szIn + "\"visgroupshown\" \"1\"\n" + szIn + "\"visgroupautoshown\" \"1\"\n";
	if ( !szComments.empty() )
	{
		std::string szClean( szComments );
		std::replace( szClean.begin(), szClean.end(), '"', '\'' );
		szOut += szIn + "\"comments\" \"" + szClean + "\"\n";
	}
	if ( bEntity )
	{
		szOut += szIn + "\"logicalpos\" \"[0 0]\"\n";
	}
	szOut += std::string( szIndent ) + "}\n";
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: The visgroups block: the root group, with a group inside it for each kind of
//          thing recovered that the map has.
//-----------------------------------------------------------------------------
void CDecompiler::WriteVisgroups( std::string &szOut ) const
{
	std::uint32_t nUsed = 0;
	for ( const Solid_t &solid : m_Solids )
	{
		nUsed |= solid.m_nRecovered;
	}
	for ( const OutEntity_t &entity : m_Entities )
	{
		nUsed |= entity.m_nRecovered;
	}
	szOut += "visgroups\n{\n";
	if ( nUsed != 0 )
	{
		szOut += "\tvisgroup\n\t{\n\t\t\"name\" \"" + std::string( RECOVERED_ROOT_NAME ) + "\"\n\t\t\"visgroupid\" \"" + std::to_string( RECOVERED_ROOT_ID ) + "\"\n\t\t\"color\" \"255 64 64\"\n";
		for ( const RecoveredGroup_t &group : RECOVERED_GROUPS )
		{
			if ( !( nUsed & group.m_nBit ) )
			{
				continue;
			}
			std::string szName( group.m_szName );
			if ( group.m_nBit == RECOVERED_LUMP_FILE )
			{
				szName = "Entities from " + m_szEntitySource;
				std::replace( szName.begin(), szName.end(), '"', '\'' );
			}
			szOut += "\t\tvisgroup\n\t\t{\n\t\t\t\"name\" \"" + szName + "\"\n\t\t\t\"visgroupid\" \"" + std::to_string( group.m_nId ) + "\"\n\t\t\t\"color\" \"" + std::string( group.m_szColor ) + "\"\n\t\t}\n";
		}
		szOut += "\t}\n";
	}
	szOut += "}\n";
}

//-----------------------------------------------------------------------------
// Purpose: A displacement as Hammer writes one. The lump's points are in the map's own order
//          (row by row from the start corner), each a direction and a distance along it.
//-----------------------------------------------------------------------------
void CDecompiler::WriteDisplacement( std::string &szOut, const Side_t &side, std::string_view szIndent ) const
{
	const VtRsBspDispInfo_t info = RecordAt( m_DispInfo, static_cast<std::size_t>( side.m_nDisp ) );
	const int nPower = info.m_nPower;
	const std::size_t nSize = ( std::size_t{ 1 } << nPower ) + 1;
	const std::size_t nFirstVert = static_cast<std::size_t>( info.m_nFirstVert );
	const int nFirstTri = info.m_nFirstTri;
	const std::string szIn = std::string( szIndent ) + "\t";
	const std::string szRow = szIn + "\t";
	const auto rows = [ & ]( std::string_view szName, std::size_t nColumns, std::size_t nRows, const auto &pfnValue ) {
		szOut += szIn + std::string( szName ) + "\n" + szIn + "{\n";
		for ( std::size_t nRowAt = 0; nRowAt < nRows; nRowAt++ )
		{
			szOut += szRow + "\"row" + std::to_string( nRowAt ) + "\" \"";
			for ( std::size_t nColumn = 0; nColumn < nColumns; nColumn++ )
			{
				szOut += ( nColumn ? " " : "" ) + pfnValue( nRowAt * nColumns + nColumn );
			}
			szOut += "\"\n";
		}
		szOut += szIn + "}\n";
	};
	szOut += std::string( szIndent ) + "dispinfo\n" + std::string( szIndent ) + "{\n";
	szOut += szIn + "\"power\" \"" + std::to_string( nPower ) + "\"\n";
	szOut += szIn + "\"startposition\" \"[" + Vec( ToPoint( info.m_Start ) ) + "]\"\n";
	szOut += szIn + "\"flags\" \"0\"\n" + szIn + "\"elevation\" \"0\"\n" + szIn + "\"subdiv\" \"0\"\n";
	rows( "normals", nSize, nSize, [ & ]( std::size_t i ) { return Vec( ToPoint( RecordAt( m_DispVerts, nFirstVert + i ).m_Normal ), 6 ); } );
	rows( "distances", nSize, nSize, [ & ]( std::size_t i ) { return Num( RecordAt( m_DispVerts, nFirstVert + i ).m_flDistance ); } );
	rows( "offsets", nSize, nSize, []( std::size_t ) { return std::string( "0 0 0" ); } );
	rows( "offset_normals", nSize, nSize, [ & ]( std::size_t ) { return Vec( side.m_Plane.m_Normal, 6 ); } );
	rows( "alphas", nSize, nSize, [ & ]( std::size_t i ) { return Num( RecordAt( m_DispVerts, nFirstVert + i ).m_flAlpha ); } );
	const std::size_t nTris = 2 * ( nSize - 1 ) * ( nSize - 1 );
	if ( nFirstTri >= 0 && static_cast<std::size_t>( nFirstTri ) + nTris <= m_DispTris.size() )
	{
		rows( "triangle_tags", 2 * ( nSize - 1 ), nSize - 1, [ & ]( std::size_t i ) { return std::to_string( m_DispTris[ static_cast<std::size_t>( nFirstTri ) + i ] ); } );
	}
	szOut += szIn + "allowed_verts\n" + szIn + "{\n" + szRow + "\"10\" \"-1 -1 -1 -1 -1 -1 -1 -1 -1 -1\"\n" + szIn + "}\n";
	szOut += std::string( szIndent ) + "}\n";
}

//-----------------------------------------------------------------------------
// Purpose: A side: the three corners its plane is written as, its material and its texture
//          axes. The
//          compiler stores an axis already divided by its scale, with the shift after it;
//          for a brush moved to its entity's origin the shift was worked out there.
//-----------------------------------------------------------------------------
void CDecompiler::WriteSide( std::string &szOut, const Solid_t &solid, const Side_t &side, std::string_view szIndent )
{
	const std::array<Point_t, 3> &points = side.m_Points;

	// Hammer's axes for a face nothing says how to texture: along the world's axes least
	// like the normal.
	const Point_t n = side.m_Plane.m_Normal;
	const bool bFloor = std::abs( n[ 2 ] ) >= std::abs( n[ 0 ] ) && std::abs( n[ 2 ] ) >= std::abs( n[ 1 ] );
	const bool bEastWest = !bFloor && std::abs( n[ 0 ] ) >= std::abs( n[ 1 ] );
	std::array<Point_t, 2> axes{ bEastWest ? Point_t{ 0, 1, 0 } : Point_t{ 1, 0, 0 }, bFloor ? Point_t{ 0, -1, 0 } : Point_t{ 0, 0, -1 } };
	std::array<double, 2> shifts{ 0.0, 0.0 };
	std::array<double, 2> scales{ 0.25, 0.25 };
	int nLightmapScale = 16;
	if ( side.m_nTexInfo >= 0 && static_cast<std::size_t>( side.m_nTexInfo ) < m_TexInfo.size() )
	{
		const VtRsBspTexInfo_t &texInfo = m_TexInfo[ static_cast<std::size_t>( side.m_nTexInfo ) ];
		const auto axis = [ & ]( std::size_t a ) { return Point_t{ texInfo.m_Axes[ a ][ 0 ], texInfo.m_Axes[ a ][ 1 ], texInfo.m_Axes[ a ][ 2 ] }; };
		// The compiler gives every nodraw face one texinfo, whatever way the face looks: axes
		// that lie along the face's normal texture nothing, and Hammer's own are kept.
		const Point_t vecU = axis( 0 );
		const Point_t vecV = axis( 1 );
		const Point_t vecAcross = map::Cross( vecU, vecV );
		if ( map::Length( vecAcross ) > 1e-9 && std::abs( map::Dot( map::Normalized( vecAcross ), n ) ) > 0.01 )
		{
			for ( std::size_t i = 0; i < 2; i++ )
			{
				const Point_t vecAxis = i == 0 ? vecU : vecV;
				const double flLength = map::Length( vecAxis );
				axes[ i ] = map::Scale( vecAxis, 1.0 / flLength );
				scales[ i ] = 1.0 / flLength;
				shifts[ i ] = texInfo.m_Axes[ i ][ 3 ] - map::Dot( solid.m_vecOrigin, vecAxis );
			}
		}
		if ( const double flLuxels = map::Length( axis( 2 ) ); flLuxels > 1e-6 )
		{
			nLightmapScale = std::max( 1, static_cast<int>( std::lround( 1.0 / flLuxels ) ) );
		}
	}
	const std::string szIn = std::string( szIndent ) + "\t";
	szOut += std::string( szIndent ) + "side\n" + std::string( szIndent ) + "{\n";
	szOut += szIn + "\"id\" \"" + std::to_string( side.m_nId ) + "\"\n";
	szOut += szIn + "\"plane\" \"(" + Vec( points[ 0 ] ) + ") (" + Vec( points[ 1 ] ) + ") (" + Vec( points[ 2 ] ) + ")\"\n";
	szOut += szIn + "\"material\" \"" + ( side.m_szMaterial.empty() ? MaterialOf( side.m_nTexInfo ) : std::string( side.m_szMaterial ) ) + "\"\n";
	szOut += szIn + "\"uaxis\" \"[" + Vec( axes[ 0 ], 6 ) + " " + Num( shifts[ 0 ] ) + "] " + Num( scales[ 0 ], 6 ) + "\"\n";
	szOut += szIn + "\"vaxis\" \"[" + Vec( axes[ 1 ], 6 ) + " " + Num( shifts[ 1 ] ) + "] " + Num( scales[ 1 ], 6 ) + "\"\n";
	szOut += szIn + "\"rotation\" \"0\"\n";
	szOut += szIn + "\"lightmapscale\" \"" + std::to_string( nLightmapScale ) + "\"\n";
	szOut += szIn + "\"smoothing_groups\" \"0\"\n";
	if ( side.m_nDisp >= 0 )
	{
		WriteDisplacement( szOut, side, szIn );
	}
	szOut += std::string( szIndent ) + "}\n";
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CDecompiler::WriteSolid( std::string &szOut, const Solid_t &solid, std::string_view szIndent )
{
	const std::string szIn = std::string( szIndent ) + "\t";
	szOut += std::string( szIndent ) + "solid\n" + std::string( szIndent ) + "{\n";
	szOut += szIn + "\"id\" \"" + std::to_string( solid.m_nId ) + "\"\n";
	for ( const Side_t &side : solid.m_Sides )
	{
		WriteSide( szOut, solid, side, szIn );
	}
	szOut += EditorBlock( szIn, "0 180 0", solid.m_nRecovered, {}, false );
	szOut += std::string( szIndent ) + "}\n";
	m_Report.m_nSolids++;
}

//-----------------------------------------------------------------------------
// Purpose: The world or an entity: its keys, its outputs, then its solids.
//-----------------------------------------------------------------------------
void CDecompiler::WriteEntity( std::string &szOut, std::size_t nEntity )
{
	const OutEntity_t &entity = m_Entities[ nEntity ];
	szOut += entity.m_bWorld ? "world\n{\n" : "entity\n{\n";
	szOut += "\t\"id\" \"" + std::to_string( entity.m_nId ) + "\"\n";
	for ( const auto &[ szKey, szValue ] : entity.m_Keys )
	{
		// A quote can't be written inside a value; the map's text has no way to say one.
		std::string szClean = szValue;
		std::replace( szClean.begin(), szClean.end(), '"', '\'' );
		szOut += "\t\"" + szKey + "\" \"" + szClean + "\"\n";
	}
	if ( !entity.m_Outputs.empty() )
	{
		szOut += "\tconnections\n\t{\n";
		for ( const auto &[ szKey, szValue ] : entity.m_Outputs )
		{
			szOut += "\t\t\"" + szKey + "\" \"" + szValue + "\"\n";
		}
		szOut += "\t}\n";
	}
	const int nOwner = entity.m_bWorld ? -1 : static_cast<int>( nEntity );
	for ( const Solid_t &solid : m_Solids )
	{
		if ( solid.m_nOwner == nOwner )
		{
			WriteSolid( szOut, solid, "\t" );
		}
	}
	if ( !entity.m_bWorld )
	{
		szOut += EditorBlock( "\t", "220 30 220", entity.m_nRecovered, entity.m_szComments, true );
		m_Report.m_nEntities++;
	}
	szOut += "}\n";
}

//-----------------------------------------------------------------------------
// Purpose: The lumps read, the brushes built and given their owners, what the compiler
//          stored elsewhere made into entities again, then the text.
//-----------------------------------------------------------------------------
bool CDecompiler::Run( std::string &szOut, std::string &szError )
{
	m_pEntities = &m_Bsp.GetEntities();
	if ( m_Options.m_bUndoProtection )
	{
		ReadLumpFiles();
	}
	m_Planes = ReadRecords<VtRsBspPlane_t>( VT_RS_BSP_KIND_PLANE, Lump( LUMP_PLANES ) );
	m_Brushes = ReadRecords<VtRsBspBrush_t>( VT_RS_BSP_KIND_BRUSH, Lump( LUMP_BRUSHES ) );
	m_BrushSides = ReadRecords<VtRsBspBrushSide_t>( VT_RS_BSP_KIND_BRUSHSIDE, Lump( LUMP_BRUSHSIDES ) );
	if ( m_Planes.empty() || m_Brushes.empty() || m_BrushSides.empty() )
	{
		szError = "the map has no brushes to read (its plane or brush lumps are missing)";
		return false;
	}
	m_TexData = ReadRecords<VtRsBspTexData_t>( VT_RS_BSP_KIND_TEXDATA, Lump( LUMP_TEXDATA ) );
	m_Vertexes = ReadRecords<VtRsBspVertex_t>( VT_RS_BSP_KIND_VERTEX, Lump( LUMP_VERTEXES ) );
	m_Nodes = ReadRecords<VtRsBspNode_t>( VT_RS_BSP_KIND_NODE, Lump( LUMP_NODES ) );
	m_TexInfo = ReadRecords<VtRsBspTexInfo_t>( VT_RS_BSP_KIND_TEXINFO, Lump( LUMP_TEXINFO ) );
	// A map compiled for HDR only has its faces in the HDR lump; the shapes are the same.
	m_Faces = ReadRecords<VtRsBspFace_t>( VT_RS_BSP_KIND_FACE, Lump( LUMP_FACES ) );
	if ( m_Faces.empty() )
	{
		m_Faces = ReadRecords<VtRsBspFace_t>( VT_RS_BSP_KIND_FACE, Lump( LUMP_FACES_HDR ) );
	}
	// The first leaves (version 0) carry their ambient light with them.
	const std::size_t nLeafSize = m_Bsp.GetLumps()[ LUMP_LEAFS ].m_nVersion == 0 && m_Bsp.GetVersion() < 20 ? 56 : 32;
	m_Leafs = ReadRecords<VtRsBspLeaf_t>( VT_RS_BSP_KIND_LEAF, Lump( LUMP_LEAFS ), nLeafSize );
	m_Edges = ReadRecords<VtRsBspEdge_t>( VT_RS_BSP_KIND_EDGE, Lump( LUMP_EDGES ) );
	m_SurfEdges = ReadRecords<std::int32_t>( VT_RS_BSP_KIND_INT32, Lump( LUMP_SURFEDGES ) );
	m_Models = ReadRecords<VtRsBspModel_t>( VT_RS_BSP_KIND_MODEL, Lump( LUMP_MODELS ) );
	m_LeafBrushes = ReadRecords<std::uint16_t>( VT_RS_BSP_KIND_UINT16, Lump( LUMP_LEAFBRUSHES ) );
	m_DispInfo = ReadRecords<VtRsBspDispInfo_t>( VT_RS_BSP_KIND_DISPINFO, Lump( LUMP_DISPINFO ) );
	m_DispVerts = ReadRecords<VtRsBspDispVert_t>( VT_RS_BSP_KIND_DISPVERT, Lump( LUMP_DISP_VERTS ) );
	m_DispTris = ReadRecords<std::uint16_t>( VT_RS_BSP_KIND_UINT16, Lump( LUMP_DISP_TRIS ) );
	m_StringData = Lump( LUMP_TEXDATA_STRING_DATA );
	m_StringTable = ReadRecords<std::int32_t>( VT_RS_BSP_KIND_INT32, Lump( LUMP_TEXDATA_STRING_TABLE ) );
	m_bPlanesMoved = m_Options.m_bUndoProtection && ArePlanesMoved();
	m_bFacePlanesWrong = m_Options.m_bUndoProtection && AreFacePlanesWrong();
	m_bMatchByShape = m_bPlanesMoved || m_bFacePlanesWrong;
	{
		std::size_t nMarked = 0;
		const std::size_t nBrushes = m_Brushes.size();
		for ( std::size_t i = 0; i < nBrushes; i++ )
		{
			nMarked += ( m_Brushes[ i ].m_nContents & CONTENTS_AREAPORTAL ) ? 1 : 0;
		}
		m_bAreaportalsMarked = m_Options.m_bUndoProtection && nMarked * 2 > nBrushes;
		if ( m_bAreaportalsMarked )
		{
			m_Report.m_Recovered.push_back( std::to_string( nMarked ) + " of " + std::to_string( nBrushes ) + " brushes said they were areaportals: only those that are nothing else were taken for one" );
		}
	}
	if ( m_bFacePlanesWrong )
	{
		m_Report.m_Recovered.push_back( "the faces named the wrong planes: theirs were found by their corners" );
	}
	if ( m_bPlanesMoved )
	{
		for ( const VtRsBspVertex_t &vertex : m_Vertexes )
		{
			const Point_t p = ToPoint( vertex.m_Point );
			m_CornerCells[ CornerCell( static_cast<std::int64_t>( std::floor( p[ 0 ] ) ), static_cast<std::int64_t>( std::floor( p[ 1 ] ) ), static_cast<std::int64_t>( std::floor( p[ 2 ] ) ) ) ].push_back( p );
		}
		if ( !m_bFacePlanesWrong )
		{
			MeasurePlaneMoves();
		}
	}

	AssignBrushesToModels();
	m_FaceModels.assign( m_Faces.size(), -1 );
	for ( std::size_t nModel = 0; nModel < m_Models.size(); nModel++ )
	{
		const int nFirst = m_Models[ nModel ].m_nFirstFace;
		const int nCount = m_Models[ nModel ].m_nFaces;
		for ( int i = std::max( nFirst, 0 ); i < nFirst + nCount && static_cast<std::size_t>( i ) < m_FaceModels.size(); i++ )
		{
			m_FaceModels[ static_cast<std::size_t>( i ) ] = static_cast<int>( nModel );
		}
	}
	ReadEntities();
	if ( m_Options.m_bGuess )
	{
		AddUnnamedModels();
	}
	BuildBrushes();
	IndexSides();
	MatchSideMaterials();
	AttachDisplacements();
	// The solids made for displacements have sides too, but none an overlay's faces lie on
	// that the displacement's own face doesn't already answer for.
	AddOverlays();
	AttachAreaportals();
	AttachOccluders();
	AddDetailAndLadders();
	AddStaticProps();
	AddCubemaps();
	if ( m_Options.m_bGuess )
	{
		AddGuessedEntities();
	}
	for ( Solid_t &solid : m_Solids )
	{
		solid.m_nId = NextId();
	}

	szOut.reserve( m_Solids.size() * 2048 );
	szOut += "versioninfo\n{\n\t\"editorversion\" \"400\"\n\t\"editorbuild\" \"8000\"\n\t\"mapversion\" \"" + std::to_string( std::max( m_Bsp.GetRevision(), 1 ) ) + "\"\n\t\"formatversion\" \"100\"\n\t\"prefab\" \"0\"\n}\n";
	WriteVisgroups( szOut );
	szOut += "viewsettings\n{\n\t\"bSnapToGrid\" \"1\"\n\t\"bShowGrid\" \"1\"\n\t\"bShowLogicalGrid\" \"0\"\n\t\"nGridSpacing\" \"64\"\n\t\"bShow3DGrid\" \"0\"\n}\n";
	for ( std::size_t nEntity = 0; nEntity < m_Entities.size(); nEntity++ )
	{
		WriteEntity( szOut, nEntity );
	}
	szOut += "cameras\n{\n\t\"activecamera\" \"-1\"\n}\n";
	szOut += "cordon\n{\n\t\"mins\" \"(-1024 -1024 -1024)\"\n\t\"maxs\" \"(1024 1024 1024)\"\n\t\"active\" \"0\"\n}\n";
	return true;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::string> DecompileToVmf( std::span<const std::byte> file, DecompileReport_t *pReport, std::string *pError, const DecompileOptions_t &options )
{
	std::string szError;
	const auto bsp = CBsp::Parse( file, &szError );
	DecompileReport_t report;
	std::string szOut;
	if ( !bsp || !CDecompiler( file, *bsp, options, report ).Run( szOut, szError ) )
	{
		if ( pError )
		{
			*pError = szError;
		}
		return std::nullopt;
	}
	if ( !bsp->HasEntities() )
	{
		report.m_Warnings.emplace_back( "the entity list wouldn't unpack: only the brushes are shown" );
	}
	if ( pReport )
	{
		*pReport = std::move( report );
	}
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
DecompileOptions_t DecompileOptionsFor( const std::filesystem::path &map )
{
	DecompileOptions_t options;
	options.m_szMapName = map.stem().string();
	options.m_LumpFiles = DiskLumpFiles( map );
	return options;
}

//-----------------------------------------------------------------------------
// Purpose: The compiler makes copies of materials for the cubemap each face reflects
//          ("maps/<map>/brick/wall_128_-64_32"), for water's depth ("..._depth_-128") and for
//          blends on plain brushes ("..._wvt_patch"). The copies can stack (a blend's patch,
//          then that patch's cubemap copy): the folder comes off once, the endings until none
//          is left.
//-----------------------------------------------------------------------------
std::string MapMaterialName( std::string_view szStored )
{
	static const std::regex folder( R"(^maps/[^/]+/(.+)$)", std::regex::icase );
	static const std::regex ending( R"(^(.+?)(?:_-?\d+_-?\d+_-?\d+|_depth_-?\d+|_wvt_patch)$)", std::regex::icase );
	std::string szName( szStored );
	std::string szSlashed = szName;
	std::replace( szSlashed.begin(), szSlashed.end(), '\\', '/' );
	std::smatch match;
	if ( std::regex_match( szSlashed, match, folder ) )
	{
		szName = match[ 1 ].str();
		while ( std::regex_match( szName, match, ending ) )
		{
			szName = match[ 1 ].str();
		}
	}
	return szName;
}

} // namespace vt::bsp
