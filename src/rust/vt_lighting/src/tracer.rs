// SPDX-License-Identifier: GPL-3.0-or-later
//! The faces that stop light, as a bounding volume hierarchy for rays: `Lighting.cpp`'s CTracer,
//! built the same way (long triangles halved, a binned surface area split) so both find the
//! same hits.

use crate::math::Point;

/// A triangle for tracing: a corner, two edges, the face it belongs to and its corners' luxels.
/// Laid out as the C++ TraceTriangle_t.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Triangle {
    pub v0: [f32; 3],
    pub e1: [f32; 3],
    pub e2: [f32; 3],
    pub face: u32,
    pub luxels: [[f32; 2]; 3],
}

#[derive(Clone, Copy, Default)]
struct Node {
    mins: [f32; 3],
    first: u32, // the left child (the right follows it), or the first triangle
    maxs: [f32; 3],
    count: u16, // triangles in a leaf; 0 for a branch
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Hit {
    pub triangle: u32,
    pub distance: f32,
    pub u: f32, // barycentric weights of the second and third corners
    pub v: f32,
    pub front: bool, // the ray met the side the face's normal points out of
}

#[derive(Clone, Copy)]
pub struct Ray {
    origin: [f32; 3],
    dir: [f32; 3],
    inv_dir: [f32; 3],
    pub max: f32,
}

pub fn make_ray(origin: Point, dir: Point, max: f64) -> Ray {
    let mut ray = Ray { origin: [0.0; 3], dir: [0.0; 3], inv_dir: [0.0; 3], max: max as f32 };
    for i in 0..3 {
        ray.origin[i] = origin[i] as f32;
        ray.dir[i] = dir[i] as f32;
        // Huge rather than infinite along an axis it doesn't move on, so slab tests stay finite.
        ray.inv_dir[i] = if ray.dir[i].abs() > 1.0e-20 { 1.0 / ray.dir[i] } else { 1.0e30f32.copysign(ray.dir[i]) };
    }
    ray
}

pub const NO_HINT: u32 = u32::MAX;

#[derive(Default)]
pub struct Tracer {
    triangles: Vec<Triangle>,
    nodes: Vec<Node>,
}

#[derive(Clone, Copy)]
struct Bin {
    lo: [f32; 3],
    hi: [f32; 3],
    count: u32,
}

impl Default for Bin {
    fn default() -> Self {
        Self { lo: [f32::MAX; 3], hi: [-f32::MAX; 3], count: 0 }
    }
}

/// libstdc++'s std::partition (from both ends, swapping), so the tree is the C++ one's.
fn partition(order: &mut [u32], pred: impl Fn(u32) -> bool) -> usize {
    let mut first = 0usize;
    let mut last = order.len();
    loop {
        loop {
            if first == last {
                return first;
            }
            if pred(order[first]) {
                first += 1;
            } else {
                break;
            }
        }
        last -= 1;
        loop {
            if first == last {
                return first;
            }
            if !pred(order[last]) {
                last -= 1;
            } else {
                break;
            }
        }
        order.swap(first, last);
        first += 1;
    }
}

fn area(lo: [f32; 3], hi: [f32; 3]) -> f32 {
    let x = (hi[0] - lo[0]).max(0.0);
    let y = (hi[1] - lo[1]).max(0.0);
    let z = (hi[2] - lo[2]).max(0.0);
    x * y + y * z + z * x
}

impl Tracer {
    pub fn triangle(&self, n: u32) -> &Triangle {
        &self.triangles[n as usize]
    }

    pub fn build(triangles: Vec<Triangle>) -> Self {
        // Long triangles (a map's big floors and walls) overlap every box near them, so no split
        // separates them: halved along their longest edge until none is longer than this.
        const LONGEST: f32 = 256.0;
        let mut pending = triangles;
        let mut out: Vec<Triangle> = Vec::with_capacity(pending.len());
        while let Some(t) = pending.pop() {
            let mut p = [t.v0, t.v0, t.v0];
            for k in 0..3 {
                p[1][k] += t.e1[k];
                p[2][k] += t.e2[k];
            }
            let len = |a: usize, b: usize| {
                let x = p[b][0] - p[a][0];
                let y = p[b][1] - p[a][1];
                let z = p[b][2] - p[a][2];
                x * x + y * y + z * z
            };
            let edges = [len(0, 1), len(1, 2), len(2, 0)];
            // The first of the longest, as std::max_element.
            let mut e = 0;
            for i in 1..3 {
                if edges[i] > edges[e] {
                    e = i;
                }
            }
            if edges[e] <= LONGEST * LONGEST || out.len() + pending.len() > 64usize << 20 {
                out.push(t);
                continue;
            }
            let (a, b, c) = (e, (e + 1) % 3, (e + 2) % 3);
            let mut m = [0.0f32; 3];
            for k in 0..3 {
                m[k] = (p[a][k] + p[b][k]) * 0.5;
            }
            let luxel = [(t.luxels[a][0] + t.luxels[b][0]) * 0.5, (t.luxels[a][1] + t.luxels[b][1]) * 0.5];
            let make = |q0: [f32; 3], l0: [f32; 2], q1: [f32; 3], l1: [f32; 2], q2: [f32; 3], l2: [f32; 2]| {
                let mut half = Triangle { v0: q0, face: t.face, luxels: [l0, l1, l2], ..Default::default() };
                for k in 0..3 {
                    half.e1[k] = q1[k] - q0[k];
                    half.e2[k] = q2[k] - q0[k];
                }
                half
            };
            pending.push(make(p[a], t.luxels[a], m, luxel, p[c], t.luxels[c]));
            pending.push(make(m, luxel, p[b], t.luxels[b], p[c], t.luxels[c]));
        }
        let mut tracer = Tracer { triangles: out, nodes: Vec::new() };
        if tracer.triangles.is_empty() {
            return tracer;
        }
        let count = tracer.triangles.len();
        let mut centres = vec![[0.0f32; 3]; count];
        let mut mins = vec![[0.0f32; 3]; count];
        let mut maxs = vec![[0.0f32; 3]; count];
        for (i, t) in tracer.triangles.iter().enumerate() {
            for k in 0..3 {
                let a = t.v0[k];
                let b = a + t.e1[k];
                let c = a + t.e2[k];
                mins[i][k] = a.min(b).min(c);
                maxs[i][k] = a.max(b).max(c);
                centres[i][k] = (a + b + c) / 3.0;
            }
        }
        let mut order: Vec<u32> = (0..count as u32).collect();
        let nodes = &mut tracer.nodes;
        nodes.reserve(count * 2 / 3 + 1);
        nodes.push(Node::default());
        let mut stack: Vec<(u32, u32, u32)> = vec![(0, 0, count as u32)];
        const BINS: usize = 12;
        const LEAF: u32 = 4;
        const BIG: f32 = f32::MAX;
        while let Some((node_index, begin, end)) = stack.pop() {
            let mut lo = [BIG; 3];
            let mut hi = [-BIG; 3];
            let mut centre_lo = [BIG; 3];
            let mut centre_hi = [-BIG; 3];
            for &n in &order[begin as usize..end as usize] {
                let n = n as usize;
                for k in 0..3 {
                    lo[k] = lo[k].min(mins[n][k]);
                    hi[k] = hi[k].max(maxs[n][k]);
                    centre_lo[k] = centre_lo[k].min(centres[n][k]);
                    centre_hi[k] = centre_hi[k].max(centres[n][k]);
                }
            }
            nodes[node_index as usize].mins = lo;
            nodes[node_index as usize].maxs = hi;
            let here = end - begin;
            let mut axis = 0usize;
            for k in 1..3 {
                if centre_hi[k] - centre_lo[k] > centre_hi[axis] - centre_lo[axis] {
                    axis = k;
                }
            }
            let extent = centre_hi[axis] - centre_lo[axis];
            let mut mid = begin;
            if here > LEAF && extent > 0.0 {
                let bin_of = |n: u32| -> usize {
                    let b = ((centres[n as usize][axis] - centre_lo[axis]) / extent * BINS as f32) as i32;
                    b.clamp(0, BINS as i32 - 1) as usize
                };
                let mut bins = [Bin::default(); BINS];
                for &n in &order[begin as usize..end as usize] {
                    let bin = &mut bins[bin_of(n)];
                    bin.count += 1;
                    for k in 0..3 {
                        bin.lo[k] = bin.lo[k].min(mins[n as usize][k]);
                        bin.hi[k] = bin.hi[k].max(maxs[n as usize][k]);
                    }
                }
                // The cost of each split: the triangles on each side times their box's area.
                let mut costs = [0.0f32; BINS - 1];
                let mut left = Bin::default();
                for b in 0..BINS - 1 {
                    left.count += bins[b].count;
                    for k in 0..3 {
                        left.lo[k] = left.lo[k].min(bins[b].lo[k]);
                        left.hi[k] = left.hi[k].max(bins[b].hi[k]);
                    }
                    costs[b] = if left.count > 0 { area(left.lo, left.hi) * left.count as f32 } else { 0.0 };
                }
                let mut right = Bin::default();
                for b in (1..BINS).rev() {
                    right.count += bins[b].count;
                    for k in 0..3 {
                        right.lo[k] = right.lo[k].min(bins[b].lo[k]);
                        right.hi[k] = right.hi[k].max(bins[b].hi[k]);
                    }
                    costs[b - 1] += if right.count > 0 { area(right.lo, right.hi) * right.count as f32 } else { 0.0 };
                }
                let mut best = 0usize;
                for b in 1..BINS - 1 {
                    if costs[b] < costs[best] {
                        best = b;
                    }
                }
                let split = partition(&mut order[begin as usize..end as usize], |n| bin_of(n) <= best);
                mid = begin + split as u32;
                if mid == begin || mid == end {
                    mid = begin + here / 2;
                    let slice = &mut order[begin as usize..end as usize];
                    slice.select_nth_unstable_by((here / 2) as usize, |&a, &b| centres[a as usize][axis].total_cmp(&centres[b as usize][axis]));
                }
            }
            if here > LEAF && extent <= 0.0 && here > 1024 {
                // Very many with one centre: halved as they come, to keep leaves small.
                mid = begin + here / 2;
            } else if here <= LEAF || extent <= 0.0 {
                nodes[node_index as usize].first = begin;
                nodes[node_index as usize].count = here as u16;
                continue;
            }
            let left = nodes.len() as u32;
            nodes[node_index as usize].first = left;
            nodes[node_index as usize].count = 0;
            nodes.push(Node::default());
            nodes.push(Node::default());
            stack.push((left, begin, mid));
            stack.push((left + 1, mid, end));
        }
        // Leaves point into the triangles in the order the build left them.
        tracer.triangles = order.iter().map(|&n| tracer.triangles[n as usize]).collect();
        tracer
    }

    /// The slab test: where the ray enters the node's box within `max`.
    #[inline]
    fn enters_box(node: &Node, ray: &Ray, max: f32) -> Option<f32> {
        let mut near = 0.0f32;
        let mut far = max;
        for k in 0..3 {
            let t0 = (node.mins[k] - ray.origin[k]) * ray.inv_dir[k];
            let t1 = (node.maxs[k] - ray.origin[k]) * ray.inv_dir[k];
            near = near.max(t0.min(t1));
            far = far.min(t0.max(t1));
        }
        if near > far { None } else { Some(near) }
    }

    /// Either side of the triangle counts.
    #[inline]
    fn hits_triangle(t: &Triangle, ray: &Ray, max: f32) -> Option<Hit> {
        #[inline]
        fn cross(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
            [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
        }
        #[inline]
        fn dot(a: [f32; 3], b: [f32; 3]) -> f32 {
            a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
        }
        let p = cross(ray.dir, t.e2);
        let det = dot(t.e1, p);
        if det.abs() < 1.0e-12 {
            return None;
        }
        let inv = 1.0 / det;
        let s = [ray.origin[0] - t.v0[0], ray.origin[1] - t.v0[1], ray.origin[2] - t.v0[2]];
        // A little past the edges: a ray down the seam between two triangles would otherwise
        // slip through both now and then, by float rounding.
        const EDGE: f32 = 1.0e-4;
        let u = dot(s, p) * inv;
        if !(-EDGE..=1.0 + EDGE).contains(&u) {
            return None;
        }
        let q = cross(s, t.e1);
        let v = dot(ray.dir, q) * inv;
        if v < -EDGE || u + v > 1.0 + EDGE {
            return None;
        }
        let d = dot(t.e2, q) * inv;
        if d <= 0.0 || d >= max {
            return None;
        }
        // The mesh winds faces clockwise seen from outside: a ray meeting the front has a
        // negative determinant.
        Some(Hit { triangle: 0, distance: d, u, v, front: det < 0.0 })
    }

    /// Whether anything is in the way within the ray's length. `hint`: a triangle to try first,
    /// and gets the one that blocked.
    pub fn is_blocked(&self, ray: &Ray, hint: Option<&mut u32>) -> bool {
        let mut hint = hint;
        if let Some(h) = hint.as_deref()
            && (*h as usize) < self.triangles.len()
            && Self::hits_triangle(&self.triangles[*h as usize], ray, ray.max).is_some()
        {
            return true;
        }
        if self.nodes.is_empty() || Self::enters_box(&self.nodes[0], ray, ray.max).is_none() {
            return false;
        }
        let mut stack = [0u32; 128];
        let mut top = 0usize;
        let mut node_index = 0u32;
        loop {
            let node = &self.nodes[node_index as usize];
            if node.count > 0 {
                for i in 0..node.count as u32 {
                    if Self::hits_triangle(&self.triangles[(node.first + i) as usize], ray, ray.max).is_some() {
                        if let Some(h) = hint.as_deref_mut() {
                            *h = node.first + i;
                        }
                        return true;
                    }
                }
            } else {
                let left = Self::enters_box(&self.nodes[node.first as usize], ray, ray.max);
                let right = Self::enters_box(&self.nodes[node.first as usize + 1], ray, ray.max);
                match (left, right) {
                    (Some(l), Some(r)) => {
                        let left_first = l <= r;
                        if top == stack.len() {
                            return false;
                        }
                        stack[top] = if left_first { node.first + 1 } else { node.first };
                        top += 1;
                        node_index = if left_first { node.first } else { node.first + 1 };
                        continue;
                    }
                    (Some(_), None) => {
                        node_index = node.first;
                        continue;
                    }
                    (None, Some(_)) => {
                        node_index = node.first + 1;
                        continue;
                    }
                    (None, None) => {}
                }
            }
            if top == 0 {
                return false;
            }
            top -= 1;
            node_index = stack[top];
        }
    }

    /// The nearest triangle along the ray, if any.
    pub fn nearest(&self, ray: &Ray) -> Option<Hit> {
        if self.nodes.is_empty() || Self::enters_box(&self.nodes[0], ray, ray.max).is_none() {
            return None;
        }
        let mut stack = [(0u32, 0.0f32); 128];
        let mut top = 0usize;
        let mut node_index = 0u32;
        let mut best: Option<Hit> = None;
        let mut max = ray.max;
        loop {
            let node = &self.nodes[node_index as usize];
            let mut descended = false;
            if node.count > 0 {
                for i in 0..node.count as u32 {
                    if let Some(mut hit) = Self::hits_triangle(&self.triangles[(node.first + i) as usize], ray, max) {
                        hit.triangle = node.first + i;
                        max = hit.distance;
                        best = Some(hit);
                    }
                }
            } else {
                let left = Self::enters_box(&self.nodes[node.first as usize], ray, max);
                let right = Self::enters_box(&self.nodes[node.first as usize + 1], ray, max);
                match (left, right) {
                    (Some(l), Some(r)) if top < stack.len() => {
                        let left_first = l <= r;
                        stack[top] = if left_first { (node.first + 1, r) } else { (node.first, l) };
                        top += 1;
                        node_index = if left_first { node.first } else { node.first + 1 };
                        descended = true;
                    }
                    (Some(_), _) => {
                        node_index = node.first;
                        descended = true;
                    }
                    (None, Some(_)) => {
                        node_index = node.first + 1;
                        descended = true;
                    }
                    (None, None) => {}
                }
            }
            if descended {
                continue;
            }
            while top > 0 && stack[top - 1].1 > max {
                top -= 1;
            }
            if top == 0 {
                break;
            }
            top -= 1;
            node_index = stack[top].0;
        }
        best
    }
}
