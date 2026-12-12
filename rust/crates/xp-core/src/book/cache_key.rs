// Slash, format prefix and up to 20 decimal digits of the native path hash.
pub const MAX_LEN: usize = 26;

pub fn key(mut hash: u64, xtc: bool, out: &mut [u8; MAX_LEN]) -> &[u8] {
    let mut start = out.len();
    loop {
        start -= 1;
        out[start] = b'0' + (hash % 10) as u8;
        hash /= 10;
        if hash == 0 {
            break;
        }
    }
    let prefix: &[u8] = if xtc { b"/xtc_" } else { b"/epub_" };
    out[start - prefix.len()..start].copy_from_slice(prefix);
    &out[start - prefix.len()..]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn legacy_folders() {
        let mut buf = [0; MAX_LEN];
        assert_eq!(key(0, false, &mut buf), b"/epub_0");
        assert_eq!(
            key(u64::MAX, false, &mut buf),
            b"/epub_18446744073709551615"
        );
        assert_eq!(key(123, true, &mut buf), b"/xtc_123");
    }
}
