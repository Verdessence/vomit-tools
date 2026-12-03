//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The first start's setup (Help > Welcome Setup… again later): the app's look, the
//          game to mod, and how the map editor's keys and icons work. What it sets is written
//          to the preferences as each page is left, so the window behind shows it at once.
//
//===========================================================================//
#pragma once

#include <vector>

#include <QWizard>

#include "vfs/Steam.h"

class QButtonGroup;
class QCheckBox;
class QListWidget;

class CWelcomeDialog : public QWizard
{
	Q_OBJECT

public:
	// The Source games found in Steam's libraries, and the game open now (its gameinfo.txt, or
	// empty), which starts picked.
	CWelcomeDialog( const std::vector<vt::vfs::SteamGame_t> &games, const QString &szCurrentGame, QWidget *pParent = nullptr );

	// The gameinfo.txt picked, or empty for none.
	[[nodiscard]] QString GetChosenGame() const;

	// Whether the setup has been through once (finished or closed); the first start shows it.
	[[nodiscard]] static bool HasCompleted();
	static void MarkCompleted();

	void done( int nResult ) override;

private:
	[[nodiscard]] QWizardPage *BuildLookPage();
	[[nodiscard]] QWizardPage *BuildGamePage( const std::vector<vt::vfs::SteamGame_t> &games, const QString &szCurrentGame );
	[[nodiscard]] QWizardPage *BuildMapPage();
	[[nodiscard]] QWizardPage *BuildDonePage();
	void BrowseForGame();
	void ApplyMapChoices();

	QButtonGroup *m_pScheme = nullptr;
	QCheckBox *m_pSimple = nullptr;
	QListWidget *m_pGames = nullptr;
	QButtonGroup *m_pKeys = nullptr;
	QCheckBox *m_pColoredIcons = nullptr;
	QCheckBox *m_pBothButtons = nullptr;
};
