// SPDX-License-Identifier: GPL-3.0-or-later
//! The C interface `src/core/bsp` calls (declared in `vt_bsp.h`). What a call returns is
//! Rust's until its `_free`; the C++ copies it out. LZMA is unpacked by the caller's function
//! (liblzma, through `bsp::UnpackLzma`).

use std::ffi::c_void;

use crate::bsp::{self, LUMP_COUNT, Lump, StaticProp, StaticPropsError};
use crate::records::{self, Kind, Records};

/// Unpacks LZMA for the reader: (context, the 5 property bytes, the packed bytes and their
/// count, where the unpacked bytes go and how many there are), true when they all came out.
pub type VtRsUnpackLzma = Option<
    unsafe extern "C" fn(
        context: *mut c_void,
        properties: *const u8,
        packed: *const u8,
        packed_size: usize,
        out: *mut u8,
        out_size: usize,
    ) -> bool,
>;

pub const VT_RS_BSP_OK: i32 = 0;
pub const VT_RS_BSP_NOT_A_MAP: i32 = 1;
pub const VT_RS_BSP_OUTSIDE_THE_FILE: i32 = 2;

#[repr(C)]
pub struct VtRsBspHeader {
    pub version: i32,
    pub revision: i32,
    pub lumps: [Lump; LUMP_COUNT],
}

#[repr(C)]
pub struct VtRsBspBytes {
    pub data: *const u8,
    pub size: usize,
    pub ok: bool,
}

#[repr(C)]
pub struct VtRsBspPair {
    pub key: *const u8,
    pub key_size: usize,
    pub value: *const u8,
    pub value_size: usize,
}

#[repr(C)]
pub struct VtRsBspEntities {
    /// Each entity's number of pairs; its pairs follow the entity before's in `pairs`.
    pub pair_counts: *const u32,
    pub count: usize,
    pub pairs: *const VtRsBspPair,
    pub pair_count: usize,
}

#[repr(C)]
pub struct VtRsBspLumpFile {
    pub path: *const u8,
    pub path_size: usize,
    pub lump: i32,
    pub revision: i32,
    pub data: *const u8,
    pub data_size: usize,
}

#[repr(C)]
pub struct VtRsBspLumpFiles {
    pub files: *const VtRsBspLumpFile,
    pub count: usize,
}

#[repr(C)]
pub struct VtRsBspRecords {
    pub data: *const u8,
    pub count: usize,
    pub record_size: usize,
}

#[repr(C)]
pub struct VtRsBspName {
    pub data: *const u8,
    pub size: usize,
}

pub const VT_RS_BSP_PROPS_NONE: i32 = 0;
pub const VT_RS_BSP_PROPS_READ: i32 = 1;
pub const VT_RS_BSP_PROPS_NO_UNPACK: i32 = 2;
pub const VT_RS_BSP_PROPS_LAYOUT: i32 = 3;

#[repr(C)]
pub struct VtRsBspStaticProps {
    pub status: i32,
    pub version: i32,
    pub names: *const VtRsBspName,
    pub name_count: usize,
    pub props: *const StaticProp,
    pub prop_count: usize,
}

/// A view and what it points into; the view first, so a pointer to it is one to this.
#[repr(C)]
struct Owned<V, P> {
    view: V,
    _payload: P,
}

/// Boxes a view with its payload and hands out the view's address.
fn hand_out<V, P>(view: V, payload: P) -> *const V {
    let raw = Box::into_raw(Box::new(Owned {
        view,
        _payload: payload,
    }));
    // `view` is Owned's first field, at offset 0 under repr(C).
    raw as *const V
}

/// Takes back what `hand_out` gave, by the same view and payload types.
///
/// # Safety
/// `view` must come from `hand_out::<V, P>` (or be null), and be freed once.
unsafe fn take_back<V, P>(view: *const V) {
    if !view.is_null() {
        drop(unsafe { Box::from_raw(view as *mut Owned<V, P>) });
    }
}

/// # Safety
/// `bytes` must point at `size` bytes, or `size` be 0.
unsafe fn slice<'a>(bytes: *const u8, size: usize) -> &'a [u8] {
    if size == 0 || bytes.is_null() {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(bytes, size) }
    }
}

/// The caller's LZMA function as the readers take it.
fn unpacker(
    unpack: VtRsUnpackLzma,
    context: *mut c_void,
) -> impl FnMut(&[u8], &[u8], usize) -> Option<Vec<u8>> {
    move |properties: &[u8], packed: &[u8], unpacked: usize| {
        let pfn = unpack?;
        let mut out = vec![0u8; unpacked];
        let ok = unsafe {
            pfn(
                context,
                properties.as_ptr(),
                packed.as_ptr(),
                packed.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        ok.then_some(out)
    }
}

/// Reads the header out of the file's first `size` bytes into `out`: `VT_RS_BSP_OK`, or why
/// not (`out` then untouched).
///
/// # Safety
/// `header` must point at `size` bytes; `out` at a header to fill.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_header(
    header: *const u8,
    size: usize,
    file_size: u64,
    out: *mut VtRsBspHeader,
) -> i32 {
    match bsp::read_header(unsafe { slice(header, size) }, file_size) {
        Ok(read) => {
            if !out.is_null() {
                unsafe {
                    *out = VtRsBspHeader {
                        version: read.version,
                        revision: read.revision,
                        lumps: read.lumps,
                    }
                };
            }
            VT_RS_BSP_OK
        }
        Err(bsp::HeaderError::NotAMap) => VT_RS_BSP_NOT_A_MAP,
        Err(bsp::HeaderError::OutsideTheFile) => VT_RS_BSP_OUTSIDE_THE_FILE,
    }
}

/// A stored lump unpacked: with `only_if_compressed`, bytes that don't begin "LZMA" come back
/// as they are; without it, they must be a compressed lump. Never null; free it with
/// `vt_rs_bsp_bytes_free`.
///
/// # Safety
/// `stored` must point at `size` bytes; `unpack` is called with `context` while this runs.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_unpack(
    stored: *const u8,
    size: usize,
    only_if_compressed: bool,
    unpack: VtRsUnpackLzma,
    context: *mut c_void,
) -> *const VtRsBspBytes {
    let stored = unsafe { slice(stored, size) };
    let mut unpack = unpacker(unpack, context);
    let bytes = if only_if_compressed {
        bsp::unpack_if_compressed(stored, &mut unpack)
    } else {
        bsp::decompress(stored, &mut unpack)
    };
    let ok = bytes.is_some();
    let bytes = bytes.unwrap_or_default();
    hand_out(
        VtRsBspBytes {
            data: bytes.as_ptr(),
            size: bytes.len(),
            ok,
        },
        bytes,
    )
}

/// # Safety
/// `bytes` must be what `vt_rs_bsp_unpack` returned (or null), freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_bytes_free(bytes: *const VtRsBspBytes) {
    unsafe { take_back::<VtRsBspBytes, Vec<u8>>(bytes) }
}

type EntitiesPayload = (Vec<Vec<(Vec<u8>, Vec<u8>)>>, Vec<u32>, Vec<VtRsBspPair>);

/// The entity lump's text as entities. Never null; free it with `vt_rs_bsp_entities_free`.
///
/// # Safety
/// `text` must point at `size` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_entities(
    text: *const u8,
    size: usize,
) -> *const VtRsBspEntities {
    let entities = bsp::parse_entities(unsafe { slice(text, size) });
    let counts: Vec<u32> = entities.iter().map(|pairs| pairs.len() as u32).collect();
    let pairs: Vec<VtRsBspPair> = entities
        .iter()
        .flatten()
        .map(|(key, value)| VtRsBspPair {
            key: key.as_ptr(),
            key_size: key.len(),
            value: value.as_ptr(),
            value_size: value.len(),
        })
        .collect();
    let view = VtRsBspEntities {
        pair_counts: counts.as_ptr(),
        count: counts.len(),
        pairs: pairs.as_ptr(),
        pair_count: pairs.len(),
    };
    let payload: EntitiesPayload = (entities, counts, pairs);
    hand_out(view, payload)
}

/// # Safety
/// `entities` must be what `vt_rs_bsp_entities` returned (or null), freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_entities_free(entities: *const VtRsBspEntities) {
    unsafe { take_back::<VtRsBspEntities, EntitiesPayload>(entities) }
}

type LumpFilesPayload = (Vec<bsp::LumpFile>, Vec<VtRsBspLumpFile>);

/// Lump files: with `packed`, those in a pakfile (`map` names the map they must be for, or
/// is empty); without it, the one lump file `bytes` is (none when it isn't one), found at
/// `path`. Never null; free it with `vt_rs_bsp_lump_files_free`.
///
/// # Safety
/// Each pointer must point at its size's bytes; `unpack` is called with `context` while this
/// runs.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_lump_files(
    bytes: *const u8,
    size: usize,
    path: *const u8,
    path_size: usize,
    map: *const u8,
    map_size: usize,
    packed: bool,
    unpack: VtRsUnpackLzma,
    context: *mut c_void,
) -> *const VtRsBspLumpFiles {
    let bytes = unsafe { slice(bytes, size) };
    let mut unpack = unpacker(unpack, context);
    let files = if packed {
        bsp::packed_lump_files(bytes, unsafe { slice(map, map_size) }, &mut unpack)
    } else {
        bsp::read_lump_file(bytes, unsafe { slice(path, path_size) }, &mut unpack)
            .into_iter()
            .collect()
    };
    let views: Vec<VtRsBspLumpFile> = files
        .iter()
        .map(|file| VtRsBspLumpFile {
            path: file.path.as_ptr(),
            path_size: file.path.len(),
            lump: file.lump,
            revision: file.revision,
            data: file.data.as_ptr(),
            data_size: file.data.len(),
        })
        .collect();
    let view = VtRsBspLumpFiles {
        files: views.as_ptr(),
        count: views.len(),
    };
    let payload: LumpFilesPayload = (files, views);
    hand_out(view, payload)
}

/// # Safety
/// `files` must be what `vt_rs_bsp_lump_files` returned (or null), freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_lump_files_free(files: *const VtRsBspLumpFiles) {
    unsafe { take_back::<VtRsBspLumpFiles, LumpFilesPayload>(files) }
}

/// The lump a file name says it replaces ("<map>_l_<n>.lmp", any case) when it is the named
/// map's; -1 otherwise.
///
/// # Safety
/// Each pointer must point at its size's bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_lump_file_name(
    path: *const u8,
    path_size: usize,
    map: *const u8,
    map_size: usize,
) -> i32 {
    match bsp::lump_file_name(unsafe { slice(path, path_size) }) {
        Some((name, lump)) if name == unsafe { slice(map, map_size) }.to_ascii_lowercase() => {
            lump as i32
        }
        _ => -1,
    }
}

/// A lump's records of one kind (`records::Kind`); an unknown kind gives none. Never null;
/// free it with `vt_rs_bsp_records_free`.
///
/// # Safety
/// `bytes` must point at `size` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_records(
    kind: u32,
    bytes: *const u8,
    size: usize,
    leaf_stride: usize,
) -> *const VtRsBspRecords {
    let records = Kind::from_u32(kind)
        .map(|kind| records::read(kind, unsafe { slice(bytes, size) }, leaf_stride))
        .unwrap_or(Records::UInt16(Vec::new()));
    let (data, count, record_size) = records.raw();
    hand_out(
        VtRsBspRecords {
            data,
            count,
            record_size,
        },
        records,
    )
}

/// # Safety
/// `records` must be what `vt_rs_bsp_records` returned (or null), freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_records_free(records: *const VtRsBspRecords) {
    unsafe { take_back::<VtRsBspRecords, Records>(records) }
}

type StaticPropsPayload = (bsp::StaticProps, Vec<VtRsBspName>);

/// The static props out of the game lump, whose directory is `directory` and whose place in
/// the file is `game_lump`. Never null; free it with `vt_rs_bsp_static_props_free`.
///
/// # Safety
/// `file` and `directory` must point at their sizes' bytes; `unpack` is called with `context`
/// while this runs.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_static_props(
    file: *const u8,
    size: usize,
    game_lump: Lump,
    directory: *const u8,
    directory_size: usize,
    unpack: VtRsUnpackLzma,
    context: *mut c_void,
) -> *const VtRsBspStaticProps {
    let mut unpack = unpacker(unpack, context);
    let (status, props) = match bsp::static_props(
        unsafe { slice(file, size) },
        game_lump,
        unsafe { slice(directory, directory_size) },
        &mut unpack,
    ) {
        Ok(Some(props)) => (VT_RS_BSP_PROPS_READ, props),
        Ok(None) => (VT_RS_BSP_PROPS_NONE, bsp::StaticProps::default()),
        Err(StaticPropsError::Unpack) => (VT_RS_BSP_PROPS_NO_UNPACK, bsp::StaticProps::default()),
        Err(StaticPropsError::Layout(version)) => (
            VT_RS_BSP_PROPS_LAYOUT,
            bsp::StaticProps {
                version,
                ..Default::default()
            },
        ),
    };
    let names: Vec<VtRsBspName> = props
        .names
        .iter()
        .map(|name| VtRsBspName {
            data: name.as_ptr(),
            size: name.len(),
        })
        .collect();
    let view = VtRsBspStaticProps {
        status,
        version: props.version,
        names: names.as_ptr(),
        name_count: names.len(),
        props: props.props.as_ptr(),
        prop_count: props.props.len(),
    };
    let payload: StaticPropsPayload = (props, names);
    hand_out(view, payload)
}

/// # Safety
/// `props` must be what `vt_rs_bsp_static_props` returned (or null), freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_static_props_free(props: *const VtRsBspStaticProps) {
    unsafe { take_back::<VtRsBspStaticProps, StaticPropsPayload>(props) }
}

/// How many clusters the visibility lump has sets for; 0 when it has none.
///
/// # Safety
/// `vis` must point at `size` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_vis_clusters(vis: *const u8, size: usize) -> i32 {
    bsp::vis_clusters(unsafe { slice(vis, size) })
}

/// A cluster's row, as stored, into `out` (1 where a cluster may be seen, else 0).
///
/// # Safety
/// `vis` must point at `size` bytes, `out` at `out_size` writable ones.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn vt_rs_bsp_vis_row(
    vis: *const u8,
    size: usize,
    cluster: i32,
    out: *mut u8,
    out_size: usize,
) {
    if out.is_null() || out_size == 0 {
        return;
    }
    bsp::vis_row(unsafe { slice(vis, size) }, cluster, unsafe {
        std::slice::from_raw_parts_mut(out, out_size)
    });
}
