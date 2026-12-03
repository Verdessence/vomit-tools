// SPDX-License-Identifier: GPL-3.0-or-later
//! Points, boxes and the small helpers the bake shares, as `map/Geometry.h` and `Lighting.cpp`
//! have them.

pub type Point = [f64; 3];
pub type Rgb = [f32; 3];

#[inline]
pub fn add(a: Point, b: Point) -> Point {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}

#[inline]
pub fn sub(a: Point, b: Point) -> Point {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}

#[inline]
pub fn scale(a: Point, s: f64) -> Point {
    [a[0] * s, a[1] * s, a[2] * s]
}

#[inline]
pub fn dot(a: Point, b: Point) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

#[inline]
pub fn cross(a: Point, b: Point) -> Point {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}

#[inline]
pub fn length(a: Point) -> f64 {
    dot(a, a).sqrt()
}

/// `a` scaled to length 1; `a` itself when it has no length.
#[inline]
pub fn normalized(a: Point) -> Point {
    let l = length(a);
    if l > 0.0 { scale(a, 1.0 / l) } else { a }
}

#[inline]
pub fn to_point(v: [f32; 3]) -> Point {
    [v[0] as f64, v[1] as f64, v[2] as f64]
}

#[inline]
pub fn brightest(v: Rgb) -> f32 {
    v[0].max(v[1]).max(v[2])
}

/// An axis-aligned box; empty while its least x is past its most.
#[derive(Clone, Copy, Debug)]
pub struct Bounds {
    pub mins: Point,
    pub maxs: Point,
}

impl Default for Bounds {
    fn default() -> Self {
        Self { mins: [f64::INFINITY; 3], maxs: [f64::NEG_INFINITY; 3] }
    }
}

impl Bounds {
    pub fn add(&mut self, p: Point) {
        for k in 0..3 {
            self.mins[k] = self.mins[k].min(p[k]);
            self.maxs[k] = self.maxs[k].max(p[k]);
        }
    }

    pub fn is_empty(&self) -> bool {
        self.mins[0] > self.maxs[0]
    }

    /// The gap from a point to the box, squared (0 inside).
    pub fn gap_squared(&self, p: Point) -> f64 {
        let mut out = 0.0;
        for k in 0..3 {
            let gap = (self.mins[k] - p[k]).max(0.0).max(p[k] - self.maxs[k]);
            out += gap * gap;
        }
        out
    }
}

/// A small hash, so each luxel turns the same set of directions by its own angle and a bake
/// comes out the same every time.
#[inline]
pub fn hash(mut n: u32) -> u32 {
    n ^= n >> 16;
    n = n.wrapping_mul(0x7feb352d);
    n ^= n >> 15;
    n = n.wrapping_mul(0x846ca68b);
    n ^= n >> 16;
    n
}

/// Directions spread evenly over a hemisphere around +z, more of them toward the top as the
/// cosine law weights them.
pub fn cosine_directions(count: i32) -> Vec<Point> {
    let golden = std::f64::consts::PI * (3.0 - 5.0f64.sqrt());
    (0..count)
        .map(|i| {
            let r = ((i as f64 + 0.5) / count as f64).sqrt();
            let angle = golden * i as f64;
            [r * angle.cos(), r * angle.sin(), (1.0 - r * r).max(0.0).sqrt()]
        })
        .collect()
}

/// Two axes across a normal.
pub fn basis(normal: Point) -> (Point, Point) {
    let up = if normal[2].abs() < 0.9 { [0.0, 0.0, 1.0] } else { [1.0, 0.0, 0.0] };
    let tangent = normalized(cross(up, normal));
    let bitangent = cross(normal, tangent);
    (tangent, bitangent)
}

/// One of the hemisphere's directions around a normal, turned by an angle.
#[inline]
pub fn around_normal(local: Point, normal: Point, tangent: Point, bitangent: Point, cos: f64, sin: f64) -> Point {
    let x = local[0] * cos - local[1] * sin;
    let y = local[0] * sin + local[1] * cos;
    normalized(add(add(scale(tangent, x), scale(bitangent, y)), scale(normal, local[2])))
}

/// A luxel's turn, from its seed.
#[inline]
pub fn turn_of(seed: u32) -> f64 {
    hash(seed) as f64 / 4294967296.0 * 2.0 * std::f64::consts::PI
}
