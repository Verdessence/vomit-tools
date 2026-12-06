//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The header over a section that folds (Face Edit, the Building Generator, Object
//          Properties' groups): a full-width bar that is ticked while the section is open, its
//          arrow and title from the left edge as Blender's panels have them.
//
//===========================================================================//
#pragma once

#include <QToolButton>

class CFoldHeader : public QToolButton
{
public:
	explicit CFoldHeader( const QString &szText, QWidget *pParent = nullptr );
	[[nodiscard]] QSize sizeHint() const override;

protected:
	void paintEvent( QPaintEvent *pEvent ) override;
};
