// SPDX-License-Identifier: GPL-3.0-or-later
//! Compiled maps (.bsp) read from bytes: the header's lump table, LZMA lumps (unpacked by the
//! caller's function, so the workspace needs no crates from outside), the entity lump's text,
//! lump files, the lumps' records as typed arrays, the static props and the visibility rows.
//! `src/core/bsp` turns those into its own types; nothing here trusts a count or an offset.

pub mod bsp;
pub mod ffi;
pub mod records;
