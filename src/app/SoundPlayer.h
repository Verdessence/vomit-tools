//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Plays sounds for previews: files as they are, sound entries with their settings, and
//          whole soundscapes. Shared by every editor and preview; the audio device opens on first
//          use.
//
//===========================================================================//
#pragma once

#include <cstddef>
#include <deque>
#include <filesystem>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>

#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QString>

#include "audio/Audio.h"
#include "sound/SoundPlayback.h"

class QTimer;

namespace vt::vfs
{
class CFileSystem;
}

class CSoundPlayer : public QObject
{
	Q_OBJECT

public:
	// Tests pass Output::Offline: everything works, nothing is heard.
	explicit CSoundPlayer( const vt::vfs::CFileSystem &fileSystem, QObject *pParent = nullptr, vt::audio::CEngine::Output_t nOutput = vt::audio::CEngine::Output_t::OUTPUT_DEVICE );
	~CSoundPlayer() override;

	// False when no audio output can be opened; GetReason() says why.
	bool Available();
	[[nodiscard]] QString GetReason() const { return m_szReason; }

	// Every play call below replaces what was playing: one preview at a time.

	// A sound file's bytes as they are, from startSeconds on; loop uses the file's loop point.
	bool PlayData( const QString &szName, std::span<const std::byte> bytes, bool bLoop = false, double flStartSeconds = 0.0 );
	// A sound decoded already (a preview's, for its waveform): nothing is decoded again.
	bool PlayClip( const QString &szName, std::shared_ptr<const vt::audio::CClip> pClip, bool bLoop = false, double flStartSeconds = 0.0 );
	// A game sound ("sound/ambient/wind.wav") as it is, from the game or a mod folder on disk.
	bool PlayGameSound( const std::string &szGamePath, const std::filesystem::path &localRoot = {} );
	// A sound with its volume, pitch, looping and delay applied.
	bool Play( vt::sound::PlayRequest_t request, const std::filesystem::path &localRoot = {}, bool bUseLoopPoints = false );
	// Plays a soundscape until stopped: loops now, random sounds at their intervals.
	bool PlaySoundscape( const vt::sound::SoundscapePlan_t &plan, const QString &szName, const std::filesystem::path &localRoot = {} );

	void Stop();
	[[nodiscard]] bool IsPlaying() const { return m_bActive; }
	// A voice of its own beside whatever else plays (a map's ambient_generics while walking):
	// it stops nothing, and Stop stops it with the rest. With bUseLoopPoints a wave with loop
	// points loops. 0 when it can't play.
	vt::audio::CEngine::Voice_t PlayAlongside( vt::sound::PlayRequest_t request, bool bUseLoopPoints = true );
	void StopVoice( vt::audio::CEngine::Voice_t nVoice );
	void SetVoiceMix( vt::audio::CEngine::Voice_t nVoice, float flVolume, float flPan );
	void SetVoicePitch( vt::audio::CEngine::Voice_t nVoice, float flPitch );
	[[nodiscard]] bool IsVoicePlaying( vt::audio::CEngine::Voice_t nVoice );
	// Pausing, resuming and looping act on the voice the last play call started.
	void SetPaused( bool bPaused );
	[[nodiscard]] bool IsPaused();
	void SetLooping( bool bLoop );
	// The voice the last play call started (0 if it failed), and how far into its sound it is:
	// for drawing a playhead. nullopt once that voice has ended or been replaced.
	[[nodiscard]] vt::audio::CEngine::Voice_t GetLastVoice() const { return m_nLastVoice; }
	[[nodiscard]] std::optional<double> Position( vt::audio::CEngine::Voice_t nVoice );
	void SetVolume( float flVolume );

	// Listening from positions: where the listener stands and where env_soundscape's eight
	// position targets are, in world units (x to the right, y ahead). Sounds at a position are
	// then heard by distance and direction; off, positions aren't simulated.
	struct ListenScene_t
	{
		bool m_bOn = false;
		QPointF m_Listener;
		std::array<QPointF, 8> m_Positions;
	};
	// Remixes what is playing at once.
	void SetListenScene( const ListenScene_t &scene );
	[[nodiscard]] const ListenScene_t &GetListenScene() const { return m_Scene; }
	// The volume and pan a request gets in the scene (its own volume when listening is off).
	[[nodiscard]] vt::sound::PositionMix_t MixFor( const vt::sound::PlayRequest_t &request ) const;

	// Game files from the mounted game, else from the mod folder a file was opened from.
	[[nodiscard]] static std::optional<std::vector<std::byte>> ReadGameFile( const vt::vfs::CFileSystem &fileSystem, const std::string &szGamePath, const std::filesystem::path &localRoot );

signals:
	void Started( const QString &szDescription );
	void Stopped();
	void Failed( const QString &szMessage );
	// A sound at a position started, for the listening canvas to show.
	void PositionHeard( int nPosition );

private:
	std::shared_ptr<const vt::audio::CClip> Load( const std::string &szGamePath, const std::filesystem::path &localRoot );
	std::shared_ptr<const vt::audio::CClip> DecodeCached( const std::string &szKey, std::span<const std::byte> bytes, QString *pError );
	vt::audio::CEngine::Voice_t Start( std::shared_ptr<const vt::audio::CClip> pClip, const vt::sound::PlayRequest_t &request, double flStartSeconds = 0.0 );
	void Tick();
	void SetActive( bool bActive );

	const vt::vfs::CFileSystem &m_FileSystem;
	vt::audio::CEngine::Output_t m_nOutput;
	std::unique_ptr<vt::audio::CEngine> m_pEngine;
	bool m_bTriedEngine = false;
	QString m_szReason;
	float m_flVolume = 1.0f;
	vt::audio::CEngine::Voice_t m_nLastVoice = 0;

	std::map<std::string, std::shared_ptr<const vt::audio::CClip>> m_Cache;
	std::deque<std::string> m_CacheOrder;
	std::size_t m_nCacheBytes = 0;

	std::optional<vt::sound::CSoundscapeSimulation> m_Simulation;
	std::filesystem::path m_SimulationRoot;
	QString m_szSimulationName;
	QElapsedTimer m_Clock;
	QTimer *m_pTimer = nullptr;
	bool m_bActive = false;

	ListenScene_t m_Scene;
	std::map<vt::audio::CEngine::Voice_t, vt::sound::PlayRequest_t> m_Positioned; // playing voices at a position
};
