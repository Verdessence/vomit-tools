// SPDX-License-Identifier: GPL-3.0-or-later
//! The map's header and lump table, compressed lumps, the entity lump, lump files (a lump the
//! game reads in place of the map's own) and the pakfile's, the static props' game lump and
//! the visibility lump's rows.

pub const LUMP_COUNT: usize = 64;
const BSP_IDENT: u32 = u32::from_le_bytes(*b"VBSP");
const LZMA_IDENT: u32 = u32::from_le_bytes(*b"LZMA");
/// Ident, version, 64 lumps of four 32-bit fields, map revision.
pub const HEADER_SIZE: usize = 4 + 4 + LUMP_COUNT * 16 + 4;
/// "LZMA", the size unpacked, the size packed, the 5 property bytes.
const VALVE_LZMA_HEADER: usize = 17;
/// Offset, lump number, version, length, map revision.
const LUMP_FILE_HEADER_SIZE: usize = 20;
const ZIP_LOCAL: u32 = 0x0403_4b50;
const ZIP_CENTRAL: u32 = 0x0201_4b50;
const ZIP_END: u32 = 0x0605_4b50;
const ZIP_STORED: u16 = 0;
const ZIP_LZMA: u16 = 14;
const STATIC_PROP_LUMP_ID: u32 = u32::from_be_bytes(*b"sprp");
const STATIC_PROP_NAME_SIZE: usize = 128;
const STATIC_PROP_BASE_SIZE: usize = 56;

/// Unpacks raw LZMA: (the 5 property bytes, the stream, the size it unpacks to), None when it
/// doesn't come out to exactly that size.
pub type Unpack<'a> = dyn FnMut(&[u8], &[u8], usize) -> Option<Vec<u8>> + 'a;

/// A little-endian value at an offset; None past the end.
pub fn u16_at(bytes: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_le_bytes(
        bytes.get(at..at.checked_add(2)?)?.try_into().ok()?,
    ))
}

/// See `u16_at`.
pub fn u32_at(bytes: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(
        bytes.get(at..at.checked_add(4)?)?.try_into().ok()?,
    ))
}

/// See `u16_at`.
pub fn f32_at(bytes: &[u8], at: usize) -> Option<f32> {
    u32_at(bytes, at).map(f32::from_bits)
}

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct Lump {
    pub offset: u32,
    pub length: u32,
    pub version: u32,
    /// Nonzero when the lump is LZMA-compressed: its size once unpacked.
    pub uncompressed: u32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Header {
    pub version: i32,
    pub revision: i32,
    pub lumps: [Lump; LUMP_COUNT],
}

#[derive(Debug, PartialEq, Eq)]
pub enum HeaderError {
    NotAMap,
    OutsideTheFile,
}

/// The lump table with its fields in one order; None when a lump lies outside the file,
/// which means the order is wrong (or the file is cut short).
fn read_lumps(header: &[u8], file_size: u64, version_first: bool) -> Option<[Lump; LUMP_COUNT]> {
    let mut lumps = [Lump::default(); LUMP_COUNT];
    for (i, lump) in lumps.iter_mut().enumerate() {
        let at = 8 + i * 16;
        let field = |k: usize| u32_at(header, at + k * 4);
        let (version, offset, length) = if version_first {
            (field(0)?, field(1)?, field(2)?)
        } else {
            (field(2)?, field(0)?, field(1)?)
        };
        *lump = Lump {
            offset,
            length,
            version,
            uncompressed: field(3)?,
        };
        if length != 0
            && ((offset as usize) < HEADER_SIZE
                || u64::from(offset) + u64::from(length) > file_size)
        {
            return None;
        }
    }
    Some(lumps)
}

/// The header out of the file's first bytes (at least `HEADER_SIZE` of them). Left 4 Dead 2's
/// version 21 maps put each lump's version before its offset: the order that keeps every lump
/// inside the file is the one taken.
pub fn read_header(header: &[u8], file_size: u64) -> Result<Header, HeaderError> {
    if header.len() < HEADER_SIZE || u32_at(header, 0) != Some(BSP_IDENT) {
        return Err(HeaderError::NotAMap);
    }
    let lumps = read_lumps(header, file_size, false)
        .or_else(|| read_lumps(header, file_size, true))
        .ok_or(HeaderError::OutsideTheFile)?;
    Ok(Header {
        version: u32_at(header, 4).unwrap_or(0) as i32,
        revision: u32_at(header, HEADER_SIZE - 4).unwrap_or(0) as i32,
        lumps,
    })
}

/// A compressed lump ("LZMA", its size unpacked, its size packed, the properties, the raw
/// stream) unpacked; None when it isn't one or won't unpack.
pub fn decompress(lump: &[u8], unpack: &mut Unpack) -> Option<Vec<u8>> {
    if lump.len() < VALVE_LZMA_HEADER || u32_at(lump, 0)? != LZMA_IDENT {
        return None;
    }
    unpack(
        &lump[12..17],
        &lump[VALVE_LZMA_HEADER..],
        u32_at(lump, 4)? as usize,
    )
}

/// Bytes that may be compressed (a game lump's, a lump file's): unpacked when they begin
/// "LZMA", as they are otherwise.
pub fn unpack_if_compressed(stored: &[u8], unpack: &mut Unpack) -> Option<Vec<u8>> {
    if stored.len() >= VALVE_LZMA_HEADER && u32_at(stored, 0) == Some(LZMA_IDENT) {
        decompress(stored, unpack)
    } else {
        Some(stored.to_vec())
    }
}

/// The entity lump's text: blocks of quoted keys and values, ended by a zero byte. Values have
/// no escapes (outputs separate their parts with commas or an escape character instead).
/// Unterminated text gives what was read up to there. Each entity is its pairs in file order.
pub fn parse_entities(text: &[u8]) -> Vec<Vec<(Vec<u8>, Vec<u8>)>> {
    let mut entities: Vec<Vec<(Vec<u8>, Vec<u8>)>> = Vec::new();
    let mut open = false;
    let mut key: Option<Vec<u8>> = None;
    let mut i = 0;
    while i < text.len() && text[i] != 0 {
        match text[i] {
            b'{' => {
                entities.push(Vec::new());
                open = true;
                key = None;
            }
            b'}' => open = false,
            b'"' => {
                let Some(length) = text[i + 1..].iter().position(|&ch| ch == b'"') else {
                    break;
                };
                let token = text[i + 1..i + 1 + length].to_vec();
                i += 1 + length;
                if open {
                    match key.take() {
                        None => key = Some(token),
                        Some(name) => entities
                            .last_mut()
                            .expect("an entity is open")
                            .push((name, token)),
                    }
                }
            }
            _ => {}
        }
        i += 1;
    }
    entities
}

/// The map name (lower case) and lump number in a lump file's name ("maps/<map>_l_<n>.lmp",
/// any case, either slash); None for any other name.
pub fn lump_file_name(path: &[u8]) -> Option<(Vec<u8>, usize)> {
    let lower: Vec<u8> = path
        .to_ascii_lowercase()
        .into_iter()
        .map(|ch| if ch == b'\\' { b'/' } else { ch })
        .collect();
    let name = match lower.iter().rposition(|&ch| ch == b'/') {
        Some(slash) => &lower[slash + 1..],
        None => &lower[..],
    };
    let stem = name.strip_suffix(b".lmp")?;
    let marker = stem
        .windows(3)
        .rposition(|w| w == b"_l_")
        .filter(|&at| at > 0)?;
    let number = &stem[marker + 3..];
    if number.is_empty() || !number.iter().all(u8::is_ascii_digit) {
        return None;
    }
    let lump: usize = std::str::from_utf8(number).ok()?.parse().ok()?;
    (lump < LUMP_COUNT).then(|| (stem[..marker].to_vec(), lump))
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LumpFile {
    pub path: Vec<u8>,
    pub lump: i32,
    pub revision: i32,
    pub data: Vec<u8>,
}

/// A lump file's header read and its lump taken out (unpacked when compressed); None when it
/// isn't one. The header's offset and length are checked against the file's size.
pub fn read_lump_file(file: &[u8], path: &[u8], unpack: &mut Unpack) -> Option<LumpFile> {
    if file.len() < LUMP_FILE_HEADER_SIZE {
        return None;
    }
    let offset = u32_at(file, 0)? as usize;
    let lump = u32_at(file, 4)?;
    let length = u32_at(file, 12)? as usize;
    if lump as usize >= LUMP_COUNT || offset < LUMP_FILE_HEADER_SIZE {
        return None;
    }
    let stored = file.get(offset..offset.checked_add(length)?)?;
    let data = unpack_if_compressed(stored, unpack)?;
    Some(LumpFile {
        path: path.to_vec(),
        lump: lump as i32,
        revision: u32_at(file, 16)? as i32,
        data,
    })
}

/// The lump files packed into a pakfile (stored or LZMA entries; others are skipped). With a
/// map name, only that map's; without one, those of the one map the pakfile has lump files
/// for (none when it has them for several). The zip's central directory is walked from its
/// end record; a repacked zip can count its offsets from elsewhere than its start, and the gap
/// between where the directory says it is and where it is fixes that.
pub fn packed_lump_files(pakfile: &[u8], map_name: &[u8], unpack: &mut Unpack) -> Vec<LumpFile> {
    let map_name = map_name.to_ascii_lowercase();
    let Some(mut end) = pakfile.len().checked_sub(22) else {
        return Vec::new();
    };
    let lowest = end.saturating_sub(65535);
    while u32_at(pakfile, end) != Some(ZIP_END) {
        if end == lowest {
            return Vec::new();
        }
        end -= 1;
    }
    let field16 = |at: usize| u16_at(pakfile, at).unwrap_or(0) as usize;
    let field32 = |at: usize| u32_at(pakfile, at).unwrap_or(0) as usize;
    let entries = field16(end + 10);
    let directory_size = field32(end + 12);
    let directory_at = field32(end + 16);
    if directory_size > end {
        return Vec::new();
    }
    let shift = (end - directory_size) as i64 - directory_at as i64;
    let mut at = end - directory_size;
    let mut found: Vec<(Vec<u8>, LumpFile)> = Vec::new();
    for _ in 0..entries {
        if at + 46 > end || u32_at(pakfile, at) != Some(ZIP_CENTRAL) {
            break;
        }
        let method = field16(at + 10) as u16;
        let packed_size = field32(at + 20);
        let unpacked_size = field32(at + 24);
        let name_size = field16(at + 28);
        let next = at + 46 + name_size + field16(at + 30) + field16(at + 32);
        let local = field32(at + 42) as i64 + shift;
        let path = pakfile[at + 46..at + 46 + name_size.min(end - at - 46)].to_vec();
        at = next;
        let Some((map, _)) = lump_file_name(&path) else {
            continue;
        };
        if !map_name.is_empty() && map != map_name {
            continue;
        }
        let Ok(local) = usize::try_from(local) else {
            continue;
        };
        if local.checked_add(30).is_none_or(|e| e > pakfile.len())
            || u32_at(pakfile, local) != Some(ZIP_LOCAL)
        {
            continue;
        }
        let data_at = local + 30 + field16(local + 26) + field16(local + 28);
        let Some(packed) = data_at
            .checked_add(packed_size)
            .and_then(|data_end| pakfile.get(data_at..data_end))
        else {
            continue;
        };
        let bytes = match method {
            ZIP_STORED => Some(packed.to_vec()),
            // Zip's LZMA: a version, the properties' size, the properties, the stream.
            ZIP_LZMA
                if packed.len() >= 4
                    && 4 + u16_at(packed, 2).unwrap_or(0) as usize <= packed.len() =>
            {
                let properties = u16_at(packed, 2).unwrap_or(0) as usize;
                if properties == 5 {
                    unpack(&packed[4..9], &packed[9..], unpacked_size)
                } else {
                    None
                }
            }
            _ => None,
        };
        if let Some(lump) = bytes.and_then(|bytes| read_lump_file(&bytes, &path, unpack)) {
            found.push((map, lump));
        }
    }
    let Some(first) = found.first().map(|(map, _)| map.clone()) else {
        return Vec::new();
    };
    if map_name.is_empty() && found.iter().any(|(map, _)| *map != first) {
        return Vec::new(); // lump files for more than one map, and nothing says which this is
    }
    found.into_iter().map(|(_, lump)| lump).collect()
}

#[derive(Clone, Copy, Default, Debug, PartialEq)]
#[repr(C)]
pub struct StaticProp {
    pub origin: [f32; 3],
    pub angles: [f32; 3],
    /// Into `StaticProps::names`.
    pub name: u32,
    pub solid: u8,
    /// Only 0 or 1: whether `fade_scale` was in the record.
    pub has_fade_scale: u8,
    pub flags: u32,
    pub skin: i32,
    pub fade_min: f32,
    pub fade_max: f32,
    pub fade_scale: f32,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct StaticProps {
    pub version: i32,
    pub names: Vec<Vec<u8>>,
    pub props: Vec<StaticProp>,
}

#[derive(Debug, PartialEq)]
pub enum StaticPropsError {
    /// The game lump wouldn't unpack.
    Unpack,
    /// The records' size doesn't divide what is left (the version's layout isn't one read).
    Layout(i32),
}

/// The static props out of the game lump: its directory (`directory`, the game lump's bytes)
/// names where in the file each game lump is. Ok(None) when the map has none. A prop that
/// names no model in the list is left out.
pub fn static_props(
    file: &[u8],
    game_lump: Lump,
    directory: &[u8],
    unpack: &mut Unpack,
) -> Result<Option<StaticProps>, StaticPropsError> {
    let lumps = u32_at(directory, 0).map_or(0, |n| (n as i32).max(0) as usize);
    for i in 0..lumps {
        let at = 4 + i * 16;
        if at + 16 > directory.len() {
            break;
        }
        if u32_at(directory, at) != Some(STATIC_PROP_LUMP_ID) {
            continue;
        }
        let version = i32::from(u16_at(directory, at + 6).unwrap_or(0));
        let offset = u32_at(directory, at + 8).unwrap_or(0) as usize;
        let mut length = u32_at(directory, at + 12).unwrap_or(0) as usize;
        // A compressed game lump's length is its size unpacked: it runs to the next one.
        if u16_at(directory, at + 4).unwrap_or(0) & 1 != 0 {
            let next = if at + 32 <= directory.len() {
                u32_at(directory, at + 24).unwrap_or(0) as usize
            } else {
                game_lump.offset as usize + game_lump.length as usize
            };
            length = next.saturating_sub(offset);
        }
        let Some(stored) = file.get(offset..offset.saturating_add(length)) else {
            continue;
        };
        let props = unpack_if_compressed(stored, unpack).ok_or(StaticPropsError::Unpack)?;
        let mut read = 0usize;
        let count = |read: &mut usize| -> usize {
            match u32_at(&props, *read) {
                Some(n) => {
                    *read += 4;
                    (n as i32).max(0) as usize
                }
                None => {
                    *read = props.len();
                    0
                }
            }
        };
        let names_count = count(&mut read);
        let names_at = read;
        read = read.saturating_add(names_count.saturating_mul(STATIC_PROP_NAME_SIZE));
        let leaves = if read <= props.len() {
            count(&mut read)
        } else {
            0
        };
        read = read.saturating_add(leaves.saturating_mul(2));
        let prop_count = if read <= props.len() {
            count(&mut read)
        } else {
            0
        };
        if prop_count == 0 || read >= props.len() {
            return Ok(None);
        }
        let size = (props.len() - read) / prop_count;
        if size < STATIC_PROP_BASE_SIZE || size * prop_count != props.len() - read {
            return Err(StaticPropsError::Layout(version));
        }
        // The names lie before the props, so all of them are inside the lump.
        let names: Vec<Vec<u8>> = (0..names_count)
            .map(|n| {
                let name = &props[names_at + n * STATIC_PROP_NAME_SIZE
                    ..names_at + (n + 1) * STATIC_PROP_NAME_SIZE];
                name[..name.iter().position(|&ch| ch == 0).unwrap_or(name.len())].to_vec()
            })
            .collect();
        let mut out = StaticProps {
            version,
            names,
            props: Vec::with_capacity(prop_count),
        };
        for p in 0..prop_count {
            let record = &props[read + p * size..read + (p + 1) * size];
            let f = |k: usize| f32_at(record, k).unwrap_or(0.0);
            let name = u32::from(u16_at(record, 24).unwrap_or(0));
            if name as usize >= names_count {
                continue;
            }
            // The 2013 games' version 10 has no flags byte after "solid": they are 32 bits on.
            let flags = if version == 10 && size == 72 {
                u32_at(record, 64).unwrap_or(0)
            } else {
                u32::from(record[31])
            };
            out.props.push(StaticProp {
                origin: [f(0), f(4), f(8)],
                angles: [f(12), f(16), f(20)],
                name,
                solid: record[30],
                has_fade_scale: u8::from(size >= 60),
                flags,
                skin: u32_at(record, 32).unwrap_or(0) as i32,
                fade_min: f(36),
                fade_max: f(40),
                fade_scale: if size >= 60 { f(56) } else { 0.0 },
            });
        }
        return Ok(Some(out));
    }
    Ok(None)
}

/// How many clusters the visibility lump has sets for; 0 for a map not vised (or a lump too
/// short for its own count).
pub fn vis_clusters(vis: &[u8]) -> i32 {
    match u32_at(vis, 0).map(|n| n as i32) {
        Some(n) if n > 0 && (n as u64) * 8 + 4 <= vis.len() as u64 => n,
        _ => 0,
    }
}

/// A cluster's row of the visibility lump, run-length decoded (a zero byte, then how many zero
/// bytes it stands for): each of the `out.len()` clusters, 1 where it may be seen. The row
/// is as stored; a cluster's own place in it isn't forced on.
pub fn vis_row(vis: &[u8], cluster: i32, out: &mut [u8]) {
    out.fill(0);
    let clusters = vis_clusters(vis);
    if cluster < 0 || cluster >= clusters {
        return;
    }
    let Some(mut at) = u32_at(vis, 4 + cluster as usize * 8).map(|n| n as i32 as isize as usize)
    else {
        return;
    };
    let mut other = 0usize;
    while other < out.len() && at < vis.len() {
        let byte = vis[at];
        at += 1;
        if byte == 0 {
            let zeros = if at < vis.len() { vis[at] as usize } else { 0 };
            at += 1;
            other += zeros * 8;
            if zeros == 0 {
                break;
            }
            continue;
        }
        for bit in 0..8 {
            if other >= out.len() {
                break;
            }
            if byte & (1 << bit) != 0 {
                out[other] = 1;
            }
            other += 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn no_lzma(_: &[u8], _: &[u8], _: usize) -> Option<Vec<u8>> {
        None
    }

    fn map_with(lumps: &[(usize, &[u8])]) -> Vec<u8> {
        let mut file = vec![0u8; HEADER_SIZE];
        file[0..4].copy_from_slice(b"VBSP");
        file[4..8].copy_from_slice(&20u32.to_le_bytes());
        file[HEADER_SIZE - 4..].copy_from_slice(&7u32.to_le_bytes());
        for &(index, bytes) in lumps {
            let offset = file.len() as u32;
            file[8 + index * 16..12 + index * 16].copy_from_slice(&offset.to_le_bytes());
            file[12 + index * 16..16 + index * 16]
                .copy_from_slice(&(bytes.len() as u32).to_le_bytes());
            file[16 + index * 16..20 + index * 16].copy_from_slice(&1u32.to_le_bytes());
            file.extend_from_slice(bytes);
        }
        file
    }

    #[test]
    fn header_reads_and_refuses() {
        let file = map_with(&[(0, b"{\"classname\" \"worldspawn\"}\0")]);
        let header = read_header(&file, file.len() as u64).unwrap();
        assert_eq!((header.version, header.revision), (20, 7));
        assert_eq!(header.lumps[0].offset as usize, HEADER_SIZE);
        assert_eq!(
            read_header(&file, (file.len() - 1) as u64),
            Err(HeaderError::OutsideTheFile)
        );
        assert_eq!(read_header(&file[..100], 100), Err(HeaderError::NotAMap));
        assert_eq!(read_header(b"", 0), Err(HeaderError::NotAMap));
    }

    #[test]
    fn entities_parse() {
        let entities = parse_entities(b"{\n\"classname\" \"worldspawn\"\n\"a\" \"b\"\n}\n{ \"x\" \"y\" \"x\" \"z\" }\0{ \"after\" \"zero\" }");
        assert_eq!(entities.len(), 2);
        assert_eq!(entities[0][1], (b"a".to_vec(), b"b".to_vec()));
        assert_eq!(entities[1].len(), 2);
        assert_eq!(parse_entities(b"{ \"key\" \"cut off").len(), 1);
        assert!(parse_entities(b"\"loose\" \"pair\"").is_empty());
    }

    #[test]
    fn lump_file_names() {
        assert_eq!(
            lump_file_name(b"maps\\De_Dust_l_0.lmp"),
            Some((b"de_dust".to_vec(), 0))
        );
        assert_eq!(
            lump_file_name(b"maps/a_l_b_l_63.LMP"),
            Some((b"a_l_b".to_vec(), 63))
        );
        assert_eq!(lump_file_name(b"maps/x_l_64.lmp"), None);
        assert_eq!(lump_file_name(b"maps/_l_1.lmp"), None);
        assert_eq!(lump_file_name(b"maps/x_l_.lmp"), None);
        assert_eq!(lump_file_name(b"maps/x_l_+1.lmp"), None);
    }

    #[test]
    fn lump_files_check_their_header() {
        let mut file = vec![0u8; 20];
        file[0..4].copy_from_slice(&20u32.to_le_bytes());
        file[12..16].copy_from_slice(&3u32.to_le_bytes());
        file[16..20].copy_from_slice(&5u32.to_le_bytes());
        file.extend_from_slice(b"abc");
        let lump = read_lump_file(&file, b"p", &mut no_lzma).unwrap();
        assert_eq!(
            (lump.lump, lump.revision, lump.data.as_slice()),
            (0, 5, &b"abc"[..])
        );
        file[12..16].copy_from_slice(&4u32.to_le_bytes());
        assert!(read_lump_file(&file, b"p", &mut no_lzma).is_none());
        file[12..16].copy_from_slice(&u32::MAX.to_le_bytes());
        assert!(read_lump_file(&file, b"p", &mut no_lzma).is_none());
    }

    #[test]
    fn damaged_input_never_panics() {
        let file = map_with(&[(0, b"{\"a\" \"b\"}"), (40, b"PK\x05\x06")]);
        let mut seed = 0x1234_5678u32;
        for _ in 0..2000 {
            let mut copy = file.clone();
            for _ in 0..8 {
                seed = seed.wrapping_mul(1_103_515_245).wrapping_add(12345);
                let at = (seed as usize >> 4) % copy.len();
                copy[at] = (seed >> 24) as u8;
            }
            let _ = read_header(&copy, copy.len() as u64);
            let _ = packed_lump_files(&copy, b"", &mut no_lzma);
            let _ = static_props(
                &copy,
                Lump {
                    offset: 0,
                    length: copy.len() as u32,
                    ..Default::default()
                },
                &copy,
                &mut no_lzma,
            );
            let mut row = vec![0u8; 300];
            vis_row(&copy, 0, &mut row);
            let _ = read_lump_file(&copy, b"", &mut no_lzma);
            let _ = crate::records::read(crate::records::Kind::Overlay, &copy, 0);
        }
    }
}
