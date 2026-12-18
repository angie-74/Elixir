mod pipe;
mod protocol;

use pipe::Pipe;
use protocol::{command, frame, handshake, simple, Decoder, CLOSE, FRAME, PING, PONG};
use serde_json::Value;
use std::collections::VecDeque;
use std::ffi::c_void;
use std::io::{self, ErrorKind};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

const DEADLINE: Duration = Duration::from_secs(5);
const WINDOW: Duration = Duration::from_secs(20);
const LIMIT: usize = 5;
type Notify = unsafe extern "C" fn(*mut c_void, u32, u32);

#[repr(u32)]
enum Event {
    Ready = 1,
    Active,
    Cleared,
    Simplifying,
    Fallback,
    Rejected,
    Timeout,
    Disconnected,
    Waiting,
}

struct Pending {
    revision: u64,
    clear_revision: u64,
    value: Value,
    due: Instant,
}

struct State {
    desired: Mutex<Pending>,
    stop: AtomicBool,
    callback: Notify,
    context: usize,
}

impl State {
    fn notify(&self, event: Event, code: u32) {
        unsafe { (self.callback)(self.context as *mut c_void, event as u32, code) }
    }
    fn update(&self, value: Value, delay: Duration) {
        let mut pending = self.desired.lock().unwrap();
        if value != pending.value {
            pending.revision += 1;
            if value.is_null() {
                pending.clear_revision = pending.revision;
            }
            pending.value = value;
            pending.due = Instant::now() + delay;
        } else if delay.is_zero() {
            pending.due = Instant::now();
        }
    }
}

struct Client {
    state: Arc<State>,
    worker: JoinHandle<()>,
}

struct Request {
    nonce: String,
    revision: u64,
    sent: Instant,
    clear: bool,
    fallback: bool,
}

#[derive(Default)]
struct Budget(VecDeque<Instant>);
impl Budget {
    fn acquire(&mut self, now: Instant) -> bool {
        while self
            .0
            .front()
            .is_some_and(|at| now.duration_since(*at) >= WINDOW)
        {
            self.0.pop_front();
        }
        if self.0.len() >= LIMIT {
            return false;
        }
        self.0.push_back(now);
        true
    }
}

struct Connection {
    ready: bool,
    published: Option<u64>,
    request: Option<Request>,
    simplify: Option<u64>,
    active: bool,
    last_clear: u64,
    opened: Instant,
}

impl Connection {
    fn new() -> Self {
        Self {
            ready: false,
            published: None,
            request: None,
            simplify: None,
            active: false,
            last_clear: 0,
            opened: Instant::now(),
        }
    }

    fn reply(&mut self, state: &State, msg: &Value) -> io::Result<()> {
        let error = msg["data"]["code"].as_u64().unwrap_or(0) as u32;
        if !self.ready {
            match (msg["cmd"].as_str(), msg["evt"].as_str()) {
                (Some("DISPATCH"), Some("READY")) => {
                    self.ready = true;
                    state.notify(Event::Ready, 0);
                }
                (_, Some("ERROR")) => {
                    state.notify(Event::Rejected, error);
                    return Err(ErrorKind::ConnectionRefused.into());
                }
                _ => {}
            }
            return Ok(());
        }
        let Some(current) = self.request.as_ref() else {
            return Ok(());
        };
        if msg["nonce"].as_str() != Some(current.nonce.as_str()) {
            return Ok(());
        }
        let rejected = msg["evt"] == "ERROR";
        if !rejected && (msg["cmd"] != "SET_ACTIVITY" || !msg["evt"].is_null()) {
            return Ok(());
        }
        let req = self.request.take().unwrap();
        if req.clear && rejected {
            state.notify(Event::Rejected, error);
            return Err(ErrorKind::ConnectionRefused.into());
        }
        if state.desired.lock().unwrap().revision != req.revision {
            return Ok(());
        }
        if rejected {
            if !req.clear && !req.fallback {
                self.simplify = Some(req.revision);
                state.notify(Event::Simplifying, error);
            } else {
                state.notify(Event::Rejected, error);
                return Err(ErrorKind::ConnectionRefused.into());
            }
        } else {
            self.published = Some(req.revision);
            state.notify(
                if req.clear {
                    Event::Cleared
                } else if req.fallback {
                    Event::Fallback
                } else {
                    Event::Active
                },
                0,
            );
        }
        Ok(())
    }

    fn send_if_needed(
        &mut self,
        state: &State,
        pipe: &mut Pipe,
        counter: &mut u64,
        budget: &mut Budget,
    ) -> io::Result<()> {
        let now = Instant::now();
        if !self.ready {
            if now.duration_since(self.opened) >= DEADLINE {
                return Err(ErrorKind::TimedOut.into());
            }
            return Ok(());
        }
        let desired = state.desired.lock().unwrap();
        let clear =
            desired.value.is_null() || (self.active && desired.clear_revision > self.last_clear);
        if let Some(request) = self.request.as_ref() {
            if request.clear || request.revision == desired.revision {
                if now.duration_since(request.sent) >= DEADLINE {
                    return Err(ErrorKind::TimedOut.into());
                }
                return Ok(());
            }
        }
        if self.published == Some(desired.revision) || (!clear && now < desired.due) {
            return Ok(());
        }
        if !clear && !budget.acquire(now) {
            return Ok(());
        }
        let fallback = !clear && self.simplify == Some(desired.revision);
        let revision = if clear {
            desired.clear_revision
        } else {
            desired.revision
        };
        let value = if clear {
            Value::Null
        } else if fallback {
            simple(&desired.value)
        } else {
            desired.value.clone()
        };
        drop(desired);
        *counter = counter.wrapping_add(1);
        pipe.write_all(&command(*counter, &value)?, &state.stop)?;
        self.request = Some(Request {
            nonce: counter.to_string(),
            revision,
            sent: Instant::now(),
            clear,
            fallback,
        });
        if clear {
            self.last_clear = revision;
        }
        self.active = !clear;
        Ok(())
    }

    fn session(
        &mut self,
        state: &State,
        pipe: &mut Pipe,
        id: &str,
        counter: &mut u64,
        budget: &mut Budget,
    ) -> io::Result<()> {
        pipe.write_all(&handshake(id)?, &state.stop)?;
        let mut decoder = Decoder::default();
        let mut bytes = [0; 4096];
        while !state.stop.load(Ordering::Acquire) {
            for _ in 0..8 {
                match pipe.read(&mut bytes, &state.stop) {
                    Ok(0) => return Err(ErrorKind::UnexpectedEof.into()),
                    Ok(n) => decoder.push(&bytes[..n])?,
                    Err(e) if e.kind() == ErrorKind::WouldBlock => break,
                    Err(e) => return Err(e),
                }
                while let Some((op, data)) = decoder.next()? {
                    match op {
                        PING => pipe.write_all(&frame(PONG, &data)?, &state.stop)?,
                        PONG => {}
                        FRAME => {
                            let msg = serde_json::from_slice::<Value>(&data)?;
                            self.reply(state, &msg)?;
                        }
                        CLOSE => {
                            let code = serde_json::from_slice::<Value>(&data)
                                .ok()
                                .and_then(|v| v["code"].as_u64())
                                .unwrap_or(0);
                            if code != 0 {
                                state.notify(Event::Rejected, code as u32);
                            }
                            return Err(ErrorKind::ConnectionAborted.into());
                        }
                        _ => return Err(ErrorKind::InvalidData.into()),
                    }
                }
            }
            self.send_if_needed(state, pipe, counter, budget)?;
            thread::park_timeout(Duration::from_millis(
                if self.request.is_some() || !self.ready {
                    25
                } else {
                    250
                },
            ));
        }
        Ok(())
    }
}

fn run(state: Arc<State>, id: String, prefix: String) {
    let mut nonce = 0;
    let mut budget = Budget::default();
    let mut delay = Duration::from_millis(250);
    let mut waiting = false;
    let mut start = 0;
    while !state.stop.load(Ordering::Acquire) {
        if state.desired.lock().unwrap().value.is_null() {
            waiting = false;
            thread::park();
            continue;
        }
        let pipe = (0..10).map(|n| (start + n) % 10).find_map(|index| {
            Pipe::connect(&prefix, index, &state.stop)
                .ok()
                .map(|p| (index, p))
        });
        if let Some((index, mut pipe)) = pipe {
            let mut session = Connection::new();
            let result = session.session(&state, &mut pipe, &id, &mut nonce, &mut budget);
            let refused = result
                .as_ref()
                .is_err_and(|e| e.kind() == ErrorKind::ConnectionRefused);
            if state.stop.load(Ordering::Acquire) || refused {
                if session.active {
                    if let Ok(clear) = command(nonce.wrapping_add(1), &Value::Null) {
                        let _ = pipe.write_all(&clear, &AtomicBool::new(false));
                    }
                }
                if state.stop.load(Ordering::Acquire) {
                    break;
                }
            }
            if session.ready && !refused {
                waiting = false;
                delay = Duration::from_millis(250);
            }
            start = if session.ready {
                index
            } else {
                (index + 1) % 10
            };
            if refused {
                delay = Duration::from_secs(5);
            } else if result.is_err_and(|e| e.kind() == ErrorKind::TimedOut) {
                state.notify(Event::Timeout, 0);
            } else if session.ready {
                state.notify(Event::Disconnected, 0);
            }
        } else if !waiting && !state.stop.load(Ordering::Acquire) {
            waiting = true;
            state.notify(Event::Waiting, 0);
        }
        thread::park_timeout(delay);
        delay = (delay * 2).min(Duration::from_secs(5));
    }
}

#[no_mangle]
unsafe extern "C" fn elixir_rpc_create(
    id: *const u8,
    length: usize,
    prefix: *const u16,
    units: usize,
    context: *mut c_void,
    callback: Option<Notify>,
) -> *mut Client {
    let Some(callback) = callback else {
        return std::ptr::null_mut();
    };
    if id.is_null()
        || !(17..=20).contains(&length)
        || units > 240
        || (units > 0 && prefix.is_null())
    {
        return std::ptr::null_mut();
    }
    let id = std::slice::from_raw_parts(id, length);
    if !id.iter().all(u8::is_ascii_digit) {
        return std::ptr::null_mut();
    }
    let id = String::from_utf8_lossy(id).into_owned();
    let prefix = if units == 0 {
        String::new()
    } else {
        let Ok(s) = String::from_utf16(std::slice::from_raw_parts(prefix, units)) else {
            return std::ptr::null_mut();
        };
        s
    };
    let state = Arc::new(State {
        desired: Mutex::new(Pending {
            revision: 0,
            clear_revision: 0,
            value: Value::Null,
            due: Instant::now(),
        }),
        stop: AtomicBool::new(false),
        callback,
        context: context as usize,
    });
    let shared = state.clone();
    let Ok(worker) = thread::Builder::new()
        .name("Elixir Discord IPC".into())
        .spawn(move || run(shared, id, prefix))
    else {
        return std::ptr::null_mut();
    };
    Box::into_raw(Box::new(Client { state, worker }))
}

#[no_mangle]
unsafe extern "C" fn elixir_rpc_update(
    client: *const Client,
    data: *const u8,
    size: usize,
    delay_ms: u32,
) -> bool {
    let Some(client) = client.as_ref() else {
        return false;
    };
    if size > 65536 || (size != 0 && data.is_null()) {
        return false;
    }
    let value = if size == 0 {
        Value::Null
    } else {
        let Some(v) = protocol::activity(std::slice::from_raw_parts(data, size)) else {
            return false;
        };
        v
    };
    client
        .state
        .update(value, Duration::from_millis(delay_ms.min(1000) as u64));
    client.worker.thread().unpark();
    true
}

#[no_mangle]
unsafe extern "C" fn elixir_rpc_destroy(client: *mut Client) {
    if !client.is_null() {
        let client = Box::from_raw(client);
        client.state.stop.store(true, Ordering::Release);
        client.worker.thread().unpark();
        let _ = client.worker.join();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    unsafe extern "C" fn noop(_: *mut c_void, _: u32, _: u32) {}

    fn state() -> State {
        State {
            desired: Mutex::new(Pending {
                revision: 0,
                clear_revision: 0,
                value: Value::Null,
                due: Instant::now(),
            }),
            stop: AtomicBool::new(false),
            callback: noop,
            context: 0,
        }
    }

    #[test]
    fn coalesces_updates_and_preserves_clear_before_the_next_game() {
        let state = state();
        state.update(json!({"details":"A"}), Duration::from_millis(750));
        state.update(json!({"details":"A"}), Duration::ZERO);
        let first = state.desired.lock().unwrap();
        assert_eq!(first.revision, 1);
        assert!(first.due <= Instant::now());
        drop(first);
        state.update(Value::Null, Duration::ZERO);
        state.update(json!({"details":"B"}), Duration::ZERO);
        let second = state.desired.lock().unwrap();
        assert_eq!(second.revision, 3);
        assert_eq!(second.clear_revision, 2);
    }

    #[test]
    fn rate_window_reopens_when_the_oldest_update_expires() {
        let now = Instant::now();
        let mut budget = Budget::default();
        for i in 0..LIMIT {
            assert!(budget.acquire(now + Duration::from_secs(i as u64)));
        }
        assert!(!budget.acquire(now + WINDOW - Duration::from_millis(1)));
        assert!(budget.acquire(now + WINDOW));
        assert!(!budget.acquire(now + WINDOW));
    }

    #[test]
    fn ignores_stale_and_unrelated_acknowledgements() {
        let state = state();
        state.update(json!({"type":0}), Duration::ZERO);
        let mut connection = Connection::new();
        connection.ready = true;
        connection.request = Some(Request {
            nonce: "1".into(),
            revision: 1,
            sent: Instant::now(),
            clear: false,
            fallback: false,
        });
        connection
            .reply(&state, &json!({"cmd":"SET_ACTIVITY","nonce":"other"}))
            .unwrap();
        connection
            .reply(&state, &json!({"cmd":"DISPATCH","nonce":"1"}))
            .unwrap();
        assert!(connection.request.is_some());
        state.update(Value::Null, Duration::ZERO);
        connection
            .reply(&state, &json!({"cmd":"SET_ACTIVITY","nonce":"1"}))
            .unwrap();
        assert!(connection.request.is_none());
        assert!(connection.published.is_none());
    }
}
