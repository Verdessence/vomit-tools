//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Object Properties sheet for a selection, worked out from the map and the FGD.
//
//===========================================================================//
#include "map/Properties.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>

#include "kv1/Kv1.h"
#include "map/Edit.h"
#include "map/Fgd.h"
#include "map/Scene.h"
#include "map/Instance.h"
#include "util/Numbers.h"

namespace vt::map
{

namespace
{

//-----------------------------------------------------------------------------
// Purpose: The value every entity has for a key, or nullopt when they differ. An entity
//          without the key counts as having szMissing.
//-----------------------------------------------------------------------------
std::optional<std::string> Common( const std::vector<const Entity_t *> &entities, std::string_view szKey, std::string_view szMissing )
{
	std::optional<std::string> value;
	for ( const Entity_t *pEntity : entities )
	{
		const std::string_view szValue = pEntity->HasKey( szKey ) ? pEntity->GetValue( szKey ) : szMissing;
		if ( value && *value != szValue )
		{
			return std::nullopt;
		}
		value = std::string{ szValue };
	}
	return value;
}

//-----------------------------------------------------------------------------
// Purpose: The spawnflags an entity has, or the class's defaults when it has none.
//-----------------------------------------------------------------------------
std::uint32_t FlagsOf( const Entity_t &entity, std::uint32_t nDefault )
{
	if ( !entity.HasKey( "spawnflags" ) )
	{
		return nDefault;
	}
	return static_cast<std::uint32_t>( ParseNumber<long long>( entity.GetValue( "spawnflags" ) ).value_or( 0 ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
PropertyConnection_t ConnectionRow( const Connection_t &connection, std::string_view szEntity, std::uint32_t nObject )
{
	PropertyConnection_t row;
	row.m_szEntity = szEntity;
	row.m_szOutput = connection.m_szOutput;
	row.m_szInput = connection.m_szInput;
	row.m_szParameter = connection.m_szParameter;
	row.m_flDelay = connection.m_flDelay;
	row.m_nTimes = connection.m_nTimes;
	row.m_nObject = nObject;
	return row;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool TargetMatches( std::string_view szTarget, std::string_view szName )
{
	if ( szTarget.ends_with( '*' ) )
	{
		szTarget.remove_suffix( 1 );
		return szName.size() >= szTarget.size() && kv1::EqualsIgnoreCase( szName.substr( 0, szTarget.size() ), szTarget );
	}
	return kv1::EqualsIgnoreCase( szTarget, szName );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
namespace
{

//-----------------------------------------------------------------------------
// Purpose: Whether a key names a filter entity: the FGD says so (filterclass), or the key has
//          "filter" in its name and takes a name (target_destination, a string, or a type the
//          game data doesn't give), as damagefilter, enemyfilter and filtername do in Valve's
//          FGDs. A filter's own keys (filter_activator_name's filtername is the activator's
//          name) and keys that pick from a list don't.
//-----------------------------------------------------------------------------
bool NamesFilter( std::string_view szKey, std::string_view szType, const FgdClass_t *pClass )
{
	if ( szType == "filterclass" )
		return true;
	if ( pClass && pClass->m_nKind == FgdClassKind_t::FGD_CLASS_KIND_FILTER )
		return false;
	if ( !( szType.empty() || szType == "target_destination" || szType == "string" || szType == "target_name_or_class" ) )
		return false;
	std::string szLower{ szKey };
	std::ranges::transform( szLower, szLower.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
	return szLower.find( "filter" ) != std::string::npos;
}

//-----------------------------------------------------------------------------
// Purpose: The names of the map's filters, for a key that names one: each name once, with the
//          filter's class beside it, in name order. A filter is an entity of an FGD FilterClass,
//          or one whose class starts with filter_ when the game data doesn't know it.
//-----------------------------------------------------------------------------
std::vector<std::pair<std::string, std::string>> FilterChoices( const CScene &scene )
{
	std::map<std::string, std::string, std::less<>> names;
	for ( const Entity_t &entity : scene.m_Map.m_Entities )
	{
		if ( entity.m_bDeleted )
			continue;
		const std::string_view szName = entity.GetValue( "targetname" );
		const std::string_view szClass = entity.GetClassname();
		if ( szName.empty() )
			continue;
		const FgdClass_t *pClass = scene.m_pFgd ? scene.m_pFgd->Find( szClass ) : nullptr;
		const bool bFilter = pClass ? pClass->m_nKind == FgdClassKind_t::FGD_CLASS_KIND_FILTER : szClass.size() > 7 && kv1::EqualsIgnoreCase( szClass.substr( 0, 7 ), "filter_" );
		if ( bFilter )
			names.try_emplace( std::string{ szName }, std::string{ szClass } );
	}
	std::vector<std::pair<std::string, std::string>> choices;
	choices.reserve( names.size() );
	for ( const auto &[ szName, szClass ] : names )
		choices.emplace_back( szName, szName + " (" + szClass + ")" );
	return choices;
}

//-----------------------------------------------------------------------------
// Purpose: The sheet for some entities, each with the object number its outputs are listed
//          under; bInputs lists what fires at them from anywhere in the map.
//-----------------------------------------------------------------------------
PropertySheet_t DescribeEntities( const CScene &scene, const std::vector<const Entity_t *> &entities, const std::vector<std::uint32_t> &objects, bool bSmartEdit, bool bInputs )
{
	PropertySheet_t sheet;
	const CMap &map = scene.m_Map;
	sheet.m_nEntities = entities.size();
	const Entity_t &first = *entities.front();
	const bool bSameClass = std::ranges::all_of( entities, [ & ]( const Entity_t *pEntity ) { return kv1::EqualsIgnoreCase( pEntity->GetClassname(), first.GetClassname() ); } );
	const FgdClass_t *pClass = nullptr;
	if ( bSameClass )
	{
		sheet.m_szClass = first.GetClassname();
		pClass = scene.m_pFgd ? scene.m_pFgd->Find( sheet.m_szClass ) : nullptr;
	}
	sheet.m_bKnownClass = pClass != nullptr;
	if ( pClass )
	{
		sheet.m_szClassHelp = pClass->m_szDescription;
	}
	const FgdKey_t *pFlagsKey = pClass ? pClass->FindKey( "spawnflags" ) : nullptr;
	pFlagsKey = pFlagsKey && pFlagsKey->m_szType == "flags" ? pFlagsKey : nullptr;

	// The class is shown on its own, and the flags on their own tab.
	auto listed = [ & ]( std::string_view szKey ) { return !kv1::EqualsIgnoreCase( szKey, "classname" ) && !( pFlagsKey && kv1::EqualsIgnoreCase( szKey, "spawnflags" ) ); };
	auto add = [ & ]( PropertyRow_t row, const std::optional<std::string> &value ) {
		row.m_bDiffers = !value;
		row.m_szValue = value.value_or( std::string{} );
		row.m_szShown = row.m_szValue;
		sheet.m_Rows.push_back( std::move( row ) );
	};
	std::vector<std::string_view> done;
	if ( bSmartEdit && pClass )
	{
		// The class's keys in the FGD's order, a key no entity has showing its default.
		for ( const FgdKey_t &key : pClass->m_Keys )
		{
			if ( key.m_szType == "flags" || !listed( key.m_szName ) )
			{
				continue;
			}
			PropertyRow_t row;
			row.m_szKey = key.m_szName;
			row.m_szName = key.m_szDisplayName.empty() ? key.m_szName : key.m_szDisplayName;
			row.m_szHelp = key.m_szDescription;
			row.m_szType = key.m_szType;
			row.m_szGroup = key.m_szFrom;
			row.m_bDefault = std::ranges::none_of( entities, [ & ]( const Entity_t *pEntity ) { return pEntity->HasKey( key.m_szName ); } );
			add( std::move( row ), Common( entities, key.m_szName, key.m_szDefault ) );
			PropertyRow_t &added = sheet.m_Rows.back();
			if ( key.m_szType == "choices" )
			{
				for ( const FgdChoice_t &choice : key.m_Choices )
				{
					added.m_Choices.emplace_back( choice.m_szValue, choice.m_szName );
				}
				const auto choice = std::ranges::find_if( key.m_Choices, [ & ]( const FgdChoice_t &c ) { return c.m_szValue == added.m_szValue; } );
				added.m_szShown = choice != key.m_Choices.end() && !added.m_bDiffers ? choice->m_szName : added.m_szValue;
			}
			else if ( NamesFilter( key.m_szName, key.m_szType, pClass ) )
			{
				added.m_Choices = FilterChoices( scene );
			}
			done.push_back( key.m_szName );
		}
	}
	// Keys as the file has them (with SmartEdit, the ones the FGD doesn't know), in the first
	// entity's order, when every entity has them.
	for ( const EntityKey_t &key : first.m_Keys )
	{
		const bool bDone = std::ranges::any_of( done, [ & ]( std::string_view szDone ) { return kv1::EqualsIgnoreCase( szDone, key.m_szKey ); } );
		if ( bDone || !listed( key.m_szKey ) || !std::ranges::all_of( entities, [ & ]( const Entity_t *pEntity ) { return pEntity->HasKey( key.m_szKey ); } ) )
		{
			continue;
		}
		PropertyRow_t row;
		row.m_szKey = key.m_szKey;
		row.m_szName = key.m_szKey;
		if ( const FgdKey_t *pKey = pClass ? pClass->FindKey( key.m_szKey ) : nullptr )
		{
			row.m_szHelp = pKey->m_szDescription;
			row.m_szType = pKey->m_szType;
		}
		const bool bFilter = NamesFilter( key.m_szKey, row.m_szType, pClass ) && !( !pClass && kv1::EqualsIgnoreCase( first.GetClassname().substr( 0, 7 ), "filter_" ) );
		add( std::move( row ), Common( entities, key.m_szKey, {} ) );
		if ( bFilter )
			sheet.m_Rows.back().m_Choices = FilterChoices( scene );
		done.push_back( key.m_szKey );
	}

	// The name and the parent first: the keys mappers reach for most.
	std::ranges::stable_sort( sheet.m_Rows, {}, []( const PropertyRow_t &row ) { return kv1::EqualsIgnoreCase( row.m_szKey, "targetname" ) ? 0 : kv1::EqualsIgnoreCase( row.m_szKey, "parentname" ) ? 1
																																																	: 2; } );

	if ( pFlagsKey )
	{
		std::uint32_t nDefault = 0;
		for ( const FgdChoice_t &choice : pFlagsKey->m_Choices )
		{
			nDefault |= choice.m_bDefault ? static_cast<std::uint32_t>( ParseNumber<long long>( choice.m_szValue ).value_or( 0 ) ) : 0u;
		}
		sheet.m_nFlagsDefault = nDefault;
		for ( const FgdChoice_t &choice : pFlagsKey->m_Choices )
		{
			PropertyFlag_t flag;
			flag.m_nBit = static_cast<std::uint32_t>( ParseNumber<long long>( choice.m_szValue ).value_or( 0 ) );
			flag.m_szName = choice.m_szName;
			const auto nOn = std::ranges::count_if( entities, [ & ]( const Entity_t *pEntity ) { return ( FlagsOf( *pEntity, nDefault ) & flag.m_nBit ) != 0; } );
			flag.m_nState = nOn == 0                                    ? PropertyFlagState_t::PROPERTY_FLAG_STATE_OFF
				: nOn == static_cast<std::ptrdiff_t>( entities.size() ) ? PropertyFlagState_t::PROPERTY_FLAG_STATE_ON
																		: PropertyFlagState_t::PROPERTY_FLAG_STATE_MIXED;
			sheet.m_Flags.push_back( std::move( flag ) );
		}
	}

	for ( const FgdIo_t &output : pClass ? pClass->m_Outputs : std::vector<FgdIo_t>{} )
	{
		sheet.m_OutputNames.push_back( output.m_szName );
	}
	for ( std::size_t k = 0; k < entities.size(); k++ )
	{
		for ( const Connection_t &connection : entities[ k ]->m_Connections )
		{
			sheet.m_Outputs.push_back( ConnectionRow( connection, connection.m_szTarget, objects[ k ] ) );
		}
	}
	// The outputs anywhere in the map aimed at a selected entity's name.
	std::vector<std::string_view> names;
	for ( const Entity_t *pEntity : bInputs ? entities : std::vector<const Entity_t *>{} )
	{
		if ( const std::string_view szName = pEntity->GetValue( "targetname" ); !szName.empty() )
		{
			names.push_back( szName );
		}
	}
	for ( std::size_t i = 0; i < map.m_Entities.size() && !names.empty(); i++ )
	{
		const Entity_t &sender = map.m_Entities[ i ];
		const std::string_view szSender = sender.GetValue( "targetname" ).empty() ? sender.GetClassname() : sender.GetValue( "targetname" );
		for ( const Connection_t &connection : sender.m_Connections )
		{
			if ( std::ranges::any_of( names, [ & ]( std::string_view szName ) { return TargetMatches( connection.m_szTarget, szName ); } ) )
			{
				sheet.m_Inputs.push_back( ConnectionRow( connection, szSender, scene.EntityObject( i ) ) );
			}
		}
	}
	if ( entities.size() == 1 )
	{
		sheet.m_szComments = first.m_Editor.m_szComments;
	}
	return sheet;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
PropertySheet_t DescribeSelection( const CScene &scene, const std::vector<std::uint32_t> &objects, bool bSmartEdit )
{
	const CMap &map = scene.m_Map;
	PropertySheet_t sheet;
	std::vector<const Entity_t *> entities;
	std::vector<std::uint32_t> entityObjects;
	std::vector<bool> seen( map.m_Entities.size() );
	for ( const std::uint32_t n : objects )
	{
		const int nEntity = scene.GetObjectEntity( n );
		if ( nEntity < 0 )
		{
			sheet.m_nWorldSolids += scene.IsSolidObject( n ) ? 1 : 0;
		}
		else if ( !seen[ static_cast<std::size_t>( nEntity ) ] )
		{
			seen[ static_cast<std::size_t>( nEntity ) ] = true;
			entities.push_back( &map.m_Entities[ static_cast<std::size_t>( nEntity ) ] );
			entityObjects.push_back( scene.EntityObject( static_cast<std::size_t>( nEntity ) ) );
		}
	}
	if ( entities.empty() )
	{
		return sheet;
	}
	PropertySheet_t described = DescribeEntities( scene, entities, entityObjects, bSmartEdit, true );
	if ( bSmartEdit && described.m_szClass == "func_instance" && !entityObjects.empty() )
	{
		const auto placed = std::ranges::find_if( scene.m_Instances, [ & ]( const auto &entry ) { return entry.m_nObject == entityObjects.front(); } );
		if ( placed != scene.m_Instances.end() )
			for ( const auto &parameter : InstanceParameters( placed->m_pScene->m_Map ) )
			{
				PropertyRow_t row;
				row.m_szKey = row.m_szName = parameter.m_szName;
				row.m_szType = parameter.m_szType;
				row.m_szHelp = "Instance parameter (" + parameter.m_szType + "), default: " + parameter.m_szDefault;
				row.m_szGroup = "Instance Parameters";
				row.m_szValue = InstanceParameterValue( *entities.front(), parameter );
				for ( const auto *pEntity : entities )
					row.m_bDiffers |= InstanceParameterValue( *pEntity, parameter ) != row.m_szValue;
				if ( row.m_bDiffers )
					row.m_szValue.clear();
				row.m_szShown = row.m_szValue;
				described.m_Rows.push_back( std::move( row ) );
			}
	}
	described.m_nWorldSolids = sheet.m_nWorldSolids;
	return described;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
PropertySheet_t DescribeWorld( const CScene &scene, bool bSmartEdit )
{
	return DescribeEntities( scene, { &scene.m_Map.m_World }, { WORLD_OBJECT }, bSmartEdit, false );
}

//-----------------------------------------------------------------------------
// Purpose: The keys every entity has whatever its class stay, even where a class leaves them out.
//-----------------------------------------------------------------------------
void ChangeClass( const CMap &map, const CFgd *pFgd, Entity_t &entity, std::string_view szClass )
{
	const FgdClass_t *pOld = pFgd ? pFgd->Find( entity.GetClassname() ) : nullptr;
	const FgdClass_t *pNew = pFgd ? pFgd->Find( szClass ) : nullptr;
	if ( pOld && pNew )
	{
		std::vector<std::string> gone;
		for ( const EntityKey_t &key : entity.m_Keys )
		{
			if ( key.m_bDeleted )
				continue;
			const bool bCommon = std::ranges::any_of( std::initializer_list<std::string_view>{ "classname", "origin", "angles", "targetname", "parentname", "spawnflags" }, [ & ]( std::string_view sz ) { return kv1::EqualsIgnoreCase( sz, key.m_szKey ); } );
			if ( !bCommon && pOld->FindKey( key.m_szKey ) && !pNew->FindKey( key.m_szKey ) )
				gone.emplace_back( key.m_szKey );
		}
		for ( const std::string &szKey : gone )
			RemoveKey( entity, szKey );
	}
	SetKeyValue( map, entity, "classname", szClass );
	if ( !pNew )
		return;
	// The new class's keys it hasn't yet, at their defaults, as Hammer gives them; its flags
	// ticked by default when it has none (a brush made a trigger has to be touchable).
	for ( const FgdKey_t &key : pNew->m_Keys )
	{
		if ( key.m_szType == "flags" || key.m_szDefault.empty() || entity.HasKey( key.m_szName ) || kv1::EqualsIgnoreCase( key.m_szName, "classname" ) || kv1::EqualsIgnoreCase( key.m_szName, "origin" ) )
			continue;
		SetKeyValue( map, entity, key.m_szName, key.m_szDefault );
	}
	if ( const std::uint32_t nFlags = pNew->GetDefaultFlags(); nFlags != 0 && !entity.HasKey( "spawnflags" ) )
		SetKeyValue( map, entity, "spawnflags", std::to_string( nFlags ) );
}

} // namespace vt::map
