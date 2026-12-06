//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The 2D Cut panel (MapCutPanel.h).
//
//===========================================================================//
#include "MapCutPanel.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "map/MapDocument.h"
#include "map/MapEditor.h"

namespace
{

// The spin boxes' range: past Hammer's largest world.
constexpr int CUT_LIMIT = 65536;

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapCutPanel::CMapCutPanel( CMapEditor &editor, QWidget *pParent )
	: QWidget( pParent ),
	  m_Editor( editor )
{
	auto *pLayout = new QVBoxLayout( this );
	auto *pGrid = new QGridLayout;
	pGrid->addWidget( new QLabel( tr( "From" ) ), 0, 1 );
	pGrid->addWidget( new QLabel( tr( "To" ) ), 0, 2 );
	const char *axes[] = { "X", "Y", "Z" };
	for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
	{
		Row_t &row = m_Rows[ nAxis ];
		const QString szName = QStringLiteral( "mapCut%1" ).arg( QLatin1String( axes[ nAxis ] ) );
		row.m_pOn = new QCheckBox( QString::fromLatin1( axes[ nAxis ] ) );
		row.m_pOn->setObjectName( szName );
		row.m_pFrom = new QSpinBox;
		row.m_pFrom->setObjectName( szName + QStringLiteral( "From" ) );
		row.m_pTo = new QSpinBox;
		row.m_pTo->setObjectName( szName + QStringLiteral( "To" ) );
		for ( QSpinBox *pSpin : { row.m_pFrom, row.m_pTo } )
		{
			pSpin->setRange( -CUT_LIMIT, CUT_LIMIT );
			pSpin->setKeyboardTracking( false );
			pSpin->setSingleStep( 16 );
			// A value changed turns its axis on.
			connect( pSpin, &QSpinBox::valueChanged, this, [ this, pOn = row.m_pOn ] {
				if ( m_bFilling )
					return;
				if ( pOn->isChecked() )
					Apply();
				else
					pOn->setChecked( true );
			} );
		}
		connect( row.m_pOn, &QCheckBox::toggled, this, [ this ] {
			if ( !m_bFilling )
				Apply();
		} );
		const int nRow = static_cast<int>( nAxis ) + 1;
		pGrid->addWidget( row.m_pOn, nRow, 0 );
		pGrid->addWidget( row.m_pFrom, nRow, 1 );
		pGrid->addWidget( row.m_pTo, nRow, 2 );
	}
	pGrid->setColumnStretch( 1, 1 );
	pGrid->setColumnStretch( 2, 1 );
	pLayout->addLayout( pGrid );

	auto *pButtons = new QHBoxLayout;
	const auto button = [ & ]( const QString &szText, const char *pszObject, const QString &szTip ) {
		auto *pButton = new QPushButton( szText );
		pButton->setObjectName( QLatin1String( pszObject ) );
		pButton->setToolTip( szTip );
		pButtons->addWidget( pButton );
		return pButton;
	};
	connect( button( tr( "Fit Selection" ), "mapCutFitSelection", tr( "The axes that are on (Z when none is) fitted to the selection" ) ), &QPushButton::clicked, this, &CMapCutPanel::FitSelection );
	connect( button( tr( "Down" ), "mapCutDown", tr( "Z moved down by its own height: the storey below" ) ), &QPushButton::clicked, this, [ this ] { Step( -1 ); } );
	connect( button( tr( "Up" ), "mapCutUp", tr( "Z moved up by its own height: the storey above" ) ), &QPushButton::clicked, this, [ this ] { Step( 1 ); } );
	connect( button( tr( "Clear" ), "mapCutClear", tr( "Every axis off: the 2D views draw everything" ) ), &QPushButton::clicked, this, &CMapCutPanel::Clear );
	pLayout->addLayout( pButtons );
	pLayout->addStretch();

	connect( &m_Editor.GetDocument(), &CMapDocument::Loaded, this, &CMapCutPanel::FitMap );
	connect( &m_Editor, &CMapEditor::Cut2DChanged, this, &CMapCutPanel::Refresh );
	FitMap();
}

//-----------------------------------------------------------------------------
// Purpose: The spin boxes step by the grid, which may have changed while hidden.
//-----------------------------------------------------------------------------
void CMapCutPanel::showEvent( QShowEvent *pEvent )
{
	QWidget::showEvent( pEvent );
	for ( const Row_t &row : m_Rows )
		for ( QSpinBox *pSpin : { row.m_pFrom, row.m_pTo } )
			pSpin->setSingleStep( std::max( 1, m_Editor.GetSettings().m_nGridSize ) );
}

//-----------------------------------------------------------------------------
// Purpose: The editor's cut from the switches and values (From and To either way round).
//-----------------------------------------------------------------------------
void CMapCutPanel::Apply()
{
	MapViewCut_t cut;
	for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
	{
		const Row_t &row = m_Rows[ nAxis ];
		cut.m_bOn[ nAxis ] = row.m_pOn->isChecked();
		cut.m_flMin[ nAxis ] = std::min( row.m_pFrom->value(), row.m_pTo->value() );
		cut.m_flMax[ nAxis ] = std::max( row.m_pFrom->value(), row.m_pTo->value() );
	}
	// The editor's signal comes back here: the values are already these.
	const bool bWas = m_bFilling;
	m_bFilling = true;
	m_Editor.SetCut2D( cut );
	m_bFilling = bWas;
}

//-----------------------------------------------------------------------------
// Purpose: The switches and values from the editor's cut, after a handle was dragged in a
//          view (From and To keep their order when they were the other way round).
//-----------------------------------------------------------------------------
void CMapCutPanel::Refresh()
{
	if ( m_bFilling )
		return;
	const MapViewCut_t &cut = m_Editor.GetSettings().m_Cut2D;
	m_bFilling = true;
	for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
	{
		Row_t &row = m_Rows[ nAxis ];
		row.m_pOn->setChecked( cut.m_bOn[ nAxis ] );
		const bool bReversed = row.m_pFrom->value() > row.m_pTo->value();
		( bReversed ? row.m_pTo : row.m_pFrom )->setValue( static_cast<int>( std::lround( cut.m_flMin[ nAxis ] ) ) );
		( bReversed ? row.m_pFrom : row.m_pTo )->setValue( static_cast<int>( std::lround( cut.m_flMax[ nAxis ] ) ) );
	}
	m_bFilling = false;
}

//-----------------------------------------------------------------------------
// Purpose: Values set without each one applying on its own; rounded outwards to whole units.
//-----------------------------------------------------------------------------
void CMapCutPanel::SetValues( std::size_t nAxis, double flMin, double flMax )
{
	const bool bWas = m_bFilling;
	m_bFilling = true;
	m_Rows[ nAxis ].m_pFrom->setValue( static_cast<int>( std::floor( flMin ) ) );
	m_Rows[ nAxis ].m_pTo->setValue( static_cast<int>( std::ceil( flMax ) ) );
	m_bFilling = bWas;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapCutPanel::FitMap()
{
	if ( m_Editor.GetSettings().m_Cut2D.IsOn() )
		return;
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	if ( !pScene || pScene->m_Bounds.IsEmpty() )
		return;
	for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
		SetValues( nAxis, pScene->m_Bounds.m_Mins[ nAxis ], pScene->m_Bounds.m_Maxs[ nAxis ] );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapCutPanel::FitSelection()
{
	const vt::map::Box_t box = m_Editor.GetDocument().GetSelectionBounds();
	if ( box.IsEmpty() )
		return;
	const bool bAny = std::ranges::any_of( m_Rows, []( const Row_t &row ) { return row.m_pOn->isChecked(); } );
	m_bFilling = true;
	for ( std::size_t nAxis = 0; nAxis < 3; nAxis++ )
	{
		if ( bAny ? !m_Rows[ nAxis ].m_pOn->isChecked() : nAxis != 2 )
			continue;
		SetValues( nAxis, box.m_Mins[ nAxis ], box.m_Maxs[ nAxis ] );
		m_Rows[ nAxis ].m_pOn->setChecked( true );
	}
	m_bFilling = false;
	Apply();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapCutPanel::Step( int nDirection )
{
	Row_t &row = m_Rows[ 2 ];
	const int nLow = std::min( row.m_pFrom->value(), row.m_pTo->value() );
	const int nHigh = std::max( row.m_pFrom->value(), row.m_pTo->value() );
	const int nHeight = std::max( 1, nHigh - nLow );
	m_bFilling = true;
	SetValues( 2, nLow + nDirection * nHeight, nHigh + nDirection * nHeight );
	row.m_pOn->setChecked( true );
	m_bFilling = false;
	Apply();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapCutPanel::Clear()
{
	m_bFilling = true;
	for ( const Row_t &row : m_Rows )
		row.m_pOn->setChecked( false );
	m_bFilling = false;
	Apply();
	FitMap();
}
