//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The walking player's figure for the 2D views.
//
//===========================================================================//
#include "map/MapWalker.h"

#include <algorithm>
#include <cctype>
#include <optional>

#include "kv1/Kv1.h"
#include "map/MapResources.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A model as the figures take it: every material one, of no size (only its edges are
//          drawn), in its idle pose where it has one.
//-----------------------------------------------------------------------------
std::optional<vt::map::PropModel_t> ReadFigureModel( const std::string &szPath, const vt::model::Reader_t &pfnRead )
{
	std::optional<vt::model::CModel> model = vt::model::LoadModel( szPath, pfnRead );
	if ( !model || model->m_Vertices.empty() )
		return std::nullopt;
	vt::map::PropModel_t prop;
	prop.m_Materials.assign( std::max<std::size_t>( model->m_Materials.size(), 1 ), 0u );
	prop.m_TextureSizes.assign( prop.m_Materials.size(), { 1, 1 } );
	prop.m_pModel = std::make_shared<const vt::model::CModel>( std::move( *model ) );
	vt::map::PropKey_t key;
	key.m_szModel = szPath;
	prop.m_pPosed = PoseForMap( *prop.m_pModel, key, pfnRead );
	return prop;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::string LowerCase( std::string sz )
{
	std::ranges::transform( sz, sz.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
	return sz;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::shared_ptr<const CMapWalkerFigure::Loaded_t> CMapWalkerFigure::Read( const vt::model::Reader_t &pfnRead, const vt::map::MovementRules_t &rules )
{
	if ( rules.m_szPlayerModel.empty() )
		return nullptr;
	auto pLoaded = std::make_shared<Loaded_t>();
	pLoaded->m_szModel = LowerCase( rules.m_szPlayerModel );
	std::optional<vt::map::PropModel_t> model = ReadFigureModel( pLoaded->m_szModel, pfnRead );
	if ( !model )
		return nullptr;
	pLoaded->m_Model = std::move( *model );
	if ( !rules.m_szPlayerWeapon.empty() )
	{
		if ( std::optional<vt::map::PropModel_t> weapon = ReadFigureModel( LowerCase( rules.m_szPlayerWeapon ), pfnRead ) )
		{
			pLoaded->m_szWeapon = LowerCase( rules.m_szPlayerWeapon );
			pLoaded->m_Weapon = std::move( *weapon );
		}
	}
	pLoaded->m_Studios = CDemoFigures::ReadStudios( { pLoaded->m_szModel }, pfnRead );
	return pLoaded;
}

//-----------------------------------------------------------------------------
// Purpose: A model read (or null: tried, and the game hasn't it) for the next walks.
//-----------------------------------------------------------------------------
void CMapWalkerFigure::Set( std::shared_ptr<const Loaded_t> pLoaded )
{
	m_pLoaded = std::move( pLoaded );
	m_Figures.Clear();
	if ( m_pLoaded )
		m_Figures.SetStudios( m_pLoaded->m_Studios );
	m_Edges.clear();
	m_pLinesFor.reset();
	m_Lines.clear();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapWalkerFigure::Clear()
{
	Set( nullptr );
	m_szTried.clear();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapWalkerFigure::IsFor( const vt::map::MovementRules_t &rules ) const
{
	return !m_szTried.empty() && vt::kv1::EqualsIgnoreCase( m_szTried, rules.m_szPlayerModel );
}

//-----------------------------------------------------------------------------
// Purpose: Marks the rules' model as read or tried, whatever came of it.
//-----------------------------------------------------------------------------
void CMapWalkerFigure::SetTried( const vt::map::MovementRules_t &rules )
{
	m_szTried = rules.m_szPlayerModel;
}

//-----------------------------------------------------------------------------
// Purpose: The figure built as a demo's player (its pose cached by the figures), and its
//          edges taken over the placed vertices.
//-----------------------------------------------------------------------------
const std::vector<std::pair<vt::map::Point_t, vt::map::Point_t>> &CMapWalkerFigure::GetLines( const vt::map::WalkState_t &state, double flYaw, double flPitch, double flSeconds ) const
{
	if ( !m_pLoaded )
	{
		m_Lines.clear();
		return m_Lines;
	}
	CDemoFigures::Figure_t figure;
	figure.m_nEntity = 1;
	figure.m_szModel = m_pLoaded->m_szModel;
	figure.m_pModel = &m_pLoaded->m_Model;
	if ( !m_pLoaded->m_szWeapon.empty() )
	{
		figure.m_szWeapon = m_pLoaded->m_szWeapon;
		figure.m_pWeapon = &m_pLoaded->m_Weapon;
	}
	figure.m_vecOrigin = vt::map::ToVec3( state.m_Origin );
	figure.m_flYaw = static_cast<float>( flYaw );
	// The model's body_pitch leans the other way to the camera's.
	figure.m_flPitch = static_cast<float>( -flPitch );
	figure.m_vecVelocity = vt::map::ToVec3( state.m_Velocity );
	figure.m_bDucked = state.m_bDucked;
	figure.m_flSeconds = flSeconds;
	const std::shared_ptr<const vt::map::CMapMesh> pMesh = m_Figures.Build( figure, 0 );
	if ( pMesh == m_pLinesFor )
		return m_Lines;
	m_pLinesFor = pMesh;
	m_Lines.clear();
	if ( !pMesh )
		return m_Lines;
	if ( m_Edges.empty() )
	{
		// Every pose writes over the same vertices, so the edges are found once.
		std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
		edges.reserve( pMesh->m_Indices.size() );
		for ( std::size_t i = 0; i + 2 < pMesh->m_Indices.size(); i += 3 )
		{
			for ( std::size_t k = 0; k < 3; k++ )
			{
				const std::uint32_t a = pMesh->m_Indices[ i + k ];
				const std::uint32_t b = pMesh->m_Indices[ i + ( k + 1 ) % 3 ];
				edges.emplace_back( std::min( a, b ), std::max( a, b ) );
			}
		}
		std::ranges::sort( edges );
		const auto [ first, last ] = std::ranges::unique( edges );
		edges.erase( first, last );
		m_Edges.reserve( edges.size() * 2 );
		for ( const auto &[ a, b ] : edges )
			m_Edges.insert( m_Edges.end(), { a, b } );
	}
	m_Lines.reserve( m_Edges.size() / 2 );
	for ( std::size_t i = 0; i + 1 < m_Edges.size(); i += 2 )
	{
		if ( m_Edges[ i + 1 ] < pMesh->m_Vertices.size() )
			m_Lines.emplace_back( vt::map::ToPoint( pMesh->m_Vertices[ m_Edges[ i ] ].m_vecPosition ), vt::map::ToPoint( pMesh->m_Vertices[ m_Edges[ i + 1 ] ].m_vecPosition ) );
	}
	return m_Lines;
}
