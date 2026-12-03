//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Fields two to a row, each with its name over it, for the side's narrow panels
//          (New Objects, the building generator): a form's rows take one line each and
//          leave the right of the panel empty.
//
//===========================================================================//
#pragma once

#include <QGridLayout>
#include <QString>

class QLabel;
class QLayout;
class QWidget;

class CFieldGrid : public QGridLayout
{
public:
	explicit CFieldGrid( QWidget *pParent = nullptr );

	// A field in the next free half of a row: its name over it (none: the name's room kept
	// empty, so a button lines up with the fields beside it).
	QWidget *AddField( const QString &szName, QWidget *pField );
	QWidget *AddField( const QString &szName, QLayout *pField );
	// A field across the whole row, on a row of its own.
	QWidget *AddWide( const QString &szName, QWidget *pField );
	QWidget *AddWide( QWidget *pField );
	// As QFormLayout has them: a named field takes half a row, an unnamed one all of it.
	QWidget *addRow( const QString &szName, QWidget *pField ) { return AddField( szName, pField ); }
	QWidget *addRow( const QString &szName, QLayout *pField ) { return AddField( szName, pField ); }
	QWidget *addRow( QWidget *pField ) { return AddWide( pField ); }
	// Shows or hides a field with its name.
	static void SetFieldVisible( QWidget *pField, bool bVisible );

private:
	QWidget *Cell( const QString &szName, QWidget *pField, QLayout *pLayout, bool bNamed );
	void Place( QWidget *pCell, bool bWide );

	int m_nRow = 0;
	int m_nColumn = 0;
};
