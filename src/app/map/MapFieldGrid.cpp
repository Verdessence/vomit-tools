//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapFieldGrid.h.
//
//===========================================================================//
#include "map/MapFieldGrid.h"

#include <QLabel>
#include <QVBoxLayout>
#include <QWidget>

namespace
{

// The property a field's cell is found by.
constexpr char CELL_PROPERTY[] = "fieldGridCell";

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Two columns of the same width.
//-----------------------------------------------------------------------------
CFieldGrid::CFieldGrid( QWidget *pParent )
	: QGridLayout( pParent )
{
	setHorizontalSpacing( 8 );
	setVerticalSpacing( 4 );
	setColumnStretch( 0, 1 );
	setColumnStretch( 1, 1 );
}

//-----------------------------------------------------------------------------
// Purpose: The name over the field, in one widget that comes and goes with it.
//-----------------------------------------------------------------------------
QWidget *CFieldGrid::Cell( const QString &szName, QWidget *pField, QLayout *pLayout, bool bNamed )
{
	auto *pCell = new QWidget;
	auto *pLayoutOfCell = new QVBoxLayout( pCell );
	pLayoutOfCell->setContentsMargins( 0, 0, 0, 0 );
	pLayoutOfCell->setSpacing( 1 );
	if ( bNamed )
	{
		// An empty name keeps its line, so what is under it lines up with its neighbour's.
		auto *pName = new QLabel( szName.isEmpty() ? QStringLiteral( " " ) : szName );
		pName->setObjectName( QStringLiteral( "fieldGridName" ) );
		pLayoutOfCell->addWidget( pName );
	}
	if ( pField )
	{
		pLayoutOfCell->addWidget( pField );
		pField->setProperty( CELL_PROPERTY, QVariant::fromValue( static_cast<QObject *>( pCell ) ) );
	}
	if ( pLayout )
		pLayoutOfCell->addLayout( pLayout );
	return pCell;
}

//-----------------------------------------------------------------------------
// Purpose: The next free half, or a row of its own; a half left over before a wide one stays
//          empty.
//-----------------------------------------------------------------------------
void CFieldGrid::Place( QWidget *pCell, bool bWide )
{
	if ( bWide )
	{
		if ( m_nColumn != 0 )
		{
			m_nRow++;
			m_nColumn = 0;
		}
		addWidget( pCell, m_nRow++, 0, 1, 2 );
		return;
	}
	addWidget( pCell, m_nRow, m_nColumn, Qt::AlignBottom );
	if ( ++m_nColumn == 2 )
	{
		m_nColumn = 0;
		m_nRow++;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QWidget *CFieldGrid::AddField( const QString &szName, QWidget *pField )
{
	QWidget *pCell = Cell( szName, pField, nullptr, true );
	Place( pCell, false );
	return pCell;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QWidget *CFieldGrid::AddField( const QString &szName, QLayout *pField )
{
	QWidget *pCell = Cell( szName, nullptr, pField, true );
	Place( pCell, false );
	return pCell;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QWidget *CFieldGrid::AddWide( const QString &szName, QWidget *pField )
{
	QWidget *pCell = Cell( szName, pField, nullptr, true );
	Place( pCell, true );
	return pCell;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QWidget *CFieldGrid::AddWide( QWidget *pField )
{
	QWidget *pCell = Cell( {}, pField, nullptr, false );
	Place( pCell, true );
	return pCell;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CFieldGrid::SetFieldVisible( QWidget *pField, bool bVisible )
{
	if ( auto *pCell = qobject_cast<QWidget *>( pField->property( CELL_PROPERTY ).value<QObject *>() ) )
		pCell->setVisible( bVisible );
	else
		pField->setVisible( bVisible );
}
