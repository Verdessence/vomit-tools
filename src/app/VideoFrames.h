//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Videos as texture frames, through FFmpeg's programs (ffprobe and ffmpeg) when
//          they are installed: what a video holds, one frame for a look, and a stretch of it
//          decoded at a rate and size of our choosing.
//
//===========================================================================//
#pragma once

#include <optional>
#include <vector>

#include <QImage>
#include <QString>
#include <QStringList>

#include "texture/Image.h"

struct VideoInfo_t
{
	int m_nWidth = 0;
	int m_nHeight = 0;
	double m_flRate = 0.0;    // frames a second
	double m_flSeconds = 0.0; // how long it runs
	int m_nFrames = 0;        // about how many frames that is
};

// Whether ffmpeg and ffprobe can be found (VOMIT_TOOLS_FFMPEG names a folder holding them).
[[nodiscard]] bool HasVideoDecoder();
// The video file patterns offered ("*.mp4"...), none without a decoder.
[[nodiscard]] QStringList VideoPatterns();
// Whether a file is taken for a video, by its name.
[[nodiscard]] bool IsVideoFile( const QString &szPath );
// What a video holds; nothing, with the reason, when it can't be read.
[[nodiscard]] std::optional<VideoInfo_t> ProbeVideo( const QString &szPath, QString *pError );
// The frame showing at a time, its longer side at most nMaxSide.
[[nodiscard]] QImage VideoFrameAt( const QString &szPath, double flSeconds, int nMaxSide );
// The frames from flStart for flLength seconds at flRate a second, scaled to nWidth × nHeight;
// at most nMaxFrames. Empty, with the reason, on failure.
[[nodiscard]] std::vector<vt::texture::CImage> DecodeVideo( const QString &szPath, double flStart, double flLength, double flRate, int nWidth, int nHeight, int nMaxFrames, QString *pError );
