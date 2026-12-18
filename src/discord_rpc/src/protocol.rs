use serde_json::{json, Value};
use std::io::{self, ErrorKind};

pub const HANDSHAKE: u32 = 0;
pub const FRAME: u32 = 1;
pub const CLOSE: u32 = 2;
pub const PING: u32 = 3;
pub const PONG: u32 = 4;
const MAX_FRAME: usize = 16 * 1024;

pub fn frame(op: u32, payload: &[u8]) -> io::Result<Vec<u8>> {
    if payload.len() > MAX_FRAME || op > PONG {
        return Err(ErrorKind::InvalidInput.into());
    }
    let mut bytes = Vec::with_capacity(8 + payload.len());
    bytes.extend(op.to_le_bytes());
    bytes.extend((payload.len() as u32).to_le_bytes());
    bytes.extend_from_slice(payload);
    Ok(bytes)
}

pub fn handshake(id: &str) -> io::Result<Vec<u8>> {
    frame(
        HANDSHAKE,
        json!({"v": 1, "client_id": id}).to_string().as_bytes(),
    )
}

pub fn command(nonce: u64, activity: &Value) -> io::Result<Vec<u8>> {
    let payload = json!({
        "cmd": "SET_ACTIVITY",
        "args": {"pid": std::process::id(), "activity": activity},
        "nonce": nonce.to_string()
    });
    frame(FRAME, payload.to_string().as_bytes())
}

#[derive(Default)]
pub struct Decoder {
    bytes: Vec<u8>,
}

impl Decoder {
    pub fn push(&mut self, data: &[u8]) -> io::Result<()> {
        if data.len() > MAX_FRAME + 8 || self.bytes.len() > MAX_FRAME + 8 {
            return Err(ErrorKind::InvalidData.into());
        }
        self.bytes.extend_from_slice(data);
        Ok(())
    }

    pub fn next(&mut self) -> io::Result<Option<(u32, Vec<u8>)>> {
        if self.bytes.len() < 8 {
            return Ok(None);
        }
        let op = u32::from_le_bytes(self.bytes[0..4].try_into().unwrap());
        let length = u32::from_le_bytes(self.bytes[4..8].try_into().unwrap()) as usize;
        if length > MAX_FRAME || op > PONG {
            return Err(ErrorKind::InvalidData.into());
        }
        if self.bytes.len() < 8 + length {
            return Ok(None);
        }
        let payload = self.bytes[8..8 + length].to_vec();
        self.bytes.drain(..8 + length);
        Ok(Some((op, payload)))
    }
}

fn text(input: &Value) -> Option<String> {
    let clean: String = input
        .as_str()?
        .chars()
        .filter(|c| !c.is_control())
        .collect();
    let mut remaining: usize = 128;
    let s: String = clean
        .trim()
        .chars()
        .take_while(|c| {
            if let Some(n) = remaining.checked_sub(c.len_utf16()) {
                remaining = n;
                true
            } else {
                false
            }
        })
        .collect();
    let mut value = s.trim_end().to_owned();
    if value.is_empty() {
        return None;
    }
    if value.chars().count() == 1 {
        value.push('\u{2800}');
    }
    Some(value)
}

fn valid_button(value: &Value) -> Option<Value> {
    let label = value.get(0)?.as_str()?.trim();
    let url = value.get(1)?.as_str()?.trim();
    if label.is_empty()
        || label.len() > 31
        || label.chars().any(char::is_control)
        || !url.starts_with("https://www.roblox.com/")
        || url.encode_utf16().count() > 512
        || url.chars().any(|c| c.is_whitespace() || c.is_control())
    {
        return None;
    }
    Some(json!({"label":label,"url":url}))
}

pub fn activity(input: &[u8]) -> Option<Value> {
    let source = serde_json::from_slice::<Value>(input).ok()?;
    if !source.is_object() {
        return None;
    }
    let mut result = json!({"type":0});
    for key in ["details", "state"] {
        if let Some(s) = text(&source[key]) {
            result[key] = Value::String(s);
        }
    }
    if result["details"].is_string() {
        result["status_display_type"] = json!(2);
    }
    for key in ["start", "end"] {
        if let Some(t) = source[key].as_u64().filter(|n| *n > 0) {
            result["timestamps"][key] = json!(t.min(253402300799) * 1000);
        }
    }
    for (asset, description) in [("large_image", "large_text"), ("small_image", "small_text")] {
        if let Some(key) = source[asset].as_str().filter(|s| {
            !s.is_empty() && s.encode_utf16().count() <= 256 && !s.chars().any(char::is_control)
        }) {
            result["assets"][asset] = json!(key);
            if let Some(s) = text(&source[description]) {
                result["assets"][description] = Value::String(s);
            }
        }
    }
    if let Some(buttons) = source["buttons"].as_array() {
        let valid: Vec<_> = buttons.iter().filter_map(valid_button).take(2).collect();
        if !valid.is_empty() {
            result["buttons"] = Value::Array(valid);
        }
    }
    Some(result)
}

pub fn simple(original: &Value) -> Value {
    let mut basic = json!({"type":0});
    for key in ["details", "state", "timestamps"] {
        if !original[key].is_null() {
            basic[key] = original[key].clone();
        }
    }
    basic
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn partial_and_multiple_frames() {
        let mut decoder = Decoder::default();
        let a = frame(PING, b"123").unwrap();
        let b = frame(FRAME, b"xyz").unwrap();
        for c in &a[..a.len() - 1] {
            decoder.push(&[*c]).unwrap();
            assert!(decoder.next().unwrap().is_none());
        }
        decoder
            .push(&[&a[a.len() - 1..], b.as_slice()].concat())
            .unwrap();
        assert_eq!(decoder.next().unwrap(), Some((PING, b"123".to_vec())));
        assert_eq!(decoder.next().unwrap(), Some((FRAME, b"xyz".to_vec())));
        assert!(decoder.next().unwrap().is_none());
    }

    #[test]
    fn rejects_oversize_and_unknown_frames() {
        assert!(frame(FRAME, &vec![0; MAX_FRAME + 1]).is_err());
        for hdr in [[1, 0, 0, 0, 255, 255, 255, 255], [5, 0, 0, 0, 0, 0, 0, 0]] {
            let mut decoder = Decoder::default();
            decoder.push(&hdr).unwrap();
            assert!(decoder.next().is_err());
        }
    }

    #[test]
    fn serializes_status_buttons_and_timestamps() {
        let title = "🚀".repeat(80);
        let input = json!({"details": title, "state":"\n X ","start":1795558251i64,"end":u64::MAX,
          "large_image":"a".repeat(257), "small_image":"b".repeat(256),
          "buttons":[["unknown","https://example.org"],["a".repeat(32),"https://www.roblox.com/1"],
          ["Join","https://www.roblox.com/2"],["Page","https://www.roblox.com/3"],["Other","https://www.roblox.com/4"]]});
        let a = activity(input.to_string().as_bytes()).unwrap();
        assert_eq!(a["type"], 0);
        assert_eq!(a["status_display_type"], 2);
        assert_eq!(a["details"], "🚀".repeat(64));
        assert_eq!(a["state"], "X\u{2800}");
        assert_eq!(a["timestamps"]["start"], 1795558251000i64);
        assert_eq!(a["timestamps"]["end"], 253402300799000i64);
        assert!(a["assets"]["large_image"].is_null());
        assert_eq!(a["assets"]["small_image"], "b".repeat(256));
        assert_eq!(a["buttons"].as_array().unwrap().len(), 2);
        assert_eq!(a["buttons"][0]["label"], "Join");
        let fallback = simple(&a);
        assert_eq!(fallback["details"], a["details"]);
        assert!(fallback.get("buttons").is_none() && fallback.get("assets").is_none());
    }

    #[test]
    fn private_activity_includes_no_game_metadata() {
        assert_eq!(
            activity(br#"{"start":17,"party":{"id":"example"}}"#).unwrap(),
            json!({"type":0,"timestamps":{"start":17000}})
        );
        let clear = command(7, &Value::Null).unwrap();
        let payload: Value = serde_json::from_slice(&clear[8..]).unwrap();
        assert_eq!(payload["cmd"], "SET_ACTIVITY");
        assert_eq!(payload["nonce"], "7");
        assert_eq!(payload["args"]["pid"], std::process::id());
        assert!(payload["args"]["activity"].is_null());
    }
}
