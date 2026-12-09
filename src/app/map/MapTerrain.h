//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Terrain Generator panel: a landform (by category, then type), the numbers all
//          landforms share and its own (a cave system's chambers, a river's depth), the box it
//          fills (the block tool's, the ground over it
//          drawn in the views as lines), the ground drawn from above as the numbers change,
//          numbers suggested for the box; Create makes it as displacements (map/Terrain.h).
//
//===========================================================================//
#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <QImage>
#include <QVariantMap>
#include <QWidget>

#include "map/Terrain.h"

namespace vt::map
{
struct Heightmap_t;
struct TerrainGuess_t;
} // namespace vt::map
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;

// Work on the ground done on a thread of its own, only the newest asked for: dragging the
// box asks at every step (a cave system's picture takes a fifth of a second on a big box), and
// the steps the thread never reached are skipped. What a job finds is handed back on the
// window's thread, newer replacing older, never the other way round.
class CTerrainJobs : public QObject
{
public:
	// Runs on the thread; what it gives back runs on the window's.
	using Job_t = std::function<std::function<void()>()>;

	explicit CTerrainJobs( QObject *pParent = nullptr );
	~CTerrainJobs() override;
	void Ask( Job_t pfnJob );
	// The newest job done here and now if it hasn't been handed back yet, for what can't wait
	// for the thread (tests reading the result straight after a change).
	void Finish();

private:
	void Run();
	void HandBack( std::uint64_t nJob, const std::function<void()> &pfnResult );

	std::mutex m_Mutex;
	std::condition_variable m_Wake;
	Job_t m_pfnNewest;         // the last asked for, kept for Finish
	bool m_bWaiting = false;   // m_pfnNewest not yet taken up by the thread
	std::uint64_t m_nAsked = 0; // the newest job's number
	std::uint64_t m_nShown = 0; // the newest handed back (the window's thread only)
	bool m_bStop = false;
	std::thread m_Thread;
};

// The ground from above, lit from the top left, dark low and light high; drawn on a thread.
class CTerrainPreview : public QWidget
{
	Q_OBJECT

public:
	explicit CTerrainPreview( QWidget *pParent = nullptr );
	void SetTerrain( const vt::map::TerrainParams_t &params, const vt::map::Box_t &box );
	// The picture of the last ground given, waiting for it if the thread is still drawing.
	[[nodiscard]] const QImage &GetImage();
	[[nodiscard]] static QImage MakeImage( const vt::map::TerrainParams_t &params, const vt::map::Box_t &box );

protected:
	void paintEvent( QPaintEvent *pEvent ) override;

private:
	QImage m_Image;
	CTerrainJobs *m_pJobs = nullptr;
};

class CMapTerrainPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CMapTerrainPanel( QWidget *pParent = nullptr );

	[[nodiscard]] vt::map::Box_t GetBox() const;
	void SetBox( const vt::map::Box_t &box );
	// The numbers, with the site around the box when the sides meet it.
	[[nodiscard]] vt::map::TerrainParams_t GetParams() const;
	[[nodiscard]] vt::map::TerrainKind_t GetKind() const;
	[[nodiscard]] CTerrainPreview *GetPreview() const { return m_pPreview; }
	// What looks at the map around a box (the editor's); none without a map.
	void SetSiteSource( std::function<std::optional<vt::map::TerrainSite_t>( const vt::map::Box_t & )> pfnSite ) { m_pfnSite = std::move( pfnSite ); }
	// The map changed: the site is looked at again when next needed.
	void ForgetSite();
	// The numbers SuggestTerrain gave, and why, shown under the buttons.
	void ApplySuggestion( const vt::map::TerrainSuggestion_t &suggestion );
	// The landform chosen, its category with it.
	void SelectKind( vt::map::TerrainKind_t nKind );
	// Preview checked: the views draw the ground over the block tool's box while the panel shows.
	[[nodiscard]] bool IsPreviewing() const;
	// The landform's control points (TerrainParams_t::m_ControlPoints), listed in the panel
	// and laid out with the spline tool. The chosen ones are the list's selected rows; the
	// current one (what Add joins) is its current row when chosen, else the first chosen,
	// else -1.
	[[nodiscard]] const std::vector<vt::map::TerrainControlPoint_t> &GetControlPoints() const { return m_ControlPoints; }
	void SetControlPoints( std::vector<vt::map::TerrainControlPoint_t> points );
	[[nodiscard]] int GetCurrentControlPoint() const;
	void SetCurrentControlPoint( int nPoint );
	[[nodiscard]] std::vector<int> GetChosenControlPoints() const;
	[[nodiscard]] bool IsControlPointChosen( int nPoint ) const;
	// Chosen alone, or (bToggle) added to the choice or taken out of it.
	void ChooseControlPoint( int nPoint, bool bToggle );
	void ChooseControlPoints( const std::vector<int> &points );
	// A point added after the current one (joined to it, a step on along the box), else in
	// the box's middle; points taken out (their children joined to their parents).
	void AddControlPoint();
	// One where a click put it (joined to the current point), at a height given or the default.
	void AddControlPointAt( double x, double y, std::optional<double> z = std::nullopt );
	// Where a new point stands when nothing says: a cave's floor, a gorge's bed, the ground.
	[[nodiscard]] double DefaultControlHeight( double x, double y ) const;
	void RemoveControlPoints( std::vector<int> points );
	// Each path of the points as the spline tool draws it, sampled; worked out again only when
	// the points or the landform's width change (the views draw them at every repaint).
	[[nodiscard]] const std::vector<std::vector<vt::map::Point_t>> &GetControlCurves() const;
	// A terrain kept in the map taken up (Verd 2026-12-09): every field, the box and the points
	// as it was made, and Create makes it again in place (with the faces it had) until
	// StopEditing; 0 when making a new one.
	void EditTerrain( int nId, const vt::map::TerrainMade_t &made );
	// Only the editing state: the fields are as the terrain was just made from them.
	void MarkEditing( int nId, const vt::map::TerrainMade_t &made );
	[[nodiscard]] int GetEditingTerrain() const { return m_nEditing; }
	[[nodiscard]] const vt::map::TerrainMade_t &GetEditingFaces() const { return m_Editing; }
	void StopEditing();
	// A height map as the ground (Verd 2026-12-09, "import noise"): the picture read, "Ground
	// from <file>" checked, and with bGuess its landform guessed on a thread (GuessTerrain),
	// the fields set to the guess when it comes and the advice saying why. False, with the
	// advice saying why, when the picture can't be read.
	bool LoadHeightmap( const QString &szPath, bool bGuess );
	[[nodiscard]] bool IsGuessing() const { return m_bGuessing; }

signals:
	// Create was pressed, with numbers that make displacements.
	void CreateRequested();
	void SuggestRequested();
	// The control points to be laid out with the spline tool.
	void SplineToolRequested();
	// The box's fields edited by hand.
	void BoxEdited();
	// Anything that changes the ground (the box or a number), Preview, or the panel shown or
	// hidden.
	void Changed();

protected:
	void showEvent( QShowEvent *pEvent ) override;
	void hideEvent( QHideEvent *pEvent ) override;
	void keyPressEvent( QKeyEvent *pEvent ) override;

private:
	void Update();
	// The Type list: the landforms of a category, the kind given chosen (else the first).
	void FillKinds( vt::map::TerrainCategory_t nCategory, vt::map::TerrainKind_t nKind );
	// The chosen landform's own fields (TerrainKindInfo_t::m_Options), made again when it changes.
	void BuildOptions();
	// What was typed for a landform's option, else its default.
	[[nodiscard]] double OptionValue( vt::map::TerrainKind_t nKind, const vt::map::TerrainOption_t &option ) const;
	[[nodiscard]] const vt::map::TerrainSite_t &SiteFor( const vt::map::Box_t &box ) const;
	// The list made again from m_ControlPoints, the chosen row kept.
	void FillControlPoints();
	// A cell typed in: its number taken, or the row put back as it was.
	void ReadControlPoint( int nRow, int nColumn );
	// The fields as last left (QSettings map/terrain: the landform, its numbers, each landform's
	// own values), so the panel comes back as it was in a new tab or after a restart. Not the
	// box (the block tool's) nor control points (a terrain's own).
	[[nodiscard]] QVariantMap GetSettings() const;
	void RestoreSettings();
	void SaveSettings();
	QVariantMap m_SavedSettings; // what QSettings holds, as this panel last read or wrote it
	// Import Height Map's window, then LoadHeightmap with a guess.
	void ImportHeightmap();
	void ApplyGuess( const vt::map::TerrainGuess_t &guess );
	std::shared_ptr<const vt::map::Heightmap_t> m_pHeightmap;
	QString m_szHeightmap;                // its file
	QCheckBox *m_pUseHeightmap = nullptr; // "Ground from <file>": unchecked, the seed's ground
	bool m_bGuessing = false;
	int m_nGuess = 0; // the last guess asked for: one coming back after a newer was asked is dropped

	static constexpr int NUMBER_WIDTH = 64;

	QComboBox *m_pCategory = nullptr;
	QComboBox *m_pKind = nullptr;
	QComboBox *m_pEdge = nullptr;
	std::array<QDoubleSpinBox *, 3> m_Mins{};
	std::array<QDoubleSpinBox *, 3> m_Maxs{};
	QSpinBox *m_pSeed = nullptr;
	QDoubleSpinBox *m_pTileSize = nullptr;
	QComboBox *m_pPower = nullptr;
	QDoubleSpinBox *m_pFeatureSize = nullptr;
	QSpinBox *m_pOctaves = nullptr;
	QDoubleSpinBox *m_pRoughness = nullptr;
	QWidget *m_pOptionsHost = nullptr;
	QWidget *m_pOptions = nullptr;
	std::optional<vt::map::TerrainKind_t> m_nOptionsKind; // whose fields m_pOptions holds
	// Each landform's options as typed, kept while another is shown.
	std::map<vt::map::TerrainKind_t, std::map<std::string, double, std::less<>>> m_OptionValues;
	QCheckBox *m_pSlopeAlpha = nullptr;
	QCheckBox *m_pOpenEnds = nullptr;
	QCheckBox *m_pCaveWalls = nullptr;
	QCheckBox *m_pShowInViews = nullptr;
	QCheckBox *m_pEvenTexture = nullptr;
	QLabel *m_pAdvice = nullptr;
	CTerrainPreview *m_pPreview = nullptr;
	std::function<std::optional<vt::map::TerrainSite_t>( const vt::map::Box_t & )> m_pfnSite;
	mutable std::optional<vt::map::Box_t> m_SiteBox; // what m_Site was looked at for
	mutable vt::map::TerrainSite_t m_Site;
	QLabel *m_pSummary = nullptr;
	QPushButton *m_pOk = nullptr;
	QWidget *m_pPointsHost = nullptr;
	QTableWidget *m_pPoints = nullptr;
	QPushButton *m_pSplineButton = nullptr;
	mutable std::vector<std::vector<vt::map::Point_t>> m_ControlCurves;
	mutable std::optional<std::pair<std::vector<vt::map::TerrainControlPoint_t>, double>> m_ControlCurvesFor;
	QDoubleSpinBox *m_pWinding = nullptr;
	std::vector<vt::map::TerrainControlPoint_t> m_ControlPoints;
	int m_nEditing = 0;
	vt::map::TerrainMade_t m_Editing; // its faces (the numbers are the fields')
	QWidget *m_pEditingHost = nullptr;
	QLabel *m_pEditingLabel = nullptr;
};
