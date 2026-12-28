//! Zero-dependency strict RFC 8259 JSON parser and serializer.
//!
//! Enforces:
//! - Maximum input size: [`MAX_JSON_LENGTH`] (256 KiB)
//! - Maximum container nesting depth: [`MAX_JSON_DEPTH`] (32)
//! - Strict RFC 8259 number, string, escape, and UTF-16 surrogate pair handling
//! - No trailing commas, no trailing garbage, no unescaped control chars `< 0x20`
//! - Distinct [`JsonValue::Int`] and [`JsonValue::Float`] variants for strict integer validation

use std::collections::BTreeMap;
use std::fmt;
use std::fmt::Write as _;

pub const MAX_JSON_LENGTH: usize = 256 * 1024;
pub const MAX_JSON_DEPTH: usize = 32;

#[derive(Debug, Clone, PartialEq)]
pub enum JsonValue {
    Null,
    Bool(bool),
    Int(i64),
    Float(f64),
    String(String),
    Array(Vec<JsonValue>),
    Object(BTreeMap<String, JsonValue>),
}

impl JsonValue {
    #[inline]
    pub fn as_object(&self) -> Option<&BTreeMap<String, JsonValue>> {
        match self {
            Self::Object(map) => Some(map),
            _ => None,
        }
    }

    #[inline]
    pub fn as_array(&self) -> Option<&[JsonValue]> {
        match self {
            Self::Array(arr) => Some(arr.as_slice()),
            _ => None,
        }
    }

    #[inline]
    pub fn as_str(&self) -> Option<&str> {
        match self {
            Self::String(s) => Some(s.as_str()),
            _ => None,
        }
    }

    #[inline]
    pub fn as_bool(&self) -> Option<bool> {
        match self {
            Self::Bool(b) => Some(*b),
            _ => None,
        }
    }

    /// Strict integer extractor: accepts only integer JSON tokens fitting in `i32`.
    /// Rejects floats such as `1.5`, `1.0`, `1e2`, and out-of-range integers like `4294967297`.
    #[inline]
    pub fn as_strict_i32(&self) -> Option<i32> {
        match self {
            Self::Int(v) => i32::try_from(*v).ok(),
            _ => None,
        }
    }

    /// Strict `i64` extractor: accepts only integer JSON tokens.
    #[inline]
    pub fn as_strict_i64(&self) -> Option<i64> {
        match self {
            Self::Int(v) => Some(*v),
            _ => None,
        }
    }

    /// Numeric extractor accepting both integers and finite floats.
    #[inline]
    pub fn as_f64(&self) -> Option<f64> {
        match self {
            Self::Int(v) => Some(*v as f64),
            Self::Float(f) if f.is_finite() => Some(*f),
            _ => None,
        }
    }

    /// Lenient `i32` extractor mirroring JS/Java `Number.intValue()` for legacy configs.
    #[inline]
    pub fn as_lenient_i32(&self) -> Option<i32> {
        match self {
            Self::Int(v) => i32::try_from(*v).ok().or_else(|| {
                if *v > i64::from(i32::MAX) {
                    Some(i32::MAX)
                } else {
                    Some(i32::MIN)
                }
            }),
            Self::Float(f) if f.is_finite() => {
                if *f >= f64::from(i32::MAX) {
                    Some(i32::MAX)
                } else if *f <= f64::from(i32::MIN) {
                    Some(i32::MIN)
                } else {
                    Some(*f as i32)
                }
            }
            _ => None,
        }
    }

    /// Lenient `i64` extractor for timestamp fields.
    #[inline]
    pub fn as_lenient_i64(&self) -> Option<i64> {
        match self {
            Self::Int(v) => Some(*v),
            Self::Float(f) if f.is_finite() => {
                if *f >= (i64::MAX as f64) {
                    Some(i64::MAX)
                } else if *f <= (i64::MIN as f64) {
                    Some(i64::MIN)
                } else {
                    Some(*f as i64)
                }
            }
            _ => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum JsonError {
    TooLong,
    MaxDepthExceeded,
    UnexpectedEof,
    UnexpectedToken { pos: usize },
    TrailingCharacters { pos: usize },
    InvalidEscape { pos: usize },
    InvalidUnicodeEscape { pos: usize },
    LoneSurrogate { pos: usize },
    UnescapedControlChar { pos: usize },
    InvalidNumber { pos: usize },
    InvalidLiteral { pos: usize },
}

impl fmt::Display for JsonError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::TooLong => write!(f, "JSON exceeds maximum length of {MAX_JSON_LENGTH} bytes"),
            Self::MaxDepthExceeded => {
                write!(f, "JSON nesting exceeds maximum depth of {MAX_JSON_DEPTH}")
            }
            Self::UnexpectedEof => write!(f, "unexpected end of JSON input"),
            Self::UnexpectedToken { pos } => write!(f, "unexpected token at byte {pos}"),
            Self::TrailingCharacters { pos } => {
                write!(f, "trailing characters after JSON root at byte {pos}")
            }
            Self::InvalidEscape { pos } => write!(f, "invalid escape sequence at byte {pos}"),
            Self::InvalidUnicodeEscape { pos } => {
                write!(f, "invalid \\uXXXX escape sequence at byte {pos}")
            }
            Self::LoneSurrogate { pos } => write!(f, "unpaired UTF-16 surrogate at byte {pos}"),
            Self::UnescapedControlChar { pos } => {
                write!(f, "unescaped control character in string at byte {pos}")
            }
            Self::InvalidNumber { pos } => write!(f, "invalid RFC 8259 number at byte {pos}"),
            Self::InvalidLiteral { pos } => write!(f, "invalid JSON literal at byte {pos}"),
        }
    }
}

impl std::error::Error for JsonError {}

/// Parses an RFC 8259 JSON string with strict depth and size bounds.
pub fn parse(input: &str) -> Result<JsonValue, JsonError> {
    if input.len() > MAX_JSON_LENGTH {
        return Err(JsonError::TooLong);
    }
    let mut parser = Parser {
        src: input,
        bytes: input.as_bytes(),
        pos: 0,
        depth: 0,
    };
    parser.skip_ws();
    let value = parser.read_value()?;
    parser.skip_ws();
    if parser.pos != parser.bytes.len() {
        return Err(JsonError::TrailingCharacters { pos: parser.pos });
    }
    Ok(value)
}

/// Appends a JSON-escaped quoted string literal to `out`.
pub fn push_json_string(out: &mut String, value: &str) {
    out.push('"');
    for ch in value.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\u{0008}' => out.push_str("\\b"),
            '\u{000C}' => out.push_str("\\f"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                let code = c as u32;
                let hex = b"0123456789abcdef";
                out.push_str("\\u00");
                out.push(hex[((code >> 4) & 0xF) as usize] as char);
                out.push(hex[(code & 0xF) as usize] as char);
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

/// Serializes any [`JsonValue`] into compact RFC 8259 JSON.
pub fn to_json_string(value: &JsonValue) -> String {
    let mut out = String::new();
    write_value(&mut out, value);
    out
}

fn write_value(out: &mut String, value: &JsonValue) {
    match value {
        JsonValue::Null => out.push_str("null"),
        JsonValue::Bool(b) => out.push_str(if *b { "true" } else { "false" }),
        JsonValue::Int(i) => out.push_str(&i.to_string()),
        JsonValue::Float(f) => {
            if f.is_finite() {
                out.push_str(&f.to_string());
            } else {
                out.push_str("null");
            }
        }
        JsonValue::String(s) => push_json_string(out, s),
        JsonValue::Array(items) => {
            out.push('[');
            for (idx, item) in items.iter().enumerate() {
                if idx > 0 {
                    out.push(',');
                }
                write_value(out, item);
            }
            out.push(']');
        }
        JsonValue::Object(map) => {
            out.push('{');
            for (idx, (k, v)) in map.iter().enumerate() {
                if idx > 0 {
                    out.push(',');
                }
                push_json_string(out, k);
                out.push(':');
                write_value(out, v);
            }
            out.push('}');
        }
    }
}

struct Parser<'a> {
    src: &'a str,
    bytes: &'a [u8],
    pos: usize,
    depth: usize,
}

impl<'a> Parser<'a> {
    fn skip_ws(&mut self) {
        while self.pos < self.bytes.len() {
            match self.bytes[self.pos] {
                b' ' | b'\t' | b'\n' | b'\r' => self.pos += 1,
                _ => break,
            }
        }
    }

    fn read_value(&mut self) -> Result<JsonValue, JsonError> {
        self.skip_ws();
        let Some(&b) = self.bytes.get(self.pos) else {
            return Err(JsonError::UnexpectedEof);
        };
        match b {
            b'{' => self.read_object(),
            b'[' => self.read_array(),
            b'"' => self.read_string().map(JsonValue::String),
            b't' => self.read_literal(b"true", JsonValue::Bool(true)),
            b'f' => self.read_literal(b"false", JsonValue::Bool(false)),
            b'n' => self.read_literal(b"null", JsonValue::Null),
            b'-' | b'0'..=b'9' => self.read_number(),
            _ => Err(JsonError::UnexpectedToken { pos: self.pos }),
        }
    }

    fn enter_container(&mut self) -> Result<(), JsonError> {
        self.depth += 1;
        if self.depth > MAX_JSON_DEPTH {
            return Err(JsonError::MaxDepthExceeded);
        }
        Ok(())
    }

    fn read_object(&mut self) -> Result<JsonValue, JsonError> {
        self.enter_container()?;
        self.pos += 1; // '{'
        let mut map = BTreeMap::new();
        self.skip_ws();
        if self.bytes.get(self.pos) == Some(&b'}') {
            self.pos += 1;
            self.depth -= 1;
            return Ok(JsonValue::Object(map));
        }
        loop {
            self.skip_ws();
            if self.bytes.get(self.pos) != Some(&b'"') {
                return Err(if self.pos >= self.bytes.len() {
                    JsonError::UnexpectedEof
                } else {
                    JsonError::UnexpectedToken { pos: self.pos }
                });
            }
            let key = self.read_string()?;
            self.skip_ws();
            if self.bytes.get(self.pos) != Some(&b':') {
                return Err(if self.pos >= self.bytes.len() {
                    JsonError::UnexpectedEof
                } else {
                    JsonError::UnexpectedToken { pos: self.pos }
                });
            }
            self.pos += 1;
            let val = self.read_value()?;
            map.insert(key, val);
            self.skip_ws();
            let Some(&sep) = self.bytes.get(self.pos) else {
                return Err(JsonError::UnexpectedEof);
            };
            self.pos += 1;
            if sep == b'}' {
                self.depth -= 1;
                return Ok(JsonValue::Object(map));
            }
            if sep != b',' {
                return Err(JsonError::UnexpectedToken { pos: self.pos - 1 });
            }
        }
    }

    fn read_array(&mut self) -> Result<JsonValue, JsonError> {
        self.enter_container()?;
        self.pos += 1; // '['
        let mut items = Vec::new();
        self.skip_ws();
        if self.bytes.get(self.pos) == Some(&b']') {
            self.pos += 1;
            self.depth -= 1;
            return Ok(JsonValue::Array(items));
        }
        loop {
            let val = self.read_value()?;
            items.push(val);
            self.skip_ws();
            let Some(&sep) = self.bytes.get(self.pos) else {
                return Err(JsonError::UnexpectedEof);
            };
            self.pos += 1;
            if sep == b']' {
                self.depth -= 1;
                return Ok(JsonValue::Array(items));
            }
            if sep != b',' {
                return Err(JsonError::UnexpectedToken { pos: self.pos - 1 });
            }
        }
    }

    fn read_literal(&mut self, expected: &[u8], value: JsonValue) -> Result<JsonValue, JsonError> {
        let start = self.pos;
        if self.bytes.get(start..start + expected.len()) == Some(expected) {
            self.pos += expected.len();
            Ok(value)
        } else {
            Err(JsonError::InvalidLiteral { pos: start })
        }
    }

    fn read_string(&mut self) -> Result<String, JsonError> {
        self.pos += 1; // opening '"'
        let mut out = String::new();
        let mut chunk_start = self.pos;
        while self.pos < self.bytes.len() {
            let b = self.bytes[self.pos];
            if b == b'"' {
                out.push_str(&self.src[chunk_start..self.pos]);
                self.pos += 1;
                return Ok(out);
            }
            if b == b'\\' {
                out.push_str(&self.src[chunk_start..self.pos]);
                let esc_pos = self.pos;
                self.pos += 1;
                let Some(&esc) = self.bytes.get(self.pos) else {
                    return Err(JsonError::UnexpectedEof);
                };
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
                        let code_unit = self.read_hex4(esc_pos)?;
                        if (0xD800..=0xDBFF).contains(&code_unit) {
                            if self.bytes.get(self.pos..self.pos + 2) != Some(b"\\u") {
                                return Err(JsonError::LoneSurrogate { pos: esc_pos });
                            }
                            let low_esc_pos = self.pos;
                            self.pos += 2;
                            let low = self.read_hex4(low_esc_pos)?;
                            if !(0xDC00..=0xDFFF).contains(&low) {
                                return Err(JsonError::LoneSurrogate { pos: low_esc_pos });
                            }
                            let high_bits = u32::from(code_unit - 0xD800);
                            let low_bits = u32::from(low - 0xDC00);
                            let scalar = 0x10000 + ((high_bits << 10) | low_bits);
                            let Some(ch) = char::from_u32(scalar) else {
                                return Err(JsonError::LoneSurrogate { pos: esc_pos });
                            };
                            out.push(ch);
                        } else if (0xDC00..=0xDFFF).contains(&code_unit) {
                            return Err(JsonError::LoneSurrogate { pos: esc_pos });
                        } else {
                            let Some(ch) = char::from_u32(u32::from(code_unit)) else {
                                return Err(JsonError::InvalidUnicodeEscape { pos: esc_pos });
                            };
                            out.push(ch);
                        }
                    }
                    _ => return Err(JsonError::InvalidEscape { pos: esc_pos }),
                }
                chunk_start = self.pos;
            } else if b < 0x20 {
                return Err(JsonError::UnescapedControlChar { pos: self.pos });
            } else {
                self.pos += 1;
            }
        }
        Err(JsonError::UnexpectedEof)
    }

    fn read_hex4(&mut self, err_pos: usize) -> Result<u16, JsonError> {
        let Some(slice) = self.bytes.get(self.pos..self.pos + 4) else {
            return Err(JsonError::InvalidUnicodeEscape { pos: err_pos });
        };
        let mut value: u16 = 0;
        for &b in slice {
            let digit = match b {
                b'0'..=b'9' => u16::from(b - b'0'),
                b'a'..=b'f' => u16::from(b - b'a' + 10),
                b'A'..=b'F' => u16::from(b - b'A' + 10),
                _ => return Err(JsonError::InvalidUnicodeEscape { pos: err_pos }),
            };
            value = (value << 4) | digit;
        }
        self.pos += 4;
        Ok(value)
    }

    fn read_number(&mut self) -> Result<JsonValue, JsonError> {
        let start = self.pos;
        if self.bytes.get(self.pos) == Some(&b'-') {
            self.pos += 1;
        }
        match self.bytes.get(self.pos) {
            Some(&b'0') => {
                self.pos += 1;
            }
            Some(&(b'1'..=b'9')) => {
                self.pos += 1;
                while let Some(&(b'0'..=b'9')) = self.bytes.get(self.pos) {
                    self.pos += 1;
                }
            }
            _ => return Err(JsonError::InvalidNumber { pos: start }),
        }

        let mut is_float = false;
        if self.bytes.get(self.pos) == Some(&b'.') {
            is_float = true;
            self.pos += 1;
            let frac_start = self.pos;
            while let Some(&(b'0'..=b'9')) = self.bytes.get(self.pos) {
                self.pos += 1;
            }
            if self.pos == frac_start {
                return Err(JsonError::InvalidNumber { pos: start });
            }
        }
        if matches!(self.bytes.get(self.pos), Some(&b'e' | &b'E')) {
            is_float = true;
            self.pos += 1;
            if matches!(self.bytes.get(self.pos), Some(&b'+' | &b'-')) {
                self.pos += 1;
            }
            let exp_start = self.pos;
            while let Some(&(b'0'..=b'9')) = self.bytes.get(self.pos) {
                self.pos += 1;
            }
            if self.pos == exp_start {
                return Err(JsonError::InvalidNumber { pos: start });
            }
        }

        let token = &self.src[start..self.pos];
        if !is_float {
            if let Ok(int_val) = token.parse::<i64>() {
                return Ok(JsonValue::Int(int_val));
            }
        }
        let float_val = token
            .parse::<f64>()
            .map_err(|_| JsonError::InvalidNumber { pos: start })?;
        if !float_val.is_finite() {
            return Err(JsonError::InvalidNumber { pos: start });
        }
        Ok(JsonValue::Float(float_val))
    }
}

/// Helper: read string field from object map with fallback.
#[inline]
pub fn opt_str<'a>(map: &'a BTreeMap<String, JsonValue>, key: &str, fallback: &'a str) -> &'a str {
    map.get(key).and_then(JsonValue::as_str).unwrap_or(fallback)
}

/// Helper: read boolean field from object map with fallback.
#[inline]
pub fn opt_bool(map: &BTreeMap<String, JsonValue>, key: &str, fallback: bool) -> bool {
    map.get(key)
        .and_then(JsonValue::as_bool)
        .unwrap_or(fallback)
}

/// Helper: read lenient `i32` field from object map with fallback.
#[inline]
pub fn opt_i32(map: &BTreeMap<String, JsonValue>, key: &str, fallback: i32) -> i32 {
    map.get(key)
        .and_then(JsonValue::as_lenient_i32)
        .unwrap_or(fallback)
}

/// Helper: read lenient `i64` field from object map with fallback.
#[inline]
pub fn opt_i64(map: &BTreeMap<String, JsonValue>, key: &str, fallback: i64) -> i64 {
    map.get(key)
        .and_then(JsonValue::as_lenient_i64)
        .unwrap_or(fallback)
}

/// Builds a JSON object from key/value pairs while preserving sorted map semantics.
pub fn object<const N: usize>(entries: [(&str, JsonValue); N]) -> JsonValue {
    JsonValue::Object(
        entries
            .into_iter()
            .map(|(key, value)| (key.to_owned(), value))
            .collect(),
    )
}

/// Compact, insertion-ordered JSON writer for fixed-order wire payloads.
#[derive(Debug, Default)]
pub struct JsonWriter {
    buf: String,
    depth_needs_comma: Vec<bool>,
}

impl JsonWriter {
    #[must_use]
    pub fn with_capacity(cap: usize) -> Self {
        Self {
            buf: String::with_capacity(cap),
            depth_needs_comma: Vec::with_capacity(4),
        }
    }

    fn sep(&mut self) {
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            if *needs_comma {
                self.buf.push(',');
            }
            *needs_comma = true;
        }
    }

    pub fn begin_object(&mut self) {
        self.sep();
        self.buf.push('{');
        self.depth_needs_comma.push(false);
    }

    pub fn end_object(&mut self) {
        self.depth_needs_comma.pop();
        self.buf.push('}');
    }

    pub fn begin_array(&mut self) {
        self.sep();
        self.buf.push('[');
        self.depth_needs_comma.push(false);
    }

    pub fn end_array(&mut self) {
        self.depth_needs_comma.pop();
        self.buf.push(']');
    }

    pub fn key(&mut self, key: &str) {
        self.sep();
        push_json_string(&mut self.buf, key);
        self.buf.push(':');
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = false;
        }
    }

    pub fn str(&mut self, key: &str, value: &str) {
        self.key(key);
        push_json_string(&mut self.buf, value);
        self.mark_value_done();
    }

    pub fn bool(&mut self, key: &str, value: bool) {
        self.key(key);
        self.buf.push_str(if value { "true" } else { "false" });
        self.mark_value_done();
    }

    pub fn u64(&mut self, key: &str, value: u64) {
        self.key(key);
        let _ = write!(&mut self.buf, "{value}");
        self.mark_value_done();
    }

    pub fn i64(&mut self, key: &str, value: i64) {
        self.key(key);
        let _ = write!(&mut self.buf, "{value}");
        self.mark_value_done();
    }

    pub fn f64(&mut self, key: &str, value: f64) {
        self.key(key);
        let finite = if value.is_finite() { value } else { 0.0 };
        let _ = write!(&mut self.buf, "{finite:.2}");
        self.mark_value_done();
    }

    pub fn null(&mut self, key: &str) {
        self.key(key);
        self.buf.push_str("null");
        self.mark_value_done();
    }

    pub fn raw_u64(&mut self, value: u64) {
        self.sep();
        let _ = write!(&mut self.buf, "{value}");
    }

    pub fn raw_i64(&mut self, value: i64) {
        self.sep();
        let _ = write!(&mut self.buf, "{value}");
    }

    pub fn raw_str(&mut self, value: &str) {
        self.sep();
        push_json_string(&mut self.buf, value);
    }

    pub fn str_array(&mut self, key: &str, values: &[String]) {
        self.key(key);
        self.begin_array();
        for value in values {
            self.raw_str(value);
        }
        self.end_array();
    }

    fn mark_value_done(&mut self) {
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    #[must_use]
    pub fn finish(self) -> String {
        self.buf
    }
}
