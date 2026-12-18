use base64::{engine::general_purpose::STANDARD, Engine};
use image::{codecs::png::PngDecoder, DynamicImage, ImageFormat, ImageReader, Limits};
use reqwest::{Client, Url};
use serde_json::Value;
use std::fs::{self, File};
use std::io::{Cursor, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::LazyLock;
use std::time::Duration;
use tokio::sync::Semaphore;
use tokio::time::timeout;

pub(crate) static CLIENT: LazyLock<Option<Client>> = LazyLock::new(|| {
    Client::builder()
        .https_only(true)
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(3))
        .timeout(Duration::from_secs(5))
        .user_agent("Elixir Desktop")
        .build()
        .ok()
});

pub(crate) async fn fetch(url: &str, limit: usize) -> Option<Vec<u8>> {
    let mut response = CLIENT.as_ref()?.get(url).send().await.ok()?;
    if !response.status().is_success() || response.content_length().unwrap_or(0) > limit as u64 {
        return None;
    }
    let mut bytes = Vec::new();
    while let Some(chunk) = response.chunk().await.ok()? {
        if chunk.len() > limit - bytes.len() {
            return None;
        }
        bytes.extend_from_slice(&chunk);
    }
    Some(bytes)
}

fn id(text: &str) -> Option<u64> {
    if text.is_empty() {
        return Some(0);
    }
    if text.len() > 20 || !text.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    text.parse().ok()
}

fn safe(url: &str, prefix: &str) -> bool {
    url.len() <= 4096
        && url.starts_with(prefix)
        && !url
            .chars()
            .any(|c| c.is_control() || c.is_whitespace() || matches!(c, '\\' | '"' | '<' | '>'))
        && Url::parse(url).is_ok_and(|u| u.as_str().starts_with(prefix))
}

fn image_url(data: &Value, universe: u64, banner: bool) -> Option<&str> {
    for game in data["data"].as_array()? {
        let (images, size) = if banner {
            if game["universeId"].as_u64() != Some(universe) || !game["error"].is_null() {
                continue;
            }
            let Some(images) = game["thumbnails"].as_array() else {
                continue;
            };
            (images.as_slice(), "/768/432/")
        } else {
            if game["targetId"].as_u64() != Some(universe) {
                continue;
            }
            (std::slice::from_ref(game), "/256/256/")
        };
        for image in images {
            if image["state"] != "Completed" || image["targetId"].as_u64().unwrap_or(0) == 0 {
                continue;
            }
            let Some(raw) = image["imageUrl"].as_str() else {
                continue;
            };
            if !safe(raw, "https://tr.rbxcdn.com/") {
                continue;
            }
            if Url::parse(raw).is_ok_and(|url| url.path().contains(size)) {
                return Some(raw);
            }
        }
    }
    None
}

fn png(bytes: Vec<u8>, banner: bool) -> Option<Vec<u8>> {
    let format = image::guess_format(&bytes).ok()?;
    let mut limits = Limits::default();
    limits.max_image_width = Some(1024);
    limits.max_image_height = Some(1024);
    limits.max_alloc = Some(16 * 1024 * 1024);
    let image = match format {
        ImageFormat::Png => {
            let decoder = PngDecoder::with_limits(Cursor::new(&bytes), limits).ok()?;
            if decoder.is_apng().ok()? {
                return None;
            }
            DynamicImage::from_decoder(decoder).ok()?
        }
        ImageFormat::Jpeg => {
            let mut reader = ImageReader::with_format(Cursor::new(&bytes), format);
            reader.limits(limits);
            reader.decode().ok()?
        }
        _ => return None,
    }
    .into_rgba8();
    if (banner && image.dimensions() != (768, 432))
        || (!banner && (image.width() != image.height() || image.width() < 32))
    {
        return None;
    }
    let first = image.get_pixel(0, 0);
    if image
        .pixels()
        .all(|p| p == first || p[3] == 0 && first[3] == 0)
    {
        return None;
    }
    if format == ImageFormat::Png {
        return Some(bytes);
    }
    let mut out = Cursor::new(Vec::new());
    image.write_to(&mut out, ImageFormat::Png).ok()?;
    Some(out.into_inner())
}

fn cached(path: &Path, banner: bool, limit: usize) -> Option<(Vec<u8>, bool)> {
    let file = File::open(path).ok()?;
    let info = file.metadata().ok()?;
    if !info.is_file() || info.len() > limit as u64 {
        return None;
    }
    let mut data = Vec::new();
    file.take(limit as u64 + 1).read_to_end(&mut data).ok()?;
    if data.len() > limit {
        return None;
    }
    let fresh = info
        .modified()
        .ok()?
        .elapsed()
        .is_ok_and(|age| age.as_secs() < 86400);
    Some((png(data, banner)?, fresh))
}

fn store(path: &Path, data: &[u8]) {
    static NEXT: AtomicU64 = AtomicU64::new(0);
    let Some(dir) = path.parent() else {
        return;
    };
    if fs::create_dir_all(dir).is_err() {
        return;
    }
    let temp = dir.join(format!(
        ".art-{}-{}.tmp",
        std::process::id(),
        NEXT.fetch_add(1, Ordering::Relaxed)
    ));
    let Ok(mut file) = File::create_new(&temp) else {
        return;
    };
    let written = file.write_all(data).is_ok();
    drop(file);
    if !written || fs::rename(&temp, path).is_err() {
        let _ = fs::remove_file(temp);
    }
}

async fn metadata(url: &str) -> Option<Value> {
    serde_json::from_slice(&fetch(url, 65536).await?).ok()
}

async fn image_source(universe: u64, banner: bool) -> Option<String> {
    let url = if banner {
        format!("https://thumbnails.roblox.com/v1/games/multiget/thumbnails?universeIds={universe}&countPerUniverse=3&defaults=false&size=768x432&format=Png&isCircular=false")
    } else {
        format!("https://thumbnails.roblox.com/v1/games/icons?universeIds={universe}&returnPolicy=PlaceHolder&size=256x256&format=Png&isCircular=false")
    };
    image_url(&metadata(&url).await?, universe, banner).map(str::to_owned)
}

async fn download(
    universe: u64,
    banner: bool,
    path: PathBuf,
    limit: usize,
) -> Option<Vec<u8>> {
    let url = image_source(universe, banner).await?;
    let data = fetch(&url, limit).await?;
    tokio::task::spawn_blocking(move || {
        let bytes = png(data, banner)?;
        if bytes.len() > limit {
            return None;
        }
        store(&path, &bytes);
        Some(bytes)
    })
    .await
    .ok()?
}

async fn picture(root: &Path, universe: &str, place: &str, kind: &str) -> Option<String> {
    static SLOTS: Semaphore = Semaphore::const_new(4);
    let (mut universe, place) = (id(universe)?, id(place)?);
    if universe == 0 && place == 0 {
        return None;
    }
    let (banner, folder, limit) = match kind {
        "icon" => (false, root.join("activity/icons"), 2 << 20),
        "banner" => (true, root.join("cache/banners"), 4 << 20),
        _ => return None,
    };
    let _slot = SLOTS.acquire().await.ok()?;
    let deadline = tokio::time::Instant::now() + Duration::from_secs(8);
    if universe == 0 && !banner {
        universe = lookup(place).await?;
    }
    let file = if universe == 0 {
        format!("place-{place}.png")
    } else {
        format!("{universe}.png")
    };
    let path = folder.join(file);
    let cache = path.clone();
    let old = tokio::task::spawn_blocking(move || cached(&cache, banner, limit))
        .await
        .ok()
        .flatten();
    let data = if matches!(old, Some((_, true))) {
        old?.0
    } else {
        let fresh = tokio::time::timeout_at(deadline, async {
            if universe == 0 {
                universe = lookup(place).await?;
            }
            download(universe, banner, path, limit).await
        })
        .await
        .ok()
        .flatten();
        fresh.or_else(|| old.map(|(bytes, _)| bytes))?
    };
    Some(format!("data:image/png;base64,{}", STANDARD.encode(data)))
}

async fn lookup(place: u64) -> Option<u64> {
    metadata(&format!(
        "https://apis.roblox.com/universes/v1/places/{place}/universe"
    ))
    .await?["universeId"]
        .as_u64()
        .filter(|id| *id != 0)
}

#[tauri::command]
pub async fn artwork(
    state: tauri::State<'_, crate::Bridge>,
    universe: String,
    place: String,
    kind: String,
) -> Result<Option<String>, String> {
    Ok(timeout(
        Duration::from_secs(15),
        picture(&state.root, &universe, &place, &kind),
    )
    .await
    .ok()
    .flatten())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn artwork_rejects_unknown_origins_ids_and_sizes() {
        for raw in ["../1", "-2", "1/2", " 1", "+2", "18446744073709551616"] {
            assert_eq!(id(raw), None);
        }
        let metadata = json!({"data":[{"universeId":42,"thumbnails":[
            {"targetId":1,"state":"Completed","imageUrl":"https://tr.rbxcdn.com.invalid/768/432/x"},
            {"targetId":1,"state":"Pending","imageUrl":"https://tr.rbxcdn.com/768/432/other"},
            {"targetId":1,"state":"Completed","imageUrl":"https://tr.rbxcdn.com/256/256/other"},
            {"targetId":1,"state":"Completed","imageUrl":"https://tr.rbxcdn.com/768/432/x"}]}]});
        assert_eq!(
            image_url(&metadata, 42, true),
            Some("https://tr.rbxcdn.com/768/432/x")
        );
        assert!(image_url(&metadata, 43, true).is_none());
        assert!(image_url(&metadata, 42, false).is_none());
    }

    #[tokio::test]
    async fn validates_local_icons_and_reuses_the_activity_cache() {
        let mut image = image::RgbImage::new(64, 64);
        let encode = |source: &image::RgbImage| {
            let mut bytes = Cursor::new(Vec::new());
            source.write_to(&mut bytes, ImageFormat::Png).unwrap();
            bytes.into_inner()
        };
        assert!(png(encode(&image), false).is_none());
        image.put_pixel(0, 0, image::Rgb([255, 255, 255]));
        let bytes = encode(&image);
        assert!(png(bytes.clone(), true).is_none());
        let root = std::env::temp_dir().join(format!(
            "elixir-media-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let path = root.join("activity/icons/42.png");
        store(&path, &bytes);
        assert!(cached(&path, false, bytes.len() - 1).is_none());
        let result = picture(&root, "42", "0", "icon").await;
        fs::remove_dir_all(root).unwrap();
        assert_eq!(
            result,
            Some(format!("data:image/png;base64,{}", STANDARD.encode(bytes)))
        );
    }
}
