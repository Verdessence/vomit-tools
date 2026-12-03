// SPDX-License-Identifier: GPL-3.0-or-later
//! Where the players of a demo were over its whole length: the Rust side of
//! `CPlayers::Read` (`src/core/demo/Players.cpp`), step for step. The frames come from the C++
//! side (`CDemo`), which has already read them.

use crate::network::{FlatProp, NetworkState, PropKind, ServerClass, ServerInfo};

const SLOT_ORIGIN: usize = 0;
const SLOT_ANGLES: usize = 1;
const SLOT_TEAM: usize = 2;
const SLOT_LIFE: usize = 3;
const SLOT_HEALTH: usize = 4;
const SLOT_FLAGS: usize = 5;
const SLOT_COUNT: usize = 6;

const PLAYER_FLAG_DUCKING: i32 = 1 << 1;
const USER_INFO_NAME: usize = 0;
const USER_INFO_NAME_SIZE: usize = 32;
const USER_INFO_USER_ID: usize = 32;
const USER_INFO_STEAM_ID: usize = 36;
const USER_INFO_STEAM_ID_SIZE: usize = 33;
const USER_INFO_ACCOUNT: usize = 72;
const USER_INFO_LOGO: usize = 112;
const USER_INFO_BOT: usize = 108;
const USER_INFO_SOURCE_TV: usize = 109;
const FALLBACK_MAX_CLIENTS: i32 = 64;
const PROGRESS_EVERY: usize = 256;

// The frame kinds' numbers, as the file has them.
pub const FRAME_SIGNON: u8 = 1;
pub const FRAME_PACKET: u8 = 2;
pub const FRAME_DATA_TABLES: u8 = 6;
pub const FRAME_STRING_TABLES: u8 = 8;
const CAMERA_SIZE: usize = 4 + 6 * 12;

/// A frame as `CDemo` lists it.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Frame {
    pub offset: u64,
    pub size: u32,
    pub tick: i32,
    pub kind: u8,
}

/// The same layout as the C++ `PlayerSample_t`.
#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq)]
pub struct Sample {
    pub tick: i32,
    pub origin: [f32; 3],
    pub pitch: f32,
    pub yaw: f32,
    pub health: i16,
    pub team: u8,
    pub alive: bool,
    pub ducked: bool,
    pub there: bool,
}

impl Sample {
    fn is_same_state(&self, other: &Sample) -> bool {
        self.origin == other.origin && self.pitch == other.pitch && self.yaw == other.yaw && self.health == other.health && self.team == other.team && self.alive == other.alive && self.ducked == other.ducked && self.there == other.there
    }
}

#[derive(Clone, Default)]
pub struct Identity {
    pub tick: i32,
    pub name: Vec<u8>,
    pub steam_id: Vec<u8>,
    pub account: u32,
    pub logo: u32,
    pub user_id: i32,
    pub bot: bool,
    pub source_tv: bool,
}

impl Identity {
    fn is_same_player(&self, other: &Identity) -> bool {
        self.name == other.name && self.steam_id == other.steam_id && self.user_id == other.user_id
    }
}

#[derive(Default)]
pub struct Track {
    pub entity: i32,
    pub samples: Vec<Sample>,
    pub identities: Vec<Identity>,
}

#[derive(Default)]
pub struct Players {
    pub tracks: Vec<Track>,
    pub server_info: Option<ServerInfo>,
    pub warning: String,
    pub snapshots: i32,
}

unsafe extern "C" {
    // libm's, so a pitch comes out as the C++ side's to the bit.
    fn remainder(x: f64, y: f64) -> f64;
}

fn watch_players(_: &ServerClass, props: &[FlatProp]) -> Vec<i32> {
    if !props.iter().any(|p| p.table == b"DT_BasePlayer") {
        return Vec::new();
    }
    let mut watch = vec![-1; props.len()];
    for (i, prop) in props.iter().enumerate() {
        let name = &prop.name[..];
        let vector = prop.kind == PropKind::Vector || prop.kind == PropKind::VectorXy;
        watch[i] = match name {
            b"m_vecOrigin" if vector => (SLOT_ORIGIN * 4) as i32,
            b"m_vecOrigin[2]" if prop.kind == PropKind::Float => (SLOT_ORIGIN * 4 + 2) as i32,
            b"m_angEyeAngles[0]" => (SLOT_ANGLES * 4) as i32,
            b"m_angEyeAngles" if vector => (SLOT_ANGLES * 4) as i32,
            b"m_angEyeAngles[1]" => (SLOT_ANGLES * 4 + 1) as i32,
            b"m_iTeamNum" => (SLOT_TEAM * 4) as i32,
            b"m_lifeState" => (SLOT_LIFE * 4) as i32,
            b"m_iHealth" => (SLOT_HEALTH * 4) as i32,
            b"m_fFlags" => (SLOT_FLAGS * 4) as i32,
            _ => -1,
        };
    }
    watch
}

fn read_field(data: &[u8], at: usize, size: usize) -> Vec<u8> {
    if data.len() < at + size {
        return Vec::new();
    }
    let field = &data[at..at + size];
    let end = field.iter().position(|&b| b == 0).unwrap_or(size);
    field[..end].to_vec()
}

fn u32_at(data: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(data[at..at + 4].try_into().unwrap())
}

/// A frame's block in the file; empty for a frame that has none.
pub fn frame_block<'a>(frame: &Frame, file: &'a [u8]) -> &'a [u8] {
    let mut at = frame.offset as usize + 1 + 4;
    match frame.kind {
        FRAME_SIGNON | FRAME_PACKET => at += CAMERA_SIZE + 8,
        FRAME_DATA_TABLES | FRAME_STRING_TABLES => {}
        _ => return &[],
    }
    if at + 4 > file.len() {
        return &[];
    }
    let length = i32::from_le_bytes(file[at..at + 4].try_into().unwrap());
    at += 4;
    if length < 0 || file.len() - at < length as usize {
        return &[];
    }
    &file[at..at + length as usize]
}

pub fn read(frames: &[Frame], file: &[u8], mut progress: impl FnMut(f64) -> bool) -> Players {
    let mut players = Players::default();
    let mut state = NetworkState::new(Some(watch_players), SLOT_COUNT as i32, 0);
    let mut tracks: Vec<Track> = Vec::new();
    let mut last_seen: Vec<i32> = Vec::new();
    let mut snapshots = 0u64;
    let mut names = 0u64;

    let mut last_tick = 0;
    for (i, frame) in frames.iter().enumerate() {
        if i % PROGRESS_EVERY == 0 && !progress(i as f64 / frames.len() as f64) {
            players.warning = "Reading the players was stopped.".into();
            break;
        }
        let tick = if frame.kind == FRAME_PACKET { frame.tick.max(last_tick) } else { last_tick };
        let read = match frame.kind {
            FRAME_SIGNON | FRAME_PACKET => state.read_packet(frame_block(frame, file)),
            FRAME_DATA_TABLES => state.read_data_tables(frame_block(frame, file)),
            FRAME_STRING_TABLES => state.read_string_tables(frame_block(frame, file)),
            _ => true,
        };
        // Nothing here reads the changed list; the C++ side's grows the same way.
        state.clear_changed();
        if !read {
            players.warning = format!("The players aren't followed past tick {last_tick}: {}.", state.error());
            break;
        }
        last_tick = tick;
        note_names(&state, tick, &mut names, &mut tracks, &mut last_seen);
        if state.snapshot_count() != snapshots {
            snapshots = state.snapshot_count();
            note_snapshot(&state, tick, &mut tracks, &mut last_seen);
        }
    }

    players.server_info = state.server_info().cloned();
    players.snapshots = snapshots as i32;
    for (n, mut track) in tracks.into_iter().enumerate() {
        if !track.samples.is_empty() {
            track.entity = n as i32;
            track.samples.shrink_to_fit();
            players.tracks.push(track);
        }
    }
    players
}

fn note_names(state: &NetworkState, tick: i32, names: &mut u64, tracks: &mut Vec<Track>, last_seen: &mut Vec<i32>) {
    let Some(table) = state.table(b"userinfo") else { return };
    if table.revision == *names {
        return;
    }
    *names = table.revision;
    for (i, entry) in table.entries.iter().enumerate() {
        let data = &entry.data[..];
        let mut identity = Identity {
            tick,
            name: read_field(data, USER_INFO_NAME, USER_INFO_NAME_SIZE),
            steam_id: read_field(data, USER_INFO_STEAM_ID, USER_INFO_STEAM_ID_SIZE),
            ..Default::default()
        };
        if data.len() > USER_INFO_SOURCE_TV {
            identity.user_id = u32_at(data, USER_INFO_USER_ID) as i32;
            identity.account = u32_at(data, USER_INFO_ACCOUNT);
            if data.len() >= USER_INFO_LOGO + 4 {
                identity.logo = u32_at(data, USER_INFO_LOGO);
            }
            identity.bot = data[USER_INFO_BOT] != 0 || identity.steam_id == b"BOT";
            identity.source_tv = data[USER_INFO_SOURCE_TV] != 0;
        }
        if tracks.len() <= i + 1 {
            if identity.name.is_empty() {
                continue;
            }
            tracks.resize_with(i + 2, Track::default);
            last_seen.resize(i + 2, 0);
        }
        let identities = &mut tracks[i + 1].identities;
        let add = match identities.last() {
            None => !identity.name.is_empty(),
            Some(last) => !last.is_same_player(&identity),
        };
        if add {
            identities.push(identity);
        }
    }
}

fn note_snapshot(state: &NetworkState, tick: i32, tracks: &mut Vec<Track>, last_seen: &mut Vec<i32>) {
    let entities = state.entities();
    let max_clients = match state.server_info() {
        Some(info) if info.max_clients > 0 => info.max_clients,
        _ => FALLBACK_MAX_CLIENTS,
    };
    let mut n_entity = 1;
    while n_entity <= max_clients && (n_entity as usize) < entities.len() {
        let n = n_entity as usize;
        n_entity += 1;
        let entity = &entities[n];
        let there = entity.class >= 0 && entity.values.len() == SLOT_COUNT;
        if tracks.len() <= n {
            if !there {
                continue;
            }
            tracks.resize_with(n + 1, Track::default);
            last_seen.resize(n + 1, 0);
        }
        let samples = &mut tracks[n].samples;
        if !there {
            if let Some(last) = samples.last_mut() {
                if last.there {
                    if last.tick >= tick {
                        last.there = false;
                    } else {
                        let mut gone = *last;
                        gone.tick = tick;
                        gone.there = false;
                        samples.push(gone);
                    }
                }
            }
            continue;
        }
        let v = &entity.values;
        let origin = v[SLOT_ORIGIN];
        let sample = Sample {
            tick,
            origin: [origin[0] as f32, origin[1] as f32, origin[2] as f32],
            pitch: unsafe { remainder(v[SLOT_ANGLES][0], 360.0) } as f32,
            yaw: v[SLOT_ANGLES][1] as f32,
            health: v[SLOT_HEALTH][0].clamp(-32768.0, 32767.0) as i16,
            team: v[SLOT_TEAM][0].clamp(0.0, 255.0) as u8,
            alive: v[SLOT_LIFE][0] == 0.0,
            ducked: (v[SLOT_FLAGS][0] as i32) & PLAYER_FLAG_DUCKING != 0,
            there: true,
        };
        if samples.last().is_none_or(|last| !last.is_same_state(&sample)) {
            if let Some(&last) = samples.last() {
                if last.there && last_seen[n] > last.tick && last_seen[n] < tick {
                    let mut held = last;
                    held.tick = last_seen[n];
                    samples.push(held);
                }
            }
            match samples.last_mut() {
                Some(last) if last.tick >= tick => *last = sample,
                _ => samples.push(sample),
            }
        }
        last_seen[n] = tick;
    }
}
