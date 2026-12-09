//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's logic while walking in a 3D view (Verd 2026-12-09: "pseudo-game preview";
//          he chose the map's logic first): map/Logic run each step before the player's own,
//          its moving brushes and what rides them shown through the document's preview (the
//          map itself unchanged), what the game doesn't draw left out of the view, game_text
//          messages on the view as the game's HUD shows them, ambient_generic sounds heard from
//          where they are, and every output and input in the Game Log panel.
//
//===========================================================================//
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QPointer>
#include <QWidget>

#include "audio/Audio.h"
#include "demo/Feed.h"
#include "map/Logic.h"
#include "map/Walk.h"

namespace vt::vfs
{
class CFileSystem;
}

class CMapEditor;
class CSoundPlayer;
class QLineEdit;
class QPainter;
class QPlainTextEdit;
class QLabel;

class CMapGame : public QObject
{
	Q_OBJECT

public:
	// The logic of pScene (the map as it is when walking begins); its walk world leaves out
	// what the logic moves or takes away and gets those as moving shapes.
	CMapGame( CMapEditor &editor, std::shared_ptr<const vt::map::CScene> pScene, const vt::map::MovementRules_t &rules, QObject *pParent = nullptr );
	~CMapGame() override; // the preview ended, the sounds stopped

	// The map spawns with the player standing as walk has him.
	void Start( const vt::map::WalkState_t &walk );
	// A step of the game before the player's own (StepWalk on GetWorld()): eye and yaw are
	// where he hears from.
	void Step( double flSeconds, vt::map::WalkState_t &walk, const vt::map::Point_t &eye, double flYaw );
	// E and the left button.
	bool Use( const vt::map::Point_t &eye, const vt::map::Point_t &forward );
	bool Shoot( const vt::map::Point_t &eye, const vt::map::Point_t &forward );
	// An input sent by hand (the Game Log's line, as the console's ent_fire).
	void Fire( const QString &szLine );

	[[nodiscard]] vt::map::CWalkWorld &GetWorld() { return *m_pWorld; }
	[[nodiscard]] const vt::map::CMapLogic &GetLogic() const { return *m_pLogic; }
	[[nodiscard]] vt::map::CMapLogic &GetLogic() { return *m_pLogic; }
	// The frame's object flags with what the game doesn't draw left out and nothing selected;
	// kept until either changes, so the card isn't sent new flags each frame.
	[[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> FrameFlags( const std::shared_ptr<const std::vector<std::uint8_t>> &pFlags );
	// The HUD: messages, health, and the last lines of the log for a few seconds.
	void Paint( QPainter &painter, const QRect &rect ) const;
	// Something on the HUD changes with time alone (a message fading, the log's lines going).
	[[nodiscard]] bool IsHudChanging() const;
	// The angles a teleport turned the player to, once each.
	[[nodiscard]] std::optional<std::array<double, 3>> TakeView();
	// The messages showing now (channel by channel), for tests.
	[[nodiscard]] std::vector<vt::demo::HudText_t> GetShownMessages() const;
	// The ambient_generics playing now (entity index), for tests.
	[[nodiscard]] std::vector<std::size_t> GetPlayingSounds() const;

signals:
	void LogChanged();
	// An edit, undo or redo is about to change the map: the game's preview has ended, and the
	// walking view starts the logic again on the map as edited.
	void MapChanging();

private:
	void HandleEvents();
	void ShowPlacements();
	void EndPreview();
	void StartSound( std::size_t nEntity );
	void StopSound( std::size_t nEntity );
	void MixSounds( const vt::map::Point_t &eye, double flYaw );

	CMapEditor &m_Editor;
	std::unique_ptr<vt::map::CMapLogic> m_pLogic;
	std::unique_ptr<vt::map::CWalkWorld> m_pWorld;
	vt::map::MovementRules_t m_Rules;
	bool m_bPreviewing = false; // our own Preview and EndPreview calls under way
	bool m_bChanging = false;   // the map is being edited: the view starts a new game
	bool m_bPreviewShown = false;
	std::uint64_t m_nPlacementsShown = ~0ull;
	// FrameFlags' last answer and what it was made from.
	std::shared_ptr<const std::vector<std::uint8_t>> m_pFlagsFrom;
	std::shared_ptr<const std::vector<std::uint8_t>> m_pFlags;
	std::uint64_t m_nFlagsHidden = ~0ull;
	std::vector<std::uint8_t> m_Hidden;
	// A message on each channel and when it was shown (the logic's time).
	struct Message_t
	{
		vt::demo::HudText_t m_Text;
		double m_flStart = 0.0;
	};
	std::map<int, Message_t> m_Messages;
	struct Sound_t
	{
		vt::audio::CEngine::Voice_t m_nVoice = 0;
		vt::map::Point_t m_Origin{};
		std::optional<double> m_SoundLevel; // none: heard everywhere
		double m_flVolume = 1.0;
	};
	std::unordered_map<std::size_t, Sound_t> m_Sounds;
	std::shared_ptr<const vt::vfs::CFileSystem> m_pSoundFiles; // what m_pSounds reads from
	std::unique_ptr<CSoundPlayer> m_pSounds;
	vt::map::Point_t m_ListenEye{};
	double m_flListenYaw = 0.0;
	std::optional<std::array<double, 3>> m_View;
	double m_flHurtAt = -100.0; // the HUD's red flash
};

// The Game Log panel: the logic's lines as they come, problems in red, and a line to send an
// input by hand ("target input parameter", as ent_fire takes it).
class CMapGameLogPanel : public QWidget
{
	Q_OBJECT

public:
	explicit CMapGameLogPanel( QWidget *pParent = nullptr );
	// The game whose log shows; nullptr when walking stops (its lines stay).
	void SetGame( CMapGame *pGame );
	[[nodiscard]] QString GetText() const;

private:
	void Update();

	QPointer<CMapGame> m_pGame;
	std::uint64_t m_nShown = 0;
	QPlainTextEdit *m_pText = nullptr;
	QLineEdit *m_pFire = nullptr;
	QLabel *m_pStatus = nullptr;
};
