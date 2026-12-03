// SPDX-License-Identifier: GPL-3.0-or-later
//! A whole bake of the lighting preview, as `Lighting.cpp`'s BakeLighting does one with no bake
//! before it: the tracer, each face's luxels, the lights reaching them, buried luxels, direct
//! light with its shadows' edges smoothed, the sky's ambient and the bounces (converging as
//! vrad does). The C++ reads the map into faces, lights and solids, places the atlas, and makes
//! the result of the light this hands back.

use std::collections::{BTreeMap, HashMap};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Instant;

use crate::math::*;
use crate::parallel::{Shared, parallel_for};
use crate::tracer::{NO_HINT, Ray, Tracer, Triangle, make_ray};

// As Lighting.cpp's.
const LIGHT_THRESHOLD: f64 = 0.02;
const RAY_OFFSET: f64 = 0.5;
const RAY_LENGTH: f64 = 65536.0;
const MIN_DISTANCE: f64 = 1.0;
const SUN_SPREAD_SAMPLES: usize = 8;
const SKY_BLUR: i32 = 1;
const BOUNCE_BLUR: i32 = 1;

pub const LIGHT_POINT: u32 = 0;
pub const LIGHT_SPOT: u32 = 1;
pub const LIGHT_SUN: u32 = 2;
pub const LIGHT_SKY_AMBIENT: u32 = 3;
pub const LIGHT_SURFACE: u32 = 4;

/// A light as vrad works with it (the C++ Light_t).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Light {
    pub kind: u32,
    pub face: u32, // a surface light's face, which it doesn't light
    pub origin: Point,
    pub direction: Point, // the way the light travels
    pub constant: f64,
    pub linear: f64,
    pub quadratic: f64,
    pub cap_distance: f64,
    pub fade_start: f64,
    pub fade_end: f64,
    pub inner_cos: f64,
    pub outer_cos: f64,
    pub exponent: f64,
    pub sun_spread: f64,
    pub reach: f64,
    pub intensity: [f32; 3],
    pub named: u8,
}

/// A face to light: where it is in the atlas, what it is, and its triangles' corners (three
/// apiece, from `first_corner`).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct FaceIn {
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
    pub min_u: f32,
    pub min_v: f32,
    pub reflectivity: [f32; 3],
    pub bounds_min: Point,
    pub bounds_max: Point,
    pub plane_normal: Point,
    pub plane_distance: f64,
    pub first_corner: u32,
    pub corner_count: u32,
    pub lit: u8,
    pub sky: u8,
    pub has_plane: u8,
}

/// A triangle's corner of a face: as the mesh has it.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct CornerIn {
    pub position: [f32; 3],
    pub normal: [f32; 3],
    pub luxel: [f32; 2],
}

/// A solid that blocks light, for buried luxels: its planes from `first_plane`.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct VolumeIn {
    pub bounds_min: Point,
    pub bounds_max: Point,
    pub first_plane: u32,
    pub plane_count: u32,
}

/// A point on a solid's face, and its normal (out).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct PlaneIn {
    pub point: Point,
    pub normal: Point,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct OptionsIn {
    pub bounces: i32,
    pub sky_samples: i32,
    pub sky_spacing: i32,
    pub bounce_samples: i32,
    pub bounce_spacing: i32,
    pub step: i32,
    pub width: i32,
    pub height: i32,
    pub radius: f64,
    pub centre: Point,
    pub converge: u8,
    pub smooth_shadows: u8,
}

#[derive(Clone, Copy, Default)]
pub struct Sample {
    pub position: Point,
    pub normal: Point,
    pub buried: bool,
    pub sky_possible: bool,
}

pub struct Face {
    pub input: FaceIn,
    pub bounds: Bounds,
    pub samples: Vec<Sample>,
    pub lights: Vec<u32>,
    pub axis_u: Point,
    pub axis_v: Point,
}

impl Face {
    fn lit(&self) -> bool {
        self.input.lit != 0
    }
}

/// Told now and then how far along (0-100) and at what; and asked whether to stop.
pub struct Hooks<'a> {
    pub progress: &'a (dyn Fn(i32, &str) + Sync),
    pub cancel: Option<&'a AtomicBool>,
    pub partial: &'a (dyn Fn(&[Rgb]) + Sync),
    pub wants_partial: bool,
}

pub struct Bake {
    pub options: OptionsIn,
    pub lights: Vec<Light>,
    pub faces: Vec<Face>,
    pub tracer: Tracer,
    sky_tracer: Tracer,
    sky_bounds: Bounds,
    cancel: *const AtomicBool,
    pub total: Vec<Rgb>, // direct and bounced, once baked: what the extras gather from
}

// The cancel flag is the C++ caller's atomic, alive for the bake's length.
unsafe impl Send for Bake {}
unsafe impl Sync for Bake {}

/// What a whole bake gives back.
pub struct Baked {
    pub direct: Vec<Rgb>,
    pub bounced: Vec<Rgb>,
    pub stages: Vec<(String, f64)>,
}

/// How much of a light reaches a distance, fade included (LightFalloff).
pub fn light_falloff(light: &Light, distance: f64) -> f64 {
    let fades = light.fade_end > light.fade_start;
    if fades && distance > light.fade_end {
        return 0.0;
    }
    let d = distance.max(MIN_DISTANCE);
    let e = d.min(light.cap_distance);
    let divisor = light.constant + light.linear * e + light.quadratic * e * e;
    let mut falloff = if divisor > 0.0 { 1.0 / divisor } else { 0.0 };
    if fades {
        let mut t = ((d - light.fade_start) / (light.fade_end - light.fade_start)).clamp(0.0, 1.0);
        t = 1.0 - t;
        falloff *= t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    }
    falloff
}

/// A point and spot light's share for a point facing normal, before shadows (PointLightAt).
pub fn point_light_at(light: &Light, point: Point, normal: Point) -> Rgb {
    let delta = sub(light.origin, point);
    let distance = length(delta);
    if distance < 1.0e-9 {
        return [0.0; 3];
    }
    let to_light = scale(delta, 1.0 / distance);
    let facing = dot(to_light, normal);
    if facing <= 0.0 {
        return [0.0; 3];
    }
    let mut falloff = light_falloff(light, distance);
    if light.kind == LIGHT_SURFACE {
        let out = -dot(to_light, light.direction);
        if out <= 0.0 {
            return [0.0; 3];
        }
        falloff *= out;
    }
    if light.kind == LIGHT_SPOT {
        let along = -dot(to_light, light.direction);
        if along <= light.outer_cos {
            return [0.0; 3];
        }
        falloff *= along;
        if along <= light.inner_cos {
            let span = light.inner_cos - light.outer_cos;
            let mut edge = if span > 0.0 { ((along - light.outer_cos) / span).clamp(0.0, 1.0) } else { 1.0 };
            if light.exponent != 0.0 && light.exponent != 1.0 {
                edge = edge.powf(light.exponent);
            }
            falloff *= edge;
        }
    }
    let s = (falloff * facing) as f32;
    [light.intensity[0] * s, light.intensity[1] * s, light.intensity[2] * s]
}

fn in_radius(options: &OptionsIn, bounds: &Bounds) -> bool {
    if options.radius <= 0.0 {
        return true;
    }
    bounds.gap_squared(options.centre) <= options.radius * options.radius
}

/// Where a point in a triangle's luxel space is, as weights of its corners: inside it, or the
/// nearest point of its edges (LuxelWeights).
fn luxel_weights(t: &[[f64; 2]; 3], u: f64, v: f64) -> ([f64; 3], f64) {
    let area = (t[1][0] - t[0][0]) * (t[2][1] - t[0][1]) - (t[2][0] - t[0][0]) * (t[1][1] - t[0][1]);
    if area.abs() > 1.0e-12 {
        let w1 = ((u - t[0][0]) * (t[2][1] - t[0][1]) - (t[2][0] - t[0][0]) * (v - t[0][1])) / area;
        let w2 = ((t[1][0] - t[0][0]) * (v - t[0][1]) - (u - t[0][0]) * (t[1][1] - t[0][1])) / area;
        let w0 = 1.0 - w1 - w2;
        if w0 >= -1.0e-9 && w1 >= -1.0e-9 && w2 >= -1.0e-9 {
            return ([w0, w1, w2], 0.0);
        }
    }
    let mut outside = f64::INFINITY;
    let mut best = [1.0, 0.0, 0.0];
    for e in 0..3 {
        let a = e;
        let b = (e + 1) % 3;
        let dx = t[b][0] - t[a][0];
        let dy = t[b][1] - t[a][1];
        let l = dx * dx + dy * dy;
        let s = if l > 0.0 { (((u - t[a][0]) * dx + (v - t[a][1]) * dy) / l).clamp(0.0, 1.0) } else { 0.0 };
        let px = t[a][0] + dx * s - u;
        let py = t[a][1] + dy * s - v;
        let d = px * px + py * py;
        if d < outside {
            outside = d;
            best = [0.0; 3];
            best[a] = 1.0 - s;
            best[b] = s;
        }
    }
    (best, outside)
}

/// Where each luxel of a face is in the world (PlaceSamples).
fn place_samples(face: &mut Face, corners: &[CornerIn], step: i32) {
    let width = face.input.width as usize;
    let height = face.input.height as usize;
    face.samples = vec![Sample { sky_possible: true, ..Default::default() }; width * height];
    let first = face.input.first_corner as usize;
    let count = face.input.corner_count as usize / 3;
    let corner = |t: usize, k: usize| &corners[first + t * 3 + k];
    let luxels: Vec<[[f64; 2]; 3]> = (0..count).map(|t| std::array::from_fn(|k| [corner(t, k).luxel[0] as f64, corner(t, k).luxel[1] as f64])).collect();
    if let Some(t) = luxels.first() {
        let p: [Point; 3] = std::array::from_fn(|k| to_point(corner(0, k).position));
        let a = t[1][0] - t[0][0];
        let b = t[2][0] - t[0][0];
        let c = t[1][1] - t[0][1];
        let d = t[2][1] - t[0][1];
        let det = a * d - b * c;
        if det.abs() > 1.0e-12 {
            let e1 = sub(p[1], p[0]);
            let e2 = sub(p[2], p[0]);
            face.axis_u = scale(add(scale(e1, d), scale(e2, -c)), step as f64 / det);
            face.axis_v = scale(add(scale(e1, -b), scale(e2, a)), step as f64 / det);
        }
    }
    let centre = scale(add(face.bounds.mins, face.bounds.maxs), 0.5);
    if luxels.is_empty() {
        return;
    }
    for j in 0..height {
        for i in 0..width {
            let u = face.input.min_u as f64 + (i as i32 * step) as f64;
            let v = face.input.min_v as f64 + (j as i32 * step) as f64;
            let mut best_outside = f64::INFINITY;
            let mut best = 0usize;
            let mut weights = [1.0, 0.0, 0.0];
            for (t, l) in luxels.iter().enumerate() {
                let (w, outside) = luxel_weights(l, u, v);
                if outside < best_outside {
                    best_outside = outside;
                    best = t;
                    weights = w;
                    if outside == 0.0 {
                        break;
                    }
                }
            }
            let mut position = [0.0; 3];
            let mut normal = [0.0; 3];
            for k in 0..3 {
                position = add(position, scale(to_point(corner(best, k).position), weights[k]));
                normal = add(normal, scale(to_point(corner(best, k).normal), weights[k]));
            }
            if best_outside > 0.0 {
                // A luxel past the outline sits on its edge; drawn in a little.
                let inward = sub(centre, position);
                let l = length(inward);
                if l > 1.0e-6 {
                    position = add(position, scale(inward, 0.25f64.min(l * 0.5) / l));
                }
            }
            let sample = &mut face.samples[j * width + i];
            sample.position = position;
            sample.normal = if length(normal) > 1.0e-9 { normalized(normal) } else { [0.0, 0.0, 1.0] };
        }
    }
}

/// The solids that block light, as their faces' planes, to tell which luxels are buried
/// (CSolids).
struct Solids<'a> {
    volumes: &'a [VolumeIn],
    planes: &'a [PlaneIn],
    cells: HashMap<u64, Vec<u32>>,
}

impl<'a> Solids<'a> {
    const CELL: f64 = 512.0;

    fn cell(f: f64) -> i64 {
        (f / Self::CELL).floor() as i64
    }

    fn key(x: i64, y: i64, z: i64) -> u64 {
        (((x & 0x1fffff) as u64) << 42) | (((y & 0x1fffff) as u64) << 21) | ((z & 0x1fffff) as u64)
    }

    fn new(volumes: &'a [VolumeIn], planes: &'a [PlaneIn]) -> Self {
        let mut cells: HashMap<u64, Vec<u32>> = HashMap::new();
        for (n, v) in volumes.iter().enumerate() {
            for x in Self::cell(v.bounds_min[0])..=Self::cell(v.bounds_max[0]) {
                for y in Self::cell(v.bounds_min[1])..=Self::cell(v.bounds_max[1]) {
                    for z in Self::cell(v.bounds_min[2])..=Self::cell(v.bounds_max[2]) {
                        cells.entry(Self::key(x, y, z)).or_default().push(n as u32);
                    }
                }
            }
        }
        Self { volumes, planes, cells }
    }

    fn contains(&self, p: Point) -> bool {
        let Some(list) = self.cells.get(&Self::key(Self::cell(p[0]), Self::cell(p[1]), Self::cell(p[2]))) else {
            return false;
        };
        list.iter().any(|&n| {
            let v = &self.volumes[n as usize];
            self.planes[v.first_plane as usize..(v.first_plane + v.plane_count) as usize].iter().all(|plane| dot(sub(p, plane.point), plane.normal) <= 0.01)
        })
    }
}

#[inline]
fn seen(bits: &[u64], n: usize) -> bool {
    n / 64 < bits.len() && bits[n / 64] & (1u64 << (n % 64)) != 0
}

impl Bake {
    fn cancelled(&self) -> bool {
        !self.cancel.is_null() && unsafe { (*self.cancel).load(Ordering::Relaxed) }
    }

    #[inline]
    fn texel_index(&self, face: &Face, i: i32, j: i32) -> usize {
        (face.input.y + j) as usize * self.options.width as usize + (face.input.x + i) as usize
    }

    /// Whether a ray reaches a sky face first (Bake_t::SeesSky).
    fn sees_sky(&self, from: Point, dir: Point) -> bool {
        let mut ray: Ray = make_ray(from, dir, RAY_LENGTH);
        let Some(sky) = self.sky_tracer.nearest(&ray) else {
            return false;
        };
        ray.max = sky.distance * 0.9999;
        !self.tracer.is_blocked(&ray, None)
    }

    /// A face's light in a buffer at a luxel position, bilinear between its luxels.
    fn sample_face(&self, buffer: &[Rgb], face: &Face, u: f32, v: f32) -> Rgb {
        let step = self.options.step as f32;
        let x = ((u - face.input.min_u) / step).clamp(0.0, (face.input.width - 1) as f32);
        let y = ((v - face.input.min_v) / step).clamp(0.0, (face.input.height - 1) as f32);
        let x0 = x as i32;
        let y0 = y as i32;
        let x1 = (x0 + 1).min(face.input.width - 1);
        let y1 = (y0 + 1).min(face.input.height - 1);
        let fx = x - x0 as f32;
        let fy = y - y0 as f32;
        let a = buffer[self.texel_index(face, x0, y0)];
        let b = buffer[self.texel_index(face, x1, y0)];
        let c = buffer[self.texel_index(face, x0, y1)];
        let d = buffer[self.texel_index(face, x1, y1)];
        std::array::from_fn(|k| (a[k] * (1.0 - fx) + b[k] * fx) * (1.0 - fy) + (c[k] * (1.0 - fx) + d[k] * fx) * fy)
    }

    /// The light that reaches one point straight from the lights (DirectLight).
    #[allow(clippy::too_many_arguments)]
    fn direct_light(&self, lights: &[u32], sample: &Sample, seed: u32, bounces_out: Option<&mut Rgb>, named: bool, hints: &mut [u32], visibility: &mut [u64], known: &[u64], changed: &[u64]) -> Rgb {
        let mut total = [0.0f32; 3];
        let mut bounces = [0.0f32; 3];
        let from = add(sample.position, scale(sample.normal, RAY_OFFSET));
        let record = |n: usize, visibility: &mut [u64]| {
            if n / 64 < visibility.len() {
                visibility[n / 64] |= 1u64 << (n % 64);
            }
        };
        let add_light = |total: &mut Rgb, bounces: &mut Rgb, v: Rgb, s: f64, named: bool| {
            for k in 0..3 {
                let value = (v[k] as f64 * s) as f32;
                total[k] += value;
                // Named lights' light doesn't bounce (vrad gives it a page of its own).
                bounces[k] += if named { 0.0 } else { value };
            }
        };
        for (n, &l) in lights.iter().enumerate() {
            let light = &self.lights[l as usize];
            if light.named != 0 && !named {
                continue;
            }
            let v = point_light_at(light, sample.position, sample.normal);
            if brightest(v) < LIGHT_THRESHOLD as f32 {
                continue;
            }
            let to_light = sub(light.origin, from);
            let distance = length(to_light);
            if !known.is_empty() && !seen(changed, n) {
                if !seen(known, n) {
                    continue;
                }
            } else if distance > 1.0e-6 {
                let ray = make_ray(from, scale(to_light, 1.0 / distance), distance);
                let hint = hints.get_mut(n);
                if self.tracer.is_blocked(&ray, hint) {
                    continue;
                }
            }
            record(n, visibility);
            add_light(&mut total, &mut bounces, v, 1.0, light.named != 0);
        }
        let turn = turn_of(seed);
        let mut sun_bit = lights.len();
        for light in &self.lights {
            let bit = sun_bit;
            if light.kind == LIGHT_SUN {
                sun_bit += SUN_SPREAD_SAMPLES;
            }
            if light.kind != LIGHT_SUN || !(named || light.named == 0) {
                continue;
            }
            let to_sun = scale(light.direction, -1.0);
            let facing = dot(to_sun, sample.normal);
            if facing <= 0.0 {
                continue;
            }
            let intensity = light.intensity;
            if light.sun_spread <= 0.0 {
                let lit = if !known.is_empty() && !seen(changed, bit) { seen(known, bit) } else { self.sees_sky(from, to_sun) };
                if lit {
                    record(bit, visibility);
                    add_light(&mut total, &mut bounces, intensity, facing, light.named != 0);
                }
                continue;
            }
            // A sun with a size: rays spread over its disc, the share that see sky.
            let (tangent, bitangent) = basis(to_sun);
            let mut count = 0;
            for s in 0..SUN_SPREAD_SAMPLES {
                let r = ((s as f64 + 0.5) / SUN_SPREAD_SAMPLES as f64).sqrt() * light.sun_spread;
                let a = turn + s as f64 * 2.399963229728653;
                let dir = normalized(add(to_sun, add(scale(tangent, r * a.cos()), scale(bitangent, r * a.sin()))));
                let lit = if !known.is_empty() && !seen(changed, bit + s) { seen(known, bit + s) } else { self.sees_sky(from, dir) };
                if lit {
                    count += 1;
                    record(bit + s, visibility);
                }
            }
            add_light(&mut total, &mut bounces, intensity, facing * count as f64 / SUN_SPREAD_SAMPLES as f64, light.named != 0);
        }
        if let Some(out) = bounces_out {
            *out = bounces;
        }
        total
    }

    /// The sky's ambient light at a point (SkyAmbient).
    fn sky_ambient(&self, sample: &Sample, seed: u32, dirs: &[Point]) -> Rgb {
        let Some(ambient) = self.lights.iter().find(|l| l.kind == LIGHT_SKY_AMBIENT) else {
            return [0.0; 3];
        };
        if !sample.sky_possible || dirs.is_empty() || self.sky_bounds.is_empty() {
            return [0.0; 3];
        }
        let from = add(sample.position, scale(sample.normal, RAY_OFFSET));
        let furthest: Point = std::array::from_fn(|k| if sample.normal[k] >= 0.0 { self.sky_bounds.maxs[k] } else { self.sky_bounds.mins[k] });
        if dot(sub(furthest, from), sample.normal) <= 0.0 {
            return [0.0; 3];
        }
        let (tangent, bitangent) = basis(sample.normal);
        let turn = turn_of(seed);
        let (sin, cos) = turn.sin_cos();
        let count = dirs.iter().filter(|&&local| self.sees_sky(from, around_normal(local, sample.normal, tangent, bitangent, cos, sin))).count();
        let share = count as f32 / dirs.len() as f32;
        [ambient.intensity[0] * share, ambient.intensity[1] * share, ambient.intensity[2] * share]
    }

    /// The light one bounce brings to a point (GatherBounce).
    fn gather_bounce(&self, last: &[Rgb], sample: &Sample, seed: u32, dirs: &[Point]) -> Rgb {
        let mut total = [0.0f32; 3];
        let from = add(sample.position, scale(sample.normal, RAY_OFFSET));
        let (tangent, bitangent) = basis(sample.normal);
        let turn = turn_of(seed);
        let (sin, cos) = turn.sin_cos();
        for &local in dirs {
            let Some(hit) = self.tracer.nearest(&make_ray(from, around_normal(local, sample.normal, tangent, bitangent, cos, sin), RAY_LENGTH)) else {
                continue;
            };
            if !hit.front {
                continue;
            }
            let triangle: &Triangle = self.tracer.triangle(hit.triangle);
            let face = &self.faces[triangle.face as usize];
            if !face.lit() || face.input.width == 0 {
                continue;
            }
            let w0 = 1.0 - hit.u - hit.v;
            let u = triangle.luxels[0][0] * w0 + triangle.luxels[1][0] * hit.u + triangle.luxels[2][0] * hit.v;
            let v = triangle.luxels[0][1] * w0 + triangle.luxels[1][1] * hit.u + triangle.luxels[2][1] * hit.v;
            let there = self.sample_face(last, face, u, v);
            for k in 0..3 {
                total[k] += there[k] * face.input.reflectivity[k];
            }
        }
        let share = if dirs.is_empty() { 0.0 } else { 1.0 / dirs.len() as f32 };
        [total[0] * share, total[1] * share, total[2] * share]
    }

    /// The point and spot lights that may reach a box (LightsReaching).
    fn lights_reaching(&self, bounds: &Bounds) -> Vec<u32> {
        (0..self.lights.len() as u32)
            .filter(|&l| {
                let light = &self.lights[l as usize];
                matches!(light.kind, LIGHT_POINT | LIGHT_SPOT | LIGHT_SURFACE) && bounds.gap_squared(light.origin) <= light.reach * light.reach
            })
            .collect()
    }

    /// All the light at a point facing a way (LightPoint).
    #[allow(clippy::too_many_arguments)]
    fn light_point(&self, total: &[Rgb], lights: &[u32], sample: &Sample, seed: u32, sky_dirs: &[Point], bounce_dirs: &[Point]) -> Rgb {
        let mut light = self.direct_light(lights, sample, seed, None, true, &mut [], &mut [], &[], &[]);
        let sky = self.sky_ambient(sample, seed, sky_dirs);
        let bounced = self.gather_bounce(total, sample, seed ^ 0x51ed270b, bounce_dirs);
        for k in 0..3 {
            light[k] += sky[k] + bounced[k];
        }
        light
    }

    /// Buried luxels get the light of the nearest ones that aren't, a ring at a time, the
    /// darker side winning (FillBuried).
    fn fill_buried(&self, buffer: &mut [Rgb]) {
        let shared = Shared::new(buffer);
        parallel_for(self.faces.len(), 64, |begin, end| {
            let mut known: Vec<u8> = Vec::new();
            let mut ring: Vec<i32> = Vec::new();
            let mut next: Vec<i32> = Vec::new();
            for face in &self.faces[begin..end] {
                if !face.lit() || face.input.width == 0 {
                    continue;
                }
                let (w, h) = (face.input.width, face.input.height);
                let count = (w * h) as usize;
                known.clear();
                known.extend(face.samples.iter().map(|s| if s.buried { 0 } else { 1 }));
                if !known.contains(&0) {
                    continue;
                }
                let neighbours = |n: i32, out: &mut [i32; 4]| -> usize {
                    let (i, j) = (n % w, n / w);
                    let mut c = 0;
                    for (di, dj) in [(-1, 0), (1, 0), (0, -1), (0, 1)] {
                        if i + di >= 0 && i + di < w && j + dj >= 0 && j + dj < h {
                            out[c] = (j + dj) * w + i + di;
                            c += 1;
                        }
                    }
                    c
                };
                let mut around = [0i32; 4];
                ring.clear();
                for n in 0..count as i32 {
                    if known[n as usize] == 0 {
                        let c = neighbours(n, &mut around);
                        if around[..c].iter().any(|&m| known[m as usize] != 0) {
                            ring.push(n);
                        }
                    }
                }
                while !ring.is_empty() {
                    next.clear();
                    for &n in &ring {
                        let mut least = [f32::MAX; 3];
                        let c = neighbours(n, &mut around);
                        for &m in &around[..c] {
                            if known[m as usize] == 1 {
                                let value = unsafe { *shared.get(self.texel_index(face, m % w, m / w)) };
                                for k in 0..3 {
                                    least[k] = least[k].min(value[k]);
                                }
                            }
                        }
                        let texel = unsafe { shared.at(self.texel_index(face, n % w, n / w)) };
                        for k in 0..3 {
                            texel[k] = if least[k] == f32::MAX { 0.0 } else { least[k] };
                        }
                    }
                    for &n in &ring {
                        known[n as usize] = 1;
                    }
                    for &n in &ring {
                        let c = neighbours(n, &mut around);
                        for &m in &around[..c] {
                            if known[m as usize] == 0 {
                                known[m as usize] = 2;
                                next.push(m);
                            }
                        }
                    }
                    for &n in &next {
                        known[n as usize] = 0;
                    }
                    std::mem::swap(&mut ring, &mut next);
                }
            }
        });
    }

    /// Luxels on a shadow's edge lit as the mean of nine points across them (SmoothShadowEdges).
    fn smooth_shadow_edges(&self, face: &Face, visibility: &[u64], words: usize, direct: &Shared<Rgb>, source: &Shared<Rgb>) {
        if !face.lit() || length(face.axis_u) <= 0.0 || length(face.axis_v) <= 0.0 {
            return;
        }
        let (w, h) = (face.input.width, face.input.height);
        let before: Vec<Rgb> = (0..h).flat_map(|j| (0..w).map(move |i| (i, j))).map(|(i, j)| unsafe { *direct.get(self.texel_index(face, i, j)) }).collect();
        let bright = |i: i32, j: i32| brightest(before[(j * w + i) as usize]);
        let mut changed = vec![0u64; words];
        let mut hints = vec![NO_HINT; face.lights.len()];
        for j in 0..h {
            for i in 0..w {
                let sample = &face.samples[(j * w + i) as usize];
                if sample.buried {
                    continue;
                }
                let here = bright(i, j);
                let mut edge = false;
                changed.iter_mut().for_each(|c| *c = 0);
                let known = &visibility[(j * w + i) as usize * words..(j * w + i + 1) as usize * words];
                for (di, dj) in [(-1, 0), (1, 0), (0, -1), (0, 1)] {
                    let (x, y) = (i + di, j + dj);
                    if x < 0 || y < 0 || x >= w || y >= h || face.samples[(y * w + x) as usize].buried {
                        continue;
                    }
                    let there = &visibility[(y * w + x) as usize * words..(y * w + x + 1) as usize * words];
                    for k in 0..words {
                        changed[k] |= known[k] ^ there[k];
                    }
                    let far = bright(x, y);
                    edge = edge || (here.max(far) > 2.0 && (here - far).abs() > 0.25 * here.max(far));
                }
                if !edge {
                    continue;
                }
                let mut n = face.lights.len();
                while n + SUN_SPREAD_SAMPLES <= words * 64 {
                    let sun_changed = (0..SUN_SPREAD_SAMPLES).any(|s| changed[(n + s) / 64] & (1u64 << ((n + s) % 64)) != 0);
                    if sun_changed {
                        for s in 0..SUN_SPREAD_SAMPLES {
                            changed[(n + s) / 64] |= 1u64 << ((n + s) % 64);
                        }
                    }
                    n += SUN_SPREAD_SAMPLES;
                }
                let texel = self.texel_index(face, i, j);
                let mut total = [0.0f32; 3];
                let mut bounces = [0.0f32; 3];
                for b in -1..=1 {
                    for a in -1..=1 {
                        if a == 0 && b == 0 {
                            let own = unsafe { *source.get(texel) };
                            for k in 0..3 {
                                total[k] += before[(j * w + i) as usize][k] / 9.0;
                                bounces[k] += own[k] / 9.0;
                            }
                            continue;
                        }
                        let mut at = *sample;
                        at.position = add(sample.position, add(scale(face.axis_u, a as f64 / 3.0), scale(face.axis_v, b as f64 / 3.0)));
                        let mut bounce = [0.0f32; 3];
                        let light = self.direct_light(&face.lights, &at, (texel * 9 + ((b + 1) * 3 + a + 1) as usize) as u32, Some(&mut bounce), true, &mut hints, &mut [], known, &changed);
                        for k in 0..3 {
                            total[k] += light[k] / 9.0;
                            bounces[k] += bounce[k] / 9.0;
                        }
                    }
                }
                unsafe {
                    *direct.at(texel) = total;
                    *source.at(texel) = bounces;
                }
            }
        }
    }

    /// Light that changes slowly across a face, gathered on every nth luxel, blurred, and
    /// smoothed back over every luxel, added to out (GatherSparse, without skips: a whole bake).
    fn gather_sparse<G>(&self, spacing: i32, blur: i32, out: &mut [Rgb], gather: G)
    where
        G: Fn(&Sample, u32) -> Rgb + Sync,
    {
        let shared = Shared::new(out);
        parallel_for(self.faces.len(), 16, |begin, end| {
            let mut coarse: Vec<Rgb> = Vec::new();
            let mut blurred: Vec<Rgb> = Vec::new();
            let mut valid: Vec<bool> = Vec::new();
            let mut whence: Vec<[i32; 2]> = Vec::new();
            for face in &self.faces[begin..end] {
                if self.cancelled() {
                    return;
                }
                if !face.lit() {
                    continue;
                }
                let (w, h) = (face.input.width, face.input.height);
                let count = |size: i32| if size <= spacing { 1 } else { (size - 1 + spacing - 1) / spacing + 1 };
                let cw = count(w);
                let ch = count(h);
                let at = |n: i32, size: i32| if size <= spacing { size / 2 } else { (n * spacing).min(size - 1) };
                let cells = (cw * ch) as usize;
                coarse.clear();
                coarse.resize(cells, [0.0; 3]);
                valid.clear();
                valid.resize(cells, false);
                whence.clear();
                whence.resize(cells, [0, 0]);
                for cj in 0..ch {
                    for ci in 0..cw {
                        let i0 = at(ci, w);
                        let j0 = at(cj, h);
                        let mut best = -1i32;
                        let mut best_distance = i32::MAX;
                        for dj in -spacing / 2..=spacing / 2 {
                            for di in -spacing / 2..=spacing / 2 {
                                let (i, j) = (i0 + di, j0 + dj);
                                let d = di * di + dj * dj;
                                if i < 0 || j < 0 || i >= w || j >= h || d >= best_distance || face.samples[(j * w + i) as usize].buried {
                                    continue;
                                }
                                best = j * w + i;
                                best_distance = d;
                            }
                        }
                        if best < 0 {
                            continue;
                        }
                        let (i, j) = (best % w, best / w);
                        let c = (cj * cw + ci) as usize;
                        coarse[c] = gather(&face.samples[best as usize], self.texel_index(face, i, j) as u32);
                        valid[c] = true;
                        whence[c] = [i, j];
                    }
                }
                if blur > 0 {
                    blurred.clear();
                    blurred.extend_from_slice(&coarse);
                    for cj in 0..ch {
                        for ci in 0..cw {
                            let c = (cj * cw + ci) as usize;
                            if !valid[c] {
                                continue;
                            }
                            let mut sum = [0.0f32; 3];
                            let mut n_count = 0;
                            for nj in (cj - blur).max(0)..=(cj + blur).min(ch - 1) {
                                for ni in (ci - blur).max(0)..=(ci + blur).min(cw - 1) {
                                    let n = (nj * cw + ni) as usize;
                                    if !valid[n] || (n != c && !reaches(face, whence[c][0], whence[c][1], whence[n])) {
                                        continue;
                                    }
                                    for k in 0..3 {
                                        sum[k] += coarse[n][k];
                                    }
                                    n_count += 1;
                                }
                            }
                            for k in 0..3 {
                                blurred[c][k] = sum[k] / n_count as f32;
                            }
                        }
                    }
                    std::mem::swap(&mut coarse, &mut blurred);
                }
                for j in 0..h {
                    let cj0 = (j / spacing).min(ch - 1);
                    let cj1 = (cj0 + 1).min(ch - 1);
                    let j0 = at(cj0, h);
                    let j1 = at(cj1, h);
                    let ty = if j1 > j0 { (j - j0) as f32 / (j1 - j0) as f32 } else { 0.0 };
                    for i in 0..w {
                        let ci0 = (i / spacing).min(cw - 1);
                        let ci1 = (ci0 + 1).min(cw - 1);
                        let i0 = at(ci0, w);
                        let i1 = at(ci1, w);
                        let tx = if i1 > i0 { (i - i0) as f32 / (i1 - i0) as f32 } else { 0.0 };
                        let corners = [(cj0 * cw + ci0) as usize, (cj0 * cw + ci1) as usize, (cj1 * cw + ci0) as usize, (cj1 * cw + ci1) as usize];
                        let weights = [(1.0 - tx) * (1.0 - ty), tx * (1.0 - ty), (1.0 - tx) * ty, tx * ty];
                        let mut sum = [0.0f32; 3];
                        let mut weight = 0.0f32;
                        for n in 0..4 {
                            if valid[corners[n]] && reaches(face, i, j, whence[corners[n]]) {
                                for k in 0..3 {
                                    sum[k] += coarse[corners[n]][k] * weights[n];
                                }
                                weight += weights[n];
                            }
                        }
                        let sample = &face.samples[(j * w + i) as usize];
                        let texel_index = self.texel_index(face, i, j);
                        if weight <= 1.0e-6 {
                            // Walled off from every gather around it: one of its own.
                            if !sample.buried {
                                let own = gather(sample, texel_index as u32);
                                let texel = unsafe { shared.at(texel_index) };
                                for k in 0..3 {
                                    texel[k] += own[k];
                                }
                            }
                            continue;
                        }
                        let texel = unsafe { shared.at(texel_index) };
                        for k in 0..3 {
                            texel[k] += sum[k] / weight;
                        }
                    }
                }
            }
        });
    }
}

/// Whether a luxel and another of its face are on the same side of every solid its face runs on
/// under: no buried luxel between them (Reaches).
fn reaches(face: &Face, i: i32, j: i32, to: [i32; 2]) -> bool {
    let steps = (to[0] - i).abs().max((to[1] - j).abs());
    for n in 1..steps {
        let x = i + (((to[0] - i) * n) as f64 / steps as f64).round() as i32;
        let y = j + (((to[1] - j) * n) as f64 / steps as f64).round() as i32;
        if face.samples[(y * face.input.width + x) as usize].buried {
            return false;
        }
    }
    true
}

pub struct Inputs<'a> {
    pub options: OptionsIn,
    pub faces: &'a [FaceIn],
    pub corners: &'a [CornerIn],
    pub triangles: Vec<Triangle>,
    pub volumes: &'a [VolumeIn],
    pub planes: &'a [PlaneIn],
    pub lights: Vec<Light>,
    pub cancel: *const AtomicBool,
}

/// A whole bake. None when cancelled.
pub fn bake(inputs: Inputs<'_>, hooks: &Hooks<'_>) -> Option<(Bake, Baked)> {
    let options = inputs.options;
    let mut stages: Vec<(String, f64)> = Vec::new();
    let mut stage_start = Instant::now();
    let mut end_stage = |name: &str, stages: &mut Vec<(String, f64)>| {
        let now = Instant::now();
        stages.push((name.to_string(), (now - stage_start).as_secs_f64() * 1000.0));
        stage_start = now;
    };
    (hooks.progress)(5, "Building the tracer");
    let mut sky_triangles: Vec<Triangle> = Vec::new();
    let mut sky_bounds = Bounds::default();
    for t in &inputs.triangles {
        if (t.face as usize) < inputs.faces.len() && inputs.faces[t.face as usize].sky != 0 {
            sky_triangles.push(*t);
        }
    }
    for t in &sky_triangles {
        let origin = to_point(t.v0);
        sky_bounds.add(origin);
        sky_bounds.add(add(origin, to_point(t.e1)));
        sky_bounds.add(add(origin, to_point(t.e2)));
    }
    let sky_tracer = Tracer::build(sky_triangles.clone());
    let tracer = Tracer::build(inputs.triangles);
    let mut bake = Bake {
        options,
        lights: inputs.lights,
        faces: inputs
            .faces
            .iter()
            .map(|f| Face { input: *f, bounds: Bounds { mins: f.bounds_min, maxs: f.bounds_max }, samples: Vec::new(), lights: Vec::new(), axis_u: [0.0; 3], axis_v: [0.0; 3] })
            .collect(),
        tracer,
        sky_tracer,
        sky_bounds,
        cancel: inputs.cancel,
        total: Vec::new(),
    };
    end_stage("The tracer", &mut stages);
    if bake.cancelled() {
        return None;
    }

    // Each face's luxels, and the lights that may reach it.
    {
        let faces = Shared::new(&mut bake.faces);
        let lights = &bake.lights;
        let corners = inputs.corners;
        let step = options.step;
        let cancel = hooks.cancel;
        parallel_for(inputs.faces.len(), 64, |begin, end| {
            for f in begin..end {
                if cancel.is_some_and(|c| c.load(Ordering::Relaxed)) {
                    return;
                }
                let face = unsafe { faces.at(f) };
                if !face.lit() {
                    continue;
                }
                place_samples(face, corners, step);
                for (l, light) in lights.iter().enumerate() {
                    if !matches!(light.kind, LIGHT_POINT | LIGHT_SPOT | LIGHT_SURFACE) || light.face as usize == f {
                        continue;
                    }
                    if face.bounds.gap_squared(light.origin) > light.reach * light.reach {
                        continue;
                    }
                    if face.input.has_plane != 0 && dot(face.input.plane_normal, light.origin) - face.input.plane_distance <= 0.0 {
                        continue;
                    }
                    face.lights.push(l as u32);
                }
            }
        });
    }
    if bake.cancelled() {
        return None;
    }
    end_stage("Samples and the lights reaching them", &mut stages);
    // A flat face's hemisphere is the same at each luxel.
    for face in &mut bake.faces {
        if face.input.has_plane == 0 || face.samples.is_empty() {
            continue;
        }
        let sample = face.samples[0];
        let from = add(sample.position, scale(sample.normal, RAY_OFFSET));
        let possible = sky_triangles.iter().any(|t| {
            let origin = to_point(t.v0);
            dot(sub(origin, from), sample.normal) > 0.0 || dot(sub(add(origin, to_point(t.e1)), from), sample.normal) > 0.0 || dot(sub(add(origin, to_point(t.e2)), from), sample.normal) > 0.0
        });
        if !possible {
            face.samples.iter_mut().for_each(|s| s.sky_possible = false);
        }
    }
    drop(sky_triangles);
    end_stage("Faces that can see the sky", &mut stages);
    {
        let solids = Solids::new(inputs.volumes, inputs.planes);
        let faces = Shared::new(&mut bake.faces);
        let count = inputs.faces.len();
        parallel_for(count, 16, |begin, end| {
            for f in begin..end {
                let face = unsafe { faces.at(f) };
                for sample in &mut face.samples {
                    sample.buried = solids.contains(add(sample.position, scale(sample.normal, RAY_OFFSET)));
                }
            }
        });
    }
    end_stage("Luxels inside solids", &mut stages);

    let texels = options.width as usize * options.height as usize;
    let mut direct = vec![[0.0f32; 3]; texels];
    let mut source = vec![[0.0f32; 3]; texels]; // what bounces: all but named lights' light
    let suns = bake.lights.iter().filter(|l| l.kind == LIGHT_SUN).count();
    let words_of = |face: &Face| (face.lights.len() + suns * SUN_SPREAD_SAMPLES).div_ceil(64);
    {
        (hooks.progress)(10, "Direct light");
        let direct_shared = Shared::new(&mut direct);
        let source_shared = Shared::new(&mut source);
        let done = std::sync::atomic::AtomicUsize::new(0);
        let count = bake.faces.len();
        let bake_ref = &bake;
        parallel_for(count, 16, |begin, end| {
            for f in begin..end {
                if bake_ref.cancelled() {
                    return;
                }
                let face = &bake_ref.faces[f];
                if !face.lit() {
                    continue;
                }
                let words = words_of(face);
                let mut visibility = vec![0u64; if options.smooth_shadows != 0 { face.samples.len() * words } else { 0 }];
                let mut hints = vec![NO_HINT; face.lights.len()];
                let w = face.input.width;
                for j in 0..face.input.height {
                    for i in 0..w {
                        let texel = bake_ref.texel_index(face, i, j);
                        let n = (j * w + i) as usize;
                        let sample = &face.samples[n];
                        if sample.buried {
                            continue;
                        }
                        let vis = if visibility.is_empty() { &mut [][..] } else { &mut visibility[n * words..(n + 1) * words] };
                        let mut bounce = [0.0f32; 3];
                        let light = bake_ref.direct_light(&face.lights, sample, texel as u32, Some(&mut bounce), true, &mut hints, vis, &[], &[]);
                        unsafe {
                            *direct_shared.at(texel) = light;
                            *source_shared.at(texel) = bounce;
                        }
                    }
                }
                if options.smooth_shadows != 0 {
                    bake_ref.smooth_shadow_edges(face, &visibility, words, &direct_shared, &source_shared);
                }
            }
            let n = done.fetch_add(end - begin, Ordering::Relaxed) + (end - begin);
            (hooks.progress)(10 + (n * 40 / count.max(1)) as i32, "Direct light");
        });
    }
    if bake.cancelled() {
        return None;
    }
    end_stage(if options.smooth_shadows != 0 { "Direct light and shadow edges" } else { "Direct light" }, &mut stages);
    bake.fill_buried(&mut direct);
    bake.fill_buried(&mut source);
    end_stage("Buried luxels", &mut stages);
    // The sky's ambient is soft: gathered on a sparser grid.
    (hooks.progress)(50, "Sky light");
    let sky_dirs = cosine_directions(options.sky_samples.max(1));
    let bounce_dirs = cosine_directions(options.bounce_samples.max(1));
    let sky_bounces = bake.lights.iter().find(|l| l.kind == LIGHT_SKY_AMBIENT).is_some_and(|l| l.named == 0);
    {
        let mut sky = vec![[0.0f32; 3]; texels];
        bake.gather_sparse(options.sky_spacing.max(1), SKY_BLUR, &mut sky, |sample, seed| bake.sky_ambient(sample, seed, &sky_dirs));
        bake.fill_buried(&mut sky);
        for n in 0..texels {
            for k in 0..3 {
                direct[n][k] += sky[n][k];
                source[n][k] += if sky_bounces { sky[n][k] } else { 0.0 };
            }
        }
    }
    end_stage("Sky light", &mut stages);
    if bake.cancelled() {
        return None;
    }
    if hooks.wants_partial && options.bounces > 0 {
        (hooks.partial)(&direct);
    }

    // Bounces: each pass gathers what the last one left on the faces.
    let mut bounced = vec![[0.0f32; 3]; texels];
    let mut last = source;
    let mut last_total = [0.0f64; 3];
    let mut ratio = [0.0f64; 3];
    let mut accumulated = [0.0f64; 3];
    for value in &direct {
        for k in 0..3 {
            accumulated[k] += value[k] as f64;
        }
    }
    let mut passes = 0;
    for bounce in 0..options.bounces {
        (hooks.progress)(60 + 40 * bounce / options.bounces.max(1), "Bounced light");
        let mut next = vec![[0.0f32; 3]; texels];
        let salt = ((bounce + 1) as u32).wrapping_mul(0x9e3779b9);
        bake.gather_sparse(options.bounce_spacing.max(1), BOUNCE_BLUR, &mut next, |sample, seed| bake.gather_bounce(&last, sample, seed ^ salt, &bounce_dirs));
        bake.fill_buried(&mut next);
        if bake.cancelled() {
            return None;
        }
        let mut total = [0.0f64; 3];
        for n in 0..texels {
            for k in 0..3 {
                bounced[n][k] += next[n][k];
                total[k] += next[n][k] as f64;
            }
        }
        for k in 0..3 {
            ratio[k] = if last_total[k] > 0.0 { total[k] / last_total[k] } else { 0.0 };
        }
        let mut settled = true;
        for k in 0..3 {
            accumulated[k] += total[k];
            settled = settled && total[k] <= accumulated[k] * 0.01;
        }
        passes += 1;
        last_total = total;
        last = next;
        end_stage(&format!("Bounce {}", bounce + 1), &mut stages);
        if options.converge != 0 && passes >= 2 && settled {
            break;
        }
    }
    if passes >= 2 && options.converge != 0 {
        // The passes not made add up to the last one times r / (1 - r).
        for k in 0..3 {
            let r = ratio[k].clamp(0.0, 0.9);
            let rest = (r / (1.0 - r)) as f32;
            for n in 0..texels {
                bounced[n][k] += last[n][k] * rest;
            }
        }
    }
    drop(last);
    bake.total = direct.iter().zip(&bounced).map(|(a, b)| [a[0] + b[0], a[1] + b[1], a[2] + b[2]]).collect();
    Some((bake, Baked { direct, bounced, stages }))
}

impl Bake {
    /// A prop's vertices lit where they are, facing their normals (LightPropVertices).
    /// out: four floats a vertex, as LightVertex_t ([3] 2 for lit, 0 for none).
    pub fn prop_vertices(&self, positions: &[[f32; 3]], normals: &[[f32; 3]], out: &mut [[f32; 4]]) {
        const LIGHT_KIND_VERTEX: f32 = 2.0;
        out.iter_mut().for_each(|v| *v = [0.0; 4]);
        let sky_dirs = cosine_directions(16);
        let bounce_dirs = cosine_directions(12);
        struct Clusters {
            cell: f64,
            index: HashMap<u64, u32>,
            positions: Vec<Point>,
            normals: Vec<Point>,
            counts: Vec<u32>,
            of_vertex: Vec<u32>,
        }
        let mut clusters = [8.0, 32.0].map(|cell| Clusters { cell, index: HashMap::new(), positions: Vec::new(), normals: Vec::new(), counts: Vec::new(), of_vertex: vec![0; positions.len()] });
        for v in 0..positions.len() {
            let position = to_point(positions[v]);
            let mut normal = to_point(normals[v]);
            normal = if length(normal) > 1.0e-6 { normalized(normal) } else { [0.0, 0.0, 1.0] };
            for set in &mut clusters {
                let mut key: u64 = 0;
                for k in 0..3 {
                    key = key.wrapping_mul(0x10000).wrapping_add(((position[k] / set.cell).floor() as i64 as u64) & 0xffff);
                }
                for k in 0..3 {
                    // The normal in one of 5 steps a component: about 30 degrees apart.
                    key = key.wrapping_mul(5).wrapping_add(((normal[k] + 1.0) * 2.0).round() as u64);
                }
                let next = set.positions.len() as u32;
                let cluster = *set.index.entry(key).or_insert(next);
                if cluster == next {
                    set.positions.push([0.0; 3]);
                    set.normals.push([0.0; 3]);
                    set.counts.push(0);
                }
                let c = cluster as usize;
                set.positions[c] = add(set.positions[c], position);
                set.normals[c] = add(set.normals[c], normal);
                set.counts[c] += 1;
                set.of_vertex[v] = cluster;
            }
        }
        let sample_of = |set: &Clusters, c: usize| {
            let normal = set.normals[c];
            Sample { position: scale(set.positions[c], 1.0 / set.counts[c] as f64), normal: if length(normal) > 1.0e-6 { normalized(normal) } else { [0.0, 0.0, 1.0] }, buried: false, sky_possible: true }
        };
        let outside = |set: &Clusters, c: usize| {
            let mut at = Bounds::default();
            at.add(scale(set.positions[c], 1.0 / set.counts[c] as f64));
            !in_radius(&self.options, &at)
        };
        // Only occupied cells need light lists.
        const CELL_SIZE: f64 = 128.0;
        let mut cells: BTreeMap<[i32; 3], Vec<usize>> = BTreeMap::new();
        for c in 0..clusters[0].positions.len() {
            let p = sample_of(&clusters[0], c).position;
            cells.entry(std::array::from_fn(|k| (p[k] / CELL_SIZE).floor() as i32)).or_default().push(c);
        }
        let mut cell_lights: Vec<Vec<u32>> = Vec::new();
        let mut ordered: Vec<(usize, usize)> = Vec::new();
        for (cell, members) in &cells {
            let mut bounds = Bounds::default();
            for k in 0..3 {
                bounds.mins[k] = cell[k] as f64 * CELL_SIZE;
                bounds.maxs[k] = (cell[k] + 1) as f64 * CELL_SIZE;
            }
            let n = cell_lights.len();
            cell_lights.push(self.lights_reaching(&bounds));
            ordered.extend(members.iter().map(|&c| (n, c)));
        }
        let mut direct = vec![[0.0f32; 3]; clusters[0].positions.len()];
        {
            let shared = Shared::new(&mut direct);
            parallel_for(ordered.len(), 64, |begin, end| {
                let mut hints = vec![NO_HINT; self.lights.len()];
                let mut local: Vec<u32> = Vec::new();
                for &(n_cell, c) in &ordered[begin..end] {
                    if self.cancelled() {
                        return;
                    }
                    if outside(&clusters[0], c) {
                        continue;
                    }
                    let lights = &cell_lights[n_cell];
                    local.clear();
                    local.extend(lights.iter().map(|&l| hints[l as usize]));
                    let light = self.direct_light(lights, &sample_of(&clusters[0], c), (c as u32).wrapping_mul(2654435761), None, false, &mut local, &mut [], &[], &[]);
                    unsafe { *shared.at(c) = light };
                    for (l, &h) in lights.iter().zip(&local) {
                        hints[*l as usize] = h;
                    }
                }
            });
        }
        let mut soft = vec![[0.0f32; 3]; clusters[1].positions.len()];
        {
            let shared = Shared::new(&mut soft);
            let count = clusters[1].positions.len();
            parallel_for(count, 16, |begin, end| {
                for c in begin..end {
                    if self.cancelled() {
                        return;
                    }
                    if outside(&clusters[1], c) {
                        continue;
                    }
                    let sample = sample_of(&clusters[1], c);
                    let seed = (c as u32).wrapping_mul(2654435761);
                    let sky = self.sky_ambient(&sample, seed, &sky_dirs);
                    let bounced = self.gather_bounce(&self.total, &sample, seed ^ 0x51ed270b, &bounce_dirs);
                    unsafe { *shared.at(c) = [sky[0] + bounced[0], sky[1] + bounced[1], sky[2] + bounced[2]] };
                }
            });
        }
        for v in 0..out.len() {
            if outside(&clusters[0], clusters[0].of_vertex[v] as usize) {
                continue;
            }
            let a = direct[clusters[0].of_vertex[v] as usize];
            let b = soft[clusters[1].of_vertex[v] as usize];
            out[v] = [(a[0] + b[0]) / 255.0, (a[1] + b[1]) / 255.0, (a[2] + b[2]) / 255.0, LIGHT_KIND_VERTEX];
        }
    }

    /// An object lit as a whole at a point: the six axes' light, averaged, over 255.
    pub fn point(&self, origin: Point, seed: u32) -> Rgb {
        let sky_dirs = cosine_directions(24);
        let bounce_dirs = cosine_directions(16);
        let mut at = Bounds::default();
        at.add(origin);
        let lights = self.lights_reaching(&at);
        let mut sum = [0.0f32; 3];
        for normal in [[1.0, 0.0, 0.0], [-1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, -1.0, 0.0], [0.0, 0.0, 1.0], [0.0, 0.0, -1.0]] {
            let light = self.light_point(&self.total, &lights, &Sample { position: origin, normal, buried: false, sky_possible: true }, seed, &sky_dirs, &bounce_dirs);
            for k in 0..3 {
                sum[k] += light[k] / 6.0;
            }
        }
        [sum[0] / 255.0, sum[1] / 255.0, sum[2] / 255.0]
    }
}
