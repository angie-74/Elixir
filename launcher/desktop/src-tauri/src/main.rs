#![windows_subsystem = "windows"]

mod catalog;
mod media;
mod native;
mod market;
mod friends;
mod connections;

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::{
    env,
    io::{self, BufRead, Read, Write},
    path::PathBuf,
    process::ExitCode,
    thread,
};
use tauri::{
    webview::NewWindowResponse, AppHandle, Manager, State, WebviewWindow, WebviewWindowBuilder,
};
use tokio::sync::{mpsc, Mutex};

const MAX_LINE: usize = 1 << 20;

#[derive(Clone, Serialize, Deserialize)]
struct Layout {
    animations: bool,
    news: bool,
    #[serde(default)]
    compact: bool,
    #[serde(default)]
    pins: Vec<String>,
    #[serde(default, rename = "profilePins", skip_serializing_if = "std::collections::BTreeMap::is_empty")]
    profile_pins: std::collections::BTreeMap<String, Vec<String>>,
}

#[tauri::command]
fn save_layout(state: State<'_, Bridge>, layout: Layout) -> Result<(), String> {
    let temp = state.root.join(format!("home-layout-{}.tmp", std::process::id()));
    let bytes = serde_json::to_vec(&layout).map_err(|e| e.to_string())?;
    let mut file = std::fs::File::create_new(&temp).map_err(|e| e.to_string())?;
    let write = file.write_all(&bytes);
    drop(file);
    write
        .and_then(|_| std::fs::rename(&temp, state.root.join("home-layout.json")))
        .map_err(|e| {
            let _ = std::fs::remove_file(&temp);
            e.to_string()
        })
}

#[derive(Clone, Serialize)]
struct Startup {
    page: String,
    version: String,
    layout: Option<Layout>,
}

struct Bridge {
    root: PathBuf,
    startup: Startup,
    responses: Mutex<mpsc::Receiver<Value>>,
    apk: Mutex<Option<String>>,
}

impl Bridge {
    fn new(responses: mpsc::Receiver<Value>) -> Option<Self> {
        let mut args = env::args_os().skip(1);
        let mut root = PathBuf::new();
        let mut page = String::new();
        let mut version = String::new();
        while let Some(name) = args.next() {
            let value = args.next()?;
            match name.to_str()? {
                "--root" => root = PathBuf::from(value),
                "--version" => version = value.into_string().ok()?,
                "--page" => page = value.into_string().ok()?,
                _ => return None,
            }
        }
        if !root.is_absolute() || version.is_empty() || !native::inherited_pipes() {
            return None;
        }
        let layout = std::fs::File::open(root.join("home-layout.json"))
            .ok()
            .and_then(|file| serde_json::from_reader(file.take(65536)).ok());
        Some(Self {
            root,
            startup: Startup {
                page,
                version,
                layout,
            },
            responses: Mutex::new(responses),
            apk: Mutex::new(None),
        })
    }
}

fn read_reply(input: &mut impl BufRead) -> io::Result<Option<Value>> {
    let mut bytes = Vec::new();
    let count = input
        .take(MAX_LINE as u64 + 1)
        .read_until(b'\n', &mut bytes)?;
    if count == 0 {
        return Ok(None);
    }
    if !bytes.ends_with(b"\n") {
        return Err(io::ErrorKind::InvalidData.into());
    }
    let reply: Value = serde_json::from_slice(&bytes)?;
    if !reply.is_object() {
        return Err(io::ErrorKind::InvalidData.into());
    }
    Ok(Some(reply))
}

fn listen(app: AppHandle, responses: mpsc::Sender<Value>) {
    let mut input = io::stdin().lock();
    loop {
        match read_reply(&mut input) {
            Ok(Some(value)) => {
                if responses.blocking_send(value).is_err() {
                    return;
                }
            }
            Ok(None) => break app.exit(0),
            Err(_) => break app.exit(1),
        }
    }
}

#[tauri::command]
fn startup(state: State<'_, Bridge>) -> Startup {
    state.startup.clone()
}

#[tauri::command]
async fn host(
    window: WebviewWindow,
    state: State<'_, Bridge>,
    mut request: Value,
) -> Result<Value, String> {
    match request.get("action").and_then(Value::as_str) {
        Some("attach") => request["hwnd"] = Value::from(native::hwnd(&window)?),
        Some("install-validate") => {
            let approved = state.apk.lock().await;
            if approved.is_none() || request["path"].as_str() != approved.as_deref() {
                return Err("Choose the package in the file picker first.".into());
            }
        }
        Some(_) => {}
        None => return Err("Missing launcher action.".into()),
    }
    let mut line = serde_json::to_vec(&request).map_err(|e| e.to_string())?;
    if line.len() > MAX_LINE {
        return Err("Launcher request exceeds 1 MiB.".into());
    }
    line.push(b'\n');
    let mut responses = state.responses.lock().await;
    let sent = tauri::async_runtime::spawn_blocking(move || {
        let mut output = io::stdout().lock();
        output.write_all(&line)?;
        output.flush()
    })
    .await
    .map_err(|e| e.to_string())?;
    if sent.is_err() {
        window.app_handle().exit(1);
        return Err("The launcher connection closed.".into());
    }
    responses
        .recv()
        .await
        .ok_or_else(|| "The launcher connection closed.".into())
}

#[tauri::command]
async fn window_action(window: WebviewWindow, action: String) -> Result<(), String> {
    match action.as_str() {
        "minimize" => window.minimize(),
        "maximize" => window.is_maximized().and_then(|maximized| {
            if maximized {
                window.unmaximize()
            } else {
                window.maximize()
            }
        }),
        "close" => window.close(),
        "drag" => window.start_dragging(),
        _ => return Err("Unknown window action.".into()),
    }
    .map_err(|e| e.to_string())
}

fn main() -> ExitCode {
    let (sender, receiver) = mpsc::channel(1);
    let Some(bridge) = Bridge::new(receiver) else {
        return ExitCode::from(2);
    };
    native::use_launcher_identity();
    let commands: fn(tauri::ipc::Invoke<tauri::Wry>) -> bool = tauri::generate_handler![
        startup,
        host,
        window_action,
        save_layout,
        native::open_external,
        native::pick_apk,
        native::import_flags,
        catalog::catalog,
        catalog::chart_categories,
        catalog::profile_games,
        connections::connections,
        connections::sync_connections,
        friends::friends,
        friends::profiles,
        friends::avatars,
        friends::avatar,
        friends::communities,
        friends::community_images,
        market::marketplace,
        market::item_images,
        catalog::game_stats,
        media::artwork,
        media::news
    ];
    let result = tauri::Builder::default()
        .manage(bridge)
        .setup(move |app| {
            let icon = image::load_from_memory(include_bytes!("../../dist/elixir.png"))?.into_rgba8();
            let (width, height) = icon.dimensions();
            let window = WebviewWindowBuilder::from_config(app, &app.config().app.windows[0])?
                .icon(tauri::image::Image::new_owned(icon.into_raw(), width, height))?
                .on_navigation(|url| {
                    matches!(
                        (url.scheme(), url.host_str()),
                        ("http" | "https", Some("tauri.localhost")) | ("tauri", Some("localhost"))
                    )
                })
                .on_new_window(|_, _| NewWindowResponse::Deny)
                .build()?;
            native::configure_window(&window)?;
            let handle = app.handle().clone();
            thread::Builder::new()
                .name("launcher-input".into())
                .spawn(move || listen(handle, sender))?;
            Ok(())
        })
        .on_window_event(|window, event| {
            if window.label() == "main" && matches!(event, tauri::WindowEvent::Destroyed) {
                for (label, sync) in window.app_handle().webview_windows() {
                    if label.starts_with("roblox-sync-") {
                        let _ = sync.destroy();
                    }
                }
            }
        })
        .invoke_handler(move |invoke| {
            invoke.message.webview_ref().label() == "main" && commands(invoke)
        })
        .run(tauri::generate_context!());
    if result.is_ok() {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frames_utf8_replies_and_detects_eof() {
        let mut input = "{\"title\":\"Играть\"}\n{}\n".as_bytes();
        assert_eq!(read_reply(&mut input).unwrap().unwrap()["title"], "Играть");
        assert!(read_reply(&mut input).unwrap().unwrap().is_object());
        assert_eq!(read_reply(&mut input).unwrap(), None);
    }

    #[test]
    fn rejects_invalid_frames() {
        for input in ["{}", "[]\n", "not json\n", "{\"version\":1"] {
            assert!(read_reply(&mut input.as_bytes()).is_err());
        }
        let long = format!("{{\"value\":\"{}\"}}\n", "x".repeat(MAX_LINE));
        assert!(read_reply(&mut long.as_bytes()).is_err());
    }
}
