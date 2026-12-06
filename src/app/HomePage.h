//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Home page, a page of its own beside the editor tabs. Fixed cards that look
//          as if they float: on the left the files opened lately (as a list, a grid or a
//          table) and, in a second tab of the same card, the tabs open now to go back to; in
//          the middle the app's logo, its name and a line that changes each visit; on the
//          right new things to make (CNewPanel), what this version brought, from the
//          changelog, and under it the game mounted and the project's links. A workspace has
//          a Home of its own on the same page: its files and tabs only, an Open button at the
//          foot of their card whose file window lists its kinds only, its logo, what it can
//          make, and a few of its settings where the changelog was.
//
//===========================================================================//
#pragma once

#include <functional>
#include <vector>

#include <QDateTime>
#include <QIcon>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

class QButtonGroup;
class QFrame;
class QHBoxLayout;
class QVBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QTextBrowser;
class QTreeWidget;
class CLogoPlaceholder;
class CNewPanel;
class QPainter;

// Home's cards: their corners, and how far the shadow under them reaches.
constexpr int HOME_CARD_RADIUS = 10;
constexpr int HOME_CARD_SHADOW = 10;
// A card as Home draws them: a soft shadow round it (only outside it, in area), then the
// panel with rounded corners.
void PaintCard( QPainter &painter, const QRectF &card, const QRect &area, const QBrush &fill, const QColor &edge );

// A file in the recent list, newest first.
struct RecentEntry_t
{
	QString m_szPath;
	QDateTime m_Opened; // when it was last opened here; invalid for older entries
	QDateTime m_Saved;  // when it was last saved here; invalid if never
};

// A tab open now, for the Continue card.
struct OpenTab_t
{
	QString m_szGroup; // its workspace; empty with workspaces off
	QIcon m_GroupIcon;
	QString m_szText;
	QIcon m_Icon;
	QPointer<QWidget> m_pTab;
};

// A setting a workspace's Home turns on and off.
struct QuickSetting_t
{
	QString m_szText;
	QString m_szTip;
	std::function<bool()> m_pfnGet;
	std::function<void( bool )> m_pfnSet;
};

// What a workspace's Home shows in place of the app's.
struct HomeWorkspace_t
{
	QString m_szGroup; // empty: the app's own Home
	QString m_szMark;  // its logo stamped into...
	QString m_szSink;  // ...this picture (LogoPlaceholder)
	std::function<bool( const QString &szPath )> m_pfnTakes; // the recent files of its formats
	std::vector<QuickSetting_t> m_Settings;
};

// The tabs of Home's left card.
enum HomeTab_t
{
	HOME_TAB_RECENT,
	HOME_TAB_CONTINUE,
};

// How the recent files are shown.
enum class RecentView_t
{
	RECENT_VIEW_LIST,
	RECENT_VIEW_GRID,
	RECENT_VIEW_DETAILS,
};

class CHomePage : public QWidget
{
	Q_OBJECT

public:
	explicit CHomePage( QWidget *pParent = nullptr );

	// The recent files, newest first. Those no longer on disk are left out.
	void SetEntries( const std::vector<RecentEntry_t> &entries );
	void SetView( RecentView_t nView );
	[[nodiscard]] RecentView_t GetView() const { return m_nView; }
	// The tabs open now, in the workspaces' order; none hides the Continue card.
	void SetOpenTabs( const std::vector<OpenTab_t> &tabs );
	// The app's Home (an empty group) or a workspace's.
	void SetWorkspace( HomeWorkspace_t workspace );
	[[nodiscard]] const QString &GetWorkspace() const { return m_Workspace.m_szGroup; }
	// The New cards, for the window to answer: the app's, and a workspace's (its kinds only).
	[[nodiscard]] CNewPanel *GetNewPanel() const { return m_pNew; }
	[[nodiscard]] CNewPanel *GetWorkspaceNewPanel() const { return m_pWorkspaceNew; }
	// A workspace's own card at the top of the right column (the Models home's model browser),
	// kept by the page once given; none hides the card.
	void SetSideWidget( const QString &szTitle, QWidget *pWidget );
	[[nodiscard]] QWidget *GetSideWidget() const { return m_pSideWidget; }
	// The game card: the mounted game's icon (none: no game), what it holds, and a tip.
	void SetGame( const QIcon &icon, const QString &szText, const QString &szTip );
	// The lines under the name, one picked each time Home shows (data/splashes.txt).
	[[nodiscard]] static QStringList SplashLines();
	[[nodiscard]] QString GetSplash() const;
	// The changelog's section for a version ("0.99.1"), or its newest when it has none:
	// the heading's text and the section's Markdown.
	[[nodiscard]] static std::pair<QString, QString> ChangelogSection( const QString &szChangelog, const QString &szVersion );

signals:
	void OpenRequested( const QString &szPath );
	void RemoveRequested( const QString &szPath );
	void ContinueRequested( QWidget *pTab );
	// A workspace's Open button: the window asks for files of the workspace's kinds.
	void BrowseRequested();
	void PreferencesRequested();

protected:
	void showEvent( QShowEvent *pEvent ) override;
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	void Fill();
	void ShowMenu( const QString &szPath, const QPoint &globalAt );
	void PickSplash();
	void FillContinue();
	void FillQuickSettings();
	void ApplyColumns();

	std::vector<RecentEntry_t> m_Entries;
	std::vector<OpenTab_t> m_Tabs;
	HomeWorkspace_t m_Workspace;
	RecentView_t m_nView = RecentView_t::RECENT_VIEW_LIST;
	std::vector<QWidget *> m_Cards; // the page paints them and their shadows
	QLineEdit *m_pFilter = nullptr;
	QButtonGroup *m_pViews = nullptr;
	QStackedWidget *m_pStack = nullptr;
	QListWidget *m_pList = nullptr; // the list and the grid: one widget, two modes
	QTreeWidget *m_pDetails = nullptr;
	QTabBar *m_pTabBar = nullptr;       // Recent, Continue
	QStackedWidget *m_pPages = nullptr; // the tabs' pages
	QWidget *m_pViewButtons = nullptr;
	QWidget *m_pOpen = nullptr; // the card's foot, on a workspace's Home
	QTreeWidget *m_pContinue = nullptr;
	CLogoPlaceholder *m_pLogo = nullptr;
	QLabel *m_pName = nullptr;
	QWidget *m_pNewsCard = nullptr;
	QWidget *m_pNewCard = nullptr;
	QWidget *m_pWorkspaceNewCard = nullptr;
	CNewPanel *m_pWorkspaceNew = nullptr;
	QWidget *m_pQuickCard = nullptr;
	QWidget *m_pSideCard = nullptr;
	QLabel *m_pSideTitle = nullptr;
	QWidget *m_pSideWidget = nullptr;
	QSplitter *m_pColumns = nullptr; // left, middle, right
	QVBoxLayout *m_pRight = nullptr;
	QWidget *m_pQuickList = nullptr;
	QLabel *m_pSplash = nullptr;
	QTextBrowser *m_pChangelog = nullptr;
	CNewPanel *m_pNew = nullptr;
	QLabel *m_pGameIcon = nullptr;
	QLabel *m_pGameText = nullptr;
};
