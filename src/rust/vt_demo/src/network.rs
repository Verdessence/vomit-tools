// SPDX-License-Identifier: GPL-3.0-or-later
//! What is inside a demo's frames (network protocol 24), far enough to follow its entities: the
//! Rust side of `src/core/demo/Network.cpp`, step for step. Only the properties asked for are
//! kept (`Watch`); the rest are read past. The messages that aren't about entities or string
//! tables are stepped over (the C++ side hands them to Contents' listener; this one has none
//! yet).

use std::collections::{HashMap, HashSet};
use std::hash::{BuildHasherDefault, Hasher};

use crate::bits::BitReader;

pub const NETWORK_PROTOCOL: i32 = 24;
pub const MAX_ENTITIES: usize = 2048;

const MESSAGE_KIND_BITS: usize = 6;
const ENTITY_BITS: i32 = 11;
const SERIAL_BITS: i32 = 10;
const STRING_HISTORY: usize = 32;
const MAX_TABLE_DEPTH: i32 = 64;

const PROP_UNSIGNED: u32 = 1 << 0;
const PROP_COORD: u32 = 1 << 1;
const PROP_NO_SCALE: u32 = 1 << 2;
const PROP_NORMAL: u32 = 1 << 5;
const PROP_EXCLUDE: u32 = 1 << 6;
const PROP_INSIDE_ARRAY: u32 = 1 << 8;
const PROP_CHANGES_OFTEN: u32 = 1 << 10;
const PROP_COLLAPSIBLE: u32 = 1 << 12;
const PROP_COORD_MP: u32 = 1 << 13;
const PROP_COORD_MP_LOW_PRECISION: u32 = 1 << 14;
const PROP_COORD_MP_INTEGRAL: u32 = 1 << 15;

/// Entity numbers hash to themselves: they are small and dense.
#[derive(Default)]
pub struct IdentityHasher(u64);
impl Hasher for IdentityHasher {
    fn finish(&self) -> u64 {
        self.0
    }
    fn write(&mut self, bytes: &[u8]) {
        for &b in bytes {
            self.0 = (self.0 << 8) | b as u64;
        }
    }
    fn write_i32(&mut self, n: i32) {
        self.0 = n as u32 as u64;
    }
}
type IntMap<V> = HashMap<i32, V, BuildHasherDefault<IdentityHasher>>;

#[derive(Clone, Default, Debug)]
pub struct ServerInfo {
    pub protocol: i32,
    pub source_tv: bool,
    pub player_slot: i32,
    pub max_clients: i32,
    pub tick_interval: f32,
    pub map_hash: [u8; 16],
    pub game_dir: Vec<u8>,
    pub map: Vec<u8>,
    pub sky: Vec<u8>,
    pub host: Vec<u8>,
}

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Debug, Default)]
#[repr(u8)]
pub enum PropKind {
    #[default]
    Int = 0,
    Float,
    Vector,
    VectorXy,
    String,
    Array,
    Table,
}

impl PropKind {
    fn from_u32(n: u32) -> Option<Self> {
        Some(match n {
            0 => Self::Int,
            1 => Self::Float,
            2 => Self::Vector,
            3 => Self::VectorXy,
            4 => Self::String,
            5 => Self::Array,
            6 => Self::Table,
            _ => return None,
        })
    }
}

/// One property of a class, in the order entity messages number them.
#[derive(Clone, Default, Debug)]
pub struct FlatProp {
    pub table: Vec<u8>,
    pub name: Vec<u8>,
    pub kind: PropKind,
    pub flags: u32,
    pub bits: i32,
    pub low: f32,
    pub high: f32,
    pub elements: i32,
    pub element: i32,
}

#[derive(Clone, Default, Debug)]
pub struct ServerClass {
    pub name: Vec<u8>,
    pub table: Vec<u8>,
}

#[derive(Clone, Default)]
pub struct StringEntry {
    pub text: Vec<u8>,
    pub data: Vec<u8>,
}

#[derive(Clone, Default)]
pub struct StringTable {
    pub name: Vec<u8>,
    pub max_entries: i32,
    pub fixed_data: bool,
    pub fixed_bits: i32,
    pub entries: Vec<StringEntry>,
    pub revision: u64,
}

pub type PropValue = [f64; 3];

#[derive(Clone)]
pub struct Entity {
    pub class: i32,
    pub serial: i32,
    pub values: Vec<PropValue>,
    pub out_of_sight: bool,
}

impl Default for Entity {
    fn default() -> Self {
        Self { class: -1, serial: 0, values: Vec::new(), out_of_sight: false }
    }
}

/// Asked once for each class: where each property's value is kept (slot * 4 + first number),
/// or -1. An empty answer keeps nothing of the class.
pub type Watch = fn(&ServerClass, &[FlatProp]) -> Vec<i32>;

struct SendProp {
    kind: PropKind,
    name: Vec<u8>,
    flags: u32,
    table: Vec<u8>,
    elements: i32,
    low: f32,
    high: f32,
    bits: i32,
}

struct SendTable {
    name: Vec<u8>,
    props: Vec<SendProp>,
}

#[derive(Default)]
struct Flat {
    props: Vec<FlatProp>,
    elements: Vec<FlatProp>,
    watch: Vec<i32>,
    slots: i32,
    made: bool,
    baseline: Vec<PropValue>,
    baseline_revision: u64,
}

struct Baseline {
    class: i32,
    values: Vec<PropValue>,
}

struct Kept {
    tick: i32,
    versions: Vec<u32>,
}

const NO_VERSION: u32 = u32::MAX;
const KEPT_SNAPSHOTS: usize = 132;
const POOL_COMPACT_AT: usize = 1 << 16;

pub struct NetworkState {
    watch: Option<Watch>,
    slots: i32,
    max_slots: i32,
    error: String,
    server_info: Option<ServerInfo>,
    tables: Vec<SendTable>,
    table_by_name: HashMap<Vec<u8>, usize>,
    classes: Vec<ServerClass>,
    flat: Vec<Flat>,
    class_bits: i32,
    string_tables: Vec<StringTable>,
    entities: Vec<Entity>,
    baselines: [IntMap<Baseline>; 2],
    snapshots: u64,
    changed: Vec<i32>,
    keep: bool,
    server_tick: i32,
    state_tick: i32,
    pool: Vec<Entity>,
    kept: Vec<Kept>,
    versions: Vec<u32>,
}

/// The engine's log2: how many bits a number below `value` needs, less one.
fn log2(mut value: i32) -> i32 {
    let mut bits = 0;
    while value > 1 {
        value >>= 1;
        bits += 1;
    }
    bits
}

/// Valve's LZSS.
fn unpack_lzss(packed: &[u8], out: &mut Vec<u8>) -> bool {
    if packed.len() < 8 {
        return false;
    }
    let size = u32::from_le_bytes(packed[4..8].try_into().unwrap()) as usize;
    out.clear();
    out.reserve(size);
    let mut at = 8;
    let mut commands = 0u32;
    let mut left = 0;
    loop {
        if left == 0 {
            if at >= packed.len() {
                return false;
            }
            commands = packed[at] as u32;
            at += 1;
            left = 8;
        }
        left -= 1;
        if commands & 1 != 0 {
            if at + 2 > packed.len() {
                return false;
            }
            let first = packed[at] as usize;
            let second = packed[at + 1] as usize;
            at += 2;
            let back = (first << 4 | second >> 4) + 1;
            let count = (second & 15) + 1;
            if count == 1 {
                break;
            }
            if back > out.len() {
                return false;
            }
            for _ in 0..count {
                out.push(out[out.len() - back]);
            }
        } else {
            if at >= packed.len() {
                return false;
            }
            out.push(packed[at]);
            at += 1;
        }
        commands >>= 1;
    }
    out.len() == size
}

/// Snappy's raw format.
fn unpack_snappy(packed: &[u8], out: &mut Vec<u8>) -> bool {
    let mut at = 0;
    let mut size = 0usize;
    let mut shift = 0;
    loop {
        if at >= packed.len() || shift > 28 {
            return false;
        }
        let byte = packed[at] as usize;
        at += 1;
        size |= (byte & 0x7f) << shift;
        if byte & 0x80 == 0 {
            break;
        }
        shift += 7;
    }
    out.clear();
    out.reserve(size);
    while at < packed.len() {
        let tag = packed[at] as usize;
        at += 1;
        let count;
        let back;
        match tag & 3 {
            0 => {
                let mut n = tag >> 2;
                if n >= 60 {
                    let bytes = n - 59;
                    if at + bytes > packed.len() {
                        return false;
                    }
                    n = 0;
                    for i in 0..bytes {
                        n |= (packed[at + i] as usize) << (8 * i);
                    }
                    at += bytes;
                }
                n += 1;
                if at + n > packed.len() {
                    return false;
                }
                out.extend_from_slice(&packed[at..at + n]);
                at += n;
                continue;
            }
            1 => {
                if at + 1 > packed.len() {
                    return false;
                }
                count = ((tag >> 2) & 7) + 4;
                back = (tag >> 5) << 8 | packed[at] as usize;
                at += 1;
            }
            2 => {
                if at + 2 > packed.len() {
                    return false;
                }
                count = (tag >> 2) + 1;
                back = packed[at] as usize | (packed[at + 1] as usize) << 8;
                at += 2;
            }
            _ => {
                if at + 4 > packed.len() {
                    return false;
                }
                count = (tag >> 2) + 1;
                back = u32::from_le_bytes(packed[at..at + 4].try_into().unwrap()) as usize;
                at += 4;
            }
        }
        if back == 0 || back > out.len() {
            return false;
        }
        for _ in 0..count {
            out.push(out[out.len() - back]);
        }
    }
    out.len() == size
}

fn text(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

/// A float as its property's flags say it was written.
#[inline]
fn read_float_prop(reader: &mut BitReader, prop: &FlatProp) -> f32 {
    let flags = prop.flags;
    if flags & PROP_COORD != 0 {
        return reader.read_coord();
    }
    if flags & PROP_COORD_MP != 0 {
        return reader.read_coord_mp(false, false);
    }
    if flags & PROP_COORD_MP_LOW_PRECISION != 0 {
        return reader.read_coord_mp(false, true);
    }
    if flags & PROP_COORD_MP_INTEGRAL != 0 {
        return reader.read_coord_mp(true, false);
    }
    if flags & PROP_NO_SCALE != 0 {
        return reader.read_float();
    }
    if flags & PROP_NORMAL != 0 {
        let negative = reader.read_bit();
        let value = reader.read_bits(11) as f32 / 2047.0;
        return if negative { -value } else { value };
    }
    let bits = prop.bits.clamp(0, 32);
    if bits == 0 {
        return prop.low;
    }
    let most = ((1u64 << bits) - 1) as f64;
    // As the C++: the range's width in float, the rest in double.
    (prop.low as f64 + (prop.high - prop.low) as f64 * (reader.read_bits(bits) as f64 / most)) as f32
}

/// One property's value, read past; its numbers go to `out` when it is kept.
fn read_value(reader: &mut BitReader, prop: &FlatProp, flat: &Flat, out: Option<&mut [f64]>) {
    let mut out = out;
    let mut put = |n: usize, value: f64| {
        if let Some(o) = out.as_deref_mut() {
            if n < o.len() {
                o[n] = value;
            }
        }
    };
    match prop.kind {
        PropKind::Int => {
            if prop.flags & PROP_NORMAL != 0 {
                let value = reader.read_var_int();
                put(
                    0,
                    if prop.flags & PROP_UNSIGNED != 0 {
                        value as f64
                    } else {
                        ((value >> 1) ^ (value & 1).wrapping_neg()) as i32 as f64
                    },
                );
            } else if prop.flags & PROP_UNSIGNED != 0 {
                put(0, reader.read_bits(prop.bits.min(32)) as f64);
            } else {
                put(0, reader.read_signed_bits(prop.bits.min(32)) as f64);
            }
        }
        PropKind::Float => put(0, read_float_prop(reader, prop) as f64),
        PropKind::Vector => {
            let x = read_float_prop(reader, prop);
            let y = read_float_prop(reader, prop);
            let z;
            if prop.flags & PROP_NORMAL != 0 {
                let negative = reader.read_bit();
                let squares = x * x + y * y;
                let mut v = if squares < 1.0 { (1.0 - squares).sqrt() } else { 0.0 };
                if negative {
                    v = -v;
                }
                z = v;
            } else {
                z = read_float_prop(reader, prop);
            }
            put(0, x as f64);
            put(1, y as f64);
            put(2, z as f64);
        }
        PropKind::VectorXy => {
            let x = read_float_prop(reader, prop);
            put(0, x as f64);
            put(1, read_float_prop(reader, prop) as f64);
        }
        PropKind::String => {
            let n = reader.read_bits(9) as usize;
            reader.skip(n * 8);
        }
        PropKind::Array => {
            let count = reader.read_bits(log2(prop.elements) + 1) as i32;
            if prop.element < 0 || prop.element as usize >= flat.elements.len() {
                return;
            }
            let element = &flat.elements[prop.element as usize];
            let mut i = 0;
            while i < count && !reader.is_overflowed() {
                read_value(reader, element, flat, None);
                i += 1;
            }
        }
        PropKind::Table => {}
    }
}

const ERR_PROPS_PAST: &str = "an entity's properties run past their message";

/// An entity's changed properties.
fn read_props(reader: &mut BitReader, flat: &Flat, values: Option<&mut Vec<PropValue>>) -> Result<(), &'static str> {
    let mut prop: i32 = -1;
    let keep = values.is_some() && !flat.watch.is_empty();
    let mut values = values;
    while reader.read_bit() {
        prop = prop.wrapping_add(reader.read_var_bits() as i32).wrapping_add(1);
        if prop < 0 || prop as usize >= flat.props.len() {
            return Err("an entity changes a property its class doesn't have");
        }
        let p = prop as usize;
        let code = if keep { flat.watch[p] } else { -1 };
        if code >= 0 {
            let slot = &mut values.as_deref_mut().unwrap()[(code / 4) as usize];
            read_value(reader, &flat.props[p], flat, Some(&mut slot[(code % 4) as usize..]));
        } else {
            read_value(reader, &flat.props[p], flat, None);
        }
        if reader.is_overflowed() {
            return Err(ERR_PROPS_PAST);
        }
    }
    if reader.is_overflowed() { Err(ERR_PROPS_PAST) } else { Ok(()) }
}

fn find_table<'t>(tables: &'t [StringTable], name: &[u8]) -> Option<&'t StringTable> {
    tables.iter().find(|t| t.name == name)
}

/// The values every entity of a class starts from (its instancebaseline entry).
fn instance_baseline<'f>(string_tables: &[StringTable], class: i32, flat: &'f mut Flat) -> Result<&'f Vec<PropValue>, &'static str> {
    let table = find_table(string_tables, b"instancebaseline");
    let revision = table.map_or(0, |t| t.revision);
    if flat.baseline_revision == revision && !flat.baseline.is_empty() {
        return Ok(&flat.baseline);
    }
    flat.baseline_revision = revision;
    flat.baseline = vec![[0.0; 3]; flat.slots as usize];
    if let Some(table) = table {
        let name = class.to_string();
        if let Some(entry) = table.entries.iter().find(|e| e.text == name.as_bytes()) {
            if !entry.data.is_empty() {
                let mut reader = BitReader::new(&entry.data);
                let mut baseline = std::mem::take(&mut flat.baseline);
                let read = read_props(&mut reader, flat, Some(&mut baseline));
                flat.baseline = baseline;
                read?;
            }
        }
    }
    Ok(&flat.baseline)
}

impl NetworkState {
    pub fn new(watch: Option<Watch>, slots: i32, max_slots: i32) -> Self {
        Self {
            watch,
            slots: slots.max(0),
            max_slots: slots.max(max_slots).max(0),
            error: String::new(),
            server_info: None,
            tables: Vec::new(),
            table_by_name: HashMap::new(),
            classes: Vec::new(),
            flat: Vec::new(),
            class_bits: 0,
            string_tables: Vec::new(),
            entities: vec![Entity::default(); MAX_ENTITIES],
            baselines: [IntMap::default(), IntMap::default()],
            snapshots: 0,
            changed: Vec::new(),
            keep: false,
            server_tick: 0,
            state_tick: -1,
            pool: Vec::new(),
            kept: Vec::new(),
            versions: Vec::new(),
        }
    }

    fn fail(&mut self, why: impl Into<String>) -> bool {
        if self.error.is_empty() {
            self.error = why.into();
        }
        false
    }

    pub fn error(&self) -> &str {
        &self.error
    }
    pub fn server_info(&self) -> Option<&ServerInfo> {
        self.server_info.as_ref()
    }
    pub fn entities(&self) -> &[Entity] {
        &self.entities
    }
    pub fn snapshot_count(&self) -> u64 {
        self.snapshots
    }
    pub fn table(&self, name: &[u8]) -> Option<&StringTable> {
        find_table(&self.string_tables, name)
    }
    pub fn clear_changed(&mut self) {
        self.changed.clear();
    }

    /// The network tables frame.
    pub fn read_data_tables(&mut self, block: &[u8]) -> bool {
        let mut reader = BitReader::new(block);
        while reader.read_bit() {
            if !self.read_send_table(&mut reader) {
                return false;
            }
        }
        let classes = reader.read_bits(16) as i32;
        let mut i = 0;
        while i < classes && !reader.is_overflowed() {
            let id = reader.read_bits(16) as usize;
            let name = reader.read_string();
            let table = reader.read_string();
            if self.classes.len() <= id {
                self.classes.resize(id + 1, ServerClass::default());
            }
            self.classes[id] = ServerClass { name, table };
            i += 1;
        }
        if reader.is_overflowed() {
            return self.fail("the network tables are cut short");
        }
        self.flat = (0..self.classes.len()).map(|_| Flat { baseline_revision: u64::MAX, ..Default::default() }).collect();
        self.class_bits = log2(self.classes.len() as i32) + 1;
        true
    }

    fn read_send_table(&mut self, reader: &mut BitReader) -> bool {
        let _ = reader.read_bit();
        let name = reader.read_string();
        let count = reader.read_bits(10) as i32;
        let mut props = Vec::with_capacity(count as usize);
        let mut i = 0;
        while i < count && !reader.is_overflowed() {
            let kind_n = reader.read_bits(5);
            let Some(kind) = PropKind::from_u32(kind_n) else {
                return self.fail(format!("a network table has a property of a kind this doesn't read ({kind_n})"));
            };
            let mut prop = SendProp { kind, name: reader.read_string(), flags: 0, table: Vec::new(), elements: 0, low: 0.0, high: 0.0, bits: 0 };
            prop.flags = reader.read_bits(16);
            if prop.kind == PropKind::Table || prop.flags & PROP_EXCLUDE != 0 {
                prop.table = reader.read_string();
            } else if prop.kind == PropKind::Array {
                prop.elements = reader.read_bits(10) as i32;
            } else {
                prop.low = reader.read_float();
                prop.high = reader.read_float();
                prop.bits = reader.read_bits(7) as i32;
            }
            props.push(prop);
            i += 1;
        }
        if reader.is_overflowed() {
            return self.fail("a network table is cut short");
        }
        self.table_by_name.insert(name.clone(), self.tables.len());
        self.tables.push(SendTable { name, props });
        true
    }

    /// A class's properties in message order, made on first use; whether it could be.
    fn flatten(&mut self, class: i32) -> bool {
        if class < 0 || class as usize >= self.flat.len() {
            return false;
        }
        let c = class as usize;
        if self.flat[c].made {
            return true;
        }
        let tables = &self.tables;
        let by_name = &self.table_by_name;
        let find = |name: &[u8]| by_name.get(name).map(|&i| &tables[i]);
        let server_class = &self.classes[c];
        let Some(root) = find(&server_class.table) else {
            let why = format!("the class {} sends a table the demo doesn't describe ({})", text(&server_class.name), text(&server_class.table));
            return self.fail(why);
        };

        let mut excludes: HashSet<(&[u8], &[u8])> = HashSet::new();
        let mut whole = true;
        fn gather_excludes<'t>(table: &'t SendTable, depth: i32, find: &dyn Fn(&[u8]) -> Option<&'t SendTable>, excludes: &mut HashSet<(&'t [u8], &'t [u8])>, whole: &mut bool) {
            for prop in &table.props {
                if prop.flags & PROP_EXCLUDE != 0 {
                    excludes.insert((&prop.table, &prop.name));
                } else if prop.kind == PropKind::Table {
                    match find(&prop.table) {
                        Some(inner) if depth < MAX_TABLE_DEPTH => gather_excludes(inner, depth + 1, find, excludes, whole),
                        _ => {
                            *whole = false;
                            return;
                        }
                    }
                }
            }
        }
        gather_excludes(root, 0, &find, &mut excludes, &mut whole);

        struct Gather<'t, 'x> {
            find: &'x dyn Fn(&[u8]) -> Option<&'t SendTable>,
            excludes: &'x HashSet<(&'t [u8], &'t [u8])>,
            props: Vec<FlatProp>,
            elements: Vec<FlatProp>,
            whole: bool,
        }
        fn describe(table: &SendTable, from: &SendProp) -> FlatProp {
            FlatProp {
                table: table.name.clone(),
                name: from.name.clone(),
                kind: from.kind,
                flags: from.flags,
                bits: from.bits,
                low: from.low,
                high: from.high,
                elements: from.elements,
                element: -1,
            }
        }
        fn gather<'t>(g: &mut Gather<'t, '_>, table: &'t SendTable, own: &mut Vec<FlatProp>, depth: i32) {
            for (i, prop) in table.props.iter().enumerate() {
                if prop.flags & (PROP_EXCLUDE | PROP_INSIDE_ARRAY) != 0 || g.excludes.contains(&(&table.name[..], &prop.name[..])) {
                    continue;
                }
                if prop.kind == PropKind::Table {
                    let inner = match (g.find)(&prop.table) {
                        Some(inner) if depth < MAX_TABLE_DEPTH => inner,
                        _ => {
                            g.whole = false;
                            return;
                        }
                    };
                    if prop.flags & PROP_COLLAPSIBLE != 0 {
                        gather(g, inner, own, depth + 1);
                    } else {
                        let mut inner_props = Vec::new();
                        gather(g, inner, &mut inner_props, depth + 1);
                        g.props.append(&mut inner_props);
                    }
                    continue;
                }
                let mut to = describe(table, prop);
                if prop.kind == PropKind::Array {
                    if i == 0 || table.props[i - 1].kind >= PropKind::Array {
                        g.whole = false;
                        return;
                    }
                    to.element = g.elements.len() as i32;
                    g.elements.push(describe(table, &table.props[i - 1]));
                }
                own.push(to);
            }
        }
        let mut g = Gather { find: &find, excludes: &excludes, props: Vec::new(), elements: Vec::new(), whole };
        let mut own = Vec::new();
        gather(&mut g, root, &mut own, 0);
        if !g.whole {
            let why = format!("the network table {} can't be put together", text(&server_class.table));
            return self.fail(why);
        }
        let mut props = g.props;
        let elements = g.elements;
        props.append(&mut own);

        let mut front = 0;
        for i in 0..props.len() {
            if props[i].flags & PROP_CHANGES_OFTEN != 0 {
                if i != front {
                    props.swap(i, front);
                }
                front += 1;
            }
        }

        let mut slots = self.slots;
        let mut watch = Vec::new();
        if let Some(pfn) = self.watch {
            watch = pfn(server_class, &props);
            if watch.len() != props.len() {
                watch.clear();
            }
            for i in 0..watch.len() {
                let code = watch[i];
                let kind = props[i].kind;
                if code >= 0 && (code / 4 >= self.max_slots || code % 4 > 2 || kind == PropKind::String || kind == PropKind::Array) {
                    watch[i] = -1;
                } else if code >= 0 {
                    slots = slots.max(code / 4 + 1);
                }
            }
        }
        let flat = &mut self.flat[c];
        flat.props = props;
        flat.elements.extend(elements);
        flat.made = true;
        flat.slots = slots;
        flat.watch = watch;
        true
    }

    fn read_table_entries(&mut self, table_index: usize, reader: &mut BitReader, entries: i32) -> bool {
        let table = &mut self.string_tables[table_index];
        let index_bits = log2(table.max_entries);
        let mut history: Vec<Vec<u8>> = Vec::new();
        let mut last = -1i32;
        let mut failure: Option<String> = None;
        for _ in 0..entries {
            let mut index = last + 1;
            if !reader.read_bit() {
                index = reader.read_bits(index_bits) as i32;
            }
            last = index;
            if index < 0 || index >= table.max_entries.max(1) {
                failure = Some(format!("the string table {} has an entry past its end", text(&table.name)));
                break;
            }
            if table.entries.len() <= index as usize {
                table.entries.resize_with(index as usize + 1, StringEntry::default);
            }
            let fixed_data = table.fixed_data;
            let fixed_bits = table.fixed_bits;
            let entry = &mut table.entries[index as usize];
            if reader.read_bit() {
                if reader.read_bit() {
                    let from = reader.read_bits(5) as usize;
                    let copy = reader.read_bits(5) as usize;
                    if from >= history.len() {
                        failure = Some(format!("the string table {} can't be read", text(&table.name)));
                        break;
                    }
                    let mut t: Vec<u8> = history[from][..copy.min(history[from].len())].to_vec();
                    t.extend(reader.read_string());
                    entry.text = t;
                } else {
                    entry.text = reader.read_string();
                }
            }
            if reader.read_bit() {
                if fixed_data {
                    entry.data = vec![0u8; (fixed_bits as usize + 7) / 8];
                    let mut bit = 0;
                    while bit < fixed_bits {
                        entry.data[bit as usize / 8] = reader.read_bits(8.min(fixed_bits - bit)) as u8;
                        bit += 8;
                    }
                } else {
                    let n = reader.read_bits(14) as usize;
                    entry.data.resize(n, 0);
                    if reader.left() < n * 8 {
                        entry.data.clear();
                        failure = Some(format!("the string table {} is cut short", text(&table.name)));
                        break;
                    }
                    reader.read_bytes(&mut entry.data);
                }
            }
            if reader.is_overflowed() {
                failure = Some(format!("the string table {} is cut short", text(&table.name)));
                break;
            }
            if history.len() >= STRING_HISTORY {
                history.remove(0);
            }
            history.push(entry.text.clone());
        }
        if let Some(why) = failure {
            return self.fail(why);
        }
        table.revision += 1;
        true
    }

    fn read_create_string_table(&mut self, reader: &mut BitReader) -> bool {
        let mut table = StringTable { name: reader.read_string(), ..Default::default() };
        table.max_entries = reader.read_bits(16) as i32;
        let entries_n = reader.read_bits(log2(table.max_entries) + 1) as i32;
        let bits = reader.read_var_int() as usize;
        table.fixed_data = reader.read_bit();
        if table.fixed_data {
            let _ = reader.read_bits(12);
            table.fixed_bits = reader.read_bits(4) as i32;
        }
        let packed_flag = reader.read_bit();
        let mut entries = reader.read_block(bits);
        if reader.is_overflowed() {
            return self.fail(format!("the string table {} is cut short", text(&table.name)));
        }
        let name = table.name.clone();
        self.string_tables.push(table);
        let index = self.string_tables.len() - 1;
        if !packed_flag {
            return self.read_table_entries(index, &mut entries, entries_n);
        }
        let size = entries.read_bits(32) as usize;
        let mut packed = vec![0u8; entries.read_bits(32) as usize];
        if entries.left() < packed.len() * 8 || packed.len() < 4 {
            return self.fail(format!("the string table {} is cut short", text(&name)));
        }
        entries.read_bytes(&mut packed);
        let mut unpacked = Vec::new();
        let ok = if &packed[..4] == b"SNAP" {
            unpack_snappy(&packed[4..], &mut unpacked)
        } else if &packed[..4] == b"LZSS" {
            unpack_lzss(&packed, &mut unpacked)
        } else {
            false
        };
        if !ok || unpacked.len() != size {
            return self.fail(format!("the string table {} couldn't be unpacked", text(&name)));
        }
        let mut plain = BitReader::new(&unpacked);
        self.read_table_entries(index, &mut plain, entries_n)
    }

    fn read_update_string_table(&mut self, reader: &mut BitReader) -> bool {
        let table = reader.read_bits(5) as usize;
        let entries_n = if reader.read_bit() { reader.read_bits(16) as i32 } else { 1 };
        let n = reader.read_bits(20) as usize;
        let mut entries = reader.read_block(n);
        if reader.is_overflowed() {
            return self.fail("a string table's update is cut short");
        }
        if table >= self.string_tables.len() {
            return self.fail("an update for a string table that was never made");
        }
        self.read_table_entries(table, &mut entries, entries_n)
    }

    /// The string tables frame.
    pub fn read_string_tables(&mut self, block: &[u8]) -> bool {
        let mut reader = BitReader::new(block);
        let tables = reader.read_bits(8) as i32;
        let mut i = 0;
        while i < tables && !reader.is_overflowed() {
            let name = reader.read_string();
            let index = match self.string_tables.iter().position(|t| t.name == name) {
                Some(index) => index,
                None => {
                    self.string_tables.push(StringTable { name, ..Default::default() });
                    self.string_tables.len() - 1
                }
            };
            let table = &mut self.string_tables[index];
            let entries = reader.read_bits(16) as usize;
            if table.entries.len() < entries {
                table.entries.resize_with(entries, StringEntry::default);
            }
            let mut n = 0;
            while n < entries && !reader.is_overflowed() {
                let entry = &mut table.entries[n];
                entry.text = reader.read_string();
                entry.data.clear();
                if reader.read_bit() {
                    let size = reader.read_bits(16) as usize;
                    entry.data.resize(size, 0);
                    if reader.left() < size * 8 {
                        entry.data.clear();
                        return self.fail("the string tables are cut short");
                    }
                    reader.read_bytes(&mut entry.data);
                }
                n += 1;
            }
            if reader.read_bit() {
                let own = reader.read_bits(16) as usize;
                let mut n = 0;
                while n < own && !reader.is_overflowed() {
                    let _ = reader.read_string();
                    if reader.read_bit() {
                        let size = reader.read_bits(16) as usize;
                        reader.skip(size * 8);
                    }
                    n += 1;
                }
            }
            table.revision += 1;
            i += 1;
        }
        if reader.is_overflowed() { self.fail("the string tables are cut short") } else { true }
    }

    fn read_packet_entities(&mut self, reader: &mut BitReader) -> bool {
        let _ = reader.read_bits(ENTITY_BITS);
        let delta = reader.read_bit();
        let mut from_tick = -1i32;
        if delta {
            from_tick = reader.read_bits(32) as i32;
        }
        let baseline = reader.read_bits(1) as usize;
        let updated = reader.read_bits(ENTITY_BITS) as i32;
        let bits = reader.read_bits(20) as usize;
        let update_baseline = reader.read_bit();
        let mut data = reader.read_block(bits);
        if reader.is_overflowed() {
            return self.fail("an entity message is cut short");
        }
        if self.server_info.as_ref().is_some_and(|s| !s.source_tv) {
            self.keep = true;
        }
        if delta && self.keep && from_tick != self.state_tick && !self.restore_tick(from_tick) {
            return self.fail(format!("an entity message changes a snapshot from too long before (tick {from_tick})"));
        }
        let touched_from = self.changed.len();
        if !delta {
            for (n, entity) in self.entities.iter_mut().enumerate() {
                if entity.class >= 0 {
                    self.changed.push(n as i32);
                }
                entity.class = -1;
                entity.out_of_sight = false;
                entity.values.clear();
            }
        }
        let mut n_entity = -1i32;
        for _ in 0..updated {
            n_entity = n_entity.wrapping_add(1).wrapping_add(data.read_var_bits() as i32);
            if data.is_overflowed() || n_entity < 0 || n_entity as usize >= MAX_ENTITIES {
                return self.fail("an entity message names an entity past the last");
            }
            let e = n_entity as usize;
            self.changed.push(n_entity);
            if data.read_bit() {
                let deleted = data.read_bit();
                let entity = &mut self.entities[e];
                entity.out_of_sight = !deleted && entity.class >= 0;
                entity.class = -1;
                entity.values.clear();
                continue;
            }
            if data.read_bit() {
                let class = data.read_bits(self.class_bits) as i32;
                self.entities[e].serial = data.read_bits(SERIAL_BITS) as i32;
                if !self.flatten(class) {
                    return self.fail(format!("an entity of a class the demo doesn't describe ({class})"));
                }
                let c = class as usize;
                let entity = &mut self.entities[e];
                entity.class = class;
                entity.values.clear();
                let flat = &mut self.flat[c];
                if !flat.watch.is_empty() {
                    match self.baselines[baseline].get(&n_entity) {
                        Some(own) if own.class == class => entity.values.clone_from(&own.values),
                        _ => match instance_baseline(&self.string_tables, class, flat) {
                            Ok(start) => entity.values.clone_from(start),
                            Err(why) => {
                                if self.error.is_empty() {
                                    self.error = why.into();
                                }
                                return false;
                            }
                        },
                    }
                }
                if let Err(why) = read_props(&mut data, flat, Some(&mut entity.values)) {
                    return self.fail(why);
                }
                if update_baseline && !flat.watch.is_empty() {
                    self.baselines[1 - baseline].insert(n_entity, Baseline { class, values: entity.values.clone() });
                }
                continue;
            }
            let class = self.entities[e].class;
            if !self.flatten(class) {
                return self.fail(format!("an entity message changes an entity that isn't there ({n_entity})"));
            }
            let flat = &self.flat[class as usize];
            if let Err(why) = read_props(&mut data, flat, Some(&mut self.entities[e].values)) {
                return self.fail(why);
            }
        }
        if delta {
            while data.read_bit() {
                let gone = data.read_bits(ENTITY_BITS) as usize;
                let entity = &mut self.entities[gone];
                entity.class = -1;
                entity.out_of_sight = false;
                entity.values.clear();
                self.changed.push(gone as i32);
            }
        }
        if data.is_overflowed() {
            return self.fail("an entity message is cut short");
        }
        if self.keep {
            self.remember(touched_from);
        }
        self.state_tick = self.server_tick;
        self.snapshots += 1;
        true
    }

    fn restore_tick(&mut self, tick: i32) -> bool {
        let Some(found) = self.kept.iter().position(|k| k.tick == tick) else {
            return false;
        };
        if self.versions.len() != self.entities.len() {
            return false;
        }
        for n in 0..self.entities.len() {
            let version = self.kept[found].versions[n];
            if version == self.versions[n] {
                continue;
            }
            if version == NO_VERSION {
                self.entities[n].class = -1;
                self.entities[n].values.clear();
            } else {
                self.entities[n].clone_from(&self.pool[version as usize]);
            }
            self.versions[n] = version;
            self.changed.push(n as i32);
        }
        self.state_tick = tick;
        true
    }

    fn remember(&mut self, touched_from: usize) {
        if self.versions.len() != self.entities.len() {
            self.versions = vec![NO_VERSION; self.entities.len()];
        }
        for i in touched_from..self.changed.len() {
            let n = self.changed[i] as usize;
            if self.entities[n].class < 0 {
                self.versions[n] = NO_VERSION;
            } else {
                self.versions[n] = self.pool.len() as u32;
                self.pool.push(self.entities[n].clone());
            }
        }
        let tick = self.server_tick;
        self.kept.retain(|k| k.tick != tick);
        if self.kept.len() >= KEPT_SNAPSHOTS {
            self.kept.remove(0);
        }
        self.kept.push(Kept { tick, versions: self.versions.clone() });
        if self.pool.len() > POOL_COMPACT_AT {
            self.compact_pool();
        }
    }

    fn compact_pool(&mut self) {
        let mut remap = vec![NO_VERSION; self.pool.len()];
        let mut pool = Vec::new();
        let mut old = std::mem::take(&mut self.pool);
        let mut keep = |version: &mut u32| {
            if *version == NO_VERSION {
                return;
            }
            let v = *version as usize;
            if remap[v] == NO_VERSION {
                remap[v] = pool.len() as u32;
                pool.push(std::mem::take(&mut old[v]));
            }
            *version = remap[v];
        };
        for kept in &mut self.kept {
            for version in &mut kept.versions {
                keep(version);
            }
        }
        for version in &mut self.versions {
            keep(version);
        }
        self.pool = pool;
    }

    fn read_message(&mut self, kind: u32, reader: &mut BitReader) -> bool {
        match kind {
            0 => true,
            1 => {
                let _ = reader.read_string();
                true
            }
            4 | 7 => {
                let _ = reader.read_string();
                true
            }
            2 => {
                reader.skip(32);
                let _ = reader.read_string();
                reader.skip(1);
                true
            }
            3 => {
                self.server_tick = reader.read_bits(32) as i32;
                reader.skip(32);
                true
            }
            5 => {
                let count = reader.read_bits(8);
                let mut i = 0;
                while i < count && !reader.is_overflowed() {
                    let _ = reader.read_string();
                    let _ = reader.read_string();
                    i += 1;
                }
                true
            }
            6 => {
                reader.skip(40);
                true
            }
            8 => {
                let mut info = ServerInfo { protocol: reader.read_bits(16) as i32, ..Default::default() };
                if info.protocol != NETWORK_PROTOCOL {
                    return self.fail(format!("network protocol {}'s messages aren't read (only protocol {NETWORK_PROTOCOL}'s)", info.protocol));
                }
                reader.skip(32);
                info.source_tv = reader.read_bit();
                reader.skip(1 + 32 + 16);
                for b in info.map_hash.iter_mut() {
                    *b = reader.read_bits(8) as u8;
                }
                info.player_slot = reader.read_bits(8) as i32;
                info.max_clients = reader.read_bits(8) as i32;
                info.tick_interval = reader.read_float();
                reader.skip(8);
                info.game_dir = reader.read_string();
                info.map = reader.read_string();
                info.sky = reader.read_string();
                info.host = reader.read_string();
                reader.skip(1);
                self.server_info = Some(info);
                true
            }
            9 => {
                reader.skip(1);
                let n = reader.read_bits(16) as usize;
                reader.skip(n);
                true
            }
            10 => {
                let classes = reader.read_bits(16) as i32;
                if !reader.read_bit() {
                    let mut i = 0;
                    while i < classes && !reader.is_overflowed() {
                        reader.skip(log2(classes) as usize + 1);
                        let _ = reader.read_string();
                        let _ = reader.read_string();
                        i += 1;
                    }
                }
                true
            }
            11 => {
                reader.skip(1);
                true
            }
            12 => self.read_create_string_table(reader),
            13 => self.read_update_string_table(reader),
            14 => {
                let _ = reader.read_string();
                let quality = reader.read_bits(8);
                if quality == 255 {
                    let _ = reader.read_bits(16);
                }
                true
            }
            15 => {
                let _ = reader.read_bits(8);
                let _ = reader.read_bits(8);
                let n = reader.read_bits(16) as usize;
                let _ = reader.read_block(n);
                true
            }
            17 => {
                let reliable = reader.read_bit();
                let bits = if reliable {
                    reader.read_bits(8)
                } else {
                    let _ = reader.read_bits(8);
                    reader.read_bits(16)
                };
                let _ = reader.read_block(bits as usize);
                true
            }
            18 => {
                reader.skip(ENTITY_BITS as usize);
                true
            }
            19 => {
                reader.skip(1 + 3 * 16);
                true
            }
            20 => {
                reader.skip(3 * 16);
                true
            }
            21 => {
                let there = [reader.read_bit(), reader.read_bit(), reader.read_bit()];
                for t in there {
                    if t {
                        let _ = reader.read_coord();
                    }
                }
                reader.skip(9);
                if reader.read_bit() {
                    reader.skip(ENTITY_BITS as usize + 13);
                }
                reader.skip(1);
                true
            }
            23 => {
                let _ = reader.read_bits(8);
                let n = reader.read_bits(11) as usize;
                let _ = reader.read_block(n);
                true
            }
            24 => {
                let _ = reader.read_bits(ENTITY_BITS);
                let _ = reader.read_bits(9);
                let n = reader.read_bits(11) as usize;
                let _ = reader.read_block(n);
                true
            }
            25 => {
                let n = reader.read_bits(11) as usize;
                let _ = reader.read_block(n);
                true
            }
            26 => self.read_packet_entities(reader),
            27 => {
                let _ = reader.read_bits(8);
                let n = reader.read_var_int() as usize;
                let _ = reader.read_block(n);
                true
            }
            28 => {
                reader.skip(14);
                true
            }
            29 => {
                let _ = reader.read_bits(16);
                let n = reader.read_bits(16) as usize;
                if reader.left() < n * 8 {
                    return self.fail("a menu is cut short");
                }
                reader.skip(n * 8);
                true
            }
            30 => {
                let _ = reader.read_bits(9);
                let n = reader.read_bits(20) as usize;
                let _ = reader.read_block(n);
                true
            }
            31 => {
                reader.skip(32);
                let _ = reader.read_string();
                true
            }
            32 => {
                let n = reader.read_bits(32) as usize;
                reader.skip(n * 8);
                true
            }
            33 => {
                reader.skip(1 + 32);
                true
            }
            _ => self.fail(format!("a message of an unknown kind ({kind})")),
        }
    }

    /// A packet: messages one after another to its end.
    pub fn read_packet(&mut self, block: &[u8]) -> bool {
        let mut reader = BitReader::new(block);
        while reader.left() >= MESSAGE_KIND_BITS {
            let kind = reader.read_bits(MESSAGE_KIND_BITS as i32);
            if !self.read_message(kind, &mut reader) {
                return false;
            }
            if reader.is_overflowed() {
                return self.fail(format!("a message (kind {kind}) runs past its packet"));
            }
        }
        true
    }
}
