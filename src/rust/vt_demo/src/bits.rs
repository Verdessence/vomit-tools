// SPDX-License-Identifier: GPL-3.0-or-later
//! A cursor over bits, lowest bit of each byte first, as Source packs what it sends (the Rust
//! side of `src/core/demo/Bits.h`). Reading past the end gives zeros and sets a flag the caller
//! checks once at the end.

#[derive(Clone, Copy, Default)]
pub struct BitReader<'a> {
    data: &'a [u8], // the whole buffer the reader began in
    at: usize,      // in bits
    end: usize,
    overflow: bool,
}

impl<'a> BitReader<'a> {
    pub fn new(data: &'a [u8]) -> Self {
        Self { data, at: 0, end: data.len() * 8, overflow: false }
    }

    #[inline]
    pub fn left(&self) -> usize {
        self.end - self.at
    }

    #[inline]
    pub fn is_overflowed(&self) -> bool {
        self.overflow
    }

    /// Up to 32 bits.
    #[inline]
    pub fn read_bits(&mut self, count: i32) -> u32 {
        if count <= 0 {
            return 0;
        }
        let count = count as usize;
        if self.left() < count {
            self.overflow = true;
            self.at = self.end;
            return 0;
        }
        let byte = self.at >> 3;
        let shift = (self.at & 7) as u32;
        let value = if byte + 8 <= self.data.len() {
            u64::from_le_bytes(self.data[byte..byte + 8].try_into().unwrap())
        } else {
            let mut buf = [0u8; 8];
            let rest = &self.data[byte..];
            buf[..rest.len()].copy_from_slice(rest);
            u64::from_le_bytes(buf)
        };
        self.at += count;
        ((value >> shift) & ((1u64 << count) - 1)) as u32
    }

    #[inline]
    pub fn read_signed_bits(&mut self, count: i32) -> i32 {
        let value = self.read_bits(count);
        if count <= 0 || count >= 32 {
            return value as i32;
        }
        let sign = 1u32 << (count - 1);
        (value ^ sign).wrapping_sub(sign) as i32
    }

    #[inline]
    pub fn read_bit(&mut self) -> bool {
        self.read_bits(1) != 0
    }

    #[inline]
    pub fn read_float(&mut self) -> f32 {
        f32::from_bits(self.read_bits(32))
    }

    /// Bytes up to a zero.
    pub fn read_string(&mut self) -> Vec<u8> {
        let mut text = Vec::new();
        while !self.overflow {
            let ch = self.read_bits(8) as u8;
            if ch == 0 {
                break;
            }
            text.push(ch);
        }
        text
    }

    pub fn read_bytes(&mut self, out: &mut [u8]) {
        for b in out.iter_mut() {
            *b = self.read_bits(8) as u8;
        }
    }

    #[inline]
    pub fn skip(&mut self, bits: usize) {
        if self.left() < bits {
            self.overflow = true;
            self.at = self.end;
            return;
        }
        self.at += bits;
    }

    /// The next `bits` as a reader of their own, and this one moved past them.
    pub fn read_block(&mut self, mut bits: usize) -> BitReader<'a> {
        let mut block = *self;
        if self.left() < bits {
            self.overflow = true;
            bits = self.left();
        }
        block.end = self.at + bits;
        block.overflow = false;
        self.at += bits;
        block
    }

    /// Seven bits a byte, the eighth saying another follows.
    pub fn read_var_int(&mut self) -> u32 {
        let mut value = 0u32;
        let mut shift = 0;
        while shift < 35 {
            let byte = self.read_bits(8);
            value |= (byte & 0x7f).wrapping_shl(shift);
            if byte & 0x80 == 0 {
                break;
            }
            shift += 7;
        }
        value
    }

    /// Two bits saying how wide the number after them is: 4, 8, 12 or 32 bits.
    #[inline]
    pub fn read_var_bits(&mut self) -> u32 {
        const WIDTHS: [i32; 4] = [4, 8, 12, 32];
        let width = WIDTHS[self.read_bits(2) as usize];
        self.read_bits(width)
    }

    /// A world coordinate: whole part and fraction flags, the sign, 14 bits of whole part
    /// (less one) and 5 of fraction.
    pub fn read_coord(&mut self) -> f32 {
        let whole = self.read_bit();
        let fraction = self.read_bit();
        if !whole && !fraction {
            return 0.0;
        }
        let negative = self.read_bit();
        let n_whole = if whole { self.read_bits(14) + 1 } else { 0 };
        let n_fraction = if fraction { self.read_bits(5) } else { 0 };
        let value = n_whole as f32 + n_fraction as f32 / 32.0;
        if negative { -value } else { value }
    }

    /// A multiplayer coordinate (11 bits of whole part inside the usual bounds).
    pub fn read_coord_mp(&mut self, integral: bool, low_precision: bool) -> f32 {
        let in_bounds = self.read_bit();
        let whole = self.read_bit();
        let whole_bits = if in_bounds { 11 } else { 14 };
        if integral {
            if !whole {
                return 0.0;
            }
            let negative = self.read_bit();
            let value = (self.read_bits(whole_bits) + 1) as f32;
            return if negative { -value } else { value };
        }
        let negative = self.read_bit();
        let n_whole = if whole { self.read_bits(whole_bits) + 1 } else { 0 };
        let n_fraction = self.read_bits(if low_precision { 3 } else { 5 });
        let value = n_whole as f32 + n_fraction as f32 / if low_precision { 8.0 } else { 32.0 };
        if negative { -value } else { value }
    }
}
