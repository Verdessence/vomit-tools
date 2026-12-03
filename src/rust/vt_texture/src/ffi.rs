// SPDX-License-Identifier: GPL-3.0-or-later
//! The C interface `src/core/texture/Vtf.cpp` calls (declared in `vt_texture.h`). A read
//! header is Rust's until `vt_rs_vtf_free`; the C++ copies it out. Decoding writes into the
//! caller's buffer.

use crate::vtf::{self, DecodeError, Header};

#[repr(C)]
pub struct VtRsVtfResource {
    pub tag: [u8; 3],
    pub flags: u8,
    pub value: u32,
}

/// What a read gives the C++: the header, or why the file couldn't be read (`error` not null,
/// the rest zero).
#[repr(C)]
pub struct VtRsVtf {
    pub version_major: i32,
    pub version_minor: i32,
    pub width: i32,
    pub height: i32,
    pub depth: i32,
    pub flags: u32,
    pub frames: i32,
    pub first_frame: i32,
    pub faces: i32,
    pub mip_count: i32,
    pub format: i32,
    pub low_res_format: i32,
    pub low_res_width: i32,
    pub low_res_height: i32,
    pub reflectivity: [f32; 3],
    pub bump_scale: f32,
    pub image_offset: usize,
    pub resources: *const VtRsVtfResource,
    pub resource_count: usize,
    pub error: *const u8, // UTF-8, error_size bytes; null when the file was read
    pub error_size: usize,
}

/// The view above and what it points into; the view first, so a pointer to it is one to this.
#[repr(C)]
struct Owned {
    view: VtRsVtf,
    _resources: Vec<VtRsVtfResource>,
    _error: String,
}

/// Decoded.
pub const VT_RS_DECODE_OK: i32 = 0;
/// A format of unknown size, or P8.
pub const VT_RS_DECODE_UNSUPPORTED: i32 = 1;
/// Fewer bytes than the image needs.
pub const VT_RS_DECODE_CUT_OFF: i32 = 2;
/// The output isn't width x height x 4 values.
pub const VT_RS_DECODE_BAD_OUTPUT: i32 = 3;

fn view_of(header: &Header, resources: &[VtRsVtfResource]) -> VtRsVtf {
    VtRsVtf {
        version_major: header.version_major,
        version_minor: header.version_minor,
        width: header.width,
        height: header.height,
        depth: header.depth,
        flags: header.flags,
        frames: header.frames,
        first_frame: header.first_frame,
        faces: header.faces,
        mip_count: header.mip_count,
        format: header.format,
        low_res_format: header.low_res_format,
        low_res_width: header.low_res_width,
        low_res_height: header.low_res_height,
        reflectivity: header.reflectivity,
        bump_scale: header.bump_scale,
        image_offset: header.image_offset,
        resources: if resources.is_empty() { std::ptr::null() } else { resources.as_ptr() },
        resource_count: resources.len(),
        error: std::ptr::null(),
        error_size: 0,
    }
}

/// `count` items at `pointer`, or none when it is null or the count 0.
///
/// # Safety
/// A non-null `pointer` must point at `count` items, valid for `'a`.
unsafe fn slice<'a, T>(pointer: *const T, count: usize) -> &'a [T] {
    if pointer.is_null() || count == 0 { &[] } else { unsafe { std::slice::from_raw_parts(pointer, count) } }
}

/// Reads a VTF's header; never null. Free it with `vt_rs_vtf_free`.
///
/// # Safety
/// `bytes` must point at `size` bytes (or be null with 0), valid until this returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_vtf_read(bytes: *const u8, size: usize) -> *const VtRsVtf {
    let data = unsafe { slice(bytes, size) };
    let owned = match vtf::read(data) {
        Ok(header) => {
            let resources: Vec<VtRsVtfResource> = header.resources.iter().map(|r| VtRsVtfResource { tag: r.tag, flags: r.flags, value: r.value }).collect();
            Owned { view: view_of(&header, &resources), _resources: resources, _error: String::new() }
        }
        Err(error) => {
            let empty = Header {
                version_major: 0,
                version_minor: 0,
                width: 0,
                height: 0,
                depth: 0,
                flags: 0,
                frames: 0,
                first_frame: 0,
                faces: 0,
                mip_count: 0,
                format: vtf::format::NONE,
                low_res_format: vtf::format::NONE,
                low_res_width: 0,
                low_res_height: 0,
                reflectivity: [0.0; 3],
                bump_scale: 0.0,
                image_offset: 0,
                resources: Vec::new(),
            };
            let mut view = view_of(&empty, &[]);
            view.error = error.as_ptr();
            view.error_size = error.len();
            Owned { view, _resources: Vec::new(), _error: error }
        }
    };
    Box::into_raw(Box::new(owned)) as *const VtRsVtf
}

/// Frees what `vt_rs_vtf_read` returned; null is fine.
///
/// # Safety
/// `file` must have come from `vt_rs_vtf_read` and not been freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_vtf_free(file: *const VtRsVtf) {
    if !file.is_null() {
        drop(unsafe { Box::from_raw(file as *mut Owned) });
    }
}

fn code(result: Result<(), DecodeError>) -> i32 {
    match result {
        Ok(()) => VT_RS_DECODE_OK,
        Err(DecodeError::Unsupported) => VT_RS_DECODE_UNSUPPORTED,
        Err(DecodeError::CutOff) => VT_RS_DECODE_CUT_OFF,
    }
}

/// The values an output must hold for a width x height image, or none for a size that can't be.
fn output_values(width: i32, height: i32) -> Option<usize> {
    (width > 0 && height > 0).then(|| (width as usize).checked_mul(height as usize)?.checked_mul(4)).flatten()
}

/// One image to RGBA8 (see `vtf::decode`) into `out`, `out_size` bytes (width x height x 4).
///
/// # Safety
/// `bytes` must point at `size` bytes and `out` at `out_size` writable bytes (either may be
/// null with 0), valid until this returns.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_vtf_decode(format: i32, width: i32, height: i32, bytes: *const u8, size: usize, out: *mut u8, out_size: usize) -> i32 {
    let Some(values) = output_values(width, height) else { return VT_RS_DECODE_UNSUPPORTED };
    if values != out_size || out.is_null() {
        return VT_RS_DECODE_BAD_OUTPUT;
    }
    let data = unsafe { slice(bytes, size) };
    let out = unsafe { std::slice::from_raw_parts_mut(out, out_size) };
    code(vtf::decode(format, width, height, data, out))
}

/// One image to light values (see `vtf::decode_float`) into `out`, `out_count` floats
/// (width x height x 4).
///
/// # Safety
/// As `vt_rs_vtf_decode`, with `out` pointing at `out_count` floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_vtf_decode_float(format: i32, width: i32, height: i32, bytes: *const u8, size: usize, out: *mut f32, out_count: usize) -> i32 {
    let Some(values) = output_values(width, height) else { return VT_RS_DECODE_UNSUPPORTED };
    if values != out_count || out.is_null() {
        return VT_RS_DECODE_BAD_OUTPUT;
    }
    let data = unsafe { slice(bytes, size) };
    let out = unsafe { std::slice::from_raw_parts_mut(out, out_count) };
    code(vtf::decode_float(format, width, height, data, out))
}
