// SPDX-License-Identifier: GPL-3.0-or-later
//! vomit-tools' demo reader in Rust, built beside the C++ one (`src/core/demo`) when
//! VOMIT_TOOLS_RUST is on. The C++ side calls it through `ffi` and keeps its own path, which
//! `VOMIT_TOOLS_DEMO_BACKEND=cpp` picks at run time.

pub mod bits;
pub mod ffi;
pub mod network;
pub mod players;
