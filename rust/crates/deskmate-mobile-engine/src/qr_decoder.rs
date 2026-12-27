//! Pure-Rust ISO/IEC 18004 QR Code decoder (Versions 1..16, ECC L/M/Q/H).
//!
//! 1:1 port of `apps/android-client/app/src/main/cpp/qr_decoder.hpp` and
//! `qr_decoder.cpp` with zero external crate dependencies.

// ==================== GF(256) with primitive poly 0x11D ====================
struct GfTables {
    exp: [u8; 512],
    log: [u8; 256],
}

impl GfTables {
    const fn new() -> Self {
        let mut exp = [0u8; 512];
        let mut log = [0u8; 256];
        let mut x: usize = 1;
        let mut i: usize = 0;
        while i < 255 {
            exp[i] = x as u8;
            exp[i + 255] = x as u8;
            log[x] = i as u8;
            x <<= 1;
            if (x & 0x100) != 0 {
                x ^= 0x11D;
            }
            i += 1;
        }
        log[0] = 0;
        Self { exp, log }
    }

    #[inline]
    const fn mul(&self, a: u8, b: u8) -> u8 {
        if a == 0 || b == 0 {
            0
        } else {
            self.exp[self.log[a as usize] as usize + self.log[b as usize] as usize]
        }
    }

    #[inline]
    const fn inv(&self, a: u8) -> u8 {
        self.exp[255 - self.log[a as usize] as usize]
    }
}

const GF: GfTables = GfTables::new();

fn rs_decode_clean(data: &mut [u8], n_ec: usize) -> bool {
    let n = data.len();
    if n_ec == 0 || n <= n_ec {
        return false;
    }

    // Syndromes S_i = C(alpha^i), i = 0 .. n_ec - 1
    let mut synd = vec![0u8; n_ec];
    let mut has_error = false;
    for (i, s) in synd.iter_mut().enumerate() {
        let x = GF.exp[i];
        let mut val = 0u8;
        for &byte in data.iter() {
            val = GF.mul(val, x) ^ byte;
        }
        *s = val;
        if val != 0 {
            has_error = true;
        }
    }
    if !has_error {
        return true;
    }

    // Berlekamp-Massey: polynomials stored low-degree first.
    let mut c = vec![1u8];
    let mut b_poly = vec![1u8];
    let mut l: usize = 0;
    let mut m: usize = 1;
    let mut b: u8 = 1;

    for n_iter in 0..n_ec {
        let mut d = synd[n_iter];
        for i in 1..=l {
            d ^= GF.mul(c[i], synd[n_iter - i]);
        }
        if d == 0 {
            m += 1;
        } else if 2 * l <= n_iter {
            let t = c.clone();
            let coef = GF.mul(d, GF.inv(b));
            if c.len() < b_poly.len() + m {
                c.resize(b_poly.len() + m, 0);
            }
            for (i, &bp) in b_poly.iter().enumerate() {
                c[i + m] ^= GF.mul(coef, bp);
            }
            l = n_iter + 1 - l;
            b_poly = t;
            b = d;
            m = 1;
        } else {
            let coef = GF.mul(d, GF.inv(b));
            if c.len() < b_poly.len() + m {
                c.resize(b_poly.len() + m, 0);
            }
            for (i, &bp) in b_poly.iter().enumerate() {
                c[i + m] ^= GF.mul(coef, bp);
            }
            m += 1;
        }
    }

    while let Some(&last) = c.last() {
        if last == 0 {
            let _ = c.pop();
        } else {
            break;
        }
    }
    if c.len() <= 1 {
        return false;
    }
    let num_errors = c.len() - 1;
    if num_errors * 2 > n_ec {
        return false;
    }

    // Chien search
    let mut err_pos = Vec::with_capacity(num_errors);
    let mut err_inv_x = Vec::with_capacity(num_errors);
    for pos in 0..n {
        let power = n - 1 - pos;
        let inv_x = GF.exp[(255 - (power % 255)) % 255];
        let mut eval = 0u8;
        for &coef in c.iter().rev() {
            eval = GF.mul(eval, inv_x) ^ coef;
        }
        if eval == 0 {
            err_pos.push(pos);
            err_inv_x.push(inv_x);
        }
    }
    if err_pos.len() != num_errors {
        return false;
    }

    // Error evaluator Omega(x) = (S(x) * C(x)) mod x^n_ec
    let mut omega = vec![0u8; n_ec];
    for (i, &si) in synd.iter().enumerate() {
        for (j, &cj) in c.iter().enumerate() {
            if i + j < n_ec {
                omega[i + j] ^= GF.mul(si, cj);
            }
        }
    }

    // Forney algorithm (FCR = 0)
    for k in 0..num_errors {
        let inv_x = err_inv_x[k];
        let mut num = 0u8;
        for &oi in omega.iter().rev() {
            num = GF.mul(num, inv_x) ^ oi;
        }
        let mut den = 0u8;
        let inv_x2 = GF.mul(inv_x, inv_x);
        let mut i = ((c.len() - 1) | 1) as isize;
        while i >= 1 {
            let idx = i as usize;
            if idx < c.len() {
                den = GF.mul(den, inv_x2) ^ c[idx];
            }
            i -= 2;
        }
        if den == 0 {
            return false;
        }
        let x_k = GF.inv(inv_x);
        let mag = GF.mul(x_k, GF.mul(num, GF.inv(den)));
        data[err_pos[k]] ^= mag;
    }

    // Re-verify all syndromes are 0
    for &x in GF.exp.iter().take(n_ec) {
        let mut val = 0u8;
        for &byte in data.iter() {
            val = GF.mul(val, x) ^ byte;
        }
        if val != 0 {
            return false;
        }
    }
    true
}

// ==================== ISO 18004 Metadata Tables (V1..V16) ====================
#[derive(Clone, Copy)]
struct EcBlockSpec {
    ec_per_block: u8,
    g1_blocks: u8,
    g1_data: u8,
    g2_blocks: u8,
    g2_data: u8,
}

const fn spec(
    ec_per_block: u8,
    g1_blocks: u8,
    g1_data: u8,
    g2_blocks: u8,
    g2_data: u8,
) -> EcBlockSpec {
    EcBlockSpec {
        ec_per_block,
        g1_blocks,
        g1_data,
        g2_blocks,
        g2_data,
    }
}

const BLOCK_TABLE: [[EcBlockSpec; 4]; 16] = [
    // V1
    [
        spec(7, 1, 19, 0, 0),
        spec(10, 1, 16, 0, 0),
        spec(13, 1, 13, 0, 0),
        spec(17, 1, 9, 0, 0),
    ],
    // V2
    [
        spec(10, 1, 34, 0, 0),
        spec(16, 1, 28, 0, 0),
        spec(22, 1, 22, 0, 0),
        spec(28, 1, 16, 0, 0),
    ],
    // V3
    [
        spec(15, 1, 55, 0, 0),
        spec(26, 1, 44, 0, 0),
        spec(18, 2, 17, 0, 0),
        spec(22, 2, 13, 0, 0),
    ],
    // V4
    [
        spec(20, 1, 80, 0, 0),
        spec(18, 2, 32, 0, 0),
        spec(26, 2, 24, 0, 0),
        spec(16, 4, 9, 0, 0),
    ],
    // V5
    [
        spec(26, 1, 108, 0, 0),
        spec(24, 2, 43, 0, 0),
        spec(18, 2, 15, 2, 16),
        spec(22, 2, 11, 2, 12),
    ],
    // V6
    [
        spec(18, 2, 68, 0, 0),
        spec(16, 4, 27, 0, 0),
        spec(24, 4, 19, 0, 0),
        spec(28, 4, 15, 0, 0),
    ],
    // V7
    [
        spec(20, 2, 78, 0, 0),
        spec(18, 4, 31, 0, 0),
        spec(18, 2, 14, 4, 15),
        spec(26, 4, 13, 1, 14),
    ],
    // V8
    [
        spec(24, 2, 97, 0, 0),
        spec(22, 2, 38, 2, 39),
        spec(22, 4, 18, 2, 19),
        spec(26, 4, 14, 2, 15),
    ],
    // V9
    [
        spec(30, 2, 116, 0, 0),
        spec(22, 3, 36, 2, 37),
        spec(20, 4, 16, 4, 17),
        spec(24, 4, 12, 4, 13),
    ],
    // V10
    [
        spec(18, 2, 68, 2, 69),
        spec(26, 4, 43, 1, 44),
        spec(24, 6, 19, 2, 20),
        spec(28, 6, 15, 2, 16),
    ],
    // V11
    [
        spec(20, 4, 81, 0, 0),
        spec(30, 1, 50, 4, 51),
        spec(28, 4, 22, 4, 23),
        spec(24, 3, 12, 8, 13),
    ],
    // V12
    [
        spec(24, 2, 92, 2, 93),
        spec(22, 6, 36, 2, 37),
        spec(26, 4, 20, 6, 21),
        spec(28, 7, 14, 4, 15),
    ],
    // V13
    [
        spec(26, 4, 107, 0, 0),
        spec(22, 8, 37, 1, 38),
        spec(24, 8, 20, 4, 21),
        spec(22, 12, 11, 4, 12),
    ],
    // V14
    [
        spec(30, 3, 115, 1, 116),
        spec(24, 4, 40, 5, 41),
        spec(20, 11, 16, 5, 17),
        spec(24, 11, 12, 5, 13),
    ],
    // V15
    [
        spec(22, 5, 87, 1, 88),
        spec(24, 5, 41, 5, 42),
        spec(30, 5, 24, 7, 25),
        spec(24, 11, 12, 7, 13),
    ],
    // V16
    [
        spec(24, 5, 98, 1, 99),
        spec(28, 7, 45, 3, 46),
        spec(24, 15, 19, 2, 20),
        spec(30, 3, 15, 13, 16),
    ],
];

const ALIGN_COORDS: [[u8; 5]; 16] = [
    [0, 0, 0, 0, 0],    // V1
    [6, 18, 0, 0, 0],   // V2
    [6, 22, 0, 0, 0],   // V3
    [6, 26, 0, 0, 0],   // V4
    [6, 30, 0, 0, 0],   // V5
    [6, 34, 0, 0, 0],   // V6
    [6, 22, 38, 0, 0],  // V7
    [6, 24, 42, 0, 0],  // V8
    [6, 26, 46, 0, 0],  // V9
    [6, 28, 50, 0, 0],  // V10
    [6, 30, 54, 0, 0],  // V11
    [6, 32, 58, 0, 0],  // V12
    [6, 34, 62, 0, 0],  // V13
    [6, 26, 46, 66, 0], // V14
    [6, 26, 48, 70, 0], // V15
    [6, 26, 50, 74, 0], // V16
];

fn encode_format_bits(data5: u32) -> u16 {
    let mut d = data5 << 10;
    for i in (10..=14).rev() {
        if (d & (1 << i)) != 0 {
            d ^= 0x537 << (i - 10);
        }
    }
    (((data5 << 10) | d) ^ 0x5412) as u16
}

fn decode_format_info(raw1: u16, raw2: u16) -> Option<(usize, u8)> {
    let mut best_diff = 4u32;
    let mut best_data: Option<u32> = None;
    for data5 in 0u32..32 {
        let expected = encode_format_bits(data5);
        let d1 = (expected ^ raw1).count_ones();
        let d2 = (expected ^ raw2).count_ones();
        let d = d1.min(d2);
        if d < best_diff {
            best_diff = d;
            best_data = Some(data5);
            if d == 0 {
                break;
            }
        }
    }
    let data = best_data?;
    let ec_level = match (data >> 3) & 3 {
        1 => 0, // L
        0 => 1, // M
        3 => 2, // Q
        2 => 3, // H
        _ => return None,
    };
    Some((ec_level, (data & 7) as u8))
}

fn encode_version_bits(ver: u32) -> u32 {
    let mut d = ver << 12;
    for i in (12..=17).rev() {
        if (d & (1 << i)) != 0 {
            d ^= 0x1F25 << (i - 12);
        }
    }
    (ver << 12) | d
}

fn decode_version_info(raw1: u32, raw2: u32) -> i32 {
    let mut best_diff = 4u32;
    let mut best_ver: i32 = -1;
    for ver in 7u32..=16 {
        let expected = encode_version_bits(ver);
        let d = (expected ^ raw1)
            .count_ones()
            .min((expected ^ raw2).count_ones());
        if d < best_diff {
            best_diff = d;
            best_ver = ver as i32;
            if d == 0 {
                break;
            }
        }
    }
    best_ver
}

#[inline]
fn eval_mask(mask: u8, row: usize, col: usize) -> bool {
    match mask {
        0 => ((row + col) & 1) == 0,
        1 => (row & 1) == 0,
        2 => col.is_multiple_of(3),
        3 => (row + col).is_multiple_of(3),
        4 => ((row >> 1) + (col / 3)).is_multiple_of(2),
        5 => ((row * col) & 1) + ((row * col) % 3) == 0,
        6 => ((((row * col) & 1) + ((row * col) % 3)) & 1) == 0,
        7 => ((((row + col) & 1) + ((row * col) % 3)) & 1) == 0,
        _ => false,
    }
}

fn build_function_mask(version: usize) -> Vec<bool> {
    let dim = version * 4 + 17;
    let mut fn_mask = vec![false; dim * dim];
    let mark_rect = |mask: &mut [bool], x0: isize, y0: isize, w: isize, h: isize| {
        let ys = y0.max(0) as usize;
        let ye = (y0 + h).min(dim as isize).max(0) as usize;
        let xs = x0.max(0) as usize;
        let xe = (x0 + w).min(dim as isize).max(0) as usize;
        for y in ys..ye {
            for x in xs..xe {
                mask[y * dim + x] = true;
            }
        }
    };

    // Finders + separators + format info around TL, TR, BL
    mark_rect(&mut fn_mask, 0, 0, 9, 9);
    mark_rect(&mut fn_mask, dim as isize - 8, 0, 8, 9);
    mark_rect(&mut fn_mask, 0, dim as isize - 8, 9, 8);

    // Timing patterns
    for i in 8..dim - 8 {
        fn_mask[6 * dim + i] = true;
        fn_mask[i * dim + 6] = true;
    }

    // Alignment patterns
    let coords = &ALIGN_COORDS[version - 1];
    for &cy in coords {
        if cy == 0 {
            break;
        }
        for &cx in coords {
            if cx == 0 {
                break;
            }
            let cx_i = cx as usize;
            let cy_i = cy as usize;
            if (cx_i == 6 && cy_i == 6)
                || (cx_i == 6 && cy_i == dim - 7)
                || (cx_i == dim - 7 && cy_i == 6)
            {
                continue;
            }
            mark_rect(&mut fn_mask, cx_i as isize - 2, cy_i as isize - 2, 5, 5);
        }
    }

    // Version info blocks for V >= 7
    if version >= 7 {
        mark_rect(&mut fn_mask, 0, dim as isize - 11, 6, 3);
        mark_rect(&mut fn_mask, dim as isize - 11, 0, 3, 6);
    }
    fn_mask
}

// ==================== Binarization ====================
struct BitImage {
    width: i32,
    height: i32,
    bits: Vec<u8>,
}

impl BitImage {
    #[inline]
    fn get(&self, x: i32, y: i32) -> bool {
        if x < 0 || y < 0 || x >= self.width || y >= self.height {
            return false;
        }
        self.bits[(y * self.width + x) as usize] != 0
    }
}

fn binarize_hybrid(gray: &[u8], w: usize, h: usize) -> BitImage {
    let mut bits = vec![0u8; w * h];
    const BLOCK_SIZE: usize = 8;
    let sub_w = ((w + BLOCK_SIZE - 1) >> 3).max(1);
    let sub_h = ((h + BLOCK_SIZE - 1) >> 3).max(1);
    let mut black_points = vec![0i32; sub_w * sub_h];

    for by in 0..sub_h {
        let mut y0 = by * BLOCK_SIZE;
        if y0 + BLOCK_SIZE > h {
            y0 = h.saturating_sub(BLOCK_SIZE);
        }
        for bx in 0..sub_w {
            let mut x0 = bx * BLOCK_SIZE;
            if x0 + BLOCK_SIZE > w {
                x0 = w.saturating_sub(BLOCK_SIZE);
            }
            let mut sum = 0i32;
            let mut min_v = 255i32;
            let mut max_v = 0i32;
            let y_end = h.min(y0 + BLOCK_SIZE);
            let x_end = w.min(x0 + BLOCK_SIZE);
            let mut count = 0i32;
            for y in y0..y_end {
                let row = &gray[y * w..];
                for &pix_u8 in &row[x0..x_end] {
                    let pix = pix_u8 as i32;
                    sum += pix;
                    if pix < min_v {
                        min_v = pix;
                    }
                    if pix > max_v {
                        max_v = pix;
                    }
                    count += 1;
                }
            }
            let mut avg = if count > 0 { sum / count } else { 128 };
            if max_v - min_v <= 24 {
                avg = min_v / 2;
                if by > 0 && bx > 0 {
                    let prev_avg = (black_points[(by - 1) * sub_w + bx]
                        + 2 * black_points[by * sub_w + (bx - 1)]
                        + black_points[(by - 1) * sub_w + (bx - 1)])
                        / 4;
                    if min_v < prev_avg {
                        avg = prev_avg;
                    }
                }
            }
            black_points[by * sub_w + bx] = avg;
        }
    }

    for by in 0..sub_h {
        let cy = by.clamp(2, (sub_h.saturating_sub(3)).max(2)) as isize;
        let y0 = by * BLOCK_SIZE;
        let y_end = h.min(y0 + BLOCK_SIZE);
        for bx in 0..sub_w {
            let cx = bx.clamp(2, (sub_w.saturating_sub(3)).max(2)) as isize;
            let mut sum = 0i32;
            let mut cnt = 0i32;
            for dy in -2isize..=2 {
                let sy = cy + dy;
                if sy < 0 || sy >= sub_h as isize {
                    continue;
                }
                for dx in -2isize..=2 {
                    let sx = cx + dx;
                    if sx < 0 || sx >= sub_w as isize {
                        continue;
                    }
                    sum += black_points[sy as usize * sub_w + sx as usize];
                    cnt += 1;
                }
            }
            let thresh = if cnt > 0 { sum / cnt } else { 128 };
            let x0 = bx * BLOCK_SIZE;
            let x_end = w.min(x0 + BLOCK_SIZE);
            for y in y0..y_end {
                let src = &gray[y * w..];
                let dst = &mut bits[y * w..];
                for x in x0..x_end {
                    dst[x] = u8::from((src[x] as i32) <= thresh);
                }
            }
        }
    }

    BitImage {
        width: w as i32,
        height: h as i32,
        bits,
    }
}

fn binarize_otsu(gray: &[u8], w: usize, h: usize) -> BitImage {
    let mut hist = [0i32; 256];
    for &v in gray {
        hist[v as usize] += 1;
    }
    let total = gray.len() as f64;
    let mut sum_all = 0.0f64;
    for (i, &count) in hist.iter().enumerate() {
        sum_all += i as f64 * count as f64;
    }
    let mut sum_b = 0.0f64;
    let mut w_b = 0.0f64;
    let mut max_var = -1.0f64;
    let mut thresh = 128i32;
    for (t, &count) in hist.iter().enumerate() {
        w_b += count as f64;
        if w_b <= 0.0 {
            continue;
        }
        let w_f = total - w_b;
        if w_f <= 0.0 {
            break;
        }
        sum_b += t as f64 * count as f64;
        let m_b = sum_b / w_b;
        let m_f = (sum_all - sum_b) / w_f;
        let var_between = w_b * w_f * (m_b - m_f) * (m_b - m_f);
        if var_between > max_var {
            max_var = var_between;
            thresh = t as i32;
        }
    }
    let bits = gray
        .iter()
        .map(|&v| u8::from((v as i32) <= thresh))
        .collect();
    BitImage {
        width: w as i32,
        height: h as i32,
        bits,
    }
}

// ==================== Finder Pattern Detection ====================
#[derive(Clone, Copy)]
struct FinderCenter {
    x: f32,
    y: f32,
    module_size: f32,
    count: i32,
}

fn found_pattern_cross(counts: &[i32; 5]) -> bool {
    let mut total = 0i32;
    for &c in counts {
        if c == 0 {
            return false;
        }
        total += c;
    }
    if total < 7 {
        return false;
    }
    let mod_s = total as f32 / 7.0;
    let max_var = mod_s * 0.55;
    (mod_s - counts[0] as f32).abs() < max_var
        && (mod_s - counts[1] as f32).abs() < max_var
        && (3.0 * mod_s - counts[2] as f32).abs() < 3.0 * max_var
        && (mod_s - counts[3] as f32).abs() < max_var
        && (mod_s - counts[4] as f32).abs() < max_var
}

#[inline]
fn center_from_end(counts: &[i32; 5], end: i32) -> f32 {
    (end - counts[4] - counts[3]) as f32 - counts[2] as f32 * 0.5
}

fn cross_check_vertical(
    img: &BitImage,
    start_y: i32,
    center_x: i32,
    max_count: i32,
    orig_total: i32,
) -> f32 {
    let mut counts = [0i32; 5];
    let mut y = start_y;
    while y >= 0 && img.get(center_x, y) {
        counts[2] += 1;
        y -= 1;
    }
    if y < 0 {
        return -1.0;
    }
    while y >= 0 && !img.get(center_x, y) && counts[1] <= max_count {
        counts[1] += 1;
        y -= 1;
    }
    if y < 0 || counts[1] > max_count {
        return -1.0;
    }
    while y >= 0 && img.get(center_x, y) && counts[0] <= max_count {
        counts[0] += 1;
        y -= 1;
    }
    if counts[0] > max_count {
        return -1.0;
    }

    y = start_y + 1;
    while y < img.height && img.get(center_x, y) {
        counts[2] += 1;
        y += 1;
    }
    if y >= img.height {
        return -1.0;
    }
    while y < img.height && !img.get(center_x, y) && counts[3] <= max_count {
        counts[3] += 1;
        y += 1;
    }
    if y >= img.height || counts[3] > max_count {
        return -1.0;
    }
    while y < img.height && img.get(center_x, y) && counts[4] <= max_count {
        counts[4] += 1;
        y += 1;
    }
    if counts[4] > max_count {
        return -1.0;
    }

    let total = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
    if 5 * (total - orig_total).abs() >= 2 * orig_total {
        return -1.0;
    }
    if found_pattern_cross(&counts) {
        center_from_end(&counts, y)
    } else {
        -1.0
    }
}

fn cross_check_horizontal(
    img: &BitImage,
    start_x: i32,
    center_y: i32,
    max_count: i32,
    orig_total: i32,
) -> f32 {
    let mut counts = [0i32; 5];
    let mut x = start_x;
    while x >= 0 && img.get(x, center_y) {
        counts[2] += 1;
        x -= 1;
    }
    if x < 0 {
        return -1.0;
    }
    while x >= 0 && !img.get(x, center_y) && counts[1] <= max_count {
        counts[1] += 1;
        x -= 1;
    }
    if x < 0 || counts[1] > max_count {
        return -1.0;
    }
    while x >= 0 && img.get(x, center_y) && counts[0] <= max_count {
        counts[0] += 1;
        x -= 1;
    }
    if counts[0] > max_count {
        return -1.0;
    }

    x = start_x + 1;
    while x < img.width && img.get(x, center_y) {
        counts[2] += 1;
        x += 1;
    }
    if x >= img.width {
        return -1.0;
    }
    while x < img.width && !img.get(x, center_y) && counts[3] <= max_count {
        counts[3] += 1;
        x += 1;
    }
    if x >= img.width || counts[3] > max_count {
        return -1.0;
    }
    while x < img.width && img.get(x, center_y) && counts[4] <= max_count {
        counts[4] += 1;
        x += 1;
    }
    if counts[4] > max_count {
        return -1.0;
    }

    let total = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
    if 5 * (total - orig_total).abs() >= 2 * orig_total {
        return -1.0;
    }
    if found_pattern_cross(&counts) {
        center_from_end(&counts, x)
    } else {
        -1.0
    }
}

fn cross_check_diagonal(img: &BitImage, center_y: i32, center_x: i32) -> bool {
    let mut counts = [0i32; 5];
    let mut i = 0i32;
    while center_y >= i && center_x >= i && img.get(center_x - i, center_y - i) {
        counts[2] += 1;
        i += 1;
    }
    if counts[2] == 0 {
        return false;
    }
    while center_y >= i && center_x >= i && !img.get(center_x - i, center_y - i) {
        counts[1] += 1;
        i += 1;
    }
    if counts[1] == 0 {
        return false;
    }
    while center_y >= i && center_x >= i && img.get(center_x - i, center_y - i) {
        counts[0] += 1;
        i += 1;
    }
    if counts[0] == 0 {
        return false;
    }

    let mut j = 1i32;
    while center_y + j < img.height
        && center_x + j < img.width
        && img.get(center_x + j, center_y + j)
    {
        counts[2] += 1;
        j += 1;
    }
    while center_y + j < img.height
        && center_x + j < img.width
        && !img.get(center_x + j, center_y + j)
    {
        counts[3] += 1;
        j += 1;
    }
    if counts[3] == 0 {
        return false;
    }
    while center_y + j < img.height
        && center_x + j < img.width
        && img.get(center_x + j, center_y + j)
    {
        counts[4] += 1;
        j += 1;
    }
    if counts[4] == 0 {
        return false;
    }
    found_pattern_cross(&counts)
}

fn find_finders(img: &BitImage) -> Vec<FinderCenter> {
    let mut centers: Vec<FinderCenter> = Vec::new();
    let row_step = (img.height / 160).clamp(1, 2);

    let mut handle_possible_center = |counts: &[i32; 5], y: i32, end_x: i32| {
        let total = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
        let mut cx = center_from_end(counts, end_x);
        let cy = cross_check_vertical(img, y, cx as i32, counts[2], total);
        if cy < 0.0 {
            return;
        }
        cx = cross_check_horizontal(img, cx as i32, cy as i32, counts[2], total);
        if cx < 0.0 {
            return;
        }
        if !cross_check_diagonal(img, cy as i32, cx as i32) {
            return;
        }
        let mod_s = total as f32 / 7.0;
        for existing in &mut centers {
            if (cy - existing.y).abs() <= mod_s * 2.0
                && (cx - existing.x).abs() <= mod_s * 2.0
                && (mod_s - existing.module_size).abs() <= (existing.module_size * 0.5).max(1.0)
            {
                let n = existing.count as f32;
                existing.x = (existing.x * n + cx) / (n + 1.0);
                existing.y = (existing.y * n + cy) / (n + 1.0);
                existing.module_size = (existing.module_size * n + mod_s) / (n + 1.0);
                existing.count += 1;
                return;
            }
        }
        centers.push(FinderCenter {
            x: cx,
            y: cy,
            module_size: mod_s,
            count: 1,
        });
    };

    let mut y = row_step - 1;
    while y < img.height {
        let mut counts = [0i32; 5];
        let mut cur = 0usize;
        for x in 0..img.width {
            if img.get(x, y) {
                if (cur & 1) == 1 {
                    cur += 1;
                }
                counts[cur] += 1;
            } else if (cur & 1) == 0 {
                if cur == 4 {
                    if found_pattern_cross(&counts) {
                        handle_possible_center(&counts, y, x);
                    }
                    counts[0] = counts[2];
                    counts[1] = counts[3];
                    counts[2] = counts[4];
                    counts[3] = 1;
                    counts[4] = 0;
                    cur = 3;
                } else {
                    cur += 1;
                    counts[cur] += 1;
                }
            } else {
                counts[cur] += 1;
            }
        }
        if cur == 4 && found_pattern_cross(&counts) {
            handle_possible_center(&counts, y, img.width);
        }
        y += row_step;
    }

    centers.sort_by_key(|a| std::cmp::Reverse(a.count));
    centers.truncate(12);
    centers
}

// ==================== Alignment Pattern & Perspective Transform ====================
#[derive(Clone, Copy, Default)]
struct Point2f {
    x: f32,
    y: f32,
}

#[derive(Clone, Copy, Default)]
struct Homography {
    m: [[f64; 3]; 3],
}

impl Homography {
    #[inline]
    fn map(&self, u: f64, v: f64) -> Point2f {
        let den = self.m[2][0] * u + self.m[2][1] * v + self.m[2][2];
        let x = (self.m[0][0] * u + self.m[0][1] * v + self.m[0][2]) / den;
        let y = (self.m[1][0] * u + self.m[1][1] * v + self.m[1][2]) / den;
        Point2f {
            x: x as f32,
            y: y as f32,
        }
    }
}

fn mul_h(a: &Homography, b: &Homography) -> Homography {
    let mut r = Homography::default();
    for i in 0..3 {
        for j in 0..3 {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        }
    }
    r
}

fn square_to_quad(p0: Point2f, p1: Point2f, p2: Point2f, p3: Point2f) -> Homography {
    let dx3 = (p0.x - p1.x + p2.x - p3.x) as f64;
    let dy3 = (p0.y - p1.y + p2.y - p3.y) as f64;
    let mut h = Homography::default();
    if dx3.abs() < 1e-6 && dy3.abs() < 1e-6 {
        h.m[0][0] = (p1.x - p0.x) as f64;
        h.m[0][1] = (p2.x - p1.x) as f64;
        h.m[0][2] = p0.x as f64;
        h.m[1][0] = (p1.y - p0.y) as f64;
        h.m[1][1] = (p2.y - p1.y) as f64;
        h.m[1][2] = p0.y as f64;
        h.m[2][2] = 1.0;
        return h;
    }
    let dx1 = (p1.x - p2.x) as f64;
    let dx2 = (p3.x - p2.x) as f64;
    let dy1 = (p1.y - p2.y) as f64;
    let dy2 = (p3.y - p2.y) as f64;
    let denom = dx1 * dy2 - dx2 * dy1;
    if denom.abs() < 1e-9 {
        h.m[0][0] = (p1.x - p0.x) as f64;
        h.m[0][1] = (p2.x - p1.x) as f64;
        h.m[0][2] = p0.x as f64;
        h.m[1][0] = (p1.y - p0.y) as f64;
        h.m[1][1] = (p2.y - p1.y) as f64;
        h.m[1][2] = p0.y as f64;
        h.m[2][2] = 1.0;
        return h;
    }
    let c20 = (dx3 * dy2 - dx2 * dy3) / denom;
    let c21 = (dx1 * dy3 - dx3 * dy1) / denom;
    h.m[0][0] = (p1.x - p0.x) as f64 + c20 * p1.x as f64;
    h.m[0][1] = (p3.x - p0.x) as f64 + c21 * p3.x as f64;
    h.m[0][2] = p0.x as f64;
    h.m[1][0] = (p1.y - p0.y) as f64 + c20 * p1.y as f64;
    h.m[1][1] = (p3.y - p0.y) as f64 + c21 * p3.y as f64;
    h.m[1][2] = p0.y as f64;
    h.m[2][0] = c20;
    h.m[2][1] = c21;
    h.m[2][2] = 1.0;
    h
}

fn quad_to_square(p0: Point2f, p1: Point2f, p2: Point2f, p3: Point2f) -> Homography {
    let s = square_to_quad(p0, p1, p2, p3);
    let mut adj = Homography::default();
    adj.m[0][0] = s.m[1][1] * s.m[2][2] - s.m[1][2] * s.m[2][1];
    adj.m[0][1] = s.m[0][2] * s.m[2][1] - s.m[0][1] * s.m[2][2];
    adj.m[0][2] = s.m[0][1] * s.m[1][2] - s.m[0][2] * s.m[1][1];
    adj.m[1][0] = s.m[1][2] * s.m[2][0] - s.m[1][0] * s.m[2][2];
    adj.m[1][1] = s.m[0][0] * s.m[2][2] - s.m[0][2] * s.m[2][0];
    adj.m[1][2] = s.m[0][2] * s.m[1][0] - s.m[0][0] * s.m[1][2];
    adj.m[2][0] = s.m[1][0] * s.m[2][1] - s.m[1][1] * s.m[2][0];
    adj.m[2][1] = s.m[0][1] * s.m[2][0] - s.m[0][0] * s.m[2][1];
    adj.m[2][2] = s.m[0][0] * s.m[1][1] - s.m[0][1] * s.m[1][0];
    adj
}

fn build_qr_transform(
    tl: Point2f,
    tr: Point2f,
    bl: Point2f,
    br: Point2f,
    u_br: f32,
    v_br: f32,
    dim: i32,
) -> Homography {
    let q2s = quad_to_square(
        Point2f { x: 3.5, y: 3.5 },
        Point2f {
            x: dim as f32 - 3.5,
            y: 3.5,
        },
        Point2f { x: u_br, y: v_br },
        Point2f {
            x: 3.5,
            y: dim as f32 - 3.5,
        },
    );
    let s2q = square_to_quad(tl, tr, br, bl);
    mul_h(&s2q, &q2s)
}

fn find_alignment_near(img: &BitImage, est_x: f32, est_y: f32, mod_size: f32) -> Option<Point2f> {
    let radius = ((mod_size * 5.0) as i32).max(8);
    let x_min = (est_x as i32 - radius).max(0);
    let x_max = (est_x as i32 + radius).min(img.width - 1);
    let y_min = (est_y as i32 - radius).max(0);
    let y_max = (est_y as i32 + radius).min(img.height - 1);
    let max_var = mod_size * 0.5;

    let found_wbw = |c: &[i32; 3]| -> bool {
        c.iter()
            .all(|&v| v != 0 && (mod_size - v as f32).abs() < max_var)
    };

    let mut best_dist2 = f32::MAX;
    let mut best: Option<Point2f> = None;

    for dy in 0..=(y_max - y_min) {
        let offset = if (dy & 1) != 0 {
            -((dy + 1) >> 1)
        } else {
            dy >> 1
        };
        let y = est_y as i32 + offset;
        if y < y_min || y > y_max {
            continue;
        }
        let mut counts = [0i32; 3];
        let mut state = 0usize;
        for x in x_min..=x_max {
            let dark = img.get(x, y);
            if !dark {
                if state == 0 || state == 2 {
                    counts[state] += 1;
                } else {
                    state = 2;
                    counts[2] = 1;
                }
            } else if state == 0 {
                if counts[0] > 0 {
                    state = 1;
                    counts[1] = 1;
                }
            } else if state == 1 {
                counts[1] += 1;
            } else {
                if found_wbw(&counts) {
                    let cx = (x - counts[2]) as f32 - counts[1] as f32 * 0.5;
                    let ix = cx as i32;
                    let mut vc = [0i32; 3];
                    let mut vy = y;
                    while vy >= y_min && img.get(ix, vy) {
                        vc[1] += 1;
                        vy -= 1;
                    }
                    while vy >= y_min && !img.get(ix, vy) {
                        vc[0] += 1;
                        vy -= 1;
                    }
                    vy = y + 1;
                    while vy <= y_max && img.get(ix, vy) {
                        vc[1] += 1;
                        vy += 1;
                    }
                    while vy <= y_max && !img.get(ix, vy) {
                        vc[2] += 1;
                        vy += 1;
                    }
                    if found_wbw(&vc) {
                        let cy = (vy - vc[2]) as f32 - vc[1] as f32 * 0.5;
                        let d2 = (cx - est_x) * (cx - est_x) + (cy - est_y) * (cy - est_y);
                        if d2 < best_dist2 {
                            best_dist2 = d2;
                            best = Some(Point2f { x: cx, y: cy });
                        }
                    }
                }
                counts[0] = counts[2];
                counts[1] = 1;
                counts[2] = 0;
                state = 1;
            }
        }
    }
    best
}

// ==================== Bitstream Data Decoder ====================
fn char_count_bits(version: usize, mode: i32) -> usize {
    match mode {
        1 => {
            if version <= 9 {
                10
            } else {
                12
            }
        } // Numeric
        2 => {
            if version <= 9 {
                9
            } else {
                11
            }
        } // Alphanumeric
        4 => {
            if version <= 9 {
                8
            } else {
                16
            }
        } // Byte
        _ => 0,
    }
}

struct BitReader<'a> {
    bytes: &'a [u8],
    bit_pos: usize,
}

impl<'a> BitReader<'a> {
    #[inline]
    fn available(&self) -> usize {
        self.bytes.len() * 8 - self.bit_pos
    }

    fn read(&mut self, n: usize) -> Option<i32> {
        if n == 0 || n > 24 || self.available() < n {
            return None;
        }
        let mut val = 0i32;
        for _ in 0..n {
            let byte_idx = self.bit_pos >> 3;
            let bit_idx = 7 - (self.bit_pos & 7);
            val = (val << 1) | ((self.bytes[byte_idx] >> bit_idx) & 1) as i32;
            self.bit_pos += 1;
        }
        Some(val)
    }
}

const ALNUM_TABLE: &[u8] = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

fn decode_data_bytes(bytes: &[u8], version: usize) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    let mut br = BitReader { bytes, bit_pos: 0 };
    while br.available() >= 4 {
        let mode = br.read(4)?;
        if mode <= 0 {
            break;
        }
        if mode == 7 {
            // ECI
            let first = br.read(8)?;
            if (first & 0x80) == 0 {
                // 1-byte ECI assignment
            } else if (first & 0xC0) == 0x80 {
                let _ = br.read(8)?;
            } else if (first & 0xE0) == 0xC0 {
                let _ = br.read(16)?;
            } else {
                return None;
            }
            continue;
        }
        let cbits = char_count_bits(version, mode);
        if cbits == 0 {
            return None;
        }
        let count = br.read(cbits)? as usize;
        match mode {
            4 => {
                if br.available() < count * 8 {
                    return None;
                }
                for _ in 0..count {
                    out.push(br.read(8)? as u8);
                }
            }
            1 => {
                let mut rem = count;
                while rem >= 3 {
                    let v = br.read(10)?;
                    if v >= 1000 {
                        return None;
                    }
                    out.push(b'0' + (v / 100) as u8);
                    out.push(b'0' + ((v / 10) % 10) as u8);
                    out.push(b'0' + (v % 10) as u8);
                    rem -= 3;
                }
                if rem == 2 {
                    let v = br.read(7)?;
                    if v >= 100 {
                        return None;
                    }
                    out.push(b'0' + (v / 10) as u8);
                    out.push(b'0' + (v % 10) as u8);
                } else if rem == 1 {
                    let v = br.read(4)?;
                    if v >= 10 {
                        return None;
                    }
                    out.push(b'0' + v as u8);
                }
            }
            2 => {
                let mut rem = count;
                while rem >= 2 {
                    let v = br.read(11)? as usize;
                    if v >= 45 * 45 {
                        return None;
                    }
                    out.push(ALNUM_TABLE[v / 45]);
                    out.push(ALNUM_TABLE[v % 45]);
                    rem -= 2;
                }
                if rem == 1 {
                    let v = br.read(6)? as usize;
                    if v >= 45 {
                        return None;
                    }
                    out.push(ALNUM_TABLE[v]);
                }
            }
            _ => return None,
        }
    }
    if out.is_empty() {
        None
    } else {
        Some(out)
    }
}

// ==================== Grid Sampling & Decoding ====================
fn try_decode_sampled_grid(grid: &[u8], dim: usize) -> Option<String> {
    let bit_at = |x: usize, y: usize| -> u32 { u32::from(grid[y * dim + x] != 0) };

    let version = (dim - 17) / 4;
    if !(1..=16).contains(&version) {
        return None;
    }
    if version >= 7 {
        let mut v1 = 0u32;
        let mut v2 = 0u32;
        for i in (0..=5).rev() {
            for j in (0..=2).rev() {
                v1 = (v1 << 1) | bit_at(i, dim - 11 + j);
                v2 = (v2 << 1) | bit_at(dim - 11 + j, i);
            }
        }
        let decoded_ver = decode_version_info(v1, v2);
        if decoded_ver >= 7 && decoded_ver != version as i32 {
            return None;
        }
    }

    // Format Info (Copy 1 & Copy 2)
    let mut f1 = 0u16;
    for x in 0..=5 {
        f1 = (f1 << 1) | bit_at(x, 8) as u16;
    }
    f1 = (f1 << 1) | bit_at(7, 8) as u16;
    f1 = (f1 << 1) | bit_at(8, 8) as u16;
    f1 = (f1 << 1) | bit_at(8, 7) as u16;
    for y in (0..=5).rev() {
        f1 = (f1 << 1) | bit_at(8, y) as u16;
    }

    let mut f2 = 0u16;
    for y in (dim - 7..dim).rev() {
        f2 = (f2 << 1) | bit_at(8, y) as u16;
    }
    for x in dim - 8..dim {
        f2 = (f2 << 1) | bit_at(x, 8) as u16;
    }

    let (ec_level, mask) = decode_format_info(f1, f2)?;

    // Read codewords in standard zig-zag order
    let fn_mask = build_function_mask(version);
    let spec = &BLOCK_TABLE[version - 1][ec_level];
    let total_blocks = (spec.g1_blocks + spec.g2_blocks) as usize;
    let total_codewords = spec.g1_blocks as usize * (spec.g1_data + spec.ec_per_block) as usize
        + spec.g2_blocks as usize * (spec.g2_data + spec.ec_per_block) as usize;

    let mut raw_cw = Vec::with_capacity(total_codewords);
    let mut reading_up = true;
    let mut cur_byte = 0u8;
    let mut bits_read = 0u8;
    let mut right_col = dim as isize - 1;
    while right_col > 0 {
        if right_col == 6 {
            right_col -= 1;
        }
        for step in 0..dim {
            let row = if reading_up { dim - 1 - step } else { step };
            for dc in 0..=1isize {
                let col = (right_col - dc) as usize;
                if fn_mask[row * dim + col] {
                    continue;
                }
                let mut bit = bit_at(col, row) as u8;
                if eval_mask(mask, row, col) {
                    bit ^= 1;
                }
                cur_byte = (cur_byte << 1) | bit;
                bits_read += 1;
                if bits_read == 8 {
                    raw_cw.push(cur_byte);
                    cur_byte = 0;
                    bits_read = 0;
                }
            }
        }
        reading_up = !reading_up;
        right_col -= 2;
    }

    if raw_cw.len() < total_codewords {
        return None;
    }

    // De-interleave into RS blocks
    let mut blocks: Vec<Vec<u8>> = (0..total_blocks).map(|_| Vec::new()).collect();
    let mut data_lens = vec![0usize; total_blocks];
    for i in 0..spec.g1_blocks as usize {
        data_lens[i] = spec.g1_data as usize;
        blocks[i].reserve(spec.g1_data as usize + spec.ec_per_block as usize);
    }
    for i in 0..spec.g2_blocks as usize {
        let idx = spec.g1_blocks as usize + i;
        data_lens[idx] = spec.g2_data as usize;
        blocks[idx].reserve(spec.g2_data as usize + spec.ec_per_block as usize);
    }

    let mut cw_idx = 0usize;
    let max_data_len = (spec.g1_data.max(spec.g2_data)) as usize;
    for col in 0..max_data_len {
        for b in 0..total_blocks {
            if col < data_lens[b] {
                blocks[b].push(raw_cw[cw_idx]);
                cw_idx += 1;
            }
        }
    }
    for _ in 0..spec.ec_per_block {
        for blk in blocks.iter_mut() {
            blk.push(raw_cw[cw_idx]);
            cw_idx += 1;
        }
    }

    // RS decode each block & concatenate data bytes
    let mut data_bytes = Vec::new();
    for (b, blk) in blocks.iter_mut().enumerate() {
        if !rs_decode_clean(blk, spec.ec_per_block as usize) {
            return None;
        }
        data_bytes.extend_from_slice(&blk[..data_lens[b]]);
    }

    let raw = decode_data_bytes(&data_bytes, version)?;
    String::from_utf8(raw).ok()
}

fn try_decode_bit_image(img: &BitImage) -> Option<String> {
    let finders = find_finders(img);
    if finders.len() < 3 {
        return None;
    }

    let dist = |a: &FinderCenter, b: &FinderCenter| -> f32 {
        let dx = a.x - b.x;
        let dy = a.y - b.y;
        (dx * dx + dy * dy).sqrt()
    };

    for i in 0..finders.len() {
        for j in (i + 1)..finders.len() {
            for k in (j + 1)..finders.len() {
                let a = finders[i];
                let b = finders[j];
                let c = finders[k];

                let min_m = a.module_size.min(b.module_size).min(c.module_size);
                let max_m = a.module_size.max(b.module_size).max(c.module_size);
                if min_m <= 0.8 || max_m / min_m > 1.65 {
                    continue;
                }

                let dab = dist(&a, &b);
                let dbc = dist(&b, &c);
                let dac = dist(&a, &c);

                let (tl, p1, p2) = if dbc >= dab && dbc >= dac {
                    (a, b, c)
                } else if dac >= dab && dac >= dbc {
                    (b, a, c)
                } else {
                    (c, a, b)
                };

                let d1 = dist(&tl, &p1);
                let d2 = dist(&tl, &p2);
                if d1 < 10.0 || d2 < 10.0 {
                    continue;
                }
                if d1.max(d2) / d1.min(d2) > 1.45 {
                    continue;
                }

                let cross = (p1.x - tl.x) * (p2.y - tl.y) - (p1.y - tl.y) * (p2.x - tl.x);
                let (tr, bl) = if cross > 0.0 { (p1, p2) } else { (p2, p1) };

                let dot =
                    ((tr.x - tl.x) * (bl.x - tl.x) + (tr.y - tl.y) * (bl.y - tl.y)) / (d1 * d2);
                if dot.abs() > 0.45 {
                    continue;
                }

                let mod_size = (tl.module_size + tr.module_size + bl.module_size) / 3.0;
                let raw_dim = ((d1 + d2) * 0.5) / mod_size + 7.0;
                let base_ver = (((raw_dim - 17.0) / 4.0).round() as i32).clamp(1, 16);

                for off in [0i32, -1, 1] {
                    let ver = base_ver + off;
                    if !(1..=16).contains(&ver) {
                        continue;
                    }
                    let dim = ver * 4 + 17;

                    let sample_and_decode =
                        |br_pt: Point2f, u_br: f32, v_br: f32| -> Option<String> {
                            let xform = build_qr_transform(
                                Point2f { x: tl.x, y: tl.y },
                                Point2f { x: tr.x, y: tr.y },
                                Point2f { x: bl.x, y: bl.y },
                                br_pt,
                                u_br,
                                v_br,
                                dim,
                            );
                            let dim_u = dim as usize;
                            let mut grid = vec![0u8; dim_u * dim_u];
                            for row in 0..dim {
                                for col in 0..dim {
                                    let pt = xform.map(col as f64 + 0.5, row as f64 + 0.5);
                                    let ix = pt.x.round() as i32;
                                    let iy = pt.y.round() as i32;
                                    if ix < 0 || ix >= img.width || iy < 0 || iy >= img.height {
                                        return None;
                                    }
                                    grid[(row * dim + col) as usize] = u8::from(img.get(ix, iy));
                                }
                            }
                            try_decode_sampled_grid(&grid, dim_u)
                        };

                    let affine_br = Point2f {
                        x: tr.x + bl.x - tl.x,
                        y: tr.y + bl.y - tl.y,
                    };
                    let corner_uv = dim as f32 - 3.5;

                    if ver >= 2 {
                        let rel = (dim - 10) as f32 / (dim - 7) as f32;
                        let est_ax = tl.x + rel * (tr.x - tl.x) + rel * (bl.x - tl.x);
                        let est_ay = tl.y + rel * (tr.y - tl.y) + rel * (bl.y - tl.y);
                        if let Some(align_pt) = find_alignment_near(img, est_ax, est_ay, mod_size) {
                            let align_uv = dim as f32 - 6.5;
                            if let Some(res) = sample_and_decode(align_pt, align_uv, align_uv) {
                                return Some(res);
                            }
                        }
                    }

                    if let Some(res) = sample_and_decode(affine_br, corner_uv, corner_uv) {
                        return Some(res);
                    }
                }
            }
        }
    }
    None
}

/// Decodes a QR code (ISO/IEC 18004, Versions 1..16, ECC L/M/Q/H) from an
/// 8-bit grayscale luma image buffer.
///
/// Returns `Some(payload)` on success, or `None` if no valid QR code is detected
/// or the input dimensions/stride/buffer length are invalid.
#[must_use]
pub fn decode_qr_luma(
    y_plane: &[u8],
    width: usize,
    height: usize,
    row_stride: usize,
) -> Option<String> {
    if y_plane.is_empty() || width < 21 || height < 21 || row_stride < width {
        return None;
    }
    let min_len = (height - 1).checked_mul(row_stride)?.checked_add(width)?;
    if y_plane.len() < min_len {
        return None;
    }

    let mut scale = 1usize;
    while (width / scale > 960) || (height / scale > 960) {
        scale *= 2;
    }
    let w = width / scale;
    let h = height / scale;
    if w < 21 || h < 21 {
        return None;
    }

    let mut gray = vec![0u8; w * h];
    if scale == 1 {
        for y in 0..h {
            let src = &y_plane[y * row_stride..y * row_stride + w];
            gray[y * w..(y + 1) * w].copy_from_slice(src);
        }
    } else {
        let area = (scale * scale) as u32;
        for y in 0..h {
            let sy0 = y * scale;
            for x in 0..w {
                let sx0 = x * scale;
                let mut sum = 0u32;
                for dy in 0..scale {
                    let row_off = (sy0 + dy) * row_stride + sx0;
                    for dx in 0..scale {
                        sum += y_plane[row_off + dx] as u32;
                    }
                }
                gray[y * w + x] = (sum / area) as u8;
            }
        }
    }

    // Pass 1: Hybrid local adaptive binarizer (uneven lighting, glare, shadows)
    let hybrid = binarize_hybrid(&gray, w, h);
    if let Some(res) = try_decode_bit_image(&hybrid) {
        return Some(res);
    }

    // Pass 2: Global Otsu fallback (ultra-clean synthetic or low-margin frames)
    let otsu = binarize_otsu(&gray, w, h);
    try_decode_bit_image(&otsu)
}
