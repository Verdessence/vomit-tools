// SPDX-License-Identifier: GPL-3.0-or-later
//! The C interface `src/core/shader/Vcs.cpp` calls (declared in `vt_shader.h`). A read file is
//! Rust's until `vt_rs_vcs_free`; the C++ copies its combos out.

use std::ffi::c_void;

use crate::vcs::{self, VcsFile};

/// Unpacks LZMA for the reader: (context, the 5 property bytes, the packed bytes and their
/// count, where the unpacked bytes go and how many there are), true when they all came out.
pub type VtRsUnpackLzma = Option<unsafe extern "C" fn(context: *mut c_void, properties: *const u8, packed: *const u8, packed_size: usize, out: *mut u8, out_size: usize) -> bool>;

#[repr(C)]
pub struct VtRsVcsCombo {
    pub static_combo: u32,
    pub dynamic_combo: u32,
    pub tokens: *const u32,
    pub token_count: usize,
}

#[repr(C)]
pub struct VtRsVcsAlias {
    pub static_combo: u32,
    pub source: u32,
}

/// What a read gives the C++: the header, the combos and aliases (pointing into the file kept
/// beside them), or why it couldn't be read (`error` not null, the rest empty).
#[repr(C)]
pub struct VtRsVcs {
    pub version: i32,
    pub total_combos: i32,
    pub dynamic_combos: i32,
    pub flags: u32,
    pub centroid_mask: u32,
    pub source_crc: u32,
    pub combos: *const VtRsVcsCombo,
    pub combo_count: usize,
    pub aliases: *const VtRsVcsAlias,
    pub alias_count: usize,
    pub error: *const u8, // UTF-8, error_size bytes; null when the file was read
    pub error_size: usize,
}

/// The view above and what it points into; the view first, so a pointer to it is one to this.
#[repr(C)]
struct Owned {
    view: VtRsVcs,
    _file: Option<VcsFile>,
    _combos: Vec<VtRsVcsCombo>,
    _aliases: Vec<VtRsVcsAlias>,
    _error: String,
}

/// Reads a .vcs; never null. Free it with `vt_rs_vcs_free`.
///
/// # Safety
/// `bytes` must point at `size` bytes (or be null with 0), valid until this returns; `unpack`
/// is called with `context` while this runs.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_vcs_read(bytes: *const u8, size: usize, unpack: VtRsUnpackLzma, context: *mut c_void) -> *const VtRsVcs {
    let bytes = if size == 0 || bytes.is_null() { &[][..] } else { unsafe { std::slice::from_raw_parts(bytes, size) } };
    let mut unpack_with = |properties: &[u8], packed: &[u8], unpacked: usize| -> Option<Vec<u8>> {
        let pfn = unpack?;
        let mut out = vec![0u8; unpacked];
        let ok = unsafe { pfn(context, properties.as_ptr(), packed.as_ptr(), packed.len(), out.as_mut_ptr(), out.len()) };
        ok.then_some(out)
    };
    let empty = VtRsVcs {
        version: 0,
        total_combos: 0,
        dynamic_combos: 0,
        flags: 0,
        centroid_mask: 0,
        source_crc: 0,
        combos: std::ptr::null(),
        combo_count: 0,
        aliases: std::ptr::null(),
        alias_count: 0,
        error: std::ptr::null(),
        error_size: 0,
    };
    let owned = match vcs::read_vcs(bytes, &mut unpack_with) {
        Ok(file) => {
            let combos: Vec<VtRsVcsCombo> = file.combos.iter().map(|combo| VtRsVcsCombo { static_combo: combo.static_combo, dynamic_combo: combo.dynamic_combo, tokens: combo.tokens.as_ptr(), token_count: combo.tokens.len() }).collect();
            let aliases: Vec<VtRsVcsAlias> = file.aliases.iter().map(|&(static_combo, source)| VtRsVcsAlias { static_combo, source }).collect();
            let view = VtRsVcs {
                version: file.version,
                total_combos: file.total_combos,
                dynamic_combos: file.dynamic_combos,
                flags: file.flags,
                centroid_mask: file.centroid_mask,
                source_crc: file.source_crc,
                combos: combos.as_ptr(),
                combo_count: combos.len(),
                aliases: aliases.as_ptr(),
                alias_count: aliases.len(),
                ..empty
            };
            Owned { view, _file: Some(file), _combos: combos, _aliases: aliases, _error: String::new() }
        }
        Err(why) => {
            let view = VtRsVcs { error: why.as_ptr(), error_size: why.len(), ..empty };
            Owned { view, _file: None, _combos: Vec::new(), _aliases: Vec::new(), _error: why }
        }
    };
    // The view sits first in the box, so its address is the box's.
    let boxed = Box::new(owned);
    let raw = Box::into_raw(boxed);
    unsafe { &(*raw).view as *const VtRsVcs }
}

/// Lets a read file go.
///
/// # Safety
/// `file` must be what `vt_rs_vcs_read` returned (or null), freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_vcs_free(file: *const VtRsVcs) {
    if file.is_null() {
        return;
    }
    // `view` is Owned's first field, at offset 0 under repr(C).
    drop(unsafe { Box::from_raw(file as *mut Owned) });
}
