//! A font's intensity sheets as signed distance fields, so text keeps its shape at any size.
//!
//! A glyph's shape is the one text took when magnified before distance sheets (font_text.hlsl): the cubic B-spline
//! surface of its cell's coverage, cut at one half. Its signed distance is measured exactly (a squared Euclidean
//! distance transform) on a grid `REFERENCE` times finer than the sheet's pixels and stored at `SCALE` texels a
//! pixel, `SPREAD` pixels each way mapped onto 0-255 (the edge at the middle, inside above). Measured against the
//! reference at 8x magnification on menufont64 and messagefont26, `SCALE` 2 is within a fiftieth of a pixel and 3 or 4
//! come no closer; 1 is twice as far.
//!
//! Each cell is measured alone: a neighbour's shape never reaches into it, and the gap pixel between cells gives half
//! its texels to each side. An intensity font (I4, I8) keeps one field. An intensity-and-alpha font (IA4, IA8) keeps
//! two, the fill's (its intensity) as L and the outline's (its alpha) as A: menufont64's letters are a white fill
//! inside a black outline.

use super::texture::Format;

/// Sheet texels a source pixel.
pub const SCALE: u32 = 2;
/// Source pixels from the edge to the field's ends.
pub const SPREAD: u32 = 2;
/// The field's whole range in sheet texels (what a sample's 0-1 spans), as the game's font reads it.
pub const RANGE: u32 = 2 * SPREAD * SCALE;
/// Reference pixels a source pixel. A multiple of `SCALE` by an odd number, so every sheet texel's centre is a
/// reference pixel's.
const REFERENCE: usize = 14;
/// Source pixels measured around a cell: the spread and the spline's reach.
const PAD: usize = 3;
const FAR: f32 = 1.0e20;

/// Whether a sheet format becomes distance fields (the colour formats stay images).
pub fn is_field_format(format: Format) -> bool {
    matches!(format, Format::I4 | Format::I8 | Format::Ia4 | Format::Ia8)
}

/// Whether a field format keeps two fields (fill and outline).
pub fn two_fields(format: Format) -> bool {
    matches!(format, Format::Ia4 | Format::Ia8)
}

/// How a sheet's cells lie: each `width` x `height`, `across` by `down`, one gap pixel before each.
#[derive(Clone, Copy, Debug)]
pub struct Cells {
    pub width: u32,
    pub height: u32,
    pub across: u32,
    pub down: u32,
}

/// One decoded sheet (RGBA texels, `width` x `height`) as fields: `width * SCALE` x `height * SCALE` texels, each
/// [fill, fill, fill, outline] with two fields or [d, d, d, d] with one.
pub fn sheet(texels: &[[u8; 4]], width: u32, height: u32, cells: Cells, two: bool) -> Vec<[u8; 4]> {
    let (w, h) = (width as usize, height as usize);
    let s = SCALE as usize;
    let (ow, oh) = (w * s, h * s);
    let mut out = vec![[0u8; 4]; ow * oh];
    let (cw, ch) = (cells.width as usize, cells.height as usize);
    if cw == 0 || ch == 0 {
        return out;
    }
    let mut work = Work::default();
    for down in 0..cells.down as usize {
        for across in 0..cells.across as usize {
            let (x0, y0) = (across * (cw + 1) + 1, down * (ch + 1) + 1);
            if x0 + cw > w || y0 + ch > h {
                continue;
            }
            // The cell's coverage with PAD empty pixels around it.
            let (rw, rh) = (cw + 2 * PAD, ch + 2 * PAD);
            let coverage = |channel: usize| {
                let mut c = vec![0f32; rw * rh];
                for y in 0..ch {
                    for x in 0..cw {
                        c[(y + PAD) * rw + x + PAD] = texels[(y0 + y) * w + x0 + x][channel] as f32 / 255.0;
                    }
                }
                c
            };
            // The cell's texels, with half the gap on each side.
            let half = s / 2;
            let (tx0, ty0) = ((x0 * s).saturating_sub(half), (y0 * s).saturating_sub(half));
            let (tx1, ty1) = (((x0 + cw) * s + half).min(ow), ((y0 + ch) * s + half).min(oh));
            // The reference pixels whose centres are these texels'.
            // (PAD added before the cell's place is taken away: the first cell starts inside the pad.)
            let step = REFERENCE / s;
            let at = |texels: std::ops::Range<usize>, first: usize| -> Vec<usize> { texels.map(|t| t * step + step / 2 + PAD * REFERENCE - first * REFERENCE).collect() };
            let (xs, ys) = (at(tx0..tx1, x0), at(ty0..ty1, y0));
            let outline = work.field(&coverage(3), rw, rh, &xs, &ys);
            let fill = if two { Some(work.field(&coverage(0), rw, rh, &xs, &ys)) } else { None };
            for (n, ty) in (ty0..ty1).enumerate() {
                for (m, tx) in (tx0..tx1).enumerate() {
                    let n = n * xs.len() + m;
                    let a = quantize(outline[n]);
                    let l = fill.as_ref().map_or(a, |f| quantize(f[n]));
                    out[ty * ow + tx] = [l, l, l, a];
                }
            }
        }
    }
    out
}

/// A distance (source pixels, inside positive) as a texel.
fn quantize(d: f32) -> u8 {
    (127.5 + d * (127.5 / SPREAD as f32)).round().clamp(0.0, 255.0) as u8
}

/// Scratch reused across cells.
#[derive(Default)]
struct Work {
    rows: Vec<f32>,
    /// Whether a reference pixel is in the shape.
    shape: Vec<bool>,
    parabolas: Vec<usize>,
    bounds: Vec<f32>,
}

impl Work {
    /// The signed distance (source pixels) of the shape `coverage` (rw x rh) makes, at the reference pixels of the rows
    /// `ys` and the columns `xs`: all the others are only looked at for whether they are in it.
    fn field(&mut self, coverage: &[f32], rw: usize, rh: usize, xs: &[usize], ys: &[usize]) -> Vec<f32> {
        let fw = rw * REFERENCE;
        self.spline(coverage, rw, rh);
        // Squared distances to the nearest pixel outside (for those in) and inside (for those out).
        let inside = self.down_and_up(fw, false, ys);
        let outside = self.down_and_up(fw, true, ys);
        let mut field = Vec::with_capacity(xs.len() * ys.len());
        for (inside, outside) in inside.chunks_exact(fw).zip(outside.chunks_exact(fw)) {
            let mut outside = self.across(outside, xs);
            let inside = self.across(inside, xs);
            for (o, i) in outside.iter_mut().zip(inside) {
                *o = if i > 0.0 { (i.sqrt() - 0.5) / REFERENCE as f32 } else { -(o.sqrt() - 0.5) / REFERENCE as f32 };
            }
            field.append(&mut outside);
        }
        field
    }

    /// The cubic B-spline surface of `coverage` at every reference pixel's centre, one axis at a time, cut at one half.
    fn spline(&mut self, coverage: &[f32], rw: usize, rh: usize) {
        let (fw, fh) = (rw * REFERENCE, rh * REFERENCE);
        let taps: Vec<(isize, [f32; 4])> = (0..REFERENCE).map(weights).collect();
        self.rows.clear();
        for row in coverage.chunks_exact(rw) {
            let at = |x: isize| if x >= 0 && (x as usize) < rw { row[x as usize] } else { 0.0 };
            self.rows.extend((0..fw).map(|q| {
                let (i, w) = taps[q % REFERENCE];
                let i = i + (q / REFERENCE) as isize;
                w[0] * at(i - 1) + w[1] * at(i) + w[2] * at(i + 1) + w[3] * at(i + 2)
            }));
        }
        let none = vec![0.0; fw];
        let row = |y: isize| if y >= 0 && (y as usize) < rh { &self.rows[y as usize * fw..][..fw] } else { &none[..] };
        self.shape.clear();
        for q in 0..fh {
            let (i, w) = taps[q % REFERENCE];
            let i = i + (q / REFERENCE) as isize;
            let four = row(i - 1).iter().zip(row(i)).zip(row(i + 1).iter().zip(row(i + 2)));
            self.shape.extend(four.map(|((a, b), (c, d))| w[0] * a + w[1] * b + w[2] * c + w[3] * d > 0.5));
        }
    }

    /// Of the rows `ys`, each pixel's squared distance to the nearest that is in the shape (or out of it) in its own
    /// column; infinity where there is none. A sweep down and one up, a row at a time.
    fn down_and_up(&self, fw: usize, to: bool, ys: &[usize]) -> Vec<f32> {
        let rows = self.shape.len() / fw;
        let mut out = vec![0.0f32; ys.len() * fw];
        let mut sweep = |order: &mut dyn Iterator<Item = usize>, keep: fn(f32, f32) -> f32| {
            let mut far = vec![f32::INFINITY; fw];
            for y in order {
                for (far, &shape) in far.iter_mut().zip(&self.shape[y * fw..][..fw]) {
                    *far = if shape == to { 0.0 } else { *far + 1.0 };
                }
                if let Ok(n) = ys.binary_search(&y) {
                    out[n * fw..][..fw].iter_mut().zip(&far).for_each(|(out, &far)| *out = keep(*out, far));
                }
            }
        };
        sweep(&mut (0..rows), |_, far| far);
        sweep(&mut (0..rows).rev(), f32::min);
        out.iter_mut().for_each(|d| *d *= *d);
        out
    }

    /// The least of a row's squared distances with the way along the row, at the pixels `xs`: the lower envelope of the
    /// parabolas rooted at `f` (Felzenszwalb and Huttenlocher, "Distance Transforms of Sampled Functions").
    fn across(&mut self, f: &[f32], xs: &[usize]) -> Vec<f32> {
        self.parabolas.clear();
        self.bounds.clear();
        let first = f.iter().position(|&d| d < FAR);
        let Some(first) = first else { return vec![FAR; xs.len()] };
        self.parabolas.push(first);
        self.bounds.push(f32::NEG_INFINITY);
        self.bounds.push(f32::INFINITY);
        for q in first + 1..f.len() {
            if f[q] >= FAR {
                continue;
            }
            loop {
                let v = *self.parabolas.last().unwrap();
                let s = ((f[q] + (q * q) as f32) - (f[v] + (v * v) as f32)) / (2.0 * (q as f32 - v as f32));
                let k = self.parabolas.len() - 1;
                if s <= self.bounds[k] {
                    self.parabolas.pop();
                    self.bounds.pop();
                    if self.parabolas.is_empty() {
                        self.parabolas.push(q);
                        *self.bounds.last_mut().unwrap() = f32::NEG_INFINITY;
                        self.bounds.push(f32::INFINITY);
                        break;
                    }
                } else {
                    *self.bounds.last_mut().unwrap() = s;
                    self.parabolas.push(q);
                    self.bounds.push(f32::INFINITY);
                    break;
                }
            }
        }
        let mut k = 0;
        let least = |&q: &usize| {
            while self.bounds[k + 1] < q as f32 {
                k += 1;
            }
            let v = self.parabolas[k];
            let d = q as f32 - v as f32;
            d * d + f[v]
        };
        xs.iter().map(least).collect()
    }
}

/// The spline's taps for the reference pixel at phase `q` in a source pixel: the first source pixel it reads (less
/// one) relative to that pixel and its four weights.
fn weights(q: usize) -> (isize, [f32; 4]) {
    // The reference pixel's centre in source texel coordinates (texel i's centre at i).
    let p = (q as f32 + 0.5) / REFERENCE as f32 - 0.5;
    let i = p.floor();
    let f = p - i;
    let w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
    let w1 = (4.0 + f * f * (3.0 * f - 6.0)) / 6.0;
    let w3 = f * f * f / 6.0;
    let w2 = 1.0 - w0 - w1 - w3;
    (i as isize, [w0, w1, w2, w3])
}

#[cfg(test)]
mod tests {
    use super::*;

    // One 8x8 cell (a 4x4 square of full coverage in its middle) in a 16x16 sheet; a second cell beside it empty.
    fn square(intensity: u8) -> (Vec<[u8; 4]>, Cells) {
        let mut t = vec![[0u8; 4]; 16 * 16];
        for y in 3..7 {
            for x in 3..7 {
                t[y * 16 + x] = [intensity, intensity, intensity, 255];
            }
        }
        (t, Cells { width: 6, height: 6, across: 2, down: 2 })
    }

    #[test]
    fn a_square_is_inside_above_the_middle() {
        let (t, cells) = square(255);
        let out = sheet(&t, 16, 16, cells, false);
        let at = |x: usize, y: usize| out[y * 32 + x][3];
        // The square spans source pixels 3-6 (texels 6-13): its centre is deep inside, far outside is zero.
        assert!(at(10, 10) > 200, "{}", at(10, 10));
        assert_eq!(at(1, 10), 0);
        // Across its edge the field falls through the middle.
        assert!(at(7, 10) > 128 && at(4, 10) < 128, "{} {}", at(7, 10), at(4, 10));
        // The other cells (empty) stay outside.
        assert_eq!(out[10 * 32 + 26][3], 0);
        // One field: every channel the same.
        assert!(out.iter().all(|p| p[0] == p[3] && p[1] == p[3] && p[2] == p[3]));
    }

    #[test]
    fn two_fields_keep_the_fill_apart_from_the_outline() {
        let (t, cells) = square(0);
        let out = sheet(&t, 16, 16, cells, true);
        // A black fill: the fill's field is outside everywhere, the outline's is the square.
        assert_eq!(out[10 * 32 + 10][0], 0);
        assert!(out[10 * 32 + 10][3] > 200);
    }

    #[test]
    fn texel_centres_land_on_reference_pixels() {
        assert_eq!(REFERENCE % SCALE as usize, 0);
        assert_eq!((REFERENCE / SCALE as usize) % 2, 1);
    }

    /// Bit for bit what the distances to every pixel say, on letters of every kind: slants, rings, dust, all ink and none.
    #[test]
    fn the_field_is_the_nearest_pixels() {
        let (rw, rh) = (9 + 2 * PAD, 7 + 2 * PAD);
        let (fw, fh) = (rw * REFERENCE, rh * REFERENCE);
        let xs: Vec<usize> = (0..fw).skip(3).step_by(17).collect();
        let ys: Vec<usize> = (0..fh).skip(5).step_by(13).collect();
        let mut work = Work::default();
        for letter in 0..7 {
            let ink = |x: usize, y: usize| match letter {
                0 => 0.0,
                1 => 1.0,
                2 => f32::from(u8::from(x > y)),
                3 => ((x as f32 - 4.0).hypot(y as f32 - 3.0) - 2.0).abs().min(1.0),
                4 => (x * 7919 + y * 104_729) as f32 % 97.0 / 96.0,
                5 => f32::from(u8::from((x, y) == (4, 3))),
                _ => x as f32 / 8.0,
            };
            let mut coverage = vec![0.0; rw * rh];
            (0..7 * 9).for_each(|n| coverage[(n / 9 + PAD) * rw + n % 9 + PAD] = ink(n % 9, n / 9));
            let at = |x: isize, y: isize| if (0..rw as isize).contains(&x) && (0..rh as isize).contains(&y) { coverage[y as usize * rw + x as usize] } else { 0.0 };
            let four = |q: usize, of: &dyn Fn(isize) -> f32| {
                let ((i, w), p) = (weights(q % REFERENCE), (q / REFERENCE) as isize);
                w[0] * of(i + p - 1) + w[1] * of(i + p) + w[2] * of(i + p + 1) + w[3] * of(i + p + 2)
            };
            let shape: Vec<bool> = (0..fw * fh).map(|n| four(n / fw, &|y| four(n % fw, &|x| at(x, y))) > 0.5).collect();
            let nearest = |x: usize, y: usize, to: bool| {
                let off = |n: usize| (n % fw).abs_diff(x).pow(2) + (n / fw).abs_diff(y).pow(2);
                (0..fw * fh).filter(|&n| shape[n] == to).map(off).min().map_or(FAR, |d| d as f32)
            };
            let field = work.field(&coverage, rw, rh, &xs, &ys);
            for (n, got) in field.into_iter().enumerate() {
                let (x, y) = (xs[n % xs.len()], ys[n / xs.len()]);
                let inside = shape[y * fw + x];
                let d = (nearest(x, y, !inside).sqrt() - 0.5) / REFERENCE as f32;
                assert_eq!(got.to_bits(), if inside { d } else { -d }.to_bits(), "letter {letter}, pixel {x} {y}");
            }
        }
    }
}
