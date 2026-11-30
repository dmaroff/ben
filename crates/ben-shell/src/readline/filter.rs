//! Removes Ben's messages from terminal output, leaving everything else untouched.
//!
//! A message is `ESC ] 7777 ; <payload>` ended by BEL or `ESC \`. Bash prints these to
//! send Ben data, such as the current command line, without it appearing on screen. The
//! payload must be printable ASCII and no longer than `MAX_MESSAGE_LEN` bytes including
//! the prefix. Anything else that starts like a message (malformed, overlong, or cut off
//! by the end of the stream) is passed through unchanged, so no output is ever silently
//! lost.
//!
//! State: `MessageFilter` holds the current position in the message grammar (`state`) and
//! the bytes of any sequence still in progress (`pending`). Those bytes are held back
//! only until the sequence is known to be a message or not.
//!
//! Functions:
//! - `MessageFilter::push` takes a chunk of output and returns the bytes to display and
//!   the payloads of any complete messages. Chunks can end anywhere, including mid-sequence.
//! - `MessageFilter::finish` ends the stream and returns any unfinished bytes to display.
//! - `feed` processes one byte against the current state. Private.
//! - `has_room` checks that a message is still within `MAX_MESSAGE_LEN`. Private.
//! - `abandon` displays the held bytes, because the sequence is not a message. Private.
//! - `complete` returns the payload of a finished message. Private.

const ESC: u8 = 0x1b;
const BEL: u8 = 0x07;
const BACKSLASH: u8 = b'\\';
const MESSAGE_PREFIX: &[u8] = b"\x1b]7777;";

/// Largest message accepted, counted from the start of its prefix.
pub const MAX_MESSAGE_LEN: usize = 16 * 1024;

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Filtered {
    /// Output to display: every byte that was not part of a message.
    pub display: Vec<u8>,
    /// The payload of each complete message, without its prefix or terminator.
    pub payloads: Vec<Vec<u8>>,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
enum State {
    #[default]
    Normal,
    /// Seen ESC; deciding whether a message might follow.
    Escape,
    /// Seen part of the message prefix.
    Prefix,
    /// Inside the payload.
    Body,
    /// Inside the payload, after an ESC that may start the `ESC \` terminator.
    BodyEscape,
}

#[derive(Debug, Default)]
pub struct MessageFilter {
    state: State,
    /// Bytes of the sequence in progress. Kept so they can be displayed unchanged
    /// if the sequence turns out not to be a valid message.
    pending: Vec<u8>,
}

impl MessageFilter {
    pub fn push(&mut self, chunk: &[u8]) -> Filtered {
        let mut out = Filtered::default();
        for &byte in chunk {
            self.feed(byte, &mut out);
        }
        out
    }

    /// Ends the stream. Returns any unfinished sequence so it can be displayed unchanged.
    pub fn finish(&mut self) -> Vec<u8> {
        self.state = State::Normal;
        std::mem::take(&mut self.pending)
    }

    fn feed(&mut self, byte: u8, out: &mut Filtered) {
        loop {
            match self.state {
                State::Normal => {
                    if byte == ESC {
                        self.pending.push(byte);
                        self.state = State::Escape;
                    } else {
                        out.display.push(byte);
                    }
                    return;
                }
                State::Escape => {
                    if byte == b']' {
                        self.pending.push(byte);
                        self.state = State::Prefix;
                        return;
                    }
                    self.abandon(out);
                }
                State::Prefix => {
                    if byte == MESSAGE_PREFIX[self.pending.len()] {
                        self.pending.push(byte);
                        if self.pending.len() == MESSAGE_PREFIX.len() {
                            self.state = State::Body;
                        }
                        return;
                    }
                    self.abandon(out);
                }
                State::Body => match byte {
                    BEL => {
                        self.complete(0, out);
                        return;
                    }
                    ESC if self.has_room() => {
                        self.pending.push(byte);
                        self.state = State::BodyEscape;
                        return;
                    }
                    b' '..=b'~' if self.has_room() => {
                        self.pending.push(byte);
                        return;
                    }
                    _ => self.abandon(out),
                },
                State::BodyEscape => {
                    if byte == BACKSLASH {
                        self.complete(1, out);
                        return;
                    }
                    self.abandon(out);
                }
            }
        }
    }

    fn has_room(&self) -> bool {
        self.pending.len() < MAX_MESSAGE_LEN
    }

    /// Displays the pending bytes unchanged. The current byte is then read again from the
    /// normal state, so an ESC that interrupted a sequence can start a new one.
    fn abandon(&mut self, out: &mut Filtered) {
        out.display.append(&mut self.pending);
        self.state = State::Normal;
    }

    fn complete(&mut self, terminator_len: usize, out: &mut Filtered) {
        let end = self.pending.len() - terminator_len;
        out.payloads
            .push(self.pending[MESSAGE_PREFIX.len()..end].to_vec());
        self.pending.clear();
        self.state = State::Normal;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn filter_chunks<'a>(chunks: impl IntoIterator<Item = &'a [u8]>) -> (Vec<u8>, Vec<Vec<u8>>) {
        let mut filter = MessageFilter::default();
        let mut display = Vec::new();
        let mut payloads = Vec::new();
        for chunk in chunks {
            let out = filter.push(chunk);
            display.extend(out.display);
            payloads.extend(out.payloads);
        }
        display.extend(filter.finish());
        (display, payloads)
    }

    fn payloads(texts: &[&str]) -> Vec<Vec<u8>> {
        texts.iter().map(|text| text.as_bytes().to_vec()).collect()
    }

    /// Checks the result for the whole input, for every byte on its own, and for every
    /// split into two chunks, so no boundary can change the outcome.
    fn assert_all_splits(input: &[u8], display: &[u8], texts: &[&str]) {
        let expected = payloads(texts);
        let (whole_display, whole_payloads) = filter_chunks([input]);
        assert_eq!(whole_display, display, "whole input");
        assert_eq!(whole_payloads, expected, "whole input");

        let (bytewise_display, bytewise_payloads) = filter_chunks(input.chunks(1));
        assert_eq!(bytewise_display, display, "one byte at a time");
        assert_eq!(bytewise_payloads, expected, "one byte at a time");

        for split in 0..=input.len() {
            let (display_out, payloads_out) = filter_chunks([&input[..split], &input[split..]]);
            assert_eq!(display_out, display, "split at {split}");
            assert_eq!(payloads_out, expected, "split at {split}");
        }
    }

    #[test]
    fn ordinary_text_passes_through() {
        let input = b"plain text\r\n";
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn ansi_sequences_pass_through() {
        let input = b"\x1b[31mred\x1b[0m\x1b[2K";
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn other_osc_sequences_pass_through() {
        let with_bel = b"\x1b]0;title\x07";
        let with_st = b"\x1b]2;title\x1b\\";
        assert_all_splits(with_bel, with_bel, &[]);
        assert_all_splits(with_st, with_st, &[]);
    }

    #[test]
    fn message_terminated_by_bel_is_removed() {
        assert_all_splits(
            b"before\x1b]7777;line=6c73;point=2\x07after",
            b"beforeafter",
            &["line=6c73;point=2"],
        );
    }

    #[test]
    fn message_terminated_by_st_is_removed() {
        assert_all_splits(b"\x1b]7777;x\x1b\\", b"", &["x"]);
    }

    #[test]
    fn several_messages_in_one_chunk_are_all_removed() {
        let (display, found) = filter_chunks([b"a\x1b]7777;one\x07b\x1b]7777;two\x07c".as_slice()]);
        assert_eq!(display, b"abc");
        assert_eq!(found, payloads(&["one", "two"]));
    }

    #[test]
    fn multibyte_utf8_split_across_chunks_is_preserved() {
        let input = "héllo ☃ 世界".as_bytes();
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn utf8_around_a_message_is_preserved() {
        assert_all_splits("é\x1b]7777;x\x07ü".as_bytes(), "éü".as_bytes(), &["x"]);
    }

    #[test]
    fn message_with_non_printable_byte_passes_through() {
        let input = b"\x1b]7777;ab\x01cd\x07";
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn message_with_non_ascii_passes_through() {
        let input = "\x1b]7777;é\x07".as_bytes();
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn message_interrupted_by_another_escape_passes_through() {
        let input = b"\x1b]7777;ab\x1b[0m";
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn prefix_mismatch_passes_through() {
        let input = b"\x1b]7778;x\x07";
        assert_all_splits(input, input, &[]);
    }

    #[test]
    fn escape_restarts_a_sequence() {
        assert_all_splits(b"\x1b]\x1b]7777;x\x07", b"\x1b]", &["x"]);
    }

    #[test]
    fn message_at_maximum_length_is_removed() {
        let payload = "a".repeat(MAX_MESSAGE_LEN - MESSAGE_PREFIX.len());
        let input = [MESSAGE_PREFIX, payload.as_bytes(), &[BEL]].concat();
        let (display, found) = filter_chunks([input.as_slice()]);
        assert!(display.is_empty());
        assert_eq!(found, payloads(&[payload.as_str()]));
    }

    #[test]
    fn overlong_message_passes_through_unchanged() {
        let payload = "a".repeat(MAX_MESSAGE_LEN);
        let input = [MESSAGE_PREFIX, payload.as_bytes(), &[BEL]].concat();
        let (display, found) = filter_chunks([input.as_slice()]);
        assert_eq!(display, input);
        assert!(found.is_empty());
    }

    #[test]
    fn incomplete_message_at_end_of_stream_passes_through() {
        assert_all_splits(b"x\x1b]7777;abc", b"x\x1b]7777;abc", &[]);
    }

    #[test]
    fn lone_escape_at_end_of_stream_passes_through() {
        assert_all_splits(b"x\x1b", b"x\x1b", &[]);
    }
}
