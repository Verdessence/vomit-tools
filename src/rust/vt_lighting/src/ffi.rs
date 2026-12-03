// SPDX-License-Identifier: GPL-3.0-or-later
//! The C interface `src/core/map/Lighting.cpp` calls (declared in `vt_lighting.h`). A bake is
//! Rust's until `vt_rs_lighting_free`; the C++ copies its light out and lights the props and
//! sprites through it.

use std::ffi::c_void;
use std::sync::atomic::AtomicBool;

use crate::bake::{self, Bake, Baked, CornerIn, FaceIn, Hooks, Inputs, Light, OptionsIn, PlaneIn, VolumeIn};
use crate::tracer::Triangle;

pub type VtRsLightingProgress = Option<unsafe extern "C" fn(context: *mut c_void, percent: i32, stage: *const u8, stage_size: usize)>;
pub type VtRsLightingPartial = Option<unsafe extern "C" fn(context: *mut c_void, direct: *const f32, texels: usize)>;

#[repr(C)]
pub struct VtRsLightingIn {
    pub options: OptionsIn,
    pub faces: *const FaceIn,
    pub face_count: usize,
    pub corners: *const CornerIn,
    pub corner_count: usize,
    pub triangles: *const Triangle,
    pub triangle_count: usize,
    pub volumes: *const VolumeIn,
    pub volume_count: usize,
    pub planes: *const PlaneIn,
    pub plane_count: usize,
    pub lights: *const Light,
    pub light_count: usize,
    pub cancel: *const AtomicBool,
    pub context: *mut c_void,
    pub progress: VtRsLightingProgress,
    pub partial: VtRsLightingPartial,
}

pub struct VtRsLighting {
    bake: Bake,
    baked: Baked,
}

unsafe fn slice<'a, T>(data: *const T, count: usize) -> &'a [T] {
    if count == 0 || data.is_null() { &[] } else { unsafe { std::slice::from_raw_parts(data, count) } }
}

struct Context(*mut c_void);
unsafe impl Sync for Context {}

/// A whole bake; null when it was cancelled.
///
/// # Safety
/// Every pointer in `input` must point at as many of its kind as its count says, and stay
/// valid until this returns; `cancel` (if not null) while the bake lasts.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_lighting_bake(input: *const VtRsLightingIn) -> *mut VtRsLighting {
    let input = unsafe { &*input };
    let context = Context(input.context);
    let progress_fn = input.progress;
    let partial_fn = input.partial;
    let progress = |percent: i32, stage: &str| {
        if let Some(pfn) = progress_fn {
            let context = &context;
            unsafe { pfn(context.0, percent, stage.as_ptr(), stage.len()) };
        }
    };
    let partial = |direct: &[[f32; 3]]| {
        if let Some(pfn) = partial_fn {
            let context = &context;
            unsafe { pfn(context.0, direct.as_ptr() as *const f32, direct.len()) };
        }
    };
    let hooks = Hooks { progress: &progress, cancel: unsafe { input.cancel.as_ref() }, partial: &partial, wants_partial: partial_fn.is_some() };
    let inputs = unsafe {
        Inputs {
            options: input.options,
            faces: slice(input.faces, input.face_count),
            corners: slice(input.corners, input.corner_count),
            triangles: slice(input.triangles, input.triangle_count).to_vec(),
            volumes: slice(input.volumes, input.volume_count),
            planes: slice(input.planes, input.plane_count),
            lights: slice(input.lights, input.light_count).to_vec(),
            cancel: input.cancel,
        }
    };
    match bake::bake(inputs, &hooks) {
        Some((bake, baked)) => Box::into_raw(Box::new(VtRsLighting { bake, baked })),
        None => std::ptr::null_mut(),
    }
}

/// # Safety
/// `lighting` must come from `vt_rs_lighting_bake`, and not be used after.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_lighting_free(lighting: *mut VtRsLighting) {
    if !lighting.is_null() {
        drop(unsafe { Box::from_raw(lighting) });
    }
}

/// The direct light (the sky's in it) and the bounced light, three floats a texel, row by row.
///
/// # Safety
/// `lighting` must be a live bake.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_lighting_light(lighting: *const VtRsLighting, bounced: bool, texels: *mut usize) -> *const f32 {
    let lighting = unsafe { &*lighting };
    let buffer = if bounced { &lighting.baked.bounced } else { &lighting.baked.direct };
    unsafe { *texels = buffer.len() };
    buffer.as_ptr() as *const f32
}

#[unsafe(no_mangle)]
/// # Safety
/// `lighting` must be a live bake.
pub unsafe extern "C" fn vt_rs_lighting_stage_count(lighting: *const VtRsLighting) -> usize {
    unsafe { &*lighting }.baked.stages.len()
}

/// A stage's name (UTF-8, not terminated) and how long it took.
///
/// # Safety
/// `lighting` must be a live bake, `n` under the stage count; the name lives as long as it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_lighting_stage(lighting: *const VtRsLighting, n: usize, name: *mut *const u8, name_size: *mut usize) -> f64 {
    let (text, ms) = &unsafe { &*lighting }.baked.stages[n];
    unsafe {
        *name = text.as_ptr();
        *name_size = text.len();
    }
    *ms
}

/// A prop mesh's vertices lit (four floats each, as LightVertex_t).
///
/// # Safety
/// `positions` and `normals` must hold `count` three-float vectors, `out` room for `count`
/// four-float ones.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_lighting_prop_vertices(lighting: *const VtRsLighting, positions: *const [f32; 3], normals: *const [f32; 3], count: usize, out: *mut [f32; 4]) {
    let lighting = unsafe { &*lighting };
    let (positions, normals) = unsafe { (slice(positions, count), slice(normals, count)) };
    let out = if count == 0 { &mut [][..] } else { unsafe { std::slice::from_raw_parts_mut(out, count) } };
    lighting.bake.prop_vertices(positions, normals, out);
}

/// An object lit as a whole at a point (a sprite): three floats, 1 fully lit.
///
/// # Safety
/// `origin` must hold three doubles, `out` room for three floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_lighting_point(lighting: *const VtRsLighting, origin: *const f64, seed: u32, out: *mut f32) {
    let lighting = unsafe { &*lighting };
    let origin = unsafe { [*origin, *origin.add(1), *origin.add(2)] };
    let light = lighting.bake.point(origin, seed);
    unsafe { std::ptr::copy_nonoverlapping(light.as_ptr(), out, 3) };
}
