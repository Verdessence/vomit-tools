//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Map radars (CS:S's overviews): where the picture lies in the world, as
//          resource/overviews/<map>.txt gives it (the top-left corner and the units a pixel
//          covers), a layout drawn from the map's floors seen from above (lighter the higher,
//          solids cut at the top height, an outline where the floor drops more than a step),
//          and the overview and material files the game reads.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "map/Geometry.h"
#include "texture/Image.h"

namespace vt::map
{

class CScene;

// The picture's top-left corner in the world (pos_x, pos_y) and the units one of its pixels
// covers (scale). Right in the picture is +x, down is -y.
struct RadarPlace_t
{
	double m_flPosX = 0.0;
	double m_flPosY = 0.0;
	double m_flScale = 1.0;
};

// A square nSize pixels a side round the area's x and y, flMargin units wider on each side.
[[nodiscard]] RadarPlace_t PlaceRadar( const Box_t &area, int nSize, double flMargin );

// What a radar covers unless told otherwise: every shown solid with a face that isn't a tool
// texture (so not the skybox's walls, clips or triggers), the 3D skybox's room left out.
[[nodiscard]] Box_t RadarArea( const CScene &scene, const std::function<bool( std::uint32_t )> &pfnShown );

// The floors under the top height, a value per pixel (row by row from the top).
struct RadarHeights_t
{
	int m_nSize = 0;
	std::vector<float> m_Heights;      // the highest floor at the pixel, NaN for none
	std::vector<std::uint8_t> m_Walls; // 1: inside a solid at the top height
	float m_flLowest = 0.0f;           // of the floors found
	float m_flHighest = 0.0f;
};

// Floors are the faces facing up (displacements' triangles too), of shown solids, not tool
// textures unless bToolTextures, between flLow and flHigh; what crosses flHigh is cut there,
// its inside a wall.
[[nodiscard]] RadarHeights_t RadarHeights( const CScene &scene, const RadarPlace_t &place, int nSize, double flLow, double flHigh, const std::function<bool( std::uint32_t )> &pfnShown, bool bToolTextures = false );

struct RadarLook_t
{
	std::array<std::uint8_t, 3> m_Low{ 58, 62, 68 };     // the lowest floor
	std::array<std::uint8_t, 3> m_High{ 226, 224, 214 }; // the highest
	std::array<std::uint8_t, 3> m_Wall{ 24, 24, 26 };
	std::array<std::uint8_t, 3> m_Outline{ 12, 12, 14 };
	bool m_bOutlines = true;
	double m_flStep = 18.0; // a floor more than this above the one beside it gets an outline (a player's step)
};

// The layout: floors shaded from m_Low to m_High by height, walls, outlines; nothing see-through.
[[nodiscard]] texture::CImage DrawRadarLayout( const RadarHeights_t &heights, const RadarLook_t &look );
// The walls cut at the top height, and the outlines when look has them, over a picture as big
// (a textured view from above, which would show what lies under a solid it cuts).
void DrawRadarOutlines( texture::CImage &image, const RadarHeights_t &heights, const RadarLook_t &look );

// resource/overviews/<map>.txt for the picture at place.
[[nodiscard]] std::string RadarOverviewText( std::string_view szMap, const RadarPlace_t &place );
// materials/overviews/<szTexture>.vmt: the picture as the HUD's radar and the spectators'
// overview draw it (CS:S keeps both: <map> and <map>_radar).
[[nodiscard]] std::string RadarMaterialText( std::string_view szTexture );

} // namespace vt::map
