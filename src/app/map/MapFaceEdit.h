//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Hammer's Face Edit sheet, shown in the side panel while the Texture Application
//          tool is on: the selected faces' texture scale, shift, rotation and lightmap scale
//          (typed, and applied as typed), Justify, Align, the current texture with Browse and
//          Apply, smoothing groups, and the Mode a click in 3D works in. Its Displacement tab, as Hammer's:
//          Create, Destroy, Sew, Subdivide, Noise, Invert Alpha, the power and elevation, and
//          the paint brush the 3D views paint geometry or alpha with.
//
//===========================================================================//
#pragma once

#include <array>
#include <optional>

#include <QWidget>

#include "map/DispEdit.h"
#include "map/Faces.h"

class CMapEditor;
class CMaterialPictureLoader;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QDialog;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;
class QTabWidget;

// What a left click (or drag) on a displacement does while the Displacement tab paints.
enum class DispPaintMode_t
{
	DISP_PAINT_NONE, // the texture tool's own click
	DISP_PAINT_GEOMETRY,
	DISP_PAINT_ALPHA,
	DISP_PAINT_SCULPT,
};

// What a left click on a face does (Hammer's Mode).
enum class FaceEditMode_t
{
	FACE_EDIT_MODE_LIFT_SELECT, // the face's texture and values into the sheet, and the face selected
	FACE_EDIT_MODE_LIFT,
	FACE_EDIT_MODE_SELECT,
	FACE_EDIT_MODE_APPLY,        // the current texture onto the face
	FACE_EDIT_MODE_APPLY_VALUES, // and the sheet's values with it
};

// An editable cross-section for Sculpt's Carve brush. Horizontal position spans the brush;
// vertical position is a signed fraction of the sculpt offset.
class CMapSculptProfile : public QWidget
{
	Q_OBJECT
public:
	explicit CMapSculptProfile( QWidget *pParent = nullptr );
	[[nodiscard]] const std::array<double, 9> &GetProfile() const { return m_Profile; }
signals:
	void Changed();

protected:
	void paintEvent( QPaintEvent *pEvent ) override;
	void mousePressEvent( QMouseEvent *pEvent ) override;
	void mouseMoveEvent( QMouseEvent *pEvent ) override;

private:
	void Drag( QPointF at );
	std::array<double, 9> m_Profile{ 0, 0.25, 0.5, 0.75, 1, 0.75, 0.5, 0.25, 0 };
};

class CMapFaceEdit : public QWidget
{
	Q_OBJECT

public:
	explicit CMapFaceEdit( CMapEditor &editor, QWidget *pParent = nullptr );

	// The sheet from the selected faces (a field blank where they differ).
	void Refresh();
	[[nodiscard]] FaceEditMode_t GetMode() const;
	// Mode and Apply, for the Texture panel to hold (the sheet doesn't show them itself).
	[[nodiscard]] QWidget *GetModeRow() const { return m_pModeRow; }
	// The sheet's values from a face (Lift), and onto one (Apply with values).
	void LiftFrom( const vt::map::Side_t &side );
	void ApplyValuesTo( vt::map::Side_t &side ) const;
	// The sheet's scale alone (the lifted face's), where it has one.
	void ApplyScaleTo( vt::map::Side_t &side ) const;
	void Justify( vt::map::Justify_t nHow );

	// The Displacement tab's brush: what painting does, the brush without its centre (the view
	// puts it where the mouse is), whether its axis is the face's normal (else the brush's axis
	// is a world axis), and its radius ([ and ] in the 3D views).
	[[nodiscard]] DispPaintMode_t GetDispPaintMode() const;
	void SetDispPaintMode( DispPaintMode_t nMode );
	[[nodiscard]] vt::map::DispBrush_t GetBrush() const;
	[[nodiscard]] bool IsSelectedOnly() const;
	[[nodiscard]] bool IsCollapsibleShown() const;
	[[nodiscard]] vt::map::SculptBrush_t GetSculptBrush() const;
	[[nodiscard]] int GetSculptDirection() const;
	[[nodiscard]] bool IsBrushAlongFaceNormal() const;
	[[nodiscard]] double GetBrushRadius() const;
	void SetBrushRadius( double flRadius );
	[[nodiscard]] int GetDispPower() const;
	void ShowTab( int nTab );
	[[nodiscard]] bool IsDisplacementTabVisible() const;
	// Alt+right-click on a face: its normal is the brush's axis for every displacement.
	void SetPaintNormal( const vt::map::Point_t &normal );
	[[nodiscard]] bool IsAutosew() const;
	// The Masks: the selected displacements drawn without their grid, or without their shading.
	[[nodiscard]] bool IsGridMasked() const;
	[[nodiscard]] bool IsSelectMasked() const;

signals:
	// What a click in 3D does changed, or how selected displacements show: the views redraw.
	void PaintModeChanged();

protected:
	void showEvent( QShowEvent *pEvent ) override;
	void hideEvent( QHideEvent *pEvent ) override;

private:
	void BuildDisplacementTab( QWidget *pPage );
	void ShowSmoothingGroups();
	void RefreshSmoothingGroups();
	void ToggleSmoothingGroup( int nGroup );
	void ShowMaterial( const QString &szName );
	// A field typed: the selected faces take it.
	void FieldChanged( const QString &szName, const std::function<void( vt::map::Side_t & )> &pfnSet );
	void Align( bool bWorld );

	CMapEditor &m_Editor;
	bool m_bFilling = false;
	QDialog *m_pSmoothingGroups = nullptr;
	std::array<QCheckBox *, 24> m_SmoothingGroups{};
	QDoubleSpinBox *m_pScaleX = nullptr;
	QDoubleSpinBox *m_pScaleY = nullptr;
	QDoubleSpinBox *m_pShiftX = nullptr;
	QDoubleSpinBox *m_pShiftY = nullptr;
	QDoubleSpinBox *m_pRotation = nullptr;
	QSpinBox *m_pLightmap = nullptr;
	std::array<QLineEdit *, 6> m_AxisEdits{}; // U's X Y Z, then V's
	QCheckBox *m_pTreatAsOne = nullptr;
	QRadioButton *m_pAlignWorld = nullptr;
	QRadioButton *m_pAlignFace = nullptr;
	QLineEdit *m_pTexture = nullptr;
	QLabel *m_pTexturePicture = nullptr;
	QLabel *m_pTextureSize = nullptr;
	CMaterialPictureLoader *m_pPictureLoader = nullptr;
	QString m_szPictureName;
	QString m_szPictureGame;
	QComboBox *m_pMode = nullptr;
	QWidget *m_pModeRow = nullptr;
	QTabWidget *m_pTabs = nullptr;
	QSpinBox *m_pPower = nullptr;
	QDoubleSpinBox *m_pElevation = nullptr;
	QButtonGroup *m_pPaintModes = nullptr;
	QComboBox *m_pEffect = nullptr;
	QComboBox *m_pAxis = nullptr;
	QDoubleSpinBox *m_pRadius = nullptr;
	QDoubleSpinBox *m_pAmount = nullptr;     // Paint Geometry's Distance
	QDoubleSpinBox *m_pAlphaValue = nullptr; // Paint Alpha's Value
	QLabel *m_pAmountLabel = nullptr;
	QCheckBox *m_pSpatial = nullptr;
	QSpinBox *m_pVertexRadius = nullptr;
	QCheckBox *m_pCollapsible = nullptr;
	QComboBox *m_pSculptKind = nullptr;
	QComboBox *m_pSculptOffset = nullptr;
	QComboBox *m_pSculptBounds = nullptr;
	QComboBox *m_pSculptDirection = nullptr;
	QDoubleSpinBox *m_pSculptDistance = nullptr;
	QDoubleSpinBox *m_pSculptPercent = nullptr;
	QDoubleSpinBox *m_pSculptSmoothing = nullptr;
	QDoubleSpinBox *m_pFalloffPosition = nullptr;
	QDoubleSpinBox *m_pFalloffFinal = nullptr;
	CMapSculptProfile *m_pProfile = nullptr;
	QCheckBox *m_pSoftEdge = nullptr;
	QCheckBox *m_pSelectedOnly = nullptr;
	QCheckBox *m_pAutosew = nullptr;
	std::optional<vt::map::Point_t> m_PaintNormal;
	QDoubleSpinBox *m_pNoiseMin = nullptr;
	QDoubleSpinBox *m_pNoiseMax = nullptr;
	QDoubleSpinBox *m_pScale = nullptr;
	QCheckBox *m_pNoPhysics = nullptr;
	QCheckBox *m_pNoHull = nullptr;
	QCheckBox *m_pNoRay = nullptr;
	QCheckBox *m_pGridMask = nullptr;
	QCheckBox *m_pSelectMask = nullptr;
};
