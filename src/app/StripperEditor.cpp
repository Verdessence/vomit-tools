//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See StripperEditor.h.
//
//===========================================================================//
#include "StripperEditor.h"

#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QToolButton>
#include <QVBoxLayout>

#include "BspViews.h"
#include "FileDialogs.h"
#include "bsp/Stripper.h"
#include "kv1/Kv1.h"
#include "vfs/Vfs.h"

//-----------------------------------------------------------------------------
// Purpose: The entity view editing the config, the map it previews on in its Stripper row.
//-----------------------------------------------------------------------------
CStripperEditor::CStripperEditor( const std::filesystem::path &config, const std::filesystem::path &map, QWidget *pParent )
	: QWidget( pParent ),
	  m_Config( config )
{
	setObjectName( QStringLiteral( "stripperEditor" ) );
	m_pLayout = new QVBoxLayout( this );
	m_pLayout->setContentsMargins( 0, 0, 0, 0 );
	m_pMapBar = new QWidget( this );
	auto *pBar = new QHBoxLayout( m_pMapBar );
	pBar->setContentsMargins( 0, 0, 0, 0 );
	m_pMapLabel = new QLabel;
	m_pMapLabel->setObjectName( QStringLiteral( "stripperMap" ) );
	m_pMapLabel->setTextInteractionFlags( Qt::TextSelectableByMouse );
	m_pMapLabel->setMinimumWidth( 0 );
	auto *pPick = new QToolButton;
	pPick->setObjectName( QStringLiteral( "stripperPickMap" ) );
	pPick->setText( tr( "Map…" ) );
	pPick->setToolTip( tr( "Preview the config on another map" ) );
	connect( pPick, &QToolButton::clicked, this, &CStripperEditor::PickMap );
	pBar->addWidget( m_pMapLabel );
	pBar->addWidget( pPick );
	m_pMapBar->hide();
	SetMap( map );
}

//-----------------------------------------------------------------------------
// Purpose: A new view on the map read again; text typed and not saved goes over to it.
//-----------------------------------------------------------------------------
void CStripperEditor::SetMap( const std::filesystem::path &map )
{
	const bool bModified = IsModified();
	const QString szText = m_pView ? m_pView->GetConfigText() : QString{};
	m_Map.clear();
	m_Bsp = {};
	QString szProblem;
	if ( !map.empty() )
	{
		std::string szError;
		if ( std::optional<vt::bsp::CBsp> bsp = vt::bsp::CBsp::Load( map, &szError ) )
		{
			m_Bsp = std::move( *bsp );
			m_Map = map;
		}
		else
		{
			szProblem = QString::fromStdString( szError );
		}
	}
	if ( m_pView )
	{
		// The map's row outlives the view it sits in.
		m_pMapBar->hide();
		m_pMapBar->setParent( this );
		m_pLayout->removeWidget( m_pView );
		m_pView->deleteLater();
	}
	m_pView = new CEntityView( m_Bsp, m_Map, true );
	m_pView->SetMapControls( m_pMapBar );
	if ( m_bFromGame )
		m_pView->ReadConfigData( m_Config, m_szGameData );
	else
		m_pView->EditConfig( m_Config );
	if ( bModified )
		m_pView->SetConfigText( szText );
	connect( m_pView, &CEntityView::ConfigModifiedChanged, this, &CStripperEditor::ModifiedChanged );
	m_pLayout->addWidget( m_pView, 1 );
	// The map's name only; where it is and why there is none, in the tooltip.
	if ( !m_Map.empty() )
	{
		m_pMapLabel->setText( tr( "on %1" ).arg( QString::fromStdU16String( m_Map.filename().u16string() ) ) );
		m_pMapLabel->setToolTip( tr( "Previewed on %1" ).arg( QDir::fromNativeSeparators( QString::fromStdU16String( m_Map.u16string() ) ) ) );
	}
	else if ( !szProblem.isEmpty() )
	{
		m_pMapLabel->setText( tr( "map unreadable" ) );
		m_pMapLabel->setToolTip( tr( "Couldn't read the map: %1. Only what the config adds is shown." ).arg( szProblem ) );
	}
	else
	{
		m_pMapLabel->setText( tr( "no map" ) );
		m_pMapLabel->setToolTip( tr( "No map found for this config (addons/stripper/maps/<map>.cfg looks in the game's maps folders); only what it adds is shown." ) );
	}
	if ( bModified != IsModified() )
		emit ModifiedChanged( IsModified() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CStripperEditor::PickMap()
{
	const QString szStart = !m_Map.empty() ? QString::fromStdU16String( m_Map.parent_path().u16string() ) : QString{};
	const QString szFile = AskOpenFile( this, tr( "Map to Preview On" ), szStart, tr( "Maps (*.bsp);;All files (*)" ) );
	if ( !szFile.isEmpty() )
		SetMap( std::filesystem::path( szFile.toStdU16String() ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CStripperEditor::IsModified() const
{
	return m_pView && m_pView->IsConfigModified();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CStripperEditor::GetTabTitle() const
{
	return ( IsModified() ? QStringLiteral( "*" ) : QString{} ) + QString::fromStdU16String( m_Config.filename().u16string() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CStripperEditor::GetSessionEntry() const
{
	return QStringLiteral( "stripper\t%1\t%2" ).arg( m_bFromGame ? QStringLiteral( "game" ) : QStringLiteral( "disk" ), QString::fromStdU16String( m_Config.u16string() ) );
}

//-----------------------------------------------------------------------------
// Purpose: Save, drop the changes, or keep the tab.
//-----------------------------------------------------------------------------
bool CStripperEditor::ConfirmClose()
{
	if ( !IsModified() )
		return true;
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved Stripper Config" ), tr( "Save the changes to %1?" ).arg( QString::fromStdU16String( m_Config.filename().u16string() ) ), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel );
	if ( nAnswer == QMessageBox::Save )
		return Save();
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CStripperEditor::Save()
{
	return m_pView && m_pView->SaveConfig();
}

//-----------------------------------------------------------------------------
// Purpose: The folder settles it when it says so; otherwise a rule read from the text.
//-----------------------------------------------------------------------------
bool CStripperEditor::IsStripperConfig( const std::filesystem::path &file, std::string_view szText )
{
	if ( !vt::kv1::EqualsIgnoreCase( vt::vfs::ToUtf8( file.extension() ), ".cfg" ) )
		return false;
	for ( std::filesystem::path folder = file.parent_path(); !folder.empty() && folder != folder.parent_path(); folder = folder.parent_path() )
	{
		if ( vt::kv1::EqualsIgnoreCase( vt::vfs::ToUtf8( folder.filename() ), "stripper" ) && vt::kv1::EqualsIgnoreCase( vt::vfs::ToUtf8( folder.parent_path().filename() ), "addons" ) )
			return true;
	}
	return !vt::bsp::ParseStripper( szText, "" ).m_Rules.empty();
}

//-----------------------------------------------------------------------------
// Purpose: Keep archived text in the tab when the preview map changes.
//-----------------------------------------------------------------------------
void CStripperEditor::SetGameData( const QString &szText )
{
	m_bFromGame = true;
	m_szGameData = szText;
	m_pView->ReadConfigData( m_Config, szText );
}

//-----------------------------------------------------------------------------
// Purpose: Save a separate loose config.
//-----------------------------------------------------------------------------
bool CStripperEditor::SaveAs()
{
	return m_pView && m_pView->SaveConfigAs();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QList<QAction *> CStripperEditor::GetPaneActions() const
{
	return m_pView ? m_pView->GetPaneActions() : QList<QAction *>{};
}
