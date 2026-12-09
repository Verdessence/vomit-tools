//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The map's logic while walking in a 3D view: the logic, its preview, its HUD and
//          sounds, and the Game Log panel.
//
//===========================================================================//
#include "map/MapGame.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <numbers>
#include <string>

#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QTextCharFormat>
#include <QVBoxLayout>

#include "DemoHud.h"
#include "SoundPlayer.h"
#include "kv1/Kv1.h"
#include "map/Edit.h"
#include "map/MapDocument.h"
#include "map/MapEditor.h"
#include "map/Scene.h"
#include "sound/SoundPlayback.h"

namespace
{

// How long the log's newest lines stay over the view, and how many show there.
constexpr double LOG_OVERLAY_SECONDS = 6.0;
constexpr int LOG_OVERLAY_LINES = 6;
// The red over the view when the player is hurt fades over this long.
constexpr double HURT_FLASH_SECONDS = 0.4;
// ambient_generic's radius when it has none (the FGD's default).
constexpr double AMBIENT_DEFAULT_RADIUS = 1250.0;

//-----------------------------------------------------------------------------
// Purpose: "x y z" as a point; 0 0 0 for anything else.
//-----------------------------------------------------------------------------
vt::map::Point_t PointOf( const std::string &szValue )
{
	vt::map::Point_t point{};
	if ( std::sscanf( szValue.c_str(), "%lf %lf %lf", &point[ 0 ], &point[ 1 ], &point[ 2 ] ) != 3 )
		return {};
	return point;
}

//-----------------------------------------------------------------------------
// Purpose: A number key, or a fallback when it is empty or not a number.
//-----------------------------------------------------------------------------
double NumberOf( const std::string &szValue, double flDefault )
{
	char *pEnd = nullptr;
	const double flValue = std::strtod( szValue.c_str(), &pEnd );
	return pEnd == szValue.c_str() || !std::isfinite( flValue ) ? flDefault : flValue;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapGame::CMapGame( CMapEditor &editor, std::shared_ptr<const vt::map::CScene> pScene, const vt::map::MovementRules_t &rules, QObject *pParent )
	: QObject( pParent ),
	  m_Editor( editor ),
	  m_Rules( rules )
{
	m_pLogic = std::make_unique<vt::map::CMapLogic>( std::move( pScene ) );
	m_pWorld = std::make_unique<vt::map::CWalkWorld>( *m_pLogic->GetScene(), &m_pLogic->GetDynamicSolids() );
	// An edit made while the moved brushes are previewed would be made on top of them: the
	// preview ends first, and the view starts the logic again on the edited map.
	connect( &m_Editor.GetDocument(), &CMapDocument::AboutToEdit, this, [ this ] {
		if ( m_bPreviewing )
			return;
		EndPreview();
		// An edit says so twice (as it is made, and as its command first runs): one restart.
		if ( !m_bChanging )
		{
			m_bChanging = true;
			emit MapChanging();
		}
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapGame::~CMapGame()
{
	EndPreview();
	if ( m_pSounds )
		m_pSounds->Stop();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapGame::Start( const vt::map::WalkState_t &walk )
{
	m_pLogic->Start( walk );
	HandleEvents();
	ShowPlacements();
	emit LogChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapGame::Step( double flSeconds, vt::map::WalkState_t &walk, const vt::map::Point_t &eye, double flYaw )
{
	const std::uint64_t nLines = m_pLogic->GetLogCount();
	m_ListenEye = eye;
	m_flListenYaw = flYaw;
	m_pLogic->Step( flSeconds, *m_pWorld, m_Rules, walk );
	HandleEvents();
	ShowPlacements();
	MixSounds( eye, flYaw );
	// Messages whose time is up go.
	const double flNow = m_pLogic->GetTime();
	std::erase_if( m_Messages, [ & ]( const auto &entry ) { return flNow - entry.second.m_flStart > entry.second.m_Text.GetDuration(); } );
	if ( m_pLogic->GetLogCount() != nLines )
		emit LogChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapGame::Use( const vt::map::Point_t &eye, const vt::map::Point_t &forward )
{
	const bool bUsed = m_pLogic->Use( eye, forward, *m_pWorld );
	HandleEvents();
	ShowPlacements();
	emit LogChanged();
	return bUsed;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapGame::Shoot( const vt::map::Point_t &eye, const vt::map::Point_t &forward )
{
	const bool bHit = m_pLogic->Shoot( eye, forward, *m_pWorld );
	HandleEvents();
	ShowPlacements();
	emit LogChanged();
	return bHit;
}

//-----------------------------------------------------------------------------
// Purpose: "target input parameter...": the parameter is the rest of the line, spaces and all.
//-----------------------------------------------------------------------------
void CMapGame::Fire( const QString &szLine )
{
	const QStringList words = szLine.trimmed().split( QLatin1Char( ' ' ), Qt::SkipEmptyParts );
	if ( words.size() < 2 )
		return;
	const QString szParameter = words.size() > 2 ? words.mid( 2 ).join( QLatin1Char( ' ' ) ) : QString{};
	m_pLogic->Fire( words[ 0 ].toStdString(), words[ 1 ].toStdString(), szParameter.toStdString() );
	HandleEvents();
	ShowPlacements();
	emit LogChanged();
}

//-----------------------------------------------------------------------------
// Purpose: What the logic asked the view for since the last step.
//-----------------------------------------------------------------------------
void CMapGame::HandleEvents()
{
	for ( const vt::map::LogicEvent_t &event : m_pLogic->TakeEvents() )
	{
		switch ( event.m_nKind )
		{
			case vt::map::LogicEventKind_t::LOGIC_EVENT_MESSAGE:
			{
				// The keys as the game has them now (SetText changes the message).
				std::deque<std::string> values;
				vt::demo::HudText_t text = vt::demo::HudTextFromGameText( [ & ]( std::string_view szKey ) -> std::string_view {
					values.push_back( m_pLogic->GetValue( event.m_nEntity, szKey ) );
					return values.back();
				} );
				if ( !text.m_szText.empty() )
					m_Messages[ text.m_nChannel ] = { std::move( text ), m_pLogic->GetTime() };
				break;
			}
			case vt::map::LogicEventKind_t::LOGIC_EVENT_SOUND_START: StartSound( event.m_nEntity ); break;
			case vt::map::LogicEventKind_t::LOGIC_EVENT_SOUND_STOP: StopSound( event.m_nEntity ); break;
			case vt::map::LogicEventKind_t::LOGIC_EVENT_SOUND_CHANGE:
				if ( const auto found = m_Sounds.find( event.m_nEntity ); found != m_Sounds.end() )
				{
					found->second.m_flVolume = std::clamp( NumberOf( m_pLogic->GetValue( event.m_nEntity, "health" ), 10.0 ) / 10.0, 0.0, 1.0 );
					if ( m_pSounds )
						m_pSounds->SetVoicePitch( found->second.m_nVoice, static_cast<float>( std::clamp( NumberOf( m_pLogic->GetValue( event.m_nEntity, "pitch" ), 100.0 ), 1.0, 255.0 ) / 100.0 ) );
					MixSounds( m_ListenEye, m_flListenYaw );
				}
				break;
			case vt::map::LogicEventKind_t::LOGIC_EVENT_VIEW: m_View = event.m_Angles; break;
			case vt::map::LogicEventKind_t::LOGIC_EVENT_HURT: m_flHurtAt = m_pLogic->GetTime(); break;
			case vt::map::LogicEventKind_t::LOGIC_EVENT_DIED:
			{
				vt::demo::HudText_t text;
				text.m_nChannel = vt::demo::HUD_CHANNEL_COUNT; // a channel of its own, past the game's
				text.m_nColor1 = 0xff3c32ffu;
				text.m_szText = "You died (" + event.m_szText + ")";
				text.m_flHold = 2.0f;
				text.m_flFadeOut = 0.5f;
				text.m_flX = -1.0f;
				text.m_flY = 0.4f;
				m_Messages[ text.m_nChannel ] = { std::move( text ), m_pLogic->GetTime() };
				break;
			}
			// The particle systems' quads belong to their entities, which FrameFlags hides
			// while they are stopped.
			case vt::map::LogicEventKind_t::LOGIC_EVENT_PARTICLES_START:
			case vt::map::LogicEventKind_t::LOGIC_EVENT_PARTICLES_STOP: break;
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: Every entity the logic has moved drawn where it is, through the document's preview
//          (the map's text untouched); none moved, the preview ends.
//-----------------------------------------------------------------------------
void CMapGame::ShowPlacements()
{
	if ( m_bChanging || m_pLogic->GetPlacementGeneration() == m_nPlacementsShown )
		return;
	m_nPlacementsShown = m_pLogic->GetPlacementGeneration();
	CMapDocument &document = m_Editor.GetDocument();
	const vt::map::CScene &base = *m_pLogic->GetScene();
	vt::map::MapEdit_t edit;
	for ( const auto &[ nEntity, transform ] : m_pLogic->GetPlacements() )
	{
		if ( transform.IsIdentity() || nEntity >= base.m_Entities.size() )
			continue;
		vt::map::MapEdit_t one = vt::map::TransformObjects( base, { base.EntityObject( nEntity ) }, transform, true );
		std::ranges::move( one.m_Solids, std::back_inserter( edit.m_Solids ) );
		std::ranges::move( one.m_Entities, std::back_inserter( edit.m_Entities ) );
		std::ranges::move( one.m_SolidTransforms, std::back_inserter( edit.m_SolidTransforms ) );
	}
	if ( edit.IsEmpty() )
	{
		EndPreview();
		return;
	}
	// Only a preview of this game's own map: one begun on another snapshot (a tool's drag)
	// would be kept under it.
	if ( document.IsPreviewing() && !m_bPreviewShown )
		return;
	if ( !m_bPreviewShown && document.GetSharedScene() != m_pLogic->GetScene() )
		return;
	m_bPreviewing = true;
	document.Preview( edit );
	m_bPreviewing = false;
	m_bPreviewShown = true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapGame::EndPreview()
{
	if ( !m_bPreviewShown )
		return;
	m_bPreviewShown = false;
	m_bPreviewing = true;
	m_Editor.GetDocument().EndPreview();
	m_bPreviewing = false;
	m_nPlacementsShown = ~0ull;
}

//-----------------------------------------------------------------------------
// Purpose: An ambient_generic's sound from where it stands (or its source entity), at its
//          volume and pitch; its radius as a sound level (the SDK's ambient_generic turns a
//          radius into an attenuation that reaches nothing there), none for "play everywhere".
//-----------------------------------------------------------------------------
void CMapGame::StartSound( std::size_t nEntity )
{
	StopSound( nEntity );
	const std::string szSound = m_pLogic->GetValue( nEntity, "message" );
	if ( szSound.empty() )
		return;
	std::optional<vt::sound::PlayRequest_t> request = m_Editor.SoundRequest( QString::fromStdString( szSound ) );
	if ( !request || !m_Editor.GetSoundFiles() )
		return;
	if ( !m_pSounds || m_pSoundFiles != m_Editor.GetSoundFiles() )
	{
		if ( m_pSounds )
			m_pSounds->Stop();
		m_Sounds.clear();
		m_pSoundFiles = m_Editor.GetSoundFiles();
		m_pSounds = std::make_unique<CSoundPlayer>( *m_pSoundFiles, nullptr, m_Editor.GetAudioOutput() );
	}
	Sound_t sound;
	const vt::map::CScene &base = *m_pLogic->GetScene();
	sound.m_Origin = PointOf( m_pLogic->GetValue( nEntity, "origin" ) );
	// SourceEntityName plays it from another entity.
	const std::string szSource = m_pLogic->GetValue( nEntity, "SourceEntityName" );
	for ( std::size_t i = 0; !szSource.empty() && i < base.m_Map.m_Entities.size(); i++ )
		if ( vt::kv1::EqualsIgnoreCase( base.m_Map.m_Entities[ i ].GetValue( "targetname" ), szSource ) )
		{
			sound.m_Origin = PointOf( m_pLogic->GetValue( i, "origin" ) );
			break;
		}
	sound.m_flVolume = std::clamp( NumberOf( m_pLogic->GetValue( nEntity, "health" ), 10.0 ) / 10.0, 0.0, 1.0 );
	const double flRadius = NumberOf( m_pLogic->GetValue( nEntity, "radius" ), AMBIENT_DEFAULT_RADIUS );
	const std::uint32_t nFlags = static_cast<std::uint32_t>( NumberOf( m_pLogic->GetValue( nEntity, "spawnflags" ), 0.0 ) );
	if ( !( nFlags & 1 ) && flRadius > 0.0 )
		sound.m_SoundLevel = 40.0 + 20.0 * std::log10( flRadius / 36.0 );
	request->m_flPitch = std::clamp( NumberOf( m_pLogic->GetValue( nEntity, "pitch" ), request->m_flPitch ), 1.0, 255.0 );
	request->m_flVolume = 0.0; // MixSounds sets it from where the player is
	sound.m_nVoice = m_pSounds->PlayAlongside( std::move( *request ) );
	if ( sound.m_nVoice == 0 )
		return;
	m_Sounds[ nEntity ] = sound;
	MixSounds( m_ListenEye, m_flListenYaw );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapGame::StopSound( std::size_t nEntity )
{
	const auto found = m_Sounds.find( nEntity );
	if ( found == m_Sounds.end() )
		return;
	if ( m_pSounds )
		m_pSounds->StopVoice( found->second.m_nVoice );
	m_Sounds.erase( found );
}

//-----------------------------------------------------------------------------
// Purpose: Each sound's volume and pan from where the player hears: its distance in three
//          dimensions, its side from the way he faces. Ended ones are let go.
//-----------------------------------------------------------------------------
void CMapGame::MixSounds( const vt::map::Point_t &eye, double flYaw )
{
	if ( !m_pSounds )
		return;
	const double flYawRadians = flYaw * std::numbers::pi / 180.0;
	const vt::map::Point_t forward{ std::cos( flYawRadians ), std::sin( flYawRadians ), 0.0 };
	const vt::map::Point_t right{ std::sin( flYawRadians ), -std::cos( flYawRadians ), 0.0 };
	for ( auto it = m_Sounds.begin(); it != m_Sounds.end(); )
	{
		Sound_t &sound = it->second;
		if ( !m_pSounds->IsVoicePlaying( sound.m_nVoice ) )
		{
			it = m_Sounds.erase( it );
			continue;
		}
		const vt::map::Point_t delta = vt::map::Subtract( sound.m_Origin, eye );
		double flRight = vt::map::Dot( delta, right );
		double flAhead = vt::map::Dot( delta, forward );
		// MixAt reads a distance in the listener's plane: height counts toward it too.
		const double flFlat = std::hypot( flRight, flAhead );
		const double flWhole = vt::map::Length( delta );
		if ( flFlat > 1e-6 )
		{
			flRight *= flWhole / flFlat;
			flAhead *= flWhole / flFlat;
		}
		else
			flAhead = flWhole;
		const vt::sound::PositionMix_t mix = vt::sound::MixAt( sound.m_SoundLevel, flRight, flAhead );
		m_pSounds->SetVoiceMix( sound.m_nVoice, static_cast<float>( sound.m_flVolume * mix.m_flGain ), static_cast<float>( mix.m_flPan ) );
		++it;
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::shared_ptr<const std::vector<std::uint8_t>> CMapGame::FrameFlags( const std::shared_ptr<const std::vector<std::uint8_t>> &pFlags )
{
	if ( !pFlags )
		return pFlags;
	if ( m_pLogic->GetHiddenGeneration() != m_nFlagsHidden )
	{
		m_nFlagsHidden = m_pLogic->GetHiddenGeneration();
		m_Hidden = m_pLogic->GetHiddenObjects( true );
		m_pFlags.reset();
	}
	if ( m_pFlags && m_pFlagsFrom == pFlags )
		return m_pFlags;
	auto pOwn = std::make_shared<std::vector<std::uint8_t>>( *pFlags );
	for ( std::size_t i = 0; i < pOwn->size(); i++ )
	{
		( *pOwn )[ i ] &= static_cast<std::uint8_t>( ~vt::map::RASTER_OBJECT_SELECTED );
		if ( i < m_Hidden.size() && m_Hidden[ i ] )
			( *pOwn )[ i ] &= static_cast<std::uint8_t>( ~vt::map::RASTER_OBJECT_SHOWN );
	}
	m_pFlagsFrom = pFlags;
	m_pFlags = std::move( pOwn );
	return m_pFlags;
}

//-----------------------------------------------------------------------------
// Purpose: As the game's HUD: messages by channel, the health in the bottom left (red over
//          everything a moment after a hurt), and the newest lines of the log in the top left.
//-----------------------------------------------------------------------------
void CMapGame::Paint( QPainter &painter, const QRect &rect ) const
{
	painter.save();
	painter.setRenderHint( QPainter::TextAntialiasing, true );
	const double flNow = m_pLogic->GetTime();
	if ( flNow - m_flHurtAt < HURT_FLASH_SECONDS )
		painter.fillRect( rect, QColor( 200, 0, 0, static_cast<int>( 90.0 * ( 1.0 - ( flNow - m_flHurtAt ) / HURT_FLASH_SECONDS ) ) ) );
	const QFont font = DemoHudTextFont( rect.height() );
	for ( const auto &[ nChannel, message ] : m_Messages )
		DemoPaintHudText( painter, rect, message.m_Text, flNow - message.m_flStart, font );
	// The health, as CS:S shows it: a big amber number in the corner.
	QFont health = font;
	health.setBold( true );
	health.setPixelSize( std::max( 14, rect.height() / 18 ) );
	painter.setFont( health );
	const QString szHealth = QStringLiteral( "+ %1" ).arg( std::max( 0, static_cast<int>( std::ceil( m_pLogic->GetHealth() ) ) ) );
	const QRect healthRect = painter.fontMetrics().boundingRect( szHealth ).translated( rect.left() + 16, rect.bottom() - 16 - painter.fontMetrics().descent() );
	painter.fillRect( healthRect.adjusted( -8, -4, 8, 4 ), QColor( 0, 0, 0, 110 ) );
	painter.setPen( m_pLogic->GetHealth() > 25.0 ? QColor( 255, 176, 0, 220 ) : QColor( 255, 40, 40, 230 ) );
	painter.drawText( healthRect, Qt::AlignLeft | Qt::AlignVCenter, szHealth );
	// The log's newest lines while they are new.
	QStringList lines;
	std::vector<bool> problems;
	const std::deque<vt::map::LogicLine_t> &log = m_pLogic->GetLog();
	for ( auto it = log.rbegin(); it != log.rend() && lines.size() < LOG_OVERLAY_LINES && flNow - it->m_flTime < LOG_OVERLAY_SECONDS; ++it )
	{
		lines.prepend( QString::fromStdString( it->m_szText ) );
		problems.insert( problems.begin(), it->m_bProblem );
	}
	if ( !lines.isEmpty() )
	{
		QFont small = QFontDatabase::systemFont( QFontDatabase::FixedFont );
		small.setPixelSize( std::max( 10, rect.height() / 60 ) );
		painter.setFont( small );
		const QFontMetrics metrics( small );
		int nWidth = 0;
		for ( const QString &szLine : lines )
			nWidth = std::max( nWidth, metrics.horizontalAdvance( szLine ) );
		nWidth = std::min( nWidth, rect.width() - 24 );
		// Under the pane's name in its corner.
		const QRect back( rect.left() + 8, rect.top() + 30, nWidth + 8, static_cast<int>( lines.size() ) * metrics.height() + 6 );
		painter.fillRect( back, QColor( 0, 0, 0, 120 ) );
		for ( int i = 0; i < lines.size(); i++ )
		{
			painter.setPen( problems[ static_cast<std::size_t>( i ) ] ? QColor( 255, 120, 110 ) : QColor( 230, 230, 230 ) );
			painter.drawText( QRect( back.left() + 4, back.top() + 3 + i * metrics.height(), nWidth, metrics.height() ), Qt::AlignLeft | Qt::AlignVCenter, metrics.elidedText( lines[ i ], Qt::ElideRight, nWidth ) );
		}
	}
	painter.restore();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapGame::IsHudChanging() const
{
	const double flNow = m_pLogic->GetTime();
	const std::deque<vt::map::LogicLine_t> &log = m_pLogic->GetLog();
	return !m_Messages.empty() || flNow - m_flHurtAt < HURT_FLASH_SECONDS + 0.1 || ( !log.empty() && flNow - log.back().m_flTime < LOG_OVERLAY_SECONDS + 0.1 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::optional<std::array<double, 3>> CMapGame::TakeView()
{
	return std::exchange( m_View, std::nullopt );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<vt::demo::HudText_t> CMapGame::GetShownMessages() const
{
	std::vector<vt::demo::HudText_t> texts;
	for ( const auto &[ nChannel, message ] : m_Messages )
		texts.push_back( message.m_Text );
	return texts;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
std::vector<std::size_t> CMapGame::GetPlayingSounds() const
{
	std::vector<std::size_t> playing;
	for ( const auto &[ nEntity, sound ] : m_Sounds )
		playing.push_back( nEntity );
	std::ranges::sort( playing );
	return playing;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapGameLogPanel::CMapGameLogPanel( QWidget *pParent )
	: QWidget( pParent )
{
	auto *pLayout = new QVBoxLayout( this );
	m_pStatus = new QLabel( tr( "Walk as the player (Tools > Walk as the Player) to run the map's logic: what fires shows here." ), this );
	m_pStatus->setWordWrap( true );
	pLayout->addWidget( m_pStatus );
	m_pText = new QPlainTextEdit( this );
	m_pText->setObjectName( QStringLiteral( "mapGameLogText" ) );
	m_pText->setReadOnly( true );
	m_pText->setMaximumBlockCount( static_cast<int>( vt::map::LOGIC_LOG_LINES ) );
	m_pText->setLineWrapMode( QPlainTextEdit::NoWrap );
	m_pText->setFont( QFontDatabase::systemFont( QFontDatabase::FixedFont ) );
	pLayout->addWidget( m_pText, 1 );
	m_pFire = new QLineEdit( this );
	m_pFire->setObjectName( QStringLiteral( "mapGameLogFire" ) );
	m_pFire->setPlaceholderText( tr( "Send an input: target input parameter" ) );
	m_pFire->setToolTip( tr( "As the console's ent_fire: a target's name (or classname, or !player), an input and its parameter, sent now with the player as the activator." ) );
	m_pFire->setEnabled( false );
	pLayout->addWidget( m_pFire );
	connect( m_pFire, &QLineEdit::returnPressed, this, [ this ] {
		if ( !m_pGame || m_pFire->text().trimmed().isEmpty() )
			return;
		m_pGame->Fire( m_pFire->text() );
		m_pFire->clear();
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapGameLogPanel::SetGame( CMapGame *pGame )
{
	// (A game already gone has left m_pGame null: nullptr still means walking stopped.)
	if ( pGame && pGame == m_pGame )
		return;
	if ( m_pGame )
		disconnect( m_pGame, nullptr, this, nullptr );
	m_pGame = pGame;
	m_nShown = 0;
	m_pFire->setEnabled( pGame != nullptr );
	if ( !pGame )
	{
		m_pStatus->setText( tr( "Walking stopped: the last game's lines are kept until walking starts again." ) );
		return;
	}
	m_pText->clear();
	m_pStatus->setText( tr( "The map's logic as the game runs it: E uses, the left button shoots. Problems show in red." ) );
	connect( pGame, &CMapGame::LogChanged, this, &CMapGameLogPanel::Update );
	Update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapGameLogPanel::GetText() const
{
	return m_pText->toPlainText();
}

//-----------------------------------------------------------------------------
// Purpose: The lines since the last update (those the log has already let go are skipped).
//-----------------------------------------------------------------------------
void CMapGameLogPanel::Update()
{
	if ( !m_pGame )
		return;
	const vt::map::CMapLogic &logic = m_pGame->GetLogic();
	const std::uint64_t nCount = logic.GetLogCount();
	if ( nCount == m_nShown )
		return;
	const std::deque<vt::map::LogicLine_t> &log = logic.GetLog();
	const std::size_t nNew = static_cast<std::size_t>( std::min<std::uint64_t>( nCount - m_nShown, log.size() ) );
	m_nShown = nCount;
	QTextCharFormat normal;
	QTextCharFormat problem;
	problem.setForeground( QColor( 220, 60, 50 ) );
	QTextCursor cursor( m_pText->document() );
	cursor.movePosition( QTextCursor::End );
	for ( std::size_t i = log.size() - nNew; i < log.size(); i++ )
	{
		const vt::map::LogicLine_t &line = log[ i ];
		if ( !m_pText->document()->isEmpty() )
			cursor.insertBlock();
		cursor.insertText( QStringLiteral( "%1  %2" ).arg( line.m_flTime, 7, 'f', 2 ).arg( QString::fromStdString( line.m_szText ) ), line.m_bProblem ? problem : normal );
	}
	m_pText->moveCursor( QTextCursor::End );
	m_pText->ensureCursorVisible();
}
