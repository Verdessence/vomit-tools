//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: KeyValues1 text, with parse diagnostics and a lossless round-trip check.
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <span>

#include <QString>
#include <QWidget>

#include "material/Material.h"

class CSoundPlayer;
namespace vt::vfs
{
class CPackage;
}

// Read-only inspectors for files picked in the VFS browser. Editors replace these per format later.

class CKeyValuesView : public QWidget
{
	Q_OBJECT

public:
	CKeyValuesView( const QString &szPath, std::span<const std::byte> bytes, QWidget *pParent = nullptr );
};

// Any text file: its lines (a script's coloured as the script editor colours it), with its
// line count, size and encoding over them. A big one shows its start only.
class CTextFileView : public QWidget
{
	Q_OBJECT

public:
	CTextFileView( const QString &szPath, std::span<const std::byte> bytes, QWidget *pParent = nullptr );
};

// Whether bytes read as text: no NUL bytes and almost nothing but printable characters in
// their start (UTF-8, UTF-16 with its byte order mark, or an 8-bit code page).
[[nodiscard]] bool LooksLikeText( std::span<const std::byte> bytes );

// DMX / PCF element graph, plus its keyvalues2 text form.
class CDmxView : public QWidget
{
	Q_OBJECT

public:
	CDmxView( const QString &szPath, std::span<const std::byte> bytes, QWidget *pParent = nullptr );
};

// WAV/MP3: format, a waveform with the loop point, and playback when a player is given.
class CAudioView : public QWidget
{
	Q_OBJECT

public:
	CAudioView( const QString &szPath, const QString &szSource, std::span<const std::byte> bytes, CSoundPlayer *pPlayer, QWidget *pParent = nullptr );
};

// VTFs and image files: the picture, fitted to the view over a checkerboard where it's
// transparent, and its size and format.
class CImageView : public QWidget
{
	Q_OBJECT

public:
	CImageView( const QString &szPath, const QString &szSource, std::span<const std::byte> bytes, QWidget *pParent = nullptr );
};

// Anything without a dedicated view.
class CFileInfoView : public QWidget
{
	Q_OBJECT

public:
	CFileInfoView( const QString &szPath, const QString &szSource, std::size_t nSize, QWidget *pParent = nullptr );
};

// An archive's files (a map's packed files) as a folder tree with their sizes, read from the
// directory alone; activating a file asks for it by its path in the archive.
class CPackageTreeView : public QWidget
{
	Q_OBJECT

public:
	CPackageTreeView( const QString &szName, const vt::vfs::CPackage &package, QWidget *pParent = nullptr );

signals:
	void FileActivated( const QString &szPath );
};

// Picks the view for a path, by extension. player may be null; pfnRead reads the files a material
// names (it may be empty).
[[nodiscard]] QWidget *CreateFileView( const QString &szPath, const QString &szSource, std::span<const std::byte> bytes, CSoundPlayer *pPlayer = nullptr, QWidget *pParent = nullptr, const vt::material::Reader_t &pfnRead = {} );
