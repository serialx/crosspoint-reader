pub use xp_core::json::parse_number::Number;

pub fn parse(bytes: &[u8]) -> Result<Number, super::Error> {
    xp_core::json::parse_number::parse(bytes.iter().copied()).ok_or(super::Error::InvalidInput)
}
