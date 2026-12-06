//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See ImageExportForm.h.
//
//===========================================================================//
#include "ImageExportForm.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include "FileDialogs.h"

//-----------------------------------------------------------------------------
// Purpose: Formats this build can't write aren't offered.
//-----------------------------------------------------------------------------
CImageExportForm::CImageExportForm( const QString &szSettings, const QString &szObject, QWidget *pParent )
	: QWidget( pParent ),
	  m_szSettings( szSettings )
{
	const QSettings settings;
	m_pFormat = new QComboBox;
	m_pFormat->setObjectName( szObject + QStringLiteral( "Format" ) );
	for ( const ImageExportFormat_t nFormat : { ImageExportFormat_t::IMAGE_EXPORT_FORMAT_JXL, ImageExportFormat_t::IMAGE_EXPORT_FORMAT_AVIF, ImageExportFormat_t::IMAGE_EXPORT_FORMAT_PNG } )
	{
		if ( CanExportImage( nFormat ) )
			m_pFormat->addItem( ImageExportName( nFormat ), static_cast<int>( nFormat ) );
	}
	if ( !CanExportImage( ImageExportFormat_t::IMAGE_EXPORT_FORMAT_AVIF ) )
		m_pFormat->setToolTip( tr( "AVIF needs libavif with an encoder, or Qt's AVIF image plugin, neither of which this build has" ) );
	m_pFormat->setCurrentIndex( std::max( 0, m_pFormat->findData( settings.value( Key( QStringLiteral( "format" ) ), 0 ).toInt() ) ) );
	m_pLossless = new QCheckBox( tr( "Lossless" ) );
	m_pLossless->setObjectName( szObject + QStringLiteral( "Lossless" ) );
	m_pLossless->setToolTip( tr( "Every pixel as drawn; larger files" ) );
	m_pLossless->setChecked( settings.value( Key( QStringLiteral( "lossless" ) ), false ).toBool() );
	m_pQuality = new QSlider( Qt::Horizontal );
	m_pQuality->setObjectName( szObject + QStringLiteral( "Quality" ) );
	m_pQuality->setRange( 0, 99 );
	m_pQualityValue = new QSpinBox;
	m_pQualityValue->setRange( 0, 99 );
	connect( m_pQuality, &QSlider::valueChanged, m_pQualityValue, &QSpinBox::setValue );
	connect( m_pQualityValue, &QSpinBox::valueChanged, m_pQuality, &QSlider::setValue );
	m_pQuality->setValue( settings.value( Key( QStringLiteral( "quality" ) ), 90 ).toInt() );
	m_pQuality->setToolTip( tr( "Higher keeps more detail in a larger file; 90 is hard to tell from lossless" ) );
	m_pEffortLabel = new QLabel;
	m_pEffort = new QSlider( Qt::Horizontal );
	m_pEffort->setObjectName( szObject + QStringLiteral( "Effort" ) );
	m_pEffortValue = new QLabel;
	connect( m_pEffort, &QSlider::valueChanged, this, &CImageExportForm::UpdateEnabled );
	auto *pQualityRow = new QHBoxLayout;
	pQualityRow->addWidget( m_pQuality, 1 );
	pQualityRow->addWidget( m_pQualityValue );
	auto *pEffortRow = new QHBoxLayout;
	pEffortRow->addWidget( m_pEffort, 1 );
	pEffortRow->addWidget( m_pEffortValue );

	auto *pForm = new QFormLayout( this );
	pForm->setContentsMargins( 0, 0, 0, 0 );
	pForm->addRow( tr( "Format" ), m_pFormat );
	pForm->addRow( QString{}, m_pLossless );
	pForm->addRow( tr( "Quality" ), pQualityRow );
	pForm->addRow( m_pEffortLabel, pEffortRow );

	// Effort is kept per format: their scales mean different things.
	const auto loadEffort = [ this ] {
		const auto nFormat = static_cast<ImageExportFormat_t>( m_pFormat->currentData().toInt() );
		m_pEffort->setRange( nFormat == ImageExportFormat_t::IMAGE_EXPORT_FORMAT_PNG ? 0 : 1, 9 );
		// AVIF's encoders are several times slower than JPEG XL's at the same effort.
		const int nDefault = nFormat == ImageExportFormat_t::IMAGE_EXPORT_FORMAT_PNG ? 6 : nFormat == ImageExportFormat_t::IMAGE_EXPORT_FORMAT_AVIF ? 4
																																					: 7;
		m_pEffort->setValue( QSettings{}.value( Key( QStringLiteral( "effort/" ) + ImageExportSuffix( nFormat ) ), nDefault ).toInt() );
		UpdateEnabled();
	};
	connect( m_pFormat, &QComboBox::currentIndexChanged, this, loadEffort );
	connect( m_pLossless, &QCheckBox::toggled, this, &CImageExportForm::UpdateEnabled );
	loadEffort();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CImageExportForm::Key( const QString &szName ) const
{
	return m_szSettings + szName;
}

//-----------------------------------------------------------------------------
// Purpose: Quality only for a lossy format; the effort row says what it means for the format.
//-----------------------------------------------------------------------------
void CImageExportForm::UpdateEnabled()
{
	const auto nFormat = static_cast<ImageExportFormat_t>( m_pFormat->currentData().toInt() );
	const bool bPng = nFormat == ImageExportFormat_t::IMAGE_EXPORT_FORMAT_PNG;
	m_pLossless->setEnabled( !bPng );
	m_pQuality->setEnabled( !bPng && !m_pLossless->isChecked() );
	m_pQualityValue->setEnabled( m_pQuality->isEnabled() );
	m_pEffortLabel->setText( bPng ? tr( "Compression" ) : tr( "Effort" ) );
	m_pEffort->setToolTip( bPng ? tr( "0 stores the pixels as they are; 9 makes the smallest file, slowest" ) : tr( "1 is quickest; 9 makes the smallest file at the same quality, slowest (AVIF: its encoder's speed, turned round)" ) );
	m_pEffortValue->setText( QString::number( m_pEffort->value() ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
ImageExportOptions_t CImageExportForm::GetOptions() const
{
	ImageExportOptions_t options;
	options.m_nFormat = static_cast<ImageExportFormat_t>( m_pFormat->currentData().toInt() );
	options.m_bLossless = m_pLossless->isChecked();
	options.m_nQuality = m_pQuality->value();
	options.m_nEffort = m_pEffort->value();
	options.m_nPngLevel = m_pEffort->value();
	return options;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CImageExportForm::Remember() const
{
	QSettings settings;
	const ImageExportOptions_t options = GetOptions();
	settings.setValue( Key( QStringLiteral( "format" ) ), static_cast<int>( options.m_nFormat ) );
	settings.setValue( Key( QStringLiteral( "lossless" ) ), options.m_bLossless );
	settings.setValue( Key( QStringLiteral( "quality" ) ), options.m_nQuality );
	settings.setValue( Key( QStringLiteral( "effort/" ) + ImageExportSuffix( options.m_nFormat ) ), m_pEffort->value() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CImageExportDialog::CImageExportDialog( const QString &szSettings, const QString &szObject, QWidget *pParent )
	: QDialog( pParent )
{
	setObjectName( szObject );
	setWindowTitle( tr( "Save Image" ) );
	m_pForm = new CImageExportForm( szSettings, szObject, this );
	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Save | QDialogButtonBox::Cancel );
	connect( pButtons, &QDialogButtonBox::accepted, this, &QDialog::accept );
	connect( pButtons, &QDialogButtonBox::rejected, this, &QDialog::reject );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->addWidget( m_pForm );
	pLayout->addWidget( pButtons );
}

//-----------------------------------------------------------------------------
// Purpose: Encoding takes seconds for a big picture (AVIF the longest): done on a worker, the
//          window kept drawing meanwhile.
//-----------------------------------------------------------------------------
bool SaveExportedImage( QWidget *pParent, const std::function<QImage()> &pfnRender, const QString &szName, const QString &szTail, const ImageExportOptions_t &options )
{
	const QString szSuffix = ImageExportSuffix( options.m_nFormat );
	QString szFile = AskSaveFile( pParent, QObject::tr( "Save Image" ), QFileInfo( szName ).completeBaseName() + szTail + QLatin1Char( '.' ) + szSuffix,
		QObject::tr( "%1 (*.%2)" ).arg( ImageExportName( options.m_nFormat ), szSuffix ) );
	if ( szFile.isEmpty() )
		return false;
	if ( QFileInfo( szFile ).suffix().isEmpty() )
		szFile += QLatin1Char( '.' ) + szSuffix;
	QProgressDialog progress( QObject::tr( "Saving %1…" ).arg( QFileInfo( szFile ).fileName() ), QString{}, 0, 0, pParent );
	progress.setWindowTitle( QObject::tr( "Save Image" ) );
	progress.setWindowModality( Qt::WindowModal );
	progress.setMinimumDuration( 0 );
	progress.show();
	QCoreApplication::processEvents();
	const QImage picture = pfnRender();
	auto job = std::async( std::launch::async, [ picture, szFile, options ] {
		QString szError;
		const bool bSaved = ExportImage( picture, szFile, options, &szError );
		return std::pair{ bSaved, szError };
	} );
	while ( job.wait_for( std::chrono::milliseconds( 30 ) ) != std::future_status::ready )
		QCoreApplication::processEvents( QEventLoop::ExcludeUserInputEvents );
	const auto [ bSaved, szError ] = job.get();
	progress.close();
	if ( !bSaved )
	{
		QMessageBox::warning( pParent, QObject::tr( "Save Image" ), QObject::tr( "Could not save %1: %2" ).arg( QDir::toNativeSeparators( szFile ), szError ) );
		return false;
	}
	return true;
}
