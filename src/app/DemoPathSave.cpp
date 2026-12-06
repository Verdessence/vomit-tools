//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See DemoPathSave.h.
//
//===========================================================================//
#include "DemoPathSave.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSettings>
#include <QVBoxLayout>

#include "ImageExportForm.h"

namespace
{

constexpr char SETTINGS[] = "demoViewer/pathPicture/";

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString Key( const char *pszName )
{
	return QString::fromLatin1( SETTINGS ) + QLatin1String( pszName );
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: The picture's contents above, the file's format and options below
//          (CImageExportForm).
//-----------------------------------------------------------------------------
CDemoPathSaveDialog::CDemoPathSaveDialog( QWidget *pParent )
	: QDialog( pParent )
{
	setObjectName( QStringLiteral( "demoPathSave" ) );
	setWindowTitle( tr( "Save Image" ) );
	const QSettings settings;

	m_pScale = new QComboBox;
	m_pScale->setObjectName( QStringLiteral( "demoPathSaveScale" ) );
	for ( const double flScale : { 1.0, 2.0, 3.0, 4.0 } )
		m_pScale->addItem( tr( "%1× the view" ).arg( flScale ), flScale );
	m_pScale->setToolTip( tr( "How big the picture is: the paths are drawn again at that size, so their lines stay sharp; the map and heatmap are scaled" ) );
	m_pScale->setCurrentIndex( std::max( 0, m_pScale->findData( settings.value( Key( "scale" ), 2.0 ).toDouble() ) ) );
	m_pPlayed = new QComboBox;
	m_pPlayed->setObjectName( QStringLiteral( "demoPathSavePlayed" ) );
	m_pPlayed->addItem( tr( "Up to the playhead, as shown" ), false );
	m_pPlayed->addItem( tr( "The whole demo" ), true );
	m_pPlayed->setCurrentIndex( settings.value( Key( "wholeDemo" ), false ).toBool() ? 1 : 0 );
	m_pMap = new QCheckBox( tr( "The map underneath" ) );
	m_pMap->setObjectName( QStringLiteral( "demoPathSaveMap" ) );
	m_pMap->setChecked( settings.value( Key( "map" ), true ).toBool() );
	m_pTransparent = new QCheckBox( tr( "Transparent background" ) );
	m_pTransparent->setObjectName( QStringLiteral( "demoPathSaveTransparent" ) );
	m_pTransparent->setToolTip( tr( "Without the map, only the paths (and heatmap) on a clear background, for laying over something else" ) );
	m_pTransparent->setChecked( settings.value( Key( "transparent" ), false ).toBool() );
	m_pPlayers = new QCheckBox( tr( "The players where they are" ) );
	m_pPlayers->setObjectName( QStringLiteral( "demoPathSavePlayers" ) );
	m_pPlayers->setChecked( settings.value( Key( "players" ), true ).toBool() );

	m_pFile = new CImageExportForm( QString::fromLatin1( SETTINGS ), QStringLiteral( "demoPathSave" ) );

	auto *pPicture = new QFormLayout;
	pPicture->addRow( tr( "Size" ), m_pScale );
	pPicture->addRow( tr( "Paths" ), m_pPlayed );
	pPicture->addRow( QString{}, m_pMap );
	pPicture->addRow( QString{}, m_pTransparent );
	pPicture->addRow( QString{}, m_pPlayers );
	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Save | QDialogButtonBox::Cancel );
	connect( pButtons, &QDialogButtonBox::accepted, this, &QDialog::accept );
	connect( pButtons, &QDialogButtonBox::rejected, this, &QDialog::reject );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->addLayout( pPicture );
	pLayout->addSpacing( 8 );
	pLayout->addWidget( m_pFile );
	pLayout->addWidget( pButtons );

	connect( m_pMap, &QCheckBox::toggled, this, &CDemoPathSaveDialog::UpdateEnabled );
	UpdateEnabled();
}

//-----------------------------------------------------------------------------
// Purpose: A clear background only without the map.
//-----------------------------------------------------------------------------
void CDemoPathSaveDialog::UpdateEnabled()
{
	m_pTransparent->setEnabled( !m_pMap->isChecked() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
DemoPathPicture_t CDemoPathSaveDialog::GetPicture() const
{
	DemoPathPicture_t picture;
	picture.m_flScale = m_pScale->currentData().toDouble();
	picture.m_bMap = m_pMap->isChecked();
	picture.m_bTransparent = !picture.m_bMap && m_pTransparent->isChecked();
	picture.m_bWholeDemo = m_pPlayed->currentData().toBool();
	picture.m_bPlayers = m_pPlayers->isChecked();
	return picture;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
ImageExportOptions_t CDemoPathSaveDialog::GetOptions() const
{
	return m_pFile->GetOptions();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CDemoPathSaveDialog::Remember() const
{
	QSettings settings;
	const DemoPathPicture_t picture = GetPicture();
	settings.setValue( Key( "scale" ), picture.m_flScale );
	settings.setValue( Key( "wholeDemo" ), picture.m_bWholeDemo );
	settings.setValue( Key( "map" ), picture.m_bMap );
	settings.setValue( Key( "transparent" ), m_pTransparent->isChecked() );
	settings.setValue( Key( "players" ), picture.m_bPlayers );
	m_pFile->Remember();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool SaveDemoPathPicture( CDemoPathView &view, QWidget *pParent, const QString &szName )
{
	CDemoPathSaveDialog dialog( pParent );
	if ( dialog.exec() != QDialog::Accepted )
		return false;
	dialog.Remember();
	return SaveExportedImage( pParent, [ &view, &dialog ] { return view.RenderPicture( dialog.GetPicture() ); }, szName, QStringLiteral( "_paths" ), dialog.GetOptions() );
}
