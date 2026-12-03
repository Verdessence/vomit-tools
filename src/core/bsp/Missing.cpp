//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See Missing.h.
//
//===========================================================================//
#include "Missing.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace vt::bsp
{

namespace
{

// How much one clue counts toward a class: an input only one class takes says more than a
// word in the name.
constexpr int WEIGHT_SURE = 3;
constexpr int WEIGHT_INPUT = 2;
constexpr int WEIGHT_HINT = 1;
// Guessed entities stand in a row above the entity that names them first, this far apart.
constexpr double PLACE_SPACING = 16.0;
constexpr double PLACE_RISE = 32.0;
constexpr int PLACE_ROW = 8;
// How many of the entities that name one are listed in its comments.
constexpr std::size_t LISTED_REFERENCES = 6;
constexpr std::string_view PLACEHOLDER_CLASS = "info_target";

struct InputClass_t
{
	std::string_view m_szInput; // lowercase
	std::string_view m_szClass;
	int m_nWeight;
};

// Inputs that tell the class of what they are sent to. The common ones every entity takes
// (Enable, Kill, FireUser1, AddOutput...) say nothing and aren't here.
constexpr std::array INPUT_CLASSES = {
	InputClass_t{ "trigger", "logic_relay", WEIGHT_INPUT },
	InputClass_t{ "cancelpending", "logic_relay", WEIGHT_INPUT },
	InputClass_t{ "add", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "subtract", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "setvalue", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "setvaluenofire", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "getvalue", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "sethitmax", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "sethitmin", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "setmaxvaluenofire", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "setminvaluenofire", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "divide", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "multiply", "math_counter", WEIGHT_INPUT },
	InputClass_t{ "pickrandom", "logic_case", WEIGHT_INPUT },
	InputClass_t{ "pickrandomshuffle", "logic_case", WEIGHT_INPUT },
	InputClass_t{ "invalue", "logic_case", WEIGHT_HINT },
	InputClass_t{ "setvaluecompare", "logic_compare", WEIGHT_INPUT },
	InputClass_t{ "setcomparevalue", "logic_compare", WEIGHT_INPUT },
	InputClass_t{ "compare", "logic_compare", WEIGHT_INPUT },
	InputClass_t{ "toggletest", "logic_branch", WEIGHT_INPUT },
	InputClass_t{ "setvaluetest", "logic_branch", WEIGHT_INPUT },
	InputClass_t{ "test", "logic_branch", WEIGHT_HINT },
	InputClass_t{ "testactivator", "filter_activator_name", WEIGHT_INPUT },
	InputClass_t{ "forcespawn", "point_template", WEIGHT_INPUT },
	InputClass_t{ "forcespawnatentityorigin", "env_entity_maker", WEIGHT_SURE },
	InputClass_t{ "applyscore", "game_score", WEIGHT_SURE },
	InputClass_t{ "modifyspeed", "player_speedmod", WEIGHT_SURE },
	InputClass_t{ "strip", "player_weaponstrip", WEIGHT_INPUT },
	InputClass_t{ "stripweaponsandsuit", "player_weaponstrip", WEIGHT_SURE },
	InputClass_t{ "fade", "env_fade", WEIGHT_INPUT },
	InputClass_t{ "playsound", "ambient_generic", WEIGHT_INPUT },
	InputClass_t{ "stopsound", "ambient_generic", WEIGHT_INPUT },
	InputClass_t{ "togglesound", "ambient_generic", WEIGHT_INPUT },
	InputClass_t{ "volume", "ambient_generic", WEIGHT_INPUT },
	InputClass_t{ "pitch", "ambient_generic", WEIGHT_INPUT },
	InputClass_t{ "fadein", "ambient_generic", WEIGHT_HINT },
	InputClass_t{ "fadeout", "ambient_generic", WEIGHT_HINT },
	InputClass_t{ "showhudhint", "env_hudhint", WEIGHT_SURE },
	InputClass_t{ "hidehudhint", "env_hudhint", WEIGHT_SURE },
	InputClass_t{ "display", "game_text", WEIGHT_INPUT },
	InputClass_t{ "showmessage", "env_message", WEIGHT_INPUT },
	InputClass_t{ "command", "point_servercommand", WEIGHT_INPUT },
	InputClass_t{ "startshake", "env_shake", WEIGHT_SURE },
	InputClass_t{ "stopshake", "env_shake", WEIGHT_SURE },
	InputClass_t{ "amplitude", "env_shake", WEIGHT_INPUT },
	InputClass_t{ "explode", "env_explosion", WEIGHT_INPUT },
	InputClass_t{ "startspark", "env_spark", WEIGHT_SURE },
	InputClass_t{ "stopspark", "env_spark", WEIGHT_SURE },
	InputClass_t{ "sparkonce", "env_spark", WEIGHT_SURE },
	InputClass_t{ "emitblood", "env_blood", WEIGHT_SURE },
	InputClass_t{ "settextureindex", "env_texturetoggle", WEIGHT_SURE },
	InputClass_t{ "incrementtextureindex", "env_texturetoggle", WEIGHT_SURE },
	InputClass_t{ "showsprite", "env_sprite", WEIGHT_INPUT },
	InputClass_t{ "hidesprite", "env_sprite", WEIGHT_INPUT },
	InputClass_t{ "togglesprite", "env_sprite", WEIGHT_INPUT },
	InputClass_t{ "start", "info_particle_system", WEIGHT_HINT },
	InputClass_t{ "stop", "info_particle_system", WEIGHT_HINT },
	InputClass_t{ "destroyimmediately", "info_particle_system", WEIGHT_SURE },
	InputClass_t{ "stopplayendcap", "info_particle_system", WEIGHT_SURE },
	InputClass_t{ "resettimer", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "firetimer", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "refiretime", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "addtotimer", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "subtractfromtimer", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "lowerrandombound", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "upperrandombound", "logic_timer", WEIGHT_SURE },
	InputClass_t{ "teleport", "point_teleport", WEIGHT_INPUT },
	InputClass_t{ "turnon", "light", WEIGHT_HINT },
	InputClass_t{ "turnoff", "light", WEIGHT_HINT },
	InputClass_t{ "setfogcolor", "env_fog_controller", WEIGHT_SURE },
	InputClass_t{ "setstartdist", "env_fog_controller", WEIGHT_SURE },
	InputClass_t{ "setenddist", "env_fog_controller", WEIGHT_SURE },
	InputClass_t{ "setbloomscale", "env_tonemap_controller", WEIGHT_SURE },
	InputClass_t{ "setautoexposuremax", "env_tonemap_controller", WEIGHT_SURE },
	InputClass_t{ "setautoexposuremin", "env_tonemap_controller", WEIGHT_SURE },
	InputClass_t{ "setanimation", "prop_dynamic", WEIGHT_INPUT },
	InputClass_t{ "setdefaultanimation", "prop_dynamic", WEIGHT_INPUT },
};

struct NameHint_t
{
	std::string_view m_szWord; // found anywhere in the lowercase name
	std::string_view m_szClass;
};

// Words mappers put in names. Earlier ones win where a name has two.
constexpr std::array NAME_HINTS = {
	NameHint_t{ "particle", "info_particle_system" },
	NameHint_t{ "relay", "logic_relay" },
	NameHint_t{ "counter", "math_counter" },
	NameHint_t{ "case", "logic_case" },
	NameHint_t{ "compare", "logic_compare" },
	NameHint_t{ "branch", "logic_branch" },
	NameHint_t{ "timer", "logic_timer" },
	NameHint_t{ "filter", "filter_activator_name" },
	NameHint_t{ "maker", "env_entity_maker" },
	NameHint_t{ "template", "point_template" },
	NameHint_t{ "temp_", "point_template" },
	NameHint_t{ "sound", "ambient_generic" },
	NameHint_t{ "music", "ambient_generic" },
	NameHint_t{ "fade", "env_fade" },
	NameHint_t{ "shake", "env_shake" },
	NameHint_t{ "equip", "game_player_equip" },
	NameHint_t{ "speed", "player_speedmod" },
	NameHint_t{ "strip", "player_weaponstrip" },
	NameHint_t{ "hudhint", "env_hudhint" },
	NameHint_t{ "text", "game_text" },
	NameHint_t{ "score", "game_score" },
	NameHint_t{ "spark", "env_spark" },
	NameHint_t{ "explo", "env_explosion" },
	NameHint_t{ "fog", "env_fog_controller" },
	NameHint_t{ "servercommand", "point_servercommand" },
	NameHint_t{ "path", "path_track" },
	NameHint_t{ "dest", "info_teleport_destination" },
};

// Classes that are sent inputs by their class name, and are never the map's own entities.
constexpr std::array CLASS_TARGETS = {
	"player", "weapon_knife", "weapon_glock", "weapon_usp", "weapon_p228", "weapon_deagle", "weapon_elite", "weapon_fiveseven",
	"weapon_m3", "weapon_xm1014", "weapon_mac10", "weapon_tmp", "weapon_mp5navy", "weapon_ump45", "weapon_p90", "weapon_galil",
	"weapon_famas", "weapon_ak47", "weapon_m4a1", "weapon_sg552", "weapon_aug", "weapon_scout", "weapon_sg550", "weapon_awp",
	"weapon_g3sg1", "weapon_m249", "weapon_hegrenade", "weapon_flashbang", "weapon_smokegrenade", "weapon_c4", "item_kevlar",
	"item_assaultsuit", "item_nvgs", "item_defuser", "worldspawn"
};

struct Reference_t
{
	std::size_t m_nFrom = 0;  // the entity that names it
	std::string m_szHow;      // "OnTrigger > Trigger", "target"...
};

struct Missing_t
{
	std::string m_szName;
	std::vector<Reference_t> m_References;
	std::map<std::string, int> m_Votes; // class -> weight
	std::vector<std::string> m_Sent;    // what AddOutput sent it
};

struct Output_t
{
	std::string_view m_szTarget;
	std::string_view m_szInput;
	std::string_view m_szParameter;
};

//-----------------------------------------------------------------------------
// Purpose: Lowercase, as names are matched (the game matches them in any case).
//-----------------------------------------------------------------------------
std::string Lower( std::string_view szText )
{
	std::string szLower( szText );
	for ( char &ch : szLower )
	{
		ch = static_cast<char>( std::tolower( static_cast<unsigned char>( ch ) ) );
	}
	return szLower;
}

//-----------------------------------------------------------------------------
// Purpose: Whether the text is a number, whole or not.
//-----------------------------------------------------------------------------
bool IsNumber( std::string_view szText )
{
	double flValue = 0.0;
	const auto result = std::from_chars( szText.data(), szText.data() + szText.size(), flValue );
	return !szText.empty() && result.ec == std::errc{} && result.ptr == szText.data() + szText.size();
}

//-----------------------------------------------------------------------------
// Purpose: An output's value: "target,input,parameter,delay,times", with ESC between them in
//          newer games and ':' in what AddOutput adds; nullopt for any other value.
//-----------------------------------------------------------------------------
std::optional<Output_t> ParseOutput( std::string_view szValue, char chSeparator )
{
	std::array<std::string_view, 5> parts{};
	std::size_t nPart = 0;
	std::size_t nStart = 0;
	for ( std::size_t i = 0; i <= szValue.size(); i++ )
	{
		if ( i == szValue.size() || szValue[ i ] == chSeparator )
		{
			if ( nPart == parts.size() )
			{
				return std::nullopt;
			}
			parts[ nPart++ ] = szValue.substr( nStart, i - nStart );
			nStart = i + 1;
		}
	}
	if ( nPart != parts.size() || !IsNumber( parts[ 3 ] ) || !IsNumber( parts[ 4 ] ) )
	{
		return std::nullopt;
	}
	return Output_t{ parts[ 0 ], parts[ 1 ], parts[ 2 ] };
}

//-----------------------------------------------------------------------------
// Purpose: A key's value as an output, by whichever separator it has.
//-----------------------------------------------------------------------------
std::optional<Output_t> ParseKeyOutput( std::string_view szValue )
{
	return ParseOutput( szValue, szValue.find( '\x1b' ) != std::string_view::npos ? '\x1b' : ',' );
}

//-----------------------------------------------------------------------------
// Purpose: A word for the editor's comments: no quotes (the map's text can't hold one) and
//          no ESC.
//-----------------------------------------------------------------------------
std::string Clean( std::string_view szText )
{
	std::string szOut( szText );
	for ( char &ch : szOut )
	{
		ch = ch == '"' ? '\'' : ch == '\x1b' ? ','
											 : ch;
	}
	return szOut;
}

//-----------------------------------------------------------------------------
// Purpose: The first value of a key, in any case; empty when it's missing.
//-----------------------------------------------------------------------------
std::string_view ValueOf( const KnownEntity_t &entity, std::string_view szKey )
{
	for ( const auto &[ szName, szValue ] : entity.m_Keys )
	{
		if ( Lower( szName ) == szKey )
		{
			return szValue;
		}
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: What naming an entity by one of these keys says of its class; empty for nothing.
//-----------------------------------------------------------------------------
std::string_view ClassForKey( std::string_view szKey, std::string_view szFromClass, int &nWeight )
{
	nWeight = WEIGHT_SURE;
	if ( szKey == "target" )
	{
		if ( szFromClass == "trigger_teleport" )
			return "info_teleport_destination";
		if ( szFromClass == "func_tracktrain" || szFromClass == "path_track" )
			return "path_track";
		if ( szFromClass == "func_train" || szFromClass == "path_corner" )
			return "path_corner";
		return {};
	}
	if ( szKey == "entitytemplate" )
		return "point_template";
	nWeight = WEIGHT_HINT;
	if ( szKey == "filtername" || szKey == "damagefilter" )
		return "filter_activator_name";
	return {};
}

//-----------------------------------------------------------------------------
// Purpose: Whether a key names another entity: the keys outputs aside that the game looks
//          entities up by.
//-----------------------------------------------------------------------------
bool IsReferenceKey( std::string_view szKey )
{
	if ( szKey.starts_with( "template" ) && szKey.size() == 10 && IsNumber( szKey.substr( 8 ) ) )
	{
		return true;
	}
	static const std::set<std::string_view> keys = { "target", "filtername", "damagefilter", "parentname", "entitytemplate", "landmark", "lightingorigin", "measuretarget", "measurereference" };
	return keys.contains( szKey );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The names every entity has (and is given by AddOutput) are gathered first; then
//          each output, AddOutput's own outputs and reference key that names something else
//          is a clue to that something's class, and to where it was.
//-----------------------------------------------------------------------------
std::vector<GuessedEntity_t> GuessMissingEntities( std::span<const KnownEntity_t> entities )
{
	std::unordered_set<std::string> known;
	for ( const char *pszClass : CLASS_TARGETS )
	{
		known.insert( pszClass );
	}
	std::vector<std::string> classes;
	for ( const KnownEntity_t &entity : entities )
	{
		classes.push_back( Lower( ValueOf( entity, "classname" ) ) );
		known.insert( classes.back() );
		if ( const std::string_view szName = ValueOf( entity, "targetname" ); !szName.empty() )
		{
			known.insert( Lower( szName ) );
		}
		for ( const auto &[ szKey, szValue ] : entity.m_Keys )
		{
			const auto output = ParseKeyOutput( szValue );
			if ( output && Lower( output->m_szInput ) == "addoutput" && Lower( output->m_szParameter ).starts_with( "targetname " ) )
			{
				known.insert( Lower( output->m_szParameter.substr( 11 ) ) );
			}
		}
	}

	std::vector<Missing_t> missing;
	std::unordered_map<std::string, std::size_t> missingIndex;
	const auto note = [ & ]( std::string_view szTarget, std::size_t nFrom, std::string szHow ) -> Missing_t * {
		const std::string szLower = Lower( szTarget );
		if ( szLower.empty() || szLower.starts_with( '!' ) || szLower.find( '*' ) != std::string::npos || known.contains( szLower ) )
		{
			return nullptr;
		}
		auto [ found, bNew ] = missingIndex.try_emplace( szLower, missing.size() );
		if ( bNew )
		{
			missing.push_back( { std::string( szTarget ), {}, {}, {} } );
		}
		Missing_t &entry = missing[ found->second ];
		entry.m_References.push_back( { nFrom, std::move( szHow ) } );
		return &entry;
	};
	const auto voteInput = []( Missing_t &entry, std::string_view szInput ) {
		const std::string szLower = Lower( szInput );
		for ( const InputClass_t &input : INPUT_CLASSES )
		{
			if ( input.m_szInput == szLower )
			{
				entry.m_Votes[ std::string( input.m_szClass ) ] += input.m_nWeight;
			}
		}
	};
	for ( std::size_t nFrom = 0; nFrom < entities.size(); nFrom++ )
	{
		for ( const auto &[ szKey, szValue ] : entities[ nFrom ].m_Keys )
		{
			const std::string szLowerKey = Lower( szKey );
			if ( const auto output = ParseKeyOutput( szValue ) )
			{
				if ( Missing_t *pEntry = note( output->m_szTarget, nFrom, Clean( szKey ) + " > " + Clean( output->m_szInput ) ) )
				{
					voteInput( *pEntry, output->m_szInput );
					if ( Lower( output->m_szInput ) == "addoutput" && !output->m_szParameter.empty() )
					{
						pEntry->m_Sent.push_back( Clean( output->m_szParameter ) );
					}
				}
				// AddOutput can give an entity an output of its own, naming yet another.
				if ( Lower( output->m_szInput ) == "addoutput" )
				{
					const std::string_view szAdded = output->m_szParameter;
					const std::size_t nSpace = szAdded.find( ' ' );
					if ( nSpace != std::string_view::npos )
					{
						if ( const auto added = ParseOutput( szAdded.substr( nSpace + 1 ), ':' ) )
						{
							if ( Missing_t *pEntry = note( added->m_szTarget, nFrom, "AddOutput " + Clean( szAdded.substr( 0, nSpace ) ) + " > " + Clean( added->m_szInput ) ) )
							{
								voteInput( *pEntry, added->m_szInput );
							}
						}
					}
				}
				continue;
			}
			if ( !IsReferenceKey( szLowerKey ) )
			{
				continue;
			}
			// A parent may be named with an attachment after a comma.
			std::string_view szTarget = szValue;
			if ( szLowerKey == "parentname" )
			{
				szTarget = szTarget.substr( 0, szTarget.find( ',' ) );
			}
			if ( Missing_t *pEntry = note( szTarget, nFrom, Clean( szKey ) ) )
			{
				int nWeight = 0;
				if ( const std::string_view szClass = ClassForKey( szLowerKey, classes[ nFrom ], nWeight ); !szClass.empty() )
				{
					pEntry->m_Votes[ std::string( szClass ) ] += nWeight;
				}
			}
		}
	}

	std::vector<GuessedEntity_t> guessed;
	std::map<std::size_t, int> placedBeside; // by entity: how many stand above it already
	for ( Missing_t &entry : missing )
	{
		const std::string szLower = Lower( entry.m_szName );
		for ( const NameHint_t &hint : NAME_HINTS )
		{
			if ( szLower.find( hint.m_szWord ) != std::string::npos )
			{
				entry.m_Votes[ std::string( hint.m_szClass ) ] += WEIGHT_HINT;
				break;
			}
		}
		// A template's maker is an env_entity_maker, not a template, whatever spawns it.
		if ( entry.m_Votes.contains( "point_template" ) && szLower.find( "maker" ) != std::string::npos )
		{
			entry.m_Votes[ "env_entity_maker" ] += WEIGHT_SURE;
		}
		GuessedEntity_t out;
		out.m_szName = entry.m_szName;
		out.m_nReferences = static_cast<int>( entry.m_References.size() );
		const auto best = std::max_element( entry.m_Votes.begin(), entry.m_Votes.end(), []( const auto &a, const auto &b ) { return a.second < b.second; } );
		out.m_bClassGuessed = best != entry.m_Votes.end();
		out.m_szClass = out.m_bClassGuessed ? best->first : std::string( PLACEHOLDER_CLASS );

		const std::size_t nBeside = entry.m_References.front().m_nFrom;
		const int nPlace = placedBeside[ nBeside ]++;
		const map::Point_t vecBase = entities[ nBeside ].m_vecPlace;
		out.m_vecOrigin = { vecBase[ 0 ] + PLACE_SPACING * static_cast<double>( nPlace % PLACE_ROW ), vecBase[ 1 ] + PLACE_SPACING * static_cast<double>( nPlace / PLACE_ROW ), vecBase[ 2 ] + PLACE_RISE };

		std::string szComments = "Recovered: not among the map's entities, but named by ";
		for ( std::size_t i = 0; i < entry.m_References.size() && i < LISTED_REFERENCES; i++ )
		{
			const KnownEntity_t &from = entities[ entry.m_References[ i ].m_nFrom ];
			const std::string_view szFromName = ValueOf( from, "targetname" );
			szComments += ( i > 0 ? "; " : "" ) + Clean( ValueOf( from, "classname" ) ) + ( szFromName.empty() ? "" : " " + Clean( szFromName ) ) + " (" + entry.m_References[ i ].m_szHow + ")";
		}
		if ( entry.m_References.size() > LISTED_REFERENCES )
		{
			szComments += "; " + std::to_string( entry.m_References.size() - LISTED_REFERENCES ) + " more";
		}
		szComments += out.m_bClassGuessed ? ". The class is a guess from what it is sent and its name." : ". Nothing says its class.";
		if ( !entry.m_Sent.empty() )
		{
			szComments += " AddOutput sends it:";
			for ( const std::string &szSent : entry.m_Sent )
			{
				szComments += " '" + szSent + "'";
			}
			szComments += ".";
		}
		out.m_szComments = std::move( szComments );
		guessed.push_back( std::move( out ) );
	}
	return guessed;
}

} // namespace vt::bsp
