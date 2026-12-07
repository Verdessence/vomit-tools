//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Every model of the mounted game as a grid of pictures, searchable by name, material,
//          surface property or a texture it uses. A thread of its own reads each .mdl's header
//          first, so searching works straight away, then draws the pictures, the ones on screen
//          first. Pictures are kept on disk by the model's checksum, so the next time only new or
//          changed models are drawn again. The thread mounts the game for itself, so nothing the
//          rest of the window does with its files can change what it reads under it.
//
//===========================================================================//
#pragma once

#include <functional>

class CLoadingView;

#include "model/Model.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <QImage>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "vfs/Vfs.h"
#include "ModelDetails.h"

class QComboBox;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListView;
class QSlider;
class CModelList;
class CModelFilter;
class QSplitter;

// One model as the browser knows it.
struct BrowsedModel_t
{
	QString m_szPath;     // "models/props_c17/oildrum001.mdl"
	QString m_szSurface;  // $surfaceprop
	QStringList m_Textures; // as the model names them ("oildrum001")
	QStringList m_Folders;  // $cdmaterials ("models/props_c17/")
	int m_nChecksum = 0;
	int m_nBones = 0;
	int m_nSequences = 0;
	bool m_bHasMesh = false;
	bool m_bRead = false;     // the header has been read
	bool m_bPictured = false; // a picture was drawn, or tried and failed
	int m_nTriangles = -1;
	QImage m_Picture;
	QString m_szProblem;
};

class CModelBrowser : public QWidget
{
	Q_OBJECT

public:
	enum class Search_t
	{
		SEARCH_ANYTHING,
		SEARCH_NAME,
		SEARCH_MATERIAL,
		SEARCH_SURFACE
	};

	explicit CModelBrowser( const vt::vfs::CGameInfo &game, QWidget *pParent = nullptr );
	~CModelBrowser() override;

	// Runs the browser as a picker (for a map's model keys): a double click or OK picks; the
	// path picked ("models/props_c17/oildrum001.mdl"), if one was. szCurrent starts selected.
	// With pfnOpen, Open in Model Viewer closes the picker, picking nothing, and hands it the model.
	static std::optional<QString> Pick( QWidget *pParent, const vt::vfs::CGameInfo &game, const QString &szCurrent, const std::function<void( const QString & )> &pfnOpen = {} );
	// A double click picks the model (ModelPicked) in place of opening it, and the menus offer
	// Use in place of opening; szCurrent is selected once it is listed.
	void SetPicking( const QString &szCurrent );
	[[nodiscard]] QString GetCurrent() const;

	// Reads the game again (after it was mounted again, or another game was opened).
	void SetGame( const vt::vfs::CGameInfo &game );
	void SetDetailsReader( vt::model::Reader_t pfnRead, CModelDetails::Location_t pfnWhere );
	[[nodiscard]] CModelDetails *GetDetails() const { return m_pDetails; }
	// Search text and where to look; all the words must match.
	void SetSearch( const QString &szText, Search_t nWhere );

	[[nodiscard]] const std::vector<BrowsedModel_t> &GetModels() const;
	// Models shown with the search as it is.
	[[nodiscard]] QStringList GetShown() const;
	// Every header is read and every model has a picture (or failed to).
	[[nodiscard]] bool IsFinished() const;
	// The folder the pictures are kept in.
	[[nodiscard]] static QString CacheFolder();
	[[nodiscard]] static QImage SkinPicture( const QString &szModel, int nChecksum, int nSkin, const vt::model::Reader_t &pfnRead );

signals:
	void ModelPicked( const QString &szPath );
	void OpenModelRequested( const QString &szPath );
	void OpenMaterialRequested( const QString &szPath );
	void ShowInGameBrowser( const QString &szPath );
	// Whenever the count of read headers or drawn pictures changes.
	void Progress();

private:
	void Start( const vt::vfs::CGameInfo &game );
	void Stop();
	void Run( vt::vfs::CGameInfo game );
	// One of the threads that draw pictures, on a game mounted for it alone.
	void Draw( vt::vfs::CGameInfo game, int nGeneration, const QStringList &names, const std::vector<int> &checksums );
	void AskForVisible();

public:
	// Every row's picture, kept ones read too (they otherwise wait for their row to show).
	void AskForAll();

private:
	void UpdateCount();
	void SelectPath( const QString &szPath );

	vt::vfs::CGameInfo m_Game;
	vt::model::Reader_t m_pfnDetailsRead;
	CModelDetails::Location_t m_pfnWhere;
	CModelDetails *m_pDetails = nullptr;
	QSplitter *m_pSplitter = nullptr;
	CModelList *m_pList = nullptr;
	CModelFilter *m_pFilter = nullptr;
	QListView *m_pView = nullptr;
	CLoadingView *m_pLoading = nullptr;
	QLineEdit *m_pSearch = nullptr;
	QComboBox *m_pWhere = nullptr;
	QCheckBox *m_pWithoutMesh = nullptr;
	QSlider *m_pSize = nullptr;
	QLabel *m_pCount = nullptr;
	bool m_bPicking = false;
	QString m_szStart; // selected once listed, when picking

	std::thread m_Worker;
	std::vector<std::thread> m_Drawers;
	std::atomic<bool> m_bStop = false;
	std::atomic<bool> m_bFinished = false;
	std::atomic<int> m_nGeneration = 0; // which start the thread's calls belong to
	std::mutex m_Mutex;
	std::deque<int> m_Wanted; // rows to draw first, guarded by m_Mutex
	// Guarded by m_Mutex: the rows a picture was put up for, the next row the drawers look at
	// for one with no picture kept, and how many drawers are busy.
	std::vector<bool> m_Drawn;
	std::size_t m_nNext = 0;
	int m_nBusy = 0;
	std::condition_variable m_Wake; // a row asked for, or stopping
};
