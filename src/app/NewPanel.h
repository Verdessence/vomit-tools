//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: What can be made from nothing (a map, a particle file, a soundscape...), picked
//          from a list with the workspaces' icons beside it to narrow it to one workspace's.
//          The same panel is a card on Home and, from File > New, a floating card of its own.
//
//===========================================================================//
#pragma once

#include <QIcon>
#include <QString>
#include <QWidget>

class QButtonGroup;
class QLineEdit;
class QListWidget;
class QPushButton;

// What File > New makes.
enum class NewFile_t
{
	NEW_FILE_MAP,
	NEW_FILE_PARTICLES,
	NEW_FILE_SKY,
	NEW_FILE_DETAILS,
	NEW_FILE_SOUNDSCAPE,
	NEW_FILE_SOUNDSCRIPT,
	NEW_FILE_SCRIPT,
	NEW_FILE_STRIPPER,
	NEW_FILE_TEXTURE,
	NEW_FILE_BATCH,
};

class CNewPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CNewPanel( QWidget *pParent = nullptr );

	// Narrows the list to one workspace's kinds ("Sounds"); empty or one with none: all.
	void SetWorkspace( const QString &szGroup );
	[[nodiscard]] QString GetWorkspace() const { return m_szWorkspace; }
	// Kept to one workspace's kinds, without the workspaces' column (a workspace's Home).
	void SetFixedWorkspace( const QString &szGroup );
	// Whether a workspace has anything to make.
	[[nodiscard]] static bool HasKinds( const QString &szGroup );
	// Picks a kind and puts the cursor in the name.
	void SetKind( NewFile_t nKind );
	void FocusName();

signals:
	void CreateRequested( NewFile_t nKind, const QString &szName );

private:
	void Fill();
	void Update();
	void Create();

	QString m_szWorkspace;
	QListWidget *m_pKinds = nullptr;
	QLineEdit *m_pName = nullptr;
	QPushButton *m_pCreate = nullptr;
	QButtonGroup *m_pWorkspaces = nullptr;
	QWidget *m_pWorkspaceColumn = nullptr;
	bool m_bFixed = false;
};

// The panel on its own, floating over the window as a card (File > New): it closes when a
// kind is made or a click lands outside it.
class CNewPopup : public QWidget
{
	Q_OBJECT

public:
	explicit CNewPopup( QWidget *pParent );

	[[nodiscard]] CNewPanel *GetPanel() const { return m_pPanel; }
	// Over the middle of a window.
	void ShowOver( QWidget *pWindow );

protected:
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	CNewPanel *m_pPanel = nullptr;
};
