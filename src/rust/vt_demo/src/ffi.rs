// SPDX-License-Identifier: GPL-3.0-or-later
//! The C interface `src/core/demo/RustPlayers.cpp` calls (declared in `vt_demo.h`). The result
//! is Rust's until `vt_rs_players_free`; the C++ side copies out of it.

use std::ffi::c_void;

use crate::players::{self, Frame, Players, Sample};

#[repr(C)]
pub struct VtRsBytes {
    pub data: *const u8,
    pub size: usize,
}

impl VtRsBytes {
    fn of(bytes: &[u8]) -> Self {
        Self { data: bytes.as_ptr(), size: bytes.len() }
    }
}

#[repr(C)]
pub struct VtRsIdentity {
    pub tick: i32,
    pub name: VtRsBytes,
    pub steam_id: VtRsBytes,
    pub account: u32,
    pub logo: u32,
    pub user_id: i32,
    pub bot: bool,
    pub source_tv: bool,
}

#[repr(C)]
pub struct VtRsServerInfo {
    pub there: bool,
    pub protocol: i32,
    pub source_tv: bool,
    pub player_slot: i32,
    pub max_clients: i32,
    pub tick_interval: f32,
    pub map_hash: [u8; 16],
    pub game_dir: VtRsBytes,
    pub map: VtRsBytes,
    pub sky: VtRsBytes,
    pub host: VtRsBytes,
}

/// Told how far along (0 to 1); answers false to stop.
pub type VtRsProgress = Option<unsafe extern "C" fn(context: *mut c_void, part: f64) -> bool>;

/// # Safety
/// `frames` and `file` must point at `frame_count` frames and `file_size` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_players_read(frames: *const Frame, frame_count: usize, file: *const u8, file_size: usize, progress: VtRsProgress, context: *mut c_void) -> *mut Players {
    let frames = if frame_count == 0 { &[][..] } else { unsafe { std::slice::from_raw_parts(frames, frame_count) } };
    let file = if file_size == 0 { &[][..] } else { unsafe { std::slice::from_raw_parts(file, file_size) } };
    let result = players::read(frames, file, |part| match progress {
        Some(pfn) => unsafe { pfn(context, part) },
        None => true,
    });
    Box::into_raw(Box::new(result))
}

/// # Safety
/// `players` must come from `vt_rs_players_read`, not yet freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_players_free(players: *mut Players) {
    if !players.is_null() {
        drop(unsafe { Box::from_raw(players) });
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_track_count(players: &Players) -> usize {
    players.tracks.len()
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_track_entity(players: &Players, track: usize) -> i32 {
    players.tracks[track].entity
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_samples(players: &Players, track: usize, count: &mut usize) -> *const Sample {
    let samples = &players.tracks[track].samples;
    *count = samples.len();
    samples.as_ptr()
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_identity_count(players: &Players, track: usize) -> usize {
    players.tracks[track].identities.len()
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_identity(players: &Players, track: usize, identity: usize) -> VtRsIdentity {
    let id = &players.tracks[track].identities[identity];
    VtRsIdentity { tick: id.tick, name: VtRsBytes::of(&id.name), steam_id: VtRsBytes::of(&id.steam_id), account: id.account, logo: id.logo, user_id: id.user_id, bot: id.bot, source_tv: id.source_tv }
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_server_info(players: &Players) -> VtRsServerInfo {
    match &players.server_info {
        Some(s) => VtRsServerInfo {
            there: true,
            protocol: s.protocol,
            source_tv: s.source_tv,
            player_slot: s.player_slot,
            max_clients: s.max_clients,
            tick_interval: s.tick_interval,
            map_hash: s.map_hash,
            game_dir: VtRsBytes::of(&s.game_dir),
            map: VtRsBytes::of(&s.map),
            sky: VtRsBytes::of(&s.sky),
            host: VtRsBytes::of(&s.host),
        },
        None => VtRsServerInfo { there: false, protocol: 0, source_tv: false, player_slot: 0, max_clients: 0, tick_interval: 0.0, map_hash: [0; 16], game_dir: VtRsBytes::of(&[]), map: VtRsBytes::of(&[]), sky: VtRsBytes::of(&[]), host: VtRsBytes::of(&[]) },
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_warning(players: &Players) -> VtRsBytes {
    VtRsBytes::of(players.warning.as_bytes())
}

#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_players_snapshot_count(players: &Players) -> i32 {
    players.snapshots
}

/// "vt_demo 0.1.0, rustc 1.100.0": what was built in, for the About dialog.
#[unsafe(no_mangle)]
pub extern "C" fn vt_rs_version() -> VtRsBytes {
    const VERSION: &str = concat!("vt_demo ", env!("CARGO_PKG_VERSION"), ", ", env!("VT_RUSTC_VERSION"));
    VtRsBytes::of(VERSION.as_bytes())
}
