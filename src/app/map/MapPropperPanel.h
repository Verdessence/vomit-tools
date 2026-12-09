//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Propper panel (Tools > Propper, Ctrl+Shift+P; after Hammer++'s Propper++
//          dialog): the selection's brushes, displacements and props made into models
//          (map/Propper.h). Build writes their QCs, SMDs and converted materials into the game,
//          Compile runs studiomdl on them and then puts an entity with each model where its
//          objects were, those moved into the Propper visgroup and hidden, as one undo step.
//          The settings are the map preferences' and keep Hammer++'s defaults.
//
//===========================================================================//
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <QStringList>
#include <QWidget>

#include "SourceTools.h"
#include "map/Propper.h"

class CMapEditor;
class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace vt::vfs
{
class CFileSystem;
}

class CMapPropperPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CMapPropperPanel( CMapEditor &editor, QWidget *pParent = nullptr );
	~CMapPropperPanel() override;

	// The options as the fields have them, "$vmf" not yet replaced.
	[[nodiscard]] vt::map::PropperOptions_t GetOptions() const;
	// The source folder, with "$vmf" replaced and made absolute under the game folder.
	[[nodiscard]] QString GetSourceFolder() const;
	// The map's name, for "$vmf": its file's, without the extension.
	[[nodiscard]] QString GetMapName() const;

	// Build writes the files for the selection; Compile runs studiomdl on the last build's QCs
	// (or, with none for this selection, those the selection would have) and then replaces the
	// selection. Build + Compile does both. False (with why in the panel) when it couldn't start.
	bool Build();
	bool Compile();
	bool BuildAndCompile();
	[[nodiscard]] bool IsCompiling() const { return m_Runner.IsRunning() || !m_Queue.isEmpty(); }
	// The last build, for tests.
	[[nodiscard]] const std::optional<vt::map::PropperBuild_t> &GetLastBuild() const { return m_LastBuild; }
	[[nodiscard]] QString GetLog() const;

	// How many models the selection makes, said under the fields.
	void UpdateSummary();
	void LoadPreferences();

signals:
	// Every model compiled (bSuccess) or one failed; the selection replaced when it succeeded.
	void CompileFinished( bool bSuccess );

private:
	void StorePreferences();
	// The game's files, mounted the first time they are asked for.
	[[nodiscard]] std::shared_ptr<const vt::vfs::CFileSystem> GetFiles();
	[[nodiscard]] std::optional<vt::map::PropperBuild_t> MakeBuild( bool bSuffix );
	void Log( const QString &szText );
	void SetBusy( bool bBusy );
	void CompileNext();
	void ReplaceSelection();
	void Explore();

	CMapEditor &m_Editor;
	QLineEdit *m_pModelName = nullptr;
	QCheckBox *m_pSuffix = nullptr;
	QLineEdit *m_pSourcePath = nullptr;
	QLineEdit *m_pMaterialPath = nullptr;
	QLineEdit *m_pPhysMesh = nullptr;
	QLineEdit *m_pClass = nullptr;
	QLineEdit *m_pSurfaceprop = nullptr;
	QDoubleSpinBox *m_pScaleX = nullptr;
	QDoubleSpinBox *m_pScaleY = nullptr;
	QDoubleSpinBox *m_pScaleZ = nullptr;
	QLineEdit *m_pMass = nullptr;
	QDoubleSpinBox *m_pSmoothAngle = nullptr;
	QCheckBox *m_pRelocate = nullptr;
	QCheckBox *m_pRenameShaders = nullptr;
	QCheckBox *m_pStripBumpmap = nullptr;
	QCheckBox *m_pConcave = nullptr;
	QCheckBox *m_pRemove2D = nullptr;
	QCheckBox *m_pSkipNodraw = nullptr;
	QCheckBox *m_pCreateEntity = nullptr;
	QCheckBox *m_pMoveVisgroup = nullptr;
	QCheckBox *m_pCastTextureShadows = nullptr;
	QLabel *m_pSummary = nullptr;
	QPushButton *m_pBuildCompile = nullptr;
	QPushButton *m_pBuildOnly = nullptr;
	QPushButton *m_pCompileOnly = nullptr;
	QPushButton *m_pExplore = nullptr;
	QPlainTextEdit *m_pLog = nullptr;

	CSourceToolRunner m_Runner;
	QStringList m_Queue; // QCs still to compile
	QString m_szCompiler;
	QString m_szGameDir;
	std::optional<vt::map::PropperBuild_t> m_LastBuild;
	std::vector<std::uint32_t> m_LastSelection; // what the last build was made from
	std::optional<vt::map::PropperBuild_t> m_Compiling;
	std::shared_ptr<const vt::vfs::CFileSystem> m_pFiles;
	QString m_szFilesFor; // the gameinfo.txt m_pFiles mounts
	bool m_bLoading = false;
};
