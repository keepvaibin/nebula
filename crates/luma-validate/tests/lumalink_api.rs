//! What LumaLink matches on. Its repository pins a commit of its own and builds this crate from the tree under test, so a
//! case added to one of these types stops its build there, and with it every mod test, while nothing here fails.
use luma_validate::zip::Unpacked;

/// LumaLink's read of one entry (crates/lumalink-core/src/luma_file.rs, unpack_checked), without a catch-all arm.
fn in_words(found: Unpacked) -> &'static str {
    match found {
        Unpacked::Done { bytes: Some(_), crc_ok: true, .. } => "data",
        Unpacked::Done { .. } | Unpacked::OverLimit => "differs",
        Unpacked::Broken => "broken",
    }
}

#[test]
fn an_unpacked_entry_has_the_cases_lumalink_knows() {
    assert_eq!(in_words(Unpacked::Done { bytes: Some(vec![1]), size: 1, crc_ok: true }), "data");
    assert_eq!(in_words(Unpacked::OverLimit), "differs");
    assert_eq!(in_words(Unpacked::Broken), "broken");
}
