//! SemVer 2.0.0 parsing and §11.4 prerelease precedence comparison, plus
//! ASCII whitespace trimming shared with other transport utilities.

use std::cmp::Ordering;

/// Matches C `std::isspace` in the default `"C"` locale (`' '`, `\t`, `\n`, `\x0B`, `\x0C`, `\r`).
pub(crate) const fn is_c_space(b: u8) -> bool {
    matches!(b, b' ' | b'\t' | b'\n' | 0x0B | 0x0C | b'\r')
}

/// Trims leading and trailing C-locale ASCII whitespace from `sv`.
pub(crate) fn trim_ascii_ws(sv: &str) -> &str {
    let bytes = sv.as_bytes();
    let mut start = 0usize;
    let mut end = bytes.len();
    while start < end && is_c_space(bytes[start]) {
        start += 1;
    }
    while end > start && is_c_space(bytes[end - 1]) {
        end -= 1;
    }
    // `start` and `end` only advance past single-byte ASCII characters.
    &sv[start..end]
}

/// Parsed semantic version (build metadata discarded).
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct SemVer {
    pub major: i32,
    pub minor: i32,
    pub patch: i32,
    pub prerelease: String,
}

fn parse_uint_component(part: &str) -> Option<i32> {
    let bytes = part.as_bytes();
    if bytes.is_empty() {
        return None;
    }
    if bytes.len() > 1 && bytes[0] == b'0' {
        return None;
    }
    let mut acc: u64 = 0;
    for &b in bytes {
        if !b.is_ascii_digit() {
            return None;
        }
        acc = acc * 10 + u64::from(b - b'0');
        if acc > 999_999 {
            return None;
        }
    }
    Some(acc as i32)
}

fn is_ascii_digits(s: &str) -> bool {
    !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit())
}

fn strip_leading_zeros(s: &str) -> &str {
    let bytes = s.as_bytes();
    let mut i = 0usize;
    while i + 1 < bytes.len() && bytes[i] == b'0' {
        i += 1;
    }
    &s[i..]
}

// SemVer 2.0.0 §11.4 dot-separated prerelease identifier comparison.
fn compare_prerelease_identifier(a: &str, b: &str) -> Ordering {
    if a == b {
        return Ordering::Equal;
    }
    let a_num = is_ascii_digits(a);
    let b_num = is_ascii_digits(b);
    if a_num && b_num {
        let an = strip_leading_zeros(a);
        let bn = strip_leading_zeros(b);
        return an
            .len()
            .cmp(&bn.len())
            .then_with(|| an.as_bytes().cmp(bn.as_bytes()));
    }
    if a_num != b_num {
        return if a_num {
            Ordering::Less
        } else {
            Ordering::Greater
        };
    }
    a.as_bytes().cmp(b.as_bytes())
}

fn compare_prerelease(a: &str, b: &str) -> Ordering {
    if a == b {
        return Ordering::Equal;
    }
    let mut iter_a = a.split('.');
    let mut iter_b = b.split('.');
    loop {
        match (iter_a.next(), iter_b.next()) {
            (None, None) => return Ordering::Equal,
            (None, Some(_)) => return Ordering::Less,
            (Some(_), None) => return Ordering::Greater,
            (Some(ia), Some(ib)) => {
                let ord = compare_prerelease_identifier(ia, ib);
                if ord != Ordering::Equal {
                    return ord;
                }
            }
        }
    }
}

/// Parses a SemVer string (with optional leading `v`/`V` and optional `+build` suffix).
#[must_use]
pub fn parse_semver(text: &str) -> Option<SemVer> {
    let mut s = trim_ascii_ws(text);
    if let Some(rest) = s.strip_prefix(['v', 'V']) {
        s = rest;
    }
    if let Some((before_plus, _)) = s.split_once('+') {
        s = before_plus;
    }
    let (core, pre) = match s.split_once('-') {
        Some((c, p)) => {
            if p.is_empty() {
                return None;
            }
            (c, p)
        }
        None => (s, ""),
    };

    let mut parts = core.split('.');
    let major = parse_uint_component(parts.next()?)?;
    let minor = parse_uint_component(parts.next()?)?;
    let patch = parse_uint_component(parts.next()?)?;
    if parts.next().is_some() {
        return None;
    }

    Some(SemVer {
        major,
        minor,
        patch,
        prerelease: pre.to_string(),
    })
}

/// Compares two parsed semantic versions according to SemVer 2.0.0 §11.
#[must_use]
pub fn compare_semver(a: &SemVer, b: &SemVer) -> Ordering {
    a.major
        .cmp(&b.major)
        .then_with(|| a.minor.cmp(&b.minor))
        .then_with(|| a.patch.cmp(&b.patch))
        .then_with(
            || match (a.prerelease.is_empty(), b.prerelease.is_empty()) {
                (true, true) => Ordering::Equal,
                (true, false) => Ordering::Greater,
                (false, true) => Ordering::Less,
                (false, false) => compare_prerelease(&a.prerelease, &b.prerelease),
            },
        )
}

/// Returns `true` if both versions parse cleanly and `candidate > current`.
#[must_use]
pub fn is_newer_version(candidate: &str, current: &str) -> bool {
    let (Some(cand), Some(cur)) = (parse_semver(candidate), parse_semver(current)) else {
        return false;
    };
    compare_semver(&cand, &cur) == Ordering::Greater
}
