// SPDX-License-Identifier: GPL-3.0-or-later
//! vomit-tools' lighting preview bake, in Rust beside `src/core/map/Lighting.cpp` (which stays,
//! and is what bakes after an edit). Built with VOMIT_TOOLS_RUST; VOMIT_TOOLS_LIGHTING_BACKEND
//! picks either at run time.

pub mod bake;
pub mod ffi;
pub mod math;
pub mod parallel;
pub mod tracer;
