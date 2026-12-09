//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Height Map Converter (Tools > Height Map Converter…; Verd 2026-12-09: "height map
//          converter", displacements to a picture and a format converter): its source is a
//          height map file or the map's displacements (the selected ones, or all), seen from
//          above, and what it writes is that source resized, stretched to the whole range,
//          inverted or flipped, in any format the core writes (PNG, PGM, TGA, BMP, JPEG, .r16,
//          .raw; 16 bits a sample where the format keeps them).
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <QDialog>

#include "map/TerrainImage.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace vt::map
{
class CScene;
}

class CHeightmapDialog : public QDialog
{
	Q_OBJECT

public:
	// Where the heights come from.
	enum class Source_t
	{
		SOURCE_FILE,
		SOURCE_SELECTION, // the selected solids' displacements
		SOURCE_MAP,       // every displacement in the map
	};

	// pScene (the map as it was when the window opened) may be null: then only files are a
	// source. selection is the map's selected objects.
	CHeightmapDialog( std::shared_ptr<const vt::map::CScene> pScene, std::vector<std::uint32_t> selection, QWidget *pParent = nullptr );

	void SetSource( Source_t nSource );
	void SetInputFile( const QString &szPath );
	// The heights as they will be written, after the conversion; empty when the source gives
	// none (a file that doesn't read, a map without displacements).
	[[nodiscard]] const std::optional<vt::map::Heightmap_t> &GetResult() const { return m_Result; }
	// Writes the result as the path's extension says; false, with the reason shown, when it
	// can't.
	bool SaveTo( const QString &szPath );

private:
	void UpdateSourceRows();
	void ReadSource();
	void Convert();
	void BrowseInput();
	void AskSave();

	std::shared_ptr<const vt::map::CScene> m_pScene;
	std::vector<std::uint32_t> m_Selection;
	std::optional<vt::map::Heightmap_t> m_Source;
	QString m_szSourceInfo;
	QString m_szSourceName; // the default name a save offers
	std::optional<vt::map::Heightmap_t> m_Result;

	QFormLayout *m_pForm = nullptr;
	QComboBox *m_pSource = nullptr;
	QLineEdit *m_pInput = nullptr;
	QPushButton *m_pBrowse = nullptr;
	QWidget *m_pInputRow = nullptr;
	QSpinBox *m_pLongSide = nullptr;
	QLabel *m_pLongSideLabel = nullptr;
	QSpinBox *m_pWidth = nullptr;
	QSpinBox *m_pHeight = nullptr;
	QCheckBox *m_pNormalise = nullptr;
	QCheckBox *m_pInvert = nullptr;
	QCheckBox *m_pFlipX = nullptr;
	QCheckBox *m_pFlipY = nullptr;
	QComboBox *m_pBits = nullptr;
	QLabel *m_pPreview = nullptr;
	QLabel *m_pInfo = nullptr;
	QLabel *m_pStatus = nullptr;
	QPushButton *m_pSave = nullptr;
};
