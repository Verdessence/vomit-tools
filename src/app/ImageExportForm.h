//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: How a picture is saved (ImageExport.h): the format rows a Save Image dialog shows
//          (JPEG XL, AVIF or PNG, lossless, quality, effort or compression), kept for next
//          time under a settings group of the caller's; a dialog with those rows alone; and
//          the saving itself, on a worker with a progress window.
//
//===========================================================================//
#pragma once

#include <functional>

#include <QDialog>
#include <QWidget>

#include "ImageExport.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QSlider;
class QSpinBox;

class CImageExportForm : public QWidget
{
	Q_OBJECT

public:
	// szSettings: the settings group the choices are kept under ("demoViewer/pathPicture/");
	// szObject: the start of its widgets' object names ("demoPathSave" makes "demoPathSaveFormat").
	CImageExportForm( const QString &szSettings, const QString &szObject, QWidget *pParent = nullptr );

	[[nodiscard]] ImageExportOptions_t GetOptions() const;
	// The choices kept for next time.
	void Remember() const;

private:
	void UpdateEnabled();
	[[nodiscard]] QString Key( const QString &szName ) const;

	QString m_szSettings;
	QComboBox *m_pFormat = nullptr;
	QCheckBox *m_pLossless = nullptr;
	QSlider *m_pQuality = nullptr;
	QSpinBox *m_pQualityValue = nullptr;
	QLabel *m_pEffortLabel = nullptr;
	QSlider *m_pEffort = nullptr;
	QLabel *m_pEffortValue = nullptr;
};

// A Save Image dialog with the format rows alone.
class CImageExportDialog : public QDialog
{
	Q_OBJECT

public:
	CImageExportDialog( const QString &szSettings, const QString &szObject, QWidget *pParent = nullptr );

	[[nodiscard]] CImageExportForm *GetForm() const { return m_pForm; }

private:
	CImageExportForm *m_pForm = nullptr;
};

// Asks where (szName's base name, then szTail and the format's extension, as the start), then
// draws the picture (pfnRender) and writes it on a worker while a progress window shows; false
// when cancelled or failed (a failure is said in a message box).
bool SaveExportedImage( QWidget *pParent, const std::function<QImage()> &pfnRender, const QString &szName, const QString &szTail, const ImageExportOptions_t &options );
