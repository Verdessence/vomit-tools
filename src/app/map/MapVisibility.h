//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map viewer's visibility preview: a compile of the map (vbsp, then vvis) run in
//          the background for the visibility sets and areas the preview culls by, and the
//          Visibility panel that chooses what the preview leaves out and how it shows the
//          rest.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <memory>

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QWidget>

class CMapEditor;
class QCheckBox;
class QLabel;
class QProcess;
class QPushButton;
class QTemporaryDir;
class QTimer;

namespace vt::bsp
{
class CCompiledVis;
}

class CMapVisibility : public QObject
{
	Q_OBJECT

public:
	explicit CMapVisibility( CMapEditor &editor );
	~CMapVisibility() override;

	// Compiles the map as it is now (vbsp, then vvis -fast) from a copy in a folder of its
	// own; false when it couldn't start (GetStatus says why).
	bool Compile();
	void Cancel();
	// Reads visibility from a map compiled elsewhere (the map's own .bsp).
	bool ReadCompiled( const QString &szPath );
	[[nodiscard]] bool IsCompiling() const;
	[[nodiscard]] const std::shared_ptr<const vt::bsp::CCompiledVis> &GetVis() const { return m_pVis; }
	// The map was edited since the visibility was compiled.
	[[nodiscard]] bool IsOutOfDate() const;
	[[nodiscard]] const QString &GetStatus() const { return m_szStatus; }
	[[nodiscard]] const QString &GetLog() const { return m_szLog; }
	// Compiles again a moment after each edit, once there is a compile.
	void SetAutomatic( bool bAutomatic ) { m_bAutomatic = bAutomatic; }
	[[nodiscard]] bool IsAutomatic() const { return m_bAutomatic; }

signals:
	void Changed();

private:
	void RunStep();
	void StepDone( int nExitCode );
	void Finish( std::shared_ptr<const vt::bsp::CCompiledVis> pVis, const QString &szStatus );
	void Take( std::shared_ptr<const vt::bsp::CCompiledVis> pVis );

	CMapEditor &m_Editor;
	std::unique_ptr<QTemporaryDir> m_pFolder;
	QProcess *m_pProcess = nullptr;
	QTimer *m_pAfterEdit = nullptr;
	QStringList m_Programs;
	std::vector<QStringList> m_Arguments;
	std::size_t m_nStep = 0;
	QString m_szBsp;
	QString m_szGameDir;
	std::shared_ptr<const vt::bsp::CCompiledVis> m_pVis;
	std::uint64_t m_nCompiledRevision = 0;  // the scene's the visibility is of
	std::uint64_t m_nCompilingRevision = 0;
	bool m_bAutomatic = false;
	bool m_bLeaked = false;
	QElapsedTimer m_Clock;
	QString m_szStatus;
	QString m_szLog;
};

class CMapVisibilityPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CMapVisibilityPanel( CMapEditor &editor, QWidget *pParent = nullptr );

	// The choices and the compile's state as they are now; the counts of the last frame.
	void Refresh();

private:
	void Choose();

	CMapEditor &m_Editor;
	QCheckBox *m_pOn = nullptr;
	QCheckBox *m_pAreaportals = nullptr;
	QCheckBox *m_pOccluders = nullptr;
	QCheckBox *m_pVis = nullptr;
	QCheckBox *m_pHintSkip = nullptr;
	QPushButton *m_pCompile = nullptr;
	QPushButton *m_pCancel = nullptr;
	QPushButton *m_pReadBsp = nullptr;
	QCheckBox *m_pAutomatic = nullptr;
	QLabel *m_pStatus = nullptr;
	QLabel *m_pCounts = nullptr;
	QTimer *m_pRefresh = nullptr;
};
