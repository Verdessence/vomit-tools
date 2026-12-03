// SPDX-License-Identifier: GPL-3.0-or-later
//! The Rust parts in one static library: two static libraries would each bring the standard
//! library along, and clash when linked into one program. Each crate's C interface is its own
//! (`vt_bsp.h`, `vt_demo.h`, `vt_lighting.h`, `vt_shader.h`, `vt_texture.h`).

pub use vt_bsp as bsp;
pub use vt_demo as demo;
pub use vt_lighting as lighting;
pub use vt_shader as shader;
pub use vt_texture as texture;
