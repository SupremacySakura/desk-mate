//! Pure-Rust stylus pressure-curve model, 257-point LUT cubic Bezier evaluator,
//! 4 presets (`soft` / `linear` / `firm` / `custom`), and strict RFC8259 JSON
//! serialization/deserialization (zero external dependencies).

pub const STORAGE_KEY_CONFIG: &str = "deskMatePenPressureCurveConfig";
pub const SCHEMA_VERSION: u32 = 1;

pub const LUT_SEGMENTS: usize = 256;
pub const LUT_SIZE: usize = LUT_SEGMENTS + 1;
pub const MIN_X: f64 = 0.05;
pub const MAX_X: f64 = 0.95;
pub const MIN_Y: f64 = 0.0;
pub const MAX_Y: f64 = 1.0;

const MAX_CONFIG_JSON_LEN: usize = 4096;
const MAX_SKIP_DEPTH: usize = 8;
const SOLVER_ITERATIONS: usize = 30;

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum PressureCurveMode {
    Soft = 0,
    #[default]
    Linear = 1,
    Firm = 2,
    Custom = 3,
}

impl PressureCurveMode {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Soft => "soft",
            Self::Linear => "linear",
            Self::Firm => "firm",
            Self::Custom => "custom",
        }
    }

    pub fn parse(raw: &str) -> Option<Self> {
        match raw {
            "soft" => Some(Self::Soft),
            "linear" => Some(Self::Linear),
            "firm" => Some(Self::Firm),
            "custom" => Some(Self::Custom),
            _ => None,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Soft => "轻柔",
            Self::Linear => "线性",
            Self::Firm => "偏硬",
            Self::Custom => "自定义",
        }
    }

    pub fn description(self) -> &'static str {
        match self {
            Self::Soft => "轻触即可输出较高压感，适合轻松起笔与柔边笔刷",
            Self::Linear => "输入与输出保持 1:1 线性对应，适合大多数绘画场景（默认）",
            Self::Firm => "需要更大下压力才达高压感，适合精细线稿与硬边控笔",
            Self::Custom => "自定义双控制点三次贝塞尔压感响应曲线",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PresetOption {
    pub mode: PressureCurveMode,
    pub label: &'static str,
    pub subtitle: &'static str,
}

pub const PRESET_OPTIONS: [PresetOption; 4] = [
    PresetOption {
        mode: PressureCurveMode::Soft,
        label: "轻柔",
        subtitle: "轻压高响应",
    },
    PresetOption {
        mode: PressureCurveMode::Linear,
        label: "线性",
        subtitle: "1:1 默认",
    },
    PresetOption {
        mode: PressureCurveMode::Firm,
        label: "偏硬",
        subtitle: "重压可控",
    },
    PresetOption {
        mode: PressureCurveMode::Custom,
        label: "自定义",
        subtitle: "贝塞尔曲线",
    },
];

/// POD configuration struct suitable for direct C-ABI / FFI transport.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct PressureCurveConfig {
    pub schema_version: u32,
    pub mode: PressureCurveMode,
    pub x1: f64,
    pub y1: f64,
    pub x2: f64,
    pub y2: f64,
}

impl Default for PressureCurveConfig {
    fn default() -> Self {
        Self::default_config()
    }
}

impl PressureCurveConfig {
    pub const fn preset(mode: PressureCurveMode) -> Self {
        match mode {
            PressureCurveMode::Soft => Self {
                schema_version: SCHEMA_VERSION,
                mode: PressureCurveMode::Soft,
                x1: 0.20,
                y1: 0.55,
                x2: 0.55,
                y2: 0.90,
            },
            PressureCurveMode::Firm => Self {
                schema_version: SCHEMA_VERSION,
                mode: PressureCurveMode::Firm,
                x1: 0.45,
                y1: 0.10,
                x2: 0.80,
                y2: 0.45,
            },
            PressureCurveMode::Linear | PressureCurveMode::Custom => Self {
                schema_version: SCHEMA_VERSION,
                mode: PressureCurveMode::Linear,
                x1: 0.33,
                y1: 0.33,
                x2: 0.67,
                y2: 0.67,
            },
        }
    }

    pub const fn default_config() -> Self {
        Self::preset(PressureCurveMode::Linear)
    }

    pub fn custom(x1: f64, y1: f64, x2: f64, y2: f64) -> Self {
        Self {
            schema_version: SCHEMA_VERSION,
            mode: PressureCurveMode::Custom,
            x1: round_coord(clamp_control_x(x1)),
            y1: round_coord(clamp_control_y(y1)),
            x2: round_coord(clamp_control_x(x2)),
            y2: round_coord(clamp_control_y(y2)),
        }
    }

    pub fn normalized(self) -> Self {
        if self.mode == PressureCurveMode::Custom {
            Self::custom(self.x1, self.y1, self.x2, self.y2)
        } else {
            Self::preset(self.mode)
        }
    }

    pub fn is_same(&self, other: &Self) -> bool {
        self.mode == other.mode
            && (self.x1 - other.x1).abs() < 5e-5
            && (self.y1 - other.y1).abs() < 5e-5
            && (self.x2 - other.x2).abs() < 5e-5
            && (self.y2 - other.y2).abs() < 5e-5
    }

    pub fn format_summary(&self) -> String {
        if self.mode == PressureCurveMode::Linear {
            "线性（默认）· 1:1 直通".to_owned()
        } else {
            format!(
                "{} · P1({:.2}, {:.2}) P2({:.2}, {:.2})",
                self.mode.label(),
                self.x1,
                self.y1,
                self.x2,
                self.y2
            )
        }
    }

    pub fn to_json(&self) -> String {
        let safe = self.normalized();
        format!(
            "{{\"schemaVersion\":{},\"mode\":\"{}\",\"x1\":{},\"y1\":{},\"x2\":{},\"y2\":{}}}",
            safe.schema_version,
            safe.mode.as_str(),
            format_number(safe.x1),
            format_number(safe.y1),
            format_number(safe.x2),
            format_number(safe.y2),
        )
    }

    pub fn from_json(raw: &str) -> Self {
        parse_config_json(raw)
    }
}

#[inline]
pub fn clamp01(value: f64) -> f64 {
    if !value.is_finite() {
        return 0.0;
    }
    value.clamp(0.0, 1.0)
}

#[inline]
pub fn clamp01_f32(value: f32) -> f32 {
    if !value.is_finite() {
        return 0.0;
    }
    value.clamp(0.0, 1.0)
}

#[inline]
pub fn clamp_control_x(value: f64) -> f64 {
    if !value.is_finite() {
        return 0.5;
    }
    value.clamp(MIN_X, MAX_X)
}

#[inline]
pub fn clamp_control_y(value: f64) -> f64 {
    if !value.is_finite() {
        return 0.5;
    }
    value.clamp(MIN_Y, MAX_Y)
}

#[inline]
pub fn round_coord(value: f64) -> f64 {
    // Java Math.round(x) == floor(x + 0.5) for finite doubles; for non-negative
    // coordinates in [0.0, 1.0] standard round() matches identically.
    (value * 10000.0).round() / 10000.0
}

fn format_number(value: f64) -> String {
    let rounded = round_coord(value);
    if (rounded - rounded.round()).abs() < 1e-9 {
        return format!("{}", rounded.round() as i64);
    }
    let mut s = format!("{rounded:.4}");
    while s.ends_with('0') {
        s.pop();
    }
    if s.ends_with('.') {
        s.pop();
    }
    s
}

#[inline]
fn is_control_x_in_range(value: f64) -> bool {
    value.is_finite() && (MIN_X..=MAX_X).contains(&value)
}

#[inline]
fn is_control_y_in_range(value: f64) -> bool {
    value.is_finite() && (MIN_Y..=MAX_Y).contains(&value)
}

/// Strictly parses a pressure-curve config JSON payload per RFC8259.
/// Any malformed input, invalid schemaVersion, out-of-range control point,
/// trailing token, or oversized payload safely falls back to the linear default.
pub fn parse_config_json(raw: &str) -> PressureCurveConfig {
    let trimmed = raw.trim();
    if trimmed.is_empty() || trimmed.chars().count() > MAX_CONFIG_JSON_LEN {
        return PressureCurveConfig::default_config();
    }
    let mut parser = StrictFlatJson::new(trimmed);
    parser
        .parse_config()
        .unwrap_or_else(PressureCurveConfig::default_config)
}

struct StrictFlatJson<'a> {
    src: &'a [u8],
    pos: usize,
}

#[derive(Clone, Copy)]
struct NumberToken {
    value: f64,
    is_integer_value: bool,
}

impl<'a> StrictFlatJson<'a> {
    fn new(src: &'a str) -> Self {
        Self {
            src: src.as_bytes(),
            pos: 0,
        }
    }

    fn parse_config(&mut self) -> Option<PressureCurveConfig> {
        self.skip_ws();
        self.expect_byte(b'{')?;
        self.skip_ws();

        if self.peek() == Some(b'}') {
            self.pos += 1;
            self.skip_ws();
            return None;
        }

        let mut has_schema_version = false;
        let mut mode: Option<PressureCurveMode> = None;
        let mut x1: Option<f64> = None;
        let mut y1: Option<f64> = None;
        let mut x2: Option<f64> = None;
        let mut y2: Option<f64> = None;

        while self.pos < self.src.len() {
            self.skip_ws();
            let key = self.read_string()?;
            self.skip_ws();
            self.expect_byte(b':')?;
            self.skip_ws();

            match key.as_str() {
                "schemaVersion" => {
                    let num = self.read_number()?;
                    if !num.is_integer_value || num.value != SCHEMA_VERSION as f64 {
                        return None;
                    }
                    has_schema_version = true;
                }
                "mode" => {
                    let val = self.read_string()?;
                    mode = Some(PressureCurveMode::parse(&val)?);
                }
                "x1" => {
                    x1 = Some(self.read_number()?.value);
                }
                "y1" => {
                    y1 = Some(self.read_number()?.value);
                }
                "x2" => {
                    x2 = Some(self.read_number()?.value);
                }
                "y2" => {
                    y2 = Some(self.read_number()?.value);
                }
                _ => {
                    if !self.skip_unknown_value(0) {
                        return None;
                    }
                }
            }

            self.skip_ws();
            let sep = *self.src.get(self.pos)?;
            self.pos += 1;
            if sep == b',' {
                continue;
            }
            if sep == b'}' {
                break;
            }
            return None;
        }

        self.skip_ws();
        if self.pos != self.src.len() || !has_schema_version {
            return None;
        }
        let mode = mode?;
        if mode != PressureCurveMode::Custom {
            if let Some(v) = x1 {
                if !is_control_x_in_range(v) {
                    return None;
                }
            }
            if let Some(v) = y1 {
                if !is_control_y_in_range(v) {
                    return None;
                }
            }
            if let Some(v) = x2 {
                if !is_control_x_in_range(v) {
                    return None;
                }
            }
            if let Some(v) = y2 {
                if !is_control_y_in_range(v) {
                    return None;
                }
            }
            return Some(PressureCurveConfig::preset(mode));
        }

        let (x1, y1, x2, y2) = (x1?, y1?, x2?, y2?);
        if !is_control_x_in_range(x1)
            || !is_control_y_in_range(y1)
            || !is_control_x_in_range(x2)
            || !is_control_y_in_range(y2)
        {
            return None;
        }
        Some(PressureCurveConfig::custom(x1, y1, x2, y2))
    }

    fn peek(&self) -> Option<u8> {
        self.src.get(self.pos).copied()
    }

    fn expect_byte(&mut self, expected: u8) -> Option<()> {
        if self.peek() == Some(expected) {
            self.pos += 1;
            Some(())
        } else {
            None
        }
    }

    fn skip_ws(&mut self) {
        while let Some(&b) = self.src.get(self.pos) {
            if matches!(b, b' ' | b'\t' | b'\n' | b'\r') {
                self.pos += 1;
            } else {
                break;
            }
        }
    }

    fn read_string(&mut self) -> Option<String> {
        self.expect_byte(b'"')?;
        let mut out = String::new();
        while let Some(&b) = self.src.get(self.pos) {
            self.pos += 1;
            if b == b'"' {
                return Some(out);
            }
            if b < 0x20 {
                return None;
            }
            if b == b'\\' {
                let esc = *self.src.get(self.pos)?;
                self.pos += 1;
                match esc {
                    b'"' => out.push('"'),
                    b'\\' => out.push('\\'),
                    b'/' => out.push('/'),
                    b'b' => out.push('\u{0008}'),
                    b'f' => out.push('\u{000C}'),
                    b'n' => out.push('\n'),
                    b'r' => out.push('\r'),
                    b't' => out.push('\t'),
                    b'u' => {
                        let code = self.read_hex4()?;
                        if (0xD800..=0xDBFF).contains(&code) {
                            // High surrogate: consume paired low surrogate if present.
                            if self.src.get(self.pos..self.pos + 2) == Some(b"\\u") {
                                self.pos += 2;
                                let low = self.read_hex4()?;
                                if !(0xDC00..=0xDFFF).contains(&low) {
                                    return None;
                                }
                                let cp = 0x10000
                                    + (((code as u32 - 0xD800) << 10) | (low as u32 - 0xDC00));
                                out.push(char::from_u32(cp)?);
                            } else {
                                return None;
                            }
                        } else if (0xDC00..=0xDFFF).contains(&code) {
                            return None;
                        } else {
                            out.push(char::from_u32(code as u32)?);
                        }
                    }
                    _ => return None,
                }
            } else if b < 0x80 {
                out.push(b as char);
            } else {
                // Multi-byte UTF-8 sequence validated from the original &str slice.
                let start = self.pos - 1;
                let rest = std::str::from_utf8(&self.src[start..]).ok()?;
                let ch = rest.chars().next()?;
                out.push(ch);
                self.pos = start + ch.len_utf8();
            }
        }
        None
    }

    fn read_hex4(&mut self) -> Option<u16> {
        let slice = self.src.get(self.pos..self.pos + 4)?;
        let mut val: u16 = 0;
        for &b in slice {
            let digit = match b {
                b'0'..=b'9' => (b - b'0') as u16,
                b'a'..=b'f' => (b - b'a' + 10) as u16,
                b'A'..=b'F' => (b - b'A' + 10) as u16,
                _ => return None,
            };
            val = (val << 4) | digit;
        }
        self.pos += 4;
        Some(val)
    }

    fn read_number(&mut self) -> Option<NumberToken> {
        let start = self.pos;
        if self.peek() == Some(b'-') {
            self.pos += 1;
        }
        let first = self.peek()?;
        if first == b'0' {
            self.pos += 1;
            if matches!(self.peek(), Some(b'0'..=b'9')) {
                return None;
            }
        } else if first.is_ascii_digit() {
            while matches!(self.peek(), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        } else {
            return None;
        }

        if self.peek() == Some(b'.') {
            self.pos += 1;
            if !matches!(self.peek(), Some(b'0'..=b'9')) {
                return None;
            }
            while matches!(self.peek(), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        }

        if matches!(self.peek(), Some(b'e' | b'E')) {
            self.pos += 1;
            if matches!(self.peek(), Some(b'+' | b'-')) {
                self.pos += 1;
            }
            if !matches!(self.peek(), Some(b'0'..=b'9')) {
                return None;
            }
            while matches!(self.peek(), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        }

        let token = std::str::from_utf8(&self.src[start..self.pos]).ok()?;
        let value = token.parse::<f64>().ok()?;
        if !value.is_finite() {
            return None;
        }
        // Matches both Java (`num.value == 1.0`) and ArkTS (`Number.isInteger(v) && v === 1`).
        let is_integer_value = value.fract() == 0.0;
        Some(NumberToken {
            value,
            is_integer_value,
        })
    }

    fn skip_unknown_value(&mut self, depth: usize) -> bool {
        if depth > MAX_SKIP_DEPTH {
            return false;
        }
        self.skip_ws();
        let Some(c) = self.peek() else {
            return false;
        };
        if c == b'"' {
            return self.read_string().is_some();
        }
        if c == b'-' || c.is_ascii_digit() {
            return self.read_number().is_some();
        }
        if self.src.get(self.pos..self.pos + 4) == Some(b"true") {
            self.pos += 4;
            return true;
        }
        if self.src.get(self.pos..self.pos + 5) == Some(b"false") {
            self.pos += 5;
            return true;
        }
        if self.src.get(self.pos..self.pos + 4) == Some(b"null") {
            self.pos += 4;
            return true;
        }
        if c == b'{' {
            self.pos += 1;
            self.skip_ws();
            if self.peek() == Some(b'}') {
                self.pos += 1;
                return true;
            }
            while self.pos < self.src.len() {
                self.skip_ws();
                if self.read_string().is_none() {
                    return false;
                }
                self.skip_ws();
                if self.expect_byte(b':').is_none() {
                    return false;
                }
                if !self.skip_unknown_value(depth + 1) {
                    return false;
                }
                self.skip_ws();
                let Some(&sep) = self.src.get(self.pos) else {
                    return false;
                };
                self.pos += 1;
                if sep == b'}' {
                    return true;
                }
                if sep != b',' {
                    return false;
                }
            }
            return false;
        }
        if c == b'[' {
            self.pos += 1;
            self.skip_ws();
            if self.peek() == Some(b']') {
                self.pos += 1;
                return true;
            }
            while self.pos < self.src.len() {
                if !self.skip_unknown_value(depth + 1) {
                    return false;
                }
                self.skip_ws();
                let Some(&sep) = self.src.get(self.pos) else {
                    return false;
                };
                self.pos += 1;
                if sep == b']' {
                    return true;
                }
                if sep != b',' {
                    return false;
                }
            }
            return false;
        }
        false
    }
}

#[inline]
pub fn cubic_bezier_1d(p1: f64, p2: f64, t: f64) -> f64 {
    let u = 1.0 - t;
    3.0 * u * u * t * p1 + 3.0 * u * t * t * p2 + t * t * t
}

pub fn solve_cubic_bezier_t_for_x(x1: f64, x2: f64, target_x: f64) -> f64 {
    let x = clamp01(target_x);
    if x <= 0.0 {
        return 0.0;
    }
    if x >= 1.0 {
        return 1.0;
    }
    let mut lo = 0.0;
    let mut hi = 1.0;
    for _ in 0..SOLVER_ITERATIONS {
        let mid = 0.5 * (lo + hi);
        if cubic_bezier_1d(x1, x2, mid) < x {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    0.5 * (lo + hi)
}

/// 257-point LUT cubic Bezier pressure evaluator with zero-allocation hot path.
#[derive(Debug, Clone)]
pub struct PressureCurve {
    config: PressureCurveConfig,
    lut: [f64; LUT_SIZE],
    lut_initialized: bool,
}

impl Default for PressureCurve {
    fn default() -> Self {
        Self::new()
    }
}

impl PressureCurve {
    pub fn new() -> Self {
        Self::with_config(PressureCurveConfig::default_config())
    }

    pub fn with_config(initial: PressureCurveConfig) -> Self {
        let mut curve = Self {
            config: PressureCurveConfig::default_config(),
            lut: [0.0; LUT_SIZE],
            lut_initialized: false,
        };
        curve.set_config(initial);
        curve
    }

    pub fn set_config(&mut self, next: PressureCurveConfig) {
        let normalized = next.normalized();
        if self.lut_initialized && self.config.is_same(&normalized) {
            return;
        }
        self.config = normalized;
        self.rebuild_lut();
        self.lut_initialized = true;
    }

    pub fn set_config_json(&mut self, raw_json: &str) {
        self.set_config(parse_config_json(raw_json));
    }

    #[inline]
    pub fn config(&self) -> PressureCurveConfig {
        self.config
    }

    #[inline]
    pub fn lut(&self) -> &[f64; LUT_SIZE] {
        &self.lut
    }

    fn rebuild_lut(&mut self) {
        self.lut[0] = 0.0;
        self.lut[LUT_SEGMENTS] = 1.0;
        let is_linear = self.config.mode == PressureCurveMode::Linear;
        for i in 1..LUT_SEGMENTS {
            let target_x = (i as f64) / (LUT_SEGMENTS as f64);
            if is_linear {
                self.lut[i] = target_x;
            } else {
                let t = solve_cubic_bezier_t_for_x(self.config.x1, self.config.x2, target_x);
                self.lut[i] = clamp01(cubic_bezier_1d(self.config.y1, self.config.y2, t));
            }
        }
    }

    /// Evaluates a raw stylus pressure sample in `[0.0, 1.0]` with zero heap allocations.
    #[inline]
    pub fn evaluate(&self, raw_pressure: f32) -> f32 {
        let x = clamp01(raw_pressure as f64);
        if x <= 0.0 {
            return 0.0;
        }
        if x >= 1.0 {
            return 1.0;
        }
        if self.config.mode == PressureCurveMode::Linear {
            return x as f32;
        }
        let scaled = x * (LUT_SEGMENTS as f64);
        let idx = (scaled.floor() as isize).clamp(0, (LUT_SEGMENTS - 1) as isize) as usize;
        let frac = scaled - (idx as f64);
        let y0 = self.lut[idx];
        let y1 = self.lut[idx + 1];
        clamp01(y0 + (y1 - y0) * frac) as f32
    }
}
