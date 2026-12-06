//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The 2D Cut panel: for each axis a switch and the two values the 2D views keep
//          between (MapViewCut_t), so one storey or one part of a map can be worked on in
//          the wireframe without the rest drawn over it; the cut fitted to the selection,
//          and moved a storey up or down. The 2D views have handles on its lines to drag.
//
//===========================================================================//
#pragma once

#include <array>

#include <QWidget>

class CMapEditor;
class QCheckBox;
class QSpinBox;

class CMapCutPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CMapCutPanel( CMapEditor &editor, QWidget *pParent = nullptr );

	// The values from the map's bounds when no axis is on (a map loaded, or another one).
	void FitMap();
	// The axes on (z when none is) fitted to the selection's bounds; and turned on.
	void FitSelection();
	// The z values moved by their own distance apart: a storey down (-1) or up (1).
	void Step( int nDirection );
	// Every axis off: the 2D views draw everything again.
	void Clear();
	// The switches and values from the editor's cut (a handle dragged in a 2D view).
	void Refresh();

protected:
	void showEvent( QShowEvent *pEvent ) override;

private:
	void Apply();
	void SetValues( std::size_t nAxis, double flMin, double flMax );

	struct Row_t
	{
		QCheckBox *m_pOn = nullptr;
		QSpinBox *m_pFrom = nullptr;
		QSpinBox *m_pTo = nullptr;
	};

	CMapEditor &m_Editor;
	std::array<Row_t, 3> m_Rows;
	bool m_bFilling = false;
};
