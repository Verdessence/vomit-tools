// SPDX-License-Identifier: GPL-3.0-or-later
//! Source's compiled shaders: the .vcs files under shaders/fxc (and psh, vsh), each combination
//! of a shader's static and dynamic options as Direct3D 9 bytecode. `src/core/shader/Vcs.cpp`
//! reads them through `ffi` (`vt_shader.h`).

pub mod ffi;
pub mod vcs;
