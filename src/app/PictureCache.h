//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Lossless JPEG XL pictures shared by the material and model caches.
//
//===========================================================================//
#pragma once

#include <QImage>
#include <QRectF>
#include <QSize>

// A picture file or resource: JPEG XL through libjxl (always built in), SVG through Qt SVG at
// size (empty: its own size; viewBox: the part of the drawing to show, empty: all of it),
// anything else through Qt.
[[nodiscard]] QImage ReadPicture( const QString &szPath, QSize size = {}, QRectF viewBox = {} );
[[nodiscard]] QImage ReadCachedPicture( const QString &szStem, QSize *pSourceSize = nullptr );
[[nodiscard]] bool WriteCachedPicture( const QString &szStem, const QImage &picture, QSize sourceSize = {} );
