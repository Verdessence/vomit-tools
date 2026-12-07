//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Terrain Generator panel: a kind of ground (hills, mountains, a ravine, mesas,
//          a cave), its numbers and the box it fills, the ground drawn from above as the
//          numbers change; Create makes it as displacements (map/Terrain.h).
//
//===========================================================================//
#pragma once

#include <array>

#include <QImage>
#include <QWidget>

#include "map/Terrain.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;

// The ground from above, lit from the top left, dark low and light high.
class CTerrainPreview : public QWidget
{
	Q_OBJECT

public:
	explicit CTerrainPreview( QWidget *pParent = nullptr );
	void SetTerrain( const vt::map::TerrainParams_t &params, const vt::map::Box_t &box );
	[[nodiscard]] const QImage &GetImage() const { return m_Image; }

protected:
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	QImage m_Image;
};

class CMapTerrainPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CMapTerrainPanel( QWidget *pParent = nullptr );

	[[nodiscard]] vt::map::Box_t GetBox() const;
	void SetBox( const vt::map::Box_t &box );
	[[nodiscard]] vt::map::TerrainParams_t GetParams() const;
	[[nodiscard]] CTerrainPreview *GetPreview() const { return m_pPreview; }

signals:
	// Create was pressed, with numbers that make displacements.
	void CreateRequested();

protected:
	void showEvent( QShowEvent *pEvent ) override;
	void keyPressEvent( QKeyEvent *pEvent ) override;

private:
	void Update();

	static constexpr int NUMBER_WIDTH = 64;

	QComboBox *m_pKind = nullptr;
	QComboBox *m_pEdge = nullptr;
	std::array<QDoubleSpinBox *, 3> m_Mins{};
	std::array<QDoubleSpinBox *, 3> m_Maxs{};
	QSpinBox *m_pSeed = nullptr;
	QDoubleSpinBox *m_pTileSize = nullptr;
	QComboBox *m_pPower = nullptr;
	QDoubleSpinBox *m_pFeatureSize = nullptr;
	QSpinBox *m_pOctaves = nullptr;
	QDoubleSpinBox *m_pRoughness = nullptr;
	QDoubleSpinBox *m_pWidth = nullptr;
	QSpinBox *m_pTerraces = nullptr;
	QCheckBox *m_pSlopeAlpha = nullptr;
	CTerrainPreview *m_pPreview = nullptr;
	QLabel *m_pSummary = nullptr;
	QPushButton *m_pOk = nullptr;
};
