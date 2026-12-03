// SPDX-License-Identifier: GPL-3.0-or-later
//! Valve Texture Format reading: the header, the resource list and where the pixels start
//! (`vtf::read`), and every image format the game ships decoded to RGBA8 or to light values
//! (`vtf::decode`, `vtf::decode_float`). VTFs come from anywhere (the file-manager thumbnailers
//! open every one in a folder that is browsed), so every size and offset is checked against
//! the file. Writing stays in the C++ (`src/core/texture/Vtf.cpp`): its input is our own.

pub mod ffi;
pub mod vtf;
