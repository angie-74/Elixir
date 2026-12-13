use crate::{Bridge, MAX_LINE};
use std::{
    ffi::OsString, fs::File, io::Read, mem::size_of, os::windows::ffi::OsStringExt, path::Path, ptr,
};
use tauri::{State, Url, WebviewWindow, WindowEvent};
use windows_sys::Win32::{
    Foundation::{HWND, RECT},
    Graphics::{
        Dwm::{
            DwmSetWindowAttribute, DWMWA_USE_IMMERSIVE_DARK_MODE, DWMWA_WINDOW_CORNER_PREFERENCE,
            DWMWCP_ROUND,
        },
        Gdi::{CreateRoundRectRgn, DeleteObject, SetWindowRgn},
    },
    Storage::FileSystem::{GetFileType, FILE_TYPE_PIPE},
    System::{
        Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED},
        Console::{GetStdHandle, STD_INPUT_HANDLE, STD_OUTPUT_HANDLE},
    },
    UI::{
        Controls::Dialogs::{
            CommDlgExtendedError, GetOpenFileNameW, OFN_DONTADDTORECENT, OFN_EXPLORER,
            OFN_FILEMUSTEXIST, OFN_HIDEREADONLY, OFN_NOCHANGEDIR, OFN_PATHMUSTEXIST, OPENFILENAMEW,
        },
        HiDpi::GetDpiForWindow,
        Shell::{SetCurrentProcessExplicitAppUserModelID, ShellExecuteW},
        WindowsAndMessaging::{
            GetWindowRect, IsIconic, IsZoomed, SendMessageW, ICON_BIG, ICON_SMALL, SW_SHOWNORMAL,
            WM_GETICON, WM_SETICON,
        },
    },
};

pub fn use_launcher_identity() {
    unsafe {
        SetCurrentProcessExplicitAppUserModelID(windows_sys::w!("ElixirProject.Elixir"));
    }
}

pub fn inherited_pipes() -> bool {
    [STD_INPUT_HANDLE, STD_OUTPUT_HANDLE]
        .into_iter()
        .all(|which| unsafe { GetFileType(GetStdHandle(which)) == FILE_TYPE_PIPE })
}

pub fn hwnd(window: &WebviewWindow) -> Result<usize, String> {
    window
        .hwnd()
        .map(|handle| handle.0 as usize)
        .map_err(|e| e.to_string())
}

fn round_region(hwnd: HWND) {
    unsafe {
        if IsIconic(hwnd) != 0 {
            return;
        }
        if IsZoomed(hwnd) != 0 {
            SetWindowRgn(hwnd, ptr::null_mut(), 1);
            return;
        }
        let mut rect = RECT::default();
        if GetWindowRect(hwnd, &mut rect) == 0 {
            return;
        }
        let diameter = (GetDpiForWindow(hwnd) * 20 / 96) as i32;
        let region = CreateRoundRectRgn(
            0,
            0,
            rect.right - rect.left + 1,
            rect.bottom - rect.top + 1,
            diameter,
            diameter,
        );
        if !region.is_null() && SetWindowRgn(hwnd, region, 1) == 0 {
            DeleteObject(region);
        }
    }
}

pub fn configure_window(window: &WebviewWindow) -> tauri::Result<()> {
    let handle = window.hwnd()?.0;
    unsafe {
        let icon = SendMessageW(handle, WM_GETICON, ICON_SMALL as usize, 0);
        if icon != 0 {
            SendMessageW(handle, WM_SETICON, ICON_BIG as usize, icon);
        }
    }
    let attribute = |key: i32, value: i32| unsafe {
        DwmSetWindowAttribute(
            handle,
            key as u32,
            ptr::from_ref(&value).cast(),
            size_of::<i32>() as u32,
        )
    };
    attribute(DWMWA_USE_IMMERSIVE_DARK_MODE, 1);
    if attribute(DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND) < 0 {
        round_region(handle);
        let value = handle as usize;
        window.on_window_event(move |event| {
            if matches!(event, WindowEvent::Resized(_)) {
                round_region(value as HWND);
            }
        });
    }
    Ok(())
}

fn allowed_link(raw: &str) -> Option<Url> {
    if raw.len() > 8192 || raw.contains(['\\', '"']) || raw.chars().any(char::is_control) {
        return None;
    }
    let url = Url::parse(raw).ok()?;
    if url.scheme() != "https"
        || !url.username().is_empty()
        || url.password().is_some()
        || url.port().is_some()
    {
        return None;
    }
    let valid = match url.host_str()? {
        "rovalra.com" => raw == "https://rovalra.com/",
        "github.com" => {
            url.path().trim_end_matches('/') == "/angie-74/Elixir" && url.query().is_none()
        }
        "www.roblox.com" | "roblox.com" => url
            .path()
            .strip_prefix("/games/")
            .and_then(|s| s.split('/').next())
            .is_some_and(|s| {
                s.bytes().all(|b| b.is_ascii_digit()) && s.parse::<u64>().unwrap_or(0) > 0
            }),
        "devforum.roblox.com" => {
            url.path() == "/" || url.path().starts_with("/t/") || url.path().starts_with("/c/")
        }
        "status.roblox.com" => {
            url.path() == "/"
                || url.path().starts_with("/pages/incident/")
                || url.path().starts_with("/pages/maintenance/")
                || url.path().starts_with("/incidents/")
        }
        "about.roblox.com" | "corp.roblox.com" => {
            url.path() == "/newsroom" || url.path().starts_with("/newsroom/")
        }
        "news.google.com" => {
            url.path().starts_with("/rss/articles/")
                || url.path().starts_with("/articles/")
                || url.path() == "/search"
        }
        _ => false,
    };
    valid.then_some(url)
}

#[tauri::command]
pub async fn open_external(window: WebviewWindow, url: String) -> Result<(), String> {
    let url = allowed_link(&url).ok_or("This link is outside the supported sites.")?;
    let wide: Vec<_> = url.as_str().encode_utf16().chain([0]).collect();
    let owner = hwnd(&window)?;
    let status = tauri::async_runtime::spawn_blocking(move || unsafe {
        ShellExecuteW(
            owner as HWND,
            windows_sys::w!("open"),
            wide.as_ptr(),
            ptr::null(),
            ptr::null(),
            SW_SHOWNORMAL,
        ) as isize
    })
    .await
    .map_err(|e| e.to_string())?;
    if status <= 32 {
        return Err("Windows could not open the browser.".into());
    }
    Ok(())
}

fn choose(owner: usize, apk: bool) -> Result<Option<String>, String> {
    let filter = if apk {
        windows_sys::w!("Roblox packages (*.apk;*.apkm;*.xapk)\0*.apk;*.apkm;*.xapk\0")
    } else {
        windows_sys::w!("Fast Flags (*.json)\0*.json\0")
    };
    let mut path = vec![0u16; 32768];
    let mut dialog = OPENFILENAMEW {
        lStructSize: size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: owner as HWND,
        lpstrFilter: filter,
        nFilterIndex: 1,
        lpstrFile: path.as_mut_ptr(),
        nMaxFile: path.len() as u32,
        Flags: OFN_EXPLORER
            | OFN_FILEMUSTEXIST
            | OFN_PATHMUSTEXIST
            | OFN_HIDEREADONLY
            | OFN_NOCHANGEDIR
            | OFN_DONTADDTORECENT,
        ..Default::default()
    };
    let (picked, error) = unsafe {
        let com = CoInitializeEx(ptr::null(), COINIT_APARTMENTTHREADED as u32);
        let picked = GetOpenFileNameW(&mut dialog) != 0;
        let error = if picked { 0 } else { CommDlgExtendedError() };
        if com >= 0 {
            CoUninitialize();
        }
        (picked, error)
    };
    if error != 0 {
        return Err("Windows could not open the file picker.".into());
    }
    if !picked {
        return Ok(None);
    }
    let len = path
        .iter()
        .position(|&c| c == 0)
        .ok_or("Invalid file name.")?;
    let file = OsString::from_wide(&path[..len])
        .into_string()
        .map_err(|_| "Invalid file name.")?;
    let path = Path::new(&file);
    let extension = path
        .extension()
        .and_then(|s| s.to_str())
        .unwrap_or("")
        .to_ascii_lowercase();
    let valid = if apk {
        matches!(extension.as_str(), "apk" | "apkm" | "xapk")
    } else {
        extension == "json"
    };
    if !valid || !path.is_absolute() || file.as_bytes().get(1) != Some(&b':') || !path.is_file() {
        return Err("Choose a local file of the requested type.".into());
    }
    Ok(Some(file))
}

#[tauri::command]
pub async fn pick_apk(
    window: WebviewWindow,
    state: State<'_, Bridge>,
) -> Result<Option<String>, String> {
    let owner = hwnd(&window)?;
    let choice = tauri::async_runtime::spawn_blocking(move || choose(owner, true))
        .await
        .map_err(|e| e.to_string())??;
    *state.apk.lock().await = choice.clone();
    Ok(choice)
}

#[tauri::command]
pub async fn import_flags(window: WebviewWindow) -> Result<Option<String>, String> {
    let owner = hwnd(&window)?;
    tauri::async_runtime::spawn_blocking(move || {
        let Some(path) = choose(owner, false)? else {
            return Ok(None);
        };
        let mut bytes = Vec::new();
        File::open(path)
            .and_then(|file| file.take(MAX_LINE as u64 + 1).read_to_end(&mut bytes))
            .map_err(|_| "Could not read the selected file.")?;
        if bytes.len() > MAX_LINE {
            return Err("Choose a JSON file smaller than 1 MiB.".into());
        }
        let text = std::str::from_utf8(&bytes).map_err(|_| "Save the JSON file as UTF-8.")?;
        Ok(Some(text.trim_start_matches('\u{feff}').to_owned()))
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn allows_only_browser_destinations_used_by_elixir() {
        for link in [
            "https://www.roblox.com/games/123",
            "https://github.com/angie-74/Elixir",
            "https://devforum.roblox.com/t/test/91",
            "https://about.roblox.com/newsroom/article",
            "https://status.roblox.com/incidents/abc123",
        ] {
            assert!(allowed_link(link).is_some(), "{link}");
        }
        for link in [
            "file:///C:/test",
            "http://www.roblox.com/games/123",
            "https://www.roblox.com/games/0",
            "https://www.roblox.com/home",
            "https://github.com/angie-74/Elixir/releases/latest/download/Elixir.exe",
            "https://devforum.roblox.com.example.org/t/test",
            "https://name@devforum.roblox.com/t/target",
            "https://www.roblox.com:12345/games/123",
        ] {
            assert!(allowed_link(link).is_none(), "{link}");
        }
    }
}
