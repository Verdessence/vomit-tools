// SPDX-License-Identifier: GPL-3.0-or-later
//! The .vcs layout, read from the files themselves and the SDK's header of their structures
//! (shader_vcs_version.h). Version 6 (and 5) keep a static combo's dynamic combos in blocks,
//! LZMA packed or stored; version 4 (assembly shaders) a dictionary of each combo's bytecode.

const HEADER_SIZE: usize = 28;
const SENTINEL: u32 = 0xFFFF_FFFF;
// A block's word: its size, and whether it is LZMA packed or stored as it is.
const BLOCK_LZMA: u32 = 0x4000_0000;
const BLOCK_STORED: u32 = 0x8000_0000;
const BLOCK_SIZE_MASK: u32 = 0x3FFF_FFFF;
const LZMA_IDENT: u32 = u32::from_le_bytes(*b"LZMA");
// No combo's bytecode is bigger than this; past it the file is broken.
const MOST_BYTECODE: usize = 1 << 20;
const MOST_COMBOS: usize = 1 << 20;

/// One combination's bytecode, by its static and dynamic combo numbers.
#[derive(Debug)]
pub struct Combo {
    pub static_combo: u32,
    pub dynamic_combo: u32,
    pub tokens: Vec<u32>,
}

/// A whole file: its header's fields, its combos (by static combo, then dynamic), and the
/// static combos that are another's bytecode (this one, the one it is the same as).
#[derive(Debug)]
pub struct VcsFile {
    pub version: i32,
    pub total_combos: i32,
    pub dynamic_combos: i32,
    pub flags: u32,
    pub centroid_mask: u32,
    pub source_crc: u32,
    pub combos: Vec<Combo>,
    pub aliases: Vec<(u32, u32)>,
}

/// Unpacks an LZMA stream: (its 5 property bytes, the packed bytes, the unpacked size), the
/// bytes or none. The caller's (the C++ has liblzma).
pub type Unpack<'a> = &'a mut dyn FnMut(&[u8], &[u8], usize) -> Option<Vec<u8>>;

fn read32(bytes: &[u8], at: usize) -> Option<u32> {
    let word = bytes.get(at..at.checked_add(4)?)?;
    Some(u32::from_le_bytes(word.try_into().ok()?))
}

/// Bytes as the tokens they hold (a whole number of them).
fn tokens_of(bytes: &[u8]) -> Vec<u32> {
    bytes.chunks_exact(4).map(|word| u32::from_le_bytes(word.try_into().unwrap())).collect()
}

/// A static combo's blocks one after another, each unpacked, up to the sentinel.
fn read_blocks(bytes: &[u8], mut at: usize, unpack: Unpack) -> Result<Vec<u8>, String> {
    let mut out = Vec::new();
    loop {
        let word = read32(bytes, at).ok_or("a block runs past the end")?;
        at += 4;
        if word == SENTINEL {
            return Ok(out);
        }
        let size = (word & BLOCK_SIZE_MASK) as usize;
        if size > bytes.len() - at {
            return Err("a block runs past the end".into());
        }
        let block = &bytes[at..at + size];
        at += size;
        if word & BLOCK_STORED != 0 {
            out.extend_from_slice(block);
            continue;
        }
        if word & BLOCK_LZMA == 0 {
            return Err(format!("a block packed in a way this doesn't read ({word:#010x})"));
        }
        let unpacked = read32(block, 4);
        match (read32(block, 0), unpacked) {
            (Some(LZMA_IDENT), Some(unpacked)) if block.len() >= 17 && (unpacked as usize) <= MOST_BYTECODE * 4 => {
                let bytes = unpack(&block[12..17], &block[17..], unpacked as usize).ok_or("an LZMA block that doesn't unpack")?;
                out.extend_from_slice(&bytes);
            }
            _ => return Err("an LZMA block without its header".into()),
        }
    }
}

impl VcsFile {
    /// A combo's bytecode by its numbers (an alias's own source when it is one).
    pub fn find(&self, mut static_combo: u32, dynamic_combo: u32) -> Option<&Combo> {
        if let Some(&(_, source)) = self.aliases.iter().find(|&&(this, _)| this == static_combo) {
            static_combo = source;
        }
        self.combos.iter().find(|combo| combo.static_combo == static_combo && combo.dynamic_combo == dynamic_combo)
    }
}

/// The header, then (version 5 and 6) the static combos' places and their aliases, each static
/// combo's blocks holding its dynamic combos as (number, size, bytecode); or (version 4) a
/// dictionary of every combo's place and size. Why not, when the bytes aren't a .vcs this reads.
pub fn read_vcs(bytes: &[u8], unpack: Unpack) -> Result<VcsFile, String> {
    if bytes.len() < HEADER_SIZE {
        return Err("too short for a .vcs header".into());
    }
    let word = |at: usize| read32(bytes, at).unwrap_or(0);
    let mut file = VcsFile {
        version: word(0) as i32,
        total_combos: word(4) as i32,
        dynamic_combos: word(8) as i32,
        flags: word(12),
        centroid_mask: word(16),
        source_crc: word(24),
        combos: Vec::new(),
        aliases: Vec::new(),
    };
    if file.version == 4 {
        // Every combo's place and size, in combo order (dynamic numbers first). The header counts
        // every combo the options make (most never built); only the dictionary's are read.
        let combos = file.total_combos as u32 as usize;
        if combos > (bytes.len() - HEADER_SIZE) / 8 {
            return Err("the dictionary runs past the end".into());
        }
        let dynamic = file.dynamic_combos.max(1) as u32;
        for i in 0..combos {
            let offset = word(HEADER_SIZE + i * 8);
            let size = word(HEADER_SIZE + i * 8 + 4) as usize;
            if offset == SENTINEL || size == 0 {
                continue;
            }
            let offset = offset as usize;
            if offset > bytes.len() || size > bytes.len() - offset || size > MOST_BYTECODE {
                return Err(format!("combo {i} runs past the end"));
            }
            file.combos.push(Combo { static_combo: i as u32 / dynamic, dynamic_combo: i as u32 % dynamic, tokens: tokens_of(&bytes[offset..offset + size]) });
        }
        return Ok(file);
    }
    if file.version != 5 && file.version != 6 {
        return Err(format!("version {} isn't one this reads (4, 5 or 6)", file.version));
    }
    let statics = word(20) as usize;
    if statics > MOST_COMBOS || statics > (bytes.len() - HEADER_SIZE) / 8 {
        return Err("the static combos run past the end".into());
    }
    let places: Vec<(u32, u32)> = (0..statics).map(|i| (word(HEADER_SIZE + i * 8), word(HEADER_SIZE + i * 8 + 4))).collect();
    // Version 6 lists the static combos that are another's after them; 5 has no such list.
    let mut at = HEADER_SIZE + statics * 8;
    if file.version == 6 {
        let aliases = read32(bytes, at).map(|n| n as usize);
        match aliases {
            Some(aliases) if aliases <= MOST_COMBOS && aliases <= (bytes.len() - at - 4) / 8 => {
                at += 4;
                file.aliases = (0..aliases).map(|i| (word(at + i * 8), word(at + i * 8 + 4))).collect();
            }
            _ => return Err("the aliases run past the end".into()),
        }
    }
    for &(static_combo, offset) in &places {
        if static_combo == SENTINEL {
            continue; // the end of the list (its offset is the file's end)
        }
        let offset = offset as usize;
        if offset >= bytes.len() {
            return Err(format!("static combo {static_combo} is past the end"));
        }
        let records = read_blocks(bytes, offset, unpack).map_err(|why| format!("static combo {static_combo}: {why}"))?;
        let mut record = 0;
        while record + 8 <= records.len() {
            let dynamic_combo = read32(&records, record).unwrap();
            if dynamic_combo == SENTINEL {
                break;
            }
            let size = read32(&records, record + 4).unwrap() as usize;
            record += 8;
            if size > records.len() - record || size > MOST_BYTECODE {
                return Err(format!("static combo {static_combo}, dynamic combo {dynamic_combo}, runs past its blocks"));
            }
            file.combos.push(Combo { static_combo, dynamic_combo, tokens: tokens_of(&records[record..record + size]) });
            record += size;
        }
    }
    Ok(file)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn put(bytes: &mut Vec<u8>, words: &[u32]) {
        for word in words {
            bytes.extend_from_slice(&word.to_le_bytes());
        }
    }

    fn no_lzma(_: &[u8], _: &[u8], _: usize) -> Option<Vec<u8>> {
        None
    }

    #[test]
    fn version_6_stored_blocks_and_aliases() {
        // Header: version 6, 2 combos, 2 dynamic, flags, centroid, 2 statics (one the sentinel), crc.
        let mut bytes = Vec::new();
        put(&mut bytes, &[6, 2, 2, 0, 0, 2, 0xABCD]);
        let first_block = (HEADER_SIZE + 2 * 8 + 4 + 8) as u32;
        put(&mut bytes, &[0, first_block, SENTINEL, 0]);
        put(&mut bytes, &[1, 7, 0]); // one alias: static combo 7 is 0's bytecode
        // A stored block: dynamic combo 1, 8 bytes of bytecode, then the end.
        let mut records = Vec::new();
        put(&mut records, &[1, 8, 0xFFFE0300, 0x0000FFFF, SENTINEL]);
        put(&mut bytes, &[BLOCK_STORED | records.len() as u32]);
        bytes.extend_from_slice(&records);
        put(&mut bytes, &[SENTINEL]);
        let file = read_vcs(&bytes, &mut no_lzma).expect("reads");
        assert_eq!(file.version, 6);
        assert_eq!(file.source_crc, 0xABCD);
        assert_eq!(file.combos.len(), 1);
        assert_eq!(file.combos[0].tokens, vec![0xFFFE0300, 0x0000FFFF]);
        assert_eq!(file.find(7, 1).map(|combo| combo.static_combo), Some(0));
        assert!(file.find(0, 0).is_none());
    }

    #[test]
    fn short_and_unknown_files_say_why() {
        assert!(read_vcs(&[0; 4], &mut no_lzma).unwrap_err().contains("too short"));
        let mut bytes = Vec::new();
        put(&mut bytes, &[9, 0, 0, 0, 0, 0, 0]);
        assert!(read_vcs(&bytes, &mut no_lzma).unwrap_err().contains("version 9"));
    }

    #[test]
    fn version_4_dictionary() {
        let mut bytes = Vec::new();
        put(&mut bytes, &[4, 2, 1, 0, 0, 0, 0]);
        let data = (HEADER_SIZE + 16) as u32;
        put(&mut bytes, &[data, 4, SENTINEL, 0]);
        put(&mut bytes, &[0xFFFF0200]);
        let file = read_vcs(&bytes, &mut no_lzma).expect("reads");
        assert_eq!(file.combos.len(), 1);
        assert_eq!(file.combos[0].tokens, vec![0xFFFF0200]);
    }
}
