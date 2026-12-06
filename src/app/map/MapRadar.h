//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Radar Generator (Map > Radar Generator…): a CS:S radar for the map, drawn from
//          above over a square round the map (or the selection, or the cordon) between two
//          heights: its layout (floors lighter the higher, walls, outlines) or the map itself
//          textured. Saved into the game (resource/overviews/<map>.txt and the two materials
//          and textures it names) or as a picture.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstdint>

#include <QDialog>
#include <QImage>

#include "map/Radar.h"

class CMapEditor;
class CRadarPreview;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;

// What the generator draws.
enum class RadarStyle_t
{
	RADAR_STYLE_LAYOUT,   // the floors by height (map/Radar.h)
	RADAR_STYLE_TEXTURED, // the map's own faces seen from above
};

// Which part of the map the radar covers.
enum class RadarArea_t
{
	RADAR_AREA_MAP,       // every solid drawn, the 3D skybox left out
	RADAR_AREA_SELECTION,
	RADAR_AREA_CORDON,
};

// The preview: the picture over a checkerboard, fitted at first; the wheel zooms about the
// pointer (past its own size, each pixel a square), a drag pans, a double-click fits it again.
class CRadarPreview : public QWidget
{
public:
	explicit CRadarPreview( QWidget *pParent = nullptr );

	// A new picture keeps the zoom and place, so a change can be compared where it is looked at.
	void SetImage( const QImage &image );
	[[nodiscard]] const QImage &GetImage() const { return m_Image; }
	// Screen pixels per picture pixel; 0 while fitted.
	[[nodiscard]] double GetZoom() const { return m_flZoom; }
	void Fit();
	void ZoomAt( QPointF at, double flFactor );

protected:
	void paintEvent( QPaintEvent *pEvent ) override;
	void wheelEvent( QWheelEvent *pEvent ) override;
	void mousePressEvent( QMouseEvent *pEvent ) override;
	void mouseMoveEvent( QMouseEvent *pEvent ) override;
	void mouseReleaseEvent( QMouseEvent *pEvent ) override;
	void mouseDoubleClickEvent( QMouseEvent *pEvent ) override;

private:
	[[nodiscard]] double Scale() const;
	[[nodiscard]] QPointF Origin() const;

	QImage m_Image;
	double m_flZoom = 0.0;  // 0: fitted
	QPointF m_Centre;       // the picture's point (in its pixels) at the widget's middle
	QPointF m_DragFrom;
	QPointF m_CentreFrom;
};

class CMapRadarDialog : public QDialog
{
	Q_OBJECT

public:
	explicit CMapRadarDialog( CMapEditor &editor, QWidget *pParent = nullptr );

	// The radar at nSize pixels a side, as the choices stand.
	[[nodiscard]] QImage Render( int nSize ) const;
	// Where the radar lies in the world at nSize pixels (pos_x, pos_y, scale).
	[[nodiscard]] vt::map::RadarPlace_t GetPlace( int nSize ) const;
	// The map's name, as the game knows it: the file's, without its extension.
	[[nodiscard]] QString GetMapName() const;
	// Writes resource/overviews/<map>.txt and materials/overviews/<map>(_radar).vmt/.vtf under
	// szFolder (a game folder: ".../cstrike"). An error, or empty.
	[[nodiscard]] QString SaveInto( const QString &szFolder ) const;

	// The heights from the 2D views' cut (its Z), when it is on.
	void TakeCutHeights();
	// The area's own lowest and highest points.
	void FitHeights();

	// For tests: the choices.
	[[nodiscard]] QComboBox *GetStyleBox() const { return m_pStyle; }
	[[nodiscard]] QComboBox *GetAreaBox() const { return m_pArea; }
	[[nodiscard]] QSpinBox *GetLowBox() const { return m_pLow; }
	[[nodiscard]] QSpinBox *GetHighBox() const { return m_pHigh; }
	[[nodiscard]] QCheckBox *GetToolTexturesBox() const { return m_pToolTextures; }
	[[nodiscard]] CRadarPreview *GetPreview() const { return m_pPreview; }

protected:
	void showEvent( QShowEvent *pEvent ) override;

private:
	[[nodiscard]] vt::map::Box_t Area() const;
	[[nodiscard]] int Size() const;
	void Changed();
	void UpdatePreview();
	void PickColor( std::array<std::uint8_t, 3> &color, QPushButton *pButton );
	void SaveToGame();
	void SaveImage();

	CMapEditor &m_Editor;
	vt::map::RadarLook_t m_Look;
	QComboBox *m_pStyle = nullptr;
	QComboBox *m_pArea = nullptr;
	QComboBox *m_pSize = nullptr;
	QSpinBox *m_pMargin = nullptr;
	QSpinBox *m_pLow = nullptr;
	QSpinBox *m_pHigh = nullptr;
	QCheckBox *m_pOutlines = nullptr;
	QCheckBox *m_pToolTextures = nullptr;
	QPushButton *m_pLowColor = nullptr;
	QPushButton *m_pHighColor = nullptr;
	CRadarPreview *m_pPreview = nullptr;
	QLabel *m_pPlace = nullptr;
	QTimer *m_pTimer = nullptr;
};
