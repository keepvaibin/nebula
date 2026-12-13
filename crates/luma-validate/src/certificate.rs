//! A mod's TLS roots (`permissions/roots`, docs/modding/reference/services/net.md): PEM text holding one or more
//! X.509 certificates. Read here to their end, as the game's TLS library reads them when the mod first connects
//! (runtime/src/luma_net.cpp, PEM_read_bio_X509), so a damaged one is L211 at import and not a server that cannot be
//! trusted while playing (M-25). The structure is checked, not the dates or who signed: those are the connection's.

const BEGIN: &str = "-----BEGIN CERTIFICATE-----";
const END: &str = "-----END CERTIFICATE-----";

/// The phrase for why `text` is not a file of roots the game can read, or Ok when every certificate in it reads.
pub fn roots_problem(text: &[u8]) -> Result<(), &'static str> {
    // Text around the certificates (a comment, another encoding's letters in it) is not read.
    let text = String::from_utf8_lossy(text);
    let mut rest = text.as_ref();
    let mut found = 0usize;
    while let Some(begin) = rest.find(BEGIN) {
        rest = &rest[begin + BEGIN.len()..];
        let Some(end) = rest.find(END) else { return Err("Perm.RootPemBroken") };
        let Some(der) = base64(&rest[..end]) else { return Err("Perm.RootPemBroken") };
        if certificate(&der).is_none() {
            return Err("Perm.RootNotX509");
        }
        found += 1;
        rest = &rest[end + END.len()..];
    }
    if found == 0 { Err("Perm.RootNotPem") } else { Ok(()) }
}

/// Base64 with white space between its characters; None for any other character, a wrong length or padding inside.
fn base64(text: &str) -> Option<Vec<u8>> {
    let mut out = Vec::with_capacity(text.len() / 4 * 3);
    let (mut bits, mut held, mut count, mut pads) = (0u32, 0u32, 0usize, 0usize);
    for b in text.bytes().filter(|b| !b.is_ascii_whitespace()) {
        count += 1;
        if b == b'=' {
            pads += 1;
            continue;
        }
        let value = match b {
            b'A'..=b'Z' => b - b'A',
            b'a'..=b'z' => b - b'a' + 26,
            b'0'..=b'9' => b - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => return None,
        };
        if pads > 0 {
            return None;
        }
        bits = bits << 6 | u32::from(value);
        held += 6;
        if held >= 8 {
            held -= 8;
            out.push((bits >> held) as u8);
            bits &= (1 << held) - 1;
        }
    }
    // Four characters make three bytes; one or two of the last four may be padding, and no bits are left over.
    (count > 0 && count % 4 == 0 && pads <= 2 && bits == 0).then_some(out)
}

const BOOLEAN: u8 = 0x01;
const INTEGER: u8 = 0x02;
const BIT_STRING: u8 = 0x03;
const OCTET_STRING: u8 = 0x04;
const OID: u8 = 0x06;
const UTC_TIME: u8 = 0x17;
const GENERALIZED_TIME: u8 = 0x18;
const SEQUENCE: u8 = 0x30;
const SET: u8 = 0x31;
const VERSION: u8 = 0xa0;
const ISSUER_ID: u8 = 0x81;
const SUBJECT_ID: u8 = 0x82;
const EXTENSIONS: u8 = 0xa3;

/// DER values one after another.
struct Der<'a>(&'a [u8]);

impl<'a> Der<'a> {
    fn done(&self) -> bool {
        self.0.is_empty()
    }
    fn peek(&self) -> Option<u8> {
        self.0.first().copied()
    }
    /// The next value whatever it is: its tag and its contents. A length is written in its shortest form (DER).
    fn any(&mut self) -> Option<(u8, &'a [u8])> {
        let (&tag, rest) = self.0.split_first()?;
        // A tag number past 30 takes more bytes: no part of a certificate has one.
        if tag & 0x1f == 0x1f {
            return None;
        }
        let (&first, rest) = rest.split_first()?;
        let (length, rest) = if first < 0x80 {
            (usize::from(first), rest)
        } else {
            let n = usize::from(first & 0x7f);
            if n == 0 || n > 4 || rest.len() < n || rest[0] == 0 {
                return None;
            }
            let length = rest[..n].iter().fold(0usize, |a, &b| a << 8 | usize::from(b));
            if length < 0x80 {
                return None;
            }
            (length, &rest[n..])
        };
        if rest.len() < length {
            return None;
        }
        let (value, after) = rest.split_at(length);
        self.0 = after;
        Some((tag, value))
    }
    fn next(&mut self, tag: u8) -> Option<&'a [u8]> {
        if self.peek()? != tag {
            return None;
        }
        self.any().map(|(_, value)| value)
    }
}

/// An INTEGER's contents: at least one byte, no byte more than needed.
fn integer(v: &[u8]) -> Option<()> {
    let spare = v.len() > 1 && ((v[0] == 0 && v[1] < 0x80) || (v[0] == 0xff && v[1] >= 0x80));
    (!v.is_empty() && !spare).then_some(())
}

/// An object identifier: whole groups of 7 bits, none starting with a zero group.
fn oid(v: &[u8]) -> Option<()> {
    let mut first = true;
    for &b in v {
        if first && b == 0x80 {
            return None;
        }
        first = b & 0x80 == 0;
    }
    (!v.is_empty() && first).then_some(())
}

/// Which algorithm, with its parameters (any one value) when it has them.
fn algorithm<'a>(der: &mut Der<'a>) -> Option<&'a [u8]> {
    let whole = der.next(SEQUENCE)?;
    let mut inside = Der(whole);
    oid(inside.next(OID)?)?;
    if !inside.done() {
        inside.any()?;
    }
    inside.done().then_some(whole)
}

/// A name: a list of sets of `(type, value)`.
fn name(der: &mut Der) -> Option<()> {
    let mut sets = Der(der.next(SEQUENCE)?);
    while !sets.done() {
        let mut set = Der(sets.next(SET)?);
        if set.done() {
            return None;
        }
        while !set.done() {
            let mut one = Der(set.next(SEQUENCE)?);
            oid(one.next(OID)?)?;
            one.any()?;
            if !one.done() {
                return None;
            }
        }
    }
    Some(())
}

/// A time, `YYMMDDHHMMSSZ` or `YYYYMMDDHHMMSSZ`.
fn time(der: &mut Der) -> Option<()> {
    let (tag, v) = der.any()?;
    let digits = match tag {
        UTC_TIME => 12,
        GENERALIZED_TIME => 14,
        _ => return None,
    };
    if v.len() != digits + 1 || v[digits] != b'Z' || !v[..digits].iter().all(u8::is_ascii_digit) {
        return None;
    }
    let two = |at: usize| u32::from(v[at] - b'0') * 10 + u32::from(v[at + 1] - b'0');
    let at = digits - 10;
    ((1..=12).contains(&two(at)) && (1..=31).contains(&two(at + 2)) && two(at + 4) < 24 && two(at + 6) < 60 && two(at + 8) < 60).then_some(())
}

/// A BIT STRING's contents: how many bits of its last byte are not used (they are 0), then the bytes.
fn bits(v: &[u8]) -> Option<()> {
    let (&unused, bytes) = v.split_first()?;
    let clean = match bytes.last() {
        None => unused == 0,
        Some(last) => unused < 8 && last & ((1u16 << unused) - 1) as u8 == 0,
    };
    clean.then_some(())
}

/// A whole X.509 certificate (RFC 5280, section 4.1), nothing after it.
fn certificate(der: &[u8]) -> Option<()> {
    let mut outer = Der(der);
    let mut whole = Der(outer.next(SEQUENCE)?);
    if !outer.done() {
        return None;
    }
    let mut told = Der(whole.next(SEQUENCE)?);
    let signed_with = algorithm(&mut whole)?;
    let signature = whole.next(BIT_STRING)?;
    bits(signature)?;
    if signature.len() < 2 || !whole.done() {
        return None;
    }
    // What was signed: version, serial number, algorithm, issuer, dates, subject, key, then what a version 2 or 3 adds.
    let mut version = 1u8;
    if told.peek() == Some(VERSION) {
        let mut v = Der(told.next(VERSION)?);
        let number = v.next(INTEGER)?;
        // Version 1 is the one not written.
        if !v.done() || !matches!(number, [1] | [2]) {
            return None;
        }
        version = number[0] + 1;
    }
    integer(told.next(INTEGER)?)?;
    if algorithm(&mut told)? != signed_with {
        return None;
    }
    name(&mut told)?;
    let mut dates = Der(told.next(SEQUENCE)?);
    time(&mut dates)?;
    time(&mut dates)?;
    if !dates.done() {
        return None;
    }
    name(&mut told)?;
    let mut key = Der(told.next(SEQUENCE)?);
    algorithm(&mut key)?;
    let key_bits = key.next(BIT_STRING)?;
    bits(key_bits)?;
    if key_bits.len() < 2 || !key.done() {
        return None;
    }
    for id in [ISSUER_ID, SUBJECT_ID] {
        if told.peek() == Some(id) {
            bits(told.next(id)?)?;
            if version < 2 {
                return None;
            }
        }
    }
    if told.peek() == Some(EXTENSIONS) {
        let mut wrapped = Der(told.next(EXTENSIONS)?);
        let mut list = Der(wrapped.next(SEQUENCE)?);
        if version != 3 || !wrapped.done() || list.done() {
            return None;
        }
        let mut seen: Vec<&[u8]> = Vec::new();
        while !list.done() {
            let mut one = Der(list.next(SEQUENCE)?);
            let id = one.next(OID)?;
            oid(id)?;
            if seen.contains(&id) {
                return None;
            }
            seen.push(id);
            if one.peek() == Some(BOOLEAN) {
                // FALSE is the one not written.
                if one.next(BOOLEAN)? != [0xff] {
                    return None;
                }
            }
            one.next(OCTET_STRING)?;
            if !one.done() {
                return None;
            }
        }
    }
    told.done().then_some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The test mods' own roots (tests/mods/net), made by the same library the game reads them with.
    const ROOT: &str = include_str!("../../../tests/mods/net/mods/net-tls/certs/root.pem");
    const SERVER: &str = include_str!("../../../tests/mods/net/mods/net-tls/certs/server.pem");

    fn der_of(pem: &str) -> Vec<u8> {
        let body = pem.split(BEGIN).nth(1).unwrap().split(END).next().unwrap();
        base64(body).unwrap()
    }

    fn pem_of(der: &[u8]) -> String {
        const SET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut text = String::new();
        for c in der.chunks(3) {
            let n = u32::from(c[0]) << 16 | u32::from(*c.get(1).unwrap_or(&0)) << 8 | u32::from(*c.get(2).unwrap_or(&0));
            for i in 0..4 {
                text.push(if i <= c.len() { SET[(n >> (18 - 6 * i) & 63) as usize] as char } else { '=' });
            }
        }
        let lines: Vec<&str> = (0..text.len()).step_by(64).map(|i| &text[i..(i + 64).min(text.len())]).collect();
        format!("{BEGIN}\n{}\n{END}\n", lines.join("\n"))
    }

    #[test]
    fn real_roots_read_alone_and_together() {
        for pem in [ROOT, SERVER] {
            assert_eq!(roots_problem(pem.as_bytes()), Ok(()));
            assert_eq!(der_of(&pem_of(&der_of(pem))), der_of(pem));
        }
        let both = format!("# the test server's\r\n{ROOT}\nand its own\n{SERVER}");
        assert_eq!(roots_problem(both.as_bytes()), Ok(()));
    }

    /// The mark alone is no certificate (M-25), and one good certificate does not carry a broken one beside it.
    #[test]
    fn the_mark_alone_is_refused_with_why() {
        for (text, why) in [
            (String::new(), "Perm.RootNotPem"),
            ("a certificate".into(), "Perm.RootNotPem"),
            (BEGIN.to_string(), "Perm.RootPemBroken"),
            (format!("{BEGIN}\nMIIB\n"), "Perm.RootPemBroken"),
            (format!("{BEGIN}\nMII!\n{END}\n"), "Perm.RootPemBroken"),
            (format!("{BEGIN}\nMIIBB\n{END}\n"), "Perm.RootPemBroken"),
            (format!("{BEGIN}\n{END}\n"), "Perm.RootPemBroken"),
            (format!("{BEGIN}\nMIIB\n{END}\n"), "Perm.RootNotX509"),
            (format!("{ROOT}{BEGIN}\nMIIB\n{END}\n"), "Perm.RootNotX509"),
            (pem_of(&[0x30, 0x03, 0x02, 0x01, 0x01]), "Perm.RootNotX509"),
        ] {
            assert_eq!(roots_problem(text.as_bytes()), Err(why), "{text}");
        }
    }

    /// Cut at any place, with a byte more, or with a length changed, the certificate no longer reads; no byte changed
    /// anywhere makes the reader fail otherwise than by saying so.
    #[test]
    fn a_damaged_certificate_does_not_read() {
        let der = der_of(ROOT);
        assert!(certificate(&der).is_some());
        for cut in 0..der.len() {
            assert!(certificate(&der[..cut]).is_none(), "cut at {cut}");
        }
        assert!(certificate(&[der.as_slice(), &[0]].concat()).is_none());
        let mut refused = 0usize;
        for at in 0..der.len() {
            for bit in 0..8 {
                let mut changed = der.clone();
                changed[at] ^= 1 << bit;
                refused += usize::from(certificate(&changed).is_none());
            }
        }
        // The keys, the signature and the names' letters are data: any value reads. Every structure byte does not.
        assert!(refused > 500, "{refused}");
    }

    #[test]
    fn base64_takes_only_whole_groups() {
        assert_eq!(base64("TWFu").as_deref(), Some(&b"Man"[..]));
        assert_eq!(base64(" TW\r\nE= ").as_deref(), Some(&b"Ma"[..]));
        assert_eq!(base64("TQ==").as_deref(), Some(&b"M"[..]));
        for bad in ["", "TWF", "T===", "TW=u", "TWF-", "TR=="] {
            assert_eq!(base64(bad), None, "{bad}");
        }
    }
}
