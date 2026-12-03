// SPDX-License-Identifier: GPL-3.0-or-later
//! The lumps' records as typed arrays: as many whole records as the lump holds (a cut-off
//! last one is left out), each field read little-endian. The layouts are `vt_bsp.h`'s, field
//! for field; the C++ indexes them with its own checks, so nothing is read past a lump.

use crate::bsp::{f32_at, u16_at, u32_at};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum Kind {
    Plane = 0,
    TexData = 1,
    Vertex = 2,
    Node = 3,
    TexInfo = 4,
    Face = 5,
    Leaf = 6,
    Edge = 7,
    /// Lumps of one 32-bit signed number per record: surface edges, the string table.
    Int32 = 8,
    Model = 9,
    /// Lumps of one 16-bit number per record: leaf faces, leaf brushes, displacement triangles.
    UInt16 = 10,
    Brush = 11,
    BrushSide = 12,
    AreaPortal = 13,
    DispInfo = 14,
    DispVert = 15,
    Cubemap = 16,
    Overlay = 17,
    AmbientIndex = 18,
    AmbientSample = 19,
}

impl Kind {
    pub fn from_u32(n: u32) -> Option<Kind> {
        use Kind::*;
        [
            Plane,
            TexData,
            Vertex,
            Node,
            TexInfo,
            Face,
            Leaf,
            Edge,
            Int32,
            Model,
            UInt16,
            Brush,
            BrushSide,
            AreaPortal,
            DispInfo,
            DispVert,
            Cubemap,
            Overlay,
            AmbientIndex,
            AmbientSample,
        ]
        .get(n as usize)
        .copied()
    }

    /// A record's size in the file; a leaf's is the caller's (`stride`), as the first leaf
    /// version carries its ambient light with it.
    pub fn stride(self, leaf_stride: usize) -> usize {
        use Kind::*;
        match self {
            Plane => 20,
            TexData => 32,
            Vertex => 12,
            Node => 32,
            TexInfo => 72,
            Face => 56,
            Leaf => leaf_stride.max(32),
            Edge => 4,
            Int32 => 4,
            Model => 48,
            UInt16 => 2,
            Brush => 12,
            BrushSide => 8,
            AreaPortal => 12,
            DispInfo => 176,
            DispVert => 20,
            Cubemap => 16,
            Overlay => 352,
            AmbientIndex => 4,
            AmbientSample => 28,
        }
    }
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Plane {
    pub normal: [f32; 3],
    pub dist: f32,
    pub kind: i32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct TexData {
    pub reflectivity: [f32; 3],
    pub name_string: i32,
    pub width: i32,
    pub height: i32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Node {
    pub plane: i32,
    pub children: [i32; 2],
    pub mins: [i16; 3],
    pub maxs: [i16; 3],
    pub first_face: u16,
    pub faces: u16,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct TexInfo {
    /// Texture s, t, then lightmap s, t: x, y, z and the shift.
    pub axes: [[f32; 4]; 4],
    pub flags: u32,
    pub texdata: i32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Face {
    pub plane: u16,
    pub side: u8,
    pub on_node: u8,
    pub first_edge: i32,
    pub edges: i16,
    pub texinfo: i16,
    pub disp: i16,
    pub fog: i16,
    pub styles: [u8; 4],
    pub light_offset: i32,
    pub area: f32,
    pub luxel_mins: [i32; 2],
    pub luxel_size: [i32; 2],
    pub original: i32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Leaf {
    pub contents: i32,
    pub cluster: i16,
    pub area_flags: i16,
    pub mins: [i16; 3],
    pub maxs: [i16; 3],
    pub first_face: u16,
    pub faces: u16,
    pub first_brush: u16,
    pub brushes: u16,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Model {
    pub mins: [f32; 3],
    pub maxs: [f32; 3],
    pub origin: [f32; 3],
    pub head_node: i32,
    pub first_face: i32,
    pub faces: i32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Brush {
    pub first_side: i32,
    pub sides: i32,
    pub contents: u32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct BrushSide {
    pub plane: u16,
    pub texinfo: i16,
    pub disp: i16,
    pub bevel: u8,
    pub thin: u8,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct AreaPortal {
    pub key: u16,
    pub other_area: u16,
    pub first_vert: u16,
    pub verts: u16,
    pub plane: i32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct DispInfo {
    pub start: [f32; 3],
    pub first_vert: i32,
    pub first_tri: i32,
    pub power: i32,
    pub face: u16,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct DispVert {
    pub normal: [f32; 3],
    pub distance: f32,
    pub alpha: f32,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct Cubemap {
    pub origin: [i32; 3],
    pub size: i32,
}

#[derive(Clone, Copy, Debug, PartialEq)]
#[repr(C)]
pub struct Overlay {
    pub id: i32,
    pub texinfo: i16,
    /// The face count in the low 14 bits, the render order in the top 2.
    pub faces_and_order: u16,
    pub faces: [i32; 64],
    pub u: [f32; 2],
    pub v: [f32; 2],
    pub corners: [[f32; 3]; 4],
    pub origin: [f32; 3],
    pub normal: [f32; 3],
}

impl Default for Overlay {
    fn default() -> Self {
        Overlay {
            id: 0,
            texinfo: 0,
            faces_and_order: 0,
            faces: [0; 64],
            u: [0.0; 2],
            v: [0.0; 2],
            corners: [[0.0; 3]; 4],
            origin: [0.0; 3],
            normal: [0.0; 3],
        }
    }
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct AmbientIndex {
    pub samples: u16,
    pub first: u16,
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct AmbientSample {
    /// +x, -x, +y, -y, +z, -z: red, green, blue and a signed exponent each.
    pub cube: [[u8; 4]; 6],
    /// Where in the leaf's box, in 255ths of it.
    pub position: [u8; 3],
    pub pad: u8,
}

/// A record's fields out of its bytes (exactly one record's).
struct Fields<'a>(&'a [u8]);

impl Fields<'_> {
    fn u8(&self, at: usize) -> u8 {
        self.0.get(at).copied().unwrap_or(0)
    }
    fn u16(&self, at: usize) -> u16 {
        u16_at(self.0, at).unwrap_or(0)
    }
    fn i16(&self, at: usize) -> i16 {
        self.u16(at) as i16
    }
    fn u32(&self, at: usize) -> u32 {
        u32_at(self.0, at).unwrap_or(0)
    }
    fn i32(&self, at: usize) -> i32 {
        self.u32(at) as i32
    }
    fn f32(&self, at: usize) -> f32 {
        f32_at(self.0, at).unwrap_or(0.0)
    }
    fn f32s<const N: usize>(&self, at: usize) -> [f32; N] {
        std::array::from_fn(|k| self.f32(at + k * 4))
    }
    fn i16s<const N: usize>(&self, at: usize) -> [i16; N] {
        std::array::from_fn(|k| self.i16(at + k * 2))
    }
    fn i32s<const N: usize>(&self, at: usize) -> [i32; N] {
        std::array::from_fn(|k| self.i32(at + k * 4))
    }
}

/// The records of one kind, in the layout the C++ reads.
pub enum Records {
    Plane(Vec<Plane>),
    TexData(Vec<TexData>),
    Vertex(Vec<[f32; 3]>),
    Node(Vec<Node>),
    TexInfo(Vec<TexInfo>),
    Face(Vec<Face>),
    Leaf(Vec<Leaf>),
    Edge(Vec<[u16; 2]>),
    Int32(Vec<i32>),
    Model(Vec<Model>),
    UInt16(Vec<u16>),
    Brush(Vec<Brush>),
    BrushSide(Vec<BrushSide>),
    AreaPortal(Vec<AreaPortal>),
    DispInfo(Vec<DispInfo>),
    DispVert(Vec<DispVert>),
    Cubemap(Vec<Cubemap>),
    Overlay(Vec<Overlay>),
    AmbientIndex(Vec<AmbientIndex>),
    AmbientSample(Vec<AmbientSample>),
}

/// Each whole record of a lump through `decode`.
fn each<T>(bytes: &[u8], stride: usize, decode: impl Fn(Fields) -> T) -> Vec<T> {
    bytes
        .chunks_exact(stride)
        .map(|record| decode(Fields(record)))
        .collect()
}

/// A lump's records of one kind. `leaf_stride` is a leaf's size in this map (32, or 56 for the
/// first leaf version); other kinds ignore it.
pub fn read(kind: Kind, bytes: &[u8], leaf_stride: usize) -> Records {
    let stride = kind.stride(leaf_stride);
    match kind {
        Kind::Plane => Records::Plane(each(bytes, stride, |f| Plane {
            normal: f.f32s(0),
            dist: f.f32(12),
            kind: f.i32(16),
        })),
        Kind::TexData => Records::TexData(each(bytes, stride, |f| TexData {
            reflectivity: f.f32s(0),
            name_string: f.i32(12),
            width: f.i32(16),
            height: f.i32(20),
        })),
        Kind::Vertex => Records::Vertex(each(bytes, stride, |f| f.f32s(0))),
        Kind::Node => Records::Node(each(bytes, stride, |f| Node {
            plane: f.i32(0),
            children: f.i32s(4),
            mins: f.i16s(12),
            maxs: f.i16s(18),
            first_face: f.u16(24),
            faces: f.u16(26),
        })),
        Kind::TexInfo => Records::TexInfo(each(bytes, stride, |f| TexInfo {
            axes: std::array::from_fn(|a| f.f32s(a * 16)),
            flags: f.u32(64),
            texdata: f.i32(68),
        })),
        Kind::Face => Records::Face(each(bytes, stride, |f| Face {
            plane: f.u16(0),
            side: f.u8(2),
            on_node: f.u8(3),
            first_edge: f.i32(4),
            edges: f.i16(8),
            texinfo: f.i16(10),
            disp: f.i16(12),
            fog: f.i16(14),
            styles: [f.u8(16), f.u8(17), f.u8(18), f.u8(19)],
            light_offset: f.i32(20),
            area: f.f32(24),
            luxel_mins: f.i32s(28),
            luxel_size: f.i32s(36),
            original: f.i32(44),
        })),
        Kind::Leaf => Records::Leaf(each(bytes, stride, |f| Leaf {
            contents: f.i32(0),
            cluster: f.i16(4),
            area_flags: f.i16(6),
            mins: f.i16s(8),
            maxs: f.i16s(14),
            first_face: f.u16(20),
            faces: f.u16(22),
            first_brush: f.u16(24),
            brushes: f.u16(26),
        })),
        Kind::Edge => Records::Edge(each(bytes, stride, |f| [f.u16(0), f.u16(2)])),
        Kind::Int32 => Records::Int32(each(bytes, stride, |f| f.i32(0))),
        Kind::Model => Records::Model(each(bytes, stride, |f| Model {
            mins: f.f32s(0),
            maxs: f.f32s(12),
            origin: f.f32s(24),
            head_node: f.i32(36),
            first_face: f.i32(40),
            faces: f.i32(44),
        })),
        Kind::UInt16 => Records::UInt16(each(bytes, stride, |f| f.u16(0))),
        Kind::Brush => Records::Brush(each(bytes, stride, |f| Brush {
            first_side: f.i32(0),
            sides: f.i32(4),
            contents: f.u32(8),
        })),
        Kind::BrushSide => Records::BrushSide(each(bytes, stride, |f| BrushSide {
            plane: f.u16(0),
            texinfo: f.i16(2),
            disp: f.i16(4),
            bevel: f.u8(6),
            thin: f.u8(7),
        })),
        Kind::AreaPortal => Records::AreaPortal(each(bytes, stride, |f| AreaPortal {
            key: f.u16(0),
            other_area: f.u16(2),
            first_vert: f.u16(4),
            verts: f.u16(6),
            plane: f.i32(8),
        })),
        Kind::DispInfo => Records::DispInfo(each(bytes, stride, |f| DispInfo {
            start: f.f32s(0),
            first_vert: f.i32(12),
            first_tri: f.i32(16),
            power: f.i32(20),
            face: f.u16(36),
        })),
        Kind::DispVert => Records::DispVert(each(bytes, stride, |f| DispVert {
            normal: f.f32s(0),
            distance: f.f32(12),
            alpha: f.f32(16),
        })),
        Kind::Cubemap => Records::Cubemap(each(bytes, stride, |f| Cubemap {
            origin: f.i32s(0),
            size: f.i32(12),
        })),
        Kind::Overlay => Records::Overlay(each(bytes, stride, |f| Overlay {
            id: f.i32(0),
            texinfo: f.i16(4),
            faces_and_order: f.u16(6),
            faces: f.i32s(8),
            u: f.f32s(264),
            v: f.f32s(272),
            corners: std::array::from_fn(|k| f.f32s(280 + k * 12)),
            origin: f.f32s(328),
            normal: f.f32s(340),
        })),
        Kind::AmbientIndex => Records::AmbientIndex(each(bytes, stride, |f| AmbientIndex {
            samples: f.u16(0),
            first: f.u16(2),
        })),
        Kind::AmbientSample => Records::AmbientSample(each(bytes, stride, |f| AmbientSample {
            cube: std::array::from_fn(|k| {
                [
                    f.u8(k * 4),
                    f.u8(k * 4 + 1),
                    f.u8(k * 4 + 2),
                    f.u8(k * 4 + 3),
                ]
            }),
            position: [f.u8(24), f.u8(25), f.u8(26)],
            pad: 0,
        })),
    }
}

impl Records {
    /// The records' memory: (where, how many, each one's size).
    pub fn raw(&self) -> (*const u8, usize, usize) {
        fn of<T>(v: &[T]) -> (*const u8, usize, usize) {
            (v.as_ptr() as *const u8, v.len(), std::mem::size_of::<T>())
        }
        match self {
            Records::Plane(v) => of(v),
            Records::TexData(v) => of(v),
            Records::Vertex(v) => of(v),
            Records::Node(v) => of(v),
            Records::TexInfo(v) => of(v),
            Records::Face(v) => of(v),
            Records::Leaf(v) => of(v),
            Records::Edge(v) => of(v),
            Records::Int32(v) => of(v),
            Records::Model(v) => of(v),
            Records::UInt16(v) => of(v),
            Records::Brush(v) => of(v),
            Records::BrushSide(v) => of(v),
            Records::AreaPortal(v) => of(v),
            Records::DispInfo(v) => of(v),
            Records::DispVert(v) => of(v),
            Records::Cubemap(v) => of(v),
            Records::Overlay(v) => of(v),
            Records::AmbientIndex(v) => of(v),
            Records::AmbientSample(v) => of(v),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn whole_records_only() {
        let mut bytes = Vec::new();
        for value in [1.0f32, 0.0, 0.0, 64.0] {
            bytes.extend_from_slice(&value.to_le_bytes());
        }
        bytes.extend_from_slice(&2i32.to_le_bytes());
        bytes.extend_from_slice(&[0u8; 19]); // a second plane cut off
        let Records::Plane(planes) = read(Kind::Plane, &bytes, 32) else {
            panic!()
        };
        assert_eq!(
            planes,
            vec![Plane {
                normal: [1.0, 0.0, 0.0],
                dist: 64.0,
                kind: 2
            }]
        );
        let Records::Leaf(leaves) = read(Kind::Leaf, &[0u8; 112], 56) else {
            panic!()
        };
        assert_eq!(leaves.len(), 2);
    }

    #[test]
    fn layouts_match_the_header() {
        assert_eq!(std::mem::size_of::<Face>(), 48);
        assert_eq!(std::mem::size_of::<TexInfo>(), 72);
        assert_eq!(std::mem::size_of::<Overlay>(), 352);
        assert_eq!(std::mem::size_of::<Leaf>(), 28);
        assert_eq!(std::mem::size_of::<Node>(), 28);
        assert_eq!(std::mem::size_of::<DispInfo>(), 28);
        assert_eq!(std::mem::size_of::<BrushSide>(), 8);
        assert_eq!(std::mem::size_of::<AmbientSample>(), 28);
    }
}
