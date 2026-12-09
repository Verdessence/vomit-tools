//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Propper (after Hammer++'s Propper++): a selection's brushes, displacements and
//          props made into model sources.
//
//===========================================================================//
#include "map/Propper.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <numbers>
#include <set>
#include <span>
#include <sstream>

#include "map/Displacement.h"
#include "map/Edit.h"
#include "map/Entities.h"
#include "map/Materials.h"
#include "map/Primitives.h"
#include "map/Scene.h"
#include "material/Material.h"
#include "model/Model.h"
#include "model/Phy.h"
#include "texture/Vtf.h"
#include "util/Numbers.h"

namespace vt::map
{

namespace
{

// A model's triangles go into SMDs of at most this many, so none has more than 65535 vertices.
constexpr std::size_t TRIANGLES_PER_SMD = 21845;
// studiomdl's own limit on collision pieces, raised with $maxconvexpieces past it.
constexpr std::size_t DEFAULT_CONVEX_PIECES = 20;
// The size a texture is taken to have when its VTF can't be read.
constexpr int MISSING_TEXTURE_SIZE = 512;

struct Corner_t
{
	Point_t m_Position{};
	Point_t m_Normal{};
	std::array<double, 2> m_Uv{};
};

struct Triangle_t
{
	std::array<Corner_t, 3> m_Corners;
	std::uint32_t m_nMaterial = 0; // into the build's material names
};

// A brush face before smoothing: its polygon, texture coordinates and plane's normal.
struct Face_t
{
	std::vector<Point_t> m_Points;
	std::vector<std::array<double, 2>> m_Uvs;
	Point_t m_Normal{};
	std::uint32_t m_nMaterial = 0;
};

using Piece_t = std::vector<std::array<Point_t, 3>>; // a convex collision piece's triangles

//-----------------------------------------------------------------------------
// Purpose: The group an object's top-level group is in (0 for none), following each group's
//          parent up; a loop in the parents stops where it closes.
//-----------------------------------------------------------------------------
int TopGroup( const CMap &map, int nGroup )
{
	std::set<int> seen;
	while ( nGroup != 0 && seen.insert( nGroup ).second )
	{
		const auto group = std::ranges::find( map.m_Groups, nGroup, &Group_t::m_nId );
		if ( group == map.m_Groups.end() || group->m_Editor.m_nGroup == 0 )
			break;
		nGroup = group->m_Editor.m_nGroup;
	}
	return nGroup;
}

//-----------------------------------------------------------------------------
// Purpose: A number as SMD and QC files want it: fixed, short, and never "-0".
//-----------------------------------------------------------------------------
std::string Number( double flValue )
{
	if ( std::abs( flValue ) < 5e-7 )
		flValue = 0.0;
	std::ostringstream out;
	out << std::fixed << std::setprecision( 6 ) << flValue;
	return out.str();
}

//-----------------------------------------------------------------------------
// Purpose: Lower case with forward slashes, no leading slash and no extension given.
//-----------------------------------------------------------------------------
std::string CleanPath( std::string_view szPath, std::string_view szExtension = {} )
{
	std::string szOut;
	for ( const char ch : szPath )
		szOut += ch == '\\' ? '/' : static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) );
	while ( szOut.starts_with( '/' ) )
		szOut.erase( 0, 1 );
	while ( szOut.ends_with( '/' ) )
		szOut.pop_back();
	if ( !szExtension.empty() && szOut.ends_with( szExtension ) )
		szOut.resize( szOut.size() - szExtension.size() );
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: The part of a path after its last slash.
//-----------------------------------------------------------------------------
std::string LastPart( std::string_view szPath )
{
	const std::size_t nSlash = szPath.rfind( '/' );
	return std::string{ nSlash == std::string_view::npos ? szPath : szPath.substr( nSlash + 1 ) };
}

//-----------------------------------------------------------------------------
// Purpose: Whether text starts with prefix, ignoring case.
//-----------------------------------------------------------------------------
bool StartsWithNoCase( std::string_view szText, std::string_view szPrefix )
{
	return szText.size() >= szPrefix.size() && std::equal( szPrefix.begin(), szPrefix.end(), szText.begin(), []( char a, char b ) { return std::tolower( static_cast<unsigned char>( a ) ) == std::tolower( static_cast<unsigned char>( b ) ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Whether two strings are the same, ignoring case.
//-----------------------------------------------------------------------------
bool SameNoCase( std::string_view a, std::string_view b )
{
	return a.size() == b.size() && StartsWithNoCase( a, b );
}

// Where the map's points go in the model: moved to the origin, scaled, and turned a quarter
// back about z, as studiomdl turns every SMD a quarter about z by default.
class CPlacement
{
public:
	CPlacement( Point_t origin, std::array<double, 3> scale )
		: m_Origin( origin ),
		  m_Scale( scale )
	{}

	[[nodiscard]] Point_t Local( Point_t p ) const
	{
		const Point_t d = Subtract( p, m_Origin );
		return { d[ 0 ] * m_Scale[ 0 ], d[ 1 ] * m_Scale[ 1 ], d[ 2 ] * m_Scale[ 2 ] };
	}
	[[nodiscard]] static Point_t Turn( Point_t p ) { return { p[ 1 ], -p[ 0 ], p[ 2 ] }; }
	[[nodiscard]] Point_t Position( Point_t p ) const { return Turn( Local( p ) ); }
	[[nodiscard]] Point_t Normal( Point_t n ) const
	{
		// A normal scales by the inverse of the scale (a zero scale leaves that axis flat).
		Point_t scaled{};
		for ( int i = 0; i < 3; i++ )
			scaled[ i ] = m_Scale[ i ] != 0.0 ? n[ i ] / m_Scale[ i ] : 0.0;
		return Turn( Length( scaled ) > 0.0 ? Normalized( scaled ) : n );
	}
	// A mirroring scale turns the triangles inside out unless their corners go the other way.
	[[nodiscard]] bool IsMirrored() const { return m_Scale[ 0 ] * m_Scale[ 1 ] * m_Scale[ 2 ] < 0.0; }

private:
	Point_t m_Origin;
	std::array<double, 3> m_Scale;
};

//-----------------------------------------------------------------------------
// Purpose: A texture's size in pixels, from the VTF its material draws; the missing texture's
//          size when it can't be read.
//-----------------------------------------------------------------------------
std::array<int, 2> TextureSize( std::string_view szMaterial, const PropperReader_t &pfnRead, std::map<std::string, std::array<int, 2>, std::less<>> &cache )
{
	if ( const auto found = cache.find( szMaterial ); found != cache.end() )
		return found->second;
	std::array<int, 2> size{ MISSING_TEXTURE_SIZE, MISSING_TEXTURE_SIZE };
	if ( pfnRead )
	{
		const MaterialInfo_t info = ReadMaterialInfo( szMaterial, pfnRead );
		if ( !info.m_szTexture.empty() )
		{
			if ( const auto bytes = pfnRead( "materials/" + CleanPath( info.m_szTexture, ".vtf" ) + ".vtf" ) )
			{
				if ( const auto vtf = texture::ReadVtf( *bytes ); vtf && vtf->m_Info.m_nWidth > 0 && vtf->m_Info.m_nHeight > 0 )
					size = { vtf->m_Info.m_nWidth, vtf->m_Info.m_nHeight };
			}
		}
	}
	cache.emplace( std::string{ szMaterial }, size );
	return size;
}

//-----------------------------------------------------------------------------
// Purpose: A material as written in a VMT, its parameters, then its proxies.
//-----------------------------------------------------------------------------
std::string WriteVmt( std::string_view szShader, const std::vector<material::Parameter_t> &parameters, const std::vector<material::Proxy_t> &proxies )
{
	std::string szOut = "\"" + std::string{ szShader } + "\"\n{\n";
	for ( const material::Parameter_t &parameter : parameters )
		szOut += "\t\"" + parameter.m_szKey + "\" \"" + parameter.m_szValue + "\"\n";
	if ( !proxies.empty() )
	{
		szOut += "\t\"Proxies\"\n\t{\n";
		for ( const material::Proxy_t &proxy : proxies )
		{
			szOut += "\t\t\"" + proxy.m_szName + "\"\n\t\t{\n";
			for ( const auto &[ szKey, szValue ] : proxy.m_Settings )
				szOut += "\t\t\t\"" + szKey + "\" \"" + szValue + "\"\n";
			szOut += "\t\t}\n";
		}
		szOut += "\t}\n";
	}
	szOut += "}\n";
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: The material's VMT, parsed with what it includes; nullopt when it isn't there.
//-----------------------------------------------------------------------------
std::optional<material::CMaterial> ReadMaterial( std::string_view szMaterial, const PropperReader_t &pfnRead )
{
	if ( !pfnRead )
		return std::nullopt;
	const auto bytes = pfnRead( "materials/" + CleanPath( szMaterial, ".vmt" ) + ".vmt" );
	if ( !bytes )
		return std::nullopt;
	const std::string_view szText{ reinterpret_cast<const char *>( bytes->data() ), bytes->size() };
	return material::ParseMaterial( szText, pfnRead );
}

//-----------------------------------------------------------------------------
// Purpose: The faces' normals smoothed: each corner takes the normals of the faces meeting
//          there whose own are less than the angle from its face's.
//-----------------------------------------------------------------------------
void SmoothFaces( const std::vector<Face_t> &faces, double flAngle, std::vector<std::vector<Point_t>> &normals )
{
	normals.assign( faces.size(), {} );
	for ( std::size_t i = 0; i < faces.size(); i++ )
		normals[ i ].assign( faces[ i ].m_Points.size(), faces[ i ].m_Normal );
	if ( flAngle <= 0.0 )
		return;
	const double flCos = std::cos( flAngle * std::numbers::pi / 180.0 );
	// Corners meet where they round to the same hundredth of a unit.
	using Key_t = std::array<long long, 3>;
	std::map<Key_t, std::vector<std::size_t>> facesAt;
	const auto key = []( Point_t p ) { return Key_t{ std::llround( p[ 0 ] * 100.0 ), std::llround( p[ 1 ] * 100.0 ), std::llround( p[ 2 ] * 100.0 ) }; };
	for ( std::size_t i = 0; i < faces.size(); i++ )
		for ( const Point_t &p : faces[ i ].m_Points )
		{
			std::vector<std::size_t> &at = facesAt[ key( p ) ];
			if ( at.empty() || at.back() != i )
				at.push_back( i );
		}
	for ( std::size_t i = 0; i < faces.size(); i++ )
		for ( std::size_t j = 0; j < faces[ i ].m_Points.size(); j++ )
		{
			Point_t sum{};
			for ( const std::size_t k : facesAt[ key( faces[ i ].m_Points[ j ] ) ] )
				if ( k == i || Dot( faces[ k ].m_Normal, faces[ i ].m_Normal ) >= flCos )
					sum = Add( sum, faces[ k ].m_Normal );
			if ( Length( sum ) > 0.0 )
				normals[ i ][ j ] = Normalized( sum );
		}
}

//-----------------------------------------------------------------------------
// Purpose: An SMD of triangles, one bone at the origin.
//-----------------------------------------------------------------------------
std::string WriteSmd( std::span<const Triangle_t> triangles, const std::vector<std::string> &materials, const CPlacement &place )
{
	std::string szOut = "version 1\nnodes\n0 \"root\" -1\nend\nskeleton\ntime 0\n0 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000\nend\ntriangles\n";
	const bool bMirrored = place.IsMirrored();
	for ( const Triangle_t &triangle : triangles )
	{
		szOut += materials[ triangle.m_nMaterial ] + '\n';
		for ( int i = 0; i < 3; i++ )
		{
			const Corner_t &corner = triangle.m_Corners[ bMirrored ? 2 - i : i ];
			const Point_t p = place.Position( corner.m_Position );
			const Point_t n = place.Normal( corner.m_Normal );
			szOut += "0 " + Number( p[ 0 ] ) + ' ' + Number( p[ 1 ] ) + ' ' + Number( p[ 2 ] ) + ' ' + Number( n[ 0 ] ) + ' ' + Number( n[ 1 ] ) + ' ' + Number( n[ 2 ] ) + ' ' + Number( corner.m_Uv[ 0 ] ) + ' ' + Number( 1.0 - corner.m_Uv[ 1 ] ) + " 1 0 1\n";
		}
	}
	szOut += "end\n";
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: The collision SMD: every piece's triangles, which studiomdl takes apart again by
//          where they connect.
//-----------------------------------------------------------------------------
std::string WritePhysicsSmd( const std::vector<Piece_t> &pieces, const CPlacement &place )
{
	std::string szOut = "version 1\nnodes\n0 \"root\" -1\nend\nskeleton\ntime 0\n0 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000\nend\ntriangles\n";
	const bool bMirrored = place.IsMirrored();
	for ( const Piece_t &piece : pieces )
		for ( const std::array<Point_t, 3> &triangle : piece )
		{
			const Point_t normal = Normalized( Cross( Subtract( triangle[ 2 ], triangle[ 0 ] ), Subtract( triangle[ 1 ], triangle[ 0 ] ) ) );
			szOut += "phy\n";
			for ( int i = 0; i < 3; i++ )
			{
				const Point_t p = place.Position( triangle[ bMirrored ? 2 - i : i ] );
				const Point_t n = place.Normal( normal );
				szOut += "0 " + Number( p[ 0 ] ) + ' ' + Number( p[ 1 ] ) + ' ' + Number( p[ 2 ] ) + ' ' + Number( n[ 0 ] ) + ' ' + Number( n[ 1 ] ) + ' ' + Number( n[ 2 ] ) + " 0.000000 0.000000 1 0 1\n";
			}
		}
	szOut += "end\n";
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: Quoted for a QC line.
//-----------------------------------------------------------------------------
std::string Quote( std::string_view szText )
{
	return "\"" + std::string{ szText } + "\"";
}

// What one model is gathered from, before it is written.
struct Gathered_t
{
	std::vector<Triangle_t> m_Triangles;
	std::vector<Piece_t> m_Pieces;
	Box_t m_Bounds;
	std::map<std::string, double> m_SurfacepropArea; // the brushes' $surfaceprops, by the area they cover
};

//-----------------------------------------------------------------------------
// Purpose: Grows a box to take a point.
//-----------------------------------------------------------------------------
void Grow( Box_t &box, Point_t p )
{
	for ( int i = 0; i < 3; i++ )
	{
		box.m_Mins[ i ] = std::min( box.m_Mins[ i ], p[ i ] );
		box.m_Maxs[ i ] = std::max( box.m_Maxs[ i ], p[ i ] );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An empty box, for Grow to start from.
//-----------------------------------------------------------------------------
Box_t EmptyBox()
{
	Box_t box;
	box.m_Mins = { 1e30, 1e30, 1e30 };
	box.m_Maxs = { -1e30, -1e30, -1e30 };
	return box;
}

//-----------------------------------------------------------------------------
// Purpose: A convex piece from a solid's faces, every side's (nodraw too).
//-----------------------------------------------------------------------------
Piece_t SolidPiece( const SolidGeometry_t &geometry )
{
	Piece_t piece;
	for ( const FaceGeometry_t &face : geometry.m_Faces )
		for ( std::size_t i = 2; i < face.m_Points.size(); i++ )
			piece.push_back( { face.m_Points[ 0 ], face.m_Points[ i - 1 ], face.m_Points[ i ] } );
	return piece;
}

//-----------------------------------------------------------------------------
// Purpose: Whether a solid carries a displacement: such a solid draws only its displaced faces
//          and has no collision, as the compiler makes it.
//-----------------------------------------------------------------------------
bool HasDisplacement( const Solid_t &solid )
{
	return std::ranges::any_of( solid.m_Sides, []( const Side_t &side ) { return side.m_pDisp && side.m_pDisp->m_bValid; } );
}

// How a point entity's model sits in the map: its model's space to the map's.
struct PropPlacement_t
{
	std::string m_szModel;
	model::Selection_t m_Selection;
	model::CTransform m_ToWorld;
	double m_flScale = 1.0;
};

//-----------------------------------------------------------------------------
// Purpose: The model a point entity shows, and how it is placed; nullopt for one without a
//          model.
//-----------------------------------------------------------------------------
std::optional<PropPlacement_t> PlacementOf( const Entity_t &entity )
{
	const std::string szModel = CleanPath( entity.GetValue( "model" ) );
	if ( !szModel.ends_with( ".mdl" ) )
		return std::nullopt;
	PropPlacement_t place;
	place.m_szModel = szModel;
	place.m_Selection.m_nSkin = ParseNumber<int>( entity.GetValue( "skin" ) ).value_or( 0 );
	place.m_Selection.m_nBody = ParseNumber<int>( entity.GetValue( "body" ) ).value_or( ParseNumber<int>( entity.GetValue( "SetBodyGroup" ) ).value_or( 0 ) );
	place.m_flScale = ParseNumber<double>( entity.GetValue( "modelscale" ) ).value_or( 1.0 );
	if ( place.m_flScale <= 0.0 )
		place.m_flScale = 1.0;
	const std::array<double, 3> origin = ParseTriple( entity.GetValue( "origin" ) ).value_or( std::array<double, 3>{} );
	const std::array<double, 3> angles = ParseTriple( entity.GetValue( "angles" ) ).value_or( std::array<double, 3>{} );
	place.m_ToWorld = model::CTransform::Translation( CVec3{ static_cast<float>( origin[ 0 ] ), static_cast<float>( origin[ 1 ] ), static_cast<float>( origin[ 2 ] ) } ) * model::CTransform::Rotation( static_cast<float>( angles[ 0 ] ), static_cast<float>( angles[ 1 ] ), static_cast<float>( angles[ 2 ] ) );
	return place;
}

//-----------------------------------------------------------------------------
// Purpose: Where the first lighting origin an entity of the group names stands; nullopt when
//          none names one that is there.
//-----------------------------------------------------------------------------
std::optional<Point_t> LightingOrigin( const CMap &map, const ObjectSet_t &objects )
{
	for ( const std::uint32_t nEntity : objects.m_Entities )
	{
		const std::string_view szLighting = map.m_Entities[ nEntity ].GetValue( "lightingorigin" );
		if ( szLighting.empty() )
			continue;
		for ( const Entity_t &other : map.m_Entities )
			if ( !other.m_bDeleted && SameNoCase( other.GetValue( "targetname" ), szLighting ) )
				if ( const auto at = ParseTriple( other.GetValue( "origin" ) ) )
					return Point_t{ ( *at )[ 0 ], ( *at )[ 1 ], ( *at )[ 2 ] };
	}
	return std::nullopt;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The selection split into models: by top-level group, then by entity, else one per
//          world solid.
//-----------------------------------------------------------------------------
std::vector<std::vector<std::uint32_t>> PropperGroups( const CScene &scene, const std::vector<std::uint32_t> &selection )
{
	std::vector<std::vector<std::uint32_t>> groups;
	std::map<std::pair<int, std::int64_t>, std::size_t> byKey;
	for ( const std::uint32_t nObject : selection )
	{
		if ( nObject >= scene.GetObjectCount() || scene.IsDeleted( nObject ) )
			continue;
		const int nEntity = scene.GetObjectEntity( nObject );
		const EditorInfo_t &editor = nEntity >= 0 ? scene.m_Map.m_Entities[ static_cast<std::size_t>( nEntity ) ].m_Editor : scene.GetObjectEditor( nObject );
		std::pair<int, std::int64_t> key;
		if ( const int nGroup = TopGroup( scene.m_Map, editor.m_nGroup ); nGroup != 0 )
			key = { 0, nGroup };
		else if ( nEntity >= 0 )
			key = { 1, nEntity };
		else
			key = { 2, nObject };
		const auto [ found, bNew ] = byKey.emplace( key, groups.size() );
		if ( bNew )
			groups.emplace_back();
		groups[ found->second ].push_back( nObject );
	}
	return groups;
}

//-----------------------------------------------------------------------------
// Purpose: "$vmf" replaced by the map's name (each time it appears).
//-----------------------------------------------------------------------------
std::string PropperPath( std::string_view szPath, std::string_view szMapName )
{
	std::string szOut{ szPath };
	for ( std::size_t nAt = 0; ( nAt = szOut.find( "$vmf", nAt ) ) != std::string::npos; nAt += szMapName.size() )
		szOut.replace( nAt, 4, szMapName );
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: A material rewritten for a model.
//-----------------------------------------------------------------------------
std::string PropperMaterial( std::string_view szMaterial, const PropperOptions_t &options, const PropperReader_t &pfnRead )
{
	const std::optional<material::CMaterial> material = ReadMaterial( szMaterial, pfnRead );
	if ( !material )
		return {};
	const std::string szKind = material->GetShaderKind();
	const bool bBlend = szKind == "worldvertextransition" || szKind == "lightmapped_4wayblend";
	const bool bBrushShader = szKind == "lightmappedgeneric" || szKind == "water" || szKind == "lightmappedreflective" || bBlend;
	const bool bRename = options.m_bRenameShaders && bBrushShader;
	std::vector<material::Parameter_t> parameters;
	for ( const material::Parameter_t &parameter : material->m_Parameters )
	{
		const std::string_view szKey = parameter.m_szKey;
		// A model can't blend between two textures by its vertices: the second one goes.
		if ( bRename && bBlend && ( szKey.ends_with( '2' ) || szKey.ends_with( "3" ) || szKey.ends_with( "4" ) || StartsWithNoCase( szKey, "$blendmodulate" ) ) )
			continue;
		// Bump maps and phong keep a prop_static from being lit per vertex.
		if ( options.m_bStripBumpmap && ( StartsWithNoCase( szKey, "$bump" ) || StartsWithNoCase( szKey, "$normalmap" ) || StartsWithNoCase( szKey, "$phong" ) || StartsWithNoCase( szKey, "$ssbump" ) || SameNoCase( szKey, "$basemapalphaphongmask" ) ) )
			continue;
		// Compile flags are the map compiler's; studiomdl has no use for them.
		if ( StartsWithNoCase( szKey, "%compile" ) )
			continue;
		parameters.push_back( parameter );
	}
	return WriteVmt( bRename ? "VertexLitGeneric" : material->m_szShader, parameters, material->m_Proxies );
}

//-----------------------------------------------------------------------------
// Purpose: The entity placing a built model.
//-----------------------------------------------------------------------------
Entity_t MakePropperEntity( const CMap &map, const CFgd *pFgd, const PropperModel_t &model, std::string_view szClass )
{
	Entity_t entity = MakePointEntity( map, pFgd, szClass.empty() ? std::string_view{ "prop_static" } : szClass, model.m_Origin );
	SetKeyValue( map, entity, "model", "models/" + model.m_szName + ".mdl" );
	return entity;
}

//-----------------------------------------------------------------------------
// Purpose: The selection's models: each group's triangles and collision pieces, written as SMDs
//          and a QC, and the materials they use rewritten.
//-----------------------------------------------------------------------------
PropperBuild_t BuildPropper( const CScene &scene, const std::vector<std::uint32_t> &selection, const PropperOptions_t &options, std::string_view szMapName, const PropperReader_t &pfnRead, const std::function<bool( std::string_view szModel )> &pfnModelExists )
{
	PropperBuild_t build;
	const CMap &map = scene.m_Map;
	const std::vector<std::vector<std::uint32_t>> groups = PropperGroups( scene, selection );
	if ( groups.empty() )
	{
		build.m_szError = "No selected brushes or models to convert";
		return build;
	}
	const bool bMass = groups.size() > 1;
	const std::string szBaseName = CleanPath( PropperPath( options.m_szModelName, szMapName ), ".mdl" );
	const std::string szMaterialPath = CleanPath( PropperPath( options.m_szMaterialPath, szMapName ) );
	if ( szBaseName.empty() || szBaseName.find( ' ' ) != std::string::npos )
	{
		build.m_szError = "The model's name is empty or has a space in it";
		return build;
	}

	// The collision entity named in the options: its solids, wherever they are in the map.
	std::vector<std::uint32_t> namedSolids;
	std::vector<std::size_t> namedEntities;
	const bool bSelf = options.m_szPhysMeshName == "$self";
	if ( !bSelf && !options.m_szPhysMeshName.empty() )
	{
		if ( bMass )
		{
			build.m_Notes.push_back( "The physics mesh entity \"" + options.m_szPhysMeshName + "\" is left out with more than one model; each model collides as its own brushes" );
		}
		else
		{
			for ( std::size_t i = 0; i < map.m_Entities.size(); i++ )
			{
				const Entity_t &entity = map.m_Entities[ i ];
				if ( entity.m_bDeleted || !SameNoCase( entity.GetValue( "targetname" ), options.m_szPhysMeshName ) )
					continue;
				namedEntities.push_back( i );
				namedSolids.insert( namedSolids.end(), entity.m_Solids.begin(), entity.m_Solids.end() );
			}
			if ( namedEntities.empty() )
				build.m_Notes.push_back( "No entity is named \"" + options.m_szPhysMeshName + "\": the model has no collision" );
		}
	}
	const bool bOwnCollision = bSelf || ( bMass && !options.m_szPhysMeshName.empty() );

	// The build's materials: each source material once, by the name the SMDs give it.
	std::vector<std::string> materialNames;               // as the SMDs name them
	std::map<std::string, std::uint32_t> materialIndex;   // by source material ("brick/wall01", or a model's "models/x/y")
	std::map<std::string, std::string> relocatedBy;       // relocated base names, by the source material that took them
	std::vector<bool> materialRelocated;                  // by SMD name: under the material path, else by its full name
	std::map<std::string, std::array<int, 2>, std::less<>> textureSizes;
	const auto brushMaterial = [ & ]( const std::string &szMaterial ) -> std::uint32_t {
		if ( const auto found = materialIndex.find( szMaterial ); found != materialIndex.end() )
			return found->second;
		std::string szName = szMaterial;
		if ( options.m_bRelocateMaterials )
		{
			// The same base name from two folders: the second takes its folder's name before it.
			szName = LastPart( szMaterial );
			const std::string szParent = LastPart( szMaterial.substr( 0, szMaterial.size() - std::min( szMaterial.size(), szName.size() + 1 ) ) );
			const auto taken = [ & ]( const std::string &szTry ) { const auto it = relocatedBy.find( szTry ); return it != relocatedBy.end() && it->second != szMaterial; };
			if ( taken( szName ) && !szParent.empty() )
				szName = szParent + "_" + szName;
			for ( int n = 1; taken( szName ); n++ )
				szName = LastPart( szMaterial ) + "_" + std::to_string( n );
			relocatedBy[ szName ] = szMaterial;
			const std::string szVmt = PropperMaterial( szMaterial, options, pfnRead );
			if ( szVmt.empty() )
				build.m_Notes.push_back( "materials/" + szMaterial + ".vmt couldn't be read; the model names it as " + szName );
			else
				build.m_GameFiles[ "materials/" + szMaterialPath + "/" + szName + ".vmt" ] = szVmt;
		}
		else
		{
			if ( options.m_bRenameShaders || options.m_bStripBumpmap )
			{
				const std::string szVmt = PropperMaterial( szMaterial, options, pfnRead );
				if ( !szVmt.empty() )
				{
					build.m_GameFiles[ "materials/" + szMaterial + ".vmt" ] = szVmt;
					build.m_Notes.push_back( "materials/" + szMaterial + ".vmt is rewritten in place: brushes using it will look wrong in the map" );
				}
			}
		}
		materialIndex.emplace( szMaterial, static_cast<std::uint32_t>( materialNames.size() ) );
		materialNames.push_back( szName );
		materialRelocated.push_back( options.m_bRelocateMaterials );
		return static_cast<std::uint32_t>( materialNames.size() - 1 );
	};
	const auto modelMaterial = [ & ]( const std::string &szMaterial ) -> std::uint32_t {
		const std::string szKey = "\x01" + szMaterial; // apart from brush materials of the same name
		if ( const auto found = materialIndex.find( szKey ); found != materialIndex.end() )
			return found->second;
		materialIndex.emplace( szKey, static_cast<std::uint32_t>( materialNames.size() ) );
		materialNames.push_back( szMaterial );
		materialRelocated.push_back( false );
		return static_cast<std::uint32_t>( materialNames.size() - 1 );
	};

	std::set<std::string> namesUsed;
	for ( std::size_t nGroup = 0; nGroup < groups.size(); nGroup++ )
	{
		const ObjectSet_t objects = ObjectsOf( scene, groups[ nGroup ] );
		Gathered_t gathered;
		gathered.m_Bounds = EmptyBox();
		std::vector<Face_t> faces;
		std::vector<std::size_t> props;

		for ( const std::uint32_t nSolid : objects.m_Solids )
		{
			if ( std::ranges::find( namedSolids, nSolid ) != namedSolids.end() )
				continue; // the collision entity's own solids aren't drawn
			const Solid_t &solid = map.m_Solids[ nSolid ];
			const SolidGeometry_t &geometry = scene.m_Solids[ nSolid ];
			if ( solid.m_bDeleted )
				continue;
			const bool bDisplaced = HasDisplacement( solid );
			for ( const FaceGeometry_t &face : geometry.m_Faces )
			{
				const Side_t &side = solid.m_Sides[ face.m_nSide ];
				const std::string &szMaterial = side.m_nMaterial < map.m_Materials.size() ? map.m_Materials[ side.m_nMaterial ] : std::string{};
				if ( bDisplaced && !( side.m_pDisp && side.m_pDisp->m_bValid ) )
					continue;
				if ( options.m_bSkipNodraw && szMaterial == "tools/toolsnodraw" )
					continue;
				const std::array<int, 2> size = TextureSize( szMaterial, pfnRead, textureSizes );
				const std::uint32_t nMaterial = brushMaterial( szMaterial );
				if ( bDisplaced )
				{
					std::string szError;
					const std::optional<DispMesh_t> disp = BuildDisplacement( *side.m_pDisp, face, &szError );
					if ( !disp )
					{
						build.m_Notes.push_back( "Displacement on side " + std::to_string( side.m_nId ) + " left out: " + szError );
						continue;
					}
					for ( std::size_t i = 0; i + 2 < disp->m_Indices.size(); i += 3 )
					{
						Triangle_t triangle;
						triangle.m_nMaterial = nMaterial;
						for ( int j = 0; j < 3; j++ )
						{
							const std::uint32_t n = disp->m_Indices[ i + j ];
							Corner_t &corner = triangle.m_Corners[ j ];
							corner.m_Position = disp->m_Points[ n ];
							corner.m_Normal = disp->m_Normals[ n ];
							corner.m_Uv = TextureCoord( disp->m_Flat[ n ], side.m_UAxis, side.m_VAxis, size[ 0 ], size[ 1 ] );
							Grow( gathered.m_Bounds, corner.m_Position );
						}
						gathered.m_Triangles.push_back( triangle );
					}
					continue;
				}
				for ( const Point_t &p : face.m_Points )
					Grow( gathered.m_Bounds, p );
				Face_t out;
				out.m_Points = face.m_Points;
				out.m_Normal = face.m_Plane.m_Normal;
				out.m_nMaterial = nMaterial;
				for ( const Point_t &p : face.m_Points )
					out.m_Uvs.push_back( TextureCoord( p, side.m_UAxis, side.m_VAxis, size[ 0 ], size[ 1 ] ) );
				// What the face covers picks the model's surface property when none is given.
				double flArea = 0.0;
				for ( std::size_t i = 2; i < face.m_Points.size(); i++ )
					flArea += 0.5 * Length( Cross( Subtract( face.m_Points[ i - 1 ], face.m_Points[ 0 ] ), Subtract( face.m_Points[ i ], face.m_Points[ 0 ] ) ) );
				gathered.m_SurfacepropArea[ szMaterial ] += flArea;
				faces.push_back( std::move( out ) );
			}
			if ( bOwnCollision && !bDisplaced && geometry.IsValid() )
				gathered.m_Pieces.push_back( SolidPiece( geometry ) );
		}

		// Props: their models' triangles with skin, body, scale and angles baked in.
		for ( const std::uint32_t nEntity : objects.m_Entities )
		{
			const Entity_t &entity = map.m_Entities[ nEntity ];
			if ( entity.m_bDeleted || !entity.m_Solids.empty() )
				continue;
			if ( std::ranges::find( namedEntities, nEntity ) != namedEntities.end() )
				continue;
			const std::optional<PropPlacement_t> place = PlacementOf( entity );
			if ( !place )
				continue;
			std::string szError;
			const std::optional<model::CModel> loaded = pfnRead ? model::LoadModel( place->m_szModel, pfnRead, &szError, place->m_Selection ) : std::nullopt;
			if ( !loaded )
			{
				build.m_Notes.push_back( place->m_szModel + " left out: " + ( szError.empty() ? std::string{ "it couldn't be read" } : szError ) );
				continue;
			}
			props.push_back( nEntity );
			const auto toWorld = [ & ]( CVec3 p ) { const CVec3 w = place->m_ToWorld.Apply( p * static_cast<float>( place->m_flScale ) ); return Point_t{ w.m_flX, w.m_flY, w.m_flZ }; };
			for ( const model::Mesh_t &mesh : loaded->m_Meshes )
			{
				std::string szMaterial = mesh.m_nMaterial >= 0 && mesh.m_nMaterial < static_cast<int>( loaded->m_Materials.size() ) ? CleanPath( loaded->m_Materials[ static_cast<std::size_t>( mesh.m_nMaterial ) ], ".vmt" ) : std::string{ "debug/debugempty" };
				const std::uint32_t nMaterial = modelMaterial( szMaterial );
				for ( std::size_t i = 0; i + 2 < mesh.m_Indices.size(); i += 3 )
				{
					Triangle_t triangle;
					triangle.m_nMaterial = nMaterial;
					for ( int j = 0; j < 3; j++ )
					{
						const model::Vertex_t &v = loaded->m_Vertices[ mesh.m_Indices[ i + j ] ];
						Corner_t &corner = triangle.m_Corners[ j ];
						corner.m_Position = toWorld( v.m_vecPosition );
						const CVec3 n = place->m_ToWorld.Rotate( v.m_vecNormal );
						corner.m_Normal = Normalized( Point_t{ n.m_flX, n.m_flY, n.m_flZ } );
						corner.m_Uv = { v.m_Uv[ 0 ], v.m_Uv[ 1 ] };
						Grow( gathered.m_Bounds, corner.m_Position );
					}
					gathered.m_Triangles.push_back( triangle );
				}
			}
			// Its collision pieces, placed the same way.
			if ( bOwnCollision )
			{
				const std::string szPhy = place->m_szModel.substr( 0, place->m_szModel.size() - 4 ) + ".phy";
				if ( const auto bytes = pfnRead( szPhy ) )
				{
					if ( const auto physics = model::ReadPhysics( *bytes ) )
					{
						for ( const model::Convex_t &convex : physics->m_Convexes )
						{
							Piece_t piece;
							for ( std::size_t i = 0; i + 2 < convex.m_Indices.size(); i += 3 )
								piece.push_back( { toWorld( convex.m_Vertices[ convex.m_Indices[ i ] ] ), toWorld( convex.m_Vertices[ convex.m_Indices[ i + 1 ] ] ), toWorld( convex.m_Vertices[ convex.m_Indices[ i + 2 ] ] ) } );
							if ( !piece.empty() )
								gathered.m_Pieces.push_back( std::move( piece ) );
						}
					}
				}
			}
		}

		// The collision entity's solids stand for every brush's.
		if ( !bOwnCollision )
		{
			for ( const std::uint32_t nSolid : namedSolids )
				if ( !map.m_Solids[ nSolid ].m_bDeleted && scene.m_Solids[ nSolid ].IsValid() && !HasDisplacement( map.m_Solids[ nSolid ] ) )
					gathered.m_Pieces.push_back( SolidPiece( scene.m_Solids[ nSolid ] ) );
		}

		std::vector<std::vector<Point_t>> normals;
		SmoothFaces( faces, options.m_flSmoothAngle, normals );
		for ( std::size_t i = 0; i < faces.size(); i++ )
		{
			const Face_t &face = faces[ i ];
			for ( std::size_t j = 2; j < face.m_Points.size(); j++ )
			{
				Triangle_t triangle;
				triangle.m_nMaterial = face.m_nMaterial;
				const std::array<std::size_t, 3> corners{ 0, j - 1, j };
				for ( int k = 0; k < 3; k++ )
					triangle.m_Corners[ k ] = { face.m_Points[ corners[ k ] ], normals[ i ][ corners[ k ] ], face.m_Uvs[ corners[ k ] ] };
				gathered.m_Triangles.push_back( triangle );
			}
		}

		if ( gathered.m_Triangles.empty() )
		{
			build.m_Notes.push_back( "A selected object has nothing to draw, so makes no model" );
			continue;
		}

		// The origin: the box's centre, or a lone entity's own.
		Point_t origin = gathered.m_Bounds.GetCenter();
		if ( objects.m_Entities.size() == 1 )
		{
			const Entity_t &entity = map.m_Entities[ objects.m_Entities.front() ];
			const bool bAlone = std::ranges::all_of( objects.m_Solids, [ & ]( std::uint32_t nSolid ) { return map.m_Solids[ nSolid ].m_nEntity == static_cast<int>( objects.m_Entities.front() ); } );
			if ( bAlone )
				if ( const auto own = ParseTriple( entity.GetValue( "origin" ) ) )
					origin = *own;
		}
		const CPlacement place( origin, options.m_Scale );

		// The name: the options', numbered in mass conversion, then past any model there already.
		std::string szName = bMass ? szBaseName + "_" + std::to_string( nGroup ) : szBaseName;
		const auto taken = [ & ]( const std::string &szTry ) { return namesUsed.contains( szTry ) || ( options.m_bSuffixConflictingName && pfnModelExists && pfnModelExists( szTry ) ); };
		if ( taken( szName ) )
		{
			const std::string szStem = szName;
			for ( int n = 0; taken( szName = szStem + "_" + std::to_string( n ) ); n++ )
			{
			}
		}
		namesUsed.insert( szName );
		const std::string szLeaf = LastPart( szName );

		// The surface property: the options', else the material covering the most area's.
		std::string szSurfaceprop = options.m_szSurfaceprop;
		if ( szSurfaceprop.empty() )
		{
			std::map<std::string, double> byProp;
			for ( const auto &[ szMaterial, flArea ] : gathered.m_SurfacepropArea )
			{
				const std::optional<material::CMaterial> material = ReadMaterial( szMaterial, pfnRead );
				const std::string szProp = material ? material->Value( "$surfaceprop" ) : std::string{};
				byProp[ szProp.empty() ? std::string{ "default" } : szProp ] += flArea;
			}
			szSurfaceprop = "default";
			double flMost = -1.0;
			for ( const auto &[ szProp, flArea ] : byProp )
				if ( flArea > flMost )
					flMost = flArea, szSurfaceprop = szProp;
		}

		// The SMDs: the triangles in pieces small enough for one mesh each.
		std::vector<std::string> bodies;
		for ( std::size_t nFirst = 0; nFirst < gathered.m_Triangles.size(); nFirst += TRIANGLES_PER_SMD )
		{
			const std::size_t nCount = std::min( TRIANGLES_PER_SMD, gathered.m_Triangles.size() - nFirst );
			const std::string szSmd = szLeaf + ( nFirst == 0 ? std::string{ "_ref" } : "_ref_" + std::to_string( nFirst / TRIANGLES_PER_SMD ) ) + ".smd";
			build.m_SourceFiles[ szSmd ] = WriteSmd( std::span{ gathered.m_Triangles }.subspan( nFirst, nCount ), materialNames, place );
			bodies.push_back( szSmd );
		}

		std::string szQc = "// Made by vomit-tools' Propper from " + std::string{ szMapName } + ".vmf\n";
		szQc += "$modelname " + Quote( szName + ".mdl" ) + "\n";
		if ( options.m_szEntityClass.empty() || SameNoCase( options.m_szEntityClass, "prop_static" ) )
			szQc += "$staticprop\n";
		for ( std::size_t i = 0; i < bodies.size(); i++ )
			szQc += "$body " + Quote( i == 0 ? std::string{ "body" } : "body" + std::to_string( i ) ) + ' ' + Quote( bodies[ i ] ) + '\n';
		szQc += "$surfaceprop " + Quote( szSurfaceprop ) + "\n";
		// Relocated materials are found under the material path, the rest by their full names.
		std::set<std::string> cdmaterials;
		for ( const Triangle_t &triangle : gathered.m_Triangles )
			cdmaterials.insert( materialRelocated[ triangle.m_nMaterial ] ? szMaterialPath + "/" : std::string{} );
		for ( const std::string &szFolder : cdmaterials )
			szQc += "$cdmaterials " + Quote( szFolder ) + "\n";
		if ( const std::optional<Point_t> lighting = LightingOrigin( map, objects ) )
		{
			const Point_t local = place.Local( *lighting );
			szQc += "$illumposition " + Number( local[ 0 ] ) + ' ' + Number( local[ 1 ] ) + ' ' + Number( local[ 2 ] ) + '\n';
		}
		if ( options.m_bCastTextureShadows )
			szQc += "$casttextureshadows\n";
		szQc += "$sequence \"idle\" " + Quote( bodies.front() ) + " fps 30\n";
		if ( !gathered.m_Pieces.empty() )
		{
			const std::string szPhys = szLeaf + "_phys.smd";
			build.m_SourceFiles[ szPhys ] = WritePhysicsSmd( gathered.m_Pieces, place );
			szQc += "$collisionmodel " + Quote( szPhys ) + "\n{\n";
			if ( options.m_bConcave )
				szQc += "\t$concave\n";
			if ( gathered.m_Pieces.size() > DEFAULT_CONVEX_PIECES )
				szQc += "\t$maxconvexpieces " + std::to_string( gathered.m_Pieces.size() ) + "\n";
			if ( const auto flMass = ParseNumber<double>( options.m_szMass ); flMass && *flMass > 0.0 )
				szQc += "\t$mass " + Number( *flMass ) + "\n";
			else
				szQc += "\t$automass\n";
			if ( options.m_bRemove2D )
				szQc += "\t$remove2d\n";
			szQc += "}\n";
		}
		build.m_SourceFiles[ szLeaf + ".qc" ] = szQc;

		PropperModel_t model;
		model.m_szName = szName;
		model.m_szQc = szLeaf + ".qc";
		model.m_Origin = origin;
		model.m_Objects = groups[ nGroup ];
		model.m_nTriangles = gathered.m_Triangles.size();
		model.m_nPieces = gathered.m_Pieces.size();
		build.m_Models.push_back( std::move( model ) );
	}
	if ( build.m_Models.empty() && build.m_szError.empty() )
		build.m_szError = "No selected brushes or models to convert";
	return build;
}

} // namespace vt::map
