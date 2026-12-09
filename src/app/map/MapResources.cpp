//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapResources.h.
//
//===========================================================================//
#include "MapResources.h"
#include "Preferences.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <utility>

#include "kv1/Kv1.h"
#include "map/GameConfig.h"
#include "map/Instance.h"
#include "map/Materials.h"
#include "map/Overlay.h"
#include "map/Props.h"
#include "map/Sprites.h"
#include "map/Vmf.h"
#include "model/Anim.h"
#include "model/Mdl.h"
#include "model/Model.h"
#include "texture/Vtf.h"
#include "util/Parallel.h"
#include "util/Numbers.h"

//-----------------------------------------------------------------------------
// Purpose: See MapResources.h. A player model keeps only its ragdoll pose; its idle is in the
//          animations it includes.
//-----------------------------------------------------------------------------
std::optional<std::pair<const vt::model::CStudioFile *, std::size_t>> MapIdleSequence( const vt::model::CStudioFile &file, const std::vector<vt::model::CStudioFile> &includes )
{
	const auto idle = []( const vt::model::CStudioFile &source ) -> std::optional<std::size_t> {
		for ( std::size_t n = 0; n < source.m_Sequences.size(); n++ )
			if ( vt::kv1::EqualsIgnoreCase( source.m_Sequences[ n ].m_szActivity, "ACT_IDLE" ) )
				return n;
		return std::nullopt;
	};
	if ( const auto found = idle( file ) )
		return std::pair{ &file, *found };
	for ( const vt::model::CStudioFile &include : includes )
		if ( const auto found = idle( include ) )
			return std::pair{ &include, *found };
	if ( file.m_Sequences.empty() )
		return std::nullopt;
	return std::pair{ &file, std::size_t{ 0 } };
}

namespace
{

constexpr std::size_t BATCH = 16;

//-----------------------------------------------------------------------------
// Purpose: The game's search paths, then Hammer++'s folder for the editor's own models (it is
//          searched last, so the game's files win).
//-----------------------------------------------------------------------------
void MountForMap( vt::vfs::CFileSystem &fileSystem, const vt::vfs::CGameInfo &game )
{
	fileSystem.Mount( game );
	if ( const auto folder = vt::map::HammerPlusPlusContent( game.m_GameDir ) )
		fileSystem.AddDirectory( *folder, { "game" } );
}

//-----------------------------------------------------------------------------
// Purpose: A tool material: what Hammer++'s tool texture toggle hides (the sky stays).
//-----------------------------------------------------------------------------
bool IsToolMaterial( const vt::map::MaterialInfo_t &info, std::string_view szName )
{
	return info.IsTool() || ( szName.starts_with( "tools/" ) && !info.IsSky() );
}

//-----------------------------------------------------------------------------
// Purpose: tools/toolsnodraw, which the Nodraw toggle hides instead of the tool textures'.
//-----------------------------------------------------------------------------
bool IsNodrawMaterial( std::string_view szName )
{
	return vt::kv1::EqualsIgnoreCase( szName, "tools/toolsnodraw" );
}

//-----------------------------------------------------------------------------
// Purpose: Isolate one instance's brush geometry while retaining the other instances' buffers.
//-----------------------------------------------------------------------------
vt::map::CMapMesh ObjectMesh( const vt::map::CMapMesh &source, std::uint32_t nObject )
{
	vt::map::CMapMesh mesh;
	std::map<std::uint32_t, std::uint32_t> vertices;
	auto vertex = [ & ]( std::uint32_t n ) {
		const auto [ it, bAdded ] = vertices.try_emplace( n, static_cast<std::uint32_t>( mesh.m_Vertices.size() ) );
		if ( bAdded )
			mesh.m_Vertices.push_back( source.m_Vertices[ n ] );
		return it->second;
	};
	for ( const auto &batch : source.m_Batches )
	{
		const auto nFirst = static_cast<std::uint32_t>( mesh.m_Indices.size() );
		for ( std::uint32_t i = batch.m_nFirstIndex; i + 2 < batch.m_nFirstIndex + batch.m_nIndexCount; i += 3 )
			if ( source.m_Vertices[ source.m_Indices[ i ] ].m_nObject == nObject )
				for ( std::uint32_t k = 0; k < 3; ++k )
					mesh.m_Indices.push_back( vertex( source.m_Indices[ i + k ] ) );
		if ( mesh.m_Indices.size() > nFirst )
			mesh.m_Batches.push_back( { batch.m_nMaterial, ~0u, nFirst, static_cast<std::uint32_t>( mesh.m_Indices.size() ) - nFirst } );
	}
	for ( std::size_t i = 0; i + 1 < source.m_Lines.size(); i += 2 )
		if ( source.m_Vertices[ source.m_Lines[ i ] ].m_nObject == nObject )
		{
			mesh.m_Lines.push_back( vertex( source.m_Lines[ i ] ) );
			mesh.m_Lines.push_back( vertex( source.m_Lines[ i + 1 ] ) );
		}
	return mesh;
}

//-----------------------------------------------------------------------------
// Purpose: Keep the available mips and sample flags of one frame from an already parsed VTF.
//-----------------------------------------------------------------------------
std::shared_ptr<vt::map::RasterTexture_t> ReadTextureFrame( const vt::texture::CVtf &file, int nMaxSize, bool bDecode, int nFrame )
{
	if ( file.m_Info.m_nWidth <= 0 || file.m_Info.m_nHeight <= 0 )
		return nullptr;
	auto pTexture = std::make_shared<vt::map::RasterTexture_t>();
	pTexture->m_nWidth = file.m_Info.m_nWidth;
	pTexture->m_nHeight = file.m_Info.m_nHeight;
	pTexture->m_bPoint = ( file.m_Info.m_nFlags & vt::texture::vtf_flag::POINTSAMPLE ) != 0;
	pTexture->m_bClampS = ( file.m_Info.m_nFlags & vt::texture::vtf_flag::CLAMPS ) != 0;
	pTexture->m_bClampT = ( file.m_Info.m_nFlags & vt::texture::vtf_flag::CLAMPT ) != 0;
	pTexture->m_Reflectivity = file.m_Info.m_vecReflectivity;
	// The first mip that fits, then every smaller one the file has.
	int nFirst = 0;
	while ( nFirst + 1 < file.m_Info.m_nMipCount && std::max( file.m_Info.m_nWidth >> nFirst, file.m_Info.m_nHeight >> nFirst ) > nMaxSize )
	{
		nFirst++;
	}
	const int nLargest = std::max( file.m_Info.m_nWidth >> nFirst, file.m_Info.m_nHeight >> nFirst );
	if ( nMaxSize > 0 && nLargest > nMaxSize )
	{
		// A texture without a small enough mip needs one resized image for the texture budget.
		const auto image = file.Decode( nFirst, nFrame );
		if ( !image )
			return nullptr;
		const double flScale = static_cast<double>( nMaxSize ) / nLargest;
		pTexture->m_Mips.push_back( vt::texture::Resize( *image,
			std::max( 1, static_cast<int>( std::lround( image->m_nWidth * flScale ) ) ),
			std::max( 1, static_cast<int>( std::lround( image->m_nHeight * flScale ) ) ) ) );
		return pTexture;
	}
	const vt::texture::VtfFormat_t nFormat = file.m_Info.m_nFormat;
	const bool bCompressed = nFormat == vt::texture::VtfFormat_t::DXT1 || nFormat == vt::texture::VtfFormat_t::DXT1_ONEBITALPHA || nFormat == vt::texture::VtfFormat_t::DXT3 || nFormat == vt::texture::VtfFormat_t::DXT5;
	for ( int nMip = nFirst; nMip < file.m_Info.m_nMipCount; nMip++ )
	{
		const int nWidth = std::max( 1, file.m_Info.m_nWidth >> nMip );
		const int nHeight = std::max( 1, file.m_Info.m_nHeight >> nMip );
		if ( bCompressed )
		{
			const std::span<const std::byte> data = file.Image( nMip, nFrame );
			if ( data.size() < vt::texture::ImageSize( nFormat, nWidth, nHeight ) )
			{
				break;
			}
			pTexture->m_Compressed.push_back( { nWidth, nHeight, std::vector<std::byte>( data.begin(), data.end() ) } );
			pTexture->m_nCompressedFormat = nFormat;
		}
		if ( bDecode || !bCompressed )
		{
			std::optional<vt::texture::CImage> image = file.Decode( nMip, nFrame );
			if ( !image || image->Empty() )
			{
				break;
			}
			pTexture->m_Mips.push_back( std::move( *image ) );
		}
	}
	// Both sets go down the same mips, or the card's would say one thing and software another.
	if ( !pTexture->m_Mips.empty() && !pTexture->m_Compressed.empty() && pTexture->m_Mips.size() != pTexture->m_Compressed.size() )
	{
		pTexture->m_Compressed.resize( std::min( pTexture->m_Mips.size(), pTexture->m_Compressed.size() ) );
		pTexture->m_Mips.resize( pTexture->m_Compressed.size() );
	}
	return pTexture->GetMipCount() == 0 ? nullptr : pTexture;
}

//-----------------------------------------------------------------------------
// Purpose: Read one texture and reuse its header and bytes while decoding its frames.
//-----------------------------------------------------------------------------
std::shared_ptr<vt::map::RasterTexture_t> ReadTextureFrames( std::span<const std::byte> bytes, int nMaxSize, bool bDecode, std::vector<std::shared_ptr<vt::map::RasterTexture_t>> *pFrames )
{
	const auto file = vt::texture::ReadVtf( bytes );
	if ( !file )
		return nullptr;
	auto pBase = ReadTextureFrame( *file, nMaxSize, bDecode, 0 );
	if ( pBase && pFrames )
	{
		pFrames->push_back( pBase );
		const int nFrames = std::min( file->m_Info.m_nFrames, MAX_ANIMATED_FRAMES );
		for ( int nFrame = 1; nFrame < nFrames; nFrame++ )
		{
			auto pFrame = ReadTextureFrame( *file, nMaxSize, bDecode, nFrame );
			pFrames->push_back( pFrame ? std::move( pFrame ) : pBase );
		}
	}
	return pBase;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: A model as the game shows an entity's: posed by the sequence it names (prop_dynamic's
//          DefaultAnim, found in the model or the models it includes), else its idle
//          (MapIdleSequence), at the first frame. A lever's idle may hold it turned from how it was modelled.
//          Null when that is the bind pose (most props), or the sequence can't be read.
//-----------------------------------------------------------------------------
std::shared_ptr<const vt::model::CModel> PoseForMap( const vt::model::CModel &model, const vt::map::PropKey_t &key, const vt::model::Reader_t &pfnRead )
{
	if ( model.m_Bones.empty() )
		return nullptr;
	const std::optional<vt::model::CStudioFile> file = vt::model::ReadStudio( key.m_szModel, pfnRead );
	if ( !file )
		return nullptr;
	std::vector<vt::model::CStudioFile> includes;
	const auto find = [ & ]( const vt::model::CStudioFile &source ) -> std::optional<std::size_t> {
		for ( std::size_t n = 0; n < source.m_Sequences.size(); n++ )
			if ( vt::kv1::EqualsIgnoreCase( source.m_Sequences[ n ].m_szName, key.m_szSequence ) )
				return n;
		return std::nullopt;
	};
	const vt::model::CStudioFile *pSource = &*file;
	std::size_t nSequence = 0;
	if ( key.m_szSequence.empty() )
	{
		std::vector<std::string> problems;
		includes = vt::model::LoadIncludes( *file, pfnRead, problems );
		const auto idle = MapIdleSequence( *file, includes );
		if ( !idle )
			return nullptr;
		std::tie( pSource, nSequence ) = *idle;
	}
	else
	{
		if ( const auto found = find( *file ) )
			nSequence = *found;
		else
		{
			std::vector<std::string> problems;
			includes = vt::model::LoadIncludes( *file, pfnRead, problems );
			for ( const vt::model::CStudioFile &include : includes )
				if ( const auto inInclude = find( include ) )
				{
					pSource = &include;
					nSequence = *inInclude;
					break;
				}
		}
	}
	if ( nSequence >= pSource->m_Sequences.size() )
		return nullptr;
	// Pose parameters at 0 where their range allows, as the game starts them.
	std::vector<float> parameters;
	for ( const vt::model::PoseParameter_t &parameter : pSource->m_Parameters )
		parameters.push_back( std::clamp( 0.0f, std::min( parameter.m_flStart, parameter.m_flEnd ), std::max( parameter.m_flStart, parameter.m_flEnd ) ) );
	const auto pose = vt::model::SampleSequence( *pSource, nSequence, 0.0f, parameters, model );
	if ( !pose )
		return nullptr;
	vt::model::CModel posed = vt::model::Deform( model, *pose );
	// Unmoved past a hundredth of a unit: the bind pose, drawn as it is.
	bool bMoved = false;
	for ( std::size_t i = 0; i < posed.m_Vertices.size() && i < model.m_Vertices.size() && !bMoved; i++ )
	{
		const vt::CVec3 d = posed.m_Vertices[ i ].m_vecPosition - model.m_Vertices[ i ].m_vecPosition;
		bMoved = std::abs( d.m_flX ) > 0.01f || std::abs( d.m_flY ) > 0.01f || std::abs( d.m_flZ ) > 0.01f;
	}
	return bMoved ? std::make_shared<const vt::model::CModel>( std::move( posed ) ) : nullptr;
}

//-----------------------------------------------------------------------------
// Purpose: One frame of a VTF for the map's views and thumbnails.
//-----------------------------------------------------------------------------
std::shared_ptr<vt::map::RasterTexture_t> ReadMapTexture( std::span<const std::byte> vtf, int nMaxSize, bool bDecode, int nFrame )
{
	const auto file = vt::texture::ReadVtf( vtf );
	return file ? ReadTextureFrame( *file, nMaxSize, bDecode, nFrame ) : nullptr;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapResources::CMapResources( QObject *pParent )
	: QObject( pParent )
{
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapResources::~CMapResources()
{
	Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapResources::Stop()
{
	m_bStop = true;
	if ( m_Worker.joinable() )
	{
		m_Worker.join();
	}
	for ( Extra_t &extra : m_Extras )
	{
		extra.m_Thread.join();
	}
	m_Extras.clear();
}

//-----------------------------------------------------------------------------
// Purpose: See MapResources.h.
//-----------------------------------------------------------------------------
void CMapResources::StartExtra( std::function<void()> pfnJob )
{
	std::erase_if( m_Extras, []( Extra_t &extra ) {
		if ( !extra.m_pDone->load() )
			return false;
		extra.m_Thread.join();
		return true;
	} );
	auto pDone = std::make_shared<std::atomic<bool>>( false );
	m_Extras.push_back( { std::thread( [ pfnJob = std::move( pfnJob ), pDone ] {
							 pfnJob();
							 pDone->store( true );
						 } ),
		pDone } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapResources::Start( std::shared_ptr<const vt::map::CScene> pScene, std::optional<vt::vfs::CGameInfo> game, int nMaxSize, bool bDecoded )
{
	Stop();
	m_bStop = false;
	m_bDecoded = bDecoded;
	const int nGeneration = ++m_nGeneration;
	const std::size_t nMaterials = pScene ? pScene->m_Materials.size() : 0;
	m_nEntityMaterial = static_cast<std::uint32_t>( nMaterials ) + MAP_MATERIAL_RESERVE;
	m_Current.assign( m_nEntityMaterial + 1, {} ); // the map's, the places kept for new ones, the entity boxes'
	m_LightCurrent.clear();
	m_DetailTypes.clear();
	m_pDetailTypes = std::make_shared<const std::vector<std::string>>();
	m_Keep.clear();
	m_Animated.clear();
	m_Placing = {};
	m_pRefreshNext.reset();
	m_RefreshChanged.clear();
	m_bRefreshing = false;
	m_Game = game;
	m_nMaxSize = nMaxSize;
	m_pSky.reset();
	m_pEnvMap.reset();
	m_pProps.reset();
	m_PropObjects.clear();
	m_pSprites.reset();
	m_pOverlays.reset();
	m_pPropParts.reset();
	m_pOverlayParts.reset();
	m_nModels = 0;
	m_nModelsTotal = 0;
	m_nLoaded = 0;
	m_nTotal = game ? static_cast<int>( nMaterials ) : 0;
	m_bFinished = !game || !pScene;
	m_pMaterials = std::make_shared<const std::vector<vt::map::RasterMaterial_t>>( m_Current );
	m_pTextures = std::make_shared<const std::vector<std::shared_ptr<vt::map::RasterTexture_t>>>( m_Keep );
	m_pLightMaterials = std::make_shared<const std::vector<vt::map::LightMaterial_t>>( m_LightCurrent );
	emit Arrived();
	if ( m_bFinished )
	{
		emit Finished();
		return;
	}
	m_Worker = std::thread( [ this, pScene = std::move( pScene ), game = std::move( *game ), nMaxSize, bDecoded, nGeneration ] { Run( pScene, game, nMaxSize, bDecoded, nGeneration ); } );
}

//-----------------------------------------------------------------------------
// Purpose: The worker: mounts the game for itself, then reads materials a batch at a time,
//          reading files one by one and decoding the batch's textures on every core.
//-----------------------------------------------------------------------------
void CMapResources::Run( std::shared_ptr<const vt::map::CScene> pScene, vt::vfs::CGameInfo game, int nMaxSize, bool bDecoded, int nGeneration )
{
	const auto post = [ this, nGeneration ]( auto pfnCall ) {
		QMetaObject::invokeMethod(
			this, [ this, nGeneration, pfnCall = std::move( pfnCall ) ]() mutable {
				if ( nGeneration == m_nGeneration )
				{
					pfnCall();
				}
			},
			Qt::QueuedConnection );
	};
	vt::vfs::CFileSystem fileSystem;
	MountForMap( fileSystem, game );
	const vt::material::Reader_t read = [ &fileSystem ]( std::string_view szPath ) { return fileSystem.Read( szPath ); };

	// The sky first: it fills the most of the screen.
	if ( const std::string_view szSky = pScene->m_Map.m_World.GetValue( "skyname" ); !szSky.empty() )
	{
		vt::sky::LoadedSky_t sky = vt::sky::LoadSky( fileSystem, szSky );
		auto pCube = std::make_shared<const vt::sky::CCube>( std::move( sky.m_Cube ) );
		post( [ this, pCube ] {
			m_pSky = pCube;
			m_pSkyTransforms.reset();
			emit Arrived();
		} );
	}
	// env_cubemap's cube maps are only made by buildcubemaps in the game; until then the game
	// shows its default one, as the views do.
	if ( const auto bytes = fileSystem.Read( "materials/engine/defaultcubemap.vtf" ) )
	{
		if ( const auto vtf = vt::texture::ReadVtf( *bytes ); vtf && vt::sky::IsCubeMap( *vtf ) )
		{
			vt::sky::CCube cube;
			for ( const vt::sky::Face_t nFace : vt::sky::FACES )
			{
				if ( auto image = vt::sky::CubeMapFace( *vtf, nFace ) )
				{
					cube.Face( nFace ) = std::move( *image );
				}
			}
			auto pCube = std::make_shared<const vt::sky::CCube>( std::move( cube ) );
			post( [ this, pCube ] {
				m_pEnvMap = pCube;
				emit Arrived();
			} );
		}
	}

	// Each material's base texture size, for placing models' texture coordinates.
	const std::size_t nMaterials = pScene->m_Materials.size();
	const std::size_t nTable = static_cast<std::size_t>( nMaterials ) + MAP_MATERIAL_RESERVE + 1;
	std::vector<std::array<int, 2>> sizes( nTable, { 128, 128 } );
	std::vector<bool> drawable( nTable, false );
	std::vector<bool> additive( nTable, false ); // sprites' materials that add
	std::vector<double> decalScales( nTable, 1.0 );
	std::vector<bool> upright;
	std::vector<float> spriteRates;
	auto load = [ & ]( const std::vector<std::pair<std::uint32_t, std::string>> &todo, MaterialUse_t nUse ) {
		for ( std::size_t nStart = 0; nStart < todo.size() && !m_bStop; nStart += BATCH )
		{
			const std::vector<std::pair<std::uint32_t, std::string>> part( todo.begin() + static_cast<std::ptrdiff_t>( nStart ), todo.begin() + static_cast<std::ptrdiff_t>( std::min( todo.size(), nStart + BATCH ) ) );
			std::vector<Loaded_t> batch = ReadMaterials( part, nUse, read, nMaxSize, bDecoded, additive, spriteRates );
			for ( const Loaded_t &loaded : batch )
			{
				if ( loaded.m_pBase && loaded.m_nMaterial < sizes.size() )
				{
					sizes[ loaded.m_nMaterial ] = { loaded.m_pBase->m_nWidth, loaded.m_pBase->m_nHeight };
					drawable[ loaded.m_nMaterial ] = !loaded.m_bMissing;
				}
				if ( loaded.m_nMaterial < upright.size() )
					upright[ loaded.m_nMaterial ] = loaded.m_Info.m_bSpriteUpright;
				if ( loaded.m_nMaterial < decalScales.size() )
				{
					decalScales[ loaded.m_nMaterial ] = loaded.m_Info.m_flDecalScale;
				}
			}
			post( [ this, batch = std::move( batch ) ]() mutable { Take( std::move( batch ) ); } );
		}
	};

	// Most triangles first: what the views show most of arrives first.
	std::vector<std::size_t> triangles( nMaterials, 0 );
	for ( const vt::map::CMapMesh *pMesh : { &pScene->GetMesh(), &pScene->GetInstanceMesh() } )
	{
		for ( const vt::map::MeshBatch_t &batch : pMesh->m_Batches )
		{
			if ( batch.m_nMaterial < nMaterials )
			{
				triangles[ batch.m_nMaterial ] += batch.m_nIndexCount / 3;
			}
		}
	}
	std::vector<std::uint32_t> order( nMaterials );
	std::iota( order.begin(), order.end(), 0u );
	std::ranges::stable_sort( order, std::greater<>{}, [ & ]( std::uint32_t n ) { return triangles[ n ]; } );
	std::vector<std::pair<std::uint32_t, std::string>> todo;
	for ( const std::uint32_t n : order )
	{
		todo.emplace_back( n, pScene->m_Materials[ n ] );
	}
	load( todo, MaterialUse_t::MATERIAL_USE_FACES );

	// The table keeps places after the map's own materials for those edits bring in, then one
	// for the entity boxes'; the sprites' and the props' come after it.
	const auto nNext = static_cast<std::uint32_t>( nTable );

	// Sprites and props next (see PlaceEntities), then what was read for them is kept for edits.
	Placing_t placing;
	placing.m_nNext = nNext;
	placing.m_Sizes = std::move( sizes );
	placing.m_Drawable = std::move( drawable );
	placing.m_Additive = std::move( additive );
	placing.m_DecalScales = std::move( decalScales );
	const vt::model::Reader_t readModel = [ &fileSystem ]( std::string_view szPath ) { return fileSystem.Read( szPath ); };
	auto readMaterials = [ & ]( const std::vector<std::pair<std::uint32_t, std::string>> &todo, MaterialUse_t nUse ) {
		post( [ this, nMore = static_cast<int>( todo.size() ) ] { m_nTotal += nMore; } );
		decalScales = placing.m_DecalScales;
		decalScales.resize( std::max<std::size_t>( decalScales.size(), placing.m_nNext ), 1.0 );
		sizes = placing.m_Sizes;
		drawable = placing.m_Drawable;
		additive = placing.m_Additive;
		upright = placing.m_Upright;
		spriteRates = placing.m_SpriteRates;
		load( todo, nUse );
		placing.m_Sizes = sizes;
		placing.m_Drawable = drawable;
		placing.m_DecalScales = decalScales;
		placing.m_Upright = upright;
	};
	PlaceEntities( *pScene, placing, readMaterials, readModel, [ & ]( auto pfnCall ) { post( std::move( pfnCall ) ); } );
	PlaceOverlays( *pScene, placing, readMaterials, post );
	post( [ this, placing = std::move( placing ) ]() mutable { m_Placing = std::move( placing ); } );
	post( [ this ] {
		m_bFinished = true;
		emit Finished();
		if ( m_pRefreshNext )
		{
			Refresh( std::exchange( m_pRefreshNext, nullptr ), std::exchange( m_RefreshChanged, {} ) );
		}
	} );
}

//-----------------------------------------------------------------------------
// Purpose: The entities' sprites (few and small, and they show where the lights are) and props.
//          Sprites' materials get places of their own, as they draw unlit and tinted; a model's
//          materials take the map's places where the map uses them too. Only what placing hasn't
//          read yet is read: models through readModel, materials through readMaterials (which
//          updates placing's sizes). Instances' sprites and props are drawn as their
//          func_instance. The results go to the window through post.
//-----------------------------------------------------------------------------
void CMapResources::PlaceEntities( const vt::map::CScene &scene, Placing_t &placing, const ReadMaterials_t &readMaterials, const vt::model::Reader_t &readModel, const Post_t &post, const std::vector<std::uint32_t> &changed )
{
	const auto includes = [ & ]( std::uint32_t nObject ) { return changed.empty() || std::ranges::find( changed, nObject ) != changed.end(); };
	bool bSpritesChanged = changed.empty(), bPropsChanged = changed.empty();
	if ( changed.empty() )
	{
		placing.m_SpritePlacements.clear();
		placing.m_PropParts.clear();
	}
	else
		for ( const auto nObject : changed )
		{
			bSpritesChanged |= placing.m_SpritePlacements.erase( nObject ) != 0;
			bPropsChanged |= placing.m_PropParts.erase( nObject ) != 0;
		}
	auto grow = [ &placing ]( std::uint32_t nPlace ) {
		placing.m_Sizes.resize( std::max<std::size_t>( placing.m_Sizes.size(), nPlace + 1 ), { 128, 128 } );
		placing.m_Drawable.resize( std::max<std::size_t>( placing.m_Drawable.size(), nPlace + 1 ), false );
		placing.m_Additive.resize( std::max<std::size_t>( placing.m_Additive.size(), nPlace + 1 ), false );
		placing.m_Upright.resize( std::max<std::size_t>( placing.m_Upright.size(), nPlace + 1 ), false );
		placing.m_SpriteRates.resize( std::max<std::size_t>( placing.m_SpriteRates.size(), nPlace + 1 ), 0.0f );
	};
	std::vector<vt::map::SpritePlacement_t> sprites;
	std::vector<double> scales;
	std::vector<std::pair<std::uint32_t, std::string>> todo;
	vt::map::ForEachInstance( scene, [ & ]( const vt::map::CScene &inner, const vt::map::Transform_t &toScene, std::optional<std::uint32_t> nObject ) {
		for ( std::size_t e = 0; e < inner.m_Entities.size(); e++ )
		{
			const vt::map::EntityVisual_t &visual = inner.m_Entities[ e ];
			if ( !includes( nObject.value_or( inner.EntityObject( e ) ) ) || !visual.m_bPoint || visual.m_szSprite.empty() || inner.m_Map.m_Entities[ e ].m_bDeleted )
			{
				continue;
			}
			// A sprite's animation rate and blend mode come from the entity.
			const auto &entity = inner.m_Map.m_Entities[ e ];
			const bool bEnvSprite = vt::kv1::EqualsIgnoreCase( entity.GetClassname(), "env_sprite" ) ||
				vt::kv1::EqualsIgnoreCase( entity.GetClassname(), "env_sprite_oriented" );
			const float flRateValue = bEnvSprite ? vt::ParseNumber<float>( entity.GetValue( "framerate" ) ).value_or( 10.0f ) : 0.0f;
			const float flRate = std::isfinite( flRateValue ) ? std::clamp( flRateValue, 0.0f, 1000.0f ) : 0.0f;
			const std::string szMaterial = vt::map::NormalizeMaterial( visual.m_szSprite );
			const auto [ it, bAdded ] = placing.m_SpritePlaces.try_emplace( std::tuple{ szMaterial, visual.m_bSpriteAdditive, flRate }, placing.m_nNext );
			if ( bAdded )
			{
				grow( placing.m_nNext );
				placing.m_Additive[ placing.m_nNext ] = visual.m_bSpriteAdditive;
				placing.m_SpriteRates[ placing.m_nNext ] = flRate;
				todo.emplace_back( placing.m_nNext++, szMaterial );
			}
			vt::map::SpritePlacement_t sprite;
			sprite.m_nObject = nObject.value_or( inner.EntityObject( e ) );
			sprite.m_nMaterial = it->second;
			sprite.m_Origin = toScene.Apply( visual.m_Origin );
			sprite.m_Tint = { visual.m_SpriteTint.m_nR, visual.m_SpriteTint.m_nG, visual.m_SpriteTint.m_nB };
			sprites.push_back( sprite );
			scales.push_back( visual.m_flSpriteScale );
		}
	} );
	if ( !todo.empty() )
	{
		readMaterials( todo, MaterialUse_t::MATERIAL_USE_SPRITES );
	}
	if ( m_bStop )
	{
		return;
	}
	for ( std::size_t i = 0; i < sprites.size(); i++ )
	{
		vt::map::SpritePlacement_t &sprite = sprites[ i ];
		sprite.m_TextureSize = placing.m_Sizes[ sprite.m_nMaterial ];
		sprite.m_bUpright = placing.m_Upright[ sprite.m_nMaterial ];
		sprite.m_flHalfWidth = sprite.m_TextureSize[ 0 ] * scales[ i ] * 0.5;
		sprite.m_flHalfHeight = sprite.m_TextureSize[ 1 ] * scales[ i ] * 0.5;
	}
	// A sprite the game doesn't have leaves its entity's box.
	std::erase_if( sprites, [ & ]( const vt::map::SpritePlacement_t &sprite ) { return !placing.m_Drawable[ sprite.m_nMaterial ]; } );
	for ( const auto &sprite : sprites )
	{
		placing.m_SpritePlacements[ sprite.m_nObject ].push_back( sprite );
		bSpritesChanged = true;
	}
	if ( bSpritesChanged )
	{
		sprites.clear();
		for ( const auto &[ nObject, placed ] : placing.m_SpritePlacements )
			sprites.insert( sprites.end(), placed.begin(), placed.end() );
		post( [ this, pSprites = std::make_shared<const std::vector<vt::map::SpritePlacement_t>>( std::move( sprites ) ) ] {
			m_pSprites = pSprites;
			emit Arrived();
		} );
	}

	// The props: each model once, and all of them placed in one mesh.
	struct PropUse_t
	{
		std::uint32_t m_nObject = 0;
		vt::map::PropKey_t m_Key;
		vt::map::Transform_t m_Transform;
	};
	std::vector<PropUse_t> uses;
	vt::map::ForEachInstance( scene, [ & ]( const vt::map::CScene &inner, const vt::map::Transform_t &toScene, std::optional<std::uint32_t> nObject ) {
		const vt::map::PropList_t list = vt::map::ListProps( inner );
		for ( const auto &[ nInner, nKey ] : list.m_Entities )
		{
			if ( !includes( nObject.value_or( nInner ) ) )
				continue;
			const vt::map::EntityVisual_t &visual = inner.m_Entities[ inner.GetIndex( nInner ) ];
			std::array<double, 3> angles = visual.m_Angles;
			// lightprop draws a light's model aimed the way its pitch key says.
			angles[ 0 ] = visual.m_bInvertPitch ? -angles[ 0 ] : angles[ 0 ];
			uses.push_back( { nObject.value_or( nInner ), list.m_Keys[ nKey ], toScene * vt::map::Transform_t::FromAngles( visual.m_Origin, angles, visual.m_flModelScale ) } );
		}
	} );
	std::map<std::string, std::uint32_t, std::less<>> indexOf;
	for ( std::uint32_t n = 0; n < scene.m_Materials.size(); n++ )
	{
		indexOf.try_emplace( scene.m_Materials[ n ], n );
	}
	todo.clear();
	std::vector<vt::map::PropKey_t> fresh;
	for ( const PropUse_t &use : uses )
	{
		if ( m_bStop || placing.m_Models.contains( use.m_Key ) )
		{
			continue;
		}
		vt::map::PropModel_t &prop = placing.m_Models[ use.m_Key ];
		vt::model::Selection_t selection;
		selection.m_nSkin = use.m_Key.m_nSkin;
		selection.m_nBody = use.m_Key.m_nBody;
		std::optional<vt::model::CModel> model = vt::model::LoadModel( use.m_Key.m_szModel, readModel, nullptr, selection );
		if ( !model )
		{
			continue; // remembered as not there
		}
		for ( std::string szMaterial : model->m_Materials )
		{
			if ( szMaterial.size() > 4 && szMaterial.ends_with( ".vmt" ) )
			{
				szMaterial.resize( szMaterial.size() - 4 );
			}
			szMaterial = vt::map::NormalizeMaterial( szMaterial );
			std::uint32_t nPlace = 0;
			if ( const auto it = indexOf.find( szMaterial ); it != indexOf.end() )
			{
				nPlace = it->second;
			}
			else
			{
				const auto [ placed, bAdded ] = placing.m_Places.try_emplace( szMaterial, placing.m_nNext );
				if ( bAdded )
				{
					grow( placing.m_nNext );
					todo.emplace_back( placing.m_nNext++, szMaterial );
				}
				nPlace = placed->second;
			}
			prop.m_Materials.push_back( nPlace );
		}
		prop.m_pModel = std::make_shared<const vt::model::CModel>( std::move( *model ) );
		prop.m_pPosed = PoseForMap( *prop.m_pModel, use.m_Key, readModel );
		fresh.push_back( use.m_Key );
	}
	if ( !todo.empty() )
	{
		readMaterials( todo, MaterialUse_t::MATERIAL_USE_FACES );
	}
	if ( m_bStop )
	{
		return;
	}
	for ( const vt::map::PropKey_t &key : fresh )
	{
		vt::map::PropModel_t &prop = placing.m_Models[ key ];
		for ( const std::uint32_t nMaterial : prop.m_Materials )
		{
			prop.m_TextureSizes.push_back( nMaterial < placing.m_Sizes.size() ? placing.m_Sizes[ nMaterial ] : std::array<int, 2>{ 128, 128 } );
		}
	}
	std::vector<vt::map::PropModel_t> models;
	std::map<vt::map::PropKey_t, std::uint32_t> modelIndex;
	std::vector<vt::map::PropPlacement_t> placements;
	std::vector<std::uint32_t> drawn;
	int nModels = 0;
	for ( const auto &[ key, prop ] : placing.m_Models )
	{
		nModels += prop.m_pModel ? 1 : 0;
	}
	for ( const PropUse_t &use : uses )
	{
		const vt::map::PropModel_t &prop = placing.m_Models[ use.m_Key ];
		if ( !prop.m_pModel )
		{
			continue;
		}
		const auto [ it, bAdded ] = modelIndex.try_emplace( use.m_Key, static_cast<std::uint32_t>( models.size() ) );
		if ( bAdded )
		{
			models.push_back( prop );
		}
		placements.push_back( { use.m_nObject, it->second, use.m_Transform } );
		drawn.push_back( use.m_nObject );
	}
	std::map<std::uint32_t, vt::map::CMapMesh> rebuilt;
	for ( const auto &placement : placements )
		vt::map::AppendPlaced( rebuilt[ placement.m_nObject ], vt::map::BuildPropMesh( models, std::span{ &placement, 1 } ), vt::map::Transform_t{}, std::nullopt );
	for ( auto &[ nObject, mesh ] : rebuilt )
	{
		placing.m_PropParts[ nObject ] = std::make_shared<const vt::map::CMapMesh>( std::move( mesh ) );
		bPropsChanged = true;
	}
	if ( bPropsChanged )
	{
		std::shared_ptr<vt::map::CMapMesh> pProps = m_bCombineProps ? std::make_shared<vt::map::CMapMesh>() : nullptr;
		drawn.clear();
		for ( const auto &[ nObject, pPart ] : placing.m_PropParts )
		{
			if ( pProps )
				vt::map::AppendPlaced( *pProps, *pPart, vt::map::Transform_t{}, std::nullopt );
			drawn.push_back( nObject );
		}
		post( [ this, pProps, pParts = std::make_shared<const vt::map::MeshParts_t>( placing.m_PropParts ), drawn = std::move( drawn ), nModels, nKeys = static_cast<int>( placing.m_Models.size() ) ]() mutable {
			m_pProps = pProps;
			m_pPropParts = pParts;
			m_PropObjects = std::move( drawn );
			m_nModels = nModels;
			m_nModelsTotal = nKeys;
			emit Arrived();
		} );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Keep each projected entity's mesh independently so editing one does not reproject
//          the others. Overlay materials have their own table places because they blend.
//-----------------------------------------------------------------------------
void CMapResources::PlaceOverlays( const vt::map::CScene &scene, Placing_t &placing, const ReadMaterials_t &readMaterials, const Post_t &post, const std::vector<std::uint32_t> &changed )
{
	std::vector<std::pair<std::uint32_t, std::string>> todo;
	vt::map::ForEachInstance( scene, [ & ]( const vt::map::CScene &inner, const vt::map::Transform_t &, std::optional<std::uint32_t> ) {
		for ( const std::string &szName : vt::map::OverlayMaterialNames( inner ) )
		{
			const auto [ it, bAdded ] = placing.m_OverlayPlaces.try_emplace( szName, placing.m_nNext );
			if ( bAdded )
				todo.emplace_back( placing.m_nNext++, szName );
		}
	} );
	placing.m_Sizes.resize( placing.m_nNext, { 128, 128 } );
	placing.m_Drawable.resize( placing.m_nNext, false );
	placing.m_Additive.resize( placing.m_nNext, false );
	placing.m_DecalScales.resize( placing.m_nNext, 1.0 );
	if ( !todo.empty() )
		readMaterials( todo, MaterialUse_t::MATERIAL_USE_OVERLAYS );
	if ( m_bStop )
		return;

	const bool bAll = changed.empty() || std::ranges::any_of( changed, [ & ]( std::uint32_t nObject ) { return nObject < scene.GetObjectCount() && scene.IsSolidObject( nObject ); } );
	bool bChanged = bAll;
	if ( bAll )
		placing.m_OverlayParts.clear();
	else
		for ( const auto nObject : changed )
			bChanged |= placing.m_OverlayParts.erase( nObject ) != 0;
	std::map<std::uint32_t, vt::map::CMapMesh> rebuilt;
	vt::map::ForEachInstance( scene, [ & ]( const vt::map::CScene &inner, const vt::map::Transform_t &toScene, std::optional<std::uint32_t> nInstance ) {
		std::vector<vt::map::OverlayMaterial_t> materials;
		for ( const std::string &szName : vt::map::OverlayMaterialNames( inner ) )
		{
			const auto nPlace = placing.m_OverlayPlaces.at( szName );
			materials.push_back( { nPlace, placing.m_Sizes[ nPlace ], placing.m_DecalScales[ nPlace ] } );
		}
		std::vector<std::uint32_t> objects;
		for ( std::size_t e = 0; e < inner.m_Entities.size() && !m_bStop; e++ )
		{
			const auto &visual = inner.m_Entities[ e ];
			const auto nObject = nInstance.value_or( inner.EntityObject( e ) );
			if ( ( !visual.m_bOverlay && !visual.m_bDecal ) || inner.m_Map.m_Entities[ e ].m_bDeleted ||
				( !bAll && std::ranges::find( changed, nObject ) == changed.end() ) )
				continue;
			objects.push_back( inner.EntityObject( e ) );
		}
		for ( const auto &[ nInner, mesh ] : vt::map::BuildOverlayMeshes( inner, materials, objects ) )
			vt::map::AppendPlaced( rebuilt[ nInstance.value_or( nInner ) ], mesh, toScene, nInstance );
	} );
	if ( !bChanged && rebuilt.empty() )
		return;
	for ( auto &[ nObject, mesh ] : rebuilt )
		placing.m_OverlayParts[ nObject ] = std::make_shared<const vt::map::CMapMesh>( std::move( mesh ) );
	auto pOverlays = std::make_shared<vt::map::CMapMesh>();
	for ( const auto &[ nObject, pPart ] : placing.m_OverlayParts )
		vt::map::AppendPlaced( *pOverlays, *pPart, vt::map::Transform_t{}, std::nullopt );
	post( [ this, pOverlays, pParts = std::make_shared<const vt::map::MeshParts_t>( placing.m_OverlayParts ) ] {
		m_pOverlays = pOverlays;
		m_pOverlayParts = pParts;
		emit Arrived();
	} );
}

//-----------------------------------------------------------------------------
// Purpose: Project and place only the entities under the mouse, using assets already loaded.
//          Their material table places are stable for the lifetime of the map.
//-----------------------------------------------------------------------------
vt::map::CMapMesh CMapResources::BuildEntityPreview( const vt::map::CScene &scene, const std::vector<std::uint32_t> &objects, vt::map::Point_t right, vt::map::Point_t up, const vt::map::CScene *pBase ) const
{
	vt::map::CMapMesh mesh;
	std::vector<std::uint32_t> projected;
	for ( const auto nObject : objects )
	{
		if ( nObject >= scene.GetObjectCount() || scene.IsSolidObject( nObject ) || scene.IsDeleted( nObject ) )
			continue;
		const auto &visual = scene.m_Entities[ scene.GetIndex( nObject ) ];
		if ( pBase && ( visual.m_bInstance || std::ranges::any_of( pBase->m_Instances, [ & ]( const auto &placed ) { return placed.m_nObject == nObject; } ) ) )
		{
			const auto &before = pBase->m_Entities[ pBase->GetIndex( nObject ) ];
			const auto old = vt::map::Transform_t::FromAngles( before.m_Origin, before.m_Angles );
			vt::map::Transform_t inverse;
			for ( int r = 0; r < 3; ++r )
				for ( int c = 0; c < 3; ++c )
					inverse.m_Rotation[ r * 3 + c ] = old.m_Rotation[ c * 3 + r ];
			inverse.m_Offset = inverse.Rotate( vt::map::Scale( before.m_Origin, -1 ) );
			const auto transform = vt::map::Transform_t::FromAngles( visual.m_Origin, visual.m_Angles ) * inverse;
			vt::map::AppendPlaced( mesh, ObjectMesh( pBase->GetInstanceMesh(), nObject ), transform, nObject );
			for ( const auto *pParts : { &m_Placing.m_PropParts, &m_Placing.m_OverlayParts } )
				if ( const auto found = pParts->find( nObject ); found != pParts->end() )
					vt::map::AppendPlaced( mesh, *found->second, transform, nObject );
			if ( const auto found = m_Placing.m_SpritePlacements.find( nObject ); found != m_Placing.m_SpritePlacements.end() )
			{
				auto sprites = found->second;
				for ( auto &sprite : sprites )
					sprite.m_Origin = transform.Apply( sprite.m_Origin );
				vt::map::AppendPlaced( mesh, vt::map::BuildSpriteMesh( sprites, right, up, true ), vt::map::Transform_t{}, std::nullopt );
			}
			continue;
		}

		if ( visual.m_bOverlay || visual.m_bDecal )
			projected.push_back( nObject );
		if ( !visual.m_szModel.empty() )
		{
			vt::map::PropKey_t key{ visual.m_szModel, visual.m_nSkin, visual.m_nBody, visual.m_szSequence };
			std::ranges::transform( key.m_szModel, key.m_szModel.begin(), []( unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );
			if ( const auto found = m_Placing.m_Models.find( key ); found != m_Placing.m_Models.end() && found->second.m_pModel )
			{
				auto angles = visual.m_Angles;
				angles[ 0 ] = visual.m_bInvertPitch ? -angles[ 0 ] : angles[ 0 ];
				const vt::map::PropPlacement_t placement{ nObject, 0, vt::map::Transform_t::FromAngles( visual.m_Origin, angles, visual.m_flModelScale ) };
				vt::map::AppendPlaced( mesh, vt::map::BuildPropMesh( std::span{ &found->second, 1 }, std::span{ &placement, 1 } ), vt::map::Transform_t{}, std::nullopt );
			}
		}
		if ( CPreferences::Instance().GetMapPreferences().m_bSprites )
			if ( const auto found = m_Placing.m_SpritePlacements.find( nObject ); found != m_Placing.m_SpritePlacements.end() )
			{
				auto sprites = found->second;
				for ( auto &sprite : sprites )
					sprite.m_Origin = visual.m_Origin;
				vt::map::AppendPlaced( mesh, vt::map::BuildSpriteMesh( sprites, right, up, true ), vt::map::Transform_t{}, std::nullopt );
			}
	}
	if ( !projected.empty() )
	{
		std::vector<vt::map::OverlayMaterial_t> materials;
		for ( const auto &szName : vt::map::OverlayMaterialNames( scene ) )
		{
			const auto found = m_Placing.m_OverlayPlaces.find( szName );
			const auto nPlace = found == m_Placing.m_OverlayPlaces.end() ? m_nEntityMaterial : found->second;
			materials.push_back( { nPlace, nPlace < m_Placing.m_Sizes.size() ? m_Placing.m_Sizes[ nPlace ] : std::array<int, 2>{ 128, 128 }, nPlace < m_Placing.m_DecalScales.size() ? m_Placing.m_DecalScales[ nPlace ] : 1.0 } );
		}
		for ( const auto &[ nObject, part ] : vt::map::BuildOverlayMeshes( scene, materials, projected ) )
			vt::map::AppendPlaced( mesh, part, vt::map::Transform_t{}, std::nullopt );
	}
	return mesh;
}

//-----------------------------------------------------------------------------
// Purpose: After edits: the sprites and props placed again on a thread of their own, reading only
//          models and materials not read before. One at a time; the newest scene asked for goes
//          next.
//-----------------------------------------------------------------------------
void CMapResources::Refresh( std::shared_ptr<const vt::map::CScene> pScene, std::vector<std::uint32_t> changed )
{
	if ( !pScene || !m_Game )
	{
		return;
	}
	if ( !m_bFinished || m_bRefreshing )
	{
		if ( !m_pRefreshNext )
			m_RefreshChanged = std::move( changed );
		else if ( changed.empty() || m_RefreshChanged.empty() )
			m_RefreshChanged.clear();
		else
		{
			m_RefreshChanged.insert( m_RefreshChanged.end(), changed.begin(), changed.end() );
			std::ranges::sort( m_RefreshChanged );
			m_RefreshChanged.erase( std::unique( m_RefreshChanged.begin(), m_RefreshChanged.end() ), m_RefreshChanged.end() );
		}
		m_pRefreshNext = std::move( pScene );
		return;
	}
	// A class change can replace a prop or sprite with an overlay, so old placements count too.
	const bool bPlaceEntities = changed.empty() || std::ranges::any_of( changed, [ & ]( std::uint32_t nObject ) {
		if ( std::ranges::find( m_PropObjects, nObject ) != m_PropObjects.end() ||
			( m_pSprites && std::ranges::any_of( *m_pSprites, [ & ]( const auto &sprite ) { return sprite.m_nObject == nObject; } ) ) )
			return true;
		if ( nObject >= pScene->GetObjectCount() || pScene->IsSolidObject( nObject ) )
			return false;
		const auto &visual = pScene->m_Entities[ pScene->GetIndex( nObject ) ];
		return ( !visual.m_bOverlay && !visual.m_bDecal ) || !visual.m_szModel.empty() || !visual.m_szSprite.empty();
	} );
	m_bRefreshing = true;
	const int nGeneration = m_nGeneration;
	StartExtra( [ this, pScene = std::move( pScene ), changed = std::move( changed ), bPlaceEntities, placing = m_Placing, game = *m_Game, nMaxSize = m_nMaxSize, bDecoded = m_bDecoded, nGeneration ]() mutable {
		const auto post = [ this, nGeneration ]( auto pfnCall ) {
			QMetaObject::invokeMethod(
				this, [ this, nGeneration, pfnCall = std::move( pfnCall ) ]() mutable {
					if ( nGeneration == m_nGeneration )
					{
						pfnCall();
					}
				},
				Qt::QueuedConnection );
		};
		// The game is mounted only when something has to be read.
		std::unique_ptr<vt::vfs::CFileSystem> pFileSystem;
		auto fileSystem = [ & ]() -> vt::vfs::CFileSystem & {
			if ( !pFileSystem )
			{
				pFileSystem = std::make_unique<vt::vfs::CFileSystem>();
				MountForMap( *pFileSystem, game );
			}
			return *pFileSystem;
		};
		const vt::material::Reader_t read = [ & ]( std::string_view szPath ) { return fileSystem().Read( szPath ); };
		auto readMaterials = [ & ]( const std::vector<std::pair<std::uint32_t, std::string>> &todo, MaterialUse_t nUse ) {
			std::vector<Loaded_t> batch = ReadMaterials( todo, nUse, read, nMaxSize, bDecoded, placing.m_Additive, placing.m_SpriteRates );
			placing.m_DecalScales.resize( placing.m_nNext, 1.0 );
			for ( const Loaded_t &loaded : batch )
			{
				if ( loaded.m_nMaterial < placing.m_Upright.size() )
					placing.m_Upright[ loaded.m_nMaterial ] = loaded.m_Info.m_bSpriteUpright;
				placing.m_DecalScales[ loaded.m_nMaterial ] = loaded.m_Info.m_flDecalScale;
				if ( loaded.m_pBase && loaded.m_nMaterial < placing.m_Sizes.size() )
				{
					placing.m_Sizes[ loaded.m_nMaterial ] = { loaded.m_pBase->m_nWidth, loaded.m_pBase->m_nHeight };
					placing.m_Drawable[ loaded.m_nMaterial ] = !loaded.m_bMissing;
				}
			}
			post( [ this, nMore = static_cast<int>( todo.size() ), batch = std::move( batch ) ]() mutable {
				m_nTotal += nMore;
				Take( std::move( batch ) );
			} );
		};
		if ( bPlaceEntities )
			PlaceEntities( *pScene, placing, readMaterials, read, post, changed );
		PlaceOverlays( *pScene, placing, readMaterials, post, changed );
		post( [ this, placing = std::move( placing ) ]() mutable {
			m_Placing = std::move( placing );
			m_bRefreshing = false;
			if ( m_pRefreshNext )
			{
				Refresh( std::exchange( m_pRefreshNext, nullptr ), std::exchange( m_RefreshChanged, {} ) );
			}
			else
				emit Arrived();
		} );
	} );
}

//-----------------------------------------------------------------------------
// Purpose: Each material's VMT and textures, the files read one by one, the textures decoded on
//          every core.
//-----------------------------------------------------------------------------
std::vector<CMapResources::Loaded_t> CMapResources::ReadMaterials( const std::vector<std::pair<std::uint32_t, std::string>> &todo, MaterialUse_t nUse, const vt::material::Reader_t &read, int nMaxSize, bool bDecoded, const std::vector<bool> &additive, const std::vector<float> &spriteRates )
{
	const bool bSprites = nUse == MaterialUse_t::MATERIAL_USE_SPRITES;
	std::vector<Loaded_t> batch( todo.size() );
	std::vector<std::optional<std::vector<std::byte>>> base( batch.size() );
	std::vector<std::optional<std::vector<std::byte>>> base2( batch.size() );
	std::vector<std::optional<std::vector<std::byte>>> details( batch.size() );
	for ( std::size_t i = 0; i < batch.size(); i++ )
	{
		Loaded_t &loaded = batch[ i ];
		const auto &[ nMaterial, szName ] = todo[ i ];
		loaded.m_nMaterial = nMaterial;
		loaded.m_bSprite = bSprites;
		loaded.m_bOverlay = nUse == MaterialUse_t::MATERIAL_USE_OVERLAYS;
		loaded.m_bAdditive = bSprites && nMaterial < additive.size() && additive[ nMaterial ];
		loaded.m_Info = vt::map::ReadMaterialInfo( szName, read );
		if ( bSprites && nMaterial < spriteRates.size() && !loaded.m_Info.m_bProxyBaseFrame )
			loaded.m_flSpriteRate = spriteRates[ nMaterial ];
		loaded.m_bNodraw = IsNodrawMaterial( szName );
		loaded.m_bTool = !loaded.m_bNodraw && IsToolMaterial( loaded.m_Info, szName );
		if ( !loaded.m_Info.m_szTexture.empty() )
		{
			base[ i ] = read( vt::material::TexturePath( loaded.m_Info.m_szTexture ) );
		}
		if ( ( loaded.m_Info.m_bBlend || loaded.m_Info.m_bRefract ) && !loaded.m_Info.m_szTexture2.empty() )
		{
			base2[ i ] = read( vt::material::TexturePath( loaded.m_Info.m_szTexture2 ) );
		}
		if ( !loaded.m_Info.m_szDetail.empty() )
		{
			details[ i ] = read( vt::material::TexturePath( loaded.m_Info.m_szDetail ) );
		}
	}
	vt::ParallelFor( batch.size(), 1, [ & ]( std::size_t nBegin, std::size_t nFinish ) {
		for ( std::size_t i = nBegin; i < nFinish; i++ )
		{
			Loaded_t &loaded = batch[ i ];
			if ( base[ i ] )
				loaded.m_pBase = ReadTextureFrames( *base[ i ], nMaxSize, bDecoded, loaded.m_Info.m_pProxies || loaded.m_flSpriteRate > 0.0f ? &loaded.m_Frames : nullptr );
			if ( base2[ i ] )
				loaded.m_pBase2 = ReadMapTexture( *base2[ i ], nMaxSize, bDecoded );
			if ( details[ i ] )
				loaded.m_pDetail = ReadTextureFrames( *details[ i ], nMaxSize, bDecoded, loaded.m_Info.m_pProxies ? &loaded.m_DetailFrames : nullptr );
			// Source draws its checker for a material, or a texture, it can't find.
			batch[ i ].m_bMissing = !batch[ i ].m_Info.m_bFound || ( !batch[ i ].m_Info.m_szTexture.empty() && !batch[ i ].m_pBase );
		}
	} );
	return batch;
}

//-----------------------------------------------------------------------------
// Purpose: On a thread of its own, with its own mount of the game: a few materials, put in their
//          places as the main reading does.
//-----------------------------------------------------------------------------
bool CMapResources::LoadMaterials( std::shared_ptr<const vt::map::CScene> pScene, const std::vector<std::uint32_t> &materials )
{
	if ( !pScene || !m_Game )
	{
		return true;
	}
	std::vector<std::pair<std::uint32_t, std::string>> todo;
	for ( const std::uint32_t n : materials )
	{
		if ( n >= m_nEntityMaterial || n >= pScene->m_Materials.size() )
		{
			return false;
		}
		todo.emplace_back( n, pScene->m_Materials[ n ] );
	}
	if ( todo.empty() )
	{
		return true;
	}
	m_nTotal += static_cast<int>( todo.size() );
	const int nGeneration = m_nGeneration;
	StartExtra( [ this, todo = std::move( todo ), game = *m_Game, nMaxSize = m_nMaxSize, bDecoded = m_bDecoded, nGeneration ] {
		vt::vfs::CFileSystem fileSystem;
		MountForMap( fileSystem, game );
		const vt::material::Reader_t read = [ &fileSystem ]( std::string_view szPath ) { return fileSystem.Read( szPath ); };
		std::vector<Loaded_t> batch = ReadMaterials( todo, MaterialUse_t::MATERIAL_USE_FACES, read, nMaxSize, bDecoded, {} );
		QMetaObject::invokeMethod(
			this, [ this, nGeneration, batch = std::move( batch ) ]() mutable {
				if ( nGeneration == m_nGeneration )
				{
					Take( std::move( batch ) );
				}
			},
			Qt::QueuedConnection );
	} );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Each animated material from the one read, with what its proxies make of it now.
//-----------------------------------------------------------------------------
bool CMapResources::Animate( float flTime )
{
	bool bChanged = false;
	for ( const Animated_t &animated : m_Animated )
	{
		if ( animated.m_nMaterial >= m_Current.size() )
			continue;
		vt::map::MaterialMotion_t motion;
		if ( animated.m_pProxies )
			motion = vt::map::MoveMaterial( *animated.m_pProxies, flTime, static_cast<int>( animated.m_Frames.size() ), static_cast<int>( animated.m_DetailFrames.size() ) );
		if ( animated.m_flSpriteRate > 0.0f && !animated.m_Frames.empty() && std::isfinite( flTime ) )
			motion.m_nFrame = static_cast<int>( std::fmod( std::floor( static_cast<double>( std::max( flTime, 0.0f ) ) * animated.m_flSpriteRate ), static_cast<double>( animated.m_Frames.size() ) ) );
		vt::map::RasterMaterial_t material = animated.m_Still;
		vt::map::ShadeMaterial_t &shade = material.m_Shade;
		if ( !animated.m_Frames.empty() )
			shade.m_pBase = animated.m_Frames[ static_cast<std::size_t>( motion.m_nFrame ) % animated.m_Frames.size() ].get();
		if ( !animated.m_DetailFrames.empty() )
			shade.m_pDetail = animated.m_DetailFrames[ static_cast<std::size_t>( motion.m_nDetailFrame ) % animated.m_DetailFrames.size() ].get();
		if ( animated.m_pProxies )
		{
			shade.m_UvTransform = motion.m_UvTransform;
			if ( shade.m_pDetail )
				shade.m_DetailTransform = motion.m_DetailTransform;
			shade.m_vecColor = motion.m_vecColor;
			shade.m_flAlpha = motion.m_flAlpha;
		}
		if ( m_Current[ animated.m_nMaterial ] != material )
		{
			m_Current[ animated.m_nMaterial ] = material;
			bChanged = true;
		}
	}
	if ( bChanged )
	{
		m_pMaterials = std::make_shared<const std::vector<vt::map::RasterMaterial_t>>( m_Current );
	}
	if ( m_pSky && m_pSky->IsMoving() )
	{
		const vt::sky::SkyTransforms_t transforms = m_pSky->TransformsAt( flTime );
		const auto same = []( const vt::sky::CUvTransform &a, const vt::sky::CUvTransform &b ) {
			return a.m_flA == b.m_flA && a.m_flB == b.m_flB && a.m_flC == b.m_flC && a.m_flD == b.m_flD && a.m_flTx == b.m_flTx && a.m_flTy == b.m_flTy;
		};
		if ( !m_pSkyTransforms || !std::ranges::equal( *m_pSkyTransforms, transforms, same ) )
		{
			m_pSkyTransforms = std::make_shared<const vt::sky::SkyTransforms_t>( transforms );
			bChanged = true;
		}
	}
	return bChanged;
}

//-----------------------------------------------------------------------------
// Purpose: A batch arrived: the materials are drawn with it from the next frame.
//-----------------------------------------------------------------------------
void CMapResources::Take( std::vector<Loaded_t> batch )
{
	bool bDetailTypes = false;
	for ( Loaded_t &loaded : batch )
	{
		if ( loaded.m_nMaterial >= m_Current.size() )
		{
			m_Current.resize( loaded.m_nMaterial + 1 );
		}
		const vt::map::MaterialInfo_t &info = loaded.m_Info;
		vt::map::RasterMaterial_t material;
		vt::map::ShadeMaterial_t &shade = material.m_Shade;
		shade.m_pBase = loaded.m_pBase.get();
		shade.m_pBase2 = loaded.m_pBase2.get();
		shade.m_bMissing = loaded.m_bMissing;
		shade.m_bBlend = info.m_bBlend && loaded.m_pBase2;
		shade.m_bAlphaTest = info.m_bAlphaTest;
		shade.m_bTranslucent = info.m_bTranslucent;
		shade.m_bAdditive = info.m_bAdditive;
		shade.m_flAlphaReference = info.m_flAlphaReference;
		shade.m_flAlpha = info.m_flAlpha;
		shade.m_vecColor = info.m_vecColor;
		shade.m_bSelfIllum = info.m_bSelfIllum;
		shade.m_vecSelfIllumTint = info.m_vecSelfIllumTint;
		shade.m_bRefract = info.m_bRefract;
		shade.m_vecRefractTint = info.m_vecRefractTint;
		shade.m_bEnvMap = info.m_bEnvMap;
		shade.m_bReflectsSky = info.m_bReflectsSky;
		shade.m_vecEnvTint = info.m_vecEnvTint;
		shade.m_pDetail = loaded.m_pDetail.get();
		shade.m_nDetailMode = info.m_nDetailMode;
		shade.m_flDetailBlend = info.m_flDetailBlend;
		shade.m_DetailScale = info.m_DetailScale;
		shade.m_DetailTransform = info.m_DetailTransform;
		material.m_bNoCull = info.m_bNoCull;
		shade.m_bSky = info.IsSky();
		shade.m_bTinted = loaded.m_bSprite;
		shade.m_bUnlit = loaded.m_bSprite;
		if ( loaded.m_bOverlay && !shade.m_bAlphaTest && !shade.m_bAdditive )
		{
			// Overlays and decals blend by their alpha, as the game draws decals.
			shade.m_bTranslucent = true;
		}
		if ( info.m_bModulate )
		{
			// Blood and grime decals (DecalModulate) multiply what they lie on, unlit: their
			// texture's grey is no change, its alpha eases them toward that.
			shade.m_bModulate = true;
			shade.m_bTranslucent = true;
			shade.m_bAdditive = false;
			shade.m_bUnlit = true;
		}
		if ( loaded.m_bSprite )
		{
			// Hammer blends sprites whatever their material says, adding them when the entity's
			// rendermode or the material's $spriterendermode says to.
			shade.m_bAdditive = loaded.m_bAdditive || info.m_bAdditive || info.m_bSpriteAdditive;
			shade.m_bTranslucent = !shade.m_bAdditive;
			shade.m_bAlphaTest = false;
		}
		material.m_bTool = loaded.m_bTool;
		material.m_bNodraw = loaded.m_bNodraw;
		std::erase_if( m_Animated, [ & ]( const Animated_t &animated ) { return animated.m_nMaterial == loaded.m_nMaterial; } );
		if ( info.m_pProxies || ( loaded.m_flSpriteRate > 0.0f && loaded.m_Frames.size() > 1 ) )
		{
			material.m_bAnimated = true;
			material.m_pFrames = !loaded.m_Frames.empty() ? static_cast<const void *>( loaded.m_Frames.front().get() ) : !loaded.m_DetailFrames.empty() ? loaded.m_DetailFrames.front().get()
																																						: nullptr;
			m_Animated.push_back( { loaded.m_nMaterial, info.m_pProxies, loaded.m_Frames, loaded.m_DetailFrames, material, loaded.m_flSpriteRate } );
			for ( std::size_t nFrame = 1; nFrame < loaded.m_Frames.size(); nFrame++ )
				m_Keep.push_back( loaded.m_Frames[ nFrame ] );
			for ( std::size_t nFrame = 1; nFrame < loaded.m_DetailFrames.size(); nFrame++ )
				m_Keep.push_back( loaded.m_DetailFrames[ nFrame ] );
		}
		m_Current[ loaded.m_nMaterial ] = material;
		if ( loaded.m_nMaterial >= m_LightCurrent.size() )
		{
			m_LightCurrent.resize( loaded.m_nMaterial + 1 );
		}
		// Refract and water have no $basetexture for vrad to read the reflectivity of (theirs is the
		// normal map): its default.
		const bool bReflectivity = loaded.m_pBase && !info.m_bRefract;
		if ( loaded.m_nMaterial >= m_DetailTypes.size() )
		{
			m_DetailTypes.resize( loaded.m_nMaterial + 1 );
		}
		if ( m_DetailTypes[ loaded.m_nMaterial ] != info.m_szDetailType )
		{
			m_DetailTypes[ loaded.m_nMaterial ] = info.m_szDetailType;
			bDetailTypes = true;
		}
		m_LightCurrent[ loaded.m_nMaterial ] = vt::map::DescribeLightMaterial( info, bReflectivity ? loaded.m_pBase->m_Reflectivity : std::array<float, 3>{}, loaded.m_pBase ? std::array<int, 2>{ loaded.m_pBase->m_nWidth, loaded.m_pBase->m_nHeight } : std::array<int, 2>{} );
		if ( loaded.m_pBase )
		{
			m_Keep.push_back( loaded.m_pBase );
		}
		if ( loaded.m_pBase2 )
		{
			m_Keep.push_back( loaded.m_pBase2 );
		}
		if ( loaded.m_pDetail )
		{
			m_Keep.push_back( loaded.m_pDetail );
		}
		m_nLoaded++;
	}
	m_pMaterials = std::make_shared<const std::vector<vt::map::RasterMaterial_t>>( m_Current );
	m_pTextures = std::make_shared<const std::vector<std::shared_ptr<vt::map::RasterTexture_t>>>( m_Keep );
	m_pLightMaterials = std::make_shared<const std::vector<vt::map::LightMaterial_t>>( m_LightCurrent );
	if ( bDetailTypes )
	{
		m_pDetailTypes = std::make_shared<const std::vector<std::string>>( m_DetailTypes );
	}
	emit Arrived();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
const vt::map::PropModel_t *CMapResources::FindPropModel( const vt::map::PropKey_t &key ) const
{
	const auto found = m_Placing.m_Models.find( key );
	return found != m_Placing.m_Models.end() && found->second.m_pModel ? &found->second : nullptr;
}
