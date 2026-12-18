use crate::media::fetch;
use base64::{engine::general_purpose::STANDARD, Engine};
use image::{ImageFormat, ImageReader, Limits};
use reqwest::Url;
use serde::Serialize;
use serde_json::Value;
use std::{
    collections::{HashMap, HashSet},
    io::Cursor,
    time::Duration,
};
use tokio::{
    sync::Semaphore,
    task::JoinSet,
    time::{timeout_at, Instant},
};

const MAX_BATCH: usize = 40;
const SIZE: u32 = 150;

#[derive(Serialize)]
pub struct Avatar {
    id: String,
    image: String,
}

fn numeric_id(name: &str) -> Option<u64> {
    if name.is_empty()
        || name.len() > 19
        || name.starts_with('0')
        || !name.bytes().all(|b| b.is_ascii_digit())
    {
        return None;
    }
    name.parse::<u64>().ok().filter(|&n| n <= i64::MAX as u64)
}

fn batch(ids: &[String]) -> Vec<u64> {
    let mut seen = HashSet::new();
    ids.iter()
        .take(MAX_BATCH)
        .filter_map(|id| numeric_id(id))
        .filter(|id| seen.insert(*id))
        .collect()
}

fn thumbnail(item: &Value) -> Option<Url> {
    if item["state"] != "Completed" {
        return None;
    }
    let url = Url::parse(item["imageUrl"].as_str()?).ok()?;
    (url.scheme() == "https"
        && url.host_str() == Some("tr.rbxcdn.com")
        && url.username().is_empty()
        && url.password().is_none()
        && url.port().is_none()
        && url.path().ends_with("/150/150/AvatarHeadshot/Png/noFilter"))
    .then_some(url)
}

fn png(data: Vec<u8>, size: u32) -> Option<String> {
    let mut reader = ImageReader::with_format(Cursor::new(data), ImageFormat::Png);
    let mut limits = Limits::default();
    limits.max_image_width = Some(size);
    limits.max_image_height = Some(size);
    limits.max_alloc = Some(4 * 1024 * 1024);
    reader.limits(limits);
    let image = reader.decode().ok()?;
    if image.width() != size || image.height() != size {
        return None;
    }
    let mut out = Cursor::new(Vec::new());
    image.write_to(&mut out, ImageFormat::Png).ok()?;
    Some(format!(
        "data:image/png;base64,{}",
        STANDARD.encode(out.into_inner())
    ))
}

#[tauri::command]
pub async fn avatars(ids: Vec<String>) -> Vec<Avatar> {
    static SLOTS: Semaphore = Semaphore::const_new(6);
    let ids = batch(&ids);
    if ids.is_empty() {
        return Vec::new();
    }
    let joined = ids.iter().map(u64::to_string).collect::<Vec<_>>().join(",");
    let url = format!("https://thumbnails.roblox.com/v1/users/avatar-headshot?userIds={joined}&size={SIZE}x{SIZE}&format=Png&isCircular=false");
    let Some(bytes) = fetch(&url, 256 * 1024).await else {
        return Vec::new();
    };
    let Ok(data) = serde_json::from_slice::<Value>(&bytes) else {
        return Vec::new();
    };
    let Some(items) = data["data"].as_array() else {
        return Vec::new();
    };
    let mut jobs = JoinSet::new();
    let mut seen = HashSet::new();
    for item in items {
        let (Some(id), Some(url)) = (item["targetId"].as_u64(), thumbnail(item)) else {
            continue;
        };
        if !ids.contains(&id) || !seen.insert(id) {
            continue;
        }
        jobs.spawn(async move {
            let _slot = SLOTS.acquire().await.ok()?;
            let image = png(fetch(url.as_str(), 256 * 1024).await?, SIZE)?;
            Some((
                id,
                Avatar {
                    id: id.to_string(),
                    image,
                },
            ))
        });
    }
    let deadline = Instant::now() + Duration::from_secs(7);
    let mut results = HashMap::new();
    while let Ok(Some(job)) = timeout_at(deadline, jobs.join_next()).await {
        if let Ok(Some((id, avatar))) = job {
            results.insert(id, avatar);
        }
    }
    ids.into_iter()
        .filter_map(|id| results.remove(&id))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn ids_keep_precision_and_ignore_bad_or_repeated_keys() {
        let ids = [
            "2",
            "1",
            "2",
            "0",
            "-1",
            "01",
            "3#",
            "9223372036854775808",
            "9007199254740993",
        ]
        .map(String::from);
        assert_eq!(batch(&ids), [2, 1, 9007199254740993]);
    }

    #[test]
    fn accepts_only_completed_roblox_headshots() {
        let url = "https://tr.rbxcdn.com/abc/150/150/AvatarHeadshot/Png/noFilter";
        let row = |link: &str| json!({"state":"Completed","imageUrl":link});
        assert!(thumbnail(&row(url)).is_some());
        assert!(thumbnail(&row(&url.replace("https:", "http:"))).is_none());
        assert!(thumbnail(&row(&url.replace("tr.rbxcdn.com", "example.com"))).is_none());
        assert!(thumbnail(&row(&url.replace("AvatarHeadshot", "Game"))).is_none());
        assert!(thumbnail(&json!({"state":"Pending","imageUrl":url})).is_none());
    }
}
