use egui::epaint::Vertex;
use egui::{ClippedPrimitive, Color32, ImageData, Mesh, Rect, TextureId, TexturesDelta};
use std::collections::HashMap;

struct Texture {
    width: usize,
    height: usize,
    /// Premultiplied sRGBA pixels as [r, g, b, a].
    pixels: Vec<[u8; 4]>,
}

impl Texture {
    #[inline]
    fn sample_bilinear(&self, u: f32, v: f32) -> [u8; 4] {
        if self.width == 0 || self.height == 0 {
            return [255, 255, 255, 255];
        }
        let x = u.clamp(0.0, 1.0) * (self.width as f32 - 1.0);
        let y = v.clamp(0.0, 1.0) * (self.height as f32 - 1.0);
        let x0 = x as usize;
        let y0 = y as usize;
        let x1 = (x0 + 1).min(self.width - 1);
        let y1 = (y0 + 1).min(self.height - 1);
        let fx = x - x0 as f32;
        let fy = y - y0 as f32;

        let p00 = self.pixels[y0 * self.width + x0];
        let p10 = self.pixels[y0 * self.width + x1];
        let p01 = self.pixels[y1 * self.width + x0];
        let p11 = self.pixels[y1 * self.width + x1];

        let w00 = (1.0 - fx) * (1.0 - fy);
        let w10 = fx * (1.0 - fy);
        let w01 = (1.0 - fx) * fy;
        let w11 = fx * fy;

        [
            (p00[0] as f32 * w00 + p10[0] as f32 * w10 + p01[0] as f32 * w01 + p11[0] as f32 * w11 + 0.5) as u8,
            (p00[1] as f32 * w00 + p10[1] as f32 * w10 + p01[1] as f32 * w01 + p11[1] as f32 * w11 + 0.5) as u8,
            (p00[2] as f32 * w00 + p10[2] as f32 * w10 + p01[2] as f32 * w01 + p11[2] as f32 * w11 + 0.5) as u8,
            (p00[3] as f32 * w00 + p10[3] as f32 * w10 + p01[3] as f32 * w01 + p11[3] as f32 * w11 + 0.5) as u8,
        ]
    }
}

/// Fast pure-Rust software rasterizer for `egui::ClippedPrimitive` into a native-endian
/// `CAIRO_FORMAT_ARGB32` (`(a << 24) | (r << 16) | (g << 8) | b`) premultiplied pixel buffer.
pub struct EguiSoftwareRasterizer {
    textures: HashMap<TextureId, Texture>,
    pub width: usize,
    pub height: usize,
    pub buffer: Vec<u32>,
}

impl EguiSoftwareRasterizer {
    pub fn new() -> Self {
        Self {
            textures: HashMap::new(),
            width: 0,
            height: 0,
            buffer: Vec::new(),
        }
    }

    pub fn apply_textures(&mut self, delta: &TexturesDelta) {
        for (id, image_delta) in &delta.set {
            let ([w, h], src_pixels): ([usize; 2], Vec<[u8; 4]>) = match &image_delta.image {
                ImageData::Color(img) => (img.size, img.pixels.iter().map(|c| c.to_array()).collect()),
                ImageData::Font(font) => (font.size, font.srgba_pixels(None).map(|c| c.to_array()).collect()),
            };

            if let Some(pos) = image_delta.pos {
                if let Some(tex) = self.textures.get_mut(id) {
                    for row in 0..h {
                        let dy = pos[1] + row;
                        if dy >= tex.height {
                            break;
                        }
                        for col in 0..w {
                            let dx = pos[0] + col;
                            if dx >= tex.width {
                                break;
                            }
                            tex.pixels[dy * tex.width + dx] = src_pixels[row * w + col];
                        }
                    }
                }
            } else {
                self.textures.insert(
                    *id,
                    Texture {
                        width: w,
                        height: h,
                        pixels: src_pixels,
                    },
                );
            }
        }
        for id in &delta.free {
            self.textures.remove(id);
        }
    }

    pub fn render(
        &mut self,
        width: usize,
        height: usize,
        pixels_per_point: f32,
        clear_color: Color32,
        primitives: &[ClippedPrimitive],
    ) {
        if width == 0 || height == 0 {
            self.width = 0;
            self.height = 0;
            self.buffer.clear();
            return;
        }
        if self.width != width || self.height != height {
            self.width = width;
            self.height = height;
            self.buffer.resize(width * height, 0);
        }

        let [cr, cg, cb, ca] = clear_color.to_array();
        self.buffer.fill(pack_argb32(cr, cg, cb, ca));

        for prim in primitives {
            if let egui::epaint::Primitive::Mesh(mesh) = &prim.primitive {
                self.draw_mesh(mesh, prim.clip_rect, pixels_per_point);
            }
        }
    }

    fn draw_mesh(&mut self, mesh: &Mesh, clip_rect: Rect, ppp: f32) {
        if mesh.indices.len() < 3 || mesh.vertices.is_empty() {
            return;
        }
        let clip_x0 = ((clip_rect.min.x * ppp).floor() as i32).clamp(0, self.width as i32);
        let clip_y0 = ((clip_rect.min.y * ppp).floor() as i32).clamp(0, self.height as i32);
        let clip_x1 = ((clip_rect.max.x * ppp).ceil() as i32).clamp(0, self.width as i32);
        let clip_y1 = ((clip_rect.max.y * ppp).ceil() as i32).clamp(0, self.height as i32);
        if clip_x1 <= clip_x0 || clip_y1 <= clip_y0 {
            return;
        }

        let tex = self.textures.get(&mesh.texture_id);
        let mut idx = 0usize;
        while idx + 3 <= mesh.indices.len() {
            // Try axis-aligned quad fast path on pairs of triangles (covers >90% of ImGui UI:
            // all panels, buttons, frames, separators, and font glyph quads).
            if idx + 6 <= mesh.indices.len() {
                if let Some(quad) = detect_axis_aligned_flat_quad(&mesh.vertices, &mesh.indices[idx..idx + 6], ppp) {
                    if quad.untextured {
                        fill_solid_rect(
                            &mut self.buffer,
                            self.width,
                            quad.x0,
                            quad.y0,
                            quad.x1,
                            quad.y1,
                            clip_x0,
                            clip_y0,
                            clip_x1,
                            clip_y1,
                            quad.color,
                        );
                    } else if let Some(t) = tex {
                        fill_textured_rect(
                            &mut self.buffer,
                            self.width,
                            quad.x0,
                            quad.y0,
                            quad.x1,
                            quad.y1,
                            quad.u0,
                            quad.v0,
                            quad.u1,
                            quad.v1,
                            clip_x0,
                            clip_y0,
                            clip_x1,
                            clip_y1,
                            quad.color,
                            t,
                        );
                    }
                    idx += 6;
                    continue;
                }
            }

            let v0 = mesh.vertices[mesh.indices[idx] as usize];
            let v1 = mesh.vertices[mesh.indices[idx + 1] as usize];
            let v2 = mesh.vertices[mesh.indices[idx + 2] as usize];
            rasterize_triangle(
                &mut self.buffer,
                self.width,
                v0,
                v1,
                v2,
                ppp,
                clip_x0,
                clip_y0,
                clip_x1,
                clip_y1,
                tex,
            );
            idx += 3;
        }
    }
}

struct AxisAlignedQuad {
    x0: f32,
    y0: f32,
    x1: f32,
    y1: f32,
    u0: f32,
    v0: f32,
    u1: f32,
    v1: f32,
    color: [u8; 4],
    untextured: bool,
}

#[inline]
fn detect_axis_aligned_flat_quad(verts: &[Vertex], tri_pair: &[u32], ppp: f32) -> Option<AxisAlignedQuad> {
    // Standard egui quad pattern: 4 unique vertices referenced by 6 indices (2 triangles).
    let a = verts[tri_pair[0] as usize];
    let b = verts[tri_pair[1] as usize];
    let c = verts[tri_pair[2] as usize];
    let d_idx = [tri_pair[3], tri_pair[4], tri_pair[5]]
        .into_iter()
        .find(|&i| i != tri_pair[0] && i != tri_pair[1] && i != tri_pair[2])?;
    let d = verts[d_idx as usize];

    let col = a.color.to_array();
    if b.color.to_array() != col || c.color.to_array() != col || d.color.to_array() != col {
        return None;
    }

    let pts = [a, b, c, d];
    let mut x0 = f32::INFINITY;
    let mut y0 = f32::INFINITY;
    let mut x1 = f32::NEG_INFINITY;
    let mut y1 = f32::NEG_INFINITY;
    for v in &pts {
        x0 = x0.min(v.pos.x);
        y0 = y0.min(v.pos.y);
        x1 = x1.max(v.pos.x);
        y1 = y1.max(v.pos.y);
    }
    if (x1 - x0) <= 1e-4 || (y1 - y0) <= 1e-4 {
        return None;
    }

    // Confirm all 4 corners lie exactly on the bounding box corners (axis-aligned rectangle)
    // and check whether UV coordinates are untextured or linearly aligned with (x, y).
    let eps = 1e-3;
    let mut corners = [None::<Vertex>; 4]; // TL, TR, BL, BR
    for v in pts {
        let left = (v.pos.x - x0).abs() <= eps;
        let right = (v.pos.x - x1).abs() <= eps;
        let top = (v.pos.y - y0).abs() <= eps;
        let bottom = (v.pos.y - y1).abs() <= eps;
        let slot = match (left, right, top, bottom) {
            (true, false, true, false) => 0,
            (false, true, true, false) => 1,
            (true, false, false, true) => 2,
            (false, true, false, true) => 3,
            _ => return None,
        };
        if corners[slot].is_some() {
            return None;
        }
        corners[slot] = Some(v);
    }
    let tl = corners[0]?;
    let tr = corners[1]?;
    let bl = corners[2]?;
    let br = corners[3]?;

    let untextured = tl.uv == egui::pos2(0.0, 0.0)
        && tr.uv == egui::pos2(0.0, 0.0)
        && bl.uv == egui::pos2(0.0, 0.0)
        && br.uv == egui::pos2(0.0, 0.0);

    if !untextured {
        // Ensure non-rotated UVs: tl.u == bl.u, tr.u == br.u, tl.v == tr.v, bl.v == br.v
        if (tl.uv.x - bl.uv.x).abs() > 1e-5
            || (tr.uv.x - br.uv.x).abs() > 1e-5
            || (tl.uv.y - tr.uv.y).abs() > 1e-5
            || (bl.uv.y - br.uv.y).abs() > 1e-5
        {
            return None;
        }
    }

    Some(AxisAlignedQuad {
        x0: x0 * ppp,
        y0: y0 * ppp,
        x1: x1 * ppp,
        y1: y1 * ppp,
        u0: tl.uv.x,
        v0: tl.uv.y,
        u1: br.uv.x,
        v1: br.uv.y,
        color: col,
        untextured,
    })
}

#[allow(clippy::too_many_arguments)]
#[inline]
fn fill_solid_rect(
    buffer: &mut [u32],
    width: usize,
    x0: f32,
    y0: f32,
    x1: f32,
    y1: f32,
    clip_x0: i32,
    clip_y0: i32,
    clip_x1: i32,
    clip_y1: i32,
    color: [u8; 4],
) {
    let [sr, sg, sb, sa] = color;
    if sa == 0 && sr == 0 && sg == 0 && sb == 0 {
        return;
    }
    let ix0 = ((x0 - 0.5).ceil() as i32).max(clip_x0);
    let iy0 = ((y0 - 0.5).ceil() as i32).max(clip_y0);
    let ix1 = ((x1 - 0.5).ceil() as i32).min(clip_x1);
    let iy1 = ((y1 - 0.5).ceil() as i32).min(clip_y1);
    if ix1 <= ix0 || iy1 <= iy0 {
        return;
    }

    if sa == 255 {
        let px = pack_argb32(sr, sg, sb, 255);
        for py in iy0..iy1 {
            let start = (py as usize) * width + ix0 as usize;
            let end = (py as usize) * width + ix1 as usize;
            buffer[start..end].fill(px);
        }
    } else {
        for py in iy0..iy1 {
            let start = (py as usize) * width + ix0 as usize;
            let end = (py as usize) * width + ix1 as usize;
            for dst in &mut buffer[start..end] {
                *dst = blend_over_u32(*dst, sr, sg, sb, sa);
            }
        }
    }
}

#[allow(clippy::too_many_arguments)]
#[inline]
fn fill_textured_rect(
    buffer: &mut [u32],
    width: usize,
    x0: f32,
    y0: f32,
    x1: f32,
    y1: f32,
    u0: f32,
    v0: f32,
    u1: f32,
    v1: f32,
    clip_x0: i32,
    clip_y0: i32,
    clip_x1: i32,
    clip_y1: i32,
    color: [u8; 4],
    tex: &Texture,
) {
    let [vr, vg, vb, va] = color;
    if va == 0 && vr == 0 && vg == 0 && vb == 0 {
        return;
    }
    let ix0 = ((x0 - 0.5).ceil() as i32).max(clip_x0);
    let iy0 = ((y0 - 0.5).ceil() as i32).max(clip_y0);
    let ix1 = ((x1 - 0.5).ceil() as i32).min(clip_x1);
    let iy1 = ((y1 - 0.5).ceil() as i32).min(clip_y1);
    if ix1 <= ix0 || iy1 <= iy0 {
        return;
    }

    let du_dx = (u1 - u0) / (x1 - x0);
    let dv_dy = (v1 - v0) / (y1 - y0);
    let start_u = u0 + ((ix0 as f32 + 0.5) - x0) * du_dx;

    for py in iy0..iy1 {
        let v = v0 + ((py as f32 + 0.5) - y0) * dv_dy;
        let row_off = (py as usize) * width;
        let mut u = start_u;
        for px in ix0..ix1 {
            let tp = tex.sample_bilinear(u, v);
            let sa = mul_u8(va, tp[3]);
            if sa != 0 {
                let sr = mul_u8(vr, tp[0]);
                let sg = mul_u8(vg, tp[1]);
                let sb = mul_u8(vb, tp[2]);
                let dst = &mut buffer[row_off + px as usize];
                if sa == 255 {
                    *dst = pack_argb32(sr, sg, sb, 255);
                } else {
                    *dst = blend_over_u32(*dst, sr, sg, sb, sa);
                }
            }
            u += du_dx;
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn rasterize_triangle(
    buffer: &mut [u32],
    width: usize,
    v0: Vertex,
    v1: Vertex,
    v2: Vertex,
    ppp: f32,
    clip_x0: i32,
    clip_y0: i32,
    clip_x1: i32,
    clip_y1: i32,
    tex: Option<&Texture>,
) {
    let x0 = v0.pos.x * ppp;
    let y0 = v0.pos.y * ppp;
    let x1 = v1.pos.x * ppp;
    let y1 = v1.pos.y * ppp;
    let x2 = v2.pos.x * ppp;
    let y2 = v2.pos.y * ppp;

    let min_x = (x0.min(x1).min(x2).floor() as i32).max(clip_x0);
    let max_x = (x0.max(x1).max(x2).ceil() as i32).min(clip_x1);
    let min_y = (y0.min(y1).min(y2).floor() as i32).max(clip_y0);
    let max_y = (y0.max(y1).max(y2).ceil() as i32).min(clip_y1);
    if max_x <= min_x || max_y <= min_y {
        return;
    }

    let area = edge(x0, y0, x1, y1, x2, y2);
    if area.abs() < 1e-5 {
        return;
    }
    let inv_area = 1.0 / area;

    // Incremental barycentric step deltas per pixel in X and Y
    let dw0_dx = (y2 - y1) * inv_area;
    let dw0_dy = (x1 - x2) * inv_area;
    let dw1_dx = (y0 - y2) * inv_area;
    let dw1_dy = (x2 - x0) * inv_area;

    let start_fx = min_x as f32 + 0.5;
    let start_fy = min_y as f32 + 0.5;
    let mut row_w0 = edge(x1, y1, x2, y2, start_fx, start_fy) * inv_area;
    let mut row_w1 = edge(x2, y2, x0, y0, start_fx, start_fy) * inv_area;

    let c0 = v0.color.to_array();
    let c1 = v1.color.to_array();
    let c2 = v2.color.to_array();
    let flat_color = c0 == c1 && c1 == c2;
    let untextured = v0.uv == egui::pos2(0.0, 0.0)
        && v1.uv == egui::pos2(0.0, 0.0)
        && v2.uv == egui::pos2(0.0, 0.0);

    for py in min_y..max_y {
        let row_off = (py as usize) * width;
        let mut w0 = row_w0;
        let mut w1 = row_w1;
        for px in min_x..max_x {
            let w2 = 1.0 - w0 - w1;
            if w0 >= -1e-4 && w1 >= -1e-4 && w2 >= -1e-4 {
                let (vr, vg, vb, va) = if flat_color {
                    (c0[0], c0[1], c0[2], c0[3])
                } else {
                    (
                        (c0[0] as f32 * w0 + c1[0] as f32 * w1 + c2[0] as f32 * w2 + 0.5).clamp(0.0, 255.0) as u8,
                        (c0[1] as f32 * w0 + c1[1] as f32 * w1 + c2[1] as f32 * w2 + 0.5).clamp(0.0, 255.0) as u8,
                        (c0[2] as f32 * w0 + c1[2] as f32 * w1 + c2[2] as f32 * w2 + 0.5).clamp(0.0, 255.0) as u8,
                        (c0[3] as f32 * w0 + c1[3] as f32 * w1 + c2[3] as f32 * w2 + 0.5).clamp(0.0, 255.0) as u8,
                    )
                };

                let (sr, sg, sb, sa) = if untextured {
                    (vr, vg, vb, va)
                } else if let Some(t) = tex {
                    let u = v0.uv.x * w0 + v1.uv.x * w1 + v2.uv.x * w2;
                    let v = v0.uv.y * w0 + v1.uv.y * w1 + v2.uv.y * w2;
                    let tp = t.sample_bilinear(u, v);
                    (mul_u8(vr, tp[0]), mul_u8(vg, tp[1]), mul_u8(vb, tp[2]), mul_u8(va, tp[3]))
                } else {
                    (vr, vg, vb, va)
                };

                if sa != 0 || sr != 0 || sg != 0 || sb != 0 {
                    let dst = &mut buffer[row_off + px as usize];
                    if sa == 255 {
                        *dst = pack_argb32(sr, sg, sb, 255);
                    } else {
                        *dst = blend_over_u32(*dst, sr, sg, sb, sa);
                    }
                }
            }
            w0 += dw0_dx;
            w1 += dw1_dx;
        }
        row_w0 += dw0_dy;
        row_w1 += dw1_dy;
    }
}

#[inline(always)]
pub fn pack_argb32(r: u8, g: u8, b: u8, a: u8) -> u32 {
    ((a as u32) << 24) | ((r as u32) << 16) | ((g as u32) << 8) | (b as u32)
}

#[inline(always)]
fn blend_over_u32(dst: u32, sr: u8, sg: u8, sb: u8, sa: u8) -> u32 {
    let inv_a = 255u32 - sa as u32;
    let db = dst & 0xff;
    let dg = (dst >> 8) & 0xff;
    let dr = (dst >> 16) & 0xff;
    let da = (dst >> 24) & 0xff;
    let ob = (sb as u32 + ((db * inv_a + 127) / 255)).min(255);
    let og = (sg as u32 + ((dg * inv_a + 127) / 255)).min(255);
    let or = (sr as u32 + ((dr * inv_a + 127) / 255)).min(255);
    let oa = (sa as u32 + ((da * inv_a + 127) / 255)).min(255);
    (oa << 24) | (or << 16) | (og << 8) | ob
}

#[inline(always)]
fn edge(ax: f32, ay: f32, bx: f32, by: f32, cx: f32, cy: f32) -> f32 {
    (cx - ax) * (by - ay) - (cy - ay) * (bx - ax)
}

#[inline(always)]
fn mul_u8(a: u8, b: u8) -> u8 {
    ((a as u16 * b as u16 + 127) / 255) as u8
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rasterizer_fast_quad_and_gouraud_triangle() {
        let mut rast = EguiSoftwareRasterizer::new();
        let mut mesh = Mesh::default();
        let red = Color32::from_rgb(200, 40, 20);
        mesh.colored_vertex(egui::pos2(2.0, 2.0), red);
        mesh.colored_vertex(egui::pos2(10.0, 2.0), red);
        mesh.colored_vertex(egui::pos2(10.0, 10.0), red);
        mesh.colored_vertex(egui::pos2(2.0, 10.0), red);
        mesh.add_triangle(0, 1, 2);
        mesh.add_triangle(0, 2, 3);
        let prim = ClippedPrimitive {
            clip_rect: Rect::from_min_max(egui::pos2(0.0, 0.0), egui::pos2(16.0, 16.0)),
            primitive: egui::epaint::Primitive::Mesh(mesh),
        };
        rast.render(16, 16, 1.0, Color32::from_rgb(15, 15, 15), &[prim]);
        assert_eq!(rast.buffer[5 * 16 + 5], pack_argb32(200, 40, 20, 255));
        assert_eq!(rast.buffer[0], pack_argb32(15, 15, 15, 255));

        // Gouraud-shaded single triangle (exercises incremental barycentric path)
        let mut gmesh = Mesh::default();
        gmesh.colored_vertex(egui::pos2(1.0, 1.0), Color32::from_rgb(255, 0, 0));
        gmesh.colored_vertex(egui::pos2(15.0, 1.0), Color32::from_rgb(0, 255, 0));
        gmesh.colored_vertex(egui::pos2(1.0, 15.0), Color32::from_rgb(0, 0, 255));
        gmesh.add_triangle(0, 1, 2);
        let gprim = ClippedPrimitive {
            clip_rect: Rect::from_min_max(egui::pos2(0.0, 0.0), egui::pos2(16.0, 16.0)),
            primitive: egui::epaint::Primitive::Mesh(gmesh),
        };
        rast.render(16, 16, 1.0, Color32::from_rgb(15, 15, 15), &[gprim]);
        // Center of triangle (5, 5) must have interpolated non-background color
        assert_ne!(rast.buffer[5 * 16 + 5], pack_argb32(15, 15, 15, 255));
        // Outside triangle (14, 14) stays background
        assert_eq!(rast.buffer[14 * 16 + 14], pack_argb32(15, 15, 15, 255));
    }
}
