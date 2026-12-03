// SPDX-License-Identifier: GPL-3.0-or-later
//! VTF 7.0 to 7.5: the header and resource list, and the images decoded. The layout:
//!
//! - 0: "VTF\0", then the version (two u32), the header's size (u32), width and height (u16),
//!   flags (u32), frames and first frame (u16), 4 bytes of padding, reflectivity (three f32),
//!   4 more, bump scale (f32), the image format (i32), the mipmap count (u8), the thumbnail's
//!   format (u32, 0xFFFFFFFF for none) and its width and height (u8). 7.2 adds the depth
//!   (u16 at 63); 7.3 the resource count (u32 at 68) and, from 80, eight-byte entries: a
//!   three-byte tag, a flags byte and a u32 (an offset to a u32 size and the data, or with
//!   `NO_DATA` a value of its own).
//! - Before 7.3, the thumbnail follows the header and the full-size images follow it; 7.3+
//!   says where the images are with the `0x30` resource.
//! - The images go from the smallest mipmap to the largest; in each, frame after frame, face
//!   after face, slice after slice.
//!
//! Format facts as Valve's tools write the files; the decoders follow the C++ they replaced
//! bit for bit (the corpus was compared once, every VTF of CS:S and HL2).

/// Image formats, numbered as in the file.
pub mod format {
    pub const NONE: i32 = -1;
    pub const RGBA8888: i32 = 0;
    pub const ABGR8888: i32 = 1;
    pub const RGB888: i32 = 2;
    pub const BGR888: i32 = 3;
    pub const RGB565: i32 = 4;
    pub const I8: i32 = 5;
    pub const IA88: i32 = 6;
    pub const P8: i32 = 7;
    pub const A8: i32 = 8;
    pub const RGB888_BLUESCREEN: i32 = 9;
    pub const BGR888_BLUESCREEN: i32 = 10;
    pub const ARGB8888: i32 = 11;
    pub const BGRA8888: i32 = 12;
    pub const DXT1: i32 = 13;
    pub const DXT3: i32 = 14;
    pub const DXT5: i32 = 15;
    pub const BGRX8888: i32 = 16;
    pub const BGR565: i32 = 17;
    pub const BGRX5551: i32 = 18;
    pub const BGRA4444: i32 = 19;
    pub const DXT1_ONEBITALPHA: i32 = 20;
    pub const BGRA5551: i32 = 21;
    pub const UV88: i32 = 22;
    pub const UVWQ8888: i32 = 23;
    pub const RGBA16161616F: i32 = 24;
    pub const RGBA16161616: i32 = 25;
    pub const UVLX8888: i32 = 26;
    pub const R32F: i32 = 27;
    pub const RGB323232F: i32 = 28;
    pub const RGBA32323232F: i32 = 29;
    pub const ATI2N: i32 = 37;
    pub const ATI1N: i32 = 38;
}

/// The header's cube map flag.
const FLAG_ENVMAP: u32 = 0x4000;
const NO_FORMAT: u32 = 0xFFFF_FFFF;
const HEADER_SIZE_71: usize = 64;
/// 7.3+: the resource entries follow the 7.2 header.
const RESOURCES_OFFSET: usize = 80;
pub const IMAGE_RESOURCE: [u8; 3] = [0x30, 0, 0];
pub const LOW_RES_RESOURCE: [u8; 3] = [0x01, 0, 0];

/// An entry of the resource list.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Resource {
    pub tag: [u8; 3],
    pub flags: u8,
    pub value: u32,
}

/// What the header says, with the faces and the format settled by the file's size.
#[derive(Clone, Debug, PartialEq)]
pub struct Header {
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
    /// Where the full-size images (every mipmap) start.
    pub image_offset: usize,
    pub resources: Vec<Resource>,
}

/// Why an image couldn't be decoded.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DecodeError {
    /// A format of unknown size, or P8 (no palette to go with it).
    Unsupported,
    /// Fewer bytes than the image needs.
    CutOff,
}

fn u16_at(data: &[u8], offset: usize) -> u16 {
    u16::from_le_bytes([data[offset], data[offset + 1]])
}

fn u32_at(data: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes([data[offset], data[offset + 1], data[offset + 2], data[offset + 3]])
}

fn f32_at(data: &[u8], offset: usize) -> f32 {
    f32::from_bits(u32_at(data, offset))
}

/// Bytes of one width x height image; 0 for a format of unknown size.
pub fn image_size(format: i32, width: i32, height: i32) -> usize {
    let w = width.max(1) as usize;
    let h = height.max(1) as usize;
    let blocks = w.div_ceil(4) * h.div_ceil(4);
    use format::*;
    match format {
        DXT1 | DXT1_ONEBITALPHA | ATI1N => blocks * 8,
        DXT3 | DXT5 | ATI2N => blocks * 16,
        I8 | P8 | A8 => w * h,
        RGB565 | IA88 | BGR565 | BGRX5551 | BGRA4444 | BGRA5551 | UV88 => w * h * 2,
        RGB888 | BGR888 | RGB888_BLUESCREEN | BGR888_BLUESCREEN => w * h * 3,
        RGBA8888 | ABGR8888 | ARGB8888 | BGRA8888 | BGRX8888 | UVWQ8888 | UVLX8888 | R32F => w * h * 4,
        RGBA16161616F | RGBA16161616 => w * h * 8,
        RGB323232F => w * h * 12,
        RGBA32323232F => w * h * 16,
        _ => 0,
    }
}

/// Whether a format's values can go above 1.
pub fn is_float_format(format: i32) -> bool {
    use format::*;
    matches!(format, RGBA16161616F | RGBA16161616 | R32F | RGB323232F | RGBA32323232F)
}

/// Every image's bytes together (all mipmaps, frames, faces and slices), saturating rather
/// than wrapping for a header that claims more than any file holds.
fn total_size(header: &Header) -> u64 {
    let mut total = 0u64;
    for level in 0..header.mip_count {
        let depth = (header.depth >> level).max(1) as u64;
        let level_size = image_size(header.format, header.width >> level, header.height >> level) as u64;
        let level_total = (header.frames as u64).saturating_mul(header.faces as u64).saturating_mul(depth).saturating_mul(level_size);
        total = total.saturating_add(level_total);
    }
    total
}

/// The header and where the images are. Input is untrusted: every size and offset is
/// checked against the file, and the error says what was wrong.
pub fn read(data: &[u8]) -> Result<Header, String> {
    if data.len() < HEADER_SIZE_71 || &data[..4] != b"VTF\0" {
        return Err("not a VTF file".into());
    }
    let version_major = u32_at(data, 4) as i32;
    let version_minor = u32_at(data, 8) as i32;
    if version_major != 7 || !(0..=5).contains(&version_minor) {
        return Err(format!("VTF version {version_major}.{version_minor} is not supported (7.0 to 7.5 are)"));
    }
    let header_size = u32_at(data, 12) as usize;
    let low_res_format = u32_at(data, 57);
    let mut header = Header {
        version_major,
        version_minor,
        width: u16_at(data, 16) as i32,
        height: u16_at(data, 18) as i32,
        depth: 1,
        flags: u32_at(data, 20),
        frames: u16_at(data, 24) as i32,
        first_frame: u16_at(data, 26) as i32,
        faces: 1,
        mip_count: data[56] as i32,
        format: u32_at(data, 52) as i32,
        low_res_format: if low_res_format == NO_FORMAT { format::NONE } else { low_res_format as i32 },
        low_res_width: data[61] as i32,
        low_res_height: data[62] as i32,
        reflectivity: [f32_at(data, 32), f32_at(data, 36), f32_at(data, 40)],
        bump_scale: f32_at(data, 48),
        image_offset: 0,
        resources: Vec::new(),
    };
    if version_minor >= 2 && data.len() >= 65 {
        header.depth = (u16_at(data, 63) as i32).max(1);
    }
    if header_size < HEADER_SIZE_71 || header_size > data.len() {
        return Err("the header is cut off".into());
    }
    if header.width == 0 || header.height == 0 || header.frames == 0 || header.mip_count == 0 || header.mip_count > 16 {
        return Err("the header has an empty size, frame count or mipmap count".into());
    }
    if image_size(header.format, 1, 1) == 0 {
        return Err(format!("image format {} is not supported", header.format));
    }
    if header.flags & FLAG_ENVMAP != 0 {
        // Before 7.5 a cube map has a seventh face, the sphere map, unless the first frame
        // says it was written without one.
        header.faces = if version_minor < 5 && header.first_frame != 0xFFFF { 7 } else { 6 };
    }

    // Some tools name a thumbnail format but give it a 0x0 size.
    let has_low_res = header.low_res_format != format::NONE && header.low_res_width > 0 && header.low_res_height > 0;
    let low_res = if has_low_res { image_size(header.low_res_format, header.low_res_width, header.low_res_height) } else { 0 };
    let mut implicit_layout = false;
    if version_minor >= 3 {
        if header_size < RESOURCES_OFFSET {
            return Err("the resource list is cut off".into());
        }
        let count = u32_at(data, 68) as usize;
        let table_bytes = header_size - RESOURCES_OFFSET;
        // Some 7.3 files count one more entry than their header holds.
        let extra_count = version_minor == 3 && count == table_bytes / 8 + 1 && table_bytes % 8 == 0;
        if count > 32 || (count * 8 > table_bytes && !extra_count) {
            return Err("the resource list is cut off".into());
        }
        let mut image_data = None;
        for i in 0..count.min(table_bytes / 8) {
            let entry = RESOURCES_OFFSET + i * 8;
            let resource = Resource { tag: [data[entry], data[entry + 1], data[entry + 2]], flags: data[entry + 3], value: u32_at(data, entry + 4) };
            if resource.tag == IMAGE_RESOURCE {
                image_data = Some(resource.value);
            }
            header.resources.push(resource);
        }
        match image_data {
            Some(offset) => header.image_offset = offset as usize,
            None => {
                // Some writers leave an empty table and put the pixels after the header, as
                // 7.2 does.
                implicit_layout = count == 0 && data[RESOURCES_OFFSET..RESOURCES_OFFSET + table_bytes].iter().all(|&b| b == 0);
                if !implicit_layout {
                    return Err("the file has no image data".into());
                }
                header.image_offset = header_size + low_res;
                if low_res > 0 {
                    header.resources.push(Resource { tag: LOW_RES_RESOURCE, flags: 0, value: header_size as u32 });
                }
            }
        }
    } else {
        header.image_offset = header_size + low_res;
    }

    let available = |header: &Header| (header.image_offset <= data.len()).then(|| (data.len() - header.image_offset) as u64);
    // Tools disagree on which of 37 and 38 is ATI2N, and the two differ in block size, so the
    // file's size settles it: the images run to the end of the file.
    if header.format == format::ATI1N || header.format == format::ATI2N {
        let declared = header.format;
        let declared_size = total_size(&header);
        header.format = if declared == format::ATI1N { format::ATI2N } else { format::ATI1N };
        let other_fits = available(&header) == Some(total_size(&header));
        let declared_fits = available(&header) == Some(declared_size);
        if !other_fits || declared_fits {
            header.format = declared;
        }
    }
    if header.faces == 7 && (header.image_offset as u64).saturating_add(total_size(&header)) > data.len() as u64 {
        header.faces = 6; // a cube map written without the sphere map
    }
    match available(&header) {
        Some(bytes) if header.image_offset >= header_size && total_size(&header) <= bytes => {
            if implicit_layout && total_size(&header) != bytes {
                return Err("the file has no image data".into());
            }
        }
        _ => return Err("the image data is cut off".into()),
    }
    Ok(header)
}

fn expand5(v: u32) -> u8 {
    ((v << 3) | (v >> 2)) as u8
}

fn expand6(v: u32) -> u8 {
    ((v << 2) | (v >> 4)) as u8
}

fn expand4(v: u32) -> u8 {
    (v * 17) as u8
}

/// A half float's value; NaN reads as 0 (black), infinity as the largest half.
fn half_to_float(h: u16) -> f32 {
    let sign = (h >> 15) & 1;
    let exponent = ((h >> 10) & 31) as i32;
    let mantissa = (h & 1023) as u32;
    let value = match exponent {
        0 => mantissa as f32 * (2.0f32).powi(-24),
        31 => {
            if mantissa != 0 {
                0.0
            } else {
                65504.0
            }
        }
        _ => (mantissa | 1024) as f32 * (2.0f32).powi(exponent - 25),
    };
    if sign != 0 { -value } else { value }
}

/// Linear light 0-1 to sRGB 8-bit, clamped.
fn from_linear(value: f32) -> u8 {
    let value = value.clamp(0.0, 1.0);
    let c = if value <= 0.0031308 { value * 12.92 } else { 1.055 * value.powf(1.0 / 2.4) - 0.055 };
    (c * 255.0).round() as u8
}

/// sRGB 8-bit to linear light, for every value at once.
fn linear_table() -> [f32; 256] {
    let mut table = [0.0f32; 256];
    for (i, value) in table.iter_mut().enumerate() {
        let c = i as f32 / 255.0;
        *value = if c <= 0.04045 { c / 12.92 } else { ((c + 0.055) / 1.055).powf(2.4) };
    }
    table
}

/// A value 0-1 as an 8-bit alpha.
fn unit_to_byte(value: f32) -> u8 {
    (value.clamp(0.0, 1.0) * 255.0).round() as u8
}

/// The four colours of a DXT colour block and its indices; DXT1's three-colour mode (the
/// first endpoint not above the second) makes index 3 transparent black.
fn colour_block(block: &[u8], always_four: bool) -> ([[u8; 4]; 4], u32) {
    let c0 = u16_at(block, 0) as u32;
    let c1 = u16_at(block, 2) as u32;
    let indices = u32_at(block, 4);
    let mut colours = [[0u8; 4]; 4];
    colours[0] = [expand5(c0 >> 11), expand6((c0 >> 5) & 63), expand5(c0 & 31), 255];
    colours[1] = [expand5(c1 >> 11), expand6((c1 >> 5) & 63), expand5(c1 & 31), 255];
    if always_four || c0 > c1 {
        for c in 0..3 {
            let (a, b) = (colours[0][c] as u32, colours[1][c] as u32);
            colours[2][c] = ((2 * a + b + 1) / 3) as u8;
            colours[3][c] = ((a + 2 * b + 1) / 3) as u8;
        }
        colours[2][3] = 255;
        colours[3][3] = 255;
    } else {
        for c in 0..3 {
            colours[2][c] = ((colours[0][c] as u32 + colours[1][c] as u32) / 2) as u8;
        }
        colours[2][3] = 255;
        colours[3] = [0, 0, 0, 0];
    }
    (colours, indices)
}

/// One 8-byte block of eight-level values (DXT5's alpha, each ATI1N/ATI2N channel).
fn alpha_block(block: &[u8]) -> [u8; 16] {
    let a0 = block[0] as u32;
    let a1 = block[1] as u32;
    let mut palette = [0u32; 8];
    palette[0] = a0;
    palette[1] = a1;
    if a0 > a1 {
        for i in 1..7 {
            palette[i as usize + 1] = ((7 - i) * a0 + i * a1 + 3) / 7;
        }
    } else {
        for i in 1..5 {
            palette[i as usize + 1] = ((5 - i) * a0 + i * a1 + 2) / 5;
        }
        palette[6] = 0;
        palette[7] = 255;
    }
    let mut bits = 0u64;
    for i in 0..6 {
        bits |= (block[2 + i] as u64) << (8 * i);
    }
    let mut values = [0u8; 16];
    for (i, value) in values.iter_mut().enumerate() {
        *value = palette[((bits >> (3 * i)) & 7) as usize] as u8;
    }
    values
}

/// The 4x4 blocks of a block format, each handed its bytes and where it goes; the pixels of
/// blocks past the image's edge are left out by `put`.
fn for_each_block(width: usize, height: usize, block_bytes: usize, data: &[u8], mut decode: impl FnMut(&[u8], usize, usize)) {
    let wide = width.div_ceil(4).max(1);
    let high = height.div_ceil(4).max(1);
    for by in 0..high {
        for bx in 0..wide {
            let start = (by * wide + bx) * block_bytes;
            decode(&data[start..start + block_bytes], bx, by);
        }
    }
}

fn decode_dxt(format: i32, width: usize, height: usize, data: &[u8], out: &mut [u8]) {
    let block_bytes = if format == format::DXT1 || format == format::DXT1_ONEBITALPHA { 8 } else { 16 };
    for_each_block(width, height, block_bytes, data, |block, bx, by| {
        let mut alpha = [255u8; 16];
        if format == format::DXT3 {
            for (i, value) in alpha.iter_mut().enumerate() {
                *value = expand4((block[i / 2] as u32 >> ((i % 2) * 4)) & 15);
            }
        } else if format == format::DXT5 {
            alpha = alpha_block(block);
        }
        let (colours, indices) = colour_block(&block[block_bytes - 8..], block_bytes == 16);
        for i in 0..16 {
            let (x, y) = (bx * 4 + i % 4, by * 4 + i / 4);
            if x >= width || y >= height {
                continue;
            }
            let p = &mut out[(y * width + x) * 4..][..4];
            p.copy_from_slice(&colours[((indices >> (2 * i)) & 3) as usize]);
            if block_bytes == 16 {
                p[3] = alpha[i];
            }
        }
    });
}

/// ATI1N as grey; ATI2N as a normal map's X and Y, with Z rebuilt as the game's shaders do.
fn decode_ati(format: i32, width: usize, height: usize, data: &[u8], out: &mut [u8]) {
    let two = format == format::ATI2N;
    for_each_block(width, height, if two { 16 } else { 8 }, data, |block, bx, by| {
        let red = alpha_block(block);
        let green = if two { alpha_block(&block[8..]) } else { [0; 16] };
        for i in 0..16 {
            let (x, y) = (bx * 4 + i % 4, by * 4 + i / 4);
            if x >= width || y >= height {
                continue;
            }
            let p = &mut out[(y * width + x) * 4..][..4];
            if !two {
                p.copy_from_slice(&[red[i], red[i], red[i], 255]);
                continue;
            }
            let fx = red[i] as f32 / 127.5 - 1.0;
            let fy = green[i] as f32 / 127.5 - 1.0;
            let fz = (1.0 - fx * fx - fy * fy).max(0.0).sqrt();
            p.copy_from_slice(&[red[i], green[i], ((fz + 1.0) * 127.5).round() as u8, 255]);
        }
    });
}

/// One image's bytes to RGBA8 into `out` (width x height x 4). Float formats are clamped to
/// 0-1 and turned from linear to sRGB.
pub fn decode(format: i32, width: i32, height: i32, data: &[u8], out: &mut [u8]) -> Result<(), DecodeError> {
    let size = image_size(format, width, height);
    if size == 0 || format == format::P8 || width <= 0 || height <= 0 {
        return Err(DecodeError::Unsupported);
    }
    if data.len() < size {
        return Err(DecodeError::CutOff);
    }
    let (w, h) = (width as usize, height as usize);
    assert_eq!(out.len(), w * h * 4, "the output is width x height x 4 bytes");
    use format::*;
    match format {
        DXT1 | DXT1_ONEBITALPHA | DXT3 | DXT5 => {
            decode_dxt(format, w, h, data, out);
            return Ok(());
        }
        ATI1N | ATI2N => {
            decode_ati(format, w, h, data, out);
            return Ok(());
        }
        _ => {}
    }
    let pixel_bytes = size / (w * h);
    for (s, p) in data[..size].chunks_exact(pixel_bytes).zip(out.chunks_exact_mut(4)) {
        let b = |k: usize| s[k] as u32;
        let mut set = |r: u32, g: u32, bl: u32, a: u32| p.copy_from_slice(&[r as u8, g as u8, bl as u8, a as u8]);
        match format {
            RGBA8888 | UVWQ8888 | UVLX8888 => set(b(0), b(1), b(2), b(3)),
            ABGR8888 => set(b(3), b(2), b(1), b(0)),
            RGB888 => set(b(0), b(1), b(2), 255),
            BGR888 => set(b(2), b(1), b(0), 255),
            RGB888_BLUESCREEN => set(b(0), b(1), b(2), if b(0) == 0 && b(1) == 0 && b(2) == 255 { 0 } else { 255 }),
            BGR888_BLUESCREEN => set(b(2), b(1), b(0), if b(2) == 0 && b(1) == 0 && b(0) == 255 { 0 } else { 255 }),
            ARGB8888 => set(b(1), b(2), b(3), b(0)),
            BGRA8888 => set(b(2), b(1), b(0), b(3)),
            BGRX8888 => set(b(2), b(1), b(0), 255),
            I8 => set(b(0), b(0), b(0), 255),
            IA88 => set(b(0), b(0), b(0), b(1)),
            A8 => set(255, 255, 255, b(0)),
            UV88 => set(b(0), b(1), 0, 255),
            RGB565 | BGR565 => {
                let v = u16_at(s, 0) as u32;
                let (high, green, low) = (expand5(v >> 11) as u32, expand6((v >> 5) & 63) as u32, expand5(v & 31) as u32);
                if format == BGR565 { set(high, green, low, 255) } else { set(low, green, high, 255) }
            }
            BGRA4444 => {
                let v = u16_at(s, 0) as u32;
                set(expand4((v >> 8) & 15) as u32, expand4((v >> 4) & 15) as u32, expand4(v & 15) as u32, expand4(v >> 12) as u32);
            }
            BGRA5551 | BGRX5551 => {
                let v = u16_at(s, 0) as u32;
                let alpha = if format == BGRX5551 || (v >> 15) != 0 { 255 } else { 0 };
                set(expand5((v >> 10) & 31) as u32, expand5((v >> 5) & 31) as u32, expand5(v & 31) as u32, alpha);
            }
            RGBA16161616F => {
                for c in 0..4 {
                    let value = half_to_float(u16_at(s, c * 2));
                    p[c] = if c < 3 { from_linear(value) } else { unit_to_byte(value) };
                }
            }
            RGBA16161616 => {
                // Linear, like the float formats.
                for c in 0..4 {
                    let value = u16_at(s, c * 2) as f32 / 65535.0;
                    p[c] = if c < 3 { from_linear(value) } else { (value * 255.0).round() as u8 };
                }
            }
            R32F | RGB323232F | RGBA32323232F => {
                let channels = pixel_bytes / 4;
                for c in 0..3 {
                    p[c] = from_linear(f32_at(s, c.min(channels - 1) * 4));
                }
                p[3] = if channels == 4 { unit_to_byte(f32_at(s, 12)) } else { 255 };
            }
            _ => {}
        }
    }
    Ok(())
}

/// One image's bytes to light values into `out` (width x height x 4). The float formats come
/// back as they are (anything not finite as 0); RGBA16161616 as 0-1; the 8-bit formats are
/// taken as sRGB and made linear, alpha straight.
pub fn decode_float(format: i32, width: i32, height: i32, data: &[u8], out: &mut [f32]) -> Result<(), DecodeError> {
    if !is_float_format(format) {
        let mut eight = vec![0u8; out.len()];
        decode(format, width, height, data, &mut eight)?;
        let linear = linear_table();
        for (i, (value, byte)) in out.iter_mut().zip(eight).enumerate() {
            *value = if i % 4 == 3 { byte as f32 / 255.0 } else { linear[byte as usize] };
        }
        return Ok(());
    }
    let size = image_size(format, width, height);
    if width <= 0 || height <= 0 {
        return Err(DecodeError::Unsupported);
    }
    if data.len() < size {
        return Err(DecodeError::CutOff);
    }
    let pixels = width as usize * height as usize;
    assert_eq!(out.len(), pixels * 4, "the output is width x height x 4 floats");
    let pixel_bytes = size / pixels;
    for (s, p) in data[..size].chunks_exact(pixel_bytes).zip(out.chunks_exact_mut(4)) {
        match format {
            format::RGBA16161616F => (0..4).for_each(|c| p[c] = half_to_float(u16_at(s, c * 2))),
            format::RGBA16161616 => (0..4).for_each(|c| p[c] = u16_at(s, c * 2) as f32 / 65535.0),
            _ => {
                let channels = pixel_bytes / 4;
                for c in 0..3 {
                    p[c] = f32_at(s, c.min(channels - 1) * 4);
                }
                p[3] = if channels == 4 { f32_at(s, 12) } else { 1.0 };
            }
        }
        for value in p.iter_mut() {
            if !value.is_finite() {
                *value = 0.0;
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A 7.2 file's header with no thumbnail, then `pixels`.
    fn file(format: i32, width: u16, height: u16, mips: u8, flags: u32, pixels: &[u8]) -> Vec<u8> {
        let mut out = vec![0u8; 80];
        out[..4].copy_from_slice(b"VTF\0");
        out[4..8].copy_from_slice(&7u32.to_le_bytes());
        out[8..12].copy_from_slice(&2u32.to_le_bytes());
        out[12..16].copy_from_slice(&80u32.to_le_bytes());
        out[16..18].copy_from_slice(&width.to_le_bytes());
        out[18..20].copy_from_slice(&height.to_le_bytes());
        out[20..24].copy_from_slice(&flags.to_le_bytes());
        out[24..26].copy_from_slice(&1u16.to_le_bytes());
        out[48..52].copy_from_slice(&1.0f32.to_le_bytes());
        out[52..56].copy_from_slice(&format.to_le_bytes());
        out[56] = mips;
        out[57..61].copy_from_slice(&NO_FORMAT.to_le_bytes());
        out[63..65].copy_from_slice(&1u16.to_le_bytes());
        out.extend_from_slice(pixels);
        out
    }

    #[test]
    fn reads_a_header_and_finds_the_images() {
        let data = file(format::BGRA8888, 2, 2, 2, 0, &[0u8; 4 * 4 + 4]);
        let header = read(&data).expect("read");
        assert_eq!((header.width, header.height, header.mip_count, header.faces), (2, 2, 2, 1));
        assert_eq!(header.image_offset, 80);
        assert_eq!(header.low_res_format, format::NONE);
    }

    #[test]
    fn untrusted_headers_fail_cleanly() {
        assert_eq!(read(b"VTF\0").unwrap_err(), "not a VTF file");
        let mut data = file(format::DXT1, 4, 4, 1, 0, &[0u8; 8]);
        assert!(read(&data).is_ok());
        data.truncate(data.len() - 1);
        assert_eq!(read(&data).unwrap_err(), "the image data is cut off");
        let data = file(99, 4, 4, 1, 0, &[]);
        assert_eq!(read(&data).unwrap_err(), "image format 99 is not supported");
        let mut data = file(format::DXT1, 4, 4, 1, 0, &[0u8; 8]);
        data[12..16].copy_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(read(&data).unwrap_err(), "the header is cut off");
        // Every prefix of a good file is refused, never a panic.
        let data = file(format::DXT5, 8, 8, 4, FLAG_ENVMAP, &[0u8; 2048]);
        for n in 0..data.len() {
            let _ = read(&data[..n]);
        }
    }

    #[test]
    fn a_cube_map_without_its_sphere_map_has_six_faces() {
        let data = file(format::I8, 1, 1, 1, FLAG_ENVMAP, &[0u8; 6]);
        assert_eq!(read(&data).expect("read").faces, 6);
        let data = file(format::I8, 1, 1, 1, FLAG_ENVMAP, &[0u8; 7]);
        assert_eq!(read(&data).expect("read").faces, 7);
    }

    #[test]
    fn decodes_dxt1_and_its_transparent_index() {
        // c0 = white, c1 = black, c0 <= c1 is false: four colours; then a block in
        // three-colour mode, index 3 transparent.
        let mut block = [0xFFu8, 0xFF, 0, 0, 0, 0, 0, 0];
        let mut out = [0u8; 64];
        decode(format::DXT1, 4, 4, &block, &mut out).unwrap();
        assert_eq!(&out[..4], &[255, 255, 255, 255]);
        block = [0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF];
        decode(format::DXT1, 4, 4, &block, &mut out).unwrap();
        assert_eq!(&out[..4], &[0, 0, 0, 0]);
        assert_eq!(decode(format::DXT1, 8, 8, &block, &mut [0u8; 256]), Err(DecodeError::CutOff));
        assert_eq!(decode(format::P8, 1, 1, &[0], &mut [0u8; 4]), Err(DecodeError::Unsupported));
    }

    #[test]
    fn decodes_float_formats() {
        let mut out = [0f32; 4];
        let half_two = 0x4000u16.to_le_bytes();
        let pixel = [half_two[0], half_two[1], 0, 0, 0, 0x7C, 0, 0x3C];
        decode_float(format::RGBA16161616F, 1, 1, &pixel, &mut out).unwrap();
        assert_eq!(out, [2.0, 0.0, 65504.0, 1.0]);
        let mut bytes = [0u8; 4];
        decode(format::RGBA16161616F, 1, 1, &pixel, &mut bytes).unwrap();
        assert_eq!(bytes, [255, 0, 255, 255]);
        let nan = f32::NAN.to_le_bytes();
        decode_float(format::R32F, 1, 1, &nan, &mut out).unwrap();
        assert_eq!(out, [0.0, 0.0, 0.0, 1.0]);
    }
}
