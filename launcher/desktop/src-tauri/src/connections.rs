use crate::{host, Bridge};
use serde_json::{json, Value};
use std::{
    collections::HashSet,
    io::{Read, Write},
    path::Path,
    time::Duration,
};
use tauri::{
    webview::{NewWindowResponse, PageLoadEvent},
    Manager, State, Url, WebviewUrl, WebviewWindow, WebviewWindowBuilder, WindowEvent,
};
use tokio::{sync::mpsc, time::timeout};

const LOGIN: &str = "https://www.roblox.com/login?returnUrl=%2Fhome";
const IDENTITY: &str = "https://users.roblox.com/v1/users/authenticated";
const LIMIT: usize = 2000;
const RETRY: &str = "Roblox couldn't load your connections. Try syncing again.";
const CANCELLED: &str = "Connection sync cancelled.";
const STORAGE: &str = "Elixir couldn't save your connections on this PC.";
const CHANGED: &str = "Your selected profile changed. Start sync again.";

fn valid_id(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 18
        && !id.starts_with('0')
        && id.bytes().all(|b| b.is_ascii_digit())
}

fn account(window: &WebviewWindow, user: &str) -> Result<(), String> {
    if window.label() != "main" || !valid_id(user) {
        return Err("Choose a Roblox profile.".into());
    }
    Ok(())
}

fn load(root: &Path, user: &str) -> Result<Vec<String>, String> {
    let file = match std::fs::File::open(root.join(format!("connections-{user}.json"))) {
        Ok(file) => file,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(_) => return Err("Couldn't read your connections. Try syncing again.".into()),
    };
    let ids: Vec<String> = serde_json::from_reader(file.take(65536)).map_err(|_| RETRY)?;
    if ids.len() > LIMIT || !ids.iter().all(|id| valid_id(id)) {
        return Err(RETRY.into());
    }
    Ok(ids)
}

fn save(root: &Path, user: &str, ids: &[String]) -> Result<(), String> {
    let path = root.join(format!("connections-{user}.json"));
    let pending = root.join(format!("connections-{user}-{}.tmp", std::process::id()));
    let bytes = serde_json::to_vec(ids).map_err(|_| STORAGE)?;
    let mut file = std::fs::File::create_new(&pending).map_err(|_| STORAGE)?;
    let written = file.write_all(&bytes).and_then(|_| file.sync_all());
    drop(file);
    written
        .and_then(|_| std::fs::rename(&pending, path))
        .map_err(|_| {
            let _ = std::fs::remove_file(pending);
            STORAGE.to_string()
        })
}

#[tauri::command]
pub fn connections(
    window: WebviewWindow,
    state: State<'_, Bridge>,
    user: String,
) -> Result<Vec<String>, String> {
    account(&window, &user)?;
    load(&state.root, &user)
}

fn permitted(url: &Url, user: &str) -> bool {
    if url.scheme() != "https"
        || url.port().is_some()
        || !url.username().is_empty()
        || url.password().is_some()
    {
        return false;
    }
    match url.host_str() {
        Some("www.roblox.com" | "roblox.com") => true,
        Some("users.roblox.com") => url.as_str() == IDENTITY,
        Some("friends.roblox.com") => url.path() == format!("/v1/users/{user}/friends/find"),
        _ => false,
    }
}

fn is_home(url: &Url) -> bool {
    matches!(url.host_str(), Some("www.roblox.com" | "roblox.com"))
        && url.path().trim_end_matches('/').ends_with("/home")
}

enum Event {
    SignedIn,
    Response(Url),
    Closed,
}

struct Login {
    window: WebviewWindow,
    events: mpsc::Receiver<Event>,
}

impl Drop for Login {
    fn drop(&mut self) {
        let _ = self.window.destroy();
    }
}

impl Login {
    fn open(
        parent: &WebviewWindow,
        user: &str,
        directory: &Path,
        interactive: bool,
    ) -> Result<Self, String> {
        let start = if interactive { LOGIN } else { IDENTITY };
        let (tx, events) = mpsc::channel(16);
        let pages = tx.clone();
        let owner = user.to_owned();
        let window = WebviewWindowBuilder::new(
            parent.app_handle(),
            format!("roblox-sync-{user}"),
            WebviewUrl::External(Url::parse(start).map_err(|_| RETRY)?),
        )
        .title("Roblox sign-in · Sync connections")
        .inner_size(880.0, 720.0)
        .prevent_overflow()
        .center()
        .data_directory(directory.to_path_buf())
        .visible(interactive)
        .focused(interactive)
        .skip_taskbar(!interactive)
        .on_navigation(move |url| permitted(url, &owner))
        .on_new_window(|_, _| NewWindowResponse::Deny)
        .on_page_load(move |_, page| {
            if !matches!(page.event(), PageLoadEvent::Finished) {
                return;
            }
            let url = page.url();
            if is_home(url) {
                let _ = pages.try_send(Event::SignedIn);
            } else if matches!(
                url.host_str(),
                Some("friends.roblox.com" | "users.roblox.com")
            ) {
                let _ = pages.try_send(Event::Response(url.clone()));
            }
        })
        .build()
        .map_err(|_| "Couldn't open Roblox sign-in. Close other sign-in windows and try again.")?;
        window.on_window_event(move |event| {
            if matches!(
                event,
                WindowEvent::Destroyed | WindowEvent::CloseRequested { .. }
            ) {
                let _ = tx.try_send(Event::Closed);
            }
        });
        Ok(Self { window, events })
    }

    async fn wait(&mut self, expected: Option<&Url>) -> Result<(), String> {
        loop {
            match self.events.recv().await {
                Some(Event::SignedIn) if expected.is_none() => return Ok(()),
                Some(Event::Response(url)) if expected == Some(&url) => return Ok(()),
                Some(Event::Closed) | None => return Err(CANCELLED.into()),
                _ => {}
            }
        }
    }

    async fn json(&mut self, url: Url) -> Result<Value, String> {
        self.window.navigate(url.clone()).map_err(|_| RETRY)?;
        self.document(&url).await
    }

    async fn document(&mut self, url: &Url) -> Result<Value, String> {
        self.wait(Some(url)).await?;
        let expected = serde_json::to_string(url.as_str()).map_err(|_| RETRY)?;
        let script = format!(
            "location.href === {expected} && document.contentType === 'application/json' ? document.querySelector('pre')?.textContent?.slice(0,262144) : null"
        );
        let (send, mut receive) = mpsc::channel(1);
        self.window
            .eval_with_callback(script, move |result| {
                let _ = send.try_send(result);
            })
            .map_err(|_| RETRY)?;
        let raw = receive.recv().await.ok_or(RETRY)?;
        let body: String = serde_json::from_str(&raw).map_err(|_| RETRY)?;
        serde_json::from_str(&body).map_err(|_| RETRY.into())
    }

    async fn read(&mut self, user: &str, interactive: bool) -> Result<Option<Vec<String>>, String> {
        let url = Url::parse(IDENTITY).map_err(|_| RETRY)?;
        let identity = if interactive {
            self.json(url).await?
        } else {
            self.document(&url).await?
        };
        if !interactive && identity.get("id").is_none() && identity["errors"].is_array() {
            return Ok(None);
        }
        if let Err(error) = verify_identity(&identity, user) {
            if identity["id"].is_u64() {
                let _ = self.window.clear_all_browsing_data();
                if !interactive {
                    return Ok(None);
                }
            }
            return Err(error);
        }
        let mut list = Pages::default();
        loop {
            let mut url = Url::parse(&format!(
                "https://friends.roblox.com/v1/users/{user}/friends/find"
            ))
            .map_err(|_| RETRY)?;
            url.query_pairs_mut().append_pair("userSort", "FriendScore");
            if let Some(ref cursor) = list.next {
                url.query_pairs_mut().append_pair("cursor", cursor);
            }
            let page = self.json(url).await?;
            if !list.push(&page)? {
                return Ok(Some(list.ids));
            }
        }
    }
}

fn verify_identity(value: &Value, user: &str) -> Result<(), String> {
    let id = value["id"]
        .as_u64()
        .ok_or("Roblox sign-in was not completed.")?;
    if id.to_string() != user {
        return Err("Sign in with the Roblox account selected in Elixir.".into());
    }
    Ok(())
}

#[derive(Default)]
struct Pages {
    ids: Vec<String>,
    seen: HashSet<u64>,
    cursors: HashSet<String>,
    next: Option<String>,
}

impl Pages {
    fn push(&mut self, value: &Value) -> Result<bool, String> {
        let items = value
            .get("PageItems")
            .or_else(|| value.get("pageItems"))
            .and_then(Value::as_array)
            .ok_or(RETRY)?;
        for item in items {
            let id = item["id"]
                .as_u64()
                .filter(|n| *n > 0 && *n < 1_000_000_000_000_000_000)
                .ok_or(RETRY)?;
            if self.seen.insert(id) {
                self.ids.push(id.to_string());
                if self.ids.len() > LIMIT {
                    return Err("Roblox returned too many connections to sync.".into());
                }
            }
        }
        let next = value.get("NextCursor").or_else(|| value.get("nextCursor"));
        match next {
            None | Some(Value::Null) => Ok(false),
            Some(Value::String(s)) if s.is_empty() => Ok(false),
            Some(Value::String(s))
                if s.len() <= 2048
                    && self.cursors.len() < 100
                    && self.cursors.insert(s.clone()) =>
            {
                self.next = Some(s.clone());
                Ok(true)
            }
            _ => Err(RETRY.into()),
        }
    }
}

async fn check_selected(
    window: &WebviewWindow,
    state: &State<'_, Bridge>,
    user: &str,
) -> Result<(), String> {
    let reply = host(window.clone(), state.clone(), json!({"action":"accounts"})).await?;
    if reply["profileChoice"].as_str() != Some(user)
        || !reply["accounts"]
            .as_array()
            .is_some_and(|rows| rows.iter().any(|row| row["id"] == user))
    {
        return Err(CHANGED.into());
    }
    Ok(())
}

#[tauri::command]
pub async fn sync_connections(
    window: WebviewWindow,
    state: State<'_, Bridge>,
    user: String,
    interactive: bool,
) -> Result<Option<Vec<String>>, String> {
    account(&window, &user)?;
    check_selected(&window, &state, &user).await?;
    let directory = state.root.join("connection-profiles").join(&user);
    if !interactive && !directory.is_dir() {
        return Ok(None);
    }
    if let Some(pending) = window
        .app_handle()
        .get_webview_window(&format!("roblox-sync-{user}"))
    {
        if pending.is_visible().unwrap_or(false) {
            if interactive {
                let _ = pending.set_focus();
            }
            return Ok(None);
        }
        return Err("Connections are already refreshing.".into());
    }
    std::fs::create_dir_all(&directory).map_err(|_| STORAGE)?;
    let mut login = Login::open(&window, &user, &directory, interactive)?;
    if interactive {
        timeout(Duration::from_secs(300), login.wait(None))
            .await
            .map_err(|_| "Roblox sign-in timed out.")??;
        login.window.hide().map_err(|_| CANCELLED)?;
    }
    let ids = timeout(Duration::from_secs(90), login.read(&user, interactive))
        .await
        .map_err(|_| RETRY)??;
    drop(login);
    check_selected(&window, &state, &user).await?;
    if let Some(ref ids) = ids {
        if load(&state.root, &user).as_ref() != Ok(ids) {
            save(&state.root, &user, ids)?;
        }
    }
    Ok(ids)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn collecting_pages_preserves_large_ids_and_deduplicates() {
        let mut pages = Pages::default();
        let first = json!({"PageItems":[{"id":9007199254740993u64},{"id":51}],"NextCursor":"a&b"});
        assert!(pages.push(&first).unwrap());
        assert_eq!(pages.next.as_deref(), Some("a&b"));
        assert!(!pages
            .push(&json!({"pageItems":[{"id":51},{"id":52}],"nextCursor":null}))
            .unwrap());
        assert_eq!(pages.ids, ["9007199254740993", "51", "52"]);
    }

    #[test]
    fn malformed_and_looping_responses_cannot_replace_the_previous_list() {
        let mut pages = Pages::default();
        let page = json!({"PageItems":[{"id":1}],"NextCursor":"same"});
        assert!(pages.push(&page).unwrap());
        assert!(pages.push(&page).is_err());
        assert!(pages.push(&json!({"errors":[{"code":403}]})).is_err());
        assert!(pages.push(&json!({"PageItems":[{"id":0}]})).is_err());
        assert!(pages
            .push(&json!({"PageItems":[],"NextCursor":42}))
            .is_err());
        assert!(!pages.push(&json!({"PageItems":[]})).unwrap());
    }

    #[test]
    fn profile_and_navigation_are_scoped_to_the_selected_user() {
        for id in ["", "0", "1.5", "2/../3", "local", "001", "12a"] {
            assert!(!valid_id(id));
        }
        let current = json!({"id":9007199254740993u64});
        assert!(verify_identity(&current, "9007199254740993").is_ok());
        assert!(verify_identity(&current, "9007199254740992").is_err());
        assert!(verify_identity(&Value::Null, "1").is_err());
        for link in [
            LOGIN,
            IDENTITY,
            "https://friends.roblox.com/v1/users/12/friends/find?cursor=2",
        ] {
            assert!(permitted(&Url::parse(link).unwrap(), "12"));
        }
        for other in [
            "https://tauri.localhost/",
            "http://www.roblox.com/home",
            "https://www.roblox.com.example.org/",
            "https://users.roblox.com/v1/other",
            "https://friends.roblox.com/v1/users/21/friends/find",
        ] {
            assert!(!permitted(&Url::parse(other).unwrap(), "12"));
        }
    }

    #[test]
    fn persisted_connections_are_isolated_and_replaced() {
        let root = std::env::temp_dir().join(format!(
            "elixir-connections-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        let ids: Vec<_> = (1..=1000).map(|id| id.to_string()).collect();
        save(&root, "12", &ids).unwrap();
        assert_eq!(load(&root, "12").unwrap(), ids);
        assert!(load(&root, "34").unwrap().is_empty());
        save(&root, "12", &[]).unwrap();
        assert!(load(&root, "12").unwrap().is_empty());
        std::fs::remove_file(root.join("connections-12.json")).unwrap();
        std::fs::remove_dir(root).unwrap();
    }
}
