//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Which frames of an animation (an animated GIF or PNG, a video) go into a texture:
//          a stretch of it, every so many frames or a steady rate, backwards, and there and
//          back. The game plays a texture's frames at one rate (the
//          material's AnimatedTexture proxy), so frames shown for different times are
//          evened out by picking them by time.
//
//===========================================================================//
#pragma once

#include <span>
#include <vector>

namespace vt::texture
{

struct FramePick_t
{
	int m_nFirst = 0;           // the first frame kept
	int m_nLast = -1;           // the last frame kept; -1: the animation's last
	int m_nStep = 1;            // one frame in this many, when there is no rate
	float m_flRate = 0.0f;      // above 0: frames picked by time, this many a second
	bool m_bReverse = false;    // played backwards
	bool m_bPingPong = false;   // then back again, the ends not twice
};

struct PickedFrames_t
{
	std::vector<int> m_Frames; // the animation's frames, in the order the texture holds them
	float m_flRate = 0.0f;     // frames a second to play them at to keep the animation's speed
};

// How long the animation runs, in milliseconds.
[[nodiscard]] int AnimationLength( std::span<const int> delays );
// Its frames a second, on average.
[[nodiscard]] float AnimationRate( std::span<const int> delays );
// Whether its frames show for different times (some by much more than a millisecond).
[[nodiscard]] bool DelaysVary( std::span<const int> delays );
// The frames a pick keeps, from an animation whose frames show for delays (milliseconds each).
[[nodiscard]] PickedFrames_t PickFrames( std::span<const int> delays, const FramePick_t &pick );

} // namespace vt::texture
