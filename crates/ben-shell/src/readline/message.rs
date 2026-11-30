//! The bash line message: what bash sends to Ben after a read or replace key press. It holds
//! the request number of the command that caused it, the command line, and the cursor
//! position. Test-only until the readline API is wired into `run`.
//!
//! `BashLineMessage` is plain data. `parse` turns the payload bytes, as the filter hands
//! them over, into that data. It holds no state.

/// The command line and cursor, as bash sends them. The cursor is a byte offset.
#[derive(Debug, PartialEq, Eq)]
pub struct BashLineMessage {
    pub request: u64,
    pub line: String,
    pub cursor: usize,
}

impl BashLineMessage {
    /// Parses a payload of the form `request=<n>;line=<hex>;point=<cursor>`. Returns `None`
    /// if the payload is malformed, including when the line is not valid UTF-8.
    pub fn parse(payload: &[u8]) -> Option<Self> {
        let text = std::str::from_utf8(payload).ok()?;
        let (request, rest) = text.strip_prefix("request=")?.split_once(';')?;
        let (hex, cursor) = rest.strip_prefix("line=")?.split_once(";point=")?;
        Some(Self {
            request: request.parse().ok()?,
            line: decode_hex(hex)?,
            cursor: cursor.parse().ok()?,
        })
    }
}

fn decode_hex(hex: &str) -> Option<String> {
    if !hex.len().is_multiple_of(2) {
        return None;
    }
    let bytes = (0..hex.len())
        .step_by(2)
        .map(|index| {
            let pair = hex.get(index..index + 2)?;
            u8::from_str_radix(pair, 16).ok()
        })
        .collect::<Option<Vec<u8>>>()?;
    String::from_utf8(bytes).ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_request_line_and_cursor() {
        let message = BashLineMessage::parse(b"request=1;line=6c73202d6c;point=5");
        assert_eq!(
            message,
            Some(BashLineMessage {
                request: 1,
                line: "ls -l".to_string(),
                cursor: 5,
            })
        );
    }

    #[test]
    fn parses_an_empty_line() {
        let message = BashLineMessage::parse(b"request=2;line=;point=0");
        assert_eq!(
            message,
            Some(BashLineMessage {
                request: 2,
                line: String::new(),
                cursor: 0,
            })
        );
    }

    #[test]
    fn cursor_is_a_byte_offset() {
        // "é" is two bytes, so a cursor after it is at byte 2.
        let message = BashLineMessage::parse(b"request=3;line=c3a9;point=2");
        assert_eq!(
            message,
            Some(BashLineMessage {
                request: 3,
                line: "é".to_string(),
                cursor: 2,
            })
        );
    }

    #[test]
    fn rejects_a_missing_request() {
        assert_eq!(BashLineMessage::parse(b"line=6c73;point=0"), None);
    }

    #[test]
    fn rejects_a_non_numeric_request() {
        assert_eq!(BashLineMessage::parse(b"request=x;line=6c73;point=0"), None);
    }

    #[test]
    fn rejects_a_missing_cursor() {
        assert_eq!(BashLineMessage::parse(b"request=1;line=6c73"), None);
    }

    #[test]
    fn rejects_a_non_numeric_cursor() {
        assert_eq!(BashLineMessage::parse(b"request=1;line=6c73;point=x"), None);
    }

    #[test]
    fn rejects_odd_length_hex() {
        assert_eq!(BashLineMessage::parse(b"request=1;line=6c7;point=0"), None);
    }

    #[test]
    fn rejects_non_hex_characters() {
        assert_eq!(BashLineMessage::parse(b"request=1;line=zz;point=0"), None);
    }

    #[test]
    fn rejects_a_line_that_is_not_utf8() {
        assert_eq!(BashLineMessage::parse(b"request=1;line=ff;point=0"), None);
    }
}
