//! Minimal zero-dependency JSON parser for update manifests, hardened against
//! excessive nesting depth, duplicate keys, NUL bytes, and lone UTF-16 surrogates.

use crate::update_semver::is_c_space;

/// Self-contained JSON value representation for `update-manifest.json`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum JsonVal {
    Null,
    Bool(bool),
    /// Holds `Some(val)` when the token is a non-negative integer fitting in `u64`.
    Number(Option<u64>),
    String(String),
    Array(Vec<JsonVal>),
    Object(Vec<(String, JsonVal)>),
}

impl JsonVal {
    #[must_use]
    pub fn find(&self, key: &str) -> Option<&JsonVal> {
        let Self::Object(entries) = self else {
            return None;
        };
        for (k, v) in entries {
            if k == key {
                return Some(v);
            }
        }
        None
    }

    #[must_use]
    pub fn as_str(&self) -> Option<&str> {
        match self {
            Self::String(s) => Some(s.as_str()),
            _ => None,
        }
    }

    #[must_use]
    pub const fn as_bool(&self) -> Option<bool> {
        match self {
            Self::Bool(b) => Some(*b),
            _ => None,
        }
    }

    #[must_use]
    pub const fn as_u64(&self) -> Option<u64> {
        match self {
            Self::Number(u) => *u,
            _ => None,
        }
    }

    #[must_use]
    pub fn as_array(&self) -> Option<&[JsonVal]> {
        match self {
            Self::Array(arr) => Some(arr.as_slice()),
            _ => None,
        }
    }

    #[must_use]
    pub fn as_object(&self) -> Option<&[(String, JsonVal)]> {
        match self {
            Self::Object(obj) => Some(obj.as_slice()),
            _ => None,
        }
    }
}

/// Hardened minimal recursive-descent JSON parser.
pub struct MiniJsonParser<'a> {
    src: &'a [u8],
    pos: usize,
}

impl<'a> MiniJsonParser<'a> {
    pub const MAX_JSON_DEPTH: usize = 32;

    #[must_use]
    pub const fn new(src: &'a str) -> Self {
        Self {
            src: src.as_bytes(),
            pos: 0,
        }
    }

    #[must_use]
    pub fn parse(&mut self) -> Option<JsonVal> {
        self.skip_ws();
        let val = self.parse_value(0)?;
        self.skip_ws();
        if self.pos == self.src.len() {
            Some(val)
        } else {
            None
        }
    }

    fn skip_ws(&mut self) {
        while self.pos < self.src.len() && is_c_space(self.src[self.pos]) {
            self.pos += 1;
        }
    }

    fn consume(&mut self, expected: u8) -> bool {
        self.skip_ws();
        if self.pos < self.src.len() && self.src[self.pos] == expected {
            self.pos += 1;
            true
        } else {
            false
        }
    }

    fn parse_value(&mut self, depth: usize) -> Option<JsonVal> {
        if depth >= Self::MAX_JSON_DEPTH {
            return None;
        }
        self.skip_ws();
        let &ch = self.src.get(self.pos)?;
        match ch {
            b'"' => self.parse_string().map(JsonVal::String),
            b'{' => self.parse_object(depth + 1),
            b'[' => self.parse_array(depth + 1),
            b't' if self.src[self.pos..].starts_with(b"true") => {
                self.pos += 4;
                Some(JsonVal::Bool(true))
            }
            b'f' if self.src[self.pos..].starts_with(b"false") => {
                self.pos += 5;
                Some(JsonVal::Bool(false))
            }
            b'n' if self.src[self.pos..].starts_with(b"null") => {
                self.pos += 4;
                Some(JsonVal::Null)
            }
            b'-' | b'0'..=b'9' => self.parse_number(),
            _ => None,
        }
    }

    fn parse_hex4(&mut self) -> Option<u32> {
        let slice = self.src.get(self.pos..self.pos + 4)?;
        let mut code = 0u32;
        for &h in slice {
            let nibble = match h {
                b'0'..=b'9' => u32::from(h - b'0'),
                b'a'..=b'f' => u32::from(h - b'a' + 10),
                b'A'..=b'F' => u32::from(h - b'A' + 10),
                _ => return None,
            };
            code = (code << 4) | nibble;
        }
        self.pos += 4;
        Some(code)
    }

    fn parse_string(&mut self) -> Option<String> {
        if self.src.get(self.pos) != Some(&b'"') {
            return None;
        }
        self.pos += 1;
        let mut out = Vec::new();
        while self.pos < self.src.len() {
            let ch = self.src[self.pos];
            self.pos += 1;
            if ch == b'"' {
                return String::from_utf8(out).ok();
            }
            if ch < 0x20 {
                return None;
            }
            if ch == b'\\' {
                let &esc = self.src.get(self.pos)?;
                self.pos += 1;
                match esc {
                    b'"' => out.push(b'"'),
                    b'\\' => out.push(b'\\'),
                    b'/' => out.push(b'/'),
                    b'b' => out.push(0x08),
                    b'f' => out.push(0x0C),
                    b'n' => out.push(b'\n'),
                    b'r' => out.push(b'\r'),
                    b't' => out.push(b'\t'),
                    b'u' => {
                        let mut code = self.parse_hex4()?;
                        if code == 0 {
                            return None;
                        }
                        if (0xDC00..=0xDFFF).contains(&code) {
                            return None;
                        }
                        if (0xD800..=0xDBFF).contains(&code) {
                            if !self.src[self.pos..].starts_with(b"\\u") {
                                return None;
                            }
                            self.pos += 2;
                            let low = self.parse_hex4()?;
                            if !(0xDC00..=0xDFFF).contains(&low) {
                                return None;
                            }
                            code = 0x10000 + (((code - 0xD800) << 10) | (low - 0xDC00));
                        }
                        let scalar = char::from_u32(code)?;
                        let mut utf8 = [0u8; 4];
                        out.extend_from_slice(scalar.encode_utf8(&mut utf8).as_bytes());
                    }
                    _ => return None,
                }
            } else {
                out.push(ch);
            }
        }
        None
    }

    fn parse_number(&mut self) -> Option<JsonVal> {
        let start = self.pos;
        if self.src.get(self.pos) == Some(&b'-') {
            self.pos += 1;
        }
        if !matches!(self.src.get(self.pos), Some(b'0'..=b'9')) {
            return None;
        }
        let mut uval = 0u64;
        let mut ok_uint = self.src[start] != b'-';
        while let Some(&b) = self.src.get(self.pos) {
            if !b.is_ascii_digit() {
                break;
            }
            let digit = u64::from(b - b'0');
            if ok_uint && uval <= (u64::MAX - digit) / 10 {
                uval = uval * 10 + digit;
            } else {
                ok_uint = false;
            }
            self.pos += 1;
        }
        if self.src.get(self.pos) == Some(&b'.') {
            ok_uint = false;
            self.pos += 1;
            if !matches!(self.src.get(self.pos), Some(b'0'..=b'9')) {
                return None;
            }
            while matches!(self.src.get(self.pos), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        }
        if matches!(self.src.get(self.pos), Some(b'e' | b'E')) {
            ok_uint = false;
            self.pos += 1;
            if matches!(self.src.get(self.pos), Some(b'+' | b'-')) {
                self.pos += 1;
            }
            if !matches!(self.src.get(self.pos), Some(b'0'..=b'9')) {
                return None;
            }
            while matches!(self.src.get(self.pos), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        }
        Some(JsonVal::Number(ok_uint.then_some(uval)))
    }

    fn parse_array(&mut self, depth: usize) -> Option<JsonVal> {
        if depth > Self::MAX_JSON_DEPTH || !self.consume(b'[') {
            return None;
        }
        let mut arr = Vec::new();
        self.skip_ws();
        if self.src.get(self.pos) == Some(&b']') {
            self.pos += 1;
            return Some(JsonVal::Array(arr));
        }
        loop {
            arr.push(self.parse_value(depth)?);
            if self.consume(b']') {
                return Some(JsonVal::Array(arr));
            }
            if !self.consume(b',') {
                return None;
            }
        }
    }

    fn parse_object(&mut self, depth: usize) -> Option<JsonVal> {
        if depth > Self::MAX_JSON_DEPTH || !self.consume(b'{') {
            return None;
        }
        let mut entries: Vec<(String, JsonVal)> = Vec::new();
        self.skip_ws();
        if self.src.get(self.pos) == Some(&b'}') {
            self.pos += 1;
            return Some(JsonVal::Object(entries));
        }
        loop {
            self.skip_ws();
            let key = self.parse_string()?;
            if entries.iter().any(|(k, _)| k == &key) {
                return None;
            }
            if !self.consume(b':') {
                return None;
            }
            let val = self.parse_value(depth)?;
            entries.push((key, val));
            if self.consume(b'}') {
                return Some(JsonVal::Object(entries));
            }
            if !self.consume(b',') {
                return None;
            }
        }
    }
}

/// Convenience helper that parses a complete JSON document using [`MiniJsonParser`].
#[must_use]
pub fn parse_json(src: &str) -> Option<JsonVal> {
    MiniJsonParser::new(src).parse()
}
